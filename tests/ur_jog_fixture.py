"""Hardware-free register model for the delivered URScript. Not a UR dynamics simulator."""

import asyncio
import math
import struct
import sys
from pathlib import Path


class Program:
    def __init__(self, source):
        self.mode = 0
        self.pose_flag = True
        self.values = [0.0] * 12
        self.ticket = 0
        self.moving = False
        self.events = []
        self.duration = 0.008
        self.velocity = [0.0] * 6
        # Translate the checkout's trusted file, never bytes received on a socket.
        # The yield is one inspection point at the top of the real dispatch loop.
        lines = []
        depth = 0
        for raw in source.splitlines():
            s = raw.strip()
            if not s or s.startswith("#"):
                continue
            if s == "end":
                depth -= 1
                continue
            if s.startswith(("else:", "elif ")):
                depth -= 1
            s = s.removeprefix("local ").replace("p[", "[")
            if s == "myProg()":
                s = "program = myProg()"
            lines.append("    " * depth + s)
            if s.endswith(":"):
                depth += 1
            if s == "while True:":
                lines.append("    " * depth + "yield")
        assert depth == 0
        env = dict(read_input_integer_register=lambda i: {25: self.mode}[i],
                   read_input_boolean_register=lambda i: {65: self.pose_flag}[i],
                   read_input_float_register=lambda i: self.values[i - 24],
                   write_output_integer_register=self.set_ticket, write_output_boolean_register=self.set_moving,
                   speedl=self.speed, stopl=self.stop, sync=lambda: None, get_steptime=lambda: 0.008,
                   get_actual_tcp_pose=lambda: [0.] * 6, get_actual_joint_positions=lambda: [0.] * 6,
                   get_inverse_kin=lambda p: p, norm=lambda v: math.hypot(*v), __builtins__={})
        for fn in ("movel", "movej", "speedj"):
            env[fn] = lambda *args, name=fn: self.events.append((name, *args))
        exec(compile("\n".join(lines), "<local UR register fixture>", "exec"), env)
        self.program = env["program"]
        next(self.program)

    def set_ticket(self, reg, value):
        assert reg == 47
        self.ticket = value

    def set_moving(self, reg, value):
        assert reg == 64
        self.moving = value

    def speed(self, v, a, duration, angular_a):
        assert a > 0 and angular_a > 0 and 0 < duration <= 0.060
        self.velocity = v[:]
        self.duration = duration
        self.events.append(("VEL", *v))

    def stop(self, a, angular_a):
        assert a > 0 and angular_a > 0
        self.velocity = [0.] * 6
        self.events.append(("STOP",))

    def step(self):
        self.duration = 0.008
        next(self.program)


def script_checks(source):
    for axis in range(6):
        for sign in (-1, 1):
            m = Program(source)
            m.values[axis] = sign
            m.mode = 6
            m.step()  # Retained nonzero registers at startup.
            assert not m.events and not m.ticket
            m.mode = 0
            m.step()
            assert m.ticket == -5016
            m.mode = 5
            m.step()
            assert 0 < m.ticket <= 1000000 and not m.events
            m.mode = 6
            m.values[11] = m.ticket
            m.step()
            expected = [0.] * 6
            expected[axis] = sign * (0.005 if axis < 3 else 0.035)
            assert m.events == [("VEL", *expected)]
            m.values[11] = m.ticket
            m.step()
            assert m.events[-1] == ("VEL", *expected)
            for _ in range(40):  # PC gone: unchanged RTDE registers must not renew any slice.
                m.step()
            assert m.events == [("VEL", *expected)] * 2 + [("STOP",)] and m.ticket == 0
            m.mode = 5
            m.step()
            assert m.ticket == 0  # No new press without neutral.
    m = Program(source)
    m.step()
    m.mode, m.values[5] = 5, -1
    m.step()
    m.mode = 6
    for _ in range(50):
        m.values[11] = m.ticket
        m.step()
    assert len(m.events) == 33 and m.events[-1] == ("STOP",) and m.ticket == 0
    for bad in ("late", "wrong-ticket", "second-axis", "changed-axis", "bad-value", "joint-flag"):
        m = Program(source)
        m.step()
        m.values[0] = 1
        m.mode = 5
        m.step()
        saved = m.ticket
        if bad == "late":
            for _ in range(32):
                m.step()
        m.mode = 6
        m.values[11] = saved + (bad == "wrong-ticket")
        if bad == "second-axis": m.values[1] = 1
        if bad == "changed-axis": m.values[0] = -1
        if bad == "bad-value": m.values[0] = float("nan")
        if bad == "joint-flag": m.pose_flag = False
        m.step()
        assert not m.events and m.ticket == 0, bad
    m = Program(source)
    m.step()
    m.mode, m.values[0] = 1, 0.02
    m.step()
    assert m.events[-1][0] == "movel" and m.ticket == 0
    m.mode, m.values[11], m.values[7] = 2, 1.0, 0.1
    m.step()
    assert m.events[-1][0] == "speedj"
    m.mode, m.values[6], m.values[8:11] = 3, 0.1, [0.15, 0.4, 0.01]
    m.step()
    assert m.events[-1][0] == "VEL" and m.events[-1][4:] == (0, 0, 0)
    print("Script dispatch: 12 signed axes, stale inputs, invalid renewals, old pose/joint modes passed.")


async def serve(source_path, log_path):
    source = source_path.read_bytes()
    log = log_path.open("w", buffering=1, encoding="ascii")
    loop = asyncio.get_running_loop()
    model = None
    stream = None
    playing = False
    blipped = False
    due = 0.0
    def packet(w, kind, data):
        w.write(struct.pack(">HB", len(data) + 3, ord(kind)) + data)

    async def script(r, w):
        nonlocal model, due
        try:
            uploaded = await asyncio.wait_for(r.read(), timeout=3)
            if uploaded == source:
                model = Program(source.decode("utf-8-sig"))
                due = loop.time()
                print("SCRIPT_MATCH", file=log)
            else:
                print("SCRIPT_MISMATCH", file=log)
        finally:
            w.close()

    async def rtde(r, w):
        nonlocal stream, playing
        try:
            while True:
                size, kind = struct.unpack(">HB", await r.readexactly(3))
                assert 3 <= size <= 4096
                data = await r.readexactly(size - 3)
                kind = chr(kind)
                if kind == "V":
                    packet(w, kind, bytes([int(data == b"\x00\x02")]))
                elif kind == "O":
                    names = data[8:].decode("ascii").split(",")
                    assert names == ("timestamp target_q target_qd target_qdd actual_q actual_qd actual_TCP_pose "
                        "actual_TCP_speed target_TCP_pose target_TCP_speed actual_TCP_force robot_mode runtime_state "
                        "safety_mode output_bit_register_64 output_int_register_47").split()
                    packet(w, kind, b"\x01" + ",".join(["DOUBLE"] + ["VECTOR6D"]*10 +
                        ["INT32","UINT32","INT32","BOOL","INT32"]).encode("ascii"))
                elif kind == "I":
                    names = data.decode("ascii").split(",")
                    assert names == ["input_bit_register_65", "input_int_register_25"] + [
                        f"input_double_register_{n}" for n in range(24,36)]
                    packet(w, kind, b"\x02" + ",".join(["BOOL","INT32"] + ["DOUBLE"]*12).encode("ascii"))
                elif kind in ("S", "P"):
                    playing = kind == "S"
                    stream = w
                    packet(w, kind, b"\x01")
                elif kind == "U":
                    recipe, pose, mode, *values = struct.unpack(">B?i12d", data)
                    assert recipe == 2
                    if model:
                        model.mode, model.pose_flag, model.values = mode, pose, values
                    print("CMD", mode, file=log)
                else:
                    raise ValueError(kind)
        except (asyncio.IncompleteReadError, ConnectionError):
            pass
        finally:
            stream, playing = None, False
            w.close()

    control = await asyncio.start_server(rtde, "127.0.0.1", 0)
    upload = await asyncio.start_server(script, "127.0.0.1", 0)
    print(control.sockets[0].getsockname()[1], upload.sockets[0].getsockname()[1], flush=True)
    async with control, upload:
        while True:
            t = loop.time()
            if stream and log_path.with_suffix(".drop").exists():
                stream.close()
                stream, playing = None, False
                print("LINK_DROPPED", file=log)
            if model and t >= due:
                model.step()
                due = t + model.duration
                for event in model.events: print(*event, file=log)
                model.events.clear()
            if playing and stream and not stream.is_closing() and not log_path.with_suffix(".freeze").exists():
                values = [0.0] * 60
                if model: values[36:42] = model.velocity
                safety = 3 if log_path.with_suffix(".unsafe").exists() else 1
                if not blipped and log_path.with_suffix(".blip").exists():
                    # Deliver an unsafe and a healthy status without yielding to a host poll.
                    blipped = True
                    packet(stream, "U", struct.pack(">Bd60diIi?i", 1, t - 0.0001, *values, 7, 2, 3,
                        model.moving if model else False, model.ticket if model else 0))
                packet(stream, "U", struct.pack(">Bd60diIi?i", 1, t, *values, 7, 2, safety,
                    model.moving if model else False, model.ticket if model else 0))
            await asyncio.sleep(0.008)


if __name__ == "__main__":
    path = Path(sys.argv[2])
    if sys.argv[1] == "check":
        script_checks(path.read_text(encoding="utf-8-sig"))
    elif sys.argv[1] == "serve":
        asyncio.run(serve(path, Path(sys.argv[3])))

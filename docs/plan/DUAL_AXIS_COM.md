# Dual-axis end effector: COM bench build

This build uses the Windows COM port directly. There is no Python or pyOCD
process and no runtime SWD connection. The Rockmong USB PWM driver is not
linked in the COM build. The original dual-axis demo, the ST-Link variant,
and the original OmniNav checkout are separate. This end-effector panel
does not send UR arm commands. In the main module selector, choose
**PunctureRobot**, then **End effector** in the left sidebar. **Robot arm**
is the adjacent tab. The CT and 3D views stay in place. The end effector
tab is unavailable while the arm is connected or connecting.

## Pick the operation

| Mode | Use | Limit or behavior |
| --- | --- | --- |
| **Manual jog** (v3 firmware) | Check physical clearance and the independent cut-off, then hold one **Reverse** or **Forward** button on the **Screw** or **Belt** row. Release it to request a stop. | One axis per press. Screw: at most 200 pulses (nominally 0.50 mm). Belt: at most 40 pulses (nominally 0.75 mm). Holding longer does not repeat the move. |
| **Sequence** (v2 or v3 firmware) | Review the screw stops and belt stroke. Expand **Sequence settings** to edit the plan. Confirm both starting positions and press **Start sequence**. | Runs the finite multi-axis plan. **Stop** withdraws a pending start or sends a cancel to the owned session. |

The link button uses the same colors as the other connection controls: gray
when offline, amber while checking, green only after a matching reply. Green
means **connected**, not safe to move. Switching modes clears the one-run
confirmation. The stop control does not move with mode changes, feedback,
or scrolling. A manual movement invalidates the sequence reference: verify
both real starting positions again before starting a full sequence.

In **Manual jog**, the number beside or below each axis name is its nominal
limit for one press, not its current position. In a narrow sidebar the axis
and limit move above their two buttons, so the direction names remain
readable. **Stop** stays aligned with **Forward**. During motion,
**Feedback** groups the travel estimate, pulse count and progress bar;
after a jog the estimate refers only to that jog. In **Sequence**, settings
use one column if two would clip the longest value and its unit.

![Simulated screw jog with the active direction highlighted and Stop in its fixed position](../assets/end-effector-jog-active.png)

This bench capture uses the real panel with a simulated controller, not a connected motor.
See also the [270-pixel manual panel](../assets/end-effector-narrow.png) with its
two full-width direction columns.

## Select The Firmware By Wiring

Use this table only after confirming which STM32 pins the actual adapter or
board connector uses. A Windows COM number is not a UART pin mapping.

| Firmware build option | Board TX | Board RX |
| --- | --- | --- |
| `OMNINAV_COM_UART=3`, USART3 | PB10 | PB11 |
| `OMNINAV_COM_UART=1`, remapped USART1 | PB6 | PB7 |

The local bench release snapshot is in `build/EndEffector-v3/`. Its two
HEX files are named `OmniNav-EE-v3-USART3-PB10-PB11.hex` and
`OmniNav-EE-v3-USART1-PB6-PB7.hex`. Program **only one** after identifying
the physical wiring; the files are alternatives. `SHA256SUMS.txt` identifies
the exact snapshot. A subsequent source build writes to its own build
directory, not this release snapshot.

These are alternate functions from the [STM32F1 reference manual](https://www.st.com/resource/en/reference_manual/cd00171190-stm32f101xx-stm32f102xx-stm32f103xx-stm32f105xx-and-stm32f107xx-advanced-arm-based-32bit-microcontrollers.pdf#page=180).
The existing belt pulse uses PA2, which rules out the default USART2 TX.
PA10 remains untouched by the COM driver. A direct UART pin connection needs
a compatible 3.3 V logic interface, not a PC RS-232 voltage or an RS-485 pair.
Confirm the adapter type, signal ground, and board wiring before attaching.
Do not wire the adapter's DTR/RTS to motion, reset, or enable inputs.

## Build

1. Stage the firmware in a new directory. The preparation script never
   overwrites the supplied `control` project. It copies the original motion
   sources, pins, timers, and startup files unchanged, then adds the
   COM service and main-loop entry. Normal builds compile the transport
   from this checkout's `firmware/com` directory. To build a deliberately
   frozen, standalone staged copy, use `-DOMNINAV_COM_STANDALONE=ON`.
2. Use Arm GNU Toolchain and Ninja. Select the pin map explicitly. The
   following is the example for verified USART3 wiring, not a board detection
   result. For remapped USART1 use `build/firmware-v3-usart1` and `=1`.

```powershell
./firmware/com/Prepare-Firmware.ps1 -ControlSource '../control' -Destination 'build/control-com-v3-source'
cmake -S build/control-com-v3-source -B build/firmware-v3-usart3 -G Ninja `
  '-DCMAKE_TOOLCHAIN_FILE=cmake/gcc-arm-none-eabi.cmake' '-DCMAKE_BUILD_TYPE=Release' `
  '-DOMNINAV_COM_UART=3'
cmake --build build/firmware-v3-usart3
```

3. Build OmniNav using the root README Windows instructions with
   `-DOMNINAV_ENABLE_COM_EFFECTOR=ON` (the default in this checkout).
   Setting it to `OFF` uses the unchanged legacy USB PWM driver instead.

## Connect And Verify

1. With the arm disconnected, motor driver power off, no needle, and an
   independent power cut-off available, select the matching `ControlCom.hex`
   to program on the intended STM32F103 board. Programming is an explicit
   bench action; OmniNav cannot flash the controller.
2. In **PunctureRobot > End effector**, select the COM port for the
   confirmed adapter and click **Connect**. It uses 57,600 baud,
   8N1, no flow control. Connect only checks the firmware protocol and
   reads status and capabilities. It never starts a motion. A v2 board rejects
   the read-only capability query and remains sequence-only. A positive v3
   capability reply is required for jog. The v1, original demo and SWD
   firmware are not supported. Use the updated desktop application with a v3
   board; older desktops do not understand its manual-motion status fields.
3. With motor driver power still off, check pulse timing, direction,
   no axis overlap, and behavior on cancel, reset, cable loss and reconnect
   using the real setup. Check that the adapter and firmware stay responsive
   while pulses are being generated. Then validate reduced, unloaded travel
   with independent cutoff available. The default 150/130/110 mm and
   10,400 pulses in each belt direction are not a first-power-on setting.

## Start, Cancel And Link Loss

The motion plan is confirmed once on the UI and validated on the STM32
before any pulse. Leaving an idle tab closes its serial session and clears
the confirmation. While starting, running, or awaiting a stop, the controls
stay on screen and **Stop** remains in the fixed command area when available.
The CT and 3D panes remain interactive. The host checks the frame version, CRC, sequence number,
and session echo; a successful port open does not establish identity.
The firmware accepts commands only for the current session, with freshness
and sequence checks. This is not cryptographic authentication, and the
operator still selects the actual device. Sending, receiving, and parsing
are bounded and do not wait for serial input inside the motion loop.

During a sequence, if no valid renewal arrives for 750 ms while the MCU and clock
are functioning, the MCU stops starting new pulses. The in-flight pulse may
complete. Reconnection only reads status and never resumes a run. When
contact is lost during motion, the panel clears its travel readouts and
does not let the user leave silently. Use the independent power cut-off
and verify a physical stop before choosing **I verified power off and stop**.
That button records the operator's acknowledgement locally; it neither
sends a command nor measures a stop. No home switch,
encoder or driver disable is added by this software. Neither the displayed
pulse counts nor a Cancel acknowledgement proves a stopped or returned
mechanism; the link timeout is not an emergency stop.

Manual jog has a separate 250 ms controller lease, a 1.5 s absolute
controller deadline, and the per-press pulse cap above. A single press cannot
switch axis, renew indefinitely, or turn into a sequence. The host withdraws
on release, lost focus, a hidden control or a missed UI heartbeat. On a valid
terminal jog reply the feedback shows the signed displacement of **that press
only**, derived from reported completed pulses, not an encoder. On link loss
the display is cleared instead of guessing. An already-issued pulse can finish.

## Tests

Build with `-DOMNINAV_BUILD_COM_TESTS=ON` and
`"-DOMNINAV_CONTROL_SOURCE=<path to original control>"`, then run
`ctest --test-dir <build> -C Release --output-on-failure`.
The UI test uses the real firmware command layer and original motion sources
with simulated serial bytes and timers. It does not open a physical port.
The original render audit can run in a separate build with
`-DOMNINAV_BUILD_RENDER_BENCHMARK=ON`.

Windows Release and both STM32 firmware profiles built successfully with
Qt 5.14.2 and Arm GNU 14.3.1. Offline tests verified the original ten
segments (182,400 commanded pulses), frame recovery, bad CRC and sequence
rejection, one-shot confirmation, cancel during claim, wrong-port timeout,
and no automatic restart after link loss. No firmware was flashed and no
physical COM session or motion was exercised during these checks.

See the [embedded panel and COM regression review](../review/COM_AND_UI_REVIEW.md)
for the cancellation, delayed-reply and workspace checks.

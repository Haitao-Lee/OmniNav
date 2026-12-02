# Manual arm jog

In **PunctureRobot → Robot arm → Manual control**, hold the left mouse button
on **X/Y/Z + or -** to translate, or **Rotate X/Y/Z + or -** to rotate.
Directions are relative to the **robot base**, not the CT image or the tool
axes. Rotation commands zero linear velocity at the **active robot TCP**;
that point need not coincide with an attached tip. Each hold is capped at
about two seconds; release and press again to continue. These buttons do not run
the end effector, load a trajectory, or require image registration.

The buttons are disabled until the connected controller reports a stationary
arm, a playing compatible script, normal or reduced safety mode, and fresh
feedback. Automatic motion, calibration and manual jog are separate operations.
If jog remains unavailable, check the robot's own status and that the new
`URScript.script` is beside the new executable. Do not clear a protective stop
or change safety settings to make a software button available.

## What changed

The old jog path sent mode 4, but the deployed script only dispatched modes
0 through 3; the old writer also copied just the three linear components.
The new path keeps the legacy automatic modes separate. Mode 5 arms one
signed axis without motion. Mode 6 takes one matching, single-use ticket;
the next slice needs a different ticket from the running controller. The
RTDE input layout is unchanged, and `output_int_register_47` is now reserved
for the controller's reply. Confirm that no other installation program or
URCap uses this register, and use the matching desktop/script pair. The
STM32 firmware is not involved.

The script requests 5 mm/s linear or 0.035 rad/s angular speed, one axis at
a time. It uses the six-component [UR Cartesian speed command](https://www.universal-robots.com/manuals/EN/HTML/SW10_10/Content/prod-scriptmanual/all_scripts/speedl_xd_a_t_aRot_a.htm).
The script allows at most 32 slices per press even if the client keeps
sending renewals. The 60 ms argument is the duration of one command slice, **not a guaranteed
physical stopping time**. A released or expired hold sends neutral; invalid
or unrenewed input makes the script explicitly request [Cartesian deceleration](https://www.universal-robots.com/manuals/EN/HTML/SW10_10/Content/prod-scriptmanual/all_scripts/stopl_a_aRot_a.htm).
The operator must press again after an interruption. The register ranges
and feedback types are documented in the [manufacturer's RTDE reference](https://www.universal-robots.com/manuals/EN/HTML/SW5_23/Content/Prod-RTDE/Real_Time_Data_Exchange_RTDE.htm).

## Verification and limits

Build with `-DOMNINAV_BUILD_JOG_TESTS=ON` (Python 3.9+ is used **only for
tests**). Run `ctest --test-dir <build> -C Release -R ArmJog --output-on-failure`.
The Qt test uses the production buttons, background worker and RTDE encoder
with an exclusively loopback peer. A register-level interpreter executes the
matching local script with simulated I/O and records its requested velocities
and decelerations. The peer never executes code received over the socket.

The Windows Release check on 2026-12-02 verified all 12 signed directions
and explicit deceleration on release. No automatic resumption was observed
after window deactivation, a blocked UI, global stop, a hidden page, a
protective stop, stale feedback, a single transient protective-status
frame, or loopback link loss. The existing COM and offline imaging audits
also passed.

These tests do not emulate UR kinematics, firmware timing, braking, payload
or the safety system. Validate the specific arm, installed PolyScope version,
base directions, configured TCP, and stopping behavior on an unloaded,
needle-free bench with qualified personnel and an independent stop before
using hardware. The UI release is not an emergency stop or a safety-rated
enabling device. No clinical use is established by these tests.

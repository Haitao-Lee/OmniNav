# Embedded end effector: offline review

The COM build puts the end effector in the existing **PunctureRobot** sidebar.
It does not replace the CT/3D workspace or launch a separate control window.
The panel uses the same Microsoft YaHei UI 9 pt font, charcoal background and
gray-violet selection color as the original Qt Designer forms. A confirmed
link uses the original green (#2ecc71). The fixed command area separates
manual jog from full-sequence operation; mode changes disarm all movement.
Without meaningful controller feedback, there is no table of empty positions.

## Regressions caught

These six cases failed against the previous COM implementation. Each has a
regression test in [the COM suite](../../tests/ComEndEffectorTest.cpp).

| Reproduced condition | Required result |
| --- | --- |
| A reply is echoed back into the firmware receiver. | Ignore it; do not generate another reply. |
| An owner cancels while an earlier reply is waiting for transmission. | Process the cancellation without waiting for the outgoing frame to drain; finish the old frame without corrupting either acknowledgement. |
| The serial backend emits an error and returns a failed write for the same operation. | Preserve the first disconnect and the unconfirmed-stop warning. |
| A claim appears to succeed but the feedback contradicts it. | Do not send Start. |
| The user clicks Start during a regular status read. | Finish the read as a preflight, honor the click at most once and allow withdrawal. |
| A claim acknowledgement arrives after its deadline while the UI event loop was busy. | Reject it even if the timeout callback has not run; do not send Start. |

The protocol intentionally changed from v1 to **v2**. Pair this desktop build
with the firmware for the board's actual wiring; do not use a v1 HEX as a
fallback. The host cannot establish a physical stop from a serial reply.

## Reproduce

- Build the Windows COM target with `OMNINAV_BUILD_COM_TESTS=ON` and point
  `OMNINAV_CONTROL_SOURCE` at the original control project. Run
  `ctest --test-dir <com-build> -C Release --output-on-failure`.
  The transport model runs the real command layer and original motion code
  against simulated UART bytes and timers.
- Use a separate build with `OMNINAV_BUILD_RENDER_BENCHMARK=ON` for the
  DataManager-only audit. Set `OMNINAV_UI_PREVIEW_DIR` to export its native
  main-window previews. It injects an inert arm widget and a fake serial
  controller into the production tab control. It checks that no physical
  port or motion request is used, and that CT or mesh pixels are actually
  present in **each** imaging viewport. The test restores the preceding
  module and splitter layout.
- The original motion suite checks the default ten segments (182,400
  commanded pulses) independently. In this build, 17 original core,
  startup and linker files matched the supplied project byte for byte;
  the staged main-loop integration is intentionally different.

## Verification results

The earlier v2 Windows Release run on 2026-12-02 produced 29 QtTest passes (including
setup and cleanup) at each Qt scale factor: 1.0, 1.25 and 1.5. The four
sidebar cases included 270, 320 and 440 logical pixels and a short
480-by-450 host. The checks compare the resolved font face and size,
exercise keyboard focus and verify that both tabs remain inside the host.
Both CTest targets passed: `OmniNav.ComBench` and `OmniNav.OfflineAudit`.
The full-window capture enumerated one simulated inventory and recorded
zero port opens and zero writes. The v3 capture also exercises a read-only
handshake on an in-memory port, changes modes and checks that the stop
position is identical. The legacy (COM disabled) Release build
also linked; it was not connected to any hardware.

For v3, the Qt-to-firmware model checks all four axis/direction buttons,
releasing at each handshake stage, actual pulse-count limits, cancellation
behind a pending transmission, stale commands, GUI stalls, cable loss,
no automatic restart, distinct mode arming and rendered link colors.
The earlier v3 Windows Release run produced 50 passes (including setup and
cleanup) at each scale factor: 1.0, 1.25 and 1.5. The subsequent sidebar
tests cover the text and icons inside all four direction buttons at 270
logical pixels, the visible feedback line spacing, the common Forward/Stop
column and the actual text width of the largest settings values. The panel
measures the current font and control padding instead of assuming that
two settings columns always fit at 305 pixels. A separate probe built from
the pre-change v2 firmware confirmed a read-only capability rejection
without motion, followed by successful legacy sequence start/cancel.
Both v3 pin-map HEX files were checked against their respective ELF
binaries, record checksums, flash bounds and interrupt vectors.

After the sidebar revision, the native Windows suite passed all 54 cases at
each of the three scale factors, without failures or skips. In matching
713-pixel-high jogging captures, the vertical blank space between the
feedback title and the first travel label fell from about 80 to 17 physical
pixels. This is a sample rendering measurement, not a universal DPI target.
The [running panel](../assets/end-effector-jog-active.png) and
[narrow layout](../assets/end-effector-narrow.png) are native captures.

## Limits

These are software tests and synthetic images, not physical or clinical
verification. End-effector travel is calculated from pulses, not an encoder.
Representative operators still need to demonstrate that they select the
right axis and mode, recognize link loss and can stop promptly on the actual
bench; layout checks do not establish that outcome. See the [FDA human
factors guidance](https://www.fda.gov/regulatory-information/search-fda-guidance-documents/applying-human-factors-and-usability-engineering-medical-devices)
for the distinction between design verification and use-related validation.
No UART cable, powered mechanism, tracker, robot arm or patient was used in
these checks. See the [COM guide](../plan/DUAL_AXIS_COM.md) for the two pin
maps, firmware build procedure and remaining hardware verification.

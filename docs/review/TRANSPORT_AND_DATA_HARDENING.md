# Transport and Data Hardening

## Scope

This pass followed the application entry point and the active Qt/VTK display,
image and model loading, tracking acquisition, robot transport, and data
management paths used by the Windows Release build. Earlier review findings
were checked against the current working tree rather than assumed to still
apply. The vendor demo under `CombinedAPIsample`, generated and duplicate trees,
and the prebuilt stepper driver are not part of the application code changed
here. This is not a security certification or a hardware safety assessment.

## Changes

| Area | Confirmed failure mode and fix |
| --- | --- |
| UR RTDE | The socket receive callback waited for incomplete data on the event thread. It now consumes only complete frames, retains partial frames, checks reply/status lengths, and closes an invalid framing stream. Packet ownership is shared across callbacks, failed connections are cleaned up, and the last status is invalidated on closure. |
| UR send and script transfer | Read/write failures are checked as signed values. Bounded waits and frame size checks prevent misleading success on failed transfers. The script socket is owned until queued bytes finish writing. This does not verify that a remote controller executed a script or stopped motion. |
| NDI TCP and serial | Binary reads now accept legitimate short reads and read whole blocks rather than one byte at a time. Failed or incomplete reads no longer create placeholder data. The TCP socket observes bounded connect/read/write waits per address/operation, closes on disconnect, and releases resolver state. The Win32 serial path reports the actual byte counts. |
| NDI parsing | Text and binary responses reject missing/invalid checksums or truncated fields. Binary parsing is bounded by the frame and component sizes; nested frame resources are owned and nesting is limited. The SROM file size is checked before transfer. |
| Image and mesh ownership | Deleting a displayed image detaches its CT/volume and overlays, resets the displayed index and slice controls, and does not implicitly select a different scan. Removing another row preserves the displayed image. Model deletion removes its derived contour actors too. |
| Dataset boundaries | Mask preview and reconstruction take their input from the displayed scan, not a different row merely selected in the table. Painting must be finished or cancelled before changing scans. Coordinate and transform imports reject malformed numeric data before adding any entries. |

The read-side RTDE framing follows the size/type header in the
[manufacturer protocol guide](https://docs.universal-robots.com/tutorials/communication-protocol-tutorials/rtde-guide.html).
Control recipes, commanded positions and speeds, calibration math, and state
machine transitions were not changed by this pass.

## Offline Regression

Build Release with `-DOMNINAV_BUILD_RENDER_BENCHMARK=ON` in a separate build
directory, then run the benchmark with:

```text
OmniNavRenderBenchmark.exe --verify --verify-next --verify-camera --verify-transport --verify-ownership
```

The fixture creates its own image, mesh, and import files. Transport checks
use memory and an ephemeral loopback socket, not a robot or tracker. They
cover fragmented and consecutive frames, invalid sizes, binary byte order,
and disconnect handling. Scene checks cover painting across a case switch,
two image deletion orders, contour removal, and rejecting invalid imports
without partially adding data. No frequency or speed improvement is claimed
for real devices without hardware measurements.

## Not Cleared For Device Use

- **Loss of feedback during motion:** The existing motion workflow still needs
  a physical bench test covering tracker loss, stale feedback, UR link loss,
  and the independently driven needle mechanism. Closing a host socket is not
  evidence of a stop. The expected emergency stop behavior and latency must be
  checked and verified separately before relying on it.
- **Coordinate and registration correctness:** Image direction for oblique
  data, point correspondence, and residual or degeneracy checks must be
  validated against a known geometry phantom. A syntactically valid matrix
  is not proof of a correct registration.
- **Device identity and network placement:** Device selection and access to the
  hardware interfaces need their own review. Use the device interfaces only
  on the intended, isolated equipment network. These changes do not add
  encryption or peer authentication to an existing hardware protocol.
- **Dependencies and performance:** Clean-checkout packaging of the custom VTK
  and stepper SDK, full vendor/firmware compatibility, and production-device
  latency and throughput are unverified. The synchronous import and
  reconstruction paths are still candidates for separate profiling.

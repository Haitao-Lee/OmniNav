# Electromagnetic navigation

The **ElectromagneticNavigation** sidebar uses the same Qt Designer form,
section headers, fonts, sizing, and green connection state as OpticalNavigation.
It has its own tracker connection, calibration, point pairs, and 3D tip marker.
It never updates the optical tool table or feeds poses to robot controls.

![Optical-style electromagnetic navigation sidebar and 3D demo marker](../assets/electromagnetic-navigation.png)

## Offline demo

1. Choose **Offline demo**, then **Start Connection** and **Start Tracking**.
   Nothing is sent to a physical device.
2. The demo selects a synthetic probe and reference. Click **Calibrate tip**.
   Wait for the tip fit RMS to appear.
3. To try the full workflow, use a synthetic CT with world bounds containing
   the target coordinates. In Data Manager, activate it and create an
   `EM Demo` landmark group with these four **internal world-mm** positions
   in the following row order. Use the exact coordinates displayed in the
   table, not voxel indices. Do not do this in a patient workspace.

   | Row | X | Y | Z |
   | --- | ---: | ---: | ---: |
   | 1 | 43 | 18 | 42 |
   | 2 | 71 | 18 | 42 |
   | 3 | 43 | 49 | 42 |
   | 4 | 43 | 18 | 76 |

4. In the EM sidebar, select that group under **CT points**. Click
   **Capture point** four times; the demo advances on the next frame after
   each capture. In **Registration**, click **Apply**, then **Show tip in 3D**.
   The cyan marker is synthetic. It is separate from any real tool imagery.
   If an opaque volume obscures the 3D tip, lower the 3D volume opacity
   or temporarily hide the volume; this does not affect the CT slice window.

## Intended bench connection

Use **Aurora (TCP/IP)** and enter the EM tracker's own IPv4 address. The default
port is 8765, as on the optical connection. The address is deliberately blank
and is not copied from the optical device. To supply a default on a separate
bench installation, set `Device_IP` and `Device_Port` in
`ElectromagneticNavigation_config.json` beside the executable.
Only a network endpoint that returns the supported Aurora D-family API revision
is accepted. The response and BX packets are integrity checked, not authenticated
or encrypted. No optical ROM upload, handle allocation, or robot commands occur.

**Start Connection** verifies the API revision. **Start Tracking** initializes
the tracker, discovers wired sensors, prepares their handles, and begins polling.
Choose the probe and reference by handle in **Sample Points**. Confirm both
are 6-DOF before enabling the pivot and registration workflow. The app does
not infer sensor DOF from the handle. A 5-DOF pose may be displayed as raw
tracker XYZ if reported as valid, but it is not supported for the calibrated
workflow.

Calibration estimates the offset from the probe sensor to its tip.
Point sampling records the tip in the reference frame, in the same order as the
chosen CT landmarks. The rigid fit requires at least four distinct pairs
spanning 3D. The marker is not placed in the CT scene until **Apply** succeeds
and **Show tip in 3D** is explicitly selected. Both RMS values are fit residuals,
not independent accuracy measurements. Pair order and coordinate frames require
separate verification.

The overlay hides on invalid/stale poses, loss of the reference, or link loss.
Changing the active image or CT landmark geometry invalidates the registration.
Stopping tracking or changing sensors resets the EM measurements. Calibration
and EM session state are not saved in `.omnw`. No state is restored on reconnect.

## Verification and limits

- `OmniNav.ElectromagneticNavigation` tests independent pivot and rigid reference
  cases, CRC and frame parsing, a fragmented loopback TCP exchange, optical
  API-family rejection before initialization, missing frames, timeout,
  stop/reconnect, and the complete offline sidebar workflow.
- `OmniNavRenderBenchmark.exe --verify-em-scene` uses a **disposable copy** of the
  benchmark directory with only `["DataManager", "ElectromagneticNavigation"]`
  in the `modules` array of its `OmniNav_config.json`. It exercises the marker
  in the actual 3D workbench and checks that landmark deletion removes it
  without changing the optical tools or transform table.
- The live path targets the documented common NDI command family. A particular
  Aurora controller, network adapter, firmware, wired sensor mapping, and
  frame synchrony must be checked on the bench. Native USB/RS-232 and additional
  device families are not part of this implementation. No real device,
  patient data, robot, or clinical accuracy is verified by these tests.

See the [NDI developer software overview](https://www.ndigital.com/software/)
and [PlusLib device documentation](https://pluslib.readthedocs.io/en/latest/devices/DeviceNDI.html)
for tracker family and transport context.

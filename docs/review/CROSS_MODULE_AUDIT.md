# OmniNav Cross-Module Audit

## Scope

This is a joint review of the active Windows application, not another isolated
display or networking pass. The checks extend the earlier
[render review](../plan/UI_Render_Performance.md) and
[transport and data review](TRANSPORT_AND_DATA_HARDENING.md). Demo, generated,
and duplicate source trees are not treated as the running application. The
closed-source USB driver internals were not audited.

| Area | Changes and acceptance criteria |
| --- | --- |
| Build and packaging | Collect Qt UI/resource files only from active directories, not the ignored duplicate tree. Copy the URScript together with the application configuration. The opt-in Release benchmark registers one complete offline CTest case. |
| Startup and view configuration | Use deterministic display and transfer-function defaults for missing or malformed configuration. Validate RGB channels and normalize the configured display range before sharing it between the controls and VTK. |
| DICOM input and coordinates | Enumerate DICOM series and separate available acquisition/temporal identifiers rather than selecting a series silently. A file selection identifies its series; an ambiguous folder asks for an explicit file. The VTK 8 display bridge does not carry a direction matrix, so reject unsupported rotated/oblique DICOM geometry with a specific error rather than showing it as axis-aligned. |
| Rigid registration and sampling | Require equally sized sets of at least three finite, non-collinear pairs. Retain the previous solver for valid data. Capturing a partial set no longer publishes an underconstrained transform. Show the fit RMS and require an explicit confirmation before applying the fit. |
| UI and object state | Preserve landmark insertion order so a table row cannot silently refer to a different point. Update stores and the tool cache before notifying dependent widgets of a deletion. Release the paint observer's client data when its VTK callback is destroyed. |
| Device connection status | Report success only after UR status streaming or the stepper's initialization calls succeed. Multiple stepper controllers require an explicit serial. Limits on device count only validate the returned count; the SDK controls its own writes. No motion commands, speeds, or emergency-stop logic were changed. |
| Transport and rendering regressions | Run the existing fragmented-frame, disconnect, data ownership, camera, mask, image-switch, and render scheduling checks together with the new geometry fixtures. |

The DICOM grouping approach follows the explicit series selection in ITK's
[series reader example](https://examples.itk.org/src/io/gdcm/readdicomseriesandwrite3dimage/documentation).
The displayed residual is the fit error of the supplied pairs, not independent
target-registration accuracy.

## Reproduce

Use an independent Windows Release build with the existing Qt, VTK, ITK, and
vcpkg paths. Configure with `-DOMNINAV_BUILD_RENDER_BENCHMARK=ON`, build,
and run `ctest --test-dir <build> -C Release --output-on-failure` with the
normal Release DLL paths and an available desktop. The fixture uses generated
DICOM volumes, known rigid transforms, synthetic images, and loopback
communication. It does not connect device modules.

The complete CTest suite passed three consecutive Release runs. The CT slice
and paint hashes match the previous offline baseline. A separate normal
executable opened its main window with malformed Base configuration and missing
DataManager configuration, without opening the VTK diagnostic window. The
bundled URScript hash matches its source. No hardware connection was tested.

## Release Gates Still Open

1. **Coordinate assurance.** Supporting oblique DICOM or trusting NIfTI/NRRD
   world coordinates requires an explicit affine pipeline and a known-geometry
   phantom across image, model, landmark, tracking, and robot coordinate
   systems. A small fit residual cannot detect all mistaken correspondences.
2. **Equipment loss and shutdown.** Real tracker and UR loss, stale pose at
   motion time, USB error returns, and independent needle stop behavior require
   fault-injection tests on a non-clinical bench. A cleared host connection
   must not be interpreted as proof that a device stopped.
3. **Deployment.** An offline build using the installed dependencies does not
   establish a portable clean-checkout build. The exact custom VTK and vendor
   USB libraries still need a documented reuse or packaging arrangement.
4. **Large-workload performance.** Large real scans, mesh cut latency,
   asynchronous import/reconstruction, and live UI/device latency remain
   measured follow-ups; do not change interpolation or acquisition rates
   without correctness and hardware regression results.

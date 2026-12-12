# OmniNav UI Render Performance

## Code Map

| Area | Current responsibility |
| --- | --- |
| [Base and Display](../../SRC/Base) | Qt main window, layouts, camera and crosshair interactions, and four VTK windows. Each CT window has a base image renderer and a second layer for overlays. |
| [OmniNav](../../SRC/OmniNav.cpp) | Composes modules and connects the data, tracking, and robot panels. Handles drawing updates for CT slices, model contours, measurements, picking, and 3D slice planes. |
| [DataManager](../../SRC/Modules/DataManager/DataManager.cpp) and [Item](../../SRC/Item) | Import images and meshes, manage landmarks/tools/transforms, set window/level and opacity, and build threshold and paint overlays. `Image` owns the three reslice pipelines and the 3D volume. |
| [OpticalNavigation](../../SRC/Modules/OpticalNavigation/OpticalNavigation.cpp) and [NDICombinedWorker](../../SRC/IO/NDICombinedWorker.cpp) | The worker polls the tracker; the UI thread receives the samples, updates tool matrices, and handles registration, calibration, and point sampling. |
| [PunctureRobot](../../SRC/Modules/PunctureRobot/PunctureRobot.cpp) and [RobotWorker](../../SRC/Modules/PunctureRobot/RobotWorker.cpp) | The robot panel consumes tracking data and handles workflow state. The worker communicates with the UR arm and needle drive. The robot panel still runs some tracking-driven checks on the UI thread. |
| [ElectromagneticNavigation](../../SRC/Modules/ElectromagneticNavigation/ElectromagneticNavigation.cpp) | Reuses the optical form and has an independent asynchronous tracker connection and offline demo. Optional registered tip updates only request the 3D view. |

## Findings

- **CT scrolling:** The previous scheduler replaced the pending view list on each
  request. Two slice changes before one render could leave the earlier slice stale.
  It also waited a full timer interval for every new batch, independent of how
  long the previous render had taken.
- **CT with contours:** Each slice position event changed all three reslice
  matrices and could run an immediate three-window render before the scheduled
  render. The first pass now leaves identical matrices alone, updates cutter
  planes only where needed, and queues the affected views in a shared batch.
- **Tracked tools and 3D:** Tracking data feeds the UI, calibration/sampling, and
  robot checks. The patch changes only the redraw requested by the display
  receiver: tool actors are in 3D, so tracking does not redraw the CT views.
  An active 3D slice plane does redraw when its source slice changes, even when
  crosshairs are disabled.
- **3D volume:** The active mapper is
  [VTK's software ray caster](https://github.com/Kitware/VTK/blob/v8.2.0/Rendering/Volume/vtkFixedPointVolumeRayCastMapper.h).
  This pass deliberately keeps the mapper, CT interpolation, and rendering
  parameters unchanged. Fewer redraws do not make one volume render cheaper.
- **Other paths to measure:** Image loading and segmentation use synchronous
  processing; repeated table formatting and mesh cutting are other possible
  sources of UI stalls. Source inspection identifies candidates, not their
  relative cost on real workloads.

## Release Measurements

The isolated benchmark enabled only DataManager, used a 1280 x 840 window and
the local Qt 5.14.2 / VTK 8.2 build, and generated an anisotropic 256 x 240 x 144
CT-like volume and a 75,840-triangle surface. Both versions used the same
fixtures and the same nominal 16 ms input timer, with crosshairs off for the
scroll scenarios. Results are medians across three separate process runs.

| Metric | Before | After |
| --- | ---: | ---: |
| VTK renders for 48 axial scroll inputs, contour off | 21 | 46 |
| Time to process 48 axial scroll inputs, contour on | 2,084 ms | 962 ms |
| Extra coronal + sagittal renders during contour scrolling | 96 | 0 |
| Axial VTK render p95, contour on | 24.02 ms | 19.43 ms |
| Time for 12 consecutive 3D volume renders during camera rotation | 349 ms | 342 ms |
| CT renders from one synthetic tracking display signal | 3 | 0 |

The before/after raw reslice SHA-256 hashes matched in all three orientations.
The new scheduler drew both views in a two-slice burst and refreshed the 3D
slice plane when its source slice moved. Contour appearance and threshold/paint
overlay axes passed the regression checks. The small 3D volume timing difference
is within run-to-run variation; there is no demonstrated per-frame speedup
for the volume mapper.

These timings measure VTK render calls and event processing, not frames shown on
the monitor or device-to-screen latency. No tracker, robot, or patient data was
used, and the three runs do not establish results for other hardware or cases.

## Second Pass: Display Work

The comparison below uses the first-pass implementation as the baseline. Each
scenario submits 24 identical actions at a nominal 16 ms interval while the
3D volume is visible. Times are medians of three Release runs. They measure
how long the event loop took to accept all inputs, not monitor presentation.

| Scenario | Before | After | 3D redraws before / after |
| --- | ---: | ---: | ---: |
| Adjust CT window range | 1,035 ms | 391 ms | 23 / 0 |
| Adjust threshold preview | 1,097 ms | 405 ms | 12 / 0 |
| Repeat the same paint stroke | 920 ms | 388 ms | 12 / 0 |

- CT window changes no longer rebuild the volume transfer functions unless the
  volume range also changes. Active 3D slice planes still receive CT window
  changes because they use those colored slices.
- The threshold preview uses a cached nearest-neighbor reslice and classifies
  only the visible 2D pixels. A stencil keeps out-of-volume pixels transparent
  even when the threshold includes zero. Before this change, moving to another
  slice after changing the threshold could leave the preview sampling the old
  slice. The three masks now match an independently computed full-volume
  threshold followed by reslicing. The full-volume reconstruction path is
  unchanged.
- Strokes that add no voxels no longer invalidate or redraw the mask; a changed
  labelmap is rendered on demand. Its tested slice hash is unchanged.
- A single-pane layout draws only the visible pane. Restoring the four-pane
  layout refreshes every pane. Switching images no longer renders partially
  updated scenes or pumps Qt events between modifications. The test saw one
  render per pane, correct actor replacement, and a valid threshold preview
  for the new image.
- Mesh, point, and tracked-tool insertion no longer renders the scene before
  the queued refresh. The tracking table uses read-only cache lookups without
  copying or detaching the maps. Device polling, registration, calibration,
  robot state checks, and motion commands were not changed.

The GPU probe on AMD Radeon Graphics rendered the same 12 camera steps in a
median of 80 ms versus 279 ms on the CPU mapper, including completion waits
but excluding first upload. Both captures contained volume pixels and their
hashes differed. That result demonstrates a performance opportunity, not
rendering equivalence: the default CPU mapper stays in place.

### Remaining Findings

| Area | Evidence and next decision |
| --- | --- |
| Volume and layout | The first 3D render after switching images can still take over 100 ms in this fixture. Layout restore also produces some native Qt/VTK redraws outside the app scheduler. A mapper change needs comparison of alignment, occlusion, and artifacts, not just render time or one frame hash. |
| Mesh contours | A changed slice still runs the existing cutter for each visible mesh in the affected view. Profile several large meshes before adding a bounded cache. Require exact invalidation on geometry changes and avoid replacing the cutter with a non-equivalent algorithm. |
| Loading and reconstruction | DICOM/ITK reading, mesh import, and 3D reconstruction remain synchronous. Moving work to a worker requires explicit cancellation and ownership of results; keep Qt widgets and the OpenGL context on the GUI thread. The tested faster image switch is not a faster file decoder. |
| Live tracking | No real tracker timing was measured. Split acquisition-to-UI queue delay from drawing or table refresh before considering further changes. Do not drop updates used by sampling, calibration, visibility, or robot checks. |

## Reproduce

Configure a separate Release build with the same Qt, VTK, and vcpkg settings as
the normal build, adding `-DOMNINAV_BUILD_RENDER_BENCHMARK=ON`. Build and run
`render-benchmark/Release/OmniNavRenderBenchmark.exe --verify --verify-next --verify-camera`
inside that build directory, with the normal Release DLL paths and an
available Windows desktop. The camera check keeps VTK diagnostics on and
verifies that image loading, image switching, and camera reset do not emit a
parallel view-up warning. Omit the verification flags to collect baseline
timings without requiring the optimized behavior. Run with `--probe-volume`
instead for an isolated CPU/GPU timing and framebuffer comparison. To reproduce
the baseline, build the benchmark entry point and DataManager-only JSON with the
display sources from before the pass of interest.

The benchmark creates its own temporary image and mesh. It exits before
constructing the application window if its configuration enables any module
other than DataManager. The normal executable and its configuration are not
overwritten by the benchmark.

## Next Steps

1. **Profile representative offline cases.** Use a de-identified or phantom
   dataset with typical and large CT/mesh sizes. Record layout, viewport pixels,
   OpenGL renderer, and whether volume, crosshairs, contours, and overlays are on.
   Keep import time separate from interaction. Measure rendered frames, input to
   render/presentation latency, and UI stalls (median and p95), not just averages.
2. **Compare the CPU and GPU volume paths.** Run a separate opt-in trial before
   changing any default. Check OpenGL capabilities and texture limits, keep a CPU
   fallback, and compare the same cameras, transfer functions, sampling settings,
   and volume/mesh occlusion. Include integrated-GPU and remote-desktop setups.
   Check for visual artifacts and compare p95 times, not just the fastest run.
3. **Measure the tracking path separately.** Use replay or a non-clinical bench
   to distinguish device acquisition, GUI queue delay, display-only work, and
   presentation. Refresh tables less often only if the data warrants it. Do not
   drop or throttle samples consumed by calibration, sampling, or robot checks.
   Verify visibility loss and recovery, transforms, and UI responsiveness before
   any bench rollout. Offline results do not validate hardware timing.

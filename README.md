# OmniNav

**A Windows research workstation for medical image visualization, optical and electromagnetic navigation, and robotic puncture development.**

![Windows x64](https://img.shields.io/badge/Windows-x64-2454A4)
![C++20](https://img.shields.io/badge/C%2B%2B-20-2454A4)
![Qt](https://img.shields.io/badge/Qt-5.14.2-277A5B)
![VTK](https://img.shields.io/badge/VTK-8.2%20custom-A65B22)

![OmniNav showing its classic toolbar, data panel, three CT slice views, and a 3D view](docs/assets/omninav-classic-glass.png)

*OmniNav running with a generated CT-like volume and surface mesh. No patient data or connected hardware is shown.*

The [control style guide](docs/review/UI_CONTROL_THEME.md) shows the original palette and the shared sizes used across the workstation.

[What it does](#what-it-does) · [How it fits together](#how-it-fits-together) · [Build and run](#build-and-run) · [Verify the build](#verify-the-build) · [Known limits](#known-limits)

> **Research and bench use only.** The offline tests do not establish clinical accuracy, robot safety, or reliable stopping after a connection loss. Do not use this repository as a patient-facing navigation or control system.

## What it does

| Area | Available in the application |
| --- | --- |
| **CT and 3D viewing** | Axial, coronal, sagittal, and 3D views; single-pane and four-pane layouts; crosshair modes; slice scrolling; window/level and volume controls; camera reset. |
| **Image and model overlays** | View surface meshes with a volume, project mesh contours onto CT slices, show slice planes in 3D, and inspect picked positions or distances. |
| **Segmentation tools** | Threshold preview, paint overlays, and surface reconstruction. Preview changes do not replace or resample the source CT volume. |
| **Data management** | Import images and meshes; organize landmarks, tracked tools, and coordinate transforms; import/export landmark and transform JSON. Invalid coordinate files are rejected before adding entries. |
| **Optical navigation** | NDI Combined API connection and tool tracking, point sampling, landmark-based rigid registration, and tool calibration. Device and firmware compatibility require bench verification. |
| **Electromagnetic navigation** | An independent Aurora-compatible TCP/IP path and offline demo, with sensor readout, pivot calibration, point sampling, CT registration, and an optional 3D tip marker. Live hardware compatibility requires bench verification. |
| **Robot and end effector** | **PunctureRobot** has two tabs in the same sidebar: **Robot arm** (UR RTDE) and **End effector** (independent STM32 COM bench). The CT and 3D views remain usable. The legacy USB PWM driver is a separate build option. |

The [electromagnetic navigation guide](docs/plan/ELECTROMAGNETIC_NAVIGATION.md)
explains the offline demo, the matching optical-style sidebar, and the limits of the live TCP/IP path.

![Electromagnetic navigation in the OmniNav workbench, with synthetic CT and a cyan demo tip](docs/assets/electromagnetic-navigation.png)

### Save and reopen a workspace

1. Finish any active paint, threshold or measurement session. Use the **disk icon** on the main toolbar to save a local `.omnw` file.
2. Start with an empty scene, before using any device controls. Use the **file icon** (not the folder icon) to open the workspace.
3. The file embeds normalized CT voxels, mesh geometry (including previously unsaved reconstructions), landmarks and their appearance. It restores the active image, slice positions, display ranges, cameras, layout and 3D opacity without reading the original image or mesh paths.

A workspace is not a backup of the original DICOM study. It can contain patient names and original path labels; it is not anonymized. Keep it on an appropriate local drive. Device connections, motion commands, optical tools and named transforms are not restored. An occupied scene is not silently replaced. See the [format and limits](SRC/Utils/WorkspaceActions.md).

The **gear** opens display settings. The slider above the 3D view changes only volume opacity; the three CT sliders still scroll slices. Calibration and robot shortcuts open their respective panels without connecting to a device. The main toolbar retains its original artwork, the viewers use blue, the two-row tools use black, and the data tabs retain their red Add, Delete and Export icons.

### Robot controls

For manual arm motion, choose **PunctureRobot → Robot arm → Manual control**.
The 12 existing buttons jog along or around the three robot base axes while
held. See the [manual arm jog guide](docs/plan/ARM_MANUAL_JOG.md) for readiness,
stop behavior, the matching robot script and the limits of offline testing.

Choose **PunctureRobot → End effector**. Select the intended port and click
**Connect** to read the controller state. A verified connection turns the
button green. **Manual jog** independently moves the screw or belt while its
direction button is held (v3 firmware). The limit per press is grouped with
its axis name. **Sequence** shows the plan, settings
and start button (v2 or v3). Switching modes never starts motion and requires a
fresh confirmation. **Stop** stays in the same place. See the [COM guide](docs/plan/DUAL_AXIS_COM.md)
for the two wiring profiles, travel limits and independent power cut-off.

![Manual jog: verified green connection and separate screw and belt controls](docs/assets/end-effector-sidebar.png)

![Sequence mode: same stop position with a plan preview and editable settings](docs/assets/end-effector-sequence.png)

*Native Windows application shell and production panel with synthetic CT,
mesh and simulated port COM42. No hardware is connected in this preview.*

### Data formats

| Data | Accepted inputs | Things to know |
| --- | --- | --- |
| Images | DICOM series folder or a `.dcm` member; NIfTI (`.nii`, `.nii.gz`); NRRD; MetaImage (`.mhd`, `.mha`) | If a DICOM directory contains multiple series/acquisitions, select a file belonging to the intended series. The reader will load that series, not just that slice. The current display bridge rejects unsupported rotated or oblique DICOM geometry rather than flattening it into axis-aligned coordinates. |
| Surface meshes | STL, OBJ, PLY, legacy VTK PolyData, VTP, and BYU (`.g`) | Keep the mesh and image in a documented common coordinate frame. Importing both does not register them. |
| Landmarks and transforms | JSON objects with a `Landmark` or `Transform` key | A landmark group stores ordered coordinate triples. A transform stores a numeric 4 × 4 matrix. The current files do not encode enough metadata to establish frame identity or units by themselves. |
| Optical tools | NDI SROM (`.rom`) | Tool definitions are hardware inputs; they are not medical images or surface meshes. |

Example file shapes (illustration only; these are not a calibration):

```json
{
  "Landmark": {
    "Reference": [[0, 0, 0], [12, 0, 0], [0, 10, 0]]
  }
}
```

```json
{
  "Transform": {
    "ExampleIdentity": [[1, 0, 0, 0], [0, 1, 0, 0], [0, 0, 1, 0], [0, 0, 0, 1]]
  }
}
```

## How it fits together

```mermaid
flowchart LR
    subgraph DESKTOP["Qt desktop application"]
        UI["OmniNav / Base<br/>Layouts, tools, and view scheduling"]
        DM["DataManager<br/>Images, meshes, landmarks, tools, transforms"]
        VIEW["VTK views<br/>Axial · Coronal · Sagittal · 3D"]
        OPT["OpticalNavigation<br/>Sampling, registration, calibration"]
        ROB["PunctureRobot<br/>Research workflow panel"]
        DM -->|"CT / mesh / overlay updates"| UI
        UI -->|"Queued redraw of affected views"| VIEW
        OPT -->|"Tracked poses and confirmed transforms"| UI
        OPT -->|"Tracking data"| ROB
    end
    subgraph WORKERS["Background I/O"]
        NDI["NDICombinedWorker"]
        RW["RobotWorker"]
    end
    NDI -->|"Tool samples"| OPT
    ROB <-->|"Commands and feedback"| RW
    TRACKER["NDI tracker"] <-->|"Combined API"| NDI
    RW <-->|"RTDE"| UR["UR controller"]
    ROB <-->|"Independent COM bench: v2 sequence / v3 jog and sequence"| MCU["STM32 end effector"]
```

- **Display path:** image/mesh objects provide VTK pipelines. The UI batches redraw requests and skips hidden panes rather than refreshing every window for every change.
- **Tracking path:** the NDI worker reads device responses. The navigation panel uses the samples for visualization, sampling, and calibration. The robot panel also consumes tracking data; display optimization must not thin or reorder that stream.
- **Robot path:** `RobotWorker` owns UR I/O. The embedded COM panel uses a separate serial session; opening the tab or connecting does not start motion. A lost link is not proof of a physical stop.
- **Geometry path:** rigid registration requires at least three finite, non-collinear pairs with equal counts. Pairs are matched in the selected order. OmniNav shows the fit RMS in input units and asks before applying the result. A small fit RMS does not prove the pairs or coordinate frames are correct.

### Repository map

| Where | What to find there |
| --- | --- |
| [`SRC/main.cpp`](SRC/main.cpp), [`SRC/OmniNav.cpp`](SRC/OmniNav.cpp), [`SRC/Base/`](SRC/Base) | Application entry, module wiring, Qt/VTK windows, camera handling, and redraw scheduling. |
| [`SRC/Item/`](SRC/Item), [`SRC/Modules/DataManager/`](SRC/Modules/DataManager) | Image and mesh objects, landmark/transform data, import and export, and segmentation UI. |
| [`SRC/Modules/OpticalNavigation/`](SRC/Modules/OpticalNavigation), [`SRC/IO/`](SRC/IO), [`SRC/CombinedAPI/`](SRC/CombinedAPI) | Optical navigation, NDI acquisition worker, and active transport/parsing code. |
| [`SRC/Modules/PunctureRobot/`](SRC/Modules/PunctureRobot), [`SRC/NewUrAPI/`](SRC/NewUrAPI) | Robot panel, worker, RTDE client, and runtime URScript. |
| [`tests/`](tests) | Hardware-free Release benchmark and regression suite. |
| [`docs/`](docs/README.md) | Performance measurements, audit findings, and release gates. |

The `SRC/CombinedAPIsample/` directory is the separate vendor sample, not the NDI code entry point of the Windows application.

## Build and run

### Prerequisites

The checked setup is **Windows x64**, **Visual Studio 2022 (MSVC, Desktop development with C++)**, **CMake 4.2.1**, and **C++20**. The project declares CMake 3.28 as its minimum. The paths below are placeholders; point them to your installed x64 dependencies.

| Dependency | Build notes |
| --- | --- |
| Qt | Qt **5.14.2** x64 MSVC build. CMake needs Widgets, Network, Core, Gui, and SerialPort. |
| VTK | The verified build uses the project's **custom VTK 8.2.0** x64 Release installation with Qt/OpenGL support. A stock VTK build or different version is not a verified drop-in replacement. |
| ITK, Eigen, Boost, spdlog | Supplied via vcpkg in the verified build. ITK **5.4.x** must provide the Common, IOImageBase, IOGDCM, IONIFTI, and ImageIntensity components. |
| USB SDK (legacy only) | With `-DOMNINAV_ENABLE_COM_EFFECTOR=OFF`, the target links `librockmong.lib` from `SRC/Modules/PunctureRobot/drivers/libs/windows/x86_64/`. The vendor binaries are **not included in Git**; use an authorized x64 SDK copy. The default COM build does not require this SDK. |

Linux and a clean Windows machine without the matching Qt/VTK runtime have
not been verified. Only the legacy USB PWM build requires the external USB SDK.

### Configure and build Release

Run from the repository root in PowerShell. Adjust the first three paths before configuring.

```powershell
$Vcpkg = 'C:/dev/vcpkg'
$Qt    = 'C:/dev/Qt/5.14.2/msvc2017_64'
$Vtk   = 'C:/dev/VTK-8.2.0/install/release'

cmake -S . -B build/app -G 'Visual Studio 17 2022' -A x64 `
  "-DCMAKE_TOOLCHAIN_FILE=$Vcpkg/scripts/buildsystems/vcpkg.cmake" `
  "-DQt5_DIR=$Qt/lib/cmake/Qt5" `
  "-DVTK_DIR=$Vtk/lib/cmake/vtk-8.2"
cmake --build build/app --config Release
```

The executable is `build/app/Release/OmniNav.exe`. A successful build copies the JSON configurations, applicable legacy USB DLLs, and `URScript.script` beside it. Keep application-local device settings out of commits. For matching STM32 firmware, port setup and the bench acceptance procedure, see the [dual-axis COM guide](docs/plan/DUAL_AXIS_COM.md).

### Start with no devices

For a **separate, offline viewer build**, set the generated `OmniNav_config.json` beside the executable to the following. This enables the Data Manager without constructing the optical or robot module. Do not overwrite the configuration of an existing bench installation.

```json
{"modules": ["DataManager"]}
```

Then launch with the same runtime libraries used at build time:

```powershell
$env:PATH = "$Qt/bin;$Vtk/bin;$Vcpkg/installed/x64-windows/bin;$env:PATH"
$env:QT_PLUGIN_PATH = "$Qt/plugins"
& 'build/app/Release/OmniNav.exe'
```

1. Select **DataManager** in the module menu.
2. Import a synthetic or de-identified image. If a DICOM folder is ambiguous, select a file from the desired series.
3. Double-click the image row to display it. Move the slice sliders, adjust window/level, and try changing the layout.
4. Import a mesh from the same known coordinate frame to inspect its 3D surface and projected contours. Use the paint and threshold controls only on the currently displayed image.

### Runtime files

| File beside the executable | Role |
| --- | --- |
| `OmniNav_config.json` | Enabled modules. The offline benchmark ships with DataManager only. |
| `Base_config.json` | View colors, crosshair display, and camera preferences. |
| `DataManager_config.json` | Window/level defaults, volume appearance, and display presets. |
| `OpticalNavigation_config.json` | Device and sampling settings for an authorized tracker setup. |
| `PunctureRobot_config.json` | Bench-specific device identity, transforms, and motion settings. Do not substitute settings from another setup. |
| `URScript.script` | Runtime script copied from `SRC/NewUrAPI/` by the build. |

## Verify the build

Create a **separate** Release build directory with the benchmark enabled, using the same dependency variables and runtime paths as above.

```powershell
cmake -S . -B build/offline-audit -G 'Visual Studio 17 2022' -A x64 `
  "-DCMAKE_TOOLCHAIN_FILE=$Vcpkg/scripts/buildsystems/vcpkg.cmake" `
  "-DQt5_DIR=$Qt/lib/cmake/Qt5" `
  "-DVTK_DIR=$Vtk/lib/cmake/vtk-8.2" `
  -DOMNINAV_BUILD_RENDER_BENCHMARK=ON
cmake --build build/offline-audit --config Release
ctest --test-dir build/offline-audit -C Release --output-on-failure
```

The audit requires a Windows desktop with OpenGL. It generates its own test images, meshes, DICOM series, and JSON files. Network checks are local loopback only. The general benchmark requires Data Manager only; the separate EM scene test accepts Data Manager and only the EM module, and uses its offline demo without connecting to hardware.

| Check | What it verifies offline |
| --- | --- |
| DICOM selection and registration | Single and selected series load as expected; ambiguous folders and unsupported oblique data are rejected. The test recovers a known rigid transform and rejects invalid point sets. |
| Display correctness | Slice pixels and paint mask hashes; threshold preview against a full-volume reference; redraw targets; image switch and deletion; contour lifecycle; valid camera reset with no parallel-view-up warning. |
| Transport and imports | Fragmented and consecutive frames, invalid lengths, byte order and disconnect handling; malformed numeric JSON does not partially update the project. |
| Workspace controls | The production end-effector panel appears inside the main window alongside four populated imaging views. Port selection, buttons and feedback can be tested without hardware; see the [COM and UI review](docs/review/COM_AND_UI_REVIEW.md). |

### Performance examples

Representative measurements from synthetic tests, not clinical benchmarks or monitor FPS. These are before/after medians over three Release runs **within each test**.

| Scenario | Before | After |
| --- | ---: | ---: |
| 48 axial slice updates with model contours enabled | 2,084 ms | 962 ms |
| 24 CT window-level updates with the 3D volume visible | 1,035 ms | 391 ms |
| 24 threshold-preview updates | 1,097 ms | 405 ms |
| 24 attempts to repaint the same location | 920 ms | 388 ms |

The default 3D volume mapper remains CPU-based. The isolated GPU probe was faster on the tested Radeon system, but its output was not pixel-identical. Those results did not justify switching the default. See the [performance report](docs/plan/UI_Render_Performance.md) for the fixtures and measurement limits.

## Known limits

| Gate | Current status |
| --- | --- |
| **Coordinates across modalities and equipment** | Not fully validated. Oblique DICOM is deliberately not accepted by the current bridge. Correct alignment among image, mesh, landmarks, tracker, and robot frames needs a known-geometry phantom. |
| **Motion safety and disconnects** | Not validated by this suite. UR link loss, tracker loss, stale feedback, USB failures, and independent needle stop behavior need physical, non-clinical fault testing. |
| **Network boundary** | Keep hardware interfaces on the intended isolated equipment network. Transport validation does not add peer authentication or encryption. |
| **Deployment and responsiveness** | The verified build uses the installed Windows dependency set. Large-scene performance, portable packaging, and other toolchain/OS combinations remain unverified. |

See the [cross-module audit](docs/review/CROSS_MODULE_AUDIT.md) and [transport and data hardening notes](docs/review/TRANSPORT_AND_DATA_HARDENING.md) for the remaining checks.

## Troubleshooting

| Symptom | First check |
| --- | --- |
| CMake cannot find Qt or VTK | Check `Qt5_DIR` and `VTK_DIR`; both must point to the CMake package directories of the intended x64 builds. Configure a fresh build directory after changing either. |
| Legacy build cannot find `librockmong.lib` | Supply the authorized Windows x64 vendor SDK at the expected path, or build with `-DOMNINAV_ENABLE_COM_EFFECTOR=ON` for the STM32 COM variant. |
| Qt plugin or DLL startup error | Use the same Qt/VTK builds at runtime. Ensure the `platforms/qwindows.dll` plugin exists in the matching Qt plugin tree. |
| DICOM folder has several sequences | Select a member of the intended series instead of the folder. Do not bypass geometry checks to make an unsupported scan appear axis-aligned. |
| A legacy executable opens a white VTK output window | Verify which executable is actually being launched, then rebuild the current source. The current startup config routes VTK diagnostics to the console and the camera path checks view-up before reset. |
| Registration does not apply | Check equal point counts, non-collinear points, intended order, and frame/units. A fit requiring confirmation is not automatically published. |

## Contributing and license

Use [GitHub Issues](https://github.com/Haitao-Lee/OmniNav/issues) for reproducible bugs and proposals. Include the commit, build versions, and a synthetic or de-identified reproduction. Do not post patient data, private device configurations, or credential material. Changes that affect transforms, protocol handling, or motion require focused regression tests and must state their verification limits.

No repository-wide license file is present. Third-party code has its own terms, including the [ndiapi license](SRC/ndicapi/LICENSE) and [NDI sample terms](SRC/CombinedAPIsample/license.txt). Check applicable permissions before reusing or redistributing source or vendor binaries.

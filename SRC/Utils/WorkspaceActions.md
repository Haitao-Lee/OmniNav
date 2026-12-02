# OmniNav workspace (.omnw), version 1

Use **Save workspace** to write a single local file. **Open workspace or data file** recognizes the extension; other data files still use Data Manager's normal import logic. A workspace is an editable visualization scene, not an acquisition archive, treatment plan, or device session.

| Included | Scope |
| --- | --- |
| Images | In-memory scalar voxels, scalar type, extent, origin, spacing, patient name/age held by OmniNav, orientation label, and source label. Loading uses the embedded normalized volume directly. It never follows the label or applies the RAS conversion again. This does not preserve the original DICOM files or full DICOM headers. |
| Models | Embedded VTK polydata, including reconstructed models without a source file, plus name, orientation, source label, actor matrix, RGB, opacity and visibility. |
| Landmarks | Ordered group names, full-precision stored world coordinates (not rounded table text), orientation, radius, RGB, opacity, visibility and actor matrix. |
| Viewer | Displayed versus selected image, image checkboxes and actor visibility, slice positions, 2D/3D intensity windows, volume transfer profile and opacity multiplier, volume visibility, background colors, layout/maximized view, four cameras, crosshairs, model contours and slice planes. |

**Not included:** tools/ROMs, named transforms, tool bindings, calibration, robot targets, device addresses, tracker connections, serial ports, commands or live sampling. Interaction modes and temporary overlays are not a substitute for a finished mesh; finish painting, threshold reconstruction or measurement before saving. Background colors/layout/opacity in Settings apply on OK only; they do not change device configuration. Files may contain identifying labels, paths and voxels; they are not anonymized or encrypted.

## Opening safely

- Open into an empty scene, before starting any device session. A scene containing even just tools, transforms, or landmarks is not replaced. After a connection or tracking attempt, use a fresh OmniNav session. A failed/disconnected attempt does **not** clear the safety latch.
- The host's normal toolbar lock still applies. Workspace open never tries to stop motion, disconnect, reconnect, poll a port, or start a hardware module. Imported landmark-list updates do not fire device-module combo-box actions.
- The file is versioned, size-bounded and integrity checked. The reader decodes and validates all items before registering the first one. Missing external source files are fine: labels are provenance, not links. Missing embedded data is an error.
- Saving stages output beside the destination; replacing it uses Qt's atomic commit with direct-write fallback disabled. The chooser confirms replacement. A missing scene asset, unsupported value or failed write does not replace the last file.
- Version 1 targets little-endian, single-component, axis-aligned volumes and this application's VTK PolyData scenes. Limits: 16 MiB manifest, 2 GiB per raw volume, 512 MiB per serialized mesh, 8 GiB per workspace. Unsupported configurations fail instead of silently converting or clamping.

## Offline verification

The dedicated CTest is `OmniNav.WorkspaceActions`; the benchmark switch is `--verify-workspace`. Its dispatcher requires the **DataManager-only** configuration and runs before adding the benchmark's regular synthetic image. It checks embedded geometry, pixel values, landmark precision, appearance, opacity synchronization, corrupt/missing input, unchanged previous files, and refusal to merge with a populated scene or a simulated device-use latch. No real devices are used.

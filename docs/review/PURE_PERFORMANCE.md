# Same-output performance checks

The performance pass used the COM desktop checkout and Release builds on Windows.
No robot, real optical tracker, firmware, patient data, or motion command was involved.
The functional workspace and icon changes are separate from these measurements.

| Change | What remains the same |
| --- | --- |
| Apply the paint sphere by clipped X spans in a byte labelmap; release the detached overlay after painting. | Integer sphere, rounding, affected voxels, and notification only when a voxel actually changes. |
| Keep the finished output of the one-shot mesh filters instead of copying all points and cells. | RAS transform, marching-cubes settings, ordering, normals and scalar data. |
| Release the original RAS volume before the second flip, reuse the slice axes matrix, and read projection geometry once. | Both VTK flip passes, origin calculations, interpolation, camera, and sampling. |
| Check optical response CRCs directly against the received bytes. | Both CRC checks, packet parsing, frame order, timing policy, and disconnect paths. |
| Stop DICOM folder detection at the first matching file; borrow the transform for JSON export. | Matching filters, import order, JSON formatting and numeric values. |

On the synthetic 256 x 240 x 144 volume, the paint test compares every one of
8,847,360 bytes with an independent voxel-by-voxel implementation. For 1,024
strokes the old code measured 10.69 ms on first application and 12.41 ms on
repeat (median of seven passes). Two optimized runs measured 1.91-2.69 ms on
first application and 0.91-1.63 ms on repeat. The same 900 first-pass change
notifications were observed; repeating produced none. These are brush timings,
not screen FPS. A VTK weak reference confirmed the mask was retained after
finishing in the baseline and released after the change. This is object
lifetime evidence, not a measurement of whole-process working set.

Three orthogonal slice hashes, the paint overlay, the complete labelmap, and
the serialized RAS, paint and threshold meshes matched the pre-change run.
The audit also checks RAS origin, spacing, extents and every voxel against a
two-pass reference, checks JSON export bytes, and exercises CRC bounds and errors.
Use the Release CTest cases `OmniNav.PurePerformance` and `OmniNav.OfflineAudit`
in the render-benchmark build. The application build has independent simulated
arm and COM tests. Timings are informational; correctness checks are pass/fail.

## Workspace I/O follow-up (2026-12-03)

Baseline: `b5f8054`, with the same opt-in benchmark added to both builds.
Run `OmniNavRenderBenchmark.exe --bench-workspace` from the isolated Release
audit directory. The fixture is a 512 x 512 x 192 signed-short image and a
synthetic sphere. No patient files or devices are needed. Each run uses a
fresh process and temporary directory. Results below are medians of three
runs per build on this Windows workstation.

| Measurement | Before | After |
| --- | ---: | ---: |
| Save the scene | 1,928 ms | 780 ms |
| Read, verify and decode (before UI reconstruction) | 2,094 ms | 857 ms |
| Process peak working set during the benchmark | 688.71 MiB | 643.51 MiB |
| File size | 128,686,750 bytes | 128,686,750 bytes |

All six files had SHA-256
`2543b37e947773643a4f79fb46cdca9c0a2d94bce6791663fc3030e3c1712a55`.
The test checks every voxel after reading and hashes the complete file outside
the timed intervals. The peak includes Qt, VTK, fixture creation and readback;
it is not an estimate of steady-state memory or rendering speed.

Large blocks use Windows SHA-256 when available, with Qt as the fallback.
The file layout, checksums, validation and atomic replacement are unchanged.
On VTK 8 the XML reader and writer reuse their own mesh buffers instead of
copying entire serialized strings. Qt checks the XML through a read-only
buffer. Other VTK versions retain the public string APIs and were not timed.
The regular workspace test compares a large block against Qt's digest and
rejects an altered voxel, a damaged footer, truncated input and trailing data.

## Image lifetime and interactive work

- Switching from A to B with the 3D planes hidden used to leave A connected
  to the hidden plane mappers. The last threshold reconstruction and disabled
  preview could also retain A after its row was deleted. The regression test
  reproduced this with a VTK weak pointer. It now checks release after deletion,
  retention of the existing mesh and a fresh reconstruction on B. It compares
  rendered meshes at the same stage because the first render adds VTK metadata.
- Brush picking checks one actor instead of copying the actor list for every
  mouse event. A compile-time table gives the exact integer sphere widths.
  Stroke timing, radius, coordinate mapping and notification rules are unchanged.
- The optical receiver looks up each handle once without detaching the shared
  map. The table takes only the three displayed rows of the chosen transform.
  A synthetic frame checks the position, tooltip, handle and numeric error text.
  No polling interval, packet format, frame ordering or motion logic changed.

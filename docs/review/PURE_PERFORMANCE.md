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

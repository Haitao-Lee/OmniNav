# Workstation controls

The reference is the [original Windows capture](../assets/omninav-synthetic.png),
not a new purple picked by eye. The shell uses RGB (77, 77, 115). Across
the button face the original wash is RGBA (77, 77, 115, 136) over charcoal
(50, 50, 50). In the native capture this appears as RGB (64, 64, 84).
Silver top and bottom edges and a shallow highlight are reserved for primary
commands, data tools and selectors. The five icon-only toolbar shortcuts,
the three tools in each viewer, and table visibility icons have no painted
tile, even when checked or disabled. Hover brightens the glyph; pressing
slightly insets it. Keyboard navigation alone shows a focus outline. No
backdrop blur or CT/3D framebuffer sampling is used.

| Control family | Height | Corner radius | Icon size |
| --- | ---: | ---: | ---: |
| Main toolbar | 40 | 15 | 34 |
| Data tools | 44 | 18 | 38 |
| CT/3D view tools | 28 | 10 | 24 |
| Actions, including Start, Stop and jog | 36 | 15 | 22 for text actions; 13 x 19 for inline direction arrows |
| Refresh alongside Connect | 36 | 14 | 30 |
| Table visibility and color controls | 24 | 9 | 20 for visibility |
| Form fields | 32 | 13 | Native field arrows |
| Collapsible section headers | 30 | 12 | 18 |

All sizes are logical pixels. The five main toolbar buttons and their two
selectors share a baseline; each action row keeps its height as state changes.
The typeface remains Microsoft YaHei UI at 9 pt. The top toolbar uses the
original artwork, viewer actions use the original blue, and Add, Delete and
Export use the red PNGs on every data tab. Only the ten buttons in the
DataManager tool palette have pure black artwork with no outline, highlight
or shadow. Disabled palette glyphs use reduced alpha rather than another ink.
A brush means paint, a ruler means distance, a cube means mesh volume, and
crossed planes mean slice planes. Unused transparent margins are removed before scaling.
Device-pixel variants are cached, not recomputed while rendering images.

Each [viewer strip](../assets/viewer-toolbar.png) shows a thin rail and thumb
with two unboxed arrows. Only painting is customized: the underlying
28-pixel-high scrollbar retains Qt's drag, arrow, page, wheel and keyboard
handling. The axial, coronal and sagittal controls keep their slice mappings.
The 3D slider is for volume opacity, not mesh transparency or slice position.

Across the five data tables the header retains the original purple. Body rows
alternate between charcoal tones and selections are slate blue, even when
the table loses focus. Row colors follow visual order rather than changing
stored items. The [table preview](../assets/data-table-states.png) uses the
actual image-table form with four illustrative phantom entries; these are
not extra volumes loaded into the workspace.

Verified connections remain green, pending connections amber, and the
enabled end-effector Stop red. User-selected mesh, landmark, tool and
background swatches retain their actual data color. The volume switch uses
its original green instead of borrowing the selection color.

See the [current workspace](../assets/omninav-classic-glass.png) and the
[end-effector controls](../assets/end-effector-sidebar.png). Both are native
Windows captures with synthetic data and no connected hardware.

The [arm jog pad](../assets/classic-arm-controls.png),
[optical connection controls](../assets/classic-optical-controls.png) and
[welcome actions](../assets/classic-welcome-controls.png) show the same
rules on the real Designer widgets without starting their device workers.
At 100%, 125% and 150% scaling, the offline audit checks the seven forms,
the COM panel and live table cells. It compares rendered button colors on
two backdrops, visible icon bounds and native icon colors, not just the
sizes or color strings in the stylesheet.

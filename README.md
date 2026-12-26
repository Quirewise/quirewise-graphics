# Quirewise Graphics

Version 0.1.0 / ABI 1 · Apache-2.0 · pure C11 + libm · no external packages, I/O or global state.

The original shading math is allocation-free. The additive display-list slice
owns memory through explicit create/destroy APIs. The public interface includes the following operations.

The header additionally provides `qgr_ramp_color_inline` and
`qgr_shading_color_inline` with identical arithmetic; exported functions
delegate to them and the SDK Graphics-on shading paths use the inline
selector. These header-only helpers do not increase the exported ABI.

- `qgr_ramp_color`: ordered stop interpolation, duplicate-position and
  extrapolation/fallback rules inherited from the SDK.
- `qgr_shading_color`: shared choice between ramp evaluation and linear
  endpoint-colour fallback used by axial and radial shading paint.
- `qgr_axial_parameter`: normalized axial gradient parameter with separate
  extend endpoints and zero-length guard.
- `qgr_radial_parameter`: quadratic/linear radial shading parameter with
  root selection, extend handling and degenerate guards.
  Both axial/radial evaluators also have header-only `_inline` forms with
  identical arithmetic; exported functions delegate and SDK Graphics-on
  sampling uses the inline forms.
- `qgr_gouraud_triangle`: barycentric interpolation of per-vertex RGB at one
  device sample with signed-area inclusion, bounded degenerate guard and
  winding-independent colour weights. Header-only
  `qgr_gouraud_triangle_inline` carries the same arithmetic and is used by
  the SDK Graphics-on path.
- `qgr_stroke_side` / `qgr_stroke_outline`: inherited stroke side tracing
  with miter trimming, round joins and closure; outline emits forward then
  reverse sides through a cancellation-aware callback. Fill, stroke
  expansion to pixels, hairline transform and painting remain outside.
- `qgr_stroke_side_write` / `qgr_stroke_outline_write`: callback-free
  bounded-write forms using caller-owned storage, returning the complete
  vertex count while storing a leading prefix if capacity is short.

## Device-independent display list

Header [`include/quirewise/graphics/display_list.h`](include/quirewise/graphics/display_list.h)
adds an opaque `QgrDisplayList` builder/snapshot and a shared image resource
table. It contains no PDF, view, font, codec or device types:

- builder state covers transform, fill/stroke RGB, fill/stroke alpha, line
  width and the 16 separable blend modes with a bounded save/restore stack;
- resolved commands cover path primitives (`MOVE_TO`, `LINE_TO`, `CURVE_TO`,
  `CLOSE_PATH`, `RECT`), solid fills/strokes, clipping and end-path. Paint
  commands snapshot colour/alpha/width/rule/blend mode and matrix, so consumers
  do not replay mutable paint state;
- images are resources addressed by explicit index, with payload, media-type
  hint, metadata, optional one-byte mask and decode hint. `add_image`
  deep-copies storage; `add_image_borrowed` stores explicit caller-owned
  pointers that must stay valid and immutable until list destroy. The builder
  never deduplicates by name, pointer or bytes; a producer can draw one
  resource 100 times without copying the payload;
- axial/radial gradient resources are addressed by explicit index, carrying
  coordinates/radii, endpoint fallback colours, exponent, extend flags and
  optional stops; `add_gradient` deep-copies/clamps stops while
  `add_gradient_borrowed` references caller-owned in-range stops with zero
  owned payload bytes; `draw_gradient` snapshots matrix/fill alpha/blend and
  paints over the consumer's current clip without consuming a path;
- Gouraud mesh resources use vertices (`QgrGouraudVertex`) and indexed
  triangles (`QgrMeshTriangle`), validated for finite values and in-range
  indices; `add_mesh` deep-copies/clamps RGB, `add_mesh_borrowed` references
  caller-owned in-range arrays with zero owned payload bytes; `draw_mesh`
  snapshots matrix/fill alpha/blend mode;
- tiling-pattern resources hold a finished tile sub-list, bounding box,
  nonzero x/y steps, optional finite matrix and colored/uncolored paint type.
  `add_pattern` stores a reference-counted clone of finished content;
  `add_pattern_borrowed` retains caller content (which may be finished later,
  before rendering) and adds zero owned bytes. `fill_pattern`/`stroke_pattern`
  append commands 20/21 with a snapshot of the current fill or stroke
  colour/alpha/rule/width/blend mode;
- `set_resource_budget` puts a hard admission cap on owned resource payload
  bytes (image payload/media type/mask, gradient stops, mesh arrays and
  placed glyph arrays with their outline segments, plus owned pattern
  sub-list payloads);
  `resource_usage` reports per-kind counts/bytes, total, and budget. Borrowed
  images/gradient stops/mesh arrays/pattern content add zero owned bytes and
  no resource is evicted automatically;
- `qgr_display_list_clone` makes a snapshot clone whose owned resource
  payloads (image bytes/media type/mask, gradient stops, mesh vertex and
  triangle arrays) are shared by reference count: commands and resource
  descriptor tables are copied, the `*_at` pointers are identical in both
  lists while both live, and `resource_usage` reports the same per-list
  accounting. A clone of a finished list is finished; a clone of an open
  builder is open and can add resources without touching the source. Each
  list owns its tables, and destroying one list keeps the others valid;
  payloads are immutable, so this is shared-snapshot/COW-style payload reuse
  without a mutable shared builder;
- `qgr_display_list_compact_resources` explicitly drops resource entries no
  remaining DRAW_IMAGE/DRAW_GRADIENT/DRAW_MESH/FILL_PATTERN/STROKE_PATTERN
  command references (open builder only; FINALIZED after finish), remaps those commands' indices,
  releases dropped owned payloads through the shared-block reference counts
  (clones stay valid) and recomputes `resource_usage` bytes for survivors.
  This is explicit compaction, not an automatic budget-eviction policy;
  resource indices and `*_at` pointers must be re-read afterwards;
- soft-mask scopes use explicit begin/end markers around commands defining
  coverage; begin captures alpha-vs-luminance selection and scopes nest up to
  depth16 (beyond returns RESOURCE_LIMIT); unbalanced scopes are rejected
  (`finish` requires all scopes closed). the backend handles mask composition;
- `qgr_display_list_finish()` freezes a balanced list; all mutations then
  return `QGR_STATUS_ERR_FINALIZED`. A finished list is read-only and may be
  read concurrently; the builder is single-threaded.

Placed glyph runs store scalable outlines, placements, clusters and paint.
The producer supplies shaped glyphs. The backend must support the glyph
command to render them. Tiling patterns require a pattern-capable backend.
Multi-frame resources remain unsupported.
See
[docs/API.md](docs/API.md) for ownership, limits and status codes.

```sh
cmake -S . -B build-graphics \
  -DQUIREWISE_GRAPHICS_WARNINGS_AS_ERRORS=ON
cmake --build build-graphics && ctest --test-dir build-graphics --output-on-failure
```

## Attribution

Quirewise Graphics is licensed under [Apache-2.0](LICENSE). Earlier Quirewise code retains the following notice.

```text
MIT License

Copyright (c) 2026 Quirewise contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

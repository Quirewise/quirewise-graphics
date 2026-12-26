# API contract

Headers `quirewise/graphics/graphics.h` and
`quirewise/graphics/display_list.h`, target `Quirewise::Graphics`, version
0.1.0/ABI1. Pure C11+libm, no external packages, I/O or global state. The
shading functions below are allocation-free; display-list ownership is
explicit through create/destroy.

## `qgr_ramp_color(stops,count,t,rgb)`

Stops are caller-owned `QgrGradientStop {t,r,g,b}`. For count>=1, scan
consecutive pairs `(a,b)`: the first with `t<=b.t` selects
`k=(b.t>a.t)?(t-a.t)/(b.t-a.t):0` and writes `a+(b-a)*k` per channel. If no
pair matches, writes the last stop verbatim. Thus below-first extrapolates
when span positive, above-last clamps to last, and duplicate positions take
the first colour. NULL stops/rgb or count0 returns0 without writing; success
returns1. No sorting/validation of stop ranges.

`qgr_ramp_color_inline` is the header `static inline` form with identical
arithmetic and failure behavior; the exported function delegates to it.

## Shading parameters

`qgr_shading_color(stops,count,use_ramp,t,r0,g0,b0,r1,g1,b1,rgb)` is the
common colour selection after shading parameter evaluation. `use_ramp!=0`
delegates directly to `qgr_ramp_color` (so NULL/empty ramp returns0 without
writing). `use_ramp==0` writes `start+(end-start)*t` per component and
returns1. It does not clamp `t` or apply extend flags itself; those are
driven by `qgr_axial_parameter`/`qgr_radial_parameter` or the caller. NULL
rgb returns0. SDK Graphics-on axial/radial paths call this helper for both
ramp and solid fallback; default-off SDK retains the old inline branch.
`qgr_shading_color_inline` is the header form used by those SDK calls. It
selects the inline ramp or computes the same linear interpolation without a
cross-library call. Exported `qgr_shading_color` delegates to it, so ABI and
export count remain unchanged. This is per-colour arithmetic only; shading
geometry, extend, painting and clipping stay with callers.

`qgr_axial_parameter(x0,y0,x1,y1,px,py,extend0,extend1,&t)` computes
`((p-p0) dot (p1-p0))/|p1-p0|^2`. Degenerate axis (`len2<=0`) or NULL out_t
returns0. Inside [0,1] returns1 with t. Below0: extension0 clamps0, otherwise
skip0. Above1: extension1 clamps1, otherwise skip0.

`qgr_radial_parameter(cx0,cy0,cx1,cy1,r0,r1,px,py,extend0,extend1,&t)` solves
the inherited circle interpolation with
`a=|c1-c0|^2-(r1-r0)^2`, `b=-2*((p-c0)dot(c1-c0)+r0*(r1-r0))`,
`c=|p-c0|^2-r0^2`. If `|a|<1e-9`, linear `-c/b` when `|b|>1e-9`, else -1.
Otherwise negative discriminant skips; lower root chosen unless outside and
upper root inside. Then the same extend/outside rules as axial apply. Device
coordinate transforms, radii scaling and singular-circle policy are caller
responsibilities; this implements inherited finite floating-point formulas.

`qgr_axial_parameter_inline` and `qgr_radial_parameter_inline` are the header
forms with identical finite-input arithmetic, guards and failure behavior;
both exported functions delegate to them and SDK axial/radial Graphics-on
loops call them directly before shading colour selection. Both use the
header-only `qgr_shade_extend_inline` helper for the shared extend rule.
Exports stay unchanged. Callers still own transforms, radii scaling and
singular-circle/extend policy selection.

These helpers compute shading values. Display-list storage and command
recording are documented separately below.

## Gouraud triangle interpolation

`QgrGouraudVertex {x,y,r,g,b}` and
`qgr_gouraud_triangle(vertices,px,py,rgb)` evaluate one device sample.
`area=(v1.x-v0.x)*(v2.y-v0.y)-(v2.x-v0.x)*(v1.y-v0.y)`; `|area|<1e-9` skips
and returns 0. Cross-product weights for each opposite edge are divided by
area. For positive area any negative weight skips; for negative area any
positive weight skips (same inclusion for either winding). On inclusion each
channel is `w0*v0.c+w1*v1.c+w2*v2.c` in that exact order and returns 1.
NULL vertices/rgb returns 0; on skip rgb is untouched. No clamp, clip or
blend is included; no validation of non-finite inputs beyond inherited IEEE
comparisons. Calls are allocation-free and retain no state.

`qgr_gouraud_triangle_inline` is the identical header-only form; the exported
function delegates to it and SDK Graphics-on Gouraud paint calls it directly.
The public header includes `<math.h>` for the inherited `fabs` area guard.
Exports stay unchanged; the helper performs only per-sample colour math.

## Stroke side and outline tracing

`QgrStrokePoint {x,y,move}` holds one already device/coordinate-space subpath;
`move` is carried for shape compatibility but the tracer processes the whole
supplied array as one subpath. `QgrStrokeEmitFn(user,x,y)` returns nonzero to
continue, zero to stop immediately and preserve the emitted prefix.
`qgr_stroke_side(points,count,reverse,radius,steps_per_rad,emit,user)` returns
the number of successful emissions. NULL points/emit or `count<2` or no
nondegenerate edge yields zero.

The inherited algorithm walks forward (`reverse=0`) or backward
(`reverse!=0`) from vertex 1 through count, skipping zero-length steps.
Outgoing normal is `(-dy/len,dx/len)`. At an already-started vertex:

- Inner-edge intersection trim when `dot>-0.99 && cross>=0` and
  `radius*cross <= 0.5*min(len,previous_len)*(1+dot)` emits
  `a+(n_prev+n_next)*radius/(1+dot)` instead of a corner.
- Otherwise emits `a+radius*n_prev`; then for `cross>0` emits the vertex
  centre as a miter, else if `dot<1` tessellates the turn with
  `n=ceil(turn*steps_per_rad)` (turn=pi when dot<=-1, else acos(dot)) and
  emits `a+radius*rotated_n` for j=1..n-1. Finally emits
  `a+radius*n_next`. Closing the subpath uses `n_prev` negated for the end
  direction. `radius` is added directly in the point coordinate units;
  caller chooses hairline/device conversion and `steps_per_rad`.

`qgr_stroke_outline` runs forward then reverse into one emitter, stopping if
the first side stops, and returns total successful emissions. No heap
allocation, fill/scan conversion, cap style beyond inherited closure, clipping
or blending is included. SDK Graphics-on mode calls the write form directly
into the raster path storage, reserving/growing when the sizing count exceeds
capacity and setting the first point's move flag; `qw_raster_stroke` still
computes radius/device steps/hairline transforms, then scans/fills the emitted
polygon. Cancellation remains outside the single side trace as before.

`qgr_stroke_side_write(points,count,reverse,radius,steps_per_rad,out,capacity)`
and `qgr_stroke_outline_write(points,count,radius,steps_per_rad,out,capacity)`
produce the same vertex sequence as the callback forms into caller-owned
`QgrStrokePoint` storage. Each returns the total count the complete side or
outline would emit; if larger than capacity, only the leading `capacity`
vertices are written. `out=NULL` with capacity zero is a sizing query.
Written `move` fields are zero; NULL points or `count<2` returns zero. No
allocation, callback or cancellation polling occurs.

## Display list and shared image resources

`QgrDisplayList` is an opaque builder that becomes an immutable snapshot after
`qgr_display_list_finish()`. It is independent of PDF/view/raster types.
`QgrStatus` values are `OK`, `ERR_INVALID_ARGUMENT`, `ERR_OUT_OF_MEMORY`,
`ERR_RESOURCE_LIMIT`, `ERR_UNSUPPORTED`, `ERR_FINALIZED`,
`ERR_STATE_UNDERFLOW` and `ERR_STATE_BALANCE`.

Creation initializes an identity `QgrMatrix {a,b,c,d,e,f}`, black fill and
stroke, line width 1, both alphas 1 and `QGR_BLEND_NORMAL`. Setters require
finite values: RGB and alpha are clamped to [0,1], line width must be
non-negative, and a transform must have six finite entries (singular matrices
are allowed). `set_blend_mode` accepts `QgrBlendMode` values 0..15
(`NORMAL`=0 through `LUMINOSITY`=15); negative/unknown values return
`ERR_INVALID_ARGUMENT`. Save/restore
snapshots the whole builder state; the stack allows at most
`QGR_DISPLAY_LIST_MAX_SAVE_DEPTH` (64) entries. Restore below zero returns
`ERR_STATE_UNDERFLOW`; finish with a nonempty stack returns
`ERR_STATE_BALANCE` and does not freeze. Each successful save/restore also
appends a `QGR_COMMAND_SAVE`/`QGR_COMMAND_RESTORE` scope marker so consumers
with clip/mask state can scope it; paint state remains resolved into each
command. Finish on a balanced list is idempotent. Every mutator checks
NULL/finished state first and returns
`ERR_FINALIZED` after freezing without allocation or mutation.

Path appenders (`move_to`, `line_to`, `curve_to`, `close_path`, `rect`) require
finite coordinates and use the current matrix. `fill(rule)` snapshots current
fill RGB/alpha/rule/blend mode, `stroke()` snapshots stroke RGB/alpha/width/blend mode, `clip(rule)`
records the rule and current matrix; rules are `QGR_FILL_RULE_NONZERO=0` and
`QGR_FILL_RULE_EVEN_ODD=1`. `end_path` marks path discard. `draw_image` checks
an existing resource index and finite placement `(x,y,width,height)`, and
snapshots current matrix, fill alpha and blend mode.

`QgrDisplayCommand` has `kind`, `size=sizeof(QgrDisplayCommand)`, `matrix` and
a union for point, cubic curve, rect, fill, stroke, clip, image, gradient,
mesh, group/soft-mask, glyph-run, pattern paint or image payload.
Consumers switch on `kind` and skip a future larger record by `size`.
`qgr_display_list_command_count/at` expose commands; read access before finish
is possible but only a finished list is safe for concurrent readers. Command
and image pointers are borrowed until the next builder mutation or destroy.

`QgrImageResource` is both the add descriptor and borrowed resource view.
`add_image` / `add_image_borrowed` require nonempty data, nonempty media-type string, positive
dimensions, bits in {1,2,4,8,16}, components in {1,3,4}; a non-NULL mask also
require positive size and dimensions. Both normalize `has_decode` to 0/1 and
copy decode[0..5] only when set. `add_image` deep-copies every pointer;
`add_image_borrowed` instead stores the supplied data/media_type/mask pointers
directly and copies only scalar metadata/decode values; the caller guarantees
those buffers stay valid and immutable until destroy, and destroy never frees
them. Each returns the next explicit index and never deduplicates equal
descriptors or bytes. `image_at` pointers are owned by the list and invalid after destroy.
Drawing a resource never copies it; `destroy(NULL)` and `destroy` of a
finished or partial list release all commands and owned resources.

`QgrGradientResource` (kind `AXIAL=1`/`RADIAL=2`, finite coordinates/radii,
endpoint colours, exponent and normalized extend flags) is added with
`add_gradient`, deep-copying optional stops and clamping RGB to [0,1]; stops
are limited to UINT32_MAX and cannot be NULL when count>0. Axial radii are
normalized to zero. `gradient_count/at` expose borrowed resource views.
`add_gradient_borrowed` normalizes scalar metadata the same way but retains
the caller's stop pointer directly; every stop RGB must already lie in
[0,1], otherwise it returns `ERR_INVALID_ARGUMENT` without appending or
modifying caller data. The backing array must stay valid and immutable until
destroy, and is excluded from owned byte accounting.
`draw_gradient(index)` appends `QGR_COMMAND_DRAW_GRADIENT` (kind 13), snapshot
of current matrix, fill alpha and blend mode; it paints the gradient over the
consumer's clip without requiring a path. Missing index returns
`ERR_INVALID_ARGUMENT`, finished list `ERR_FINALIZED`, allocation failures
`ERR_OUT_OF_MEMORY`.

`QgrMeshResource` holds deep-copied `QgrGouraudVertex {x,y,r,g,b}` vertices and
`QgrMeshTriangle {v0,v1,v2}` indices. `add_mesh` requires positive counts and
non-NULL arrays (counts <= UINT32_MAX), finite vertices and all triangle
indices < vertex_count; RGB is clamped to [0,1]. `mesh_count/at` expose
borrowed views. `draw_mesh(index)` appends `QGR_COMMAND_DRAW_MESH` (kind 14)
snapshot of current matrix, fill alpha and blend mode for a Gouraud mesh
draw; missing index/finished list/allocation errors match the other resource
APIs. Resources are never deduplicated automatically.
`add_mesh_borrowed` retains caller vertices/triangles directly without
clamping; every RGB channel must already lie in [0,1], otherwise it returns
`ERR_INVALID_ARGUMENT` without appending/modifying caller data. The arrays
must stay valid and immutable until destroy and cost zero owned bytes.

`qgr_display_list_set_resource_budget(list, max_bytes)` sets a hard admission
budget for owned resource payload bytes; zero means unlimited. A nonzero value
below current `total_bytes` is rejected with `ERR_RESOURCE_LIMIT` and leaves
the budget unchanged. Owned bytes count deep-copied image payload, media-type
string including terminator and optional mask, gradient stop arrays, mesh
vertex/triangle arrays, copied glyph segment/placement arrays, and the
`owned_bytes` of an owned pattern's cloned tile sub-list. Borrowed arrays,
borrowed pattern content, command metadata and resource-table metadata are
excluded. When a later add would exceed the budget it returns
`ERR_RESOURCE_LIMIT` without appending; borrowed images cost zero owned bytes;
borrowed gradients/meshes and borrowed patterns likewise add resource counts
but zero owned bytes. Nothing is evicted. `resource_usage(list, &usage)` fills
`QgrResourceUsage` (caller sets `struct_size`; NULL/mismatch returns
`ERR_INVALID_ARGUMENT`), works on mutable or finished lists, and reports
counts, per-kind bytes, total and effective budget. `pattern_count` and
`pattern_bytes` are appended fields; owned pattern bytes count each owned tile
sub-list, including payloads shared by reference counting with a source or
clone.

`qgr_display_list_begin_soft_mask(list, luminosity)` appends
`QGR_COMMAND_SOFT_MASK_BEGIN` (kind 15) with luminosity normalized to 0/1
(0 = alpha mask, 1 = luminance mask); `qgr_display_list_end_soft_mask(list)`
appends `QGR_COMMAND_SOFT_MASK_END` (kind 16). Commands between markers define
the mask coverage; consumers evaluate them in a child context and apply the
resulting mask to later outer paints. Scopes nest in stream order up to
`QGR_DISPLAY_LIST_MAX_SOFT_MASK_DEPTH` (16); begin beyond returns
`ERR_RESOURCE_LIMIT` without appending. end without an open scope returns
`ERR_STATE_UNDERFLOW` and `finish` returns `ERR_STATE_BALANCE` while any scope is open. `qgr_display_list_soft_mask_depth(list)` returns the current open nesting depth (0 for balanced/empty/NULL and on frozen lists) as a read-only diagnostic. Nested mask evaluation is a consumer concern; the SDK Raster Graphics route replays nested scopes through its own depth-matched scan. Markers do not
save/restore paint state or transform; producers emit explicit save/restore
and state commands as needed. Finished lists reject both mutators with
`ERR_FINALIZED`.

`qgr_display_list_begin_group(list, isolated, knockout)` appends
`QGR_COMMAND_GROUP_BEGIN` (kind 17) with both flags normalized to 0/1 and
snapshots the current fill alpha, stroke alpha and blend mode into the
command; `qgr_display_list_end_group(list)` appends
`QGR_COMMAND_GROUP_END` (kind 18). Commands between the markers are the group
contents. Scopes nest in stream order up to
`QGR_DISPLAY_LIST_MAX_GROUP_DEPTH` (16); begin beyond returns
`ERR_RESOURCE_LIMIT` without appending. end without an open scope returns
`ERR_STATE_UNDERFLOW`, and `finish` returns `ERR_STATE_BALANCE` while a group
scope is open. `qgr_display_list_group_depth(list)` returns the current open
group nesting depth (0 for balanced/empty/NULL and on frozen lists).
Markers do not save/restore paint state or transform and do not reset alpha
or blend state; evaluating isolation/knockout, choosing a backdrop and
compositing the finished group back with the snapshotted alpha/blend are
consumer concerns. Finished lists reject both mutators with `ERR_FINALIZED`.

## Tiling pattern resources

`QgrPatternResource` is the add descriptor and borrowed view for a tiling
pattern. `content` is the tile sub-list; `bbox` is `{x0,y0,x1,y1}` with
`x1>x0` and `y1>y0`; `xstep`/`ystep` must be finite and nonzero (negative
steps are valid); `matrix` must have six finite entries and is applied only
when `has_matrix` is nonzero; `paint_type` is `QGR_PATTERN_COLORED` (tile
paints supply their own colours) or `QGR_PATTERN_UNCOLORED` (the paint
command's snapshot colour is authoritative). All metadata is normalized on
add (`has_matrix` to 0/1). `add_pattern` requires a finished content list,
clones its command/resource tables while sharing immutable owned payloads,
and owns that clone. `add_pattern_borrowed` retains the caller's content
pointer and adds zero owned bytes; open content may be retained at add time
but must be finished and left immutable before the parent is rendered.
`pattern_count`/`pattern_at` expose the table; descriptors are never
deduplicated.

`qgr_display_list_fill_pattern(list, index, rule)` appends
`QGR_COMMAND_FILL_PATTERN` (kind 20), snapshotting the current fill RGB,
fill alpha, fill rule, blend mode and matrix. `qgr_display_list_stroke_pattern(
list, index)` appends `QGR_COMMAND_STROKE_PATTERN` (kind 21), snapshotting
the current stroke RGB, stroke alpha, line width, blend mode and matrix;
its stored fill rule is zero. Both require an existing pattern index and
reject a malformed fill rule or missing index without appending. The snapshot
is delivered as `QgrPatternPaint` (`pattern_index`, `paint_op`, `rule`,
`color[3]`, `alpha`, `line_width`, `blend_mode`) to a pattern-capable Render
backend. Consumers own tiling, path clipping, matrix composition and pixel
composition; Render preflight owns cycle/depth/work-budget rejection.

Owned pattern content bytes count toward `pattern_bytes`/`total_bytes`, and
`compact_resources` drops pattern entries unreferenced by any
FILL_PATTERN/STROKE_PATTERN command, remaps surviving indices and recomputes
the bytes. Cloning a list shares pattern shared-blocks by reference count;
destroying the last list releases owned content clones and never borrowed
content.

## Placed glyph runs

`qgr_display_list_draw_glyphs` copies both arrays. The borrowed variant
`qgr_display_list_draw_glyphs_borrowed` requires both arrays to remain
immutable and live through destruction of the last clone. Both append
one `QGR_COMMAND_DRAW_GLYPHS` command. Its `data.glyph_run` points at an
immutable paint snapshot and the arrays. Cloning shares the payload.
Compaction retains every run because each run belongs to a command.
Copied arrays count once per list in `total_bytes`. The per-kind fields cover
images, gradients, meshes and patterns; glyph bytes contribute only to
`total_bytes`.

Supply at least one placed glyph. Each nonempty segment span starts at
a move. Line, quadratic and cubic verbs take the endpoint last. Close
ends the contour. Start another contour with a move. Spans may share
an outline. Supply finite coordinates and transforms. The placement
maps em units to local coordinates before the command transform.
The producer resolves advances and spacing into placements. Glyph and
cluster identifiers are local to the producer. The low two paint-mode
bits select fill, stroke, both or invisible. Bit 2 requests clipping.
The command carries no font program, hinting instructions or pixels.

Use `QGR_GLYPH_RUN_FLAG_PROVENANCE` with the extended builders to interpret
the existing `QgrPlacedGlyph.reserved` field as per-placement metadata.
Set `QGR_GLYPH_SUBSTITUTED` for a fallback or replacement face and
`QGR_GLYPH_SELF_DRAWN` for a producer-defined outline without a font
program. A placement can have both flags. Unknown bits are rejected when
the run opts in. With this flag absent, consumers ignore the field.
A placement can span several contours and still represents one glyph.
This extension preserves the existing placement size and stride.

Use QGR_GLYPH_RUN_FLAG_DEFER_CLIP on clipping runs whose coverage belongs
to the same text object. The renderer accumulates the per-pixel maximum
of the glyph interiors. Stroke width never expands the clipping region.
Ordinary glyph runs may paint between clipping runs under the original clip.
The next clipping run without the flag includes its own coverage, then
intersects the union with the active clip. A single unflagged clipping run
applies its clip immediately after painting.

A deferred flag on a non-clipping run is invalid. While coverage is pending,
appending a non-glyph command or finishing the list returns
QGR_STATUS_ERR_STATE_BALANCE without consuming any pending coverage.
An unfinished clone preserves this state. Use a backend that implements
deferred clipping when emitting flagged runs.

Invalid spans, verbs, transforms or modes fail without appending a command.
Count overflow and budget exhaustion return `QGR_STATUS_ERR_RESOURCE_LIMIT`.

## Limits

This library does not implement text shaping, pattern tiling/rasterization,
multi-frame resources, stroker output, clipping/region resolution, device
transforms and rasterization. Pattern resources and FILL_PATTERN/STROKE_PATTERN
commands are stored generically; Render preflights them and a backend owns
tiling. SDK Raster still consumes only its supported subset when Graphics is
enabled (with legacy fallback for other ops), and SDK render has a separate
bridge sample; those adapters do not add PDF types to this library.

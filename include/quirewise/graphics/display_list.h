#ifndef QUIREWISE_GRAPHICS_DISPLAY_LIST_H
#define QUIREWISE_GRAPHICS_DISPLAY_LIST_H

/*
 * Quirewise Graphics - device-independent display list and shared image
 * resources (experimental first slice).
 *
 * The list contains no PDF, view, font, codec or device types. A producer
 * resolves graphics state into immutable commands; a consumer combines each
 * command's matrix with its own device transform. Images are shared through
 * explicit resource indices owned by the list; add_image deep-copies storage,
 * while add_image_borrowed stores explicit caller-owned pointers with a
 * lifetime contract. Resource identity is chosen by the producer: the builder
 * never deduplicates by name, pointer or content.
 *
 * This slice covers paths, solid fills/strokes, clipping, end-path, image
 * draws and explicit save/restore scope markers. Paint state is resolved into
 * each command; consumers use SAVE/RESTORE to scope clip/mask state. The 16
 * separable blend modes are captured per paint/image command. Axial/radial
 * gradient and Gouraud mesh resources and draw commands are included.
 * Placed glyph runs carry scalable outlines. Tiling-pattern resources own or
 * borrow a finished tile sub-list plus its bounding box, steps, matrix and
 * paint type. Multi-frame resources are not supported.
 * Soft-mask and transparency-group scopes are represented by begin/end
 * markers only; evaluating them is a consumer concern.
 * Owned resource payload bytes can be queried and capped by a hard admission
 * budget. Clones share immutable payloads.
 * PDF Raster optionally consumes this subset when the SDK
 * Graphics option is enabled; unsupported pages use the legacy executor.
 */

#include "quirewise/graphics/graphics.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define QGR_DISPLAY_LIST_VERSION 1u
#define QGR_DISPLAY_LIST_MAX_SAVE_DEPTH 64u
#define QGR_DISPLAY_LIST_MAX_SOFT_MASK_DEPTH 16u
#define QGR_DISPLAY_LIST_MAX_GROUP_DEPTH 16u
#define QGR_DISPLAY_LIST_MAX_PATTERN_DEPTH 8u

typedef enum QgrStatus {
    QGR_STATUS_OK = 0,
    QGR_STATUS_ERR_INVALID_ARGUMENT = 1,
    QGR_STATUS_ERR_OUT_OF_MEMORY = 2,
    QGR_STATUS_ERR_RESOURCE_LIMIT = 3,
    QGR_STATUS_ERR_UNSUPPORTED = 4,
    QGR_STATUS_ERR_FINALIZED = 5,
    QGR_STATUS_ERR_STATE_UNDERFLOW = 6,
    QGR_STATUS_ERR_STATE_BALANCE = 7
} QgrStatus;

typedef struct QgrMatrix {
    double a, b, c, d, e, f;
} QgrMatrix;

typedef struct QgrDisplayList QgrDisplayList;

/*
 * Deep-copied image resource descriptor/view. `data` is required; `mask` is
 * optional and ignored when NULL. `media_type` is a NUL-terminated opaque
 * format hint (for example "image/jpeg" or "application/octet-stream").
 * `has_decode` normalizes to 0/1; decode[0..5] are retained only when set.
 * Pointers returned by qgr_display_list_image_at() are borrowed from the list
 * and remain valid until qgr_display_list_destroy().
 */
typedef struct QgrImageResource {
    const uint8_t *data;
    size_t size;
    const char *media_type;
    uint32_t width;
    uint32_t height;
    int bits_per_component;
    int color_components;
    const uint8_t *mask;
    size_t mask_size;
    uint32_t mask_width;
    uint32_t mask_height;
    int has_decode;
    double decode[6];
} QgrImageResource;

typedef enum QgrGradientKind {
    QGR_GRADIENT_AXIAL = 1,
    QGR_GRADIENT_RADIAL = 2
} QgrGradientKind;

/*
 * Axial/radial gradient resource descriptor/view. For AXIAL,
 * (x0,y0)-(x1,y1) are endpoints and radii are normalized to zero. For RADIAL,
 * (x0,y0,r0) and (x1,y1,r1) are the two circles. c0/c1 are endpoint fallback
 * colours; when stop_count>0 the stops drive interpolation. extend0/1
 * are normalized to 0/1. Add (deep copy) clamps stop RGB into [0,1] and owns
 * stops until destroy. Add_borrowed points at caller's stop array (which must
 * already have RGB in [0,1]), excludes it from owned usage/budget and requires
 * the backing array to outlive the list.
 */
typedef struct QgrGradientResource {
    int kind; /* QgrGradientKind */
    double x0, y0, x1, y1;
    double r0, r1;
    double c0[3], c1[3];
    double exponent;
    int extend0, extend1;
    const QgrGradientStop *stops;
    size_t stop_count;
} QgrGradientResource;

typedef struct QgrMeshTriangle {
    uint32_t v0, v1, v2; /* indices into the mesh's vertex array */
} QgrMeshTriangle;

/*
 * Gouraud mesh resource descriptor/view. Vertices reuse
 * QgrGouraudVertex {x,y,r,g,b}; triangle indices must be < vertex_count.
 * Both counts must be positive and <= UINT32_MAX. Add (deep copy) clamps RGB
 * into [0,1] and owns arrays until destroy. Add_borrowed points at caller's
 * arrays (which must already have RGB in [0,1]), excludes them from owned
 * usage/budget and requires the backing arrays to outlive the list.
 */
typedef struct QgrMeshResource {
    const QgrGouraudVertex *vertices;
    size_t vertex_count;
    const QgrMeshTriangle *triangles;
    size_t triangle_count;
} QgrMeshResource;

/*
 * Tiling-pattern resource descriptor/view. `content` is the tile sub-list.
 * add_pattern deep-clones a finished content list and owns that clone;
 * add_pattern_borrowed retains the caller's pointer and requires it to stay
 * valid and immutable until the last parent clone is destroyed. A borrowed
 * content list may still be open when added, but it must be finished before
 * the parent is rendered. `bbox` is {x0,y0,x1,y1} with x1>x0 and y1>y0.
 * xstep/ystep are finite and nonzero; negative steps are allowed. `matrix`
 * must be finite and is applied only when has_matrix is nonzero (normalized
 * to 0/1). paint_type is QGR_PATTERN_COLORED (tile colours are authoritative)
 * or QGR_PATTERN_UNCOLORED (the paint command's snapshot colour is used).
 * Cycles and depth are rejected by Render preflight; producers must not
 * create a pattern whose content reaches itself.
 */
typedef enum QgrPatternPaintType {
    QGR_PATTERN_COLORED = 1,
    QGR_PATTERN_UNCOLORED = 2
} QgrPatternPaintType;

typedef struct QgrPatternResource {
    const QgrDisplayList *content;
    double bbox[4];
    double xstep, ystep;
    QgrMatrix matrix;
    int has_matrix;
    int paint_type;
} QgrPatternResource;

/* Paint snapshot handed to a pattern-capable backend. `color` is the
 * current fill or stroke RGB at paint time; it is authoritative only for an
 * UNCOLORED pattern. `rule` is meaningful for fill, `line_width` for stroke. */
typedef enum QgrPatternPaintOp {
    QGR_PATTERN_PAINT_FILL = 1,
    QGR_PATTERN_PAINT_STROKE = 2
} QgrPatternPaintOp;

typedef struct QgrPatternPaint {
    uint32_t pattern_index;
    int paint_op;
    int rule;
    double color[3];
    double alpha;
    double line_width;
    int blend_mode;
} QgrPatternPaint;

/*
 * Owned resource payload accounting for a display list. Counts only memory
 * copied into resources: image payload + media-type string + mask,
 * gradient stop arrays, mesh vertex/triangle arrays and glyph segment/placement
 * arrays (glyph bytes contribute to total_bytes only). An owned pattern
 * counts the owned_bytes of its cloned tile sub-list; a borrowed pattern
 * counts zero. Borrowed arrays, command arrays and resource-table metadata
 * are excluded. budget_bytes==0 means unlimited; total_bytes never exceeds a
 * nonzero budget.
 */
typedef struct QgrResourceUsage {
    size_t struct_size;
    size_t image_count, gradient_count, mesh_count;
    size_t image_bytes, gradient_bytes, mesh_bytes;
    size_t total_bytes;
    size_t budget_bytes;
    size_t pattern_count, pattern_bytes;
} QgrResourceUsage;

/* Device-independent outlines in em space. Coordinates are ordered
 * control points followed by the endpoint. Only the first 2/4/6 values
 * are used by move and line / quadratic / cubic respectively. */
typedef enum QgrGlyphVerb {
    QGR_GLYPH_MOVE = 1, QGR_GLYPH_LINE, QGR_GLYPH_QUAD,
    QGR_GLYPH_CUBIC, QGR_GLYPH_CLOSE
} QgrGlyphVerb;

typedef struct QgrGlyphSegment {
    uint32_t verb;
    double xy[6];
} QgrGlyphSegment;

typedef struct QgrPlacedGlyph {
    uint32_t glyph_id, cluster;
    size_t first_segment, segment_count;
    QgrMatrix placement;
    uint32_t advance_1000; /* nominal advance in 1/1000 em; 0 if unknown */
    uint32_t reserved; /* QGR_GLYPH_* bits only for runs with PROVENANCE */
} QgrPlacedGlyph;

typedef enum QgrTextPaintMode {
    QGR_TEXT_FILL = 0, QGR_TEXT_STROKE, QGR_TEXT_FILL_STROKE,
    QGR_TEXT_INVISIBLE, QGR_TEXT_FILL_CLIP, QGR_TEXT_STROKE_CLIP,
    QGR_TEXT_FILL_STROKE_CLIP, QGR_TEXT_CLIP
} QgrTextPaintMode;

/* Immutable command payload. Apply placement before the command matrix.
 * Glyph ids are producer-local, not globally unique font cache keys. */
typedef struct QgrGlyphRun {
    const QgrGlyphSegment *segments;
    size_t segment_count;
    const QgrPlacedGlyph *glyphs;
    size_t glyph_count;
    uint32_t paint_mode;
    double fill[3], stroke[3];
    double fill_alpha, stroke_alpha, line_width;
    int blend_mode;
    uint32_t flags; /* QGR_GLYPH_RUN_FLAG_* */
    uint64_t font_identity; /* stable producer font/program hash; 0 unknown */
    size_t font_size; /* producer font-program byte size; 0 unknown */
} QgrGlyphRun;

/* Producer declares its quadratics were sampled from the legacy PDF glyph
 * path and must use that error-bounded subdivision in the backend. Default
 * (0) uses the generic exact degree-elevation cubic flattening. */
#define QGR_GLYPH_RUN_FLAG_LEGACY_QUAD 1u
/* Opt in to source diagnostics without changing the placement stride.
 * A substitute is counted once per placed glyph, independent of contours. */
#define QGR_GLYPH_RUN_FLAG_PROVENANCE 4u
/* Accumulate coverage with subsequent clipping glyph runs. The first
 * unflagged clipping run intersects the union with the active clip. */
#define QGR_GLYPH_RUN_FLAG_DEFER_CLIP 8u
#define QGR_GLYPH_SUBSTITUTED 1u
#define QGR_GLYPH_SELF_DRAWN 2u

typedef enum QgrDisplayCommandKind {
    QGR_COMMAND_MOVE_TO = 1,
    QGR_COMMAND_LINE_TO = 2,
    QGR_COMMAND_CURVE_TO = 3,
    QGR_COMMAND_CLOSE_PATH = 4,
    QGR_COMMAND_RECT = 5,
    QGR_COMMAND_FILL = 6,
    QGR_COMMAND_STROKE = 7,
    QGR_COMMAND_CLIP = 8,
    QGR_COMMAND_END_PATH = 9,
    QGR_COMMAND_DRAW_IMAGE = 10,
    QGR_COMMAND_SAVE = 11,
    QGR_COMMAND_RESTORE = 12,
    QGR_COMMAND_DRAW_GRADIENT = 13,
    QGR_COMMAND_DRAW_MESH = 14,
    QGR_COMMAND_SOFT_MASK_BEGIN = 15,
    QGR_COMMAND_SOFT_MASK_END = 16,
    QGR_COMMAND_GROUP_BEGIN = 17,
    QGR_COMMAND_GROUP_END = 18,
    QGR_COMMAND_DRAW_GLYPHS = 19,
    QGR_COMMAND_FILL_PATTERN = 20,
    QGR_COMMAND_STROKE_PATTERN = 21
} QgrDisplayCommandKind;

#define QGR_FILL_RULE_NONZERO 0
#define QGR_FILL_RULE_EVEN_ODD 1

/* Device-independent separable blend modes (the 16 inherited separability
 * modes; unknown modes are rejected by the builder). */
typedef enum QgrBlendMode {
    QGR_BLEND_NORMAL = 0,
    QGR_BLEND_MULTIPLY = 1,
    QGR_BLEND_SCREEN = 2,
    QGR_BLEND_OVERLAY = 3,
    QGR_BLEND_DARKEN = 4,
    QGR_BLEND_LIGHTEN = 5,
    QGR_BLEND_COLOR_DODGE = 6,
    QGR_BLEND_COLOR_BURN = 7,
    QGR_BLEND_HARD_LIGHT = 8,
    QGR_BLEND_SOFT_LIGHT = 9,
    QGR_BLEND_DIFFERENCE = 10,
    QGR_BLEND_EXCLUSION = 11,
    QGR_BLEND_HUE = 12,
    QGR_BLEND_SATURATION = 13,
    QGR_BLEND_COLOR = 14,
    QGR_BLEND_LUMINOSITY = 15
} QgrBlendMode;

/*
 * One resolved command. `size` is sizeof(QgrDisplayCommand) for version 1 and
 * lets consumers skip a future larger record. `matrix` is the producer's
 * transform in effect for the command. Paint commands snapshot the current
 * fill/stroke colour, alpha, line width, blend mode and rule at append time.
 * SAVE and RESTORE are still emitted as scope markers so a consumer with
 * clip/mask state can scope it correctly.
 */
typedef struct QgrDisplayCommand {
    uint32_t kind;
    uint32_t size;
    QgrMatrix matrix;
    union {
        struct {
            double x, y;
        } point;
        struct {
            double x1, y1, x2, y2, x3, y3;
        } curve;
        struct {
            double x, y, width, height;
        } rect;
        struct {
            int rule;
            double r, g, b, alpha;
            int blend_mode;
        } fill;
        struct {
            double width, r, g, b, alpha;
            int blend_mode;
        } stroke;
        struct {
            int rule;
        } clip;
        struct {
            uint32_t image_index;
            double x, y, width, height, alpha;
            int blend_mode;
        } image;
        struct {
            uint32_t gradient_index;
            double alpha;
            int blend_mode;
        } gradient;
        struct {
            uint32_t mesh_index;
            double alpha;
            int blend_mode;
        } mesh;
        struct {
            int luminosity; /* normalized 0/1: alpha mask vs luminance mask */
        } soft_mask;
        struct {
            int isolated; /* normalized 0/1: group starts transparent */
            int knockout; /* normalized 0/1: composite inside a knockout group */
            double fill_alpha; /* non-stroking alpha in effect at group begin */
            double stroke_alpha; /* stroking alpha in effect at group begin */
            int blend_mode;    /* blend mode in effect at group begin */
        } group;
        struct {
            uint32_t pattern_index;
            int rule; /* fill rule for FILL_PATTERN; zero for STROKE_PATTERN */
            double r, g, b; /* snapshot fill/stroke colour for uncolored paint */
            double alpha;
            double width; /* line width for STROKE_PATTERN; zero for fill */
            int blend_mode;
        } pattern;
        const QgrGlyphRun *glyph_run;
    } data;
} QgrDisplayCommand;

/*
 * Creates an empty, mutable builder with identity transform, black fill and
 * stroke, line width 1 and alpha 1. Returns NULL on allocation failure.
 * A list is not thread-safe while being built; after finish succeeds it is
 * immutable and concurrent read-only access is allowed.
 */
QGR_API QgrDisplayList *qgr_display_list_create(void);
QGR_API void qgr_display_list_destroy(QgrDisplayList *list);

/*
 * Snapshot clone with shared resource payloads (reference counted).
 * The command array and the resource descriptor tables are copied, but
 * owned payloads (image bytes/media type/mask, gradient stops, mesh vertex
 * and triangle arrays) are shared: the pointers returned by *_at() are
 * identical in both lists while both live, and no bytes are copied. A clone
 * of a finished list is finished; a clone of an open builder is open with
 * the same saved state and can continue building independently. Each list
 * owns its own tables, so adding resources or destroying one list never
 * mutates, reallocates or frees the other's tables or shared payloads.
 * Owned-byte accounting (resource_usage) is copied unchanged and counts
 * shared payloads per list. Returns INVALID_ARGUMENT for NULL arguments,
 * OUT_OF_MEMORY on allocation failure (leaving *out_list NULL).
 */
QGR_API QgrStatus qgr_display_list_clone(const QgrDisplayList *source,
                                        QgrDisplayList **out_list);

/*
 * Explicit builder compaction, not automatic eviction: removes resource
 * entries that no remaining DRAW_IMAGE / DRAW_GRADIENT / DRAW_MESH /
 * FILL_PATTERN / STROKE_PATTERN command references, remaps those commands'
 * resource indices to the surviving table positions, releases dropped owned
 * payloads through their reference counts (clones that still use them stay
 * valid) and recomputes resource_usage bytes for the survivors. Command
 * order, paint/saved state, soft-mask and group scopes are unchanged.
 * Returns FINALIZED for a finished list and INVALID_ARGUMENT for NULL.
 * Resource indices and *_at pointers obtained before compaction refer to the
 * old tables and must be re-read afterwards.
 */
QGR_API QgrStatus qgr_display_list_compact_resources(QgrDisplayList *list);

/*
 * Deep-copies an image resource and assigns the next explicit index.
 * Duplicate or identical payloads are never merged automatically.
 * Returns FINALIZED if the list was finished. out_index may be NULL.
 */
QGR_API QgrStatus qgr_display_list_add_image(
    QgrDisplayList *list, const QgrImageResource *image, uint32_t *out_index);
/*
 * Borrowed resource variant: validation and explicit indexing are identical,
 * but data/media_type/mask pointers are stored directly instead of copied and
 * are never freed by destroy(). The caller must keep them valid and immutable
 * until qgr_display_list_destroy(), including during concurrent reads of a
 * finished list. decode[0..5] are copied by value.
 */
QGR_API QgrStatus qgr_display_list_add_image_borrowed(
    QgrDisplayList *list, const QgrImageResource *image, uint32_t *out_index);
QGR_API size_t qgr_display_list_image_count(const QgrDisplayList *list);
QGR_API const QgrImageResource *qgr_display_list_image_at(
    const QgrDisplayList *list, uint32_t index);

/* Deep-copies a gradient resource (finite values required, endpoint/stop RGB
 * clamped to [0,1], extend flags normalized, stop_count <= UINT32_MAX). Stops
 * are never deduplicated. Returns FINALIZED after finish, OOM on allocation
 * failure and INVALID_ARGUMENT for a malformed descriptor. */
QGR_API QgrStatus qgr_display_list_add_gradient(
    QgrDisplayList *list, const QgrGradientResource *gradient,
    uint32_t *out_index);
QGR_API QgrStatus qgr_display_list_add_gradient_borrowed(
    QgrDisplayList *list, const QgrGradientResource *gradient,
    uint32_t *out_index);
QGR_API size_t qgr_display_list_gradient_count(const QgrDisplayList *list);
QGR_API const QgrGradientResource *qgr_display_list_gradient_at(
    const QgrDisplayList *list, uint32_t index);

QGR_API QgrStatus qgr_display_list_add_mesh(QgrDisplayList *list,
                                            const QgrMeshResource *mesh,
                                            uint32_t *out_index);
QGR_API QgrStatus qgr_display_list_add_mesh_borrowed(
    QgrDisplayList *list, const QgrMeshResource *mesh,
    uint32_t *out_index);
QGR_API size_t qgr_display_list_mesh_count(const QgrDisplayList *list);
QGR_API const QgrMeshResource *qgr_display_list_mesh_at(
    const QgrDisplayList *list, uint32_t index);

/*
 * Adds a tiling-pattern resource. add_pattern requires a finished content
 * list and stores a reference-counted clone of it (payloads shared with the
 * source); add_pattern_borrowed retains the caller's content pointer and
 * stores no owned payload bytes. Both validate finite bbox/step/matrix and a
 * known paint_type, normalize has_matrix to 0/1, and never deduplicate.
 * A borrowed content list may be open at add time but must be finished and
 * immutable before rendering; cycles/depth are rejected by Render preflight.
 * Returns FINALIZED after finish, RESOURCE_LIMIT when the owned content would
 * exceed the resource budget, and INVALID_ARGUMENT for a malformed descriptor.
 */
QGR_API QgrStatus qgr_display_list_add_pattern(
    QgrDisplayList *list, const QgrPatternResource *pattern,
    uint32_t *out_index);
QGR_API QgrStatus qgr_display_list_add_pattern_borrowed(
    QgrDisplayList *list, const QgrPatternResource *pattern,
    uint32_t *out_index);
QGR_API size_t qgr_display_list_pattern_count(const QgrDisplayList *list);
QGR_API const QgrPatternResource *qgr_display_list_pattern_at(
    const QgrDisplayList *list, uint32_t index);
/*
 * Sets a hard admission budget for owned resource payload bytes. Zero removes
 * the budget. A nonzero budget below current total_bytes returns
 * ERR_RESOURCE_LIMIT and leaves the budget unchanged. Resources are never
 * evicted; later add calls that would exceed the budget return
 * ERR_RESOURCE_LIMIT without appending. Borrowed images add no owned bytes.
 * Finished lists return ERR_FINALIZED.
 */
QGR_API QgrStatus qgr_display_list_set_resource_budget(QgrDisplayList *list,
                                                       size_t max_bytes);
/*
 * Fills *out (caller sets struct_size) for a mutable or finished list.
 * Returns ERR_INVALID_ARGUMENT for NULL or struct_size mismatch.
 */
QGR_API QgrStatus qgr_display_list_resource_usage(
    const QgrDisplayList *list, QgrResourceUsage *out);

/* Mutable builder state. Components must be finite; colours/alpha are clamped
 * to [0,1], line widths must be finite and non-negative. NULL list or a
 * non-finite value returns INVALID_ARGUMENT; a finished list returns FINALIZED. */
QGR_API QgrStatus qgr_display_list_set_fill_color(QgrDisplayList *list,
                                                  double r, double g, double b);
QGR_API QgrStatus qgr_display_list_set_stroke_color(QgrDisplayList *list,
                                                    double r, double g,
                                                    double b);
QGR_API QgrStatus qgr_display_list_set_line_width(QgrDisplayList *list,
                                                  double width);
QGR_API QgrStatus qgr_display_list_set_fill_alpha(QgrDisplayList *list,
                                                  double alpha);
QGR_API QgrStatus qgr_display_list_set_stroke_alpha(QgrDisplayList *list,
                                                    double alpha);
/* Sets the blend mode snapshotted by later fill/stroke/image commands.
 * Only QgrBlendMode values 0..15 are accepted; NULL/finished list errors
 * follow the other setters. */
QGR_API QgrStatus qgr_display_list_set_blend_mode(QgrDisplayList *list,
                                                  int mode);
/* All six matrix entries must be finite; singular matrices are allowed. */
QGR_API QgrStatus qgr_display_list_set_transform(QgrDisplayList *list,
                                                 const QgrMatrix *matrix);
/* Append a run atomically. Every glyph references a nonempty span
 * starting with MOVE; spans can share segments. The default copies both
 * arrays. Borrowed arrays must stay immutable and alive through the last
 * clone. The paint snapshot is always list-owned. */
QGR_API QgrStatus qgr_display_list_draw_glyphs(
    QgrDisplayList *list, const QgrGlyphSegment *segments, size_t segment_count,
    const QgrPlacedGlyph *glyphs, size_t glyph_count, uint32_t paint_mode);
QGR_API QgrStatus qgr_display_list_draw_glyphs_borrowed(
    QgrDisplayList *list, const QgrGlyphSegment *segments, size_t segment_count,
    const QgrPlacedGlyph *glyphs, size_t glyph_count, uint32_t paint_mode);
QGR_API QgrStatus qgr_display_list_draw_glyphs_ex(
    QgrDisplayList *list, const QgrGlyphSegment *segments, size_t segment_count,
    const QgrPlacedGlyph *glyphs, size_t glyph_count, uint32_t paint_mode,
    uint32_t flags);
QGR_API QgrStatus qgr_display_list_draw_glyphs_with_font(
    QgrDisplayList *list, const QgrGlyphSegment *segments, size_t segment_count,
    const QgrPlacedGlyph *glyphs, size_t glyph_count, uint32_t paint_mode,
    uint32_t flags, size_t font_size, uint64_t font_identity);

/* Saves/restores colour, alpha, line width, blend mode and transform and appends a
 * QGR_COMMAND_SAVE/RESTORE scope marker. Depth is capped at
 * QGR_DISPLAY_LIST_MAX_SAVE_DEPTH. */
QGR_API QgrStatus qgr_display_list_save_state(QgrDisplayList *list);
QGR_API QgrStatus qgr_display_list_restore_state(QgrDisplayList *list);

/* Append resolved path primitives using the current transform. Coordinates
 * must be finite. */
QGR_API QgrStatus qgr_display_list_move_to(QgrDisplayList *list, double x,
                                           double y);
QGR_API QgrStatus qgr_display_list_line_to(QgrDisplayList *list, double x,
                                           double y);
QGR_API QgrStatus qgr_display_list_curve_to(QgrDisplayList *list, double x1,
                                            double y1, double x2, double y2,
                                            double x3, double y3);
QGR_API QgrStatus qgr_display_list_close_path(QgrDisplayList *list);
QGR_API QgrStatus qgr_display_list_rect(QgrDisplayList *list, double x,
                                        double y, double width, double height);

/* Paint/clip the current path and snapshot the current state. Only
 * QGR_FILL_RULE_NONZERO and QGR_FILL_RULE_EVEN_ODD are accepted. */
QGR_API QgrStatus qgr_display_list_fill(QgrDisplayList *list, int rule);
QGR_API QgrStatus qgr_display_list_stroke(QgrDisplayList *list);
QGR_API QgrStatus qgr_display_list_clip(QgrDisplayList *list, int rule);
QGR_API QgrStatus qgr_display_list_end_path(QgrDisplayList *list);

/* Appends a draw of an existing resource at the unit-square placement
 * (x,y,width,height) under the current transform. The command snapshots the
 * current fill alpha. Invalid/absent image index or non-finite placement
 * returns INVALID_ARGUMENT. */
QGR_API QgrStatus qgr_display_list_draw_image(
    QgrDisplayList *list, uint32_t image_index, double x, double y,
    double width, double height);
/* Appends an unbounded/clip-driven gradient paint for an existing resource
 * using the current transform, fill alpha and blend mode. */
QGR_API QgrStatus qgr_display_list_draw_gradient(QgrDisplayList *list,
                                                 uint32_t gradient_index);
/* Appends a Gouraud mesh draw for an existing resource using current
 * transform, fill alpha and blend mode. */
QGR_API QgrStatus qgr_display_list_draw_mesh(QgrDisplayList *list,
                                             uint32_t mesh_index);
/*
 * Paints the current path with an existing pattern resource. fill_pattern
 * snapshots the current fill colour/alpha/rule/blend mode; stroke_pattern
 * snapshots the current stroke colour/alpha/line width/blend mode. The
 * pattern index must already exist and the fill rule must be nonzero or
 * even-odd. Missing resources return INVALID_ARGUMENT without appending.
 */
QGR_API QgrStatus qgr_display_list_fill_pattern(QgrDisplayList *list,
                                                uint32_t pattern_index,
                                                int rule);
QGR_API QgrStatus qgr_display_list_stroke_pattern(QgrDisplayList *list,
                                                  uint32_t pattern_index);
/*
 * Soft-mask scope markers. begin appends SOFT_MASK_BEGIN and opens a scope;
 * following paint commands until the matching end define mask coverage.
 * Scopes nest in stream order up to QGR_DISPLAY_LIST_MAX_SOFT_MASK_DEPTH
 * (16); begin beyond the limit returns ERR_RESOURCE_LIMIT without appending.
 * end closes the innermost open scope; without one returns ERR_STATE_UNDERFLOW.
 * finish fails with
 * ERR_STATE_BALANCE while a scope is open. luminosity is normalized to 0/1.
 */
QGR_API QgrStatus qgr_display_list_begin_soft_mask(QgrDisplayList *list,
                                                   int luminosity);
QGR_API QgrStatus qgr_display_list_end_soft_mask(QgrDisplayList *list);
/* Current nesting depth of soft-mask scopes; NULL returns 0. */
QGR_API size_t qgr_display_list_soft_mask_depth(const QgrDisplayList *list);
/*
 * Transparency-group scope markers. begin appends GROUP_BEGIN with isolated
 * and knockout normalized to 0/1, snapshots the current fill alpha, stroke
 * alpha and blend mode into the command and opens a scope; following commands
 * until the matching end are the group contents. Scopes nest in stream order
 * up to QGR_DISPLAY_LIST_MAX_GROUP_DEPTH (16); begin beyond the limit returns
 * ERR_RESOURCE_LIMIT without appending. end closes the innermost open scope;
 * without one it returns ERR_STATE_UNDERFLOW. finish fails with
 * ERR_STATE_BALANCE while a group scope is open. Markers do not save, restore
 * or alter builder state; producers emit explicit save/restore and state
 * changes as needed. Evaluating isolation/knockout, the group's backdrop and
 * compositing it back with the snapshotted alpha/blend is a consumer concern.
 */
QGR_API QgrStatus qgr_display_list_begin_group(QgrDisplayList *list,
                                               int isolated, int knockout);
QGR_API QgrStatus qgr_display_list_end_group(QgrDisplayList *list);
/* Current nesting depth of group scopes; NULL returns 0. */
QGR_API size_t qgr_display_list_group_depth(const QgrDisplayList *list);

/*
 * Freezes the builder. Fails with STATE_BALANCE when saved states, soft-mask
 * scopes or group scopes remain open.
 * Repeated finish on a balanced list returns OK. All mutating entry points
 * then return FINALIZED. Read accessors are valid before and after finish,
 * but only a finished list is immutable/thread-safe for readers. Command and
 * image pointers are borrowed until the next builder mutation or destroy.
 */
QGR_API QgrStatus qgr_display_list_finish(QgrDisplayList *list);
QGR_API int qgr_display_list_is_finished(const QgrDisplayList *list);
QGR_API size_t qgr_display_list_command_count(const QgrDisplayList *list);
QGR_API const QgrDisplayCommand *qgr_display_list_command_at(
    const QgrDisplayList *list, size_t index);

#ifdef __cplusplus
}
#endif
#endif /* QUIREWISE_GRAPHICS_DISPLAY_LIST_H */

/*
 * Device-independent display list and shared image resources.
 *
 * This unit owns all command/resource storage. It has no dependency on PDF,
 * view, codecs, rasterizers or device pixels; callers provide generic image
 * bytes and a media-type hint. State is resolved into each paint command when
 * appended, and finish() freezes the list into an immutable snapshot.
 */
#include "quirewise/graphics/display_list.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct QgrBuilderState {
    QgrMatrix matrix;
    double fill[3];
    double stroke[3];
    double line_width;
    double fill_alpha;
    double stroke_alpha;
    int blend_mode;
} QgrBuilderState;

/* Resource payloads are immutable once stored and reference counted, so a
 * clone (qgr_display_list_clone) can share them without copying bytes. A
 * borrowed resource only shares its descriptor; its external payload is never
 * freed here. */
typedef struct QgrSharedImage {
    size_t refs;
    int borrowed;
    QgrImageResource view;
} QgrSharedImage;

typedef struct QgrSharedGradient {
    size_t refs;
    int borrowed;
    QgrGradientResource view;
} QgrSharedGradient;

typedef struct QgrSharedMesh {
    size_t refs;
    int borrowed;
    QgrMeshResource view;
} QgrSharedMesh;

typedef struct QgrSharedPattern {
    size_t refs;
    int borrowed;
    QgrPatternResource view;
    QgrDisplayList *owned_content;
} QgrSharedPattern;

typedef struct QgrStoredImage {
    QgrSharedImage *shared;
} QgrStoredImage;

typedef struct QgrStoredGradient {
    QgrSharedGradient *shared;
} QgrStoredGradient;

typedef struct QgrStoredMesh {
    QgrSharedMesh *shared;
} QgrStoredMesh;

typedef struct QgrStoredPattern {
    QgrSharedPattern *shared;
} QgrStoredPattern;

static void shared_image_release(QgrSharedImage *shared) {
    if (shared == NULL) return;
    if (--shared->refs != 0u) return;
    if (!shared->borrowed) {
        free((void *)shared->view.data);
        free((void *)shared->view.media_type);
        free((void *)shared->view.mask);
    }
    free(shared);
}

static void shared_gradient_release(QgrSharedGradient *shared) {
    if (shared == NULL) return;
    if (--shared->refs != 0u) return;
    if (!shared->borrowed) {
        free((void *)shared->view.stops);
    }
    free(shared);
}

static void shared_mesh_release(QgrSharedMesh *shared) {
    if (shared == NULL) return;
    if (--shared->refs != 0u) return;
    if (!shared->borrowed) {
        free((void *)shared->view.vertices);
        free((void *)shared->view.triangles);
    }
    free(shared);
}

static void shared_pattern_release(QgrSharedPattern *shared) {
    if (shared == NULL) return;
    if (--shared->refs != 0u) return;
    if (!shared->borrowed && shared->owned_content != NULL) {
        qgr_display_list_destroy(shared->owned_content);
    }
    free(shared);
}

struct QgrDisplayList {
    QgrDisplayCommand *commands;
    size_t command_count;
    size_t command_capacity;
    QgrStoredImage *images;
    size_t image_count;
    size_t image_capacity;
    QgrStoredGradient *gradients;
    size_t gradient_count;
    size_t gradient_capacity;
    QgrStoredMesh *meshes;
    size_t mesh_count;
    size_t mesh_capacity;
    QgrStoredPattern *patterns;
    size_t pattern_count;
    size_t pattern_capacity;
    size_t image_bytes;
    size_t gradient_bytes;
    size_t mesh_bytes;
    size_t pattern_bytes;
    size_t glyph_bytes;
    int has_glyphs;
    int pending_text_clip;
    size_t owned_bytes;
    size_t budget_bytes;
    QgrBuilderState state;
    QgrBuilderState saved[QGR_DISPLAY_LIST_MAX_SAVE_DEPTH];
    size_t save_depth;
    size_t soft_mask_depth;
    size_t group_depth;
    int finished;
};

static QgrStatus list_mutable(const QgrDisplayList *list) {
    if (list == NULL) return QGR_STATUS_ERR_INVALID_ARGUMENT;
    if (list->finished) return QGR_STATUS_ERR_FINALIZED;
    return QGR_STATUS_OK;
}

static int all_finite(const double *values, size_t count) {
    size_t i;
    if (values == NULL) return 0;
    for (i = 0u; i < count; ++i) {
        if (!isfinite(values[i])) return 0;
    }
    return 1;
}

static int finite_color(double value) {
    return isfinite(value);
}

static int resource_budget_allows(const QgrDisplayList *list, size_t bytes) {
    if (list->budget_bytes == 0u) return 1;
    if (list->owned_bytes > list->budget_bytes) return 0;
    return bytes <= list->budget_bytes - list->owned_bytes;
}

static int matrix_finite(const QgrMatrix *matrix) {
    return matrix != NULL && isfinite(matrix->a) && isfinite(matrix->b) &&
           isfinite(matrix->c) && isfinite(matrix->d) && isfinite(matrix->e) &&
           isfinite(matrix->f);
}

static double clamp01(double value) {
    if (value < 0.0) return 0.0;
    if (value > 1.0) return 1.0;
    return value;
}

static QgrStatus list_append(QgrDisplayList *list, uint32_t kind,
                             QgrDisplayCommand **out) {
    QgrDisplayCommand *command;
    if (list->pending_text_clip && kind != QGR_COMMAND_DRAW_GLYPHS)
        return QGR_STATUS_ERR_STATE_BALANCE;
    if (list->command_count == list->command_capacity) {
        size_t next = list->command_capacity == 0u
                          ? 32u
                          : list->command_capacity * 2u;
        QgrDisplayCommand *grown;
        if (next < list->command_capacity ||
            next > SIZE_MAX / sizeof(QgrDisplayCommand)) {
            return QGR_STATUS_ERR_RESOURCE_LIMIT;
        }
        grown = (QgrDisplayCommand *)realloc(
            list->commands, next * sizeof(QgrDisplayCommand));
        if (grown == NULL) return QGR_STATUS_ERR_OUT_OF_MEMORY;
        list->commands = grown;
        list->command_capacity = next;
    }
    command = &list->commands[list->command_count++];
    memset(command, 0, sizeof(*command));
    command->kind = kind;
    command->size = (uint32_t)sizeof(QgrDisplayCommand);
    command->matrix = list->state.matrix;
    if (out != NULL) *out = command;
    return QGR_STATUS_OK;
}

/* Runs are referenced directly by commands, so no index remap or
 * unreferenced table entry is needed during resource compaction. */
typedef struct QgrSharedGlyphRun {
    QgrGlyphRun view; /* first member, exposed through command.data.glyph_run */
    size_t refs;
    int borrowed;
} QgrSharedGlyphRun;

static void glyph_run_release(const QgrGlyphRun *run) {
    QgrSharedGlyphRun *shared = (QgrSharedGlyphRun *)run;
    if (--shared->refs != 0u) return;
    if (!shared->borrowed) {
        free((void *)shared->view.glyphs);
        free((void *)shared->view.segments);
    }
    free(shared);
}

static int glyph_segments_valid(const QgrGlyphSegment *segments, size_t count) {
    size_t i;
    int open = 0;
    for (i = 0; i < count; ++i) {
        size_t coords;
        switch (segments[i].verb) {
        case QGR_GLYPH_MOVE: open = 1; coords = 2; break;
        case QGR_GLYPH_LINE: coords = 2; break;
        case QGR_GLYPH_QUAD: coords = 4; break;
        case QGR_GLYPH_CUBIC: coords = 6; break;
        case QGR_GLYPH_CLOSE:
            if (!open) return 0;
            open = 0;
            continue;
        default: return 0;
        }
        if (!open || !all_finite(segments[i].xy, coords)) return 0;
    }
    return 1;
}

static QgrStatus append_glyph_run(
    QgrDisplayList *list, const QgrGlyphSegment *segments, size_t segment_count,
    const QgrPlacedGlyph *glyphs, size_t glyph_count, uint32_t mode,
    uint32_t flags, size_t font_size, uint64_t font_identity, int borrowed) {
    QgrStatus status = list_mutable(list);
    size_t sb, gb, bytes, i;
    QgrSharedGlyphRun *shared;
    QgrGlyphRun *run;
    QgrDisplayCommand *command;
    if (status != QGR_STATUS_OK) return status;
    if (!segments || !glyphs || !segment_count || !glyph_count ||
        mode > QGR_TEXT_CLIP ||
        ((flags & QGR_GLYPH_RUN_FLAG_DEFER_CLIP) && mode < QGR_TEXT_FILL_CLIP) ||
        (flags & ~(QGR_GLYPH_RUN_FLAG_LEGACY_QUAD |
                   QGR_GLYPH_RUN_FLAG_PROVENANCE |
                   QGR_GLYPH_RUN_FLAG_DEFER_CLIP)) != 0u)
        return QGR_STATUS_ERR_INVALID_ARGUMENT;
    if (segment_count > SIZE_MAX / sizeof(*segments) ||
        glyph_count > SIZE_MAX / sizeof(*glyphs))
        return QGR_STATUS_ERR_RESOURCE_LIMIT;
    sb = segment_count * sizeof(*segments);
    gb = glyph_count * sizeof(*glyphs);
    if (sb > SIZE_MAX - gb) return QGR_STATUS_ERR_RESOURCE_LIMIT;
    bytes = borrowed ? 0u : sb + gb;
    if (bytes > SIZE_MAX - list->owned_bytes || !resource_budget_allows(list, bytes))
        return QGR_STATUS_ERR_RESOURCE_LIMIT;
    if (!glyph_segments_valid(segments, segment_count))
        return QGR_STATUS_ERR_INVALID_ARGUMENT;
    for (i = 0; i < glyph_count; ++i) {
        const QgrPlacedGlyph *glyph = &glyphs[i];
        if ((flags & QGR_GLYPH_RUN_FLAG_PROVENANCE) &&
            (glyph->reserved & ~(QGR_GLYPH_SUBSTITUTED | QGR_GLYPH_SELF_DRAWN)))
            return QGR_STATUS_ERR_INVALID_ARGUMENT;
        if (!glyph->segment_count || glyph->first_segment >= segment_count ||
            glyph->segment_count > segment_count - glyph->first_segment ||
            segments[glyph->first_segment].verb != QGR_GLYPH_MOVE ||
            !matrix_finite(&glyph->placement))
            return QGR_STATUS_ERR_INVALID_ARGUMENT;
    }
    shared = (QgrSharedGlyphRun *)calloc(1u, sizeof(*shared));
    if (!shared) return QGR_STATUS_ERR_OUT_OF_MEMORY;
    shared->refs = 1u;
    shared->borrowed = borrowed;
    run = &shared->view;
    if (borrowed) {
        run->segments = segments;
        run->glyphs = glyphs;
    } else {
        QgrGlyphSegment *seg_copy = (QgrGlyphSegment *)malloc(sb);
        QgrPlacedGlyph *glyph_copy = (QgrPlacedGlyph *)malloc(gb);
        if (!seg_copy || !glyph_copy) {
            free(seg_copy);
            free(glyph_copy);
            free(shared);
            return QGR_STATUS_ERR_OUT_OF_MEMORY;
        }
        memcpy(seg_copy, segments, sb);
        memcpy(glyph_copy, glyphs, gb);
        run->segments = seg_copy;
        run->glyphs = glyph_copy;
    }
    run->segment_count = segment_count;
    run->glyph_count = glyph_count;
    run->paint_mode = mode;
    run->flags = flags;
    run->font_identity = font_identity;
    run->font_size = font_size;
    memcpy(run->fill, list->state.fill, sizeof(run->fill));
    memcpy(run->stroke, list->state.stroke, sizeof(run->stroke));
    run->fill_alpha = list->state.fill_alpha;
    run->stroke_alpha = list->state.stroke_alpha;
    run->line_width = list->state.line_width;
    run->blend_mode = list->state.blend_mode;
    status = list_append(list, QGR_COMMAND_DRAW_GLYPHS, &command);
    if (status != QGR_STATUS_OK) {
        glyph_run_release(run);
        return status;
    }
    command->data.glyph_run = run;
    if (mode >= QGR_TEXT_FILL_CLIP)
        list->pending_text_clip = (flags & QGR_GLYPH_RUN_FLAG_DEFER_CLIP) != 0u;
    list->has_glyphs = 1;
    list->glyph_bytes += bytes;
    list->owned_bytes += bytes;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_draw_glyphs(
    QgrDisplayList *list, const QgrGlyphSegment *segments, size_t segment_count,
    const QgrPlacedGlyph *glyphs, size_t glyph_count, uint32_t mode) {
    return append_glyph_run(list, segments, segment_count, glyphs, glyph_count,
                            mode, 0u, 0u, 0u, 0);
}

QgrStatus qgr_display_list_draw_glyphs_borrowed(
    QgrDisplayList *list, const QgrGlyphSegment *segments, size_t segment_count,
    const QgrPlacedGlyph *glyphs, size_t glyph_count, uint32_t mode) {
    return append_glyph_run(list, segments, segment_count, glyphs, glyph_count,
                            mode, 0u, 0u, 0u, 1);
}

QgrStatus qgr_display_list_draw_glyphs_ex(
    QgrDisplayList *list, const QgrGlyphSegment *segments, size_t segment_count,
    const QgrPlacedGlyph *glyphs, size_t glyph_count, uint32_t mode,
    uint32_t flags) {
    return append_glyph_run(list, segments, segment_count, glyphs, glyph_count,
                            mode, flags, 0u, 0u, 0);
}

QgrStatus qgr_display_list_draw_glyphs_with_font(
    QgrDisplayList *list, const QgrGlyphSegment *segments, size_t segment_count,
    const QgrPlacedGlyph *glyphs, size_t glyph_count, uint32_t mode,
    uint32_t flags, size_t font_size, uint64_t font_identity) {
    return append_glyph_run(list, segments, segment_count, glyphs, glyph_count,
                            mode, flags, font_size, font_identity, 0);
}

QgrDisplayList *qgr_display_list_create(void) {
    QgrDisplayList *list = (QgrDisplayList *)calloc(1u, sizeof(*list));
    if (list == NULL) return NULL;
    list->state.matrix.a = 1.0;
    list->state.matrix.d = 1.0;
    list->state.line_width = 1.0;
    list->state.fill_alpha = 1.0;
    list->state.stroke_alpha = 1.0;
    return list;
}

void qgr_display_list_destroy(QgrDisplayList *list) {
    size_t i;
    if (list == NULL) return;
    for (i = 0u; i < list->image_count; ++i) {
        shared_image_release(list->images[i].shared);
    }
    free(list->images);
    for (i = 0u; i < list->gradient_count; ++i) {
        shared_gradient_release(list->gradients[i].shared);
    }
    free(list->gradients);
    for (i = 0u; i < list->mesh_count; ++i) {
        shared_mesh_release(list->meshes[i].shared);
    }
    free(list->meshes);
    for (i = 0u; i < list->pattern_count; ++i) {
        shared_pattern_release(list->patterns[i].shared);
    }
    free(list->patterns);
    for (i = 0; list->has_glyphs && i < list->command_count; ++i) {
        if (list->commands[i].kind == QGR_COMMAND_DRAW_GLYPHS)
            glyph_run_release(list->commands[i].data.glyph_run);
    }
    free(list->commands);
    free(list);
}

static QgrStatus display_list_add_image_impl(QgrDisplayList *list,
                                             const QgrImageResource *image,
                                             uint32_t *out_index,
                                             int borrowed) {
    QgrStatus status = list_mutable(list);
    QgrImageResource copy;
    QgrStoredImage stored;
    char *media_type = NULL;
    size_t media_length;
    size_t additional = 0u;
    size_t i;
    if (status != QGR_STATUS_OK) return status;
    if (image == NULL || image->data == NULL || image->size == 0u ||
        image->media_type == NULL || image->media_type[0] == '\0' ||
        image->width == 0u || image->height == 0u ||
        !(image->bits_per_component == 1 ||
          image->bits_per_component == 2 ||
          image->bits_per_component == 4 ||
          image->bits_per_component == 8 ||
          image->bits_per_component == 16) ||
        !(image->color_components == 1 || image->color_components == 3 ||
          image->color_components == 4)) {
        return QGR_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (image->mask != NULL &&
        (image->mask_size == 0u || image->mask_width == 0u ||
         image->mask_height == 0u)) {
        return QGR_STATUS_ERR_INVALID_ARGUMENT;
    }
    media_length = strlen(image->media_type);
    if (media_length == SIZE_MAX) return QGR_STATUS_ERR_RESOURCE_LIMIT;
    if (!borrowed) {
        if (image->size > SIZE_MAX - (media_length + 1u)) {
            return QGR_STATUS_ERR_RESOURCE_LIMIT;
        }
        additional = image->size + media_length + 1u;
        if (image->mask != NULL) {
            if (additional > SIZE_MAX - image->mask_size) {
                return QGR_STATUS_ERR_RESOURCE_LIMIT;
            }
            additional += image->mask_size;
        }
        if (!resource_budget_allows(list, additional)) {
            return QGR_STATUS_ERR_RESOURCE_LIMIT;
        }
    }
    if (list->image_count >= (size_t)UINT32_MAX) {
        return QGR_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (list->image_count == list->image_capacity) {
        size_t next = list->image_capacity == 0u ? 4u
                                                 : list->image_capacity * 2u;
        QgrStoredImage *grown;
        if (next < list->image_capacity ||
            next > SIZE_MAX / sizeof(QgrStoredImage)) {
            return QGR_STATUS_ERR_RESOURCE_LIMIT;
        }
        grown = (QgrStoredImage *)realloc(
            list->images, next * sizeof(QgrStoredImage));
        if (grown == NULL) return QGR_STATUS_ERR_OUT_OF_MEMORY;
        list->images = grown;
        list->image_capacity = next;
    }
    memset(&copy, 0, sizeof(copy));
    memset(&stored, 0, sizeof(stored));
    if (borrowed) {
        copy = *image;
        copy.has_decode = copy.has_decode ? 1 : 0;
        if (!copy.has_decode) memset(copy.decode, 0, sizeof(copy.decode));
        {
            QgrSharedImage *shared =
                (QgrSharedImage *)calloc(1u, sizeof(*shared));
            if (shared == NULL) return QGR_STATUS_ERR_OUT_OF_MEMORY;
            shared->refs = 1u;
            shared->borrowed = 1;
            shared->view = copy;
            stored.shared = shared;
        }
        list->images[list->image_count] = stored;
        if (out_index != NULL) *out_index = (uint32_t)list->image_count;
        ++list->image_count;
        return QGR_STATUS_OK;
    }
    media_type = (char *)malloc(media_length + 1u);
    copy.data = (const uint8_t *)malloc(image->size);
    if (image->mask != NULL) {
        copy.mask = (const uint8_t *)malloc(image->mask_size);
    }
    if (media_type == NULL || copy.data == NULL ||
        (image->mask != NULL && copy.mask == NULL)) {
        free(media_type);
        free((void *)copy.data);
        free((void *)copy.mask);
        return QGR_STATUS_ERR_OUT_OF_MEMORY;
    }
    memcpy(media_type, image->media_type, media_length + 1u);
    memcpy((void *)copy.data, image->data, image->size);
    copy.media_type = media_type;
    copy.size = image->size;
    copy.width = image->width;
    copy.height = image->height;
    copy.bits_per_component = image->bits_per_component;
    copy.color_components = image->color_components;
    if (image->mask != NULL) {
        memcpy((void *)copy.mask, image->mask, image->mask_size);
        copy.mask_size = image->mask_size;
        copy.mask_width = image->mask_width;
        copy.mask_height = image->mask_height;
    }
    copy.has_decode = image->has_decode ? 1 : 0;
    if (copy.has_decode) {
        for (i = 0u; i < 6u; ++i) copy.decode[i] = image->decode[i];
    }
    {
        QgrSharedImage *shared =
            (QgrSharedImage *)calloc(1u, sizeof(*shared));
        if (shared == NULL) {
            free(media_type);
            free((void *)copy.data);
            free((void *)copy.mask);
            return QGR_STATUS_ERR_OUT_OF_MEMORY;
        }
        shared->refs = 1u;
        shared->borrowed = 0;
        shared->view = copy;
        stored.shared = shared;
    }
    list->images[list->image_count] = stored;
    if (out_index != NULL) *out_index = (uint32_t)list->image_count;
    list->image_bytes += additional;
    list->owned_bytes += additional;
    ++list->image_count;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_add_image(QgrDisplayList *list,
                                     const QgrImageResource *image,
                                     uint32_t *out_index) {
    return display_list_add_image_impl(list, image, out_index, 0);
}

QgrStatus qgr_display_list_add_image_borrowed(QgrDisplayList *list,
                                              const QgrImageResource *image,
                                              uint32_t *out_index) {
    return display_list_add_image_impl(list, image, out_index, 1);
}

size_t qgr_display_list_image_count(const QgrDisplayList *list) {
    return list != NULL ? list->image_count : 0u;
}

const QgrImageResource *qgr_display_list_image_at(
    const QgrDisplayList *list, uint32_t index) {
    if (list == NULL || (size_t)index >= list->image_count) return NULL;
    return &list->images[index].shared->view;
}

static int gradient_finite(const QgrGradientResource *gradient) {
    size_t i;
    if (gradient == NULL ||
        (gradient->kind != QGR_GRADIENT_AXIAL &&
         gradient->kind != QGR_GRADIENT_RADIAL)) {
        return 0;
    }
    if (!isfinite(gradient->x0) || !isfinite(gradient->y0) ||
        !isfinite(gradient->x1) || !isfinite(gradient->y1) ||
        !isfinite(gradient->r0) || !isfinite(gradient->r1) ||
        !isfinite(gradient->exponent) ||
        !all_finite(gradient->c0, 3u) ||
        !all_finite(gradient->c1, 3u)) {
        return 0;
    }
    if (gradient->stop_count > 0u && gradient->stops == NULL) return 0;
    for (i = 0u; i < gradient->stop_count; ++i) {
        if (!isfinite(gradient->stops[i].t) ||
            !finite_color(gradient->stops[i].r) ||
            !finite_color(gradient->stops[i].g) ||
            !finite_color(gradient->stops[i].b)) {
            return 0;
        }
    }
    return 1;
}

static QgrStatus display_list_add_gradient_impl(QgrDisplayList *list,
                                                const QgrGradientResource *gradient,
                                                uint32_t *out_index,
                                                int borrowed) {
    QgrStatus status = list_mutable(list);
    QgrGradientResource copy;
    QgrGradientStop *stops = NULL;
    size_t additional = 0u;
    size_t i;
    if (status != QGR_STATUS_OK) return status;
    if (!gradient_finite(gradient)) return QGR_STATUS_ERR_INVALID_ARGUMENT;
    if (gradient->stop_count > (size_t)UINT32_MAX ||
        gradient->stop_count > SIZE_MAX / sizeof(QgrGradientStop)) {
        return QGR_STATUS_ERR_RESOURCE_LIMIT;
    }
    additional = borrowed ? 0u
                          : gradient->stop_count * sizeof(QgrGradientStop);
    if (!resource_budget_allows(list, additional)) {
        return QGR_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (list->gradient_count >= (size_t)UINT32_MAX) {
        return QGR_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (list->gradient_count == list->gradient_capacity) {
        size_t next = list->gradient_capacity == 0u
                          ? 4u
                          : list->gradient_capacity * 2u;
        QgrStoredGradient *grown;
        if (next < list->gradient_capacity ||
            next > SIZE_MAX / sizeof(QgrStoredGradient)) {
            return QGR_STATUS_ERR_RESOURCE_LIMIT;
        }
        grown = (QgrStoredGradient *)realloc(
            list->gradients, next * sizeof(QgrStoredGradient));
        if (grown == NULL) return QGR_STATUS_ERR_OUT_OF_MEMORY;
        list->gradients = grown;
        list->gradient_capacity = next;
    }
    memset(&copy, 0, sizeof(copy));
    copy.kind = gradient->kind;
    copy.x0 = gradient->x0;
    copy.y0 = gradient->y0;
    copy.x1 = gradient->x1;
    copy.y1 = gradient->y1;
    if (copy.kind == QGR_GRADIENT_RADIAL) {
        copy.r0 = gradient->r0;
        copy.r1 = gradient->r1;
    }
    for (i = 0u; i < 3u; ++i) {
        copy.c0[i] = clamp01(gradient->c0[i]);
        copy.c1[i] = clamp01(gradient->c1[i]);
    }
    copy.exponent = gradient->exponent;
    copy.extend0 = gradient->extend0 ? 1 : 0;
    copy.extend1 = gradient->extend1 ? 1 : 0;
    if (gradient->stop_count > 0u && borrowed) {
        for (i = 0u; i < gradient->stop_count; ++i) {
            if (gradient->stops[i].r < 0.0 || gradient->stops[i].r > 1.0 ||
                gradient->stops[i].g < 0.0 || gradient->stops[i].g > 1.0 ||
                gradient->stops[i].b < 0.0 || gradient->stops[i].b > 1.0) {
                return QGR_STATUS_ERR_INVALID_ARGUMENT;
            }
        }
        copy.stops = gradient->stops;
        copy.stop_count = gradient->stop_count;
    } else if (gradient->stop_count > 0u) {
        stops = (QgrGradientStop *)malloc(
            gradient->stop_count * sizeof(QgrGradientStop));
        if (stops == NULL) return QGR_STATUS_ERR_OUT_OF_MEMORY;
        for (i = 0u; i < gradient->stop_count; ++i) {
            stops[i].t = gradient->stops[i].t;
            stops[i].r = clamp01(gradient->stops[i].r);
            stops[i].g = clamp01(gradient->stops[i].g);
            stops[i].b = clamp01(gradient->stops[i].b);
        }
        copy.stops = stops;
        copy.stop_count = gradient->stop_count;
    }
    {
        QgrSharedGradient *shared =
            (QgrSharedGradient *)calloc(1u, sizeof(*shared));
        if (shared == NULL) {
            free(stops);
            return QGR_STATUS_ERR_OUT_OF_MEMORY;
        }
        shared->refs = 1u;
        shared->borrowed = borrowed;
        shared->view = copy;
        list->gradients[list->gradient_count].shared = shared;
    }
    if (out_index != NULL) *out_index = (uint32_t)list->gradient_count;
    list->gradient_bytes += additional;
    list->owned_bytes += additional;
    ++list->gradient_count;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_add_gradient(QgrDisplayList *list,
                                        const QgrGradientResource *gradient,
                                        uint32_t *out_index) {
    return display_list_add_gradient_impl(list, gradient, out_index, 0);
}

QgrStatus qgr_display_list_add_gradient_borrowed(
    QgrDisplayList *list, const QgrGradientResource *gradient,
    uint32_t *out_index) {
    return display_list_add_gradient_impl(list, gradient, out_index, 1);
}

size_t qgr_display_list_gradient_count(const QgrDisplayList *list) {
    return list != NULL ? list->gradient_count : 0u;
}

const QgrGradientResource *qgr_display_list_gradient_at(
    const QgrDisplayList *list, uint32_t index) {
    if (list == NULL || (size_t)index >= list->gradient_count) return NULL;
    return &list->gradients[index].shared->view;
}

static QgrStatus display_list_add_mesh_impl(QgrDisplayList *list,
                                            const QgrMeshResource *mesh,
                                            uint32_t *out_index,
                                            int borrowed) {
    QgrStatus status = list_mutable(list);
    QgrGouraudVertex *vertices;
    QgrMeshTriangle *triangles;
    size_t vertex_bytes;
    size_t triangle_bytes;
    size_t additional;
    size_t i;
    if (status != QGR_STATUS_OK) return status;
    if (mesh == NULL || mesh->vertices == NULL || mesh->triangles == NULL ||
        mesh->vertex_count == 0u || mesh->triangle_count == 0u ||
        mesh->vertex_count > (size_t)UINT32_MAX ||
        mesh->triangle_count > (size_t)UINT32_MAX ||
        mesh->vertex_count > SIZE_MAX / sizeof(QgrGouraudVertex) ||
        mesh->triangle_count > SIZE_MAX / sizeof(QgrMeshTriangle)) {
        return QGR_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (list->mesh_count >= (size_t)UINT32_MAX) {
        return QGR_STATUS_ERR_RESOURCE_LIMIT;
    }
    for (i = 0u; i < mesh->vertex_count; ++i) {
        const QgrGouraudVertex *v = &mesh->vertices[i];
        if (!isfinite(v->x) || !isfinite(v->y) || !isfinite(v->r) ||
            !isfinite(v->g) || !isfinite(v->b)) {
            return QGR_STATUS_ERR_INVALID_ARGUMENT;
        }
        if (borrowed &&
            (v->r < 0.0 || v->r > 1.0 || v->g < 0.0 || v->g > 1.0 ||
             v->b < 0.0 || v->b > 1.0)) {
            return QGR_STATUS_ERR_INVALID_ARGUMENT;
        }
    }
    for (i = 0u; i < mesh->triangle_count; ++i) {
        const QgrMeshTriangle *t = &mesh->triangles[i];
        if ((size_t)t->v0 >= mesh->vertex_count ||
            (size_t)t->v1 >= mesh->vertex_count ||
            (size_t)t->v2 >= mesh->vertex_count) {
            return QGR_STATUS_ERR_INVALID_ARGUMENT;
        }
    }
    vertex_bytes = mesh->vertex_count * sizeof(QgrGouraudVertex);
    triangle_bytes = mesh->triangle_count * sizeof(QgrMeshTriangle);
    if (vertex_bytes > SIZE_MAX - triangle_bytes) {
        return QGR_STATUS_ERR_RESOURCE_LIMIT;
    }
    additional = borrowed ? 0u : vertex_bytes + triangle_bytes;
    if (!resource_budget_allows(list, additional)) {
        return QGR_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (list->mesh_count == list->mesh_capacity) {
        size_t next = list->mesh_capacity == 0u ? 4u
                                                : list->mesh_capacity * 2u;
        QgrStoredMesh *grown;
        if (next < list->mesh_capacity ||
            next > SIZE_MAX / sizeof(QgrStoredMesh)) {
            return QGR_STATUS_ERR_RESOURCE_LIMIT;
        }
        grown = (QgrStoredMesh *)realloc(
            list->meshes, next * sizeof(QgrStoredMesh));
        if (grown == NULL) return QGR_STATUS_ERR_OUT_OF_MEMORY;
        list->meshes = grown;
        list->mesh_capacity = next;
    }
    if (borrowed) {
        vertices = (QgrGouraudVertex *)mesh->vertices;
        triangles = (QgrMeshTriangle *)mesh->triangles;
    } else {
        vertices = (QgrGouraudVertex *)malloc(
            mesh->vertex_count * sizeof(QgrGouraudVertex));
        triangles = (QgrMeshTriangle *)malloc(
            mesh->triangle_count * sizeof(QgrMeshTriangle));
        if (vertices == NULL || triangles == NULL) {
            free(vertices);
            free(triangles);
            return QGR_STATUS_ERR_OUT_OF_MEMORY;
        }
        for (i = 0u; i < mesh->vertex_count; ++i) {
            vertices[i] = mesh->vertices[i];
            vertices[i].r = clamp01(vertices[i].r);
            vertices[i].g = clamp01(vertices[i].g);
            vertices[i].b = clamp01(vertices[i].b);
        }
        memcpy(triangles, mesh->triangles,
               mesh->triangle_count * sizeof(QgrMeshTriangle));
    }
    {
        QgrSharedMesh *shared =
            (QgrSharedMesh *)calloc(1u, sizeof(*shared));
        if (shared == NULL) {
            if (!borrowed) {
                free(vertices);
                free(triangles);
            }
            return QGR_STATUS_ERR_OUT_OF_MEMORY;
        }
        shared->refs = 1u;
        shared->borrowed = borrowed;
        shared->view.vertices = vertices;
        shared->view.vertex_count = mesh->vertex_count;
        shared->view.triangles = triangles;
        shared->view.triangle_count = mesh->triangle_count;
        list->meshes[list->mesh_count].shared = shared;
    }
    if (out_index != NULL) *out_index = (uint32_t)list->mesh_count;
    list->mesh_bytes += additional;
    list->owned_bytes += additional;
    ++list->mesh_count;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_add_mesh(QgrDisplayList *list,
                                    const QgrMeshResource *mesh,
                                    uint32_t *out_index) {
    return display_list_add_mesh_impl(list, mesh, out_index, 0);
}

QgrStatus qgr_display_list_add_mesh_borrowed(
    QgrDisplayList *list, const QgrMeshResource *mesh,
    uint32_t *out_index) {
    return display_list_add_mesh_impl(list, mesh, out_index, 1);
}

size_t qgr_display_list_mesh_count(const QgrDisplayList *list) {
    return list != NULL ? list->mesh_count : 0u;
}

const QgrMeshResource *qgr_display_list_mesh_at(const QgrDisplayList *list,
                                                uint32_t index) {
    if (list == NULL || (size_t)index >= list->mesh_count) return NULL;
    return &list->meshes[index].shared->view;
}

static int pattern_descriptor_valid(const QgrPatternResource *pattern) {
    if (pattern == NULL || pattern->content == NULL) return 0;
    if (!all_finite(pattern->bbox, 4u) ||
        !(pattern->bbox[2] > pattern->bbox[0]) ||
        !(pattern->bbox[3] > pattern->bbox[1])) {
        return 0;
    }
    if (!isfinite(pattern->xstep) || !isfinite(pattern->ystep) ||
        pattern->xstep == 0.0 || pattern->ystep == 0.0) {
        return 0;
    }
    if (!matrix_finite(&pattern->matrix)) return 0;
    if (pattern->paint_type != (int)QGR_PATTERN_COLORED &&
        pattern->paint_type != (int)QGR_PATTERN_UNCOLORED) {
        return 0;
    }
    return 1;
}

static QgrStatus display_list_add_pattern_impl(
    QgrDisplayList *list, const QgrPatternResource *pattern,
    uint32_t *out_index, int borrowed) {
    QgrStatus status = list_mutable(list);
    QgrDisplayList *owned_content = NULL;
    QgrSharedPattern *shared;
    size_t additional = 0u;
    if (status != QGR_STATUS_OK) return status;
    if (!pattern_descriptor_valid(pattern)) {
        return QGR_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (!borrowed && !qgr_display_list_is_finished(pattern->content)) {
        return QGR_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (list->pattern_count >= (size_t)UINT32_MAX) {
        return QGR_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (!borrowed) {
        additional = pattern->content->owned_bytes;
        if (additional > SIZE_MAX - list->owned_bytes ||
            additional > SIZE_MAX - list->pattern_bytes ||
            !resource_budget_allows(list, additional)) {
            return QGR_STATUS_ERR_RESOURCE_LIMIT;
        }
    }
    if (list->pattern_count == list->pattern_capacity) {
        size_t next = list->pattern_capacity == 0u
                          ? 4u
                          : list->pattern_capacity * 2u;
        QgrStoredPattern *grown;
        if (next < list->pattern_capacity ||
            next > SIZE_MAX / sizeof(QgrStoredPattern)) {
            return QGR_STATUS_ERR_RESOURCE_LIMIT;
        }
        grown = (QgrStoredPattern *)realloc(
            list->patterns, next * sizeof(QgrStoredPattern));
        if (grown == NULL) return QGR_STATUS_ERR_OUT_OF_MEMORY;
        list->patterns = grown;
        list->pattern_capacity = next;
    }
    if (!borrowed) {
        status = qgr_display_list_clone(pattern->content, &owned_content);
        if (status != QGR_STATUS_OK) return status;
    }
    shared = (QgrSharedPattern *)calloc(1u, sizeof(*shared));
    if (shared == NULL) {
        qgr_display_list_destroy(owned_content);
        return QGR_STATUS_ERR_OUT_OF_MEMORY;
    }
    shared->refs = 1u;
    shared->borrowed = borrowed;
    shared->owned_content = owned_content;
    shared->view = *pattern;
    shared->view.has_matrix = pattern->has_matrix ? 1 : 0;
    shared->view.content = borrowed ? pattern->content : owned_content;
    list->patterns[list->pattern_count].shared = shared;
    if (out_index != NULL) *out_index = (uint32_t)list->pattern_count;
    list->pattern_bytes += additional;
    list->owned_bytes += additional;
    ++list->pattern_count;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_add_pattern(QgrDisplayList *list,
                                       const QgrPatternResource *pattern,
                                       uint32_t *out_index) {
    return display_list_add_pattern_impl(list, pattern, out_index, 0);
}

QgrStatus qgr_display_list_add_pattern_borrowed(
    QgrDisplayList *list, const QgrPatternResource *pattern,
    uint32_t *out_index) {
    return display_list_add_pattern_impl(list, pattern, out_index, 1);
}

size_t qgr_display_list_pattern_count(const QgrDisplayList *list) {
    return list != NULL ? list->pattern_count : 0u;
}

const QgrPatternResource *qgr_display_list_pattern_at(
    const QgrDisplayList *list, uint32_t index) {
    if (list == NULL || (size_t)index >= list->pattern_count) return NULL;
    return &list->patterns[index].shared->view;
}

/*
 * Clone the command stream and resource tables. Owned resource payloads
 * (image bytes/media type/mask, gradient stops, mesh vertex and triangle
 * arrays, and pattern resources including their owned tile sub-lists) are
 * immutable and shared by reference count, so the clone copies only the
 * commands and the descriptor tables; the payload pointers returned by the
 * *_at getters are identical in both lists while both live. Each list owns
 * its own tables: adding resources to one (including to an unfinished clone)
 * never mutates or reallocates the other's tables or any shared payload, and
 * destroying one keeps the other valid. The clone copies the finished flag
 * and builder state. On failure *out_list stays NULL.
 */
QgrStatus qgr_display_list_clone(const QgrDisplayList *source,
                                 QgrDisplayList **out_list) {
    QgrDisplayList *copy;
    size_t i;
    if (out_list == NULL) return QGR_STATUS_ERR_INVALID_ARGUMENT;
    *out_list = NULL;
    if (source == NULL) return QGR_STATUS_ERR_INVALID_ARGUMENT;
    copy = (QgrDisplayList *)calloc(1u, sizeof(*copy));
    if (copy == NULL) return QGR_STATUS_ERR_OUT_OF_MEMORY;
    copy->state = source->state;
    copy->save_depth = source->save_depth;
    if (source->save_depth > 0u) {
        memcpy(copy->saved, source->saved,
               source->save_depth * sizeof(QgrBuilderState));
    }
    copy->soft_mask_depth = source->soft_mask_depth;
    copy->group_depth = source->group_depth;
    copy->finished = source->finished;
    copy->budget_bytes = source->budget_bytes;
    if (source->command_count > 0u) {
        copy->commands = (QgrDisplayCommand *)malloc(
            source->command_count * sizeof(QgrDisplayCommand));
        if (copy->commands == NULL) goto out_of_memory;
        memcpy(copy->commands, source->commands,
               source->command_count * sizeof(QgrDisplayCommand));
        copy->command_count = source->command_count;
        copy->command_capacity = source->command_count;
    }
    if (source->image_count > 0u) {
        copy->images = (QgrStoredImage *)calloc(source->image_count,
                                                sizeof(QgrStoredImage));
        if (copy->images == NULL) goto out_of_memory;
        copy->image_count = source->image_count;
        copy->image_capacity = source->image_count;
        for (i = 0u; i < source->image_count; ++i) {
            copy->images[i].shared = source->images[i].shared;
            if (copy->images[i].shared != NULL) {
                copy->images[i].shared->refs++;
            }
        }
    }
    if (source->gradient_count > 0u) {
        copy->gradients = (QgrStoredGradient *)calloc(
            source->gradient_count, sizeof(QgrStoredGradient));
        if (copy->gradients == NULL) goto out_of_memory;
        copy->gradient_count = source->gradient_count;
        copy->gradient_capacity = source->gradient_count;
        for (i = 0u; i < source->gradient_count; ++i) {
            copy->gradients[i].shared = source->gradients[i].shared;
            if (copy->gradients[i].shared != NULL) {
                copy->gradients[i].shared->refs++;
            }
        }
    }
    if (source->mesh_count > 0u) {
        copy->meshes = (QgrStoredMesh *)calloc(source->mesh_count,
                                               sizeof(QgrStoredMesh));
        if (copy->meshes == NULL) goto out_of_memory;
        copy->mesh_count = source->mesh_count;
        copy->mesh_capacity = source->mesh_count;
        for (i = 0u; i < source->mesh_count; ++i) {
            copy->meshes[i].shared = source->meshes[i].shared;
            if (copy->meshes[i].shared != NULL) {
                copy->meshes[i].shared->refs++;
            }
        }
    }
    if (source->pattern_count > 0u) {
        copy->patterns = (QgrStoredPattern *)calloc(source->pattern_count,
                                                    sizeof(QgrStoredPattern));
        if (copy->patterns == NULL) goto out_of_memory;
        copy->pattern_count = source->pattern_count;
        copy->pattern_capacity = source->pattern_count;
        for (i = 0u; i < source->pattern_count; ++i) {
            copy->patterns[i].shared = source->patterns[i].shared;
            if (copy->patterns[i].shared != NULL) {
                copy->patterns[i].shared->refs++;
            }
        }
    }
    /* Retain only after all fallible allocations have succeeded. */
    copy->has_glyphs = source->has_glyphs;
    copy->pending_text_clip = source->pending_text_clip;
    for (i = 0; copy->has_glyphs && i < copy->command_count; ++i) {
        if (copy->commands[i].kind == QGR_COMMAND_DRAW_GLYPHS) {
            QgrSharedGlyphRun *run =
                (QgrSharedGlyphRun *)copy->commands[i].data.glyph_run;
            ++run->refs;
        }
    }
    copy->glyph_bytes = source->glyph_bytes;
    copy->image_bytes = source->image_bytes;
    copy->gradient_bytes = source->gradient_bytes;
    copy->mesh_bytes = source->mesh_bytes;
    copy->pattern_bytes = source->pattern_bytes;
    copy->owned_bytes = source->owned_bytes;
    *out_list = copy;
    return QGR_STATUS_OK;
out_of_memory:
    for (i = 0u; i < copy->image_count; ++i) {
        shared_image_release(copy->images[i].shared);
    }
    for (i = 0u; i < copy->gradient_count; ++i) {
        shared_gradient_release(copy->gradients[i].shared);
    }
    for (i = 0u; i < copy->mesh_count; ++i) {
        shared_mesh_release(copy->meshes[i].shared);
    }
    for (i = 0u; i < copy->pattern_count; ++i) {
        shared_pattern_release(copy->patterns[i].shared);
    }
    free(copy->commands);
    free(copy->images);
    free(copy->gradients);
    free(copy->meshes);
    free(copy->patterns);
    free(copy);
    return QGR_STATUS_ERR_OUT_OF_MEMORY;
}

QgrStatus qgr_display_list_set_resource_budget(QgrDisplayList *list,
                                               size_t max_bytes) {
    QgrStatus status = list_mutable(list);
    if (status != QGR_STATUS_OK) return status;
    if (max_bytes != 0u && max_bytes < list->owned_bytes) {
        return QGR_STATUS_ERR_RESOURCE_LIMIT;
    }
    list->budget_bytes = max_bytes;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_resource_usage(const QgrDisplayList *list,
                                          QgrResourceUsage *out) {
    if (list == NULL || out == NULL ||
        out->struct_size != sizeof(*out)) {
        return QGR_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    out->image_count = list->image_count;
    out->gradient_count = list->gradient_count;
    out->mesh_count = list->mesh_count;
    out->image_bytes = list->image_bytes;
    out->gradient_bytes = list->gradient_bytes;
    out->mesh_bytes = list->mesh_bytes;
    out->total_bytes = list->owned_bytes;
    out->budget_bytes = list->budget_bytes;
    out->pattern_count = list->pattern_count;
    out->pattern_bytes = list->pattern_bytes;
    return QGR_STATUS_OK;
}

/*
 * Explicit compaction for an open builder: drop resource entries that no
 * remaining command (DRAW_IMAGE / DRAW_GRADIENT / DRAW_MESH / FILL_PATTERN /
 * STROKE_PATTERN) references. Commands and paint state are untouched except
 * that the resource index in those command kinds is remapped to the surviving
 * table position.
 * Unreferenced owned payloads are released through their reference counts
 * (clones that still use them keep them alive); borrowed entries only lose
 * their descriptor. Resource bytes are recomputed for the survivors, so
 * resource_usage reflects the smaller owned set. Not an automatic eviction
 * policy: callers decide when to compact; a finished list is read-only.
 */
QgrStatus qgr_display_list_compact_resources(QgrDisplayList *list) {
    uint32_t *image_map = NULL;
    uint32_t *gradient_map = NULL;
    uint32_t *mesh_map = NULL;
    uint32_t *pattern_map = NULL;
    size_t old_image_count, old_gradient_count, old_mesh_count, old_pattern_count;
    size_t i;
    QgrStatus status = list_mutable(list);
    if (status != QGR_STATUS_OK) return status;
    old_image_count = list->image_count;
    old_gradient_count = list->gradient_count;
    old_mesh_count = list->mesh_count;
    old_pattern_count = list->pattern_count;
    if (old_image_count == 0u && old_gradient_count == 0u &&
        old_mesh_count == 0u && old_pattern_count == 0u) {
        return QGR_STATUS_OK;
    }
    image_map = (uint32_t *)malloc((old_image_count > 0u ? old_image_count : 1u) *
                                   sizeof(uint32_t));
    gradient_map = (uint32_t *)malloc((old_gradient_count > 0u
                                           ? old_gradient_count
                                           : 1u) *
                                      sizeof(uint32_t));
    mesh_map = (uint32_t *)malloc((old_mesh_count > 0u ? old_mesh_count : 1u) *
                                  sizeof(uint32_t));
    pattern_map = (uint32_t *)malloc(
        (old_pattern_count > 0u ? old_pattern_count : 1u) * sizeof(uint32_t));
    if (image_map == NULL || gradient_map == NULL || mesh_map == NULL ||
        pattern_map == NULL) {
        free(image_map);
        free(gradient_map);
        free(mesh_map);
        free(pattern_map);
        return QGR_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (i = 0u; i < old_image_count; ++i) image_map[i] = UINT32_MAX;
    for (i = 0u; i < old_gradient_count; ++i) gradient_map[i] = UINT32_MAX;
    for (i = 0u; i < old_mesh_count; ++i) mesh_map[i] = UINT32_MAX;
    for (i = 0u; i < old_pattern_count; ++i) pattern_map[i] = UINT32_MAX;
    for (i = 0u; i < list->command_count; ++i) {
        const QgrDisplayCommand *command = &list->commands[i];
        if (command->kind == QGR_COMMAND_DRAW_IMAGE &&
            command->data.image.image_index < old_image_count) {
            image_map[command->data.image.image_index] = 0u;
        } else if (command->kind == QGR_COMMAND_DRAW_GRADIENT &&
                   command->data.gradient.gradient_index <
                       old_gradient_count) {
            gradient_map[command->data.gradient.gradient_index] = 0u;
        } else if (command->kind == QGR_COMMAND_DRAW_MESH &&
                   command->data.mesh.mesh_index < old_mesh_count) {
            mesh_map[command->data.mesh.mesh_index] = 0u;
        } else if ((command->kind == QGR_COMMAND_FILL_PATTERN ||
                    command->kind == QGR_COMMAND_STROKE_PATTERN) &&
                   command->data.pattern.pattern_index < old_pattern_count) {
            pattern_map[command->data.pattern.pattern_index] = 0u;
        }
    }
    {
        size_t write = 0u;
        for (i = 0u; i < old_image_count; ++i) {
            if (image_map[i] == UINT32_MAX) {
                shared_image_release(list->images[i].shared);
                continue;
            }
            image_map[i] = (uint32_t)write;
            if (write != i) list->images[write] = list->images[i];
            write++;
        }
        if (write < old_image_count) {
            memset(&list->images[write], 0,
                   (old_image_count - write) * sizeof(QgrStoredImage));
        }
        list->image_count = write;
    }
    {
        size_t write = 0u;
        for (i = 0u; i < old_gradient_count; ++i) {
            if (gradient_map[i] == UINT32_MAX) {
                shared_gradient_release(list->gradients[i].shared);
                continue;
            }
            gradient_map[i] = (uint32_t)write;
            if (write != i) list->gradients[write] = list->gradients[i];
            write++;
        }
        if (write < old_gradient_count) {
            memset(&list->gradients[write], 0,
                   (old_gradient_count - write) * sizeof(QgrStoredGradient));
        }
        list->gradient_count = write;
    }
    {
        size_t write = 0u;
        for (i = 0u; i < old_mesh_count; ++i) {
            if (mesh_map[i] == UINT32_MAX) {
                shared_mesh_release(list->meshes[i].shared);
                continue;
            }
            mesh_map[i] = (uint32_t)write;
            if (write != i) list->meshes[write] = list->meshes[i];
            write++;
        }
        if (write < old_mesh_count) {
            memset(&list->meshes[write], 0,
                   (old_mesh_count - write) * sizeof(QgrStoredMesh));
        }
        list->mesh_count = write;
    }
    {
        size_t write = 0u;
        for (i = 0u; i < old_pattern_count; ++i) {
            if (pattern_map[i] == UINT32_MAX) {
                shared_pattern_release(list->patterns[i].shared);
                continue;
            }
            pattern_map[i] = (uint32_t)write;
            if (write != i) list->patterns[write] = list->patterns[i];
            write++;
        }
        if (write < old_pattern_count) {
            memset(&list->patterns[write], 0,
                   (old_pattern_count - write) * sizeof(QgrStoredPattern));
        }
        list->pattern_count = write;
    }
    for (i = 0u; i < list->command_count; ++i) {
        QgrDisplayCommand *command = &list->commands[i];
        if (command->kind == QGR_COMMAND_DRAW_IMAGE) {
            command->data.image.image_index =
                image_map[command->data.image.image_index];
        } else if (command->kind == QGR_COMMAND_DRAW_GRADIENT) {
            command->data.gradient.gradient_index =
                gradient_map[command->data.gradient.gradient_index];
        } else if (command->kind == QGR_COMMAND_DRAW_MESH) {
            command->data.mesh.mesh_index =
                mesh_map[command->data.mesh.mesh_index];
        } else if (command->kind == QGR_COMMAND_FILL_PATTERN ||
                   command->kind == QGR_COMMAND_STROKE_PATTERN) {
            command->data.pattern.pattern_index =
                pattern_map[command->data.pattern.pattern_index];
        }
    }
    {
        size_t image_bytes = 0u, gradient_bytes = 0u, mesh_bytes = 0u;
        size_t pattern_bytes = 0u;
        for (i = 0u; i < list->image_count; ++i) {
            const QgrSharedImage *shared = list->images[i].shared;
            if (shared->borrowed) continue;
            image_bytes += shared->view.size +
                           strlen(shared->view.media_type) + 1u;
            if (shared->view.mask != NULL) {
                image_bytes += shared->view.mask_size;
            }
        }
        for (i = 0u; i < list->gradient_count; ++i) {
            const QgrSharedGradient *shared = list->gradients[i].shared;
            if (shared->borrowed) continue;
            gradient_bytes +=
                shared->view.stop_count * sizeof(QgrGradientStop);
        }
        for (i = 0u; i < list->mesh_count; ++i) {
            const QgrSharedMesh *shared = list->meshes[i].shared;
            if (shared->borrowed) continue;
            mesh_bytes +=
                shared->view.vertex_count * sizeof(QgrGouraudVertex) +
                shared->view.triangle_count * sizeof(QgrMeshTriangle);
        }
        for (i = 0u; i < list->pattern_count; ++i) {
            const QgrSharedPattern *shared = list->patterns[i].shared;
            if (shared->borrowed) continue;
            pattern_bytes += shared->owned_content->owned_bytes;
        }
        list->image_bytes = image_bytes;
        list->gradient_bytes = gradient_bytes;
        list->mesh_bytes = mesh_bytes;
        list->pattern_bytes = pattern_bytes;
        list->owned_bytes = image_bytes + gradient_bytes + mesh_bytes +
                            pattern_bytes + list->glyph_bytes;
    }
    free(image_map);
    free(gradient_map);
    free(mesh_map);
    free(pattern_map);
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_set_fill_color(QgrDisplayList *list, double r,
                                          double g, double b) {
    QgrStatus status = list_mutable(list);
    if (status != QGR_STATUS_OK) return status;
    if (!finite_color(r) || !finite_color(g) || !finite_color(b)) {
        return QGR_STATUS_ERR_INVALID_ARGUMENT;
    }
    list->state.fill[0] = clamp01(r);
    list->state.fill[1] = clamp01(g);
    list->state.fill[2] = clamp01(b);
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_set_stroke_color(QgrDisplayList *list, double r,
                                            double g, double b) {
    QgrStatus status = list_mutable(list);
    if (status != QGR_STATUS_OK) return status;
    if (!finite_color(r) || !finite_color(g) || !finite_color(b)) {
        return QGR_STATUS_ERR_INVALID_ARGUMENT;
    }
    list->state.stroke[0] = clamp01(r);
    list->state.stroke[1] = clamp01(g);
    list->state.stroke[2] = clamp01(b);
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_set_line_width(QgrDisplayList *list,
                                          double width) {
    QgrStatus status = list_mutable(list);
    if (status != QGR_STATUS_OK) return status;
    if (!isfinite(width) || width < 0.0) {
        return QGR_STATUS_ERR_INVALID_ARGUMENT;
    }
    list->state.line_width = width;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_set_fill_alpha(QgrDisplayList *list,
                                          double alpha) {
    QgrStatus status = list_mutable(list);
    if (status != QGR_STATUS_OK) return status;
    if (!isfinite(alpha)) return QGR_STATUS_ERR_INVALID_ARGUMENT;
    list->state.fill_alpha = clamp01(alpha);
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_set_stroke_alpha(QgrDisplayList *list,
                                            double alpha) {
    QgrStatus status = list_mutable(list);
    if (status != QGR_STATUS_OK) return status;
    if (!isfinite(alpha)) return QGR_STATUS_ERR_INVALID_ARGUMENT;
    list->state.stroke_alpha = clamp01(alpha);
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_set_blend_mode(QgrDisplayList *list, int mode) {
    QgrStatus status = list_mutable(list);
    if (status != QGR_STATUS_OK) return status;
    if (mode < (int)QGR_BLEND_NORMAL || mode > (int)QGR_BLEND_LUMINOSITY) {
        return QGR_STATUS_ERR_INVALID_ARGUMENT;
    }
    list->state.blend_mode = mode;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_set_transform(QgrDisplayList *list,
                                         const QgrMatrix *matrix) {
    QgrStatus status = list_mutable(list);
    if (status != QGR_STATUS_OK) return status;
    if (!matrix_finite(matrix)) {
        return QGR_STATUS_ERR_INVALID_ARGUMENT;
    }
    list->state.matrix = *matrix;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_save_state(QgrDisplayList *list) {
    QgrStatus status = list_mutable(list);
    QgrDisplayCommand *command = NULL;
    if (status != QGR_STATUS_OK) return status;
    if (list->save_depth >= QGR_DISPLAY_LIST_MAX_SAVE_DEPTH) {
        return QGR_STATUS_ERR_RESOURCE_LIMIT;
    }
    status = list_append(list, QGR_COMMAND_SAVE, &command);
    if (status != QGR_STATUS_OK) return status;
    list->saved[list->save_depth++] = list->state;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_restore_state(QgrDisplayList *list) {
    QgrStatus status = list_mutable(list);
    QgrBuilderState previous;
    QgrDisplayCommand *command = NULL;
    if (status != QGR_STATUS_OK) return status;
    if (list->save_depth == 0u) return QGR_STATUS_ERR_STATE_UNDERFLOW;
    previous = list->state;
    list->state = list->saved[list->save_depth - 1u];
    status = list_append(list, QGR_COMMAND_RESTORE, &command);
    if (status != QGR_STATUS_OK) {
        list->state = previous;
        return status;
    }
    --list->save_depth;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_move_to(QgrDisplayList *list, double x, double y) {
    QgrStatus status = list_mutable(list);
    QgrDisplayCommand *command;
    double values[2] = {x, y};
    if (status != QGR_STATUS_OK) return status;
    if (!all_finite(values, 2u)) return QGR_STATUS_ERR_INVALID_ARGUMENT;
    status = list_append(list, QGR_COMMAND_MOVE_TO, &command);
    if (status != QGR_STATUS_OK) return status;
    command->data.point.x = x;
    command->data.point.y = y;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_line_to(QgrDisplayList *list, double x, double y) {
    QgrStatus status = list_mutable(list);
    QgrDisplayCommand *command;
    double values[2] = {x, y};
    if (status != QGR_STATUS_OK) return status;
    if (!all_finite(values, 2u)) return QGR_STATUS_ERR_INVALID_ARGUMENT;
    status = list_append(list, QGR_COMMAND_LINE_TO, &command);
    if (status != QGR_STATUS_OK) return status;
    command->data.point.x = x;
    command->data.point.y = y;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_curve_to(QgrDisplayList *list, double x1, double y1,
                                    double x2, double y2, double x3,
                                    double y3) {
    QgrStatus status = list_mutable(list);
    QgrDisplayCommand *command;
    double values[6] = {x1, y1, x2, y2, x3, y3};
    if (status != QGR_STATUS_OK) return status;
    if (!all_finite(values, 6u)) return QGR_STATUS_ERR_INVALID_ARGUMENT;
    status = list_append(list, QGR_COMMAND_CURVE_TO, &command);
    if (status != QGR_STATUS_OK) return status;
    command->data.curve.x1 = x1;
    command->data.curve.y1 = y1;
    command->data.curve.x2 = x2;
    command->data.curve.y2 = y2;
    command->data.curve.x3 = x3;
    command->data.curve.y3 = y3;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_close_path(QgrDisplayList *list) {
    QgrStatus status = list_mutable(list);
    if (status != QGR_STATUS_OK) return status;
    return list_append(list, QGR_COMMAND_CLOSE_PATH, NULL);
}

QgrStatus qgr_display_list_rect(QgrDisplayList *list, double x, double y,
                                double width, double height) {
    QgrStatus status = list_mutable(list);
    QgrDisplayCommand *command;
    double values[4] = {x, y, width, height};
    if (status != QGR_STATUS_OK) return status;
    if (!all_finite(values, 4u)) return QGR_STATUS_ERR_INVALID_ARGUMENT;
    status = list_append(list, QGR_COMMAND_RECT, &command);
    if (status != QGR_STATUS_OK) return status;
    command->data.rect.x = x;
    command->data.rect.y = y;
    command->data.rect.width = width;
    command->data.rect.height = height;
    return QGR_STATUS_OK;
}

static QgrStatus list_paint(QgrDisplayList *list, uint32_t kind, int rule,
                            QgrDisplayCommand **out) {
    QgrStatus status = list_mutable(list);
    if (status != QGR_STATUS_OK) return status;
    if (rule != QGR_FILL_RULE_NONZERO && rule != QGR_FILL_RULE_EVEN_ODD) {
        return QGR_STATUS_ERR_INVALID_ARGUMENT;
    }
    return list_append(list, kind, out);
}

QgrStatus qgr_display_list_fill(QgrDisplayList *list, int rule) {
    QgrDisplayCommand *command = NULL;
    QgrStatus status = list_paint(list, QGR_COMMAND_FILL, rule, &command);
    if (status != QGR_STATUS_OK) return status;
    command->data.fill.rule = rule;
    command->data.fill.r = list->state.fill[0];
    command->data.fill.g = list->state.fill[1];
    command->data.fill.b = list->state.fill[2];
    command->data.fill.alpha = list->state.fill_alpha;
    command->data.fill.blend_mode = list->state.blend_mode;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_stroke(QgrDisplayList *list) {
    QgrDisplayCommand *command = NULL;
    QgrStatus status = list_mutable(list);
    if (status != QGR_STATUS_OK) return status;
    status = list_append(list, QGR_COMMAND_STROKE, &command);
    if (status != QGR_STATUS_OK) return status;
    command->data.stroke.width = list->state.line_width;
    command->data.stroke.r = list->state.stroke[0];
    command->data.stroke.g = list->state.stroke[1];
    command->data.stroke.b = list->state.stroke[2];
    command->data.stroke.alpha = list->state.stroke_alpha;
    command->data.stroke.blend_mode = list->state.blend_mode;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_clip(QgrDisplayList *list, int rule) {
    QgrDisplayCommand *command = NULL;
    QgrStatus status = list_paint(list, QGR_COMMAND_CLIP, rule, &command);
    if (status != QGR_STATUS_OK) return status;
    command->data.clip.rule = rule;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_end_path(QgrDisplayList *list) {
    QgrStatus status = list_mutable(list);
    if (status != QGR_STATUS_OK) return status;
    return list_append(list, QGR_COMMAND_END_PATH, NULL);
}

QgrStatus qgr_display_list_draw_image(QgrDisplayList *list,
                                      uint32_t image_index, double x, double y,
                                      double width, double height) {
    QgrStatus status = list_mutable(list);
    QgrDisplayCommand *command;
    double values[4] = {x, y, width, height};
    if (status != QGR_STATUS_OK) return status;
    if ((size_t)image_index >= list->image_count ||
        !all_finite(values, 4u)) {
        return QGR_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = list_append(list, QGR_COMMAND_DRAW_IMAGE, &command);
    if (status != QGR_STATUS_OK) return status;
    command->data.image.image_index = image_index;
    command->data.image.x = x;
    command->data.image.y = y;
    command->data.image.width = width;
    command->data.image.height = height;
    command->data.image.alpha = list->state.fill_alpha;
    command->data.image.blend_mode = list->state.blend_mode;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_draw_gradient(QgrDisplayList *list,
                                         uint32_t gradient_index) {
    QgrStatus status = list_mutable(list);
    QgrDisplayCommand *command;
    if (status != QGR_STATUS_OK) return status;
    if ((size_t)gradient_index >= list->gradient_count) {
        return QGR_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = list_append(list, QGR_COMMAND_DRAW_GRADIENT, &command);
    if (status != QGR_STATUS_OK) return status;
    command->data.gradient.gradient_index = gradient_index;
    command->data.gradient.alpha = list->state.fill_alpha;
    command->data.gradient.blend_mode = list->state.blend_mode;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_draw_mesh(QgrDisplayList *list,
                                     uint32_t mesh_index) {
    QgrStatus status = list_mutable(list);
    QgrDisplayCommand *command;
    if (status != QGR_STATUS_OK) return status;
    if ((size_t)mesh_index >= list->mesh_count) {
        return QGR_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = list_append(list, QGR_COMMAND_DRAW_MESH, &command);
    if (status != QGR_STATUS_OK) return status;
    command->data.mesh.mesh_index = mesh_index;
    command->data.mesh.alpha = list->state.fill_alpha;
    command->data.mesh.blend_mode = list->state.blend_mode;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_fill_pattern(QgrDisplayList *list,
                                        uint32_t pattern_index, int rule) {
    QgrStatus status = list_mutable(list);
    QgrDisplayCommand *command;
    if (status != QGR_STATUS_OK) return status;
    if ((size_t)pattern_index >= list->pattern_count ||
        (rule != QGR_FILL_RULE_NONZERO && rule != QGR_FILL_RULE_EVEN_ODD)) {
        return QGR_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = list_append(list, QGR_COMMAND_FILL_PATTERN, &command);
    if (status != QGR_STATUS_OK) return status;
    command->data.pattern.pattern_index = pattern_index;
    command->data.pattern.rule = rule;
    command->data.pattern.r = list->state.fill[0];
    command->data.pattern.g = list->state.fill[1];
    command->data.pattern.b = list->state.fill[2];
    command->data.pattern.alpha = list->state.fill_alpha;
    command->data.pattern.width = 0.0;
    command->data.pattern.blend_mode = list->state.blend_mode;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_stroke_pattern(QgrDisplayList *list,
                                          uint32_t pattern_index) {
    QgrStatus status = list_mutable(list);
    QgrDisplayCommand *command;
    if (status != QGR_STATUS_OK) return status;
    if ((size_t)pattern_index >= list->pattern_count) {
        return QGR_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = list_append(list, QGR_COMMAND_STROKE_PATTERN, &command);
    if (status != QGR_STATUS_OK) return status;
    command->data.pattern.pattern_index = pattern_index;
    command->data.pattern.rule = 0;
    command->data.pattern.r = list->state.stroke[0];
    command->data.pattern.g = list->state.stroke[1];
    command->data.pattern.b = list->state.stroke[2];
    command->data.pattern.alpha = list->state.stroke_alpha;
    command->data.pattern.width = list->state.line_width;
    command->data.pattern.blend_mode = list->state.blend_mode;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_begin_soft_mask(QgrDisplayList *list,
                                           int luminosity) {
    QgrStatus status = list_mutable(list);
    QgrDisplayCommand *command;
    if (status != QGR_STATUS_OK) return status;
    if (list->soft_mask_depth >= QGR_DISPLAY_LIST_MAX_SOFT_MASK_DEPTH) {
        return QGR_STATUS_ERR_RESOURCE_LIMIT;
    }
    status = list_append(list, QGR_COMMAND_SOFT_MASK_BEGIN, &command);
    if (status != QGR_STATUS_OK) return status;
    command->data.soft_mask.luminosity = luminosity ? 1 : 0;
    ++list->soft_mask_depth;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_end_soft_mask(QgrDisplayList *list) {
    QgrStatus status = list_mutable(list);
    QgrDisplayCommand *command;
    if (status != QGR_STATUS_OK) return status;
    if (list->soft_mask_depth == 0u) {
        return QGR_STATUS_ERR_STATE_UNDERFLOW;
    }
    status = list_append(list, QGR_COMMAND_SOFT_MASK_END, &command);
    if (status != QGR_STATUS_OK) return status;
    --list->soft_mask_depth;
    return QGR_STATUS_OK;
}

size_t qgr_display_list_soft_mask_depth(const QgrDisplayList *list) {
    return list != NULL ? list->soft_mask_depth : 0u;
}

QgrStatus qgr_display_list_begin_group(QgrDisplayList *list, int isolated,
                                       int knockout) {
    QgrStatus status = list_mutable(list);
    QgrDisplayCommand *command;
    if (status != QGR_STATUS_OK) return status;
    if (list->group_depth >= QGR_DISPLAY_LIST_MAX_GROUP_DEPTH) {
        return QGR_STATUS_ERR_RESOURCE_LIMIT;
    }
    status = list_append(list, QGR_COMMAND_GROUP_BEGIN, &command);
    if (status != QGR_STATUS_OK) return status;
    command->data.group.isolated = isolated ? 1 : 0;
    command->data.group.knockout = knockout ? 1 : 0;
    command->data.group.fill_alpha = list->state.fill_alpha;
    command->data.group.stroke_alpha = list->state.stroke_alpha;
    command->data.group.blend_mode = list->state.blend_mode;
    ++list->group_depth;
    return QGR_STATUS_OK;
}

QgrStatus qgr_display_list_end_group(QgrDisplayList *list) {
    QgrStatus status = list_mutable(list);
    QgrDisplayCommand *command;
    if (status != QGR_STATUS_OK) return status;
    if (list->group_depth == 0u) {
        return QGR_STATUS_ERR_STATE_UNDERFLOW;
    }
    status = list_append(list, QGR_COMMAND_GROUP_END, &command);
    if (status != QGR_STATUS_OK) return status;
    --list->group_depth;
    return QGR_STATUS_OK;
}

size_t qgr_display_list_group_depth(const QgrDisplayList *list) {
    return list != NULL ? list->group_depth : 0u;
}

QgrStatus qgr_display_list_finish(QgrDisplayList *list) {
    if (list == NULL) return QGR_STATUS_ERR_INVALID_ARGUMENT;
    if (list->finished) return QGR_STATUS_OK;
    if (list->save_depth != 0u || list->soft_mask_depth != 0u ||
        list->group_depth != 0u || list->pending_text_clip) {
        return QGR_STATUS_ERR_STATE_BALANCE;
    }
    list->finished = 1;
    return QGR_STATUS_OK;
}

int qgr_display_list_is_finished(const QgrDisplayList *list) {
    return list != NULL && list->finished;
}

size_t qgr_display_list_command_count(const QgrDisplayList *list) {
    return list != NULL ? list->command_count : 0u;
}

const QgrDisplayCommand *qgr_display_list_command_at(
    const QgrDisplayList *list, size_t index) {
    if (list == NULL || index >= list->command_count) return NULL;
    return &list->commands[index];
}

#ifndef DIZZY_QDOS_BRUSH_H
#define DIZZY_QDOS_BRUSH_H

#include "map.h"
#include "resources.h"

#define DIZ_ROOM_BORDER 16
#define DIZ_ROOM_LAYERS 8
#define DIZ_ROOM_PHASES 5
#define DIZ_BRUSH_OPAQUE 0

struct diz_rect {
    int left, top, right, bottom;
};

struct diz_brush_view {
    int width, height, x, y;
    const struct diz_rect *clip;
    void *context;
    struct diz_tile *(*tile)(void *context, int id);
};

const unsigned char *diz_tint(unsigned long color);
void diz_blit_transparent(unsigned char *dest, const unsigned char *pixels,
                          int width, int height, int dest_stride, int source_stride);
unsigned int diz_brush_frame(const long *data, unsigned int elapsed, int frames);
void diz_paint_brush(const struct diz_brush_view *view, const struct diz_brush *brush,
                     unsigned char *surface, int material, unsigned int elapsed);
unsigned int diz_animated_brush_frames(const struct diz_brush_view *view,
                                      const struct diz_brush *brush);
unsigned int diz_room_phases(const struct diz_brush_view *view,
                             const struct diz_brush *const *overlays, size_t count,
                             unsigned int *delay);
void diz_paint_room(const struct diz_brush_view *view, struct diz_map *map, int rx, int ry,
                    unsigned char *background, unsigned char *material,
                    const struct diz_brush **overlays, size_t *overlay_count);

#endif

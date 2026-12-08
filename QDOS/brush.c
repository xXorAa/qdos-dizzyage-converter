#include "brush.h"
#include <string.h>

static int larger(int a, int b) { return a > b ? a : b; }
static int smaller(int a, int b) { return a < b ? a : b; }

#ifndef __QDOS__
void diz_blit_transparent(unsigned char *dest, const unsigned char *pixels,
                          int width, int height, int dest_stride, int source_stride)
{
    int x;
    while (height--) {
        for (x = 0; x < width; ++x)
            if (pixels[x] != DIZ_TILE_TRANSPARENT)
                dest[x] = pixels[x];
        dest += dest_stride;
        pixels += source_stride;
    }
}
#endif

/* Apply the brush's ARGB color to its RGB332 tile pixels. */
static void make_tint(unsigned char *table, unsigned long color)
{
    unsigned int c;
    unsigned int red = (color >> 16) & 255;
    unsigned int green = (color >> 8) & 255;
    unsigned int blue = color & 255;
    for (c = 0; c < DIZ_TILE_TRANSPARENT; ++c) {
        unsigned int g = (((c >> 5) * green + 127) / 255) << 5;
        unsigned int r = ((((c >> 2) & 7) * red + 127) / 255) << 2;
        unsigned int b = ((c & 3) * blue + 127) / 255;
        table[c] = smaller(DIZ_TILE_TRANSPARENT - 1, g | r | b);
    }
}

const unsigned char *diz_tint(unsigned long color)
{
    static struct {
        unsigned long color;
        unsigned char table[DIZ_TILE_TRANSPARENT];
    } cache[8];
    static unsigned int next;
    unsigned int i;

    color = (color & 0xffffffUL) | 0xff000000UL;
    for (i = 0; i < sizeof(cache) / sizeof(cache[0]); ++i)
        if (cache[i].color == color)
            return cache[i].table;

    i = next++ % (sizeof(cache) / sizeof(cache[0]));
    cache[i].color = color;
    make_tint(cache[i].table, color);
    return cache[i].table;
}

unsigned int diz_brush_frame(const long *data, unsigned int elapsed, int frames)
{
    int frame = larger(0, data[BRUSH_FRAME]);

    if (data[BRUSH_TYPE] && data[BRUSH_ANIM] == 1)
        return smaller(frame, frames - 1);
    return ((unsigned int)frame + elapsed) % frames;
}

static int texture_mask(int size)
{
    int padded = 8;
    while (padded < size)
        padded *= 2;
    return padded - 1;
}

void diz_paint_brush(const struct diz_brush_view *view, const struct diz_brush *brush,
                        unsigned char *surface, int material, unsigned int elapsed)
{
    const long *data = brush->data;
    struct diz_tile *tile;
    int border = material ? DIZ_ROOM_BORDER : 0;
    int stride = view->width + 2 * border;
    int height = view->height + 2 * border;
    int x = data[BRUSH_X] - view->x + border;
    int y = data[BRUSH_Y] - view->y + border;
    int left = larger(0, x), top = larger(0, y);
    int right = smaller(stride, x + data[BRUSH_W]);
    int bottom = smaller(height, y + data[BRUSH_H]);
    int sx, sy, sw, sh, scale, flip, rotated, w, h;
    int dx, dy, tx, ty, frame, mx, my, column, row;
    int opaque = !material && data[BRUSH_SHADER] == DIZ_BRUSH_OPAQUE;
    int direct, wrap_x = 0, wrap_y = 0;
    size_t position;
    unsigned char pixel;
    const unsigned char *tint = NULL;
    unsigned long color;

    if (!material && view->clip) {
        left = larger(left, view->clip->left);
        top = larger(top, view->clip->top);
        right = smaller(right, view->clip->right);
        bottom = smaller(bottom, view->clip->bottom);
    }

    if (left >= right || top >= bottom)
        return;
    sx = data[BRUSH_MAP];
    sy = data[BRUSH_MAP + 1];
    sw = data[BRUSH_MAP + 2] - sx;
    sh = data[BRUSH_MAP + 3] - sy;
    scale = data[BRUSH_SCALE] > 0 ? data[BRUSH_SCALE] : 100;
    flip = data[BRUSH_FLIP];
    rotated = flip & 4;
    w = (rotated ? sh : sw) * scale / 100;
    h = (rotated ? sw : sh) * scale / 100;
    if (sw <= 0 || sh <= 0 || w <= 0 || h <= 0)
        return;
    tile = view->tile(view->context, data[BRUSH_TILE]);
    if (!tile)
        return;
    if (material && (sx < 0 || sy < 0 || sx + sw > tile->width / tile->frames ||
                     sy + sh > tile->height))
        return;
    color = data[BRUSH_COLOR] & 0xffffffffUL;
    if (!material && (color & 0xffffffUL) != 0xffffffUL)
        tint = diz_tint(color);
    frame = diz_brush_frame(data, elapsed, tile->frames);
    sx += frame * (tile->width / tile->frames);
    direct = sx >= 0 && sy >= 0 && sx + sw <= tile->width && sy + sh <= tile->height;
    if (!direct) {
        /* The original uses wrap addressing on textures padded to powers of two. */
        wrap_x = texture_mask(tile->width);
        wrap_y = texture_mask(tile->height);
    }
    if (direct && !opaque && !material && !tint && !flip && scale == 100 && right - x <= sw &&
        bottom - y <= sh) {
        diz_blit_transparent(surface + top * stride + left,
                             tile->pixels + (sy + top - y) * tile->width + sx + left - x,
                             right - left, bottom - top, stride, tile->width);
        return;
    }
    row = (top - y) % h;
    column = (left - x) % w;
    for (dy = top; dy < bottom; ++dy) {
        unsigned char *dest = surface + dy * stride + left;
        my = row;
        if (++row == h)
            row = 0;
        if (scale != 100)
            my = my * (rotated ? sw : sh) / h;
        mx = column;
        for (dx = left; dx < right; ++dx) {
            int tile_x = mx;
            if (++mx == w)
                mx = 0;
            if (scale != 100)
                tile_x = tile_x * (rotated ? sh : sw) / w;
            tx = rotated ? my : tile_x;
            ty = rotated ? sh - 1 - tile_x : my;
            if (flip & 1)
                tx = sw - 1 - tx;
            if (flip & 2)
                ty = sh - 1 - ty;
            tx += sx;
            ty += sy;
            if (!direct) {
                tx &= wrap_x;
                ty &= wrap_y;
                if (tx >= tile->width || ty >= tile->height) {
                    if (opaque)
                        *dest = 0;
                    ++dest;
                    continue;
                }
            }
            position = ty * tile->width + tx;
            pixel = tile->pixels[position];
            if (opaque && pixel == DIZ_TILE_TRANSPARENT)
                pixel = tile->hidden_rgb ? tile->hidden_rgb[position] : 0;
            if (pixel != DIZ_TILE_TRANSPARENT) {
                if (material)
                    pixel = data[BRUSH_MATERIAL] & 31;
                else if (tint)
                    pixel = tint[pixel];
                *dest = pixel;
            }
            ++dest;
        }
    }
}

unsigned int diz_animated_brush_frames(const struct diz_brush_view *view,
                                      const struct diz_brush *brush)
{
    struct diz_tile *tile;

    if (brush->data[BRUSH_ANIM] != 2)
        return 0;
    tile = view->tile(view->context, brush->data[BRUSH_TILE]);
    return tile && tile->frames > 1 ? tile->frames : 0;
}

void diz_paint_room(const struct diz_brush_view *view, struct diz_map *map, int rx, int ry,
                    unsigned char *background, unsigned char *material,
                    const struct diz_brush **overlays, size_t *overlay_count)
{
    size_t cursor;
    int layer;
    struct diz_brush *brush;

    *overlay_count = 0;
    memset(background, 0, view->width * view->height);
    memset(material, 0, (view->width + 2 * DIZ_ROOM_BORDER) *
                        (view->height + 2 * DIZ_ROOM_BORDER));
    for (layer = 0; layer < DIZ_ROOM_LAYERS; ++layer) {
        cursor = 0;
        while ((brush = diz_map_next_brush(map, rx, ry, &cursor)) != NULL) {
            if (brush->data[BRUSH_LAYER] != layer)
                continue;
            if (brush->data[BRUSH_DRAW] & 1) {
                /* Preserve any scenery layered in front of an animation. */
                if (*overlay_count || diz_animated_brush_frames(view, brush))
                    overlays[(*overlay_count)++] = brush;
                else
                    diz_paint_brush(view, brush, background, 0, 0);
            }
            if (brush->data[BRUSH_DRAW] & 2)
                diz_paint_brush(view, brush, material, 1, 0);
        }
    }
}

unsigned int diz_room_phases(const struct diz_brush_view *view,
                             const struct diz_brush *const *overlays, size_t count,
                             unsigned int *delay)
{
    unsigned int phases = 1, tick_delay;
    size_t i;

    *delay = 0;
    for (i = 0; i < count; ++i) {
        const struct diz_brush *brush = overlays[i];
        unsigned int frames = diz_animated_brush_frames(view, brush);

        if (!frames)
            continue;
        tick_delay = brush->data[BRUSH_DELAY] > 0 ? brush->data[BRUSH_DELAY] : 1;
        if ((*delay && tick_delay != *delay) || frames > DIZ_ROOM_PHASES)
            return 0;
        *delay = tick_delay;
        /* Within this phase limit, overlapping cycles must divide each other. */
        if (phases % frames) {
            if (frames % phases)
                return 0;
            phases = frames;
        }
    }
    return phases > 1 ? phases : 0;
}

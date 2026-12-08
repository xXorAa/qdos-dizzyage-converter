#ifndef DIZZY_QDOS_RESOURCES_H
#define DIZZY_QDOS_RESOURCES_H

#include "pak.h"

#define DIZ_TILE_TRANSPARENT 254

struct diz_tile {
    int id, width, height, frames;
    struct pak_entry source;
    unsigned char *pixels;
    /* RGB concealed by transparency, used by opaque brushes. */
    unsigned char *hidden_rgb;
    int failed;
};

struct diz_glyph {
    unsigned short x, y;
    unsigned char width;
};

struct diz_font {
    int id, height, spacing_x, spacing_y;
    struct diz_glyph glyph[256];
};

struct diz_settings {
    int spawn_x, spawn_y, layer, jump, fixed_material, fixed_power;
    int progressive_material, progressive_power;
    unsigned char density[32];
};

int diz_load_font(const struct pak *pak, struct diz_font *font);
const char *diz_load_settings(const struct pak *pak, struct diz_settings *settings);
const char *diz_index_tiles(const struct pak *pak, struct diz_tile **tiles, size_t *count);
const char *diz_load_tile(const struct pak *pak, struct diz_tile *tile);
int diz_asset_path(const char *name, const char *prefix, const char *suffix);

#endif

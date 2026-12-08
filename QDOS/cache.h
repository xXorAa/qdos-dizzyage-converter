#ifndef DIZZY_QDOS_CACHE_H
#define DIZZY_QDOS_CACHE_H

#include "brush.h"

#define DIZ_CACHE_MAGIC "DIZQDC04"
#define DIZ_CACHE_HEADER 24L

struct diz_cache {
    FILE *file;
    int native_phases, native_sprites;
    long rooms;
    size_t tiles, room_count;
};

int diz_cache_read_word(FILE *file, unsigned long *value);
void diz_cache_open(struct diz_cache *cache, const char *path, struct pak *pak,
                    const struct diz_map *map, size_t tile_count);
void diz_cache_close(struct diz_cache *cache);
int diz_cache_tile(struct diz_cache *cache, size_t index, struct diz_tile *tile);
int diz_cache_room(struct diz_cache *cache, struct diz_map *map, int rx, int ry,
                   unsigned char *background, unsigned char *material,
                   const struct diz_brush **overlays, size_t *overlay_count);

int diz_cache_phase(struct diz_cache *cache, const struct diz_map *map, int rx, int ry,
                    unsigned int phases, unsigned int delay, unsigned int phase,
                    unsigned char **pixels, unsigned short **words);

struct packed_hud_word {
    unsigned short keep, overlay;
};

/* variant = frame * 16 + horizontal_flip * 8 + y_parity * 4 + x_offset */
struct packed_hud_word *diz_cache_sprite(struct diz_cache *cache, size_t tile_index,
                                         const struct diz_tile *tile, unsigned int variant);

#endif

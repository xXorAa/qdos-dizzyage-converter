#ifndef DIZZY_QDOS_MAP_H
#define DIZZY_QDOS_MAP_H

#include <stddef.h>
#include <stdio.h>
#include "DizMapFormat.h"

#define DIZ_ROOM_PROPERTIES 8

struct diz_brush {
    long data[BRUSH_MAX];
};

struct diz_room {
    int properties[DIZ_ROOM_PROPERTIES];
    char *name;
};

struct diz_map {
    long width, height;
    long room_width, room_height;
    struct diz_room *rooms;
    struct diz_brush *brushes, *objects;
    char **object_names;
    size_t brush_count, object_count;
};

void diz_map_init(struct diz_map *map);
void diz_map_clear(struct diz_map *map);
/* Replaces an initialised map only on success. The caller owns input. */
const char *diz_map_load(struct diz_map *map, FILE *input);
const char *diz_map_load_memory(struct diz_map *map, const unsigned char *bytes,
                                size_t size);
struct diz_room *diz_map_room(struct diz_map *map, long x, long y);
int diz_map_set_name(char **name, const char *text);
struct diz_brush *diz_map_find(struct diz_brush *items, size_t count, long id);
/* Initialise cursor to zero and reuse it to visit the room in map order. */
struct diz_brush *diz_map_next_brush(struct diz_map *map, long x, long y,
                                    size_t *cursor);

#endif

#include "map.h"

#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* Map files store signed 32-bit fields in little-endian order. */
static long map_read32(const unsigned char *bytes)
{
    return (long)bytes[0] + (long)bytes[1] * 256L +
           (long)bytes[2] * 65536L +
           ((long)(bytes[3] ^ 128) - 128) * 16777216L;
}

void diz_map_init(struct diz_map *map)
{
    memset(map, 0, sizeof(*map));
}

void diz_map_clear(struct diz_map *map)
{
    size_t index;

    if (map->rooms) {
        for (index = 0; index < (size_t)(map->width * map->height); ++index)
            free(map->rooms[index].name);
    }
    if (map->object_names) {
        for (index = 0; index < map->object_count; ++index)
            free(map->object_names[index]);
    }
    free(map->rooms);
    free(map->object_names);
    free(map->brushes);
    free(map->objects);
    diz_map_init(map);
}

static int append_brush(struct diz_brush **items, size_t *count,
                        size_t *capacity, const struct diz_brush *brush)
{
    if (*count == *capacity) {
        struct diz_brush *grown;
        size_t limit = (size_t)-1 / sizeof(*grown);
        size_t next = *capacity ? *capacity + *capacity / 2 + 1 : 16;
        if (next > limit)
            next = limit;
        if (next <= *capacity)
            return 0;
        grown = realloc(*items, next * sizeof(*grown));
        if (!grown)
            return 0;
        *items = grown;
        *capacity = next;
    }
    (*items)[*count] = *brush;
    ++*count;
    return 1;
}

struct map_input {
    FILE *file;
    const unsigned char *bytes;
    unsigned long remaining;
};

static int map_read(struct map_input *input, void *buffer, size_t size)
{
    if (size > input->remaining)
        return 0;
    if (input->file) {
        if (fread(buffer, 1, size, input->file) != size)
            return 0;
    } else {
        memcpy(buffer, input->bytes, size);
        input->bytes += size;
    }
    input->remaining -= size;
    return 1;
}

static int map_skip(struct map_input *input, long size)
{
    if (input->file) {
        if (fseek(input->file, size, SEEK_CUR))
            return 0;
    } else {
        input->bytes += size;
    }
    input->remaining -= size;
    return 1;
}

static const char *read_brushes(struct diz_map *map, struct map_input *input, long length,
                               size_t *brush_capacity, size_t *object_capacity)
{
    unsigned char bytes[BRUSH_MAX * 4];
    struct diz_brush brush;
    int index;

    if (length % sizeof(bytes))
        return "Invalid map brush chunk length";
    while (length) {
        if (!map_read(input, bytes, sizeof(bytes)))
            return "Truncated map brush";
        for (index = 0; index < BRUSH_MAX; ++index)
            brush.data[index] = map_read32(bytes + index * 4);
        if (brush.data[BRUSH_TYPE] == 0) {
            if (!append_brush(&map->brushes, &map->brush_count,
                              brush_capacity, &brush))
                return "Out of memory loading map brushes";
        } else if (brush.data[BRUSH_TYPE] == 1) {
            brush.data[BRUSH_COLLISION] = 0;
            if (!append_brush(&map->objects, &map->object_count,
                              object_capacity, &brush))
                return "Out of memory loading map objects";
        }
        length -= sizeof(bytes);
    }
    return NULL;
}

static const char *read_map(struct diz_map *map, struct map_input *input)
{
    unsigned char header[8], info[24], id[sizeof(MAP_ID) - 1];
    long length;
    size_t brush_capacity = 0, object_capacity = 0;
    int found_id = 0;

    while (input->remaining) {
        if (!map_read(input, header, sizeof(header)))
            return "Truncated map chunk header";
        length = map_read32(header + 4);
        if (length < 0 || (unsigned long)length > input->remaining)
            return "Invalid map chunk bounds";

        switch ((unsigned long)map_read32(header) & 0xffffffffUL) {
        case MAP_CHUNKID:
            if (length != (long)sizeof(id) ||
                !map_read(input, id, sizeof(id)) ||
                memcmp(id, MAP_ID, sizeof(id)))
                return "Invalid map signature";
            found_id = 1;
            break;
        case MAP_CHUNKINFO2:
            if (length != (long)sizeof(info) ||
                !map_read(input, info, sizeof(info)))
                return "Invalid map info chunk";
            map->room_width = map_read32(info + 8);
            map->room_height = map_read32(info + 12);
            if (map->room_width < 32 || map->room_width > 1024 ||
                map->room_height < 32 || map->room_height > 1024)
                return "Invalid room dimensions";
            map->width = map_read32(info);
            map->height = map_read32(info + 4);
            if (map->width <= 0 || map->height <= 0)
                return "Invalid map dimensions";
            map->width /= map->room_width;
            map->height /= map->room_height;
            break;
        case MAP_CHUNKBRUSHES2: {
            const char *error = read_brushes(map, input, length,
                                             &brush_capacity, &object_capacity);
            if (error)
                return error;
            break;
        }
        default:
            if (!map_skip(input, length))
                return "Could not skip map chunk";
            break;
        }
    }

    if (!found_id || map->width <= 0 || map->height <= 0 ||
        map->width > LONG_MAX / map->height ||
        (unsigned long)(map->width * map->height) >
        (size_t)-1 / sizeof(*map->rooms))
        return "Invalid or missing map dimensions";
    map->rooms = calloc((size_t)(map->width * map->height), sizeof(*map->rooms));
    if (map->object_count)
        map->object_names = calloc(map->object_count, sizeof(*map->object_names));
    if (!map->rooms || (map->object_count && !map->object_names))
        return "Out of memory loading map properties";
    return NULL;
}

static const char *load_map(struct diz_map *map, struct map_input *input)
{
    struct diz_map loaded;
    const char *error;

    diz_map_init(&loaded);
    error = read_map(&loaded, input);
    if (error) {
        diz_map_clear(&loaded);
        return error;
    }
    diz_map_clear(map);
    *map = loaded;
    return NULL;
}

const char *diz_map_load(struct diz_map *map, FILE *file)
{
    long start = ftell(file), end;
    struct map_input input;

    if (start < 0 || fseek(file, 0, SEEK_END) ||
        (end = ftell(file)) < start || fseek(file, start, SEEK_SET))
        return "Could not measure map";
    input.file = file;
    input.bytes = NULL;
    input.remaining = end - start;
    return load_map(map, &input);
}

const char *diz_map_load_memory(struct diz_map *map, const unsigned char *bytes,
                                size_t size)
{
    struct map_input input;
    input.file = NULL;
    input.bytes = bytes;
    input.remaining = size;
    return load_map(map, &input);
}

struct diz_room *diz_map_room(struct diz_map *map, long x, long y)
{
    if (x < 0 || y < 0 || x >= map->width || y >= map->height)
        return NULL;
    return &map->rooms[y * map->width + x];
}

int diz_map_set_name(char **name, const char *text)
{
    char *upper = NULL;
    char *character;

    if (text) {
        upper = malloc(strlen(text) + 1);
        if (!upper)
            return 0;
        strcpy(upper, text);
        for (character = upper; *character; ++character)
            *character = toupper((unsigned char)*character);
    }
    free(*name);
    *name = upper;
    return 1;
}

struct diz_brush *diz_map_find(struct diz_brush *items, size_t count, long id)
{
    if (id) {
        while (count) {
            --count;
            if (items[count].data[BRUSH_ID] == id)
                return &items[count];
        }
    }
    return NULL;
}

static long add_extent(long position, long extent)
{
    if (extent > 0 && position > LONG_MAX - extent)
        return LONG_MAX;
    if (extent < 0 && position < LONG_MIN - extent)
        return LONG_MIN;
    return position + extent;
}

struct diz_brush *diz_map_next_brush(struct diz_map *map, long x, long y,
                                    size_t *cursor)
{
    long left, top, right, bottom;
    const long border = 16;

    if (!diz_map_room(map, x, y))
        return NULL;
    left = x * map->room_width - border;
    top = y * map->room_height - border;
    right = add_extent((x + 1) * map->room_width, border);
    bottom = add_extent((y + 1) * map->room_height, border);

    while (*cursor < map->brush_count) {
        struct diz_brush *brush = &map->brushes[(*cursor)++];
        const long *data = brush->data;
        if (data[BRUSH_X] < right && data[BRUSH_Y] < bottom &&
            add_extent(data[BRUSH_X], data[BRUSH_W]) > left &&
            add_extent(data[BRUSH_Y], data[BRUSH_H]) > top)
            return brush;
    }
    return NULL;
}

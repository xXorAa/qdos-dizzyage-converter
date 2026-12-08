#include "cache.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

int diz_cache_read_word(FILE *file, unsigned long *value)
{
    unsigned char bytes[4];

    if (fread(bytes, 1, sizeof(bytes), file) != sizeof(bytes))
        return 0;
    *value = ((unsigned long)bytes[0] << 24) | ((unsigned long)bytes[1] << 16) |
             ((unsigned long)bytes[2] << 8) | bytes[3];
    return 1;
}

void diz_cache_open(struct diz_cache *cache, const char *path, struct pak *pak,
                    const struct diz_map *map, size_t tile_count)
{
    char magic[8], *name;
    size_t length = strlen(path);
    unsigned long size, crc, tiles, rooms, actual_size, actual_crc;

    name = malloc(length + sizeof("_cache"));
    if (!name)
        return;
    strcpy(name, path);
    strcat(name, "_cache");
    cache->file = fopen(name, "rb");
    free(name);
    if (!cache->file)
        return;
    if (fread(magic, 1, sizeof(magic), cache->file) != sizeof(magic) ||
        memcmp(magic, DIZ_CACHE_MAGIC, sizeof(magic)) ||
        !diz_cache_read_word(cache->file, &size) ||
        !diz_cache_read_word(cache->file, &crc) ||
        !diz_cache_read_word(cache->file, &tiles) ||
        !diz_cache_read_word(cache->file, &rooms) ||
        tiles != tile_count || rooms != (unsigned long)map->width * map->height) {
        diz_cache_close(cache);
        return;
    }
    actual_crc = pak_fingerprint(pak, &actual_size);
    if (!actual_size || size != actual_size || crc != actual_crc) {
        diz_cache_close(cache);
        return;
    }
    cache->native_phases = cache->native_sprites = 1;
    cache->tiles = tiles;
    cache->room_count = rooms;
    cache->rooms = DIZ_CACHE_HEADER + 4L * tiles;
}

void diz_cache_close(struct diz_cache *cache)
{
    if (cache->file)
        fclose(cache->file);
    memset(cache, 0, sizeof(*cache));
}

static int cache_seek(FILE *file, long index)
{
    unsigned long offset;
    return !fseek(file, index, SEEK_SET) && diz_cache_read_word(file, &offset) &&
           offset >= DIZ_CACHE_HEADER && offset <= LONG_MAX && !fseek(file, offset, SEEK_SET);
}

static int read_hidden_rgb(FILE *file, size_t size, unsigned char **pixels)
{
    unsigned long length, decoded = size;
    unsigned char *packed;
    int ok;

    if (!diz_cache_read_word(file, &length) || length > size + size / 1000 + 512)
        return 0;
    if (!length)
        return 1;
    packed = malloc(length);
    *pixels = malloc(size);
    ok = packed && *pixels && fread(packed, 1, length, file) == length &&
         uncompress(*pixels, &decoded, packed, length) == Z_OK && decoded == size;
    free(packed);
    if (!ok) {
        free(*pixels);
        *pixels = NULL;
    }
    return ok;
}

int diz_cache_tile(struct diz_cache *cache, size_t index, struct diz_tile *tile)
{
    unsigned long id, frames, width, height, crc;
    unsigned char *pixels;
    size_t size;
    FILE *file = cache->file;

    if (!file || index >= cache->tiles || !cache_seek(file, DIZ_CACHE_HEADER + 4L * index) ||
        !diz_cache_read_word(file, &id) || id != (unsigned long)tile->id ||
        !diz_cache_read_word(file, &frames) || frames != (unsigned long)tile->frames ||
        !diz_cache_read_word(file, &width) || !width || width > 4096 || width < frames ||
        !diz_cache_read_word(file, &height) || !height || height > 4096 ||
        !diz_cache_read_word(file, &crc))
        return 0;
    size = width * height;
    pixels = malloc(size);
    if (!pixels)
        return 0;
    if (fread(pixels, 1, size, file) != size || crc32(0, pixels, size) != crc ||
        !read_hidden_rgb(file, size, &tile->hidden_rgb)) {
        free(pixels);
        return 0;
    }
    tile->pixels = pixels;
    tile->width = width;
    tile->height = height;
    return 1;
}

int diz_cache_room(struct diz_cache *cache, struct diz_map *map, int rx, int ry,
                   unsigned char *background, unsigned char *material,
                   const struct diz_brush **overlays, size_t *overlay_count)
{
    unsigned long index = (unsigned long)ry * map->width + rx;
    unsigned long count, brush, packed_size, i;
    unsigned long back_size = map->room_width * map->room_height;
    unsigned long size = back_size + (map->room_width + 2 * DIZ_ROOM_BORDER) *
                                      (map->room_height + 2 * DIZ_ROOM_BORDER);
    unsigned long decoded = size;
    unsigned char *packed, *pixels;
    int success;
    FILE *file = cache->file;

    if (!file || !diz_map_room(map, rx, ry) || index >= cache->room_count ||
        !cache_seek(file, cache->rooms + 4L * index) ||
        !diz_cache_read_word(file, &count) || count > map->brush_count)
        return 0;
    for (i = 0; i < count; ++i) {
        if (!diz_cache_read_word(file, &brush) || brush >= map->brush_count)
            return 0;
        overlays[i] = &map->brushes[brush];
    }
    if (!diz_cache_read_word(file, &packed_size) || !packed_size || packed_size > size + 512)
        return 0;
    packed = malloc(packed_size);
    pixels = malloc(size);
    success = packed && pixels && fread(packed, 1, packed_size, file) == packed_size &&
              uncompress(pixels, &decoded, packed, packed_size) == Z_OK && decoded == size;
    if (success) {
        memcpy(background, pixels, back_size);
        memcpy(material, pixels + back_size, size - back_size);
        *overlay_count = count;
    }
    free(packed);
    free(pixels);
    return success;
}

int diz_cache_phase(struct diz_cache *cache, const struct diz_map *map, int rx, int ry,
                    unsigned int phases, unsigned int delay, unsigned int phase,
                    unsigned char **pixels, unsigned short **words)
{
    unsigned long index = (unsigned long)ry * map->width + rx;
    unsigned long overlays, length, actual_phases, actual_delay, encoded, i;
    size_t rgb_size = map->room_width * map->room_height;
    unsigned long output_size = rgb_size + rgb_size / 2;
    unsigned char *input, *output;
    unsigned short *packed;
    FILE *file = cache->file;

    if (!file || !cache->native_phases || index >= cache->room_count ||
        !cache_seek(file, cache->rooms + 4L * index) ||
        !diz_cache_read_word(file, &overlays) || overlays > map->brush_count ||
        fseek(file, 4L * overlays, SEEK_CUR) || !diz_cache_read_word(file, &length) ||
        length > LONG_MAX || fseek(file, length, SEEK_CUR) ||
        !diz_cache_read_word(file, &actual_phases) || !diz_cache_read_word(file, &actual_delay) ||
        actual_phases != phases || actual_delay != delay || phase >= phases)
        return 0;

    for (i = 0; i <= phase; ++i) {
        if (!diz_cache_read_word(file, &encoded) || !encoded || encoded > output_size + 512)
            return 0;
        if (i < phase && fseek(file, encoded, SEEK_CUR))
            return 0;
    }
    input = malloc(encoded);
    output = malloc(output_size);
    packed = malloc(rgb_size / 2);
    if (!input || !output || !packed || fread(input, 1, encoded, file) != encoded ||
        uncompress(output, &output_size, input, encoded) != Z_OK ||
        output_size != rgb_size + rgb_size / 2) {
        free(input);
        free(output);
        free(packed);
        return 0;
    }
    free(input);
#ifdef __QDOS__
    memcpy(packed, output + rgb_size, rgb_size / 2);
#else
    for (i = 0; i < rgb_size / 4; ++i)
        packed[i] = ((unsigned int)output[rgb_size + 2 * i] << 8) | output[rgb_size + 2 * i + 1];
#endif
    *pixels = output;
    *words = packed;
    return 1;
}

struct packed_hud_word *diz_cache_sprite(struct diz_cache *cache, size_t tile_index,
                                         const struct diz_tile *tile, unsigned int variant)
{
    unsigned long id, frames, width, height, crc, variants, encoded, hidden_length;
    long table;
    int words;
    unsigned long length;
    struct packed_hud_word *result;
    unsigned char *packed;
    FILE *file = cache->file;

    if (!file || !cache->native_sprites || tile_index >= cache->tiles ||
        !cache_seek(file, DIZ_CACHE_HEADER + 4L * tile_index) ||
        !diz_cache_read_word(file, &id) || id != (unsigned long)tile->id ||
        !diz_cache_read_word(file, &frames) || frames != (unsigned long)tile->frames ||
        !diz_cache_read_word(file, &width) || width != (unsigned long)tile->width ||
        !diz_cache_read_word(file, &height) || height != (unsigned long)tile->height ||
        !diz_cache_read_word(file, &crc) ||
        fseek(file, width * height, SEEK_CUR) || !diz_cache_read_word(file, &hidden_length) ||
        hidden_length > LONG_MAX || fseek(file, hidden_length, SEEK_CUR) ||
        !diz_cache_read_word(file, &variants) ||
        variants != frames * 16 || variant >= variants || (table = ftell(file)) < 0 ||
        !cache_seek(file, table + 4L * variant) || !diz_cache_read_word(file, &encoded))
        return NULL;
    words = (tile->width / tile->frames + (variant & 3) + 3) / 4;
    length = words * tile->height * 4;
    if (!encoded || encoded > length + 256)
        return NULL;
    packed = malloc(encoded);
    result = malloc(length);
    if (!packed || !result || fread(packed, 1, encoded, file) != encoded) {
        free(packed);
        free(result);
        return NULL;
    }
    width = length;
    if (uncompress((unsigned char *)result, &length, packed, encoded) != Z_OK || length != width) {
        free(result);
        result = NULL;
    }
    free(packed);
#ifndef __QDOS__
    if (result) {
        unsigned char *bytes = (unsigned char *)result;
        unsigned long i;
        for (i = 0; i < length / 4; ++i) {
            result[i].keep = ((unsigned int)bytes[4*i] << 8) | bytes[4*i+1];
            result[i].overlay = ((unsigned int)bytes[4*i+2] << 8) | bytes[4*i+3];
        }
    }
#endif
    return result;
}

#include "cache.h"
#include "mode8.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

struct assets {
    const struct pak *pak;
    struct diz_tile *tiles;
    size_t count;
};

static struct diz_tile *tile_for_brush(void *context, int id)
{
    const struct assets *assets = context;
    size_t i;

    for (i = 0; i < assets->count; ++i)
        if (assets->tiles[i].id == id && assets->tiles[i].pixels)
            return &assets->tiles[i];
    return NULL;
}

static int write_word(FILE *file, unsigned long value)
{
    unsigned char bytes[] = {value >> 24, value >> 16, value >> 8, value};
    return fwrite(bytes, 1, sizeof(bytes), file) == sizeof(bytes);
}

static int record_offset(FILE *file, long index)
{
    long offset = ftell(file);
    return offset >= DIZ_CACHE_HEADER && (unsigned long)offset <= 0xffffffffUL &&
           !fseek(file, index, SEEK_SET) && write_word(file, offset) &&
           !fseek(file, offset, SEEK_SET);
}

static int write_sprite_masks(FILE *file, const struct diz_tile *tile)
{
    int width = tile->width / tile->frames, variant, frame, align, odd, flip;
    int row, word, column, x, count;
    unsigned char raw[32 * 9 * 4], packed[32 * 9 * 4 + 256], *output;
    unsigned short keep, value, pixel_bits;
    unsigned char pixel;
    unsigned long packed_size;
    long table;

    if (width > 32 || tile->height > 32 || tile->frames > 12)
        return write_word(file, 0);
    count = tile->frames * 16;
    if (!write_word(file, count) || (table = ftell(file)) < 0)
        return 0;
    for (variant = 0; variant < count; ++variant)
        if (!write_word(file, 0))
            return 0;
    for (variant = 0; variant < count; ++variant) {
        frame = variant / 16;
        align = variant & 3;
        odd = (variant >> 2) & 1;
        flip = variant & 8;
        output = raw;
        for (row = 0; row < tile->height; ++row)
            for (word = 0; word < (width + align + 3) / 4; ++word) {
                keep = 0xffff;
                value = 0;
                for (column = 0; column < 4; ++column) {
                    x = word * 4 + column - align;
                    if (x < 0 || x >= width)
                        continue;
                    if (flip)
                        x = width - 1 - x;
                    pixel = tile->pixels[row * tile->width + frame * width + x];
                    if (pixel != DIZ_TILE_TRANSPARENT) {
                        pixel_bits = 0x80c0U >> (column * 2);
                        keep &= ~pixel_bits;
                        value |= diz_mode8_word(pixel, row + odd, column);
                    }
                }
                *output++ = keep >> 8;
                *output++ = keep;
                *output++ = value >> 8;
                *output++ = value;
            }
        packed_size = sizeof(packed);
        if (compress2(packed, &packed_size, raw, output - raw, Z_BEST_SPEED) != Z_OK ||
            !record_offset(file, table + 4L * variant) || !write_word(file, packed_size) ||
            fwrite(packed, 1, packed_size, file) != packed_size)
            return 0;
    }
    return 1;
}

static int write_hidden_rgb(FILE *file, const struct diz_tile *tile, size_t size)
{
    unsigned long length = compressBound(size);
    unsigned char *packed;
    int ok;

    if (!tile->hidden_rgb)
        return write_word(file, 0);
    packed = malloc(length);
    if (!packed)
        return 0;
    ok = compress2(packed, &length, tile->hidden_rgb, size, Z_BEST_SPEED) == Z_OK &&
         write_word(file, length) && fwrite(packed, 1, length, file) == length;
    free(packed);
    return ok;
}

static int write_tiles(FILE *file, struct assets *assets)
{
    size_t i, size;

    for (i = 0; i < assets->count; ++i) {
        struct diz_tile *tile = &assets->tiles[i];
        const char *error = diz_load_tile(assets->pak, tile);
        if (error) {
            if (diz_asset_path(tile->source.name, "", ".png")) {
                fprintf(stderr, "%s: %s\n", tile->source.name, error);
                return 0;
            }
            fprintf(stderr, "%s: %s (left in the original PAK)\n", tile->source.name, error);
            continue; /* The runtime can still try the original PAK member. */
        }
        size = (size_t)tile->width * tile->height;
        if (!record_offset(file, DIZ_CACHE_HEADER + 4L * i) ||
            !write_word(file, tile->id) || !write_word(file, tile->frames) ||
            !write_word(file, tile->width) || !write_word(file, tile->height) ||
            !write_word(file, crc32(0, tile->pixels, size)) ||
            fwrite(tile->pixels, 1, size, file) != size ||
            !write_hidden_rgb(file, tile, size) || !write_sprite_masks(file, tile))
            return 0;
    }
    return 1;
}

static int write_phases(FILE *file, const struct diz_brush_view *view,
                        const unsigned char *background, const struct diz_brush **overlays,
                        size_t count, unsigned char *phase, unsigned char *packed,
                        unsigned long capacity)
{
    unsigned int delay, phases, index, x, y, column;
    unsigned long size, packed_size;
    size_t i, rgb_size = view->width * view->height;
    unsigned char *out;

    phases = view->width % 4 ? 0 : diz_room_phases(view, overlays, count, &delay);
    if (!write_word(file, phases) || !write_word(file, phases ? delay : 0))
        return 0;
    for (index = 0; index < phases; ++index) {
        memcpy(phase, background, rgb_size);
        for (i = 0; i < count; ++i)
            diz_paint_brush(view, overlays[i], phase, 0,
                            overlays[i]->data[BRUSH_ANIM] == 2 ? index : 0);
        out = phase + rgb_size;
        for (y = 0; y < (unsigned int)view->height; ++y)
            for (x = 0; x < (unsigned int)view->width; x += 4) {
                unsigned short word = 0;
                for (column = 0; column < 4; ++column)
                    word |= diz_mode8_word(phase[y * view->width + x + column], y, column);
                *out++ = word >> 8;
                *out++ = word;
            }
        size = rgb_size + rgb_size / 2;
        packed_size = capacity;
        if (compress2(packed, &packed_size, phase, size, Z_BEST_COMPRESSION) != Z_OK ||
            !write_word(file, packed_size) || fwrite(packed, 1, packed_size, file) != packed_size)
            return 0;
    }
    return 1;
}

static int write_rooms(FILE *file, struct diz_map *map, struct assets *assets)
{
    struct diz_brush_view view;
    const struct diz_brush **overlays;
    unsigned char *pixels, *packed, *phase;
    unsigned long back_size, size, capacity, packed_size;
    size_t i, count;
    long rx, ry;
    int success = 0;

    view.width = map->room_width;
    view.height = map->room_height;
    view.context = assets;
    view.clip = NULL;
    view.tile = tile_for_brush;
    back_size = view.width * view.height;
    size = back_size + (view.width + 2 * DIZ_ROOM_BORDER) *
                       (view.height + 2 * DIZ_ROOM_BORDER);
    capacity = compressBound(size);
    pixels = malloc(size);
    phase = malloc(back_size + back_size / 2);
    packed = malloc(capacity);
    overlays = malloc((map->brush_count ? map->brush_count : 1) * sizeof(*overlays));
    if (!pixels || !packed || !overlays || !phase)
        goto done;
    for (ry = 0; ry < map->height; ++ry) {
        view.y = ry * view.height;
        for (rx = 0; rx < map->width; ++rx) {
            view.x = rx * view.width;
            diz_paint_room(&view, map, rx, ry, pixels, pixels + back_size, overlays, &count);
            packed_size = capacity;
            if (compress2(packed, &packed_size, pixels, size, Z_BEST_SPEED) != Z_OK ||
                !record_offset(file, DIZ_CACHE_HEADER + 4L *
                                     (assets->count + ry * map->width + rx)) ||
                !write_word(file, count))
                goto done;
            for (i = 0; i < count; ++i)
                if (!write_word(file, overlays[i] - map->brushes))
                    goto done;
            if (!write_word(file, packed_size) ||
                fwrite(packed, 1, packed_size, file) != packed_size ||
                !write_phases(file, &view, pixels, overlays, count, phase, packed, capacity))
                goto done;
        }
    }
    success = 1;

done:
    free(phase);
    free(overlays);
    free(packed);
    free(pixels);
    return success;
}

int main(int argc, char **argv)
{
    struct pak pak;
    struct pak_entry entry;
    struct diz_map map;
    struct assets assets = {&pak, NULL, 0};
    const char *error;
    unsigned char *bytes;
    unsigned long size, crc, i, rooms;
    FILE *output = NULL;

    if (argc != 3) {
        fprintf(stderr, "Usage: %s PAKFILE CACHEFILE\n", argv[0]);
        return EXIT_FAILURE;
    }
    diz_map_init(&map);
    error = pak_open(&pak, argv[1]);
    if (error)
        goto done;
    if (!pak_find(&pak, "data/map/dizzy.map", &entry)) {
        error = "Missing map";
        goto done;
    }
    error = pak_read(&pak, &entry, &bytes);
    if (error)
        goto done;
    error = diz_map_load_memory(&map, bytes, entry.size);
    free(bytes);
    if (error)
        goto done;
    if (map.room_width > 256 || map.room_height > 256) {
        error = "Unsupported room size";
        goto done;
    }
    error = diz_index_tiles(&pak, &assets.tiles, &assets.count);
    if (error)
        goto done;
    crc = pak_fingerprint(&pak, &size);
    rooms = map.width * map.height;
    output = fopen(argv[2], "wb");
    error = "Could not write QDOS cache";
    if (!output || !size || fwrite(DIZ_CACHE_MAGIC, 1, 8, output) != 8 ||
        !write_word(output, size) || !write_word(output, crc) ||
        !write_word(output, assets.count) || !write_word(output, rooms))
        goto done;
    for (i = 0; i < assets.count + rooms; ++i)
        if (!write_word(output, 0))
            goto done;
    if (write_tiles(output, &assets) && write_rooms(output, &map, &assets))
        error = NULL;

done:
    if (output && fclose(output))
        error = "Could not close QDOS cache";
    if (error) {
        fprintf(stderr, "%s: %s\n", argv[1], error);
        if (output)
            remove(argv[2]);
    }
    for (i = 0; i < assets.count; ++i) {
        free(assets.tiles[i].pixels);
        free(assets.tiles[i].hidden_rgb);
    }
    free(assets.tiles);
    diz_map_clear(&map);
    pak_close(&pak);
    return error ? EXIT_FAILURE : EXIT_SUCCESS;
}

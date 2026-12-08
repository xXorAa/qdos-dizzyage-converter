#include "resources.h"
#ifdef DIZ_HOST_PNG
#include <png.h>
#endif

#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static int path_char(unsigned char c) { return c == '\\' ? '/' : tolower(c); }

int diz_asset_path(const char *name, const char *prefix, const char *suffix)
{
    size_t length, tail;
    while (*prefix) {
        if (path_char(*name++) != *prefix++)
            return 0;
    }
    length = strlen(name);
    tail = strlen(suffix);
    if (length < tail)
        return 0;
    name += length - tail;
    while (*suffix) {
        if (path_char(*name++) != *suffix++)
            return 0;
    }
    return 1;
}

struct material_name {
    char name[40];
    int index;
};

static void read_defines(char *text, struct diz_settings *settings,
                         struct material_name *materials, size_t *count, unsigned int *found,
                         int title[2])
{
    struct {
        const char *name;
        int *value;
    } fields[] = {{"PLAYER_BEGINX", &settings->spawn_x},
                  {"PLAYER_BEGINY", &settings->spawn_y},
                  {"PLAYER_LAYER", &settings->layer},
                  {"DIZ_POW", &settings->jump},
                  {"MAT_JUMPFIX", &settings->fixed_material},
                  {"JUMPFIXPOW", &settings->fixed_power},
                  {"MAT_JUMPPRO", &settings->progressive_material},
                  {"JUMPPROPOW", &settings->progressive_power},
                  {"PLAYER_MAINMENUX", &title[0]},
                  {"PLAYER_MAINMENUY", &title[1]}};
    char key[40], *line;
    int value;
    size_t i;
    for (line = strtok(text, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        if (sscanf(line, " #def %39[A-Za-z0-9_] %d", key, &value) != 2)
            continue;
        for (i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
            if (!strcmp(key, fields[i].name)) {
                *fields[i].value = value;
                *found |= 1U << i;
                break;
            }
        }
        if (strncmp(key, "MAT_", 4) || value < 0 || value >= 32)
            continue;
        for (i = 0; i < *count; ++i)
            if (!strcmp(materials[i].name, key))
                break;
        if (i < 64) {
            if (i == *count)
                ++*count;
            strcpy(materials[i].name, key);
            materials[i].index = value;
        }
    }
}

static void read_densities(char *text, struct diz_settings *settings,
                           const struct material_name *materials, size_t count)
{
    static const char *levels[] = {"MATD_VOID", "MATD_SOFT", "MATD_HARD", "MATD_JUMP"};
    char material[40], density[40], *line;
    size_t i, level;
    for (line = strtok(text, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        if (sscanf(line, " MaterialSetDensity ( %39[A-Za-z0-9_] , %39[A-Za-z0-9_]", material,
                   density) != 2)
            continue;
        for (level = 0; level < sizeof(levels) / sizeof(levels[0]); ++level)
            if (!strcmp(levels[level], density))
                break;
        if (level == sizeof(levels) / sizeof(levels[0]))
            continue;
        for (i = 0; i < count; ++i)
            if (!strcmp(materials[i].name, material))
                settings->density[materials[i].index] = level;
    }
}

const char *diz_load_settings(const struct pak *pak, struct diz_settings *settings)
{
    struct material_name materials[64];
    size_t count = 0;
    unsigned int found = 0;
    const unsigned char *cursor;
    unsigned char *text;
    struct pak_entry entry;
    const char *error;
    int pass, title[2] = {-1, -1};

    memset(settings, 0, sizeof(*settings));
    settings->layer = 7;
    settings->jump = 7;
    settings->fixed_material = -2;
    settings->progressive_material = -2;
    for (pass = 0; pass < 2; ++pass) {
        cursor = NULL;
        while (pak_next(pak, &cursor, &entry)) {
            if (!diz_asset_path(entry.name, "data/scripts/", ".gs"))
                continue;
            error = pak_read(pak, &entry, &text);
            if (error)
                return error;
            if (!pass)
                read_defines((char *)text, settings, materials, &count, &found, title);
            else
                read_densities((char *)text, settings, materials, count);
            free(text);
        }
    }
    if ((found & 3) == 3)
        return NULL;
    /* Script-driven games move the player themselves when leaving MainMenu. */
    if (title[0] >= 0 && title[1] >= 0) {
        settings->spawn_x = title[0];
        settings->spawn_y = title[1];
        return NULL;
    }
    return "PAK scripts do not declare a player or title start";
}

static int tile_name(const char *name, int *id, int *frames)
{
    const char *base = name;
    char *end;
    long value;
    while (*name) {
        if (path_char(*name) == '/')
            base = name + 1;
        ++name;
    }
    if (!isdigit((unsigned char)*base))
        return 0;
    value = strtol(base, &end, 10);
    if (value < 0 || value > INT_MAX)
        return 0;
    *id = value;
    *frames = 1;
    while (*end && isspace((unsigned char)*end))
        ++end;
    while (*end && !isspace((unsigned char)*end))
        ++end;
    while (*end && isspace((unsigned char)*end))
        ++end;
    if (isdigit((unsigned char)*end)) {
        value = strtol(end, NULL, 10);
        if (value > 0 && value <= INT_MAX)
            *frames = value;
    }
    return 1;
}

static int tile_asset(const char *name, const char *prefix)
{
    return diz_asset_path(name, prefix, ".tga") || diz_asset_path(name, prefix, ".png");
}

static int base_tile(const char *name)
{
    return tile_asset(name, "data/tiles/") && !tile_asset(name, "data/tiles/loading/");
}

static int default_language_tile(const char *name)
{
    return tile_asset(name, "data/local_0/tiles/");
}

const char *diz_index_tiles(const struct pak *pak, struct diz_tile **tiles, size_t *count)
{
    const unsigned char *cursor = NULL;
    struct pak_entry entry;
    size_t i, total = 0;
    int id, frames, pass;

    *tiles = NULL;
    *count = 0;
    while (pak_next(pak, &cursor, &entry))
        if (base_tile(entry.name) || default_language_tile(entry.name))
            ++total;
    if (!total || total > (size_t)-1 / sizeof(**tiles))
        return "No supported tiles in archive";
    *tiles = calloc(total, sizeof(**tiles));
    if (!*tiles)
        return "Out of memory indexing archive tiles";

    /* Startup loads base tiles before the default language's tile group. */
    for (pass = 0; pass < 2; ++pass) {
        cursor = NULL;
        while (pak_next(pak, &cursor, &entry)) {
            if (!(pass ? default_language_tile(entry.name) : base_tile(entry.name)) ||
                !tile_name(entry.name, &id, &frames))
                continue;
            for (i = 0; i < *count; ++i)
                if ((*tiles)[i].id == id)
                    break;
            if (i == *count) {
                (*tiles)[i].id = id;
                (*tiles)[i].frames = frames;
                (*tiles)[i].source = entry;
                ++*count;
            }
        }
    }
    return *count ? NULL : "No numbered tiles in archive";
}

static unsigned int little16(const unsigned char *bytes)
{
    return (unsigned int)bytes[0] | (unsigned int)bytes[1] << 8;
}

int diz_load_font(const struct pak *pak, struct diz_font *font)
{
    const unsigned char *cursor = NULL;
    unsigned char *bytes;
    struct pak_entry entry;
    size_t i;
    int frames;

    memset(font, 0, sizeof(*font));
    while (pak_next(pak, &cursor, &entry)) {
        if (!diz_asset_path(entry.name, "data/fonts/", ".fnt") ||
            !tile_name(entry.name, &font->id, &frames))
            continue;
        if (pak_read(pak, &entry, &bytes))
            return 0;
        if (entry.size >= 24 && !memcmp(bytes, "FNT0", 4) && (entry.size - 24) % 6 == 0) {
            font->height = little16(bytes + 6);
            font->spacing_x = (short)little16(bytes + 8);
            font->spacing_y = (short)little16(bytes + 10);
            for (i = 24; i < entry.size; i += 6) {
                struct diz_glyph *glyph = &font->glyph[bytes[i]];
                glyph->x = little16(bytes + i + 1);
                glyph->y = little16(bytes + i + 3);
                glyph->width = bytes[i + 5];
            }
        }
        free(bytes);
        return font->height > 0;
    }
    return 0;
}

static unsigned char rgb332(const unsigned char *pixel)
{
    int color = (pixel[1] & 224) | ((pixel[2] & 224) >> 3) | (pixel[0] >> 6);
    return color < DIZ_TILE_TRANSPARENT ? color : DIZ_TILE_TRANSPARENT - 1;
}

static int store_tile_pixel(struct diz_tile *tile, size_t total, size_t position,
                            unsigned char color, int transparent)
{
    if (transparent && color) {
        if (!tile->hidden_rgb) {
            tile->hidden_rgb = calloc(total, 1);
            if (!tile->hidden_rgb)
                return 0;
        }
        tile->hidden_rgb[position] = color;
    }
    tile->pixels[position] = transparent ? DIZ_TILE_TRANSPARENT : color;
    return 1;
}

static const char *decode_tga(struct diz_tile *tile, const unsigned char *data, size_t size)
{
    unsigned int width, height, stride, flags, kind, count, repeat, x, y;
    unsigned char color = 0;
    int transparent = 0;
    size_t offset, index = 0, total, position;

    if (size < 18)
        return "Truncated TGA header";
    width = little16(data + 12);
    height = little16(data + 14);
    kind = data[2];
    stride = data[16] / 8;
    flags = data[17];
    offset = 18 + data[0];
    if (data[1] || (kind != 2 && kind != 10) || (data[16] != 24 && data[16] != 32) || !width ||
        !height || width > 4096 || height > 4096 || width < (unsigned int)tile->frames || offset > size)
        return "Unsupported TGA tile";

    total = (size_t)width * height;
    tile->pixels = malloc(total);
    if (!tile->pixels)
        return "Out of memory decoding TGA tile";
    x = 0;
    y = 0;
    while (index < total) {
        count = 1;
        repeat = 0;
        if (kind == 10) {
            if (offset == size)
                return "Truncated TGA packet";
            count = (data[offset] & 127) + 1;
            repeat = data[offset++] & 128;
        }
        if (count > total - index || (repeat ? stride : stride * count) > size - offset)
            return "Invalid TGA packet bounds";
        if (repeat) {
            color = rgb332(data + offset);
            transparent = stride == 4 && data[offset + 3] < 128;
            offset += stride;
        }
        while (count--) {
            if (!repeat) {
                color = rgb332(data + offset);
                transparent = stride == 4 && data[offset + 3] < 128;
                offset += stride;
            }
            position = ((flags & 32) ? y : height - 1 - y) * width +
                       ((flags & 16) ? width - 1 - x : x);
            if (!store_tile_pixel(tile, total, position, color, transparent))
                return "Out of memory decoding opaque tile colors";
            if (++x == width) {
                x = 0;
                ++y;
            }
            ++index;
        }
    }
    tile->width = width;
    tile->height = height;
    return NULL;
}

#ifdef DIZ_HOST_PNG
static const char *decode_png(struct diz_tile *tile, const unsigned char *data, size_t size)
{
    png_image image;
    unsigned char *rgba;
    size_t i, total;
    const char *error = NULL;

    memset(&image, 0, sizeof(image));
    image.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_memory(&image, data, size))
        return "Invalid PNG tile header";
    if (!image.width || !image.height || image.width > 4096 || image.height > 4096 ||
        image.width < (unsigned int)tile->frames) {
        png_image_free(&image);
        return "Unsupported PNG tile dimensions";
    }
    image.format = PNG_FORMAT_BGRA;
    total = (size_t)image.width * image.height;
    rgba = malloc(PNG_IMAGE_SIZE(image));
    tile->pixels = malloc(total);
    if (!rgba || !tile->pixels) {
        error = "Out of memory decoding PNG tile";
    } else if (!png_image_finish_read(&image, NULL, rgba, 0, NULL)) {
        error = "Could not decode PNG tile";
    } else {
        for (i = 0; i < total; ++i) {
            if (!store_tile_pixel(tile, total, i, rgb332(rgba + i * 4), rgba[i * 4 + 3] < 128)) {
                error = "Out of memory decoding opaque tile colors";
                break;
            }
        }
        tile->width = image.width;
        tile->height = image.height;
    }
    png_image_free(&image);
    free(rgba);
    return error;
}
#endif

const char *diz_load_tile(const struct pak *pak, struct diz_tile *tile)
{
    unsigned char *data;
    const char *error = pak_read(pak, &tile->source, &data);
    if (!error) {
        if (diz_asset_path(tile->source.name, "", ".png")) {
#ifdef DIZ_HOST_PNG
            error = decode_png(tile, data, tile->source.size);
#else
            error = "PNG tiles require a generated graphics cache";
#endif
        } else {
            error = decode_tga(tile, data, tile->source.size);
        }
        free(data);
    }
    if (error) {
        free(tile->pixels);
        free(tile->hidden_rgb);
        tile->pixels = NULL;
        tile->hidden_rgb = NULL;
        tile->failed = 1;
    }
    return error;
}

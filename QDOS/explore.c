#include "action.h"
#include "audio.h"
#include "brush.h"
#include "cache.h"
#include "mode8.h"
#include "map.h"
#include "player.h"
#include "resources.h"
#include <ctype.h>
#include <limits.h>

#include <qdos.h>
#include <stdlib.h>
#include <string.h>
#include <sys/qlib.h>

#define SCREEN_WIDTH 256
#define SCREEN_HEIGHT 256
#define HUD_HEIGHT 192
#define ACTION_TOP 204
#define BORDER DIZ_ROOM_BORDER
#define LAYERS DIZ_ROOM_LAYERS
#define MAX_DAMAGE_REGIONS 4
#define MAX_ROOM_PHASES DIZ_ROOM_PHASES
#define MAX_PHASE_BYTES (160UL * 1024UL)

long _stack = 65536;

struct drawn_object {
    long fields[BRUSH_ANIM + 1];
    int visible;
};

struct drawn_player {
    struct diz_player_sprite sprite;
    struct diz_tile *tile;
    int layer;
};

enum game_hud { HUD_GENERIC, HUD_OCEAN, HUD_UNDERGROUND, HUD_MAGICLAND, HUD_TREASURE };

#define SPRITE_SLOTS 8
#define PLAYER_SPRITE_SLOTS 24

struct packed_sprite {
    const struct diz_tile *tile;
    unsigned int variant;
    struct packed_hud_word *words;
};

struct phase_damage {
    struct diz_rect rects[MAX_DAMAGE_REGIONS];
    int count, valid;
};

struct game {
    struct diz_map map;
    struct diz_brush_view brush_view;
    struct diz_cache cache;
    struct diz_player player;
    struct diz_player_world world;
    struct pak pak;
    struct diz_tile *tiles;
    struct diz_tile *recent_tiles[64];
    size_t tile_count;
    struct diz_settings settings;
    struct diz_action action;
    struct diz_audio audio;
    struct diz_font font;
    unsigned int hud_tick;
    unsigned char *hud, *screen_pixels;
    struct packed_hud_word *packed_hud;
    unsigned short *menu_backing;
    size_t menu_capacity;
    struct diz_rect menu_rect;
    unsigned long menu_border_color;
    int menu_border_width, menu_border_height, menu_border_x_offset, menu_visible;
    int menu_font;
    char menu_text[DIZ_ACTION_TEXT];
    unsigned short packed_row[SCREEN_WIDTH / 4];
    struct packed_sprite sprites[SPRITE_SLOTS], player_sprites[PLAYER_SPRITE_SLOTS];
    unsigned int sprite_next, player_sprite_next;
    const struct packed_hud_word *packed_player, *packed_object;
    const struct diz_brush *packed_object_brush;
    int packed_object_x, packed_object_y, packed_object_width, packed_object_height;
    int allow_packed_sprites;
    enum game_hud hud_style;
    int packed_hud_visible, hud_values[6];
    int treasure_inventory[4], treasure_shift, treasure_words;
    unsigned long treasure_name_revision;
    int score_lookup_valid;
    const struct diz_brush *score_object;
    unsigned long score_id_revision;
    char hud_room_name[128];
    const char *room_update, *room_after_update;
    const struct gs_value *jump_up_setting, *water_play, *scuba_id;
    int room_events_valid;
    int screen_matches, slow_mode;
    char save_prefix[DIZ_SAVE_PREFIX_SIZE];
    int room_x, room_y, width, height;
    unsigned char *background, *frame, *material;
    const struct diz_brush **room_overlays;
    size_t room_overlay_count;
    size_t *colliders, *draw_next, draw_heads[LAYERS];
    size_t *room_objects, room_object_count;
    unsigned long room_object_revision, draw_object_revision;
    struct drawn_object *drawn_objects;
    struct drawn_player drawn_player, next_player;
    unsigned int drawn_frame;
    int room_frame_valid, track_hud;
    struct diz_rect frame_damage, hud_damage;
    struct diz_rect damage_regions[MAX_DAMAGE_REGIONS];
    int damage_count, damage_merged;
    unsigned char *phase_pixels[MAX_ROOM_PHASES];
    unsigned short *phase_packed[MAX_ROOM_PHASES];
    unsigned int phase_pack_failed;
    struct phase_damage phase_damage[MAX_ROOM_PHASES][MAX_ROOM_PHASES];
    unsigned int phase_count, phase_delay;
};

static struct diz_tile *find_tile(void *context, int id)
{
    struct game *game = context;
    unsigned int slot = (unsigned int)id & 63;
    struct diz_tile *recent = game->recent_tiles[slot];
    size_t i;
    if (recent && recent->id == id)
        return recent->failed ? NULL : recent;
    for (i = 0; i < game->tile_count; ++i) {
        struct diz_tile *tile = &game->tiles[i];
        if (tile->id == id) {
            game->recent_tiles[slot] = tile;
            if (tile->failed)
                return NULL;
            if (!tile->pixels && !diz_cache_tile(&game->cache, i, tile)) {
                const char *error = diz_load_tile(&game->pak, tile);
                if (error) {
                    fprintf(stderr, "%s: %s\n", tile->source.name, error);
                    return NULL;
                }
            }
            return tile;
        }
    }
    return NULL;
}

static const char *load_archive_map(struct game *game)
{
    struct pak_entry entry;
    unsigned char *bytes;
    const char *error;

    if (!pak_find(&game->pak, "data/map/dizzy.map", &entry))
        return "Archive does not contain data/map/dizzy.map";
    error = pak_read(&game->pak, &entry, &bytes);
    if (error)
        return error;
    error = diz_map_load_memory(&game->map, bytes, entry.size);
    if (!error)
        game->score_lookup_valid = 0;
    free(bytes);
    return error;
}

static void bind_player_settings(struct game *game)
{
    struct gs_program *program = game->action.program;
    game->jump_up_setting = gs_program_global_value(program, "SUPPORT_JUMPUP");
    game->water_play = gs_program_global_value(program, "SUPPORT_WATERPLAY");
    game->scuba_id = gs_program_global_value(program, "ID_SCUBA");
}

static void configure_packed_hud(struct game *game)
{
    unsigned long size, crc;
    size_t i;
    static const struct {
        unsigned long size, crc;
        enum game_hud style;
    } known[] = {
        {262956UL, 0x41837922UL, HUD_OCEAN},
        {251630UL, 0x01995c78UL, HUD_UNDERGROUND},
        {738007UL, 0xe8b5267fUL, HUD_MAGICLAND},
        {2281763UL, 0x97e4526dUL, HUD_TREASURE}
    };

    if (!game->hud || ((game->width | DIZ_HUD_VIEW_X) & 3))
        return;
    crc = pak_fingerprint(&game->pak, &size);
    for (i = 0; i < sizeof(known) / sizeof(known[0]); ++i)
        if (size == known[i].size && crc == known[i].crc) {
            game->hud_style = known[i].style;
            if (game->hud_style == HUD_UNDERGROUND || game->hud_style == HUD_TREASURE)
                bind_player_settings(game);
            return;
        }
}

static const char *load_game(struct game *game, const char *path, const char *slot_prefix)
{
    const char *error;

    const char *separator = strchr(path, '_'), *p;
    size_t device_length = separator && separator - path < 7 ? separator - path + 1 : 0;
    size_t prefix_length = strlen(slot_prefix);

    if (device_length + prefix_length >= sizeof(game->save_prefix))
        return "Save prefix is too long";
    for (p = slot_prefix; *p; ++p)
        if (!isalnum((unsigned char)*p) && *p != '_')
            return "Save prefix must use letters, numbers or underscores";
    memcpy(game->save_prefix, path, device_length);
    strcpy(game->save_prefix + device_length, slot_prefix);

    error = pak_open(&game->pak, path);
    if (error)
        return error;
    error = diz_load_settings(&game->pak, &game->settings);
    if (error)
        return error;
    memcpy(game->world.density, game->settings.density, sizeof(game->world.density));

    error = load_archive_map(game);
    if (error)
        return error;

    error = diz_index_tiles(&game->pak, &game->tiles, &game->tile_count);
    if (error)
        return error;
    game->width = game->map.room_width;
    game->height = game->map.room_height;
    game->brush_view.width = game->width;
    game->brush_view.height = game->height;
    game->brush_view.context = game;
    game->brush_view.tile = find_tile;
    if (game->width > SCREEN_WIDTH || game->height > SCREEN_HEIGHT ||
        !diz_map_room(&game->map, game->settings.spawn_x / game->width,
                      game->settings.spawn_y / game->height) ||
        game->settings.spawn_x < 0 || game->settings.spawn_y < 0)
        return "Room geometry or player start is outside the supported bounds";

    game->background = malloc(game->width * game->height);
    game->frame = malloc(game->width * game->height);
    game->world.material_left = game->world.material_top = -BORDER;
    game->world.material_width = game->width + 2 * BORDER;
    game->world.material_height = game->height + 2 * BORDER;
    game->material = malloc(game->world.material_width * game->world.material_height);
    game->world.materials = game->material;
    if (game->map.brush_count)
        game->room_overlays = malloc(game->map.brush_count * sizeof(*game->room_overlays));
    if (game->map.object_count) {
        game->colliders = malloc(game->map.object_count * sizeof(*game->colliders));
        game->draw_next = malloc(game->map.object_count * sizeof(*game->draw_next));
        game->room_objects = malloc(game->map.object_count * sizeof(*game->room_objects));
        game->drawn_objects = calloc(game->map.object_count, sizeof(*game->drawn_objects));
    }
    if (!game->background || !game->frame || !game->material ||
        (game->map.brush_count && !game->room_overlays) ||
        (game->map.object_count && (!game->colliders || !game->draw_next)))
        return "Out of memory creating the room buffers";

    diz_cache_open(&game->cache, path, &game->pak, &game->map, game->tile_count);

    if (game->width <= SCREEN_WIDTH - DIZ_HUD_VIEW_X &&
        game->height <= HUD_HEIGHT - DIZ_HUD_VIEW_Y) {
        game->hud = malloc(SCREEN_WIDTH * HUD_HEIGHT);
        if (!game->hud)
            return "Out of memory creating HUD surface";
        diz_load_font(&game->pak, &game->font);
    }
    game->screen_pixels = malloc(game->hud ? SCREEN_WIDTH * HUD_HEIGHT :
                                            game->width * game->height);
    if (!diz_action_init(&game->action, &game->pak, &game->map, &game->player))
        return "Could not initialise GS actions";
    strcpy(game->action.save_prefix, game->save_prefix);
    configure_packed_hud(game);
    return NULL;
}

static void clear_room_phases(struct game *game)
{
    unsigned int i;

    for (i = 0; i < MAX_ROOM_PHASES; ++i) {
        free(game->phase_pixels[i]);
        game->phase_pixels[i] = NULL;
        free(game->phase_packed[i]);
        game->phase_packed[i] = NULL;
    }
    game->phase_count = 0;
    game->phase_pack_failed = 0;
    memset(game->phase_damage, 0, sizeof(game->phase_damage));
}

static void clear_game(struct game *game)
{
    unsigned int i;
    if (game->tiles)
        for (i = 0; i < game->tile_count; ++i) {
            free(game->tiles[i].pixels);
            free(game->tiles[i].hidden_rgb);
        }
    free(game->tiles);
    free(game->background);
    free(game->frame);
    free(game->hud);
    free(game->screen_pixels);
    free(game->packed_hud);
    free(game->menu_backing);
    for (i = 0; i < SPRITE_SLOTS; ++i)
        free(game->sprites[i].words);
    for (i = 0; i < PLAYER_SPRITE_SLOTS; ++i)
        free(game->player_sprites[i].words);
    free(game->material);
    free(game->room_overlays);
    clear_room_phases(game);
    free(game->colliders);
    free(game->draw_next);
    free(game->room_objects);
    free(game->drawn_objects);
    diz_action_clear(&game->action);
    diz_map_clear(&game->map);
    diz_cache_close(&game->cache);
    pak_close(&game->pak);
}

static int material_at(void *context, int x, int y)
{
    struct game *game = context;
    x += BORDER;
    y += BORDER;
    if (x < 0 || y < 0 || x >= game->width + 2 * BORDER || y >= game->height + 2 * BORDER)
        return 0;
    return game->material[y * (game->width + 2 * BORDER) + x];
}

static int tile_frames(void *context, int id)
{
    struct diz_tile *tile = find_tile(context, id);
    return tile ? tile->frames : 0;
}

static int underground_dry_update(struct game *game)
{
    enum { MAT_HURT = 2, MAT_KILL, MAT_CLOUD, MAT_CLIMB, MAT_WIND,
           MAT_BLOCK, MAT_JUMPFIX, MAT_JUMPPRO };
    const unsigned int safe = 3U | (1U << MAT_CLOUD) | (1U << MAT_CLIMB) | (1U << MAT_WIND);
    const unsigned int stable = (1U << MAT_BLOCK) | (1U << MAT_JUMPFIX) |
                                (1U << MAT_JUMPPRO) | (1U << MAT_CLIMB);
    struct diz_action *action = &game->action;
    int *p = game->player.data;
    int slot, item, costume = 0;

    /* Full fast path for the dry, live player in the verified PAK.
       Scripted water, damage, and death still use HandlerPlayerUpdate. */
    if (game->hud_style != HUD_UNDERGROUND || action->pending_command ||
        !game->water_play || game->water_play->type != GS_INT ||
        game->water_play->data.integer || !game->scuba_id ||
        game->scuba_id->type != GS_INT || p[P_LIFE] <= 0 ||
        (p[P_MATINSIDE] & ((1U << MAT_HURT) | (1U << MAT_KILL))))
        return 0;
    if (game->scuba_id->data.integer != -1) {
        for (slot = 50; slot < 53; ++slot) {
            item = action->game[slot];
            if (item >= 0 && (size_t)item < game->map.object_count &&
                game->map.objects[item].data[BRUSH_ID] == game->scuba_id->data.integer &&
                diz_map_find(game->map.objects, game->map.object_count,
                             game->scuba_id->data.integer) == &game->map.objects[item]) {
                costume = 500;
                break;
            }
        }
    }
    p[P_COSTUME] = costume;
    if (p[P_MATUNDER] & (1U << MAT_WIND))
        p[P_Y] -= 2;
    if (p[P_MATUNDER] & (1U << MAT_CLOUD))
        p[P_Y] += 2;
    if ((p[P_STATUS] == STATUS_IDLE || p[P_STATUS] == STATUS_WALK) &&
        !(p[P_MATINSIDE] & ~safe) && (p[P_MATUNDER] & stable) && p[P_SAFE]) {
        p[P_XSAFE] = p[P_X];
        p[P_YSAFE] = p[P_Y];
        action->game[67] = action->music;
        action->game[68] = action->audio ? (int)action->audio->music_tick : 0;
    }
    return 1;
}

static void movement_event(void *context, enum diz_player_event event, int data[2])
{
    struct game *game = context;
    int power = 0;
    static const char *handlers[] = {"HandlerCollision", "HandlerFall", "HandlerJump",
                                     "HandlerPlayerUpdate"};
    unsigned int index = event - DIZ_PLAYER_COLLISION;

    if (index < sizeof(handlers) / sizeof(handlers[0])) {
        game->action.handler_data[0] = data[0];
        game->action.handler_data[1] = data[1];
        if (event == DIZ_PLAYER_UPDATE && underground_dry_update(game))
            return;
        if (diz_action_event(&game->action, handlers[index])) {
            data[0] = game->action.handler_data[0];
            data[1] = game->action.handler_data[1];
            return;
        }
    }
    if (event != DIZ_PLAYER_JUMP)
        return;
    if (data[0] == -1 && game->player.data[P_STUNLEVEL] < 20)
        power = game->settings.jump;
    else if (data[0] == game->settings.fixed_material)
        power = game->settings.fixed_power;
    else if (data[0] == game->settings.progressive_material) {
        power = game->player.data[P_POW] / 2;
        if (game->world.keys & DIZ_PLAYER_JUMP_KEY)
            power += game->settings.jump;
        if (power > game->settings.progressive_power)
            power = game->settings.progressive_power;
    }
    game->player.data[P_STUNLEVEL] = 0;
    data[1] = power > 2 ? power : 0;
}

static int larger(int a, int b) { return a > b ? a : b; }
static int smaller(int a, int b) { return a < b ? a : b; }

static int object_near_room(const struct game *game, const long *data)
{
    long x = data[BRUSH_X] - game->world.room_origin_x;
    long y = data[BRUSH_Y] - game->world.room_origin_y;

    return x < game->width + BORDER && y < game->height + BORDER &&
           x + data[BRUSH_W] > -BORDER && y + data[BRUSH_H] > -BORDER;
}

static void index_room_objects(struct game *game)
{
    size_t i;

    if (!game->room_objects)
        return;
    game->room_object_count = 0;
    for (i = 0; i < game->map.object_count; ++i)
        if (object_near_room(game, game->map.objects[i].data))
            game->room_objects[game->room_object_count++] = i;
    game->room_object_revision = game->action.object_bounds_revision;
}

static void gather_objects(struct game *game, int animate)
{
    size_t i, index, count;
    long *data;

    if (game->room_object_revision != game->action.object_bounds_revision)
        index_room_objects(game);
    count = game->room_objects ? game->room_object_count : game->map.object_count;
    game->world.collider_count = 0;
    for (i = 0; i < count; ++i) {
        index = game->room_objects ? game->room_objects[i] : i;
        data = game->map.objects[index].data;
        if (!game->room_objects && !object_near_room(game, data))
            continue;
        if (data[BRUSH_COLLIDER])
            game->colliders[game->world.collider_count++] = index;
        if (animate && !data[BRUSH_DISABLE] && data[BRUSH_ANIM] &&
            (!data[BRUSH_DELAY] || (long)game->world.frame % data[BRUSH_DELAY] == 0))
            data[BRUSH_FRAME] = ((unsigned long)data[BRUSH_FRAME] + 1) & 0x7fffffffUL;
    }
}

static void configure_room_phases(struct game *game)
{
    unsigned int delay;
    unsigned int count = diz_room_phases(&game->brush_view, game->room_overlays,
                                         game->room_overlay_count, &delay);

    if ((unsigned long)game->width * game->height * count <= MAX_PHASE_BYTES) {
        game->phase_count = count;
        game->phase_delay = delay;
    }
}

static void change_room(struct game *game, int rx, int ry)
{
    clear_room_phases(game);
    game->menu_visible = 0;
    game->packed_hud_visible = 0;
    game->screen_matches = 0;
    game->room_frame_valid = 0;
    game->room_events_valid = 0;
    game->room_x = rx;
    game->room_y = ry;
    game->world.room_origin_x = rx * game->width;
    game->world.room_origin_y = ry * game->height;
    game->room_overlay_count = 0;
    game->brush_view.x = game->world.room_origin_x;
    game->brush_view.y = game->world.room_origin_y;
    if (game->action.brushes_changed ||
        !diz_cache_room(&game->cache, &game->map, rx, ry, game->background, game->material,
                        game->room_overlays, &game->room_overlay_count))
        diz_paint_room(&game->brush_view, &game->map, rx, ry, game->background,
                       game->material, game->room_overlays, &game->room_overlay_count);

    configure_room_phases(game);
    index_room_objects(game);
    gather_objects(game, 0);
}

static unsigned int brush_elapsed(const struct diz_brush *brush, unsigned int frame)
{
    if (brush->data[BRUSH_ANIM] != 2)
        return 0;
    if (brush->data[BRUSH_DELAY] > 0)
        frame /= brush->data[BRUSH_DELAY];
    return frame;
}

static void paint_overlays(struct game *game, unsigned char *pixels)
{
    size_t i;

    for (i = 0; i < game->room_overlay_count; ++i) {
        const struct diz_brush *brush = game->room_overlays[i];
        diz_paint_brush(&game->brush_view, brush, pixels, 0,
                        brush_elapsed(brush, game->world.frame));
    }
}

static const unsigned char *room_phase(struct game *game)
{
    unsigned int phase;
    unsigned char *pixels;
    const struct diz_rect *clip;
    size_t size;

    if (!game->phase_count || game->action.refresh)
        return NULL;
    phase = (game->world.frame / game->phase_delay) % game->phase_count;
    if (!game->phase_pixels[phase]) {
        if (!game->action.brushes_changed &&
            diz_cache_phase(&game->cache, &game->map, game->room_x, game->room_y,
                            game->phase_count, game->phase_delay, phase,
                            &game->phase_pixels[phase], &game->phase_packed[phase]))
            return game->phase_pixels[phase];
        size = game->width * game->height;
        pixels = malloc(size);
        if (!pixels) {
            clear_room_phases(game);
            return NULL;
        }
        memcpy(pixels, game->background, size);
        clip = game->brush_view.clip;
        game->brush_view.clip = NULL;
        paint_overlays(game, pixels);
        game->brush_view.clip = clip;
        game->phase_pixels[phase] = pixels;
    }
    return game->phase_pixels[phase];
}

static void draw_background(struct game *game, const struct diz_rect *damage)
{
    const unsigned char *phase = room_phase(game);
    const unsigned char *source = phase ? phase : game->background;
    int y, width = damage->right - damage->left;

    if (width == game->width) {
        int offset = damage->top * width;
        memcpy(game->frame + offset, source + offset, width * (damage->bottom - damage->top));
    } else {
        for (y = damage->top; y < damage->bottom; ++y) {
            int offset = y * game->width + damage->left;
            memcpy(game->frame + offset, source + offset, width);
        }
    }
    if (!phase)
        paint_overlays(game, game->frame);
}

static void prepare_player(struct game *game, struct drawn_player *player)
{
    struct diz_tile *tile;
    int layer = game->player.data[P_LAYER];

    memset(player, 0, sizeof(*player));
    if (layer < 0 || layer >= LAYERS || game->player.data[P_DISABLE])
        return;
    tile = find_tile(game, game->player.data[P_TILE]);
    if (tile &&
        diz_player_sprite(&game->player, &game->map, 0, 0, tile->width / tile->frames,
                          tile->height, tile->frames, &player->sprite)) {
        player->tile = tile;
        player->layer = layer;
    }
}

static void draw_player(struct game *game, const struct drawn_player *player,
                        const struct diz_rect *damage)
{
    const struct diz_player_sprite *sprite = &player->sprite;
    const struct diz_tile *tile = player->tile;
    int x, y, tx, ty, left, top, right, bottom;
    unsigned char pixel;

    left = larger(damage->left, sprite->x);
    top = larger(damage->top, sprite->y);
    right = smaller(damage->right, sprite->x + sprite->width);
    bottom = smaller(damage->bottom, sprite->y + sprite->height);
    for (y = top; y < bottom; ++y) {
        ty = y - sprite->y;
        if (sprite->flip & 2)
            ty = sprite->height - 1 - ty;
        for (x = left; x < right; ++x) {
            tx = x - sprite->x;
            if (sprite->flip & 1)
                tx = sprite->width - 1 - tx;
            pixel = tile->pixels[ty * tile->width + sprite->source_x + tx];
            if (pixel != DIZ_TILE_TRANSPARENT)
                game->frame[y * game->width + x] = pixel;
        }
    }
}

static void add_damage(const struct game *game, struct diz_rect *rect,
                       int x, int y, int width, int height)
{
    int right = smaller(game->width, x + width);
    int bottom = smaller(game->height, y + height);

    x = larger(0, x);
    y = larger(0, y);
    if (x >= right || y >= bottom)
        return;
    rect->left = smaller(rect->left, x);
    rect->top = smaller(rect->top, y);
    rect->right = larger(rect->right, right);
    rect->bottom = larger(rect->bottom, bottom);
}

static void mark_hud(struct game *game, int x, int y, int width, int height)
{
    if (game->track_hud && y + height > DIZ_HUD_VIEW_Y)
        add_damage(game, &game->hud_damage, x - DIZ_HUD_VIEW_X, y - DIZ_HUD_VIEW_Y,
                   width, height);
}

static void hud_tint(unsigned char *table, unsigned long color)
{
    memcpy(table, diz_tint(color), DIZ_TILE_TRANSPARENT);
}

/* Original QL mode 8 uses four pixels per word, with green in the high byte. */
static void hud_tile(void *context, const int args[11], unsigned long color)
{
    struct game *game = context;
    struct diz_tile *tile = find_tile(game, args[0]);
    int x = args[1], y = args[2], w = args[3], h = args[4];
    int sx = args[5], sy = args[6], sw = args[7], sh = args[8];
    int dx, dy, tx, ty, tile_width, source_left;
    int left, right, top, bottom, column, row, mx;
    int flip = args[9], frame = args[10];
    unsigned char pixel, tint[DIZ_TILE_TRANSPARENT];
    int tinted = (color & 0xffffffUL) != 0xffffffUL;

    if (!tile || w <= 0 || h <= 0 || sw <= 0 || sh <= 0 || sx < 0 || sy < 0)
        return;
    tile_width = tile->width / tile->frames;
    if (sx >= tile_width || sy >= tile->height)
        return;
    source_left = sx;
    sx += (frame < 0 ? 0 : frame % tile->frames) * tile_width;
    if (tinted)
        hud_tint(tint, color);
    left = larger(0, x);
    right = smaller(SCREEN_WIDTH, x + w);
    top = larger(0, y);
    bottom = smaller(HUD_HEIGHT, y + h);
    if (left >= right || top >= bottom)
        return;
    mark_hud(game, left, top, right - left, bottom - top);
    if (!tinted && !flip && right - x <= sw && bottom - y <= sh &&
        source_left + right - x <= tile_width && sy + bottom - y <= tile->height) {
        diz_blit_transparent(game->hud + top * SCREEN_WIDTH + left,
                             tile->pixels + (sy + top - y) * tile->width + sx + left - x,
                             right - left, bottom - top, SCREEN_WIDTH, tile->width);
        return;
    }
    column = (left - x) % sw;
    row = (top - y) % sh;
    for (dy = top; dy < bottom; ++dy) {
        const unsigned char *source;
        unsigned char *dest;
        ty = row;
        if (++row == sh)
            row = 0;
        if (flip & 2)
            ty = sh - 1 - ty;
        if (sy + ty >= tile->height)
            continue;
        source = tile->pixels + (sy + ty) * tile->width + sx;
        dest = game->hud + dy * SCREEN_WIDTH + left;
        mx = column;
        for (dx = left; dx < right; ++dx, ++dest) {
            tx = mx;
            if (++mx == sw)
                mx = 0;
            if (flip & 1)
                tx = sw - 1 - tx;
            if (source_left + tx >= tile_width)
                continue;
            pixel = source[tx];
            if (pixel != DIZ_TILE_TRANSPARENT)
                *dest = tinted ? tint[pixel] : pixel;
        }
    }
}

struct hud_escape {
    int kind;
    long value[3];
};

static const char *hud_escape(const char *text, const char *limit, struct hud_escape *command)
{
    const char *end;
    char *cursor;
    int i;
    if (*text != '{' || limit - text < 5 || text[2] != ':')
        return NULL;
    end = memchr(text + 3, '}', limit - text - 3);
    if (!end)
        return NULL;
    command->kind = tolower((unsigned char)text[1]);
    switch (command->kind) {
    case 'a':
        command->value[0] = text[3] == 'l' ? -1 : text[3] == 'r' ? 1 : 0;
        break;
    case 'f':
        command->value[0] = text[3] == '1';
        break;
    case 'c':
        command->value[0] = strtoul(text + 3, &cursor, 16);
        if (cursor == text + 3 || cursor != end)
            return NULL;
        break;
    case 't':
        text += 3;
        for (i = 0; i < 3; ++i) {
            command->value[i] = strtol(text, &cursor, 10);
            if (cursor == text || cursor > end || command->value[i] < -4096 ||
                command->value[i] > 4096)
                return NULL;
            text = cursor;
        }
        if (cursor != end)
            return NULL;
        break;
    default:
        return NULL;
    }
    return end + 1;
}

static int hud_line_width(const struct diz_font *font, const char *text, const char *end,
                          int *align)
{
    int width = 0, count = 0;
    while (text < end) {
        struct hud_escape command;
        const char *next = hud_escape(text, end, &command);
        if (next) {
            if (align && command.kind == 'a')
                *align = command.value[0];
            text = next;
        } else {
            width += font->glyph[(unsigned char)*text++].width + font->spacing_x;
            ++count;
        }
    }
    return count ? width - font->spacing_x : 0;
}

static void hud_measure(void *context, const char *text, int *width, int *height)
{
    const struct game *game = context;
    const char *end;
    int line;
    *width = *height = 0;
    if (!text || !*text)
        return;
    do {
        end = strchr(text, '\n');
        line = hud_line_width(&game->font, text, end ? end : text + strlen(text), NULL);
        if (line > *width)
            *width = line;
        *height += game->font.height + (end ? game->font.spacing_y : 0);
        text = end ? end + 1 : NULL;
    } while (text);
}

static void hud_glyph(struct game *game, const struct diz_tile *tile, unsigned char ch, int x,
                      int y, const unsigned char *tint)
{
    const struct diz_glyph *glyph = &game->font.glyph[ch];
    int dx, dy;
    if (ch == ' ' || glyph->x + glyph->width > tile->width ||
        glyph->y + game->font.height > tile->height)
        return;
    mark_hud(game, x, y, glyph->width, game->font.height);
    for (dy = larger(0, y); dy < smaller(HUD_HEIGHT, y + game->font.height); ++dy) {
        const unsigned char *row = tile->pixels + (glyph->y + dy - y) * tile->width;
        for (dx = larger(0, x); dx < smaller(SCREEN_WIDTH, x + glyph->width); ++dx) {
            unsigned char pixel = row[glyph->x + dx - x];
            if (pixel != DIZ_TILE_TRANSPARENT)
                game->hud[dy * SCREEN_WIDTH + dx] = tint[pixel];
        }
    }
}

static void hud_inline_tile(struct game *game, const struct hud_escape *command, int x, int y,
                            unsigned long color)
{
    struct diz_tile *tile = find_tile(game, command->value[0]);
    int args[11] = {0};
    if (!tile)
        return;
    args[0] = tile->id;
    args[1] = x + command->value[1];
    args[2] = y + command->value[2];
    args[3] = args[7] = tile->width / tile->frames;
    args[4] = args[8] = tile->height;
    hud_tile(game, args, color);
}

static void paint_hud_text(void *context, const int args[6], const char *text,
                           unsigned long color, int top, int bottom)
{
    static const unsigned long focus_colors[] = {0xffc80000UL, 0xffc800c8UL, 0xff00c800UL,
                                                 0xff00c8c8UL, 0xffc8c800UL, 0xff00c8c8UL,
                                                 0xff00c800UL, 0xffc800c8UL};
    struct game *game = context;
    struct diz_tile *tile;
    unsigned char tint[DIZ_TILE_TRANSPARENT];
    int x, y = args[2], align = args[5], focus = 0, width;
    unsigned long highlight = focus_colors[game->hud_tick & 7U];
    const char *end;

    if (!text || !game->font.height || !(tile = find_tile(game, args[0])))
        return;
    hud_tint(tint, color);
    while (*text && y < HUD_HEIGHT) {
        end = strchr(text, '\n');
        if (!end)
            end = text + strlen(text);
        width = hud_line_width(&game->font, text, end, &align);
        x = args[1];
        if (align == 0)
            x += (args[3] - width) / 2;
        if (align > 0)
            x += args[3] - width;
        while (text < end) {
            struct hud_escape command;
            const char *next = hud_escape(text, end, &command);
            if (!next) {
                unsigned char ch = *text++;
                if (y >= top && y < bottom)
                    hud_glyph(game, tile, ch, x, y, tint);
                x += game->font.glyph[ch].width + game->font.spacing_x;
            } else {
                if (command.kind == 'f')
                    focus = command.value[0] != 0;
                if (command.kind == 'c')
                    color = 0xff000000UL | command.value[0];
                if (command.kind == 'f' || command.kind == 'c')
                    hud_tint(tint, focus ? highlight : color);
                if (command.kind == 't' && y >= top && y < bottom)
                    hud_inline_tile(game, &command, x, y, focus ? highlight : color);
                text = next;
            }
        }
        if (*text == '\n')
            ++text;
        y += game->font.height + game->font.spacing_y;
    }
}

static void hud_text(void *context, const int args[6], const char *text, unsigned long color)
{
    paint_hud_text(context, args, text, color, INT_MIN, HUD_HEIGHT);
}

void diz_pack_screen_row(volatile unsigned short *dest, const unsigned char *pixels,
                         const unsigned short *colors, int word_count);

void diz_update_screen_row(volatile unsigned short *dest, const unsigned char *pixels,
                           const unsigned short *colors, int word_count, unsigned char *previous);

void diz_blit_phase_row(volatile unsigned short *dest, const unsigned char *scene,
                        const unsigned char *background, const unsigned short *packed,
                        const unsigned short *colors, const struct packed_hud_word *overlay,
                        int count);

static unsigned short palette[2][4][256];
static struct packed_hud_word transparent_hud[SCREEN_WIDTH / 4];

static void init_palette(void)
{
    static int ready;
    int x, y, pixel;

    if (ready)
        return;
    for (y = 0; y < 2; ++y)
        for (x = 0; x < 4; ++x)
            for (pixel = 0; pixel < 256; ++pixel)
                palette[y][x][pixel] = diz_mode8_word(pixel, y, x);
    for (x = 0; x < SCREEN_WIDTH / 4; ++x)
        transparent_hud[x].keep = 0xffff;
    ready = 1;
}

static void present(const unsigned char *frame, int width, int height, int origin_y,
                    unsigned char *previous, const struct game *hud_game)
{
    volatile unsigned short *screen = (volatile unsigned short *)0x20000;
    int origin_x = ((SCREEN_WIDTH - width) / 2) & ~3;
    int y, i, packed_width = width & ~3;
    unsigned short word;
    unsigned char pixel;
    const unsigned char *row;
    int skip_left, skip_right, room_y;
    int view_x = 0, view_y = 0;
    const unsigned char *phase_pixels = NULL;
    const unsigned short *phase_words = NULL;

    if (!previous && hud_game && hud_game->room_frame_valid &&
        hud_game->phase_count && !(hud_game->width & 3)) {
        unsigned int phase =
            (hud_game->world.frame / hud_game->phase_delay) % hud_game->phase_count;
        if (frame == hud_game->hud) {
            view_x = DIZ_HUD_VIEW_X;
            view_y = DIZ_HUD_VIEW_Y;
        }
        phase_pixels = hud_game->phase_pixels[phase];
        phase_words = hud_game->phase_packed[phase];
    }
    init_palette();
    screen += origin_y * 64 + origin_x / 4;
    for (y = 0; y < height; ++y) {
        unsigned short (*colors)[256] = palette[y & 1];
        if (previous) {
            skip_left = skip_right = 0;
            room_y = y - DIZ_HUD_VIEW_Y;
            if (hud_game && room_y >= 0 && room_y < hud_game->height) {
                const struct diz_rect *damage = &hud_game->frame_damage;
                skip_left = DIZ_HUD_VIEW_X;
                skip_right = DIZ_HUD_VIEW_X + hud_game->width;
                if (room_y >= damage->top && room_y < damage->bottom) {
                    if (damage->left >= hud_game->width - damage->right)
                        skip_right = DIZ_HUD_VIEW_X + damage->left;
                    else
                        skip_left = DIZ_HUD_VIEW_X + damage->right;
                }
                skip_left = (skip_left + 3) & ~3;
                skip_right &= ~3;
            }
            if (skip_right - skip_left >= 32) {
                if (skip_left)
                    diz_update_screen_row(screen, frame, colors[0], skip_left / 4, previous);
                if (skip_right < packed_width)
                    diz_update_screen_row(screen + skip_right / 4, frame + skip_right, colors[0],
                                          (packed_width - skip_right) / 4, previous + skip_right);
            } else {
                diz_update_screen_row(screen, frame, colors[0], packed_width / 4, previous);
            }
            previous += width;
        } else if (phase_words && y >= view_y && y < view_y + hud_game->height) {
            int room_width = hud_game->width;
            int offset = (y - view_y) * room_width;

            if (view_x)
                diz_pack_screen_row(screen, frame, colors[0], view_x / 4);
            diz_blit_phase_row(screen + view_x / 4, frame + view_x,
                               phase_pixels + offset, phase_words + offset / 4,
                               colors[0], transparent_hud, room_width / 4);
            skip_right = view_x + room_width;
            if (skip_right < packed_width)
                diz_pack_screen_row(screen + skip_right / 4, frame + skip_right,
                                    colors[0], (packed_width - skip_right) / 4);
        } else if (packed_width) {
            diz_pack_screen_row(screen, frame, colors[0], packed_width / 4);
        }
        if (packed_width < width) {
            row = frame + packed_width;
            word = 0;
            for (i = 0; i < 4; ++i) {
                pixel = packed_width + i < width ? row[i] : 0;
                word |= colors[i][pixel];
            }
            screen[packed_width / 4] = word;
        }
        frame += width;
        screen += 64;
    }
}

static void draw_cover(struct game *game)
{
    struct diz_tile *tile = find_tile(game, 1);
    int x, y;
    memset(game->frame, 0, game->width * game->height);
    if (!tile)
        return;
    for (y = 0; y < game->height; ++y) {
        const unsigned char *row =
            tile->pixels + (y * tile->height / game->height) * tile->width;
        for (x = 0; x < game->width; ++x) {
            unsigned char pixel = row[x * tile->width / game->width];
            if (pixel != DIZ_TILE_TRANSPARENT)
                game->frame[y * game->width + x] = pixel;
        }
    }
}

static void present_game(struct game *game, const unsigned char *pixels,
                         int width, int height, int y)
{
    unsigned char *previous = game->screen_pixels;

    /* The 68000 needs even alignment for the longword comparisons. */
    if (!previous || (width & 3)) {
        present(pixels, width, height, y, NULL, game);
        return;
    }
    if (game->screen_matches) {
        present(pixels, width, height, y, previous, pixels == game->hud ? game : NULL);
    } else {
        present(pixels, width, height, y, NULL, game);
        memcpy(previous, pixels, width * height);
        game->screen_matches = 1;
    }
}

static void add_room_damage(struct game *game, int x, int y, int width, int height)
{
    struct diz_rect next;
    int i;

    next.right = smaller(game->width, x + width);
    next.bottom = smaller(game->height, y + height);
    next.left = larger(0, x);
    next.top = larger(0, y);
    if (next.left >= next.right || next.top >= next.bottom)
        return;
    add_damage(game, &game->frame_damage, x, y, width, height);
    if (game->damage_merged)
        return;
    i = 0;
    while (i < game->damage_count) {
        const struct diz_rect *rect = &game->damage_regions[i];

        if (next.right < rect->left || next.left > rect->right ||
            next.bottom < rect->top || next.top > rect->bottom) {
            ++i;
            continue;
        }
        next.left = smaller(next.left, rect->left);
        next.top = smaller(next.top, rect->top);
        next.right = larger(next.right, rect->right);
        next.bottom = larger(next.bottom, rect->bottom);
        game->damage_regions[i] = game->damage_regions[--game->damage_count];
        i = 0;
    }
    if (game->damage_count == MAX_DAMAGE_REGIONS) {
        game->damage_merged = 1;
        return;
    }
    game->damage_regions[game->damage_count++] = next;
}

static void damage_brush(struct game *game, const long *data)
{
    add_room_damage(game, data[BRUSH_X] - game->world.room_origin_x,
                    data[BRUSH_Y] - game->world.room_origin_y, data[BRUSH_W], data[BRUSH_H]);
}

/* Cache the changed Mode 8 word ranges per phase pair. Compare the final
   scenery so pixels hidden behind a foreground brush add no damage. */
static void build_phase_damage(struct game *game, struct phase_damage *damage,
                               const unsigned char *old, const unsigned char *next)
{
    struct diz_rect rect, *dest;
    size_t i;
    int x, y, left, top, right, bottom, column;
    const unsigned char *a, *b;

    for (i = 0; i < game->room_overlay_count; ++i) {
        const long *data = game->room_overlays[i]->data;
        if (!diz_animated_brush_frames(&game->brush_view, game->room_overlays[i]))
            continue;
        x = data[BRUSH_X] - game->world.room_origin_x;
        y = data[BRUSH_Y] - game->world.room_origin_y;
        left = larger(0, x);
        top = larger(0, y);
        right = smaller(game->width, x + data[BRUSH_W]);
        bottom = smaller(game->height, y + data[BRUSH_H]);
        if (left >= right || top >= bottom)
            continue;
        rect.left = right;
        rect.top = bottom;
        rect.right = left;
        rect.bottom = top;
        a = old + top * game->width + left;
        b = next + top * game->width + left;
        for (y = top; y < bottom; ++y) {
            if (memcmp(a, b, right - left)) {
                column = 0;
                while (a[column] == b[column])
                    ++column;
                rect.left = smaller(rect.left, left + column);
                column = right - left - 1;
                while (a[column] == b[column])
                    --column;
                rect.right = larger(rect.right, left + column + 1);
                rect.top = smaller(rect.top, y);
                rect.bottom = y + 1;
            }
            a += game->width;
            b += game->width;
        }
        if (rect.left >= rect.right)
            continue;
        if (!(game->width & 3)) {
            rect.left &= ~3;
            rect.right = (rect.right + 3) & ~3;
        }
        if (damage->count < MAX_DAMAGE_REGIONS) {
            damage->rects[damage->count++] = rect;
        } else {
            dest = &damage->rects[MAX_DAMAGE_REGIONS - 1];
            dest->left = smaller(dest->left, rect.left);
            dest->top = smaller(dest->top, rect.top);
            dest->right = larger(dest->right, rect.right);
            dest->bottom = larger(dest->bottom, rect.bottom);
        }
    }
    damage->valid = 1;
}

static void damage_room_animation(struct game *game)
{
    unsigned int before, after;
    struct phase_damage *damage;
    const struct diz_rect *rect;
    size_t i;

    if (game->phase_count) {
        before = (game->drawn_frame / game->phase_delay) % game->phase_count;
        after = (game->world.frame / game->phase_delay) % game->phase_count;
        if (before == after)
            return;
        if (game->phase_pixels[before] && game->phase_pixels[after]) {
            damage = &game->phase_damage[smaller(before, after)][larger(before, after)];
            if (!damage->valid)
                build_phase_damage(game, damage, game->phase_pixels[before],
                                   game->phase_pixels[after]);
            for (i = 0; i < (size_t)damage->count; ++i) {
                rect = &damage->rects[i];
                add_room_damage(game, rect->left, rect->top, rect->right - rect->left,
                                rect->bottom - rect->top);
            }
            return;
        }
    }
    for (i = 0; i < game->room_overlay_count; ++i) {
        const struct diz_brush *brush = game->room_overlays[i];

        unsigned int after = brush_elapsed(brush, game->world.frame);
        unsigned int before = brush_elapsed(brush, game->drawn_frame);

        if (after != before) {
            unsigned int frames = diz_animated_brush_frames(&game->brush_view, brush);
            if (frames && before % frames != after % frames)
                damage_brush(game, brush->data);
        }
    }
}

/* Animation counters keep advancing after a one-shot tile reaches its
   last frame. Compare the actual source frames before damaging the object. */
static int object_picture_changed(struct game *game, const long *old, const long *next)
{
    struct diz_tile *tile;

    if (memcmp(old, next, BRUSH_FRAME * sizeof(*old)) ||
        memcmp(old + BRUSH_MAP, next + BRUSH_MAP,
               (BRUSH_SCALE - BRUSH_MAP + 1) * sizeof(*old)))
        return 1;
    if (old[BRUSH_FRAME] == next[BRUSH_FRAME] && old[BRUSH_TYPE] == next[BRUSH_TYPE] &&
        old[BRUSH_ANIM] == next[BRUSH_ANIM])
        return 0;
    tile = find_tile(game, next[BRUSH_TILE]);
    return tile && diz_brush_frame(old, 0, tile->frames) != diz_brush_frame(next, 0, tile->frames);
}

static void gather_draw_objects(struct game *game, size_t heads[LAYERS], int full)
{
    size_t i, index, count;
    int layer;
    const size_t *room_objects = game->room_objects;

    if (game->room_object_revision != game->action.object_bounds_revision)
        index_room_objects(game);
    /* An object that left the room still needs its old pixels erased. */
    if (!full && game->draw_object_revision != game->action.object_bounds_revision)
        room_objects = NULL;
    game->draw_object_revision = game->action.object_bounds_revision;
    count = room_objects ? game->room_object_count : game->map.object_count;
    for (layer = 0; layer < LAYERS; ++layer)
        heads[layer] = game->map.object_count;
    /* Walk backwards while prepending to preserve the map's draw order. */
    for (i = count; i > 0; --i) {
        const long *data;
        struct drawn_object *previous;
        int x, y, visible;

        index = room_objects ? room_objects[i - 1] : i - 1;
        data = game->map.objects[index].data;
        previous = game->drawn_objects ? &game->drawn_objects[index] : NULL;
        x = data[BRUSH_X] - game->world.room_origin_x;
        y = data[BRUSH_Y] - game->world.room_origin_y;
        layer = data[BRUSH_LAYER];
        visible = layer >= 0 && layer < LAYERS && !data[BRUSH_DISABLE] && (data[BRUSH_DRAW] & 1) &&
                  x < game->width && y < game->height &&
                  x + data[BRUSH_W] > 0 && y + data[BRUSH_H] > 0;
        if (previous && (visible || previous->visible)) {
            if (full || visible != previous->visible ||
                memcmp(previous->fields, data, sizeof(previous->fields))) {
                if (!full && (visible != previous->visible ||
                              object_picture_changed(game, previous->fields, data))) {
                    if (previous->visible)
                        damage_brush(game, previous->fields);
                    if (visible)
                        damage_brush(game, data);
                }
                if (visible)
                    memcpy(previous->fields, data, sizeof(previous->fields));
                previous->visible = visible;
            }
        }
        if (visible) {
            game->draw_next[index] = heads[layer];
            heads[layer] = index;
        }
    }
}

static struct packed_hud_word *pack_player_mask(const struct diz_tile *tile,
                                               int width, unsigned int variant)
{
    static const unsigned short clear_bits[] = {0x7f3f, 0xdfcf, 0xf7f3, 0xfdfc};
    int align = variant & 3, words = (width + align + 3) / 4;
    int y, x, pixel, pos, first = variant / 16 * width;
    int step = variant & 8 ? -1 : 1;
    struct packed_hud_word *mask = malloc(words * tile->height * sizeof(*mask));
    struct packed_hud_word *row = mask;
    const unsigned char *source = tile->pixels;

    if (!mask)
        return NULL;
    if (step < 0)
        first += width - 1;
    init_palette();
    for (y = 0; y < tile->height; ++y) {
        unsigned short (*colors)[256] = palette[(y + (variant >> 2)) & 1];

        for (x = 0; x < words; ++x) {
            row[x].keep = 0xffff;
            row[x].overlay = 0;
        }
        pos = first;
        for (x = align; x < width + align; ++x, pos += step) {
            pixel = source[pos];
            if (pixel != DIZ_TILE_TRANSPARENT) {
                row[x / 4].keep &= clear_bits[x & 3];
                row[x / 4].overlay |= colors[x & 3][pixel];
            }
        }
        source += tile->width;
        row += words;
    }
    return mask;
}

static const struct packed_hud_word *packed_sprite(struct game *game, const struct diz_tile *tile,
                                                   int frame, int flip, int x, int y, int player)
{
    unsigned int variant = frame * 16 + (flip & 1) * 8 + (y & 1) * 4 + (x & 3);
    struct packed_sprite *cache = player ? game->player_sprites : game->sprites;
    unsigned int slots = player ? PLAYER_SPRITE_SLOTS : SPRITE_SLOTS;
    unsigned int *next = player ? &game->player_sprite_next : &game->sprite_next;
    unsigned int i;
    int width = tile->width / tile->frames;
    struct packed_sprite *entry;

    if (width > 32 || tile->height > 32 || tile->frames > 12)
        return NULL;
    for (i = 0; i < slots; ++i)
        if (cache[i].tile == tile && cache[i].variant == variant)
            return cache[i].words;

    entry = &cache[(*next)++ % slots];
    free(entry->words);
    entry->tile = tile;
    entry->variant = variant;
    if (player) {
        entry->words = pack_player_mask(tile, width, variant);
    } else {
        entry->words = diz_cache_sprite(&game->cache, tile - game->tiles, tile, variant);
    }
    return entry->words;
}

static int brush_overlaps_player(const struct game *game, const long *data)
{
    const struct diz_player_sprite *sprite = &game->next_player.sprite;
    int x = data[BRUSH_X] - game->world.room_origin_x;
    int y = data[BRUSH_Y] - game->world.room_origin_y;

    return x < sprite->x + sprite->width && x + data[BRUSH_W] > sprite->x &&
           y < sprite->y + sprite->height && y + data[BRUSH_H] > sprite->y;
}

static const struct packed_hud_word *select_packed_player(struct game *game)
{
    const struct drawn_player *player = &game->next_player;
    const struct diz_player_sprite *sprite = &player->sprite;
    size_t index;
    int layer;

    if (!game->allow_packed_sprites || !player->tile || (sprite->flip & ~1) ||
        sprite->x < 0 || sprite->y < 0 || sprite->x + sprite->width > game->width ||
        sprite->y + sprite->height > game->height)
        return NULL;
    for (layer = player->layer + 1; layer < LAYERS; ++layer)
        for (index = game->draw_heads[layer]; index < game->map.object_count;
             index = game->draw_next[index])
            if (brush_overlaps_player(game, game->map.objects[index].data))
                return NULL;
    return packed_sprite(game, player->tile, sprite->source_x / sprite->width,
                         sprite->flip, sprite->x, sprite->y, 1);
}

static void select_packed_object(struct game *game)
{
    int layer, x, y, frame, width;
    const struct diz_brush *brush;
    const struct diz_tile *tile;
    const long *d;
    size_t index;

    game->packed_object = NULL;
    game->packed_object_brush = NULL;
    if (!game->allow_packed_sprites)
        return;
    for (layer = LAYERS - 1; layer >= 0; --layer) {
        index = game->draw_heads[layer];
        if (index < game->map.object_count)
            break;
    }
    if (layer < 0)
        return;
    while (game->draw_next[index] < game->map.object_count)
        index = game->draw_next[index];
    brush = &game->map.objects[index];
    d = brush->data;
    if (game->next_player.tile && !game->packed_player &&
        game->next_player.layer >= layer && brush_overlaps_player(game, d))
        return;
    if (d[BRUSH_SHADER] == DIZ_BRUSH_OPAQUE ||
        (d[BRUSH_FLIP] & ~1) || (d[BRUSH_COLOR] & 0xffffffUL) != 0xffffffUL ||
        (d[BRUSH_SCALE] > 0 && d[BRUSH_SCALE] != 100) || d[BRUSH_MAP] || d[BRUSH_MAP + 1])
        return;
    x = d[BRUSH_X] - game->world.room_origin_x;
    y = d[BRUSH_Y] - game->world.room_origin_y;
    if (x < 0 || y < 0 || x + d[BRUSH_W] > game->width || y + d[BRUSH_H] > game->height)
        return;
    tile = find_tile(game, d[BRUSH_TILE]);
    if (!tile)
        return;
    width = tile->width / tile->frames;
    if (d[BRUSH_MAP + 2] != width || d[BRUSH_MAP + 3] != tile->height ||
        d[BRUSH_W] != width || d[BRUSH_H] != tile->height)
        return;
    frame = diz_brush_frame(d, 0, tile->frames);
    game->packed_object = packed_sprite(game, tile, frame, d[BRUSH_FLIP], x, y, 0);
    if (game->packed_object) {
        game->packed_object_brush = brush;
        game->packed_object_x = x;
        game->packed_object_y = y;
        game->packed_object_width = width;
        game->packed_object_height = tile->height;
    }
}

static void update_room_frame(struct game *game, int allow_packed_sprites)
{
    struct drawn_player *player = &game->next_player;
    struct diz_rect *damage = &game->frame_damage;
    size_t i;
    int layer, region;
    int was_packed = game->packed_player != NULL;
    const struct diz_brush *old_packed_object = game->packed_object_brush;
    int old_x = game->packed_object_x, old_y = game->packed_object_y;
    int old_width = game->packed_object_width, old_height = game->packed_object_height;
    int full = !game->room_frame_valid || game->action.refresh ||
               (game->map.object_count && !game->drawn_objects);

    damage->left = full ? 0 : game->width;
    damage->top = full ? 0 : game->height;
    damage->right = full ? game->width : 0;
    damage->bottom = full ? game->height : 0;
    game->damage_count = 0;
    game->damage_merged = full;
    gather_draw_objects(game, game->draw_heads, full);
    prepare_player(game, player);
    if (!full) {
        if (memcmp(player, &game->drawn_player, sizeof(*player))) {
            const struct diz_player_sprite *old = &game->drawn_player.sprite;
            if (game->drawn_player.tile)
                add_room_damage(game, old->x, old->y, old->width, old->height);
            if (player->tile)
                add_room_damage(game, player->sprite.x, player->sprite.y,
                               player->sprite.width, player->sprite.height);
        }
        damage_room_animation(game);
    }
    game->drawn_frame = game->world.frame;
    game->room_frame_valid = 1;
    if (!full && damage->left >= damage->right &&
        allow_packed_sprites == game->allow_packed_sprites)
        return;

    game->allow_packed_sprites = allow_packed_sprites;
    game->packed_player = select_packed_player(game);
    select_packed_object(game);
    if (!full) {
        if (old_packed_object != game->packed_object_brush) {
            if (old_packed_object)
                add_room_damage(game, old_x, old_y, old_width, old_height);
            if (game->packed_object_brush)
                add_room_damage(game, game->packed_object_x, game->packed_object_y,
                                game->packed_object_width, game->packed_object_height);
        }
        if (was_packed != (game->packed_player != NULL)) {
            if (game->drawn_player.tile)
                add_room_damage(game, game->drawn_player.sprite.x, game->drawn_player.sprite.y,
                                game->drawn_player.sprite.width, game->drawn_player.sprite.height);
            if (player->tile)
                add_room_damage(game, player->sprite.x, player->sprite.y,
                                player->sprite.width, player->sprite.height);
        }
    }
    game->drawn_player = *player;
    if (damage->left >= damage->right || damage->top >= damage->bottom)
        return;

    if (game->damage_merged) {
        game->damage_regions[0] = *damage;
        game->damage_count = 1;
    }
    for (region = 0; region < game->damage_count; ++region) {
        const struct diz_rect *clip = &game->damage_regions[region];

        game->brush_view.clip = full ? NULL : clip;
        draw_background(game, clip);
        for (layer = 0; layer < LAYERS; ++layer) {
            for (i = game->draw_heads[layer]; i < game->map.object_count; i = game->draw_next[i])
                if (&game->map.objects[i] != game->packed_object_brush)
                    diz_paint_brush(&game->brush_view, &game->map.objects[i], game->frame, 0, 0);
            if (player->tile && !game->packed_player && layer == player->layer)
                draw_player(game, player, clip);
        }
    }
    game->brush_view.clip = NULL;
}

static void restore_hud_region(struct game *game, unsigned char *view,
                               const struct diz_rect *rect)
{
    int y;

    if (rect->left >= rect->right)
        return;
    for (y = rect->top; y < rect->bottom; ++y)
        memcpy(view + y * SCREEN_WIDTH + rect->left,
               game->frame + y * game->width + rect->left, rect->right - rect->left);
}

static void restore_hud(struct game *game)
{
    struct diz_rect *damage = &game->frame_damage;
    const struct diz_rect *old = &game->hud_damage;
    unsigned char *view = game->hud + DIZ_HUD_VIEW_Y * SCREEN_WIDTH + DIZ_HUD_VIEW_X;
    unsigned char *row = view - DIZ_HUD_VIEW_X;
    int y, region;
    int right_border = SCREEN_WIDTH - DIZ_HUD_VIEW_X - game->width;

    /* The HUD and game share a surface. Remove the previous HUD over the room. */
    add_damage(game, damage, old->left, old->top, old->right - old->left,
               old->bottom - old->top);
    for (region = 0; region < game->damage_count; ++region)
        restore_hud_region(game, view, &game->damage_regions[region]);
    restore_hud_region(game, view, old);

    memset(game->hud, 0, DIZ_HUD_VIEW_Y * SCREEN_WIDTH);
    if (DIZ_HUD_VIEW_X == 8 && right_border == 8) {
        for (y = 0; y < game->height; ++y, row += SCREEN_WIDTH) {
            unsigned long *words = (unsigned long *)row;
            words[0] = words[1] = 0;
            words[62] = words[63] = 0;
        }
    } else {
        for (y = 0; y < game->height; ++y, row += SCREEN_WIDTH) {
            memset(row, 0, DIZ_HUD_VIEW_X);
            memset(row + DIZ_HUD_VIEW_X + game->width, 0, right_border);
        }
    }
    memset(row, 0, (HUD_HEIGHT - DIZ_HUD_VIEW_Y - game->height) * SCREEN_WIDTH);

    game->hud_damage.left = game->width;
    game->hud_damage.top = game->height;
    game->hud_damage.right = 0;
    game->hud_damage.bottom = 0;
}

enum {
    TREASURE_FIRST_ITEM = 50, TREASURE_DROPPED = 53,
    TREASURE_SCROLLING = 54, TREASURE_SCROLL_POS = 55, TREASURE_SCROLL_FRAMES = 17
};

static const char *treasure_item_name(const struct game *game, int index)
{
    if (index == -1)
        return "NOTHING";
    if (index == -2)
        return "WELCOME TO DIZZY II";
    if (index == -3)
        return "YOU ARE CARRYING";
    if (index >= 0 && (size_t)index < game->map.object_count && game->map.object_names[index])
        return game->map.object_names[index];
    return "";
}

/* Only verified HUDs can use the packed renderer. */
static const char *packed_hud_state(struct game *game, int values[6], int dialog)
{
    struct diz_action *action = &game->action;
    const int *p = game->player.data;
    struct diz_room *room;

    if (game->hud_style == HUD_GENERIC || !action->hud_measure ||
        (!dialog && (action->panel || action->dialog_count)) ||
        diz_action_cover(action) || !action->game[240])
        return NULL;
    values[0] = p[P_COINS];
    values[1] = p[P_CREDITS];
    values[2] = p[P_LIFE];
    values[3] = values[4] = values[5] = 0;
    if (game->hud_style == HUD_UNDERGROUND) {
        if (action->game[73] || action->game[75] || p[66] < p[64] ||
            p[65] < 0 || p[65] != p[67])
            return NULL;
        if (!game->score_lookup_valid || game->score_id_revision != action->object_id_revision) {
            game->score_object = diz_map_find(game->map.objects, game->map.object_count, 1650);
            game->score_id_revision = action->object_id_revision;
            game->score_lookup_valid = 1;
        }
        if (!game->score_object || game->score_object->data[BRUSH_STATUS])
            return NULL;
        values[2] = 0; /* Underground's HUD does not show health. */
        values[3] = p[66];
        values[4] = p[65];
    } else if (game->hud_style == HUD_MAGICLAND &&
               (action->game[69] || action->game[71])) {
        return NULL;
    } else if (game->hud_style == HUD_TREASURE) {
        int i;
        if (action->game[238] || game->font.height > 8 ||
            (action->game[TREASURE_SCROLLING] &&
             (unsigned int)action->game[TREASURE_SCROLL_POS] >= TREASURE_SCROLL_FRAMES))
            return NULL;
        for (i = TREASURE_FIRST_ITEM; i <= TREASURE_DROPPED; ++i) {
            const char *item = treasure_item_name(game, action->game[i]);
            if (strpbrk(item, "{\n"))
                return NULL;
        }
        values[1] = p[65];
        values[2] = 0;
    }
    room = diz_map_room(&game->map, action->room_x, action->room_y);
    return room && room->name ? room->name : "";
}

static void treasure_backplate_text(void *context, const int args[6], const char *text,
                                    unsigned long color)
{
    /* HandlerDrawHud draws the three white labels before the menu artwork. */
    if (color != 0xffffffffUL)
        hud_text(context, args, text, color);
}

static int build_packed_hud(struct game *game)
{
    int x, y, j, ok;
    int scrolling = game->action.game[TREASURE_SCROLLING];

    if (!game->packed_hud)
        game->packed_hud = malloc(SCREEN_WIDTH / 4 * HUD_HEIGHT * sizeof(*game->packed_hud));
    if (!game->packed_hud) {
        game->hud_style = HUD_GENERIC;
        return 0;
    }
    memset(game->hud, DIZ_TILE_TRANSPARENT, SCREEN_WIDTH * HUD_HEIGHT);
    game->action.hud_tile = hud_tile;
    game->action.hud_text = hud_text;
    game->action.hud_context = game;
    if (game->hud_style == HUD_TREASURE) {
        game->action.game[TREASURE_SCROLLING] = 0;
        game->action.hud_text = treasure_backplate_text;
    }
    ok = diz_action_event(&game->action, "HandlerDrawHud");
    if (game->hud_style == HUD_TREASURE)
        game->action.game[TREASURE_SCROLLING] = scrolling;
    if (!ok) {
        game->action.hud_tile = NULL;
        game->action.hud_text = NULL;
        free(game->packed_hud);
        game->packed_hud = NULL;
        game->hud_style = HUD_GENERIC;
        game->room_frame_valid = 0;
        return 0;
    }
    game->action.hud_tile = NULL;
    game->action.hud_text = NULL;
    init_palette();
    for (y = 0; y < HUD_HEIGHT; ++y) {
        const unsigned char *rgb = game->hud + y * SCREEN_WIDTH;
        struct packed_hud_word *word = game->packed_hud + y * (SCREEN_WIDTH / 4);

        for (x = 0; x < SCREEN_WIDTH; x += 4, ++word) {
            word->keep = 0xffff;
            word->overlay = 0;
            for (j = 0; j < 4; ++j)
                if (rgb[x + j] != DIZ_TILE_TRANSPARENT) {
                    word->keep &= ~(0x80c0U >> (2 * j));
                    word->overlay |= palette[y & 1][j][rgb[x + j]];
                }
        }
    }
    return 1;
}

void diz_blit_masked_row(volatile unsigned short *dest, const unsigned short *scene,
                         const struct packed_hud_word *overlay, int count);

static void draw_treasure_inventory(struct game *game, int full)
{
    enum { TOP = 8, SLOTS = 4, LINE = 8, CENTER = SCREEN_WIDTH / 2, STRIDE = SCREEN_WIDTH / 4 };
    struct diz_action *action = &game->action;
    const int *items = action->game + TREASURE_FIRST_ITEM;
    int scrolling = action->game[TREASURE_SCROLLING];
    int pos = action->game[TREASURE_SCROLL_POS];
    int shift = scrolling ? 8 - pos / 2 : 0;
    int position = scrolling ? shift : -1;
    int args[6] = {4, 0, 0, 0, LINE, 0};
    const char *names[SLOTS];
    int widths[SLOTS];
    int i, y, words = 0, radius, first, count;

    if (full || position != game->treasure_shift ||
        action->object_name_revision != game->treasure_name_revision ||
        memcmp(items, game->treasure_inventory, sizeof(game->treasure_inventory))) {
        for (i = 0; i < SLOTS; ++i) {
            names[i] = treasure_item_name(game, items[i]);
            widths[i] = hud_line_width(&game->font, names[i],
                                       names[i] + strlen(names[i]), NULL);
            if (i != SLOTS - 1 || scrolling)
                words = larger(words, (widths[i] + 7) / 8);
        }
        words = smaller(words, STRIDE / 2);
        radius = full ? words : larger(words, game->treasure_words);
        first = STRIDE / 2 - radius;
        count = radius * 2;
        if (count) {
            /* Include the previous label width so shorter names erase old pixels. */
            for (y = TOP; y < DIZ_HUD_VIEW_Y; ++y)
                memset(game->hud + y * SCREEN_WIDTH + first * 4, 0, count * 4);
            for (i = 0; i < SLOTS; ++i) {
                if (i == SLOTS - 1 && !scrolling)
                    break;
                args[1] = CENTER - widths[i] / 2;
                args[2] = 16 + i * LINE + shift;
                if (i == SLOTS - 1)
                    args[2] = TOP + shift;
                args[3] = widths[i];
                hud_text(game, args, names[i], 0xffffffffUL);
            }
            for (y = TOP; y < DIZ_HUD_VIEW_Y; ++y) {
                int offset = y * STRIDE + first;
                /* Put the script's menu art, coins and score over the moving labels. */
                diz_pack_screen_row(game->packed_row, game->hud + offset * 4,
                                    palette[y & 1][0], count);
                diz_blit_masked_row((volatile unsigned short *)0x20400 + offset,
                                    game->packed_row, game->packed_hud + offset, count);
            }
        }
        game->treasure_words = words;
        game->treasure_shift = position;
        memcpy(game->treasure_inventory, items, sizeof(game->treasure_inventory));
        game->treasure_name_revision = action->object_name_revision;
    }
    if (scrolling) {
        /* The script counts both draws at each one-pixel step. */
        if (++pos == TREASURE_SCROLL_FRAMES) {
            action->game[TREASURE_SCROLLING] = 0;
            pos = 0;
        }
        action->game[TREASURE_SCROLL_POS] = pos;
    }
}

static const unsigned short *packed_room_phase(struct game *game, unsigned int phase)
{
    const unsigned char *source = game->phase_count ? game->phase_pixels[phase] :
                                  game->background;
    unsigned short *packed;
    int y;

    if (!source || (game->phase_pack_failed & (1U << phase)))
        return NULL;
    if (game->phase_packed[phase])
        return game->phase_packed[phase];
    packed = malloc(game->width * game->height / 2);
    if (!packed) {
        game->phase_pack_failed |= 1U << phase;
        return NULL;
    }
    for (y = 0; y < game->height; ++y) {
        diz_pack_screen_row(packed + y * (game->width / 4), source, palette[y & 1][0],
                            game->width / 4);
        source += game->width;
    }
    game->phase_packed[phase] = packed;
    return packed;
}

static void blend_sprite_row(unsigned short *row, const struct packed_hud_word *mask,
                             int x, int y, int width, int left, int right)
{
    int first = x & ~3, end = (x + width + 3) & ~3;
    int start = larger(first, left), stop = smaller(end, right);
    unsigned short *dest;

    if (start >= stop)
        return;
    dest = row + (start - left) / 4;
    mask += y * ((end - first) / 4) + (start - first) / 4;
    diz_blit_masked_row(dest, dest, mask, (stop - start) / 4);
}

static int region_has_rgb_sprites(const struct game *game, int left, int top,
                                  int right, int bottom)
{
    const struct diz_player_sprite *player = &game->next_player.sprite;
    int layer, x, y;
    size_t index;

    if (game->next_player.tile && !game->packed_player &&
        player->x < right && player->x + player->width > left &&
        player->y < bottom && player->y + player->height > top)
        return 1;
    for (layer = 0; layer < LAYERS; ++layer)
        for (index = game->draw_heads[layer]; index < game->map.object_count;
             index = game->draw_next[index]) {
            const struct diz_brush *brush = &game->map.objects[index];
            const long *data = brush->data;

            if (brush == game->packed_object_brush)
                continue;
            x = data[BRUSH_X] - game->world.room_origin_x;
            y = data[BRUSH_Y] - game->world.room_origin_y;
            if (x < right && x + data[BRUSH_W] > left && y < bottom && y + data[BRUSH_H] > top)
                return 1;
        }
    return 0;
}

static void present_packed_room(struct game *game, int left, int top, int right, int bottom)
{
    int y, packed_only = 0, words = (right - left) / 4;
    int column = (DIZ_HUD_VIEW_X + left) / 4;
    int row = DIZ_HUD_VIEW_Y + top;
    volatile unsigned short *video =
        (volatile unsigned short *)0x20400 + row * (SCREEN_WIDTH / 4) + column;
    const struct packed_hud_word *overlay =
        game->packed_hud + row * (SCREEN_WIDTH / 4) + column;
    const unsigned char *rgb = game->frame + top * game->width + left;
    const unsigned char *background = NULL;
    const unsigned short *packed = NULL;

    if (!game->action.refresh && (game->phase_count || !game->room_overlay_count)) {
        unsigned int phase = game->phase_count ?
            (game->world.frame / game->phase_delay) % game->phase_count : 0;
        const unsigned char *source = game->phase_count ? game->phase_pixels[phase] :
                                      game->background;

        packed_only = !region_has_rgb_sprites(game, left, top, right, bottom);
        if (source && (game->phase_packed[phase] || (right - left) * (bottom - top) >= 4096))
            packed = packed_room_phase(game, phase);
        if (packed) {
            packed += top * (game->width / 4) + left / 4;
            background = source + top * game->width + left;
        }
    }

    for (y = top; y < bottom; ++y) {
        const struct diz_player_sprite *sprite = &game->next_player.sprite;
        int player_row = game->packed_player && y >= sprite->y &&
                         y < sprite->y + sprite->height &&
                         left < sprite->x + sprite->width && right > sprite->x;
        int object_row = game->packed_object && y >= game->packed_object_y &&
                         y < game->packed_object_y + game->packed_object_height &&
                         left < game->packed_object_x + game->packed_object_width &&
                         right > game->packed_object_x;

        if (packed && !player_row && !object_row) {
            if (packed_only)
                diz_blit_masked_row(video, packed, overlay, words);
            else
                diz_blit_phase_row(video, rgb, background, packed, palette[y & 1][0], overlay, words);
        } else {
            if (packed && packed_only)
                memcpy(game->packed_row, packed, words * sizeof(*packed));
            else
                diz_pack_screen_row(game->packed_row, rgb, palette[y & 1][0], words);
            if (object_row)
                blend_sprite_row(game->packed_row, game->packed_object, game->packed_object_x,
                                 y - game->packed_object_y, game->packed_object_width, left, right);
            if (player_row)
                blend_sprite_row(game->packed_row, game->packed_player, sprite->x,
                                 y - sprite->y, sprite->width, left, right);
            diz_blit_masked_row(video, game->packed_row, overlay, words);
        }
        if (packed) {
            background += game->width;
            packed += game->width / 4;
        }
        rgb += game->width;
        video += SCREEN_WIDTH / 4;
        overlay += SCREEN_WIDTH / 4;
    }
}

static int draw_packed_hud(struct game *game, const char *name, const int values[6])
{
    int i;
    int full = !game->packed_hud_visible || !game->screen_matches;

    if (!game->packed_hud || memcmp(values, game->hud_values, sizeof(game->hud_values)) ||
        strcmp(name, game->hud_room_name)) {
        if (!build_packed_hud(game))
            return 0;
        memcpy(game->hud_values, values, sizeof(game->hud_values));
        strcpy(game->hud_room_name, name);
        full = 1;
    }
    if (full) {
        volatile unsigned short *video = (volatile unsigned short *)0x20400;
        int y;
        for (y = 0; y < HUD_HEIGHT; ++y) {
            const struct packed_hud_word *words = game->packed_hud + y * (SCREEN_WIDTH / 4);
            if (y < DIZ_HUD_VIEW_Y || y >= DIZ_HUD_VIEW_Y + game->height) {
                for (i = 0; i < SCREEN_WIDTH / 4; ++i)
                    video[i] = words[i].overlay;
            } else {
                for (i = 0; i < DIZ_HUD_VIEW_X / 4; ++i)
                    video[i] = words[i].overlay;
                for (i = (DIZ_HUD_VIEW_X + game->width) / 4; i < SCREEN_WIDTH / 4; ++i)
                    video[i] = words[i].overlay;
            }
            video += SCREEN_WIDTH / 4;
        }
        present_packed_room(game, 0, 0, game->width, game->height);
    } else {
        for (i = 0; i < game->damage_count; ++i) {
            const struct diz_rect *rect = &game->damage_regions[i];
            present_packed_room(game, rect->left & ~3, rect->top,
                                (rect->right + 3) & ~3, rect->bottom);
        }
    }
    if (game->hud_style == HUD_TREASURE)
        draw_treasure_inventory(game, full);
    game->screen_matches = 1;
    game->packed_hud_visible = 1;
    ++game->hud_tick;
    return 1;
}

static volatile unsigned short *menu_screen_row(int x, int y)
{
    return (volatile unsigned short *)0x20400 + (y * SCREEN_WIDTH + x) / 4;
}

static void restore_pause_menu(struct game *game)
{
    const struct diz_rect *rect = &game->menu_rect;
    const unsigned short *base = game->menu_backing;
    int y, x, words = (rect->right - rect->left) / 4;

    if (!game->menu_visible)
        return;
    for (y = rect->top; y < rect->bottom; ++y) {
        volatile unsigned short *row = menu_screen_row(rect->left, y);
        for (x = 0; x < words; ++x, ++base)
            if (row[x] != *base)
                row[x] = *base;
    }
    game->menu_visible = 0;
    game->menu_text[0] = 0;
    game->screen_matches = 1;
    add_damage(game, &game->hud_damage, rect->left - DIZ_HUD_VIEW_X,
               rect->top - DIZ_HUD_VIEW_Y, rect->right - rect->left,
               rect->bottom - rect->top);
}

static void paint_pause_border(struct game *game, int x, int y, int width, int height,
                               unsigned long color)
{
    int xs[3], ys[3], widths[3], heights[3], column, row;
    static int args[11] = {3};
    static const int source_x[] = {0, 16, 24}, source_y[] = {0, 16, 24};
    static const int source_w[] = {16, 8, 16}, source_h[] = {16, 8, 40};

    xs[0] = x - 16; xs[1] = x; xs[2] = x + width;
    ys[0] = y - 16; ys[1] = y; ys[2] = y + height;
    widths[0] = widths[2] = heights[0] = heights[2] = 16;
    widths[1] = width;
    heights[1] = height;
    for (row = 0; row < 3; ++row)
        for (column = 0; column < 3; ++column) {
            args[1] = xs[column];
            args[2] = ys[row];
            args[3] = widths[column];
            args[4] = heights[row];
            args[5] = source_x[column];
            args[6] = source_y[row];
            args[7] = source_w[column];
            args[8] = source_h[row];
            hud_tile(game, args, color);
        }
}

static int draw_pause_menu(struct game *game)
{
    enum { DLG_X = 1, DLG_Y, DLG_W, DLG_H, DLG_COLOR, DLG_FONT };
    const struct diz_action *action = &game->action;
    const struct diz_script_dialog *dialog = &action->dialogs[0];
    const int *fields = dialog->fields;
    int values[6], args[6], text_width, text_height;
    int x, y, width, height, left, top, right, bottom, stride, rows, row, col, p;
    int paint_top, paint_bottom;
    const char *name, *active, *focus, *focus_end, *scan;
    unsigned short *base;
    unsigned char *border;
    size_t pixels;

    if (game->hud_style != HUD_UNDERGROUND || !game->packed_hud_visible ||
        action->panel != DIZ_PANEL_SCRIPT || action->dialog_count != 1 ||
        action->active < 0 || action->refresh || !dialog->text ||
        !diz_action_paused(action) || action->game[9] != DIZ_HUD_VIEW_X ||
        action->game[10] != DIZ_HUD_VIEW_Y)
        return 0;
    active = gs_program_function_name(action->program, action->active);
    if (!active || strcmp(active, "OpenDialogGameMenu"))
        return 0;
    name = packed_hud_state(game, values, 1);
    if (!name || strcmp(name, game->hud_room_name) || memcmp(values, game->hud_values, sizeof(values)) ||
        strstr(dialog->text, "{t:") || strstr(dialog->text, "{T:"))
        return 0;

    x = fields[DLG_X] + DIZ_HUD_VIEW_X;
    y = fields[DLG_Y] + DIZ_HUD_VIEW_Y;
    width = fields[DLG_W];
    height = fields[DLG_H];
    left = (x - 16) & ~3;
    top = y - 16;
    right = (x + width + 19) & ~3;
    bottom = y + height + 16;
    if (left < DIZ_HUD_VIEW_X || top < DIZ_HUD_VIEW_Y ||
        right > DIZ_HUD_VIEW_X + game->width || bottom > DIZ_HUD_VIEW_Y + game->height ||
        width <= 0 || height <= 0)
        return 0;
    if (!game->menu_visible || left != game->menu_rect.left || top != game->menu_rect.top ||
        right != game->menu_rect.right || bottom != game->menu_rect.bottom) {
        hud_measure(game, dialog->text, &text_width, &text_height);
        if (text_width > width || text_height + 4 > height)
            return 0;
    }
    stride = right - left;
    rows = bottom - top;
    pixels = (size_t)stride * rows;
    if (pixels > game->menu_capacity) {
        restore_pause_menu(game);
        base = realloc(game->menu_backing, pixels + pixels / 2);
        if (!base)
            return 0;
        game->menu_backing = base;
        game->menu_capacity = pixels;
        game->menu_border_width = 0;
    }
    if (game->menu_visible &&
        (left != game->menu_rect.left || top != game->menu_rect.top ||
         right != game->menu_rect.right || bottom != game->menu_rect.bottom))
        restore_pause_menu(game);
    base = game->menu_backing;
    border = (unsigned char *)base + game->menu_capacity / 2;
    if (!game->menu_visible) {
        game->menu_rect.left = left;
        game->menu_rect.top = top;
        game->menu_rect.right = right;
        game->menu_rect.bottom = bottom;
        for (row = 0; row < rows; ++row) {
            volatile unsigned short *video = menu_screen_row(left, top + row);
            for (col = 0; col < stride / 4; ++col)
                *base++ = video[col];
        }
        game->menu_visible = 1;
    }
    paint_top = top;
    paint_bottom = bottom;
    if (game->menu_border_color != (unsigned long)fields[DLG_COLOR] ||
        game->menu_border_width != width || game->menu_border_height != height ||
        ((x - 16) & 3) != game->menu_border_x_offset) {
        for (row = top; row < bottom; ++row)
            memset(game->hud + row * SCREEN_WIDTH + left, DIZ_TILE_TRANSPARENT, stride);
        paint_pause_border(game, x, y, width, height, fields[DLG_COLOR]);
        for (row = 0; row < rows; ++row)
            memcpy(border + row * stride, game->hud + (top + row) * SCREEN_WIDTH + left, stride);
        game->menu_border_color = fields[DLG_COLOR];
        game->menu_border_width = width;
        game->menu_border_height = height;
        game->menu_border_x_offset = (x - 16) & 3;
    } else {
        /* An unchanged menu only needs its animated highlight repainted. */
        if (game->menu_font == fields[DLG_FONT] && !strcmp(game->menu_text, dialog->text)) {
            focus = strstr(dialog->text, "{f:1}");
            focus_end = focus ? strstr(focus + 5, "{f:0}") : NULL;
            if (focus_end && !strstr(focus_end + 5, "{f:1}")) {
                paint_top = y + 4;
                for (scan = dialog->text; scan < focus; ++scan)
                    if (*scan == '\n')
                        paint_top += game->font.height + game->font.spacing_y;
                paint_bottom = paint_top + game->font.height;
                for (scan = focus; scan < focus_end; ++scan)
                    if (*scan == '\n')
                        paint_bottom += game->font.height + game->font.spacing_y;
            }
        }
        for (row = paint_top; row < paint_bottom; ++row)
            memcpy(game->hud + row * SCREEN_WIDTH + left, border + (row - top) * stride, stride);
    }
    args[0] = fields[DLG_FONT];
    args[1] = x;
    args[2] = y + 4;
    args[3] = width;
    args[4] = height;
    args[5] = 0;
    paint_hud_text(game, args, dialog->text, fields[DLG_COLOR], paint_top, paint_bottom);
    game->menu_font = fields[DLG_FONT];
    if (strlen(dialog->text) < sizeof(game->menu_text))
        strcpy(game->menu_text, dialog->text);
    else
        game->menu_text[0] = 0;

    base = game->menu_backing + (paint_top - top) * (stride / 4);
    for (row = paint_top; row < paint_bottom; ++row) {
        volatile unsigned short *video = menu_screen_row(left, row);
        const unsigned char *rgb = game->hud + row * SCREEN_WIDTH + left;
        const struct packed_hud_word *hud = game->packed_hud + (row * SCREEN_WIDTH + left) / 4;
        for (col = 0; col < stride / 4; ++col, ++base, ++hud) {
            unsigned short word = *base;
            for (p = 0; p < 4; ++p, ++rgb)
                if (*rgb != DIZ_TILE_TRANSPARENT) {
                    unsigned short bits = (0x80c0U >> (2 * p)) & hud->keep;
                    word = (word & ~bits) | (palette[row & 1][p][*rgb] & bits);
                }
            if (video[col] != word)
                video[col] = word;
        }
    }
    ++game->hud_tick;
    return 1;
}

static void draw_frame(struct game *game)
{
    int values[6];
    const char *name;

    if (draw_pause_menu(game))
        return;
    restore_pause_menu(game);
    if (!game->hud && diz_action_cover(&game->action)) {
        game->room_frame_valid = 0;
        draw_cover(game);
        present_game(game, game->frame, game->width, game->height,
                     (SCREEN_HEIGHT - game->height) / 2);
        return;
    }
    name = game->hud ? packed_hud_state(game, values, 0) : NULL;
    if (name && strlen(name) >= sizeof(game->hud_room_name))
        name = NULL;
    update_room_frame(game, name && game->cache.native_sprites);
    if (game->hud) {
        if (name && draw_packed_hud(game, name, values))
            return;
        if (game->packed_player || game->packed_object) {
            game->room_frame_valid = 0;
            update_room_frame(game, 0);
        }
        if (game->packed_hud_visible || !game->room_frame_valid) {
            game->packed_hud_visible = 0;
            game->screen_matches = 0;
            game->damage_count = 1;
            game->damage_regions[0].left = game->damage_regions[0].top = 0;
            game->damage_regions[0].right = game->width;
            game->damage_regions[0].bottom = game->height;
        }
        restore_hud(game);
        game->track_hud = 1;
        game->action.hud_tile = hud_tile;
        game->action.hud_text = hud_text;
        game->action.hud_context = game;
        diz_action_event(&game->action, "HandlerDrawHud");
        add_damage(game, &game->frame_damage, game->hud_damage.left, game->hud_damage.top,
                   game->hud_damage.right - game->hud_damage.left,
                   game->hud_damage.bottom - game->hud_damage.top);
        if (game->action.refresh)
            game->room_frame_valid = 0;
        game->track_hud = 0;
        game->action.hud_tile = NULL;
        game->action.hud_text = NULL;
        present_game(game, game->hud, SCREEN_WIDTH, HUD_HEIGHT, 8);
        ++game->hud_tick;
    } else {
        present_game(game, game->frame, game->width, game->height,
                     (SCREEN_HEIGHT - game->height) / 2);
    }
}

static void restart(struct game *game)
{
    int coins = game->player.data[P_COINS];
    int life = game->player.data[P_LIFE];
    int credits = game->player.data[P_CREDITS];
    diz_player_reset(&game->player);
    if (game->world.frame) {
        game->player.data[P_COINS] = coins;
        game->player.data[P_LIFE] = life;
        game->player.data[P_CREDITS] = credits;
    }
    game->player.data[P_X] = game->settings.spawn_x;
    game->player.data[P_Y] = game->settings.spawn_y;
    game->player.data[P_LAYER] = game->settings.layer;
    game->player.data[P_XSAFE] = game->settings.spawn_x;
    game->player.data[P_YSAFE] = game->settings.spawn_y;
    change_room(game, game->settings.spawn_x / game->width,
                game->settings.spawn_y / game->height);
}

static void open_room(struct game *game)
{
    game->action.room_x = game->room_x;
    game->action.room_y = game->room_y;
    diz_action_event(&game->action, "HandlerRoomOpen");
}

static void prepare_title_room(struct game *game)
{
    restart(game);
    /* The original engine disables the gameplay player until MainMenu enables it. */
    game->player.data[P_DISABLE] = 1;
    open_room(game);
}

static const char *new_game(struct game *game)
{
    const char *error = load_archive_map(game);

    int ini_values[sizeof(game->action.ini_values) / sizeof(game->action.ini_values[0])];
    unsigned int ini_set = game->action.ini_set;

    if (error)
        return error;
    memcpy(ini_values, game->action.ini_values, sizeof(ini_values));
    diz_audio_stop(&game->audio);
    diz_action_clear(&game->action);
    memset(&game->action, 0, sizeof(game->action));
    if (!diz_action_init(&game->action, &game->pak, &game->map, &game->player))
        return "Could not restart GS runtime";
    memcpy(game->action.ini_values, ini_values, sizeof(ini_values));
    game->action.ini_set = ini_set;
    if (game->hud_style == HUD_UNDERGROUND || game->hud_style == HUD_TREASURE)
        bind_player_settings(game);
    game->action.audio = &game->audio;
    strcpy(game->action.save_prefix, game->save_prefix);
    game->action.world = &game->world;
    game->action.hud_context = game;
    game->action.hud_measure =
        game->hud && game->font.height && find_tile(game, game->font.id) ? hud_measure : NULL;
    game->world.frame = 0;
    diz_action_event(&game->action, "HandlerGameInit");
    if (game->hud_style == HUD_TREASURE)
        diz_action_event(&game->action, "InventoryClear");
    prepare_title_room(game);
    diz_action_start(&game->action, "MainMenu");
    return NULL;
}

static void draw_action(chanid_t channel, struct game *game)
{
    const struct diz_action *action = &game->action;
    char message_footer[] = "\nENTER";
    char cover_prompt[] = "ENTER TO START\nESC FOR MENU";
    char inventory_footer[] = "\nLEFT/RIGHT  ENTER  ESC";
    char text[DIZ_ACTION_TEXT];
    char *footer;
    int width, height;
    static int prompt[6] = {0, 0, 0, SCREEN_WIDTH, 0, 0};

    sd_clear(channel, -1);
    if (action->panel == DIZ_PANEL_SCRIPT && action->hud_measure)
        return;
    if (!action->panel) {
        if (diz_action_cover(action)) {
            if (action->hud_measure) {
                hud_measure(game, cover_prompt, &width, &height);
                height = smaller(height, SCREEN_HEIGHT - ACTION_TOP - 4);
                memset(game->hud, 0, SCREEN_WIDTH * height);
                prompt[0] = game->font.id;
                hud_text(game, prompt, cover_prompt, 0xffffffffUL);
                present(game->hud, SCREEN_WIDTH, height, ACTION_TOP + 4, NULL, NULL);
            } else {
                io_sstrg(channel, -1, cover_prompt, sizeof(cover_prompt) - 1);
            }
        }
        return;
    }
    strcpy(text, action->text);
    io_sstrg(channel, -1, text, strlen(text));
    footer = action->panel == DIZ_PANEL_MESSAGE ? message_footer : inventory_footer;
    io_sstrg(channel, -1, footer, strlen(footer));
}

static int render_due(const struct game *game)
{
    return game->world.frame % (game->slow_mode ? 6 : 3) == 0;
}

static void cache_room_events(struct game *game)
{
    char name[48];
    struct diz_action *action = &game->action;

    if (game->room_events_valid)
        return;
    sprintf(name, "UpdateRoom_%d_%d", action->room_x, action->room_y);
    game->room_update = gs_program_function_name(action->program,
                                                gs_program_find(action->program, name));
    sprintf(name, "AfterUpdateRoom_%d_%d", action->room_x, action->room_y);
    game->room_after_update = gs_program_function_name(action->program,
                                                      gs_program_find(action->program, name));
    game->room_events_valid = 1;
}

static void update_game_scripts(struct game *game)
{
    struct diz_action *action = &game->action;
    int *player = game->player.data;

    /* The verified Underground and Treasure Island scripts share this room
       update. Run timer, shake and rumble sequences in GS. */
    if ((game->hud_style != HUD_UNDERGROUND && game->hud_style != HUD_TREASURE) ||
        !action->game[240] || action->pending_command ||
        !game->jump_up_setting || game->jump_up_setting->type != GS_INT ||
        action->game[64] > 0 || action->game[65] > 0 ||
        (game->hud_style == HUD_UNDERGROUND && action->game[74] == 1)) {
        diz_action_event(action, "HandlerGameUpdate");
        return;
    }
    if (game->jump_up_setting->data.integer) {
        if (action->keys & (1 << 2))
            action->keys |= DIZ_PLAYER_JUMP_KEY;
        if (action->keyhit & (1 << 2))
            action->keyhit |= DIZ_PLAYER_JUMP_KEY;
        action->game[1] = action->keys;
        action->game[2] = action->keyhit;
    }
    if (!diz_action_paused(action)) {
        player[P_SAFE] = 1;
        if (game->hud_style == HUD_UNDERGROUND && (action->keyhit & (1 << 3)) && player[68])
            player[P_DELAY] = player[P_DELAY] ? 0 : 3;
        cache_room_events(game);
        if (game->room_update)
            diz_action_event(action, game->room_update);
    }
}

static void after_game_scripts(struct game *game)
{
    struct diz_action *action = &game->action;

    if ((game->hud_style != HUD_UNDERGROUND && game->hud_style != HUD_TREASURE) ||
        !action->game[240] || action->pending_command || action->game[18]) {
        diz_action_event(action, "HandlerGameAfterUpdate");
        return;
    }
    cache_room_events(game);
    if (game->room_after_update)
        diz_action_event(action, game->room_after_update);
}

static const char *run_game(struct game *game)
{
    short old_mode = -1, display = -1, mode = 8;
    int row1, row2, row6, row7, rx, ry, keys, hits, previous_keys = 0;
    int changed, paused, timing = 0;
    enum diz_action_panel previous_panel;
    int cover_before, slow_key, previous_slow_key = 0;
    chanid_t action_window;
    const char *error = NULL;
    volatile unsigned short *screen = (volatile unsigned short *)0x20000;
    unsigned int i;
    unsigned short *previous_screen = malloc(32768);

    if (previous_screen)
        for (i = 0; i < 16384; ++i)
            previous_screen[i] = screen[i];

    game->world.context = game;
    game->world.map = &game->map;
    game->world.colliders = game->colliders;
    game->world.material_at = material_at;
    game->world.tile_frames = tile_frames;
    game->world.handler = movement_event;
    game->action.world = &game->world;
    game->action.hud_context = game;
    game->action.hud_measure =
        game->hud && game->font.height && find_tile(game, game->font.id) ? hud_measure : NULL;
    diz_action_event(&game->action, "HandlerGameInit");
    if (game->hud_style == HUD_TREASURE)
        diz_action_event(&game->action, "InventoryClear");
    prepare_title_room(game);
    mt_dmode(&old_mode, &display);
    display = -1;
    mt_dmode(&mode, &display);
    for (i = 0; i < 16384; ++i)
        screen[i] = 0;

    action_window = io_open("scr_480x48a16x204", 0);
    if (action_window < 0) {
        error = "Could not open the interaction window";
        goto restore;
    }
    sd_setpa(action_window, -1, 0);
    sd_setin(action_window, -1, 7);
    diz_audio_init(&game->audio);
    game->action.audio = &game->audio;
    diz_action_start(&game->action, "MainMenu");
    diz_action_tick(&game->action);
    draw_frame(game);
    draw_action(action_window, game);

    for (;;) {
        row1 = keyrow(1);
        row2 = keyrow(2);
        slow_key = row2 & 64; /* M */
        row6 = keyrow(6);
        row7 = keyrow(7);
        if (row6 & 8)
            break; /* Q */
        keys = 0;
        if (row1 & 1)
            keys |= 1 << 5;
        if (row1 & 8)
            keys |= 1 << 6;
        if ((row1 & 2) || (row2 & 2))
            keys |= DIZ_PLAYER_LEFT;
        if ((row1 & 16) || (row7 & 8))
            keys |= DIZ_PLAYER_RIGHT;
        if (row1 & 4)
            keys |= 1 << 2;
        if (row1 & 128)
            keys |= 1 << 3;
        if (row1 & (4 | 64))
            keys |= DIZ_PLAYER_JUMP_KEY;
        hits = keys & ~previous_keys;
        previous_keys = keys;
        game->action.room_x = game->room_x;
        game->action.room_y = game->room_y;
        game->action.frame = game->world.frame;
        game->action.keys = keys;
        game->action.keyhit = hits;
        previous_panel = game->action.panel;
        cover_before = diz_action_cover(&game->action);
        changed = 1;
        if (hits & (1 << 5))
            diz_action_input(&game->action, DIZ_ACTION_ENTER);
        else if (hits & (1 << 6))
            diz_action_input(&game->action, DIZ_ACTION_CANCEL);
        else if (previous_panel && (hits & (DIZ_PLAYER_LEFT | (1 << 2))))
            diz_action_input(&game->action, DIZ_ACTION_LEFT);
        else if (previous_panel && (hits & (DIZ_PLAYER_RIGHT | (1 << 3))))
            diz_action_input(&game->action, DIZ_ACTION_RIGHT);
        else {
            diz_action_tick(&game->action);
            changed = previous_panel != game->action.panel;
        }
        if (slow_key && !previous_slow_key) {
            game->slow_mode = !game->slow_mode;
            changed = 1;
        }
        previous_slow_key = slow_key;
        if (previous_panel != game->action.panel || cover_before != diz_action_cover(&game->action))
            game->screen_matches = 0;
        changed =
            changed || game->action.redraw || cover_before != diz_action_cover(&game->action);
        game->action.redraw = 0;
        if (game->action.quit)
            break;
        if (game->action.restart) {
            error = new_game(game);
            if (error)
                break;
            changed = 1;
        }
        if (game->action.refresh) {
            change_room(game, game->room_x, game->room_y);
            game->action.refresh = 0;
            changed = 1;
        }
        if (changed) {
            if (game->action.panel)
                draw_frame(game);
            draw_action(action_window, game);
        }
        if (game->action.panel) {
            if (!changed && game->action.panel == DIZ_PANEL_SCRIPT && game->action.hud_measure)
                draw_frame(game);
            diz_audio_tick(&game->audio, 3);
            mt_susjb(-1, 3, NULL);
            continue;
        }
        update_game_scripts(game);
        paused = diz_action_paused(&game->action);
        gather_objects(game, !paused);
        game->world.keys = game->action.keys;
        if (!paused)
            diz_player_update(&game->player, &game->world);
        rx = game->player.data[P_X] / game->width;
        ry = game->player.data[P_Y] / game->height;
        if (rx != game->room_x || ry != game->room_y || game->player.data[P_X] < 0 ||
            game->player.data[P_Y] < 0) {
            diz_action_event(&game->action, "HandlerRoomOut");
            rx = game->player.data[P_X] / game->width;
            ry = game->player.data[P_Y] / game->height;
            if (rx != game->room_x || ry != game->room_y || game->player.data[P_X] < 0 ||
                game->player.data[P_Y] < 0) {
                diz_action_event(&game->action, "HandlerRoomClose");
                if (game->player.data[P_X] < 0 || game->player.data[P_Y] < 0 ||
                    !diz_map_room(&game->map, rx, ry))
                    restart(game);
                else
                    change_room(game, rx, ry);
                open_room(game);
                changed = 1;
            }
        }
        after_game_scripts(game);
        if (changed || render_due(game))
            draw_frame(game);
        game->world.frame = (game->world.frame + 1U) & 0x7fffffffU;
        timing += 14; /* 50 QDOS ticks per 36 game frames. */
        if (timing >= 36) {
            timing -= 36;
            diz_audio_tick(&game->audio, 2);
            mt_susjb(-1, 2, NULL);
        } else {
            diz_audio_tick(&game->audio, 1);
            mt_susjb(-1, 1, NULL);
        }
    }
    diz_audio_stop(&game->audio);
    io_close(action_window);

restore:
    display = -1;
    mt_dmode(&old_mode, &display);
    if (previous_screen) {
        for (i = 0; i < 16384; ++i)
            screen[i] = previous_screen[i];
        free(previous_screen);
    }
    return error;
}

static int play_game(const char *pak_path, const char *save_prefix)
{
    struct game game;
    const char *error;

    memset(&game, 0, sizeof(game));
    error = load_game(&game, pak_path, save_prefix);
    if (!error)
        error = run_game(&game);
    if (error)
        fprintf(stderr, "%s\n", error);
    clear_game(&game);
    return error ? EXIT_FAILURE : EXIT_SUCCESS;
}

static const struct {
    const char *label, *pak, *prefix;
} collection[] = {
    {"1  BELOW THE OCEAN", "win1_ocean_pak", "ocean_"},
    {"2  DIZZY UNDERGROUND", "win1_under_pak", "under_"},
    {"3  DIZZY 3.5 V2", "win1_magic_pak", "magic_"},
    {"0  EXIT TO SUPERBASIC", NULL, NULL}
};

#define COLLECTION_COUNT (sizeof(collection) / sizeof(collection[0]))

static void draw_collection(struct game *game, int selected)
{
    static int text_args[6] = {0, 32, 72, 192, 0, 0};
    /* Tile 3 is the original nine-piece dialog frame. */
    static int box[11] = {3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    const int size_x[] = {16, 192, 16}, size_y[] = {16, 80, 16};
    const int source[] = {0, 16, 24}, span[] = {16, 8, 16};
    unsigned int i;
    int row, col;
    char text[150];

    memset(game->hud, 0, SCREEN_WIDTH * HUD_HEIGHT);
    for (row = 0; row < 3; ++row) {
        box[2] = row == 2 ? 146 : 50 + row * 16;
        box[4] = size_y[row];
        box[6] = source[row];
        box[8] = span[row];
        for (col = 0; col < 3; ++col) {
            box[1] = col == 2 ? 224 : 16 + col * 16;
            box[3] = size_x[col];
            box[5] = source[col];
            box[7] = span[col];
            hud_tile(game, box, 0xffffffffUL);
        }
    }

    strcpy(text, "DIZZY GAMES\n\n{c:0xff0000}");
    for (i = 0; i < COLLECTION_COUNT; ++i) {
        if (i == selected)
            strcat(text, "{f:1}");
        strcat(text, collection[i].label);
        if (i == selected)
            strcat(text, "{f:0}");
        if (i + 1 < COLLECTION_COUNT)
            strcat(text, "\n\n");
    }
    text_args[0] = game->font.id;
    hud_text(game, text_args, text, 0xffffffffUL);
    present(game->hud, SCREEN_WIDTH, HUD_HEIGHT, 8, NULL, NULL);
    ++game->hud_tick;
}

static int collection_keys(void)
{
    /* Row 1 contains Enter, Up, Escape and Down. Rows 4 and 6 contain number shortcuts. */
    return (keyrow(1) & 0x8d) | ((keyrow(4) & 0x0a) << 8) |
           ((keyrow(6) & 0x22) << 16);
}

static int run_collection(void)
{
    struct game menu;
    const char *error;
    short old_mode = -1, display = -1, mode = 8;
    unsigned int i;
    volatile unsigned short *screen = (volatile unsigned short *)0x20000;
    unsigned short *previous_screen = malloc(32768);
    int selected = 0, choice, keys, hits, previous_keys = 0;
    int drawn_selection = -1, ticks = 0;

    memset(&menu, 0, sizeof(menu));
    menu.hud = malloc(SCREEN_WIDTH * HUD_HEIGHT);
    error = pak_open(&menu.pak, "win1_under_pak");
    if (!error)
        error = diz_index_tiles(&menu.pak, &menu.tiles, &menu.tile_count);
    if (!error && (!menu.hud || !previous_screen || !diz_load_font(&menu.pak, &menu.font) ||
                   !find_tile(&menu, menu.font.id) || !find_tile(&menu, 3)))
        error = "Could not load the collection menu graphics";
    if (error) {
        fprintf(stderr, "%s\n", error);
        free(previous_screen);
        clear_game(&menu);
        return EXIT_FAILURE;
    }

    for (i = 0; i < 16384; ++i)
        previous_screen[i] = screen[i];
    mt_dmode(&old_mode, &display);
    display = -1;
    mt_dmode(&mode, &display);
    for (i = 0; i < 16384; ++i)
        screen[i] = 0;

    for (;;) {
        if (drawn_selection != selected || ticks == 8) {
            draw_collection(&menu, selected);
            drawn_selection = selected;
            ticks = 0;
        }
        keys = collection_keys();
        hits = keys & ~previous_keys;
        previous_keys = keys;
        choice = -1;
        if (hits & 4)
            selected = (selected + COLLECTION_COUNT - 1) % COLLECTION_COUNT;
        if (hits & 128)
            selected = (selected + 1) % COLLECTION_COUNT;
        if (hits & 1)
            choice = selected;
        if (hits & (2 << 16))
            choice = 1;
        if (hits & (2 << 8))
            choice = 2;
        if (hits & (8 << 8))
            choice = 0;
        if (hits & (8 | (32 << 16)))
            choice = COLLECTION_COUNT - 1;
        if (choice >= 0) {
            if (!collection[choice].pak)
                break;
            selected = choice;
            while (keyrow(1) & 1)
                mt_susjb(-1, 1, NULL);
            play_game(collection[choice].pak, collection[choice].prefix);
            /* Exit confirmation can leave Enter held as we return here. */
            previous_keys = collection_keys();
            drawn_selection = -1;
        }
        ++ticks;
        mt_susjb(-1, 1, NULL);
    }

    display = -1;
    mt_dmode(&old_mode, &display);
    for (i = 0; i < 16384; ++i)
        screen[i] = previous_screen[i];
    free(previous_screen);
    clear_game(&menu);
    return EXIT_SUCCESS;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--menu")) {
        _endmsg = NULL;
        return run_collection();
    }
    if (argc < 2 || argc > 3) {
        fputs("Usage: dizzyage PAKFILE [SAVE_PREFIX]\n", stderr);
        return EXIT_FAILURE;
    }
    if (argc == 3)
        _endmsg = NULL;
    return play_game(argv[1], argc == 3 ? argv[2] : "");
}

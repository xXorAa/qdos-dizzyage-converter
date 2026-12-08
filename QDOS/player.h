#ifndef DIZZY_QDOS_PLAYER_H
#define DIZZY_QDOS_PLAYER_H

#include "DizPlayerFields.h"
#include "map.h"

struct diz_player {
    int data[P_MAX];
    int input;
    int debug;
};

enum diz_player_event {
    DIZ_PLAYER_COLLISION = 7,
    DIZ_PLAYER_FALL = 8,
    DIZ_PLAYER_JUMP = 9,
    DIZ_PLAYER_UPDATE = 10
};

enum diz_player_key {
    DIZ_PLAYER_LEFT = 1 << 0,
    DIZ_PLAYER_RIGHT = 1 << 1,
    DIZ_PLAYER_JUMP_KEY = 1 << 4
};

enum diz_material_density {
    DIZ_MATERIAL_VOID,
    DIZ_MATERIAL_SOFT,
    DIZ_MATERIAL_HARD,
    DIZ_MATERIAL_JUMP
};

struct diz_player_world {
    void *context;
    struct diz_map *map;
    int frame;
    unsigned int keys;
    int room_origin_x, room_origin_y;
    const size_t *colliders;
    size_t collider_count;
    /* Return the material at room-local pixel coordinates. */
    int (*material_at)(void *context, int x, int y);
    /* Optional row-major grid, including its border. Entries are 0 through 31. */
    const unsigned char *materials;
    int material_left, material_top, material_width, material_height;
    unsigned char density[32];
    int (*tile_frames)(void *context, int tile_id);
    int handler_data[2];
    /* A jump handler may set handler_data[1] to the jump power. */
    void (*handler)(void *context, enum diz_player_event event, int data[2]);
};

struct diz_player_sprite {
    int x, y;
    int source_x, width, height;
    unsigned long color;
    int blend, flip;
};

/* Resolve the current tile before calling. Coordinates are unscaled. */
int diz_player_sprite(const struct diz_player *player, const struct diz_map *map, int view_x,
                      int view_y, int tile_width, int tile_height, int tile_frames,
                      struct diz_player_sprite *sprite);

void diz_player_reset(struct diz_player *player);
void diz_player_update(struct diz_player *player, struct diz_player_world *world);
void diz_player_enter_idle(struct diz_player *player);
void diz_player_enter_walk(struct diz_player *player, int dir);
void diz_player_enter_jump(struct diz_player *player, int dir, int pow);
void diz_player_enter_fall(struct diz_player *player);
void diz_player_enter_spin(struct diz_player *player, int dir);

#endif

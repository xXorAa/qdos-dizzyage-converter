#include "player.h"

#include <string.h>

#define DATA(index) (player->data[index])
#define KEY(mask) (player->input && (world->keys & (mask)))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

static void enter_roll(struct diz_player *player, struct diz_player_world *world);
static void enter_jumper(struct diz_player *player, struct diz_player_world *world, int mat);
static void enter_key_state(struct diz_player *player, struct diz_player_world *world);
static void update_idle(struct diz_player *player);
static void update_walk(struct diz_player *player, struct diz_player_world *world);
static void update_jump(struct diz_player *player, struct diz_player_world *world);
static void update_fall(struct diz_player *player, struct diz_player_world *world);
static void update_scripted(struct diz_player *player);
static int check_free(struct diz_player_world *world, int x1, int y1, int x2, int y2);
static int check_horizontal_step(struct diz_player *player, struct diz_player_world *world);
static int check_jump_y(struct diz_player *player, struct diz_player_world *world, int step);
static int check_fall_y(struct diz_player *player, struct diz_player_world *world, int step);
static void check_collision(struct diz_player *player, struct diz_player_world *world);
static int check_jumper(struct diz_player *player, struct diz_player_world *world);
static void check_colliders(struct diz_player *player, struct diz_player_world *world);
static int check_colliders_snap(struct diz_player *player, struct diz_player_world *world);
static void read_mat_info(struct diz_player *player, struct diz_player_world *world);

static void player_bounds(const struct diz_player *player, int *x1, int *y1, int *x2, int *y2)
{
    *x1 = DATA(P_X) - DATA(P_W) / 2;
    *x2 = DATA(P_X) + DATA(P_W) / 2;
    *y1 = DATA(P_Y) - DATA(P_H) / 2;
    *y2 = DATA(P_Y) + DATA(P_H) / 2;
}

static void room_bounds(const struct diz_player *player, const struct diz_player_world *world,
                        int *x1, int *y1, int *x2, int *y2)
{
    player_bounds(player, x1, y1, x2, y2);
    *x1 -= world->room_origin_x;
    *x2 -= world->room_origin_x;
    *y1 -= world->room_origin_y;
    *y2 -= world->room_origin_y;
}

static int material(const struct diz_player_world *world, int x, int y)
{
    int value = world->material_at ? world->material_at(world->context, x, y) : 0;
    return value >= 0 && value < 32 ? value : 0;
}

/* Resolve an in-bounds span once. The callback handles custom worlds and
   spans crossing the edge, including their material-zero semantics. */
static const unsigned char *material_span(const struct diz_player_world *world,
                                          int left, int right, int y)
{
    if (!world->materials || left < world->material_left ||
        right > world->material_left + world->material_width ||
        y < world->material_top || y >= world->material_top + world->material_height)
        return NULL;
    return world->materials + (y - world->material_top) * world->material_width +
           (left - world->material_left);
}

static unsigned int material_mask(const struct diz_player_world *world, int left, int right,
                                   int y)
{
    static const unsigned int bits[] = {
        1UL << 0, 1UL << 1, 1UL << 2, 1UL << 3, 1UL << 4, 1UL << 5, 1UL << 6, 1UL << 7,
        1UL << 8, 1UL << 9, 1UL << 10, 1UL << 11, 1UL << 12, 1UL << 13, 1UL << 14, 1UL << 15,
        1UL << 16, 1UL << 17, 1UL << 18, 1UL << 19, 1UL << 20, 1UL << 21, 1UL << 22, 1UL << 23,
        1UL << 24, 1UL << 25, 1UL << 26, 1UL << 27, 1UL << 28, 1UL << 29, 1UL << 30, 1UL << 31
    };
    const unsigned char *span;
    unsigned int mask = 0;

    if (left >= right)
        return 0;
    span = material_span(world, left, right, y);
    if (span) {
        int count = right - left;
        while (count--)
            mask |= bits[*span++];
    } else {
        while (left < right)
            mask |= bits[material(world, left++, y)];
    }
    return mask;
}

static int blocked_row(const struct diz_player_world *world, int left, int right, int y,
                       int solid_only)
{
    const unsigned char *span;
    const unsigned char *density = world->density;
    int value;

    if (left >= right)
        return 0;
    span = material_span(world, left, right, y);
    while (left < right) {
        value = span ? *span++ : material(world, left, y);
        if (solid_only ? density[value] == DIZ_MATERIAL_HARD :
                         density[value] != DIZ_MATERIAL_VOID)
            return 1;
        ++left;
    }
    return 0;
}

static void call_handler(struct diz_player_world *world, enum diz_player_event event)
{
    if (world->handler)
        world->handler(world->context, event, world->handler_data);
}

static int compute_frame(int frame, int count, int animation)
{
    if (animation == 1)
        return MAX(0, MIN(frame, count - 1));
    if (animation == 2) {
        unsigned int magnitude = frame < 0 ? 0U - (unsigned int)frame : (unsigned int)frame;
        int remainder = magnitude % (unsigned int)count;
        return frame < 0 ? -remainder : remainder;
    }
    return frame;
}

void diz_player_reset(struct diz_player *player)
{
    memset(player->data, 0, sizeof(player->data));

    DATA(P_SHADER) = 1;
    DATA(P_STATUS) = STATUS_IDLE;
    DATA(P_DELAY) = 3;
    DATA(P_LAYER) = 7;
    DATA(P_W) = DIZ_BOXW;
    DATA(P_H) = DIZ_BOXH;

    DATA(P_TILE) = TILE_IDLE;
    DATA(P_ANIM) = 2;
    DATA(P_COLOR) = -1;

    DATA(P_TILEIDLE) = TILE_IDLE;
    DATA(P_TILEWALK) = TILE_WALK;
    DATA(P_TILEUP) = TILE_UP;
    DATA(P_TILEJUMP) = TILE_JUMP;

    DATA(P_LIFE) = 100;
    DATA(P_CREDITS) = 3;

    player->input = 1;
    player->debug = 0;
}

// UPDATE

void diz_player_update(struct diz_player *player, struct diz_player_world *world)
{
    if (DATA(P_DISABLE) || player->debug)
        return; // disabled

    // delay
    if (DATA(P_DELAY) && world->frame % DATA(P_DELAY))
        return;

    read_mat_info(player, world);
    check_colliders(player, world);

    // script
    call_handler(world, DIZ_PLAYER_UPDATE);

    if (DATA(P_CUSTOMMOVE) != 0)
        return; // player was custom moved on the player update handler

    // input status
    if (DATA(P_STATUS) == STATUS_IDLE || DATA(P_STATUS) == STATUS_WALK) {
        enter_key_state(player, world);
    }

    // states update
    if (DATA(P_STATUS) == STATUS_IDLE)
        update_idle(player);
    else if (DATA(P_STATUS) == STATUS_WALK)
        update_walk(player, world);
    else if (DATA(P_STATUS) == STATUS_JUMP)
        update_jump(player, world);
    else if (DATA(P_STATUS) == STATUS_FALL)
        update_fall(player, world);
    else if (DATA(P_STATUS) == STATUS_SCRIPTED)
        update_scripted(player);

    if (DATA(P_STATUS) != STATUS_SCRIPTED) {
        int snap = check_colliders_snap(player, world);

        // stand check only if not already snapped to collider
        if (!snap && (DATA(P_STATUS) == STATUS_IDLE || DATA(P_STATUS) == STATUS_WALK)) {
            int h = check_fall_y(player, world, 1); // see if it can fall
            if (h > 0)                              // if any space below then enter in fall
            {
                diz_player_enter_fall(player);
                DATA(P_Y)++;
                DATA(P_POW)++; // force one step down (DIZZYMATCH)
            }
        }

        // fix collision by rising dizzy
        check_collision(player, world);
    }
}

// State transitions

void diz_player_enter_idle(struct diz_player *player)
{
    DATA(P_STATUS) = STATUS_IDLE;
    DATA(P_DIR) = 0;
    DATA(P_POW) = 0;
    DATA(P_FLIP) = DATA(P_FLIP) & 2;

    if (DATA(P_TILE) != DATA(P_COSTUME) + DATA(P_TILEIDLE) + DATA(P_EMOTION)) {
        DATA(P_FRAME) = 0;
        DATA(P_TILE) = DATA(P_COSTUME) + DATA(P_TILEIDLE) + DATA(P_EMOTION);
    }
}

void diz_player_enter_walk(struct diz_player *player, int dir)
{
    DATA(P_STATUS) = STATUS_WALK;
    DATA(P_DIR) = dir;
    DATA(P_POW) = 0;
    DATA(P_FLIP) = (DATA(P_FLIP) & 2) | (DATA(P_DIR) == -1);

    if (DATA(P_TILE) != DATA(P_COSTUME) + DATA(P_TILEWALK)) {
        DATA(P_FRAME) = 0;
        DATA(P_TILE) = DATA(P_COSTUME) + DATA(P_TILEWALK);
    }
}

void diz_player_enter_jump(struct diz_player *player, int dir, int pow)
{
    DATA(P_STATUS) = STATUS_JUMP;
    DATA(P_DIR) = dir;
    DATA(P_POW) = pow;
    DATA(P_FLIP) = (DATA(P_FLIP) & 2) | (DATA(P_DIR) == -1);

    if (DATA(P_DIR) == 0 && DATA(P_TILE) != DATA(P_COSTUME) + DATA(P_TILEUP)) {
        DATA(P_FRAME) = 0;
        DATA(P_TILE) = DATA(P_COSTUME) + DATA(P_TILEUP);
    } else if (DATA(P_DIR) != 0 && DATA(P_TILE) != DATA(P_COSTUME) + DATA(P_TILEJUMP)) {
        DATA(P_FRAME) = 0;
        DATA(P_TILE) = DATA(P_COSTUME) + DATA(P_TILEJUMP);
    }
}

void diz_player_enter_fall(struct diz_player *player)
{
    DATA(P_STATUS) = STATUS_FALL;
    DATA(P_POW) = 1;
    // don't change tile and frame
}

static void enter_roll(struct diz_player *player, struct diz_player_world *world)
{
    DATA(P_POW) = 1; // cut fall power to roll on ground

    if (DATA(P_TILE) == DATA(P_COSTUME) + DATA(P_TILEUP) ||
        DATA(P_TILE) == DATA(P_COSTUME) + DATA(P_TILEJUMP)) // only when jumping
    {
        int frames = world->tile_frames ? world->tile_frames(world->context, DATA(P_TILE)) : 0;
        if (frames > 0) {
            int frame = compute_frame(DATA(P_FRAME), frames, DATA(P_ANIM));
            if (frame != 0)
                return; // don't enter idle unless last frame reached; untill then stay in roll
        }
    }

    enter_key_state(player, world); // Restore the key state before notifying the fall handler.

    call_handler(world, DIZ_PLAYER_FALL);

    DATA(P_STUNLEVEL) = 0; // clear stun level
}

static void enter_jumper(struct diz_player *player, struct diz_player_world *world, int mat)
{
    int dir = 0;
    int pow;

    if (DATA(P_LIFE) == 0) {
        diz_player_enter_idle(player);
        return;
    }

    // direction
    if (KEY(DIZ_PLAYER_RIGHT))
        dir++;
    if (KEY(DIZ_PLAYER_LEFT))
        dir--;

    // call jump handler to determine the power of the jump
    world->handler_data[0] = mat; // send the material
    world->handler_data[1] = 0;   // clean return for safety
    call_handler(world, DIZ_PLAYER_JUMP);
    pow = world->handler_data[1]; // receive power

    if (pow > 0)
        diz_player_enter_jump(player, dir, pow);
    else
        enter_roll(player, world);
}

void diz_player_enter_spin(struct diz_player *player, int dir)
{
    diz_player_enter_fall(player);
    DATA(P_DIR) = dir;
    DATA(P_TILE) = DATA(P_COSTUME) + DATA(P_TILEJUMP);
    DATA(P_FLIP) = (DATA(P_FLIP) & 2) | (DATA(P_DIR) == -1);
    DATA(P_FRAME) = 1;
}

static void enter_key_state(struct diz_player *player, struct diz_player_world *world)
{
    int dir = 0;

    if (DATA(P_LIFE) <= 0) {
        diz_player_enter_idle(player);
        return;
    }

    if (KEY(DIZ_PLAYER_RIGHT))
        dir++;
    if (KEY(DIZ_PLAYER_LEFT))
        dir--;
    if (KEY(DIZ_PLAYER_JUMP_KEY)) {
        int pow;
        // call jump handler to determine the power of the jump
        world->handler_data[0] = -1; // send no material
        world->handler_data[1] = 0;  // clean return for safety
        call_handler(world, DIZ_PLAYER_JUMP);
        pow = world->handler_data[1]; // receive power
        if (pow > 0)
            diz_player_enter_jump(player, dir, pow); // 7 would be the default jump power
    } else if (dir != 0) {
        diz_player_enter_walk(player, dir);
    } else {
        diz_player_enter_idle(player);
    }
}

// UPDATE STATES

static void update_idle(struct diz_player *player) { DATA(P_FRAME)++; }

static void update_walk(struct diz_player *player, struct diz_player_world *world)
{
    if (check_horizontal_step(player, world))
        DATA(P_X) += DATA(P_DIR) * DIZ_STEPX;

    DATA(P_FRAME)++;
}

static void update_jump(struct diz_player *player, struct diz_player_world *world)
{
    int step;

    if (check_horizontal_step(player, world))
        DATA(P_X) += DATA(P_DIR) * DIZ_STEPX;
    step = MIN(DATA(P_POW), DIZ_STEPYMAX);
    step = check_jump_y(player, world, step);
    DATA(P_Y) -= step;
    DATA(P_POW)--;

    DATA(P_FRAME)++;

    if (DATA(P_POW) < 0) // done jumping - see where to go idle or fall
    {
        int under = check_fall_y(player, world, 1);
        if (under == 0)
            enter_key_state(player, world);
        else
            diz_player_enter_fall(player);
    }
}

static void update_fall(struct diz_player *player, struct diz_player_world *world)
{
    int step, step2;

    if (check_horizontal_step(player, world))
        DATA(P_X) += DATA(P_DIR) * DIZ_STEPX;

    step = MIN(DATA(P_POW), DIZ_STEPYMAX);
    step2 = check_fall_y(player, world, step);
    DATA(P_Y) += step2;

    DATA(P_FRAME)++; // keep last tile
    DATA(P_STUNLEVEL)++;

    // stopping fall if fall step was reduced
    if (step2 < step) {
        // check for jumpers
        int mat = check_jumper(player, world);
        if (mat >= 0)
            enter_jumper(player, world, mat);
        else
            enter_roll(player, world);
    } else
        DATA(P_POW)++;
}

static void update_scripted(struct diz_player *player)
{
    if (DATA(P_ANIM) != 0)
        DATA(P_FRAME)++;
}

// CHECKS

// check if rectangle have no hard materials in side
static int check_free(struct diz_player_world *world, int x1, int y1, int x2, int y2)
{
    int iy;
    for (iy = y1; iy < y2; ++iy)
        if (blocked_row(world, x1, x2, iy, 1))
            return 0;
    return 1;
}

// check side, only above 8 bottom pixels. if bottom is blocked it will step-up on it
static int check_horizontal_step(struct diz_player *player, struct diz_player_world *world)
{
    int x1, y1, x2, y2;
    room_bounds(player, world, &x1, &y1, &x2, &y2);
    if (DATA(P_DIR) == 1)
        return check_free(world, x2, y1, x2 + DIZ_STEPX, y2 - 8);
    else if (DATA(P_DIR) == -1)
        return check_free(world, x1 - DIZ_STEPX, y1, x1, y2 - 8);
    else
        return 0;
}

// check material above the box and see how far can it go
static int check_jump_y(struct diz_player *player, struct diz_player_world *world, int step)
{
    int iy;
    int x1, y1, x2, y2;
    room_bounds(player, world, &x1, &y1, &x2, &y2);
    for (iy = y1 - 1; iy > y1 - 1 - step; --iy)
        if (blocked_row(world, x1, x2, iy, 1))
            return (y1 - 1) - iy;
    return step;
}

// check material under the box and see how far can it go
static int check_fall_y(struct diz_player *player, struct diz_player_world *world, int step)
{
    int iy;
    int x1, y1, x2, y2;
    room_bounds(player, world, &x1, &y1, &x2, &y2);
    for (iy = y2; iy < y2 + step; ++iy)
        if (blocked_row(world, x1, x2, iy, 0))
            return iy - y2;
    return step;
}

// collision inside box bottom will rise dizzy up with maximum DIZ_STEPY
static void check_collision(struct diz_player *player, struct diz_player_world *world)
{
    int iy;
    int x1, y1, x2, y2;
    room_bounds(player, world, &x1, &y1, &x2, &y2);

    // going from up to bottom until the first hard line found
    for (iy = y2 - DIZ_STEPY; iy < y2; ++iy) {
        if (blocked_row(world, x1, x2, iy, 1)) {
            DATA(P_Y) -= y2 - iy;
            return;
        }
    }
}

static int check_jumper(struct diz_player *player, struct diz_player_world *world)
{
    int ix;
    int x1, y1, x2, y2;
    room_bounds(player, world, &x1, &y1, &x2, &y2);

    for (ix = x1; ix < x2; ix++) {
        int mat = material(world, ix, y2);
        if (world->density[mat] == DIZ_MATERIAL_JUMP)
            return mat;
    }

    return -1;
}

static void check_colliders(struct diz_player *player, struct diz_player_world *world)
{
    size_t i;
    int x1, y1, x2, y2;
    int cx1, cy1, cx2, cy2;
    player_bounds(player, &x1, &y1, &x2, &y2);

    for (i = 0; i < world->collider_count; ++i) {
        size_t idx = world->colliders[i];
        struct diz_brush *obj;
        int collision;
        if (!world->map || idx >= world->map->object_count)
            continue;
        obj = &world->map->objects[idx];
        if (obj->data[BRUSH_DISABLE] != 0)
            continue; // only enabled objects
        if (!(obj->data[BRUSH_COLLIDER] & COLLIDER_HANDLE))
            continue; // just those that request it
        cx1 = obj->data[BRUSH_X];
        cy1 = obj->data[BRUSH_Y];
        cx2 = cx1 + obj->data[BRUSH_W];
        cy2 = cy1 + obj->data[BRUSH_H];

        collision = !(x2 <= cx1 || x1 >= cx2 || y2 <= cy1 || y1 >= cy2);
        if (!collision && !obj->data[BRUSH_COLLISION])
            continue; // no collision event

        // call
        world->handler_data[0] = idx; // send object index
        if (!collision)
            world->handler_data[1] = 0; // exit from collision
        else if (obj->data[BRUSH_COLLISION])
            world->handler_data[1] = 2; // keep colliding (touch)
        else
            world->handler_data[1] = 1; // entering collision
        call_handler(world, DIZ_PLAYER_COLLISION);

        if (world->map && idx < world->map->object_count)
            world->map->objects[idx].data[BRUSH_COLLISION] = collision;
    }
}

static int check_colliders_snap(struct diz_player *player, struct diz_player_world *world)
{
    size_t i;
    int x1, y1, x2, y2;
    int cx1, cy1, cx2;

    int stepu = 0;             // move player up (deepest entering collider)
    int stepd = DIZ_STEPY + 1; // move player down (space below to the closest collider)

    int snap = 0;

    player_bounds(player, &x1, &y1, &x2, &y2);

    for (i = 0; i < world->collider_count; ++i) {
        size_t idx = world->colliders[i];
        struct diz_brush *obj;
        if (!world->map || idx >= world->map->object_count)
            continue;
        obj = &world->map->objects[idx];
        if (obj->data[BRUSH_DISABLE] != 0)
            continue; // only enabled objects
        if (!(obj->data[BRUSH_COLLIDER] & COLLIDER_HARD))
            continue; // only those that need it
        cx1 = obj->data[BRUSH_X];
        cy1 = obj->data[BRUSH_Y];
        cx2 = cx1 + obj->data[BRUSH_W];
        if (x2 <= cx1 || x1 >= cx2)
            continue;

        if (y2 <= cy1 && cy1 < y2 + DIZ_STEPY + 1)
            stepd = MIN(stepd, cy1 - y2);

        if (y1 <= cy1 && cy1 < y2)
            stepu = MAX(stepu, y2 - cy1);
    }

    if (stepu > 0) {
        snap = 1;
        DATA(P_Y) -= MIN(stepu, DIZ_STEPY);
    } else if (stepd <= DIZ_STEPY) {
        int stepd2 = check_fall_y(player, world, stepd);
        if (stepd2 == stepd) {
            snap = 1;
            DATA(P_Y) += stepd;
        }
    }

    if (snap && DATA(P_STATUS) == STATUS_FALL) // stop falls
    {
        enter_roll(player, world);
    }

    return snap;
}

// MATERIALS INFO
static void read_mat_info(struct diz_player *player, struct diz_player_world *world)
{
    int y;
    int x1, y1, x2, y2;
    unsigned int inside = 0;
    room_bounds(player, world, &x1, &y1, &x2, &y2);

    for (y = y1; y < y2; ++y)
        inside |= material_mask(world, x1, x2, y);
    DATA(P_MATINSIDE) = inside;
    DATA(P_MATUNDER) = material_mask(world, x1, x2, y2);

    // center
    DATA(P_MATCENTER) = material(world, (x1 + x2) / 2, (y1 + y2) / 2);
}

static int room_position(int position, int size)
{
    unsigned int magnitude =
        position < 0 ? 0U - (unsigned int)position : (unsigned int)position;
    int local = magnitude % (unsigned int)size;
    return position < 0 && local ? size - local : local;
}

int diz_player_sprite(const struct diz_player *player, const struct diz_map *map, int view_x,
                      int view_y, int tile_width, int tile_height, int tile_frames,
                      struct diz_player_sprite *sprite)
{
    int frame;

    if (DATA(P_DISABLE) || map->room_width <= 0 || map->room_height <= 0 || tile_frames <= 0 ||
        tile_width <= 0 || tile_height <= 0)
        return 0;

    frame = compute_frame(DATA(P_FRAME), tile_frames, DATA(P_ANIM));
    sprite->x = room_position(DATA(P_X), map->room_width) - tile_width / 2 + view_x;
    sprite->y =
        room_position(DATA(P_Y), map->room_height) + DATA(P_H) / 2 - tile_height + view_y;
    sprite->source_x = frame * tile_width;
    sprite->width = tile_width;
    sprite->height = tile_height;
    sprite->color = (unsigned long)DATA(P_COLOR) & 0xffffffffUL;
    sprite->blend = DATA(P_SHADER);
    sprite->flip = DATA(P_FLIP);
    return 1;
}

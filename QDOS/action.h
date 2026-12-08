#ifndef DIZZY_QDOS_ACTION_H
#define DIZZY_QDOS_ACTION_H

#include "player.h"
#include "runtime.h"

#define DIZ_SAVE_PREFIX_SIZE 16
#define DIZ_ACTION_TEXT 192
#define DIZ_HUD_VIEW_X 8
#define DIZ_HUD_VIEW_Y 48

enum diz_action_panel {
    DIZ_PANEL_NONE,
    DIZ_PANEL_MESSAGE,
    DIZ_PANEL_INVENTORY,
    DIZ_PANEL_SCRIPT
};

enum diz_action_key { DIZ_ACTION_ENTER, DIZ_ACTION_CANCEL, DIZ_ACTION_LEFT, DIZ_ACTION_RIGHT };

struct diz_script_file;
struct diz_audio;
struct diz_script_dialog {
    int fields[16];
    char *text;
};

struct diz_action {
    struct gs_program *program;
    struct diz_audio *audio;
    struct gs_machine *machine, *events;
    struct diz_player_world *world;
    void *hud_context;
    void (*hud_tile)(void *context, const int args[11], unsigned long color);
    void (*hud_text)(void *context, const int args[6], const char *text, unsigned long color);
    void (*hud_measure)(void *context, const char *text, int *width, int *height);
    unsigned long hud_color;
    const struct pak *pak;
    struct diz_script_file *files;
    struct diz_script_dialog dialogs[8];
    int dialog_count, redraw;
    char save_prefix[DIZ_SAVE_PREFIX_SIZE];
    struct diz_map *map;
    struct diz_player *player;
    struct diz_brush *object_backup, *brush_backup;
    struct diz_player player_backup;
    int game[256], game_backup[256];
    int room_x, room_y, frame, keys, keyhit;
    int requested, handler_data[2], material_colors[32];
    int music, quit, restart;
    int ini_values[6];
    unsigned int ini_set;
    const char *failed_events[16];
    unsigned int failed_event_count;
    enum diz_action_panel panel;
    int active, selection, refresh, pending_command, brushes_changed;
    unsigned long object_bounds_revision, object_id_revision, object_name_revision;
    char text[DIZ_ACTION_TEXT];
};

int diz_action_init(struct diz_action *action, struct pak *pak, struct diz_map *map,
                    struct diz_player *player);
void diz_action_clear(struct diz_action *action);
void diz_action_input(struct diz_action *action, enum diz_action_key key);
int diz_action_start(struct diz_action *action, const char *name);
int diz_action_cover(const struct diz_action *action);
int diz_action_paused(const struct diz_action *action);
int diz_action_event(struct diz_action *action, const char *name);
void diz_action_tick(struct diz_action *action);

#endif

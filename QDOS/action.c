#include "action.h"
#include "audio.h"

#include <limits.h>
#include <time.h>

enum game_property {
    SCRIPT_FPS,
    SCRIPT_KEYS,
    SCRIPT_KEYSHIT,
    SCRIPT_ROOMX,
    SCRIPT_ROOMY,
    SCRIPT_ROOMW,
    SCRIPT_ROOMH,
    SCRIPT_MAPW,
    SCRIPT_MAPH,
    SCRIPT_VIEWX = 9,
    SCRIPT_VIEWY = 10,
    SCRIPT_PAUSE = 11,
    SCRIPT_INVENTORY = 50,
    SCRIPT_USER = 64,
    SCRIPT_COVER = 66,
    SCRIPT_RESTART = 240
};

enum game_command { COMMAND_START = 1, COMMAND_EXIT, COMMAND_REFRESH };

static void text_panel(struct diz_action *action, const char *text)
{
    action->panel = DIZ_PANEL_MESSAGE;
    action->redraw = 1;
    strncpy(action->text, text ? text : "", sizeof(action->text) - 1);
    action->text[sizeof(action->text) - 1] = 0;
}

static int number_arg(int argc, const struct gs_value *args, int index, int *value)
{
    if (index >= argc || args[index].type != GS_INT)
        return 0;
    *value = args[index].data.integer;
    return 1;
}

static int in_room(const struct diz_action *action, const struct diz_brush *object)
{
    const long *data = object->data;
    long left = action->room_x * action->map->room_width;
    long top = action->room_y * action->map->room_height;
    long x = data[BRUSH_X], y = data[BRUSH_Y];

    return x < left + action->map->room_width && y < top + action->map->room_height &&
           x + data[BRUSH_W] > left && y + data[BRUSH_H] > top;
}

static int present_index(const struct diz_action *action, int slot)
{
    size_t i;
    int count = 0;
    for (i = 0; i < action->map->object_count; ++i) {
        if (!in_room(action, &action->map->objects[i]))
            continue;
        if (count++ == slot)
            return i;
    }
    return slot < 0 ? count : -1;
}

static int object_api(struct diz_action *action, const char *name, int argc,
                      const struct gs_value *args, struct gs_value *result)
{
    struct diz_map *map = action->map;
    int object = !strncmp(name, "Obj", 3);
    struct diz_brush *list = object ? map->objects : map->brushes, *target;
    size_t count = object ? map->object_count : map->brush_count;
    const char *method = name + (object ? 3 : 5);
    int index, field, value;

    if (!strcmp(method, "Count")) {
        *result = gs_value_int(count);
        return 1;
    }
    if (object && !strcmp(method, "PresentCount")) {
        *result = gs_value_int(present_index(action, -1));
        return 1;
    }
    if (!strcmp(method, "Find")) {
        if (!number_arg(argc, args, 0, &value))
            return -1;
        target = diz_map_find(list, count, value);
        *result = gs_value_int(target ? (int)(target - list) : -1);
        return 1;
    }
    if (object && !strcmp(method, "PresentGather"))
        return 1;
    if (strcmp(method, "Get") && strcmp(method, "Set") && strcmp(method, "GetName") &&
        strcmp(method, "SetName") && strcmp(method, "Present") && strcmp(method, "PresentIdx"))
        return 0;
    if (!number_arg(argc, args, 0, &index))
        return -1;
    if (object && !strcmp(method, "PresentIdx")) {
        *result = gs_value_int(index < 0 ? -1 : present_index(action, index));
        return 1;
    }
    if (index < 0 || (size_t)index >= count) {
        if (object && !strcmp(method, "GetName"))
            return gs_value_string(result, "") ? 1 : -1;
        return -1;
    }
    if (object && !strcmp(method, "Present"))
        return 1;
    if (object && !strcmp(method, "GetName"))
        return gs_value_string(result, map->object_names[index]) ? 1 : -1;
    if (object && !strcmp(method, "SetName") && argc == 2 && args[1].type == GS_STR) {
        if (!diz_map_set_name(&map->object_names[index], args[1].data.string))
            return -1;
        ++action->object_name_revision;
        return 1;
    }
    if (!number_arg(argc, args, 1, &field) || field < 0 || field >= BRUSH_MAX)
        return -1;
    if (!strcmp(method, "Get")) {
        *result = gs_value_int(list[index].data[field]);
        return 1;
    }
    if (!strcmp(method, "Set") && number_arg(argc, args, 2, &value)) {
        if (list[index].data[field] != value) {
            list[index].data[field] = value;
            /* Static brushes contribute to both cached room surfaces, including
               changes made before a GS script yields. */
            if (!object) {
                action->brushes_changed = 1;
                action->refresh = 1;
            } else if (field >= BRUSH_X && field <= BRUSH_H) {
                ++action->object_bounds_revision;
            } else if (field == BRUSH_ID) {
                ++action->object_id_revision;
            }
        }
        return 1;
    }
    return 0;
}

static int read_game(const struct diz_action *action, int field)
{
    switch (field) {
    case SCRIPT_FPS:
        return 36;
    case SCRIPT_KEYS:
        return action->keys;
    case SCRIPT_KEYSHIT:
        return action->keyhit;
    case SCRIPT_ROOMX:
        return action->room_x;
    case SCRIPT_ROOMY:
        return action->room_y;
    case SCRIPT_ROOMW:
        return action->map->room_width;
    case SCRIPT_ROOMH:
        return action->map->room_height;
    case SCRIPT_MAPW:
        return action->map->width;
    case SCRIPT_MAPH:
        return action->map->height;
    }
    return action->game[field];
}

static int inventory_count(const struct diz_action *action)
{
    int i;
    for (i = SCRIPT_INVENTORY; i < SCRIPT_USER && action->game[i] >= 0 &&
         (size_t)action->game[i] < action->map->object_count; ++i)
        ;
    return i - SCRIPT_INVENTORY;
}

static void inventory_text(struct diz_action *action)
{
    int index = action->game[SCRIPT_INVENTORY + action->selection];
    const char *name = action->map->object_names[index];
    if (name)
        sprintf(action->text, "INVENTORY %d/%d\n%.120s", action->selection + 1,
                inventory_count(action), name);
    else
        sprintf(action->text, "INVENTORY %d/%d\nITEM %ld", action->selection + 1,
                inventory_count(action), action->map->objects[index].data[BRUSH_ID]);
}

static int open_inventory(struct diz_action *action, struct gs_value *result)
{
    *result = gs_value_int(-1);
    action->redraw = 1;
    if (!inventory_count(action)) {
        text_panel(action, "NO ITEMS IN INVENTORY");
    } else {
        action->panel = DIZ_PANEL_INVENTORY;
        action->selection = 0;
        inventory_text(action);
    }
    return 2;
}

#define SCRIPT_DISK_PATH_SIZE (DIZ_SAVE_PREFIX_SIZE + 16)

struct diz_script_file {
    struct diz_script_file *next;
    unsigned char *bytes;
    unsigned long length, position;
    FILE *disk;
    int write, failed;
    char path[SCRIPT_DISK_PATH_SIZE], temporary[SCRIPT_DISK_PATH_SIZE],
        backup[SCRIPT_DISK_PATH_SIZE];
};

static int script_disk_paths(const struct diz_action *action, const char *name, char *path,
                             char *temporary, char *backup)
{
    char stem[9];
    const char *extension;
#ifdef __QDOS__
    const char separator = '_';
#else
    const char separator = '.';
#endif

    if (!name)
        return 0;
    if (!strncmp(name, "save", 4) && name[4] >= '1' && name[4] <= '3' &&
        !strcmp(name + 5, ".gam")) {
        memcpy(stem, name, 5);
        stem[5] = 0;
        extension = "gam";
    } else if (!strcmp(name, "btd_best.txt") || !strcmp(name, "bdi_best.txt")) {
        memcpy(stem, name, 8);
        stem[8] = 0;
        extension = "txt";
    } else {
        return 0;
    }
    sprintf(path, "%s%s%c%s", action->save_prefix, stem, separator, extension);
    sprintf(temporary, "%s%s%ctmp", action->save_prefix, stem, separator);
    sprintf(backup, "%s%s%cbak", action->save_prefix, stem, separator);
    return 1;
}

static int close_script_file(struct diz_script_file *file, int commit)
{
    FILE *old;
    int ok = 1, existed = 0;
    if (file->disk) {
        ok = fclose(file->disk) == 0 && !file->failed;
        file->disk = NULL;
        if (file->write) {
            if (ok && commit) {
                old = fopen(file->path, "rb");
                if (old) {
                    fclose(old);
                    existed = 1;
                    /* Leave the previous save recoverable if replacement fails. */
                    ok = rename(file->path, file->backup) == 0;
                }
                if (ok && rename(file->temporary, file->path)) {
                    ok = 0;
                    if (existed)
                        rename(file->backup, file->path);
                } else if (ok && existed) {
                    remove(file->backup);
                }
            }
            if (!ok || !commit)
                remove(file->temporary);
        }
    }
    free(file->bytes);
    file->bytes = NULL;
    return ok;
}

static int read_script_text(struct diz_script_file *file, struct gs_value *target)
{
    char *line = NULL, *grown;
    size_t length = 0, capacity = 0;
    int c, ok;

    if (!file->disk) {
        unsigned long start = file->position, end = start;
        if (start == file->length)
            return 0;
        while (end < file->length && file->bytes[end] != '\n')
            ++end;
        length = end - start;
        if (length && file->bytes[end - 1] == '\r')
            --length;
        gs_value_clear(target);
        ok = gs_value_string_n(target, (char *)file->bytes + start, length);
        file->position = end < file->length ? end + 1 : end;
        return ok ? 1 : -1;
    }

    while ((c = fgetc(file->disk)) != EOF && c != '\n') {
        if (length == capacity) {
            if (capacity >= 65536) {
                free(line);
                return -1;
            }
            capacity = capacity ? capacity * 2 : 64;
            grown = realloc(line, capacity);
            if (!grown) {
                free(line);
                return -1;
            }
            line = grown;
        }
        line[length++] = c;
    }
    if (c == EOF && !length) {
        free(line);
        return 0;
    }
    if (length && line[length - 1] == '\r')
        --length;
    gs_value_clear(target);
    ok = gs_value_string_n(target, line ? line : "", length);
    free(line);
    return ok ? 1 : -1;
}

static int file_api(struct diz_action *action, const char *name, int argc,
                    const struct gs_value *args, struct gs_value *result)
{
    struct diz_script_file *file;
    struct pak_entry entry;
    struct gs_value *target;
    unsigned char bytes[4];
    unsigned int value;
    int mode, handle, status;
    int read_text = !strcmp(name, "gs_filereadtext");
    int read_int = !strcmp(name, "gs_filereadint");
    int write_text = !strcmp(name, "gs_filewritetext");
    int write_int = !strcmp(name, "gs_filewriteint");

    if (!strcmp(name, "gs_fileopen") || !strcmp(name, "gs_fileinfo")) {
        char path[SCRIPT_DISK_PATH_SIZE], temporary[SCRIPT_DISK_PATH_SIZE],
            backup[SCRIPT_DISK_PATH_SIZE];
        int info = !strcmp(name, "gs_fileinfo");
        int save;

        mode = 0;
        if (argc < 1 || args[0].type != GS_STR ||
            (!info && (!number_arg(argc, args, 1, &mode) || (mode != 0 && mode != 1))))
            return -1;
        save = script_disk_paths(action, args[0].data.string, path, temporary, backup);
        if (info) {
            FILE *probe = save ? fopen(path, "rb") : NULL;
            int exists = probe != NULL;
            if (probe)
                fclose(probe);
            return gs_value_string(result, exists ? "    SAVED GAME" : NULL) ? 1 : -1;
        }

        result->type = GS_PTR;
        if (!args[0].data.string)
            return 1;
        file = calloc(1, sizeof(*file));
        if (!file)
            return -1;
        if (save) {
            strcpy(file->path, path);
            strcpy(file->temporary, temporary);
            strcpy(file->backup, backup);
            file->write = mode;
            file->disk = fopen(mode ? temporary : path, mode ? "wb" : "rb");
        } else if (mode == 0 && pak_find(action->pak, args[0].data.string, &entry) &&
                   !pak_read(action->pak, &entry, &file->bytes)) {
            file->length = entry.size;
        }
        if (!file->disk && !file->bytes) {
            free(file);
            return 1;
        }
        file->next = action->files;
        action->files = file;
        result->data.pointer = file;
        return 1;
    }
    if (!strcmp(name, "gs_fileclose"))
        handle = 0;
    else if (read_text || read_int || write_text || write_int)
        handle = 1;
    else
        return 0;
    if (argc <= handle || args[handle].type != GS_PTR)
        return -1;
    for (file = action->files; file; file = file->next)
        if (file == args[handle].data.pointer)
            break;
    *result = gs_value_int(0);
    if (!file || (!file->bytes && !file->disk))
        return 1;
    if (!handle) {
        if (!close_script_file(file, 1))
            return -1;
    } else if (write_text || write_int) {
        if (!file->disk || !file->write)
            return -1;
        if (write_text && args[0].type == GS_STR) {
            const char *text = args[0].data.string;
            if ((text && fputs(text, file->disk) == EOF) || fputs("\r\n", file->disk) == EOF)
                file->failed = 1;
        } else if (write_int && args[0].type == GS_INT) {
            value = args[0].data.integer;
            bytes[0] = value;
            bytes[1] = value >> 8;
            bytes[2] = value >> 16;
            bytes[3] = value >> 24;
            if (fwrite(bytes, 1, sizeof(bytes), file->disk) != sizeof(bytes))
                file->failed = 1;
        } else {
            return -1;
        }
        if (file->failed)
            return 1;
    } else {
        target = gs_value_referent(&args[0]);
        if (!target || file->write)
            return -1;
        if (read_text) {
            status = read_script_text(file, target);
            if (status <= 0)
                return status ? -1 : 1;
        } else {
            if (file->disk) {
                if (fread(bytes, 1, sizeof(bytes), file->disk) != sizeof(bytes))
                    return 1;
            } else {
                if (file->length - file->position < sizeof(bytes))
                    return 1;
                memcpy(bytes, file->bytes + file->position, sizeof(bytes));
                file->position += sizeof(bytes);
            }
            value = (unsigned int)bytes[0] | (unsigned int)bytes[1] << 8 |
                    (unsigned int)bytes[2] << 16 | (unsigned int)bytes[3] << 24;
            gs_value_clear(target);
            *target = gs_value_int(value);
        }
    }
    *result = gs_value_int(1);
    return 1;
}

/* Range-reduced series for screen shake, since the QDOS toolchain has no libm. */
static double wave(double angle)
{
    double square;
    if (!(angle > -6000000000.0 && angle < 6000000000.0))
        return 0;
    angle -= (long)(angle / 6.283185307179586) * 6.283185307179586;
    if (angle > 3.141592653589793)
        angle -= 6.283185307179586;
    if (angle < -3.141592653589793)
        angle += 6.283185307179586;
    if (angle > 1.570796326794897)
        angle = 3.141592653589793 - angle;
    if (angle < -1.570796326794897)
        angle = -3.141592653589793 - angle;
    square = angle * angle;
    return angle * (1 - square / 6 + square * square / 120 - square * square * square / 5040);
}

static size_t plain_text(char *out, size_t limit, const char *text)
{
    size_t length = 0;
    while (*text && length < limit) {
        if (*text == '{') {
            const char *end = strchr(text, '}');
            if (end) {
                text = end + 1;
                continue;
            }
        }
        out[length++] = *text++;
    }
    out[length] = 0;
    return length;
}

static void refresh_dialog(struct diz_action *action)
{
    const char *text, *chosen, *end, *title_end;
    char title[60], selected[96];
    size_t length;

    if (action->panel == DIZ_PANEL_MESSAGE || action->panel == DIZ_PANEL_INVENTORY)
        return;
    action->redraw = 1;
    if (!action->dialog_count) {
        action->panel = DIZ_PANEL_NONE;
        return;
    }
    action->panel = DIZ_PANEL_SCRIPT;
    if (action->hud_measure)
        return;
    text = action->dialogs[action->dialog_count - 1].text;
    if (!text) {
        action->text[0] = 0;
        return;
    }
    chosen = strstr(text, "{f:1}");
    end = chosen ? strstr(chosen + 5, "{f:0}") : NULL;
    if (!end) {
        plain_text(action->text, sizeof(action->text) - 1, text);
        return;
    }
    plain_text(title, sizeof(title) - 1, text);
    title_end = strchr(title, '\n');
    length = title_end ? (size_t)(title_end - title) : strlen(title);
    title[length] = 0;
    length = end - (chosen + 5);
    if (length >= sizeof(selected))
        length = sizeof(selected) - 1;
    memcpy(selected, chosen + 5, length);
    selected[length] = 0;
    sprintf(action->text, "%s\n> %s", title, selected);
}

static void pop_dialog(struct diz_action *action)
{
    struct diz_script_dialog *dialog;
    if (!action->dialog_count)
        return;
    dialog = &action->dialogs[--action->dialog_count];
    free(dialog->text);
    memset(dialog, 0, sizeof(*dialog));
    refresh_dialog(action);
}

static int dialog_api(struct diz_action *action, const char *name, int argc,
                      const struct gs_value *args, struct gs_value *result)
{
    struct diz_script_dialog *dialog;
    int index, field, value;
    if (!strcmp(name, "DlgCount")) {
        *result = gs_value_int(action->dialog_count);
        return 1;
    }
    if (!strcmp(name, "DlgPopAll")) {
        while (action->dialog_count)
            pop_dialog(action);
        return 1;
    }
    if (!strcmp(name, "DlgPop")) {
        pop_dialog(action);
        return 1;
    }
    if (!strcmp(name, "DlgPush")) {
        if (action->dialog_count == sizeof(action->dialogs) / sizeof(action->dialogs[0]))
            return -1;
        ++action->dialog_count;
        return 1;
    }
    if (!number_arg(argc, args, 0, &index) || index < 0 || index >= action->dialog_count)
        return -1;
    dialog = &action->dialogs[index];
    if (!strcmp(name, "DlgGetText"))
        return gs_value_string(result, dialog->text) ? 1 : -1;
    if (!strcmp(name, "DlgSetText") && argc == 2 && args[1].type == GS_STR) {
        char *text = NULL;
        if (args[1].data.string) {
            text = malloc(strlen(args[1].data.string) + 1);
            if (!text)
                return -1;
            strcpy(text, args[1].data.string);
        }
        free(dialog->text);
        dialog->text = text;
        refresh_dialog(action);
        return 1;
    }
    if (!number_arg(argc, args, 1, &field) || field < 0 || field >= 16)
        return -1;
    if (!strcmp(name, "DlgGet")) {
        *result = gs_value_int(dialog->fields[field]);
        return 1;
    }
    if (!strcmp(name, "DlgSet") && number_arg(argc, args, 2, &value)) {
        dialog->fields[field] = value;
        return 1;
    }
    return -1;
}

static int text_extent(const struct diz_action *action, const char *name, int argc,
                       const struct gs_value *args, struct gs_value *result)
{
    const char *cursor, *end;
    int width = 0, longest = 0, height = 1;
    if (argc != 1 || args[0].type != GS_STR)
        return -1;
    cursor = args[0].data.string;
    if (action->hud_measure) {
        action->hud_measure(action->hud_context, cursor, &width, &height);
        *result = gs_value_int(!strcmp(name, "HudGetTextWidth") ? width : height);
        return 1;
    }
    if (cursor) {
        while (*cursor) {
            if (*cursor == '{' && (end = strchr(cursor, '}')) != NULL) {
                cursor = end + 1;
                continue;
            }
            if (*cursor++ == '\n') {
                ++height;
                width = 0;
            } else if (++width > longest) {
                longest = width;
            }
        }
    }
    *result = gs_value_int(!strcmp(name, "HudGetTextWidth") ? longest * 8 : height * 8);
    return 1;
}

static int player_box(struct diz_action *action, int argc, const struct gs_value *args,
                      int world_coordinates)
{
    struct gs_value *refs[4];
    const int *data = action->player->data;
    int x = data[P_X], y = data[P_Y], i;

    if (argc != 4)
        return -1;
    for (i = 0; i < 4; ++i) {
        refs[i] = gs_value_referent(&args[i]);
        if (!refs[i] || refs[i]->type != GS_INT)
            return -1;
    }
    if (!world_coordinates) {
        x -= action->room_x * action->map->room_width;
        y -= action->room_y * action->map->room_height;
    }
    refs[0]->data.integer = x - data[P_W] / 2;
    refs[1]->data.integer = y - data[P_H] / 2;
    refs[2]->data.integer = x + data[P_W] / 2;
    refs[3]->data.integer = y + data[P_H] / 2;
    return 1;
}

static int material_query(struct diz_action *action, const char *name, int argc,
                          const struct gs_value *args, struct gs_value *result)
{
    struct diz_player_world *world = action->world;
    int x1, y1, x2, y2, x, y, material, direction = 0, hard = 1;
    int width, height, row, by_size, scan, free_only, density_only;
    unsigned int mask = 0;

    by_size = !strcmp(name, "MaterialRead");
    density_only = !strcmp(name, "MaterialDensityRead");
    free_only = !strcmp(name, "MaterialCheckFree");
    scan = !strcmp(name, "MaterialGetFreeDist");
    if (!world || !world->material_at || !number_arg(argc, args, 0, &x1) ||
        !number_arg(argc, args, 1, &y1) || !number_arg(argc, args, 2, &x2) ||
        !number_arg(argc, args, 3, &y2))
        return -1;
    if (scan && (!number_arg(argc, args, 4, &direction) || !number_arg(argc, args, 5, &hard) ||
                 direction < 0 || direction > 1))
        return -1;
    if (x1 < -4096 || x1 > 4096 || x2 < -4096 || x2 > 4096 || y1 < -4096 || y1 > 4096 ||
        y2 < -4096 || y2 > 4096)
        return -1;

    width = by_size || density_only ? x2 : x2 - x1;
    height = by_size || density_only ? y2 : y2 - y1;
    if (width > 1024 || height > 1024)
        return -1;
    if (height < 0)
        height = 0;
    for (row = 0; row < height; ++row) {
        y = y1 + (direction ? height - 1 - row : row);
        for (x = x1; x < x1 + width; ++x) {
            material = world->material_at(world->context, x, y) & 31;
            if (by_size)
                mask |= 1U << material;
            else if (density_only)
                mask |= 1U << (world->density[material] & 31);
            else if (hard ? world->density[material] == DIZ_MATERIAL_HARD
                          : world->density[material] != DIZ_MATERIAL_VOID) {
                *result = gs_value_int(scan ? row : 0);
                return 1;
            }
        }
    }
    *result = gs_value_int(scan ? height : free_only ? 1 : (int)mask);
    return 1;
}

static int collider_snap(struct diz_action *action, int argc, const struct gs_value *args,
                         struct gs_value *result)
{
    struct diz_player_world *world = action->world;
    int x1, y1, x2, y2, distance = 0;
    size_t i;

    if (!world || !number_arg(argc, args, 0, &x1) || !number_arg(argc, args, 1, &y1) ||
        !number_arg(argc, args, 2, &x2) || !number_arg(argc, args, 3, &y2))
        return -1;
    for (i = 0; i < world->collider_count; ++i) {
        const long *obj = action->map->objects[world->colliders[i]].data;
        if (obj[BRUSH_DISABLE] || !(obj[BRUSH_COLLIDER] & COLLIDER_HARD) ||
            x2 <= obj[BRUSH_X] || x1 >= obj[BRUSH_X] + obj[BRUSH_W])
            continue;
        if (y1 <= obj[BRUSH_Y] && obj[BRUSH_Y] < y2 && y2 - obj[BRUSH_Y] > distance)
            distance = y2 - obj[BRUSH_Y];
    }
    *result = gs_value_int(distance);
    return 1;
}

static int native_call(void *context, const char *name, int argc, const struct gs_value *args,
                       struct gs_value *result)
{
    struct diz_action *action = context;
    int a, b, c, index;
    struct diz_room *room;

    if (!strcmp(name, "PlayerGet") || !strcmp(name, "PlayerSet")) {
        if (!number_arg(argc, args, 0, &a) || a < 0 || a >= P_MAX)
            return -1;
        if (!strcmp(name, "PlayerGet"))
            *result = gs_value_int(action->player->data[a]);
        else if (number_arg(argc, args, 1, &b))
            action->player->data[a] = b;
        else
            return -1;
        return 1;
    }
    if (!strcmp(name, "GameFrame")) {
        *result = gs_value_int(action->frame);
        return 1;
    }
    if (!strcmp(name, "GameGet") || !strcmp(name, "GameSet")) {
        if (!number_arg(argc, args, 0, &a) || a < 0 || a >= 256)
            return -1;
        if (!strcmp(name, "GameGet"))
            *result = gs_value_int(read_game(action, a));
        else if (number_arg(argc, args, 1, &b)) {
            action->game[a] = b;
            if (a == SCRIPT_KEYS)
                action->keys = b;
            if (a == SCRIPT_KEYSHIT)
                action->keyhit = b;
        } else
            return -1;
        return 1;
    }
    if (!strncmp(name, "Dlg", 3))
        return dialog_api(action, name, argc, args, result);
    if (!strcmp(name, "HudFont") || !strcmp(name, "HudShader"))
        return 1;
    if (!strcmp(name, "HudColor")) {
        if (!number_arg(argc, args, 0, &a))
            return -1;
        action->hud_color = (unsigned int)a;
        return 1;
    }
    if (!strcmp(name, "HudDrawTile")) {
        int tile[11];
        for (index = 0; index < 11; ++index)
            if (!number_arg(argc, args, index, &tile[index]))
                return -1;
        if (action->hud_tile)
            action->hud_tile(action->hud_context, tile, action->hud_color);
        return 1;
    }
    if (!strcmp(name, "HudDrawText")) {
        int text_args[6];
        if (argc != 7 || args[5].type != GS_STR)
            return -1;
        for (index = 0; index < 5; ++index)
            if (!number_arg(argc, args, index, &text_args[index]))
                return -1;
        if (!number_arg(argc, args, 6, &text_args[5]))
            return -1;
        if (action->hud_text)
            action->hud_text(action->hud_context, text_args, args[5].data.string,
                             action->hud_color);
        return 1;
    }
    if (!strcmp(name, "HudGetTextWidth") || !strcmp(name, "HudGetTextHeight"))
        return text_extent(action, name, argc, args, result);
    if (!strcmp(name, "print") || !strcmp(name, "println"))
        return 1; /* Script debug console output has no game effect. */
    if (!strcmp(name, "DebugData"))
        return argc == 2 && args[0].type == GS_INT && args[1].type == GS_STR ? 1 : -1;
    if (!strcmp(name, "GameSetName"))
        return 1;
    if (!strncmp(name, "gs_file", 7))
        return file_api(action, name, argc, args, result);
    if (!strncmp(name, "Obj", 3) || !strncmp(name, "Brush", 5))
        return object_api(action, name, argc, args, result);
    if (!action->hud_measure) {
        if (!strcmp(name, "MessagePop"))
            return 1;
        if (!strcmp(name, "Message") || !strcmp(name, "Message0") ||
            !strcmp(name, "Message1") || !strcmp(name, "Message2") ||
            !strcmp(name, "MessageNext") || !strcmp(name, "OpenDialogMessage")) {
            index = !strcmp(name, "OpenDialogMessage") || !strcmp(name, "MessageNext") ? 0 : 2;
            if (index >= argc || args[index].type != GS_STR)
                return -1;
            text_panel(action, args[index].data.string);
            if (args[index].data.string)
                plain_text(action->text, sizeof(action->text) - 1, args[index].data.string);
            return 2;
        }
        if (!strcmp(name, "OpenDialogInventory"))
            return open_inventory(action, result);
    }
    if (!strcmp(name, "RoomGet") || !strcmp(name, "RoomSet") || !strcmp(name, "RoomGetName") ||
        !strcmp(name, "RoomSetName")) {
        if (!number_arg(argc, args, 0, &a) || !number_arg(argc, args, 1, &b))
            return -1;
        room = diz_map_room(action->map, a, b);
        if (!strcmp(name, "RoomGetName"))
            return gs_value_string(result, room ? room->name : NULL) ? 1 : -1;
        if (!strcmp(name, "RoomSetName"))
            return room && argc == 3 && args[2].type == GS_STR &&
                           diz_map_set_name(&room->name, args[2].data.string)
                       ? 1
                       : -1;
        if (!number_arg(argc, args, 2, &c) || c < 0 || c >= DIZ_ROOM_PROPERTIES)
            return -1;
        if (!strcmp(name, "RoomGet"))
            *result = gs_value_int(room ? room->properties[c] : 0);
        else if (room && number_arg(argc, args, 3, &index))
            room->properties[c] = index;
        else
            return -1;
        return 1;
    }
    if (!strcmp(name, "TileFind") || !strcmp(name, "TileGet")) {
        if (!number_arg(argc, args, 0, &a) || !action->world || !action->world->tile_frames)
            return -1;
        b = action->world->tile_frames(action->world->context, a);
        if (!strcmp(name, "TileFind"))
            *result = gs_value_int(b ? a : -1);
        else if (number_arg(argc, args, 1, &c) && (c == 0 || c == 3))
            *result = gs_value_int(c == 0 ? a : b);
        else
            return -1;
        return 1;
    }
    if (!strcmp(name, "PlayerMakeBB") || !strcmp(name, "PlayerMakeBBW"))
        return player_box(action, argc, args, !strcmp(name, "PlayerMakeBBW"));
    if (!strcmp(name, "ColliderSnapDistance"))
        return collider_snap(action, argc, args, result);
    if (!strcmp(name, "MaterialRead") || !strcmp(name, "MaterialDensityRead") ||
        !strcmp(name, "MaterialCheckFree") || !strcmp(name, "MaterialGetFreeDist"))
        return material_query(action, name, argc, args, result);
    if (!strcmp(name, "MaterialGetDensity") || !strcmp(name, "MaterialSetDensity") ||
        !strcmp(name, "MaterialGetColor") || !strcmp(name, "MaterialSetColor")) {
        if (!number_arg(argc, args, 0, &a) || a < 0 || a >= 32 || !action->world)
            return -1;
        if (!strcmp(name, "MaterialGetDensity"))
            *result = gs_value_int(action->world->density[a]);
        else if (!strcmp(name, "MaterialGetColor"))
            *result = gs_value_int(action->material_colors[a]);
        else if (!number_arg(argc, args, 1, &b))
            return -1;
        else if (!strcmp(name, "MaterialSetDensity"))
            action->world->density[a] = b;
        else
            action->material_colors[a] = b;
        return 1;
    }
    if (!strcmp(name, "ScrGetRunning") || !strcmp(name, "ScrGetRequest")) {
        *result =
            gs_value_int(!strcmp(name, "ScrGetRequest") ? action->requested : action->active);
        return 1;
    }
    if (!strcmp(name, "ScrRequest")) {
        if (!number_arg(argc, args, 0, &a))
            return -1;
        if (a >= 0 && action->active < 0)
            action->requested = a;
        return 1;
    }
    if (!strcmp(name, "ScrGetHandlerData") || !strcmp(name, "ScrSetHandlerData")) {
        if (!number_arg(argc, args, 0, &a) || a < 0 || a >= 2)
            return -1;
        if (!strcmp(name, "ScrGetHandlerData"))
            *result = gs_value_int(action->handler_data[a]);
        else if (number_arg(argc, args, 1, &b))
            action->handler_data[a] = b;
        else
            return -1;
        return 1;
    }
    if (!strcmp(name, "GameCommand")) {
        if (!number_arg(argc, args, 0, &a) || a < COMMAND_START || a > COMMAND_REFRESH)
            return -1;
        action->pending_command = a;
        return 1;
    }
    if (!strcmp(name, "gs_time")) {
        unsigned long ticks = (unsigned long)clock();
        *result = gs_value_int(ticks * (1000 / CLOCKS_PER_SEC));
        return 1;
    }
    if (!strcmp(name, "gs_srand")) {
        unsigned int seed = (unsigned int)time(NULL) ^ (unsigned int)clock();
        if (argc == 1 && number_arg(argc, args, 0, &a))
            seed = (unsigned int)a;
        srand(seed);
        return 1;
    }
    if (!strcmp(name, "gs_rand")) {
        a = 100;
        if (argc && !number_arg(argc, args, 0, &a))
            return -1;
        *result = gs_value_int(a > 0 ? (unsigned int)rand() % (unsigned int)a : 0);
        return 1;
    }
    if (!strcmp(name, "gs_floor") && argc == 1 && args[0].type == GS_FLT) {
        float value = args[0].data.real;
        /* Outside this range a single-precision value has no fraction. */
        if (value > -16777216.0f && value < 16777216.0f) {
            a = (int)value;
            value = a - (value < a);
        }
        result->type = GS_FLT;
        result->data.real = value;
        return 1;
    }
    if ((!strcmp(name, "gs_sin") || !strcmp(name, "gs_cos")) && argc == 1 &&
        args[0].type == GS_FLT) {
        result->type = GS_FLT;
        result->data.real =
            wave(args[0].data.real + (!strcmp(name, "gs_cos") ? 1.570796326794897 : 0));
        return 1;
    }
    if (!strcmp(name, "gs_abs") && argc == 1 && args[0].type == GS_INT) {
        a = args[0].data.integer;
        *result = gs_value_int(a == INT_MIN ? INT_MAX : abs(a));
        return 1;
    }
    if (!strcmp(name, "gs_inigetint") || !strcmp(name, "gs_inisetint")) {
        static const char *keys[][2] = {{"AUDIO", "volfx"},    {"AUDIO", "volmusic"},
                                        {"GAME", "music"},     {"GAME", "border"},
                                        {"ADVANCED", "cheat"}, {"LOCALIZATION", "language"}};
        struct gs_value *target;
        unsigned int present;
        if (argc != 4 || args[0].type != GS_STR || args[1].type != GS_STR ||
            args[2].type != GS_STR || !args[0].data.string || !args[1].data.string ||
            !args[2].data.string)
            return -1;
        for (index = 0; index < (int)(sizeof(keys) / sizeof(keys[0])); ++index)
            if (!strcmp(args[1].data.string, keys[index][0]) &&
                !strcmp(args[2].data.string, keys[index][1]))
                break;
        if (strcmp(args[0].data.string, "dizzy.ini") ||
            index == (int)(sizeof(keys) / sizeof(keys[0]))) {
            *result = gs_value_int(0);
            return 1;
        }
        present = action->ini_set & (1U << index);
        if (!strcmp(name, "gs_inigetint")) {
            target = gs_value_referent(&args[3]);
            if (!target || target->type != GS_INT)
                return -1;
            if (present) {
                target->data.integer = action->ini_values[index];
            } else if (index < 2 && action->audio) {
                target->data.integer = index == 0 ? action->audio->sample_volume :
                                                    action->audio->music_volume;
                present = 1;
            }
            *result = gs_value_int(present != 0);
        } else {
            if (!number_arg(argc, args, 3, &a))
                return -1;
            action->ini_values[index] = a;
            action->ini_set |= 1U << index;
            *result = gs_value_int(1);
        }
        return 1;
    }
    if (!strcmp(name, "MusicVolume") || !strcmp(name, "SampleVolume")) {
        if (!number_arg(argc, args, 0, &a))
            return -1;
        if (action->audio) {
            a = a < 0 ? 0 : a > 100 ? 100 : a;
            if (!strcmp(name, "MusicVolume"))
                action->audio->music_volume = a;
            else {
                action->audio->sample_volume = a;
                if (!a)
                    diz_audio_stop_sample(action->audio);
            }
            diz_audio_tick(action->audio, 0);
        }
        return 1;
    }
    if (!strcmp(name, "gs_shell")) {
        *result = gs_value_int(0);
        return 1;
    }
    if (!strcmp(name, "SamplePlay")) {
        /* Match the original API's result for missing samples. A failed
           preview sound should leave the options dialog running. */
        if (!number_arg(argc, args, 0, &a) ||
            (argc > 1 && args[1].type != GS_INT))
            *result = gs_value_int(-1);
        else
            *result = gs_value_int(diz_audio_sample(action->audio, a));
        return 1;
    }
    if (!strcmp(name, "SamplePlaying")) {
        if (!number_arg(argc, args, 0, &a))
            return -1;
        *result = gs_value_int(a == 0 && action->audio && action->audio->effect >= 0 ? 0 : -1);
        return 1;
    }
    if (!strcmp(name, "SampleStopAll") || !strcmp(name, "SampleStop")) {
        diz_audio_stop_sample(action->audio);
        return 1;
    }
    if (!strcmp(name, "MusicPlaying") || !strcmp(name, "MusicPosition")) {
        *result = gs_value_int(!strcmp(name, "MusicPlaying") ? action->music :
                              action->audio ? (int)action->audio->music_tick : 0);
        return 1;
    }
    if (!strcmp(name, "MusicPlay")) {
        if (!number_arg(argc, args, 0, &a))
            return -1;
        action->music = a;
        b = 0;
        number_arg(argc, args, 1, &b);
        diz_audio_music(action->audio, a, b);
        *result = gs_value_int(0);
        return 1;
    }
    if (!strcmp(name, "MusicStop") || !strcmp(name, "MusicFade")) {
        if (!strcmp(name, "MusicStop")) {
            action->music = -1;
            diz_audio_music(action->audio, -1, 0);
        }
        return 1;
    }
    return 0;
}

static int start_action(struct diz_action *action, int function)
{
    size_t bytes;
    if (function < 0)
        return 0;

    bytes = action->map->object_count * sizeof(*action->object_backup);
    if (bytes) {
        action->object_backup = malloc(bytes);
        if (!action->object_backup)
            return 0;
        memcpy(action->object_backup, action->map->objects, bytes);
    }
    bytes = action->map->brush_count * sizeof(*action->brush_backup);
    if (bytes) {
        action->brush_backup = malloc(bytes);
        if (!action->brush_backup) {
            free(action->object_backup);
            action->object_backup = NULL;
            return 0;
        }
        memcpy(action->brush_backup, action->map->brushes, bytes);
    }
    action->player_backup = *action->player;
    memcpy(action->game_backup, action->game, sizeof(action->game));
    action->active = gs_machine_start(action->machine, function, 0, NULL) ? function : -1;
    if (action->active < 0) {
        free(action->object_backup);
        free(action->brush_backup);
        action->object_backup = NULL;
        action->brush_backup = NULL;
    }
    return action->active >= 0;
}

static void clear_inventory_animation(struct diz_action *action)
{
    static const char *names[] = {"INV_DROPPEDFRAME", "INV_SCROLLPOS"};
    const struct gs_value *field;
    size_t i;

    for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        field = gs_program_global_value(action->program, names[i]);
        if (field && field->type == GS_INT && field->data.integer >= SCRIPT_INVENTORY &&
            field->data.integer < SCRIPT_USER)
            action->game[field->data.integer] = 0;
    }
}

int diz_action_init(struct diz_action *action, struct pak *pak, struct diz_map *map,
                    struct diz_player *player)
{
    int i;
    action->game[SCRIPT_VIEWX] = DIZ_HUD_VIEW_X;
    action->game[SCRIPT_VIEWY] = DIZ_HUD_VIEW_Y;
    action->map = map;
    action->pak = pak;
    action->player = player;
    action->requested = action->active = action->music = -1;
    /* Match HandlerGameStart's pause while QDOS loads the map directly. */
    action->game[SCRIPT_PAUSE] = 1;
    action->game[SCRIPT_RESTART] = 1;
    for (i = SCRIPT_INVENTORY; i < SCRIPT_USER; ++i)
        action->game[i] = -1;
    action->program = gs_program_read_cache(pak);
    if (!action->program) {
        action->program = gs_program_create();
        if (!action->program)
            return 0;
        if (!gs_program_register_game_constants(action->program) ||
            !gs_program_load(action->program, pak, "data/scripts/dizzy.gs")) {
            fprintf(stderr, "%s\n", gs_program_error(action->program));
            return 0;
        }
    }
    gs_program_apply_pak_fixes(action->program, pak);
    clear_inventory_animation(action);
    /* QDOS loads assets itself, so Underground's GameStartLoad never sets this default. */
    gs_program_set_global_int(action->program, "G_CHEAT", 0);
    action->machine = gs_machine_create(action->program, native_call, action);
    action->events = gs_machine_create(action->program, native_call, action);
    if (!action->machine || !action->events)
        return 0;
    diz_action_event(action, "ObjectsSetNames");
    diz_action_event(action, "RoomsSetNames");
    return 1;
}

void diz_action_clear(struct diz_action *action)
{
    while (action->dialog_count)
        pop_dialog(action);
    while (action->files) {
        struct diz_script_file *file = action->files;
        action->files = file->next;
        close_script_file(file, 0);
        free(file);
    }
    gs_machine_destroy(action->machine);
    gs_machine_destroy(action->events);
    gs_program_destroy(action->program);
    free(action->object_backup);
    free(action->brush_backup);
}

static void apply_command(struct diz_action *action)
{
    switch (action->pending_command) {
    case COMMAND_START:
        action->restart = 1;
        break;
    case COMMAND_EXIT:
        action->quit = 1;
        break;
    case COMMAND_REFRESH:
        action->refresh = 1;
        break;
    }
    action->pending_command = 0;
}

int diz_action_start(struct diz_action *action, const char *name)
{
    return action->active < 0 && start_action(action, gs_program_find(action->program, name));
}

int diz_action_cover(const struct diz_action *action)
{
    return action->game[SCRIPT_COVER] != 0;
}

int diz_action_paused(const struct diz_action *action)
{
    return action->game[SCRIPT_PAUSE] != 0;
}

int diz_action_event(struct diz_action *action, const char *name)
{
    unsigned int i;
    int index = gs_program_find(action->program, name);
    if (index < 0)
        return 0;
    if (!gs_machine_start(action->events, index, 0, NULL) ||
        gs_machine_run(action->events, 10000) != GS_FINISHED) {
        for (i = 0; i < action->failed_event_count; ++i)
            if (!strcmp(action->failed_events[i], name))
                break;
        if (i == action->failed_event_count && i < 16) {
            const char *error = gs_machine_error(action->events);
            fprintf(stderr, "%s: %s\n", name, *error ? error : "Unexpected suspension");
            action->failed_events[action->failed_event_count++] = name;
        }
        return 0;
    }
    if (action->active < 0)
        apply_command(action);
    return 1;
}

void diz_action_tick(struct diz_action *action)
{
    enum gs_result status;
    if (action->panel == DIZ_PANEL_MESSAGE || action->panel == DIZ_PANEL_INVENTORY)
        return;
    if (action->active < 0 && action->requested >= 0) {
        start_action(action, action->requested);
        action->requested = -1;
    }
    if (action->active < 0)
        return;
    status = gs_machine_run(action->machine, 10000);
    if (status == GS_SUSPENDED) {
        /* Title menus can request Exit and then yield back to their loop.
           The original engine handles the command before the next update. */
        if (action->pending_command == COMMAND_EXIT)
            apply_command(action);
        return;
    }
    if (status == GS_FAILED) {
        struct diz_script_file *file;
        for (file = action->files; file; file = file->next)
            close_script_file(file, 0);
        if (action->object_backup) {
            memcpy(action->map->objects, action->object_backup,
                   action->map->object_count * sizeof(*action->object_backup));
            ++action->object_bounds_revision;
            ++action->object_id_revision;
        }
        if (action->brush_backup)
            memcpy(action->map->brushes, action->brush_backup,
                   action->map->brush_count * sizeof(*action->brush_backup));
        *action->player = action->player_backup;
        memcpy(action->game, action->game_backup, sizeof(action->game));
        while (action->dialog_count)
            pop_dialog(action);
        text_panel(action, gs_machine_error(action->machine));
        action->refresh = 1;
    } else {
        apply_command(action);
    }
    action->pending_command = 0;
    action->active = -1;
    free(action->object_backup);
    free(action->brush_backup);
    action->object_backup = NULL;
    action->brush_backup = NULL;
}

void diz_action_input(struct diz_action *action, enum diz_action_key key)
{
    int count, index;
    if (action->panel == DIZ_PANEL_INVENTORY) {
        count = inventory_count(action);
        if (key == DIZ_ACTION_LEFT || key == DIZ_ACTION_RIGHT) {
            action->selection =
                (action->selection + count + (key == DIZ_ACTION_LEFT ? -1 : 1)) % count;
            inventory_text(action);
            action->redraw = 1;
            return;
        }
        index =
            key == DIZ_ACTION_ENTER ? action->game[SCRIPT_INVENTORY + action->selection] : -1;
        gs_machine_supply_int(action->machine, index);
        action->panel = DIZ_PANEL_NONE;
        refresh_dialog(action);
    } else if (action->panel == DIZ_PANEL_MESSAGE) {
        if (key != DIZ_ACTION_ENTER && key != DIZ_ACTION_CANCEL)
            return;
        action->panel = DIZ_PANEL_NONE;
        refresh_dialog(action);
    } else if (action->panel == DIZ_PANEL_NONE && action->active < 0) {
        if (key == DIZ_ACTION_ENTER && !diz_action_start(action, "Action"))
            text_panel(action, "COULD NOT START ACTION");
        if (key == DIZ_ACTION_CANCEL)
            diz_action_start(action, "OpenDialogGameMenu");
    }
    diz_action_tick(action);
}

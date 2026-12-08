#ifndef DIZZY_GS_RUNTIME_H
#define DIZZY_GS_RUNTIME_H

#include "frontend.h"
#include "pak.h"

struct gs_slot;

struct gs_value {
    int type;
    int size;
    union {
        int integer;
        float real;
        char *string;
        struct gs_slot **cells;
        void *pointer;
    } data;
};

struct gs_program;
struct gs_machine;

enum gs_result { GS_FINISHED, GS_SUSPENDED, GS_FAILED };

/* Return 0 for an unbound name, -1 for failure, 1 on success, or 2 to yield. */
typedef int (*gs_native)(void *context, const char *name, int argc,
                         const struct gs_value *argv, struct gs_value *result);

struct gs_program *gs_program_create(void);
void gs_program_destroy(struct gs_program *program);
int gs_program_register_game_constants(struct gs_program *program);
int gs_program_load(struct gs_program *program, const struct pak *pak, const char *path);
void gs_program_apply_pak_fixes(struct gs_program *program, struct pak *pak);
struct gs_program *gs_program_read_cache(struct pak *pak);
int gs_program_write_cache(const struct gs_program *program, struct pak *pak, FILE *file,
                           int native, unsigned int *blocks);
void gs_program_set_global_int(struct gs_program *program, const char *name, int value);
const char *gs_program_error(const struct gs_program *program);
int gs_program_find(const struct gs_program *program, const char *name);
const char *gs_program_function_name(const struct gs_program *program, int index);
const struct gs_value *gs_program_global_value(const struct gs_program *program, const char *name);
size_t gs_program_functions(const struct gs_program *program);

struct gs_machine *gs_machine_create(struct gs_program *program, gs_native native,
                                     void *context);
void gs_machine_destroy(struct gs_machine *machine);
int gs_machine_start(struct gs_machine *machine, int function, int argc,
                     const struct gs_value *argv);
int gs_machine_supply_int(struct gs_machine *machine, int value);
enum gs_result gs_machine_run(struct gs_machine *machine, unsigned long operations);
const char *gs_machine_error(const struct gs_machine *machine);
const struct gs_value *gs_machine_result(const struct gs_machine *machine);

struct gs_value *gs_value_referent(const struct gs_value *reference);
void gs_value_clear(struct gs_value *value);
struct gs_value gs_value_int(int value);
int gs_value_string_n(struct gs_value *value, const char *text, size_t length);
int gs_value_string(struct gs_value *value, const char *text);

#endif

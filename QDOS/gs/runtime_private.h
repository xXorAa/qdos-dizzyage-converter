#ifndef DIZZY_GS_RUNTIME_PRIVATE_H
#define DIZZY_GS_RUNTIME_PRIVATE_H

#include "runtime.h"

enum gs_internal_opcode {
    GS_INTERNAL_CALL = 64,
    GS_INTERNAL_LABEL,
    GS_INTERNAL_GOTO,
    GS_INTERNAL_BREAK,
    GS_INTERNAL_CONTINUE
};

struct gs_instruction {
    int opcode;
    int operand;
    union {
        const char *text;
        float real;
    } extra;
};

#define GS_NATIVE_LIMIT 24

struct gs_68000_code {
    unsigned char code[GS_NATIVE_LIMIT * 40 + 64];
    unsigned int size, instructions, inputs, outputs, peak;
};

struct gs_native_block {
    const unsigned char *entry;
    unsigned short instructions, inputs, outputs, peak;
};

struct gs_function {
    const char *name;
    struct gs_instruction *code;
    size_t count, capacity;
    const char **locals;
    unsigned short *native_index;
#ifdef __QDOS__
    unsigned char *entries;
    int entries_attempted;
#endif
    size_t local_count, local_capacity;
    int parameters, next_named;
};

struct gs_slot {
    struct gs_value value;
    size_t refs;
    int alive;
};

struct gs_global {
    const char *name;
    struct gs_slot *slot;
    int constant;
};

struct gs_program {
    struct gs_function *functions;
    size_t function_count, function_capacity;
    int function_buckets[257];
    struct gs_global **globals;
    size_t global_count, global_capacity;
    struct gs_source *sources;
    size_t source_count, source_capacity;
    unsigned char *bytecode;
    struct gs_native_block *native_blocks;
    size_t native_count, native_capacity;
    int native_enabled;
#ifdef __QDOS__
    int entry_cpu;
#endif
    char error[256];
};

int gs_68000_available(void);
int gs_emit_68000(const struct gs_function *fn, size_t pc, size_t globals,
                  struct gs_68000_code *out);
void gs_index_function(struct gs_program *program, size_t index);
int gs_grow(void **array, size_t *capacity, size_t needed, size_t item_size);
int gs_value_copy(struct gs_value *dst, const struct gs_value *src);
struct gs_slot *gs_slot_create(void);
void gs_slot_destroy(struct gs_slot *slot);
struct gs_value gs_slot_ref(struct gs_slot *slot);
int gs_value_table(struct gs_value *value, int size);

#endif

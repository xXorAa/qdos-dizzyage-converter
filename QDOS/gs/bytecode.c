#include "runtime_private.h"

#include <limits.h>
#include <stddef.h>
#include <zlib.h>
#ifdef __QDOS__
#include <qdos.h>
#endif

/* Bump the version when GS instruction or startup constant semantics change. */
#define BYTECODE_MAGIC "DIZGS002"
#define BYTECODE_LEGACY "DIZGS001"
#define BYTECODE_LIMIT (8UL * 1024 * 1024)

struct reader {
    const unsigned char *at, *end;
    int error;
};

static unsigned long word_at(const unsigned char *bytes)
{
    return ((unsigned long)bytes[0] << 24) | ((unsigned long)bytes[1] << 16) |
           ((unsigned long)bytes[2] << 8) | bytes[3];
}

static unsigned long read_word(struct reader *in)
{
    unsigned long value;

    if (in->end - in->at < 4) {
        in->error = 1;
        return 0;
    }
    value = word_at(in->at);
    in->at += 4;
    return value;
}

static int read_byte(struct reader *in)
{
    if (in->at == in->end) {
        in->error = 1;
        return 0;
    }
    return *in->at++;
}

static const char *read_text(struct reader *in)
{
    const unsigned char *start = in->at;
    const unsigned char *end = memchr(start, 0, in->end - start);

    if (!end) {
        in->error = 1;
        return NULL;
    }
    in->at = end + 1;
    return (const char *)start;
}

static int signed_word(unsigned long value)
{
    return value <= INT_MAX ? (int)value : -1 - (int)(0xffffffffUL - value);
}

static float float_word(unsigned long value)
{
    unsigned int bits = value;
    float result;
    memcpy(&result, &bits, sizeof(result));
    return result;
}

static int has_text(int opcode)
{
    return opcode == GSOP_PUSHSTR || opcode == GSOP_CAST || opcode == GS_INTERNAL_CALL;
}

static int read_globals(struct gs_program *program, struct reader *in, size_t count)
{
    program->globals = calloc(count, sizeof(*program->globals));
    if (!program->globals && count)
        return 0;
    while (program->global_count < count) {
        struct gs_global *global = calloc(1, sizeof(*global));
        struct gs_value *value;
        int type;

        if (!global)
            return 0;
        global->slot = gs_slot_create();
        if (!global->slot) {
            free(global);
            return 0;
        }
        program->globals[program->global_count++] = global;
        global->name = read_text(in);
        global->constant = read_byte(in);
        type = read_byte(in);
        if (in->error || !*global->name || global->constant > 1)
            return 0;
        value = &global->slot->value;
        value->type = type;
        switch (type) {
        case GS_INT:
            value->data.integer = signed_word(read_word(in));
            break;
        case GS_FLT:
            value->data.real = float_word(read_word(in));
            break;
        case GS_STR:
            if (read_byte(in) &&
                !gs_value_string(value, read_text(in)))
                return 0;
            break;
        case GS_NUL:
        case GS_TAB:
        case GS_PTR:
            break;
        default:
            return 0;
        }
        if (in->error)
            return 0;
    }
    program->global_capacity = count;
    return 1;
}

static int read_functions(struct gs_program *program, struct reader *in, size_t count)
{
    program->functions = calloc(count, sizeof(*program->functions));
    if (!program->functions)
        return 0;
    while (program->function_count < count) {
        size_t index = program->function_count++, i;
        struct gs_function *fn = &program->functions[index];
        unsigned long locals, parameters, length;

        fn->name = read_text(in);
        locals = read_word(in);
        parameters = read_word(in);
        length = read_word(in);
        if (in->error || !*fn->name || locals > INT_MAX || parameters > locals ||
            !length || length > (size_t)(in->end - in->at) / 5 ||
            length > (size_t)-1 / sizeof(*fn->code) ||
            gs_program_find(program, fn->name) >= 0)
            return 0;
        fn->local_count = locals;
        fn->parameters = parameters;
        fn->count = fn->capacity = length;
        fn->code = calloc(length, sizeof(*fn->code));
        if (!fn->code)
            return 0;
        for (i = 0; i < length; ++i) {
            struct gs_instruction *op = &fn->code[i];
            op->opcode = read_byte(in);
            op->operand = signed_word(read_word(in));
            if (op->opcode == GSOP_PUSHFLT)
                op->extra.real = float_word(read_word(in));
            else if (has_text(op->opcode) && read_byte(in))
                op->extra.text = read_text(in);

            if (in->error ||
                (op->opcode > GSOP_CPGE && op->opcode != GS_INTERNAL_CALL &&
                 op->opcode != GS_INTERNAL_LABEL) ||
                (op->opcode == GS_INTERNAL_CALL && !op->extra.text) ||
                (op->opcode == GSOP_PUSHLOC &&
                 (op->operand < 0 || (size_t)op->operand >= fn->local_count)) ||
                (op->opcode >= GSOP_JMP && op->opcode <= GSOP_JNZ &&
                 (op->operand < 0 || (size_t)op->operand >= length)))
                return 0;
        }
        gs_index_function(program, index);
    }
    program->function_capacity = count;
    return 1;
}

static void discard_native(struct gs_program *program)
{
    size_t i;
    for (i = 0; i < program->function_count; ++i) {
        free(program->functions[i].native_index);
        program->functions[i].native_index = NULL;
    }
    free(program->native_blocks);
    program->native_blocks = NULL;
    program->native_count = program->native_capacity = 0;
}

static int read_native(struct gs_program *program, struct reader *in, const unsigned char *base,
                       struct gs_68000_code *expected)
{
    while (in->at < in->end) {
        struct gs_function *fn;
        struct gs_native_block *block;
        unsigned long index = read_word(in);
        unsigned long pc = read_word(in);
        unsigned long size = read_word(in);
        if ((in->at - base) & 1)
            read_byte(in);
        if (in->error || index >= program->function_count ||
            size > (unsigned long)(in->end - in->at))
            return 0;
        fn = &program->functions[index];
        /* Native bytes are executable only if they exactly match the lowering
           of the validated bytecode, including all bounds and type guards. */
        if (!gs_emit_68000(fn, pc, program->global_count, expected) ||
            size != expected->size || memcmp(in->at, expected->code, size))
            return 0;
        if (!fn->native_index)
            fn->native_index = calloc(fn->count, sizeof(*fn->native_index));
        if (!fn->native_index || fn->native_index[pc] || program->native_count == 65535 ||
            !gs_grow((void **)&program->native_blocks, &program->native_capacity,
                     program->native_count + 1, sizeof(*block)))
            return 0;
        block = &program->native_blocks[program->native_count++];
        fn->native_index[pc] = program->native_count;
        block->entry = in->at;
        block->instructions = expected->instructions;
        block->inputs = expected->inputs;
        block->outputs = expected->outputs;
        block->peak = expected->peak;
        in->at += size;
    }
    return 1;
}

int gs_68000_available(void)
{
#ifdef __QDOS__
    char *system = NULL;
    long version;

    /* The original 68000/68008 has no instruction cache. On CPUs reported
       as newer, use bytecode until executable-buffer cache sync is supported. */
    mt_inf(&system, &version);
    return system && (unsigned char)system[0xa1] == 0 && sizeof(void *) == 4 &&
           sizeof(struct gs_value) == 12 && offsetof(struct gs_value, data) == 8 &&
           offsetof(struct gs_global, slot) == 4 && offsetof(struct gs_slot, value) == 0;
#else
    return 0;
#endif
}

struct gs_program *gs_program_read_cache(struct pak *pak)
{
    struct gs_program *program = NULL;
    struct reader in;
    unsigned char header[20], *bytes = NULL;
    unsigned long size, crc, globals, functions;
    long length;
    size_t path_length;
    int legacy;
    char *path;
    FILE *file;

    if (!pak->path || sizeof(float) != 4 || sizeof(int) != 4)
        return NULL;
    path_length = strlen(pak->path);
    path = malloc(path_length + sizeof("_gs"));
    if (!path)
        return NULL;
    memcpy(path, pak->path, path_length);
    memcpy(path + path_length, "_gs", sizeof("_gs"));
    file = fopen(path, "rb");
    free(path);
    if (!file)
        return NULL;
    if (fread(header, 1, sizeof(header), file) != sizeof(header) ||
        (memcmp(header, BYTECODE_MAGIC, 8) && memcmp(header, BYTECODE_LEGACY, 8)) ||
        fseek(file, 0, SEEK_END) ||
        (length = ftell(file)) < (long)sizeof(header) + 8 ||
        (unsigned long)length > BYTECODE_LIMIT || fseek(file, sizeof(header), SEEK_SET))
        goto done;
    crc = pak_fingerprint(pak, &size);
    if (!size || size != word_at(header + 8) || crc != word_at(header + 12))
        goto done;
    length -= sizeof(header);
    bytes = malloc(length);
    if (!bytes || fread(bytes, 1, length, file) != (size_t)length ||
        crc32(0, bytes, length) != word_at(header + 16))
        goto done;
    in.at = bytes;
    in.end = bytes + length;
    in.error = 0;
    globals = read_word(&in);
    functions = read_word(&in);
    if (globals > (unsigned long)length / 4 || functions > (unsigned long)length / 18 ||
        !functions)
        goto done;
    program = gs_program_create();
    if (!program)
        goto done;
    if (!read_globals(program, &in, globals) || !read_functions(program, &in, functions)) {
        gs_program_destroy(program);
        program = NULL;
        goto done;
    }
    legacy = !memcmp(header, BYTECODE_LEGACY, 8);
    if (legacy && in.at != in.end) {
        gs_program_destroy(program);
        program = NULL;
        goto done;
    }
    if (!legacy && in.at != in.end && gs_68000_available()) {
        struct gs_68000_code *expected = malloc(sizeof(*expected));
        if (expected && read_native(program, &in, bytes, expected))
            program->native_enabled = 1;
        else
            discard_native(program);
        free(expected);
    }
    program->bytecode = bytes;
    bytes = NULL;

done:
    free(bytes);
    fclose(file);
    return program;
}

#ifndef __QDOS__
struct writer {
    FILE *file;
    unsigned long crc;
    int error;
};

static void write_data(struct writer *out, const void *bytes, size_t size)
{
    if (!out->error) {
        if (fwrite(bytes, 1, size, out->file) != size)
            out->error = 1;
        else
            out->crc = crc32(out->crc, bytes, size);
    }
}

static void write_word(struct writer *out, unsigned long value)
{
    unsigned char bytes[4];
    bytes[0] = value >> 24;
    bytes[1] = value >> 16;
    bytes[2] = value >> 8;
    bytes[3] = value;
    write_data(out, bytes, sizeof(bytes));
}

static void write_byte(struct writer *out, int value)
{
    unsigned char byte = value;
    write_data(out, &byte, 1);
}

static void write_text(struct writer *out, const char *text)
{
    write_data(out, text, strlen(text) + 1);
}

static void write_optional_text(struct writer *out, const char *text)
{
    write_byte(out, text != NULL);
    if (text)
        write_text(out, text);
}

static void write_float(struct writer *out, float value)
{
    unsigned int bits;
    memcpy(&bits, &value, sizeof(bits));
    write_word(out, bits);
}

int gs_program_write_cache(const struct gs_program *program, struct pak *pak, FILE *file,
                           int native, unsigned int *blocks)
{
    struct writer out;
    unsigned long size, crc, payload_crc;
    size_t i, j;
    long length;

    if (sizeof(float) != 4 || sizeof(int) != 4)
        return 0;
    *blocks = 0;
    out.file = file;
    out.crc = 0;
    out.error = 0;
    crc = pak_fingerprint(pak, &size);
    if (!size || size > 0xffffffffUL)
        return 0;
    write_data(&out, native ? BYTECODE_MAGIC : BYTECODE_LEGACY, 8);
    write_word(&out, size);
    write_word(&out, crc);
    write_word(&out, 0);
    out.crc = 0;
    write_word(&out, program->global_count);
    write_word(&out, program->function_count);
    for (i = 0; i < program->global_count; ++i) {
        const struct gs_global *global = program->globals[i];
        const struct gs_value *value = &global->slot->value;
        write_text(&out, global->name);
        write_byte(&out, global->constant);
        write_byte(&out, value->type);
        switch (value->type) {
        case GS_INT:
            write_word(&out, (unsigned int)value->data.integer);
            break;
        case GS_FLT:
            write_float(&out, value->data.real);
            break;
        case GS_STR:
            write_optional_text(&out, value->data.string);
            break;
        case GS_NUL:
        case GS_TAB:
        case GS_PTR:
            break;
        default:
            return 0;
        }
    }
    for (i = 0; i < program->function_count; ++i) {
        const struct gs_function *fn = &program->functions[i];
        write_text(&out, fn->name);
        write_word(&out, fn->local_count);
        write_word(&out, fn->parameters);
        write_word(&out, fn->count);
        for (j = 0; j < fn->count; ++j) {
            const struct gs_instruction *op = &fn->code[j];
            write_byte(&out, op->opcode);
            write_word(&out, (unsigned int)op->operand);
            if (op->opcode == GSOP_PUSHFLT)
                write_float(&out, op->extra.real);
            else if (has_text(op->opcode))
                write_optional_text(&out, op->extra.text);
        }
    }
    if (native) {
        struct gs_68000_code emitted;
        for (i = 0; i < program->function_count; ++i) {
            const struct gs_function *fn = &program->functions[i];
            for (j = 0; j < fn->count && *blocks < 65535U;) {
                if (!gs_emit_68000(fn, j, program->global_count, &emitted)) {
                    ++j;
                    continue;
                }
                write_word(&out, i);
                write_word(&out, j);
                write_word(&out, emitted.size);
                if (ftell(file) & 1)
                    write_byte(&out, 0);
                write_data(&out, emitted.code, emitted.size);
                j += emitted.instructions;
                ++*blocks;
            }
        }
    }
    length = ftell(file);
    if (out.error || length < 0 || (unsigned long)length > BYTECODE_LIMIT ||
        fseek(file, 16, SEEK_SET))
        return 0;
    payload_crc = out.crc;
    write_word(&out, payload_crc);
    return !out.error;
}
#endif

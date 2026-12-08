#include "runtime_private.h"

#include <limits.h>

struct compiler {
    struct gs_program *program;
    struct gs_function *function;
    const struct pak *pak;
    const char *path;
};

int gs_grow(void **array, size_t *capacity, size_t needed, size_t item_size)
{
    size_t next, limit = (size_t)-1 / item_size;
    void *grown;
    if (needed <= *capacity)
        return 1;
    if (needed > limit)
        return 0;
    next = *capacity ? *capacity + *capacity / 2 + 1 : 16;
    if (next < needed || next > limit)
        next = needed;
    grown = realloc(*array, next * item_size);
    if (!grown)
        return 0;
    *array = grown;
    *capacity = next;
    return 1;
}

static int compile_error(struct compiler *compiler, const gsNode *node, const char *message)
{
    sprintf(compiler->program->error, "%.104s:%d: %.112s", compiler->path,
            node ? node->m_line : 0, message);
    return 0;
}

struct gs_program *gs_program_create(void) { return calloc(1, sizeof(struct gs_program)); }

void gs_program_destroy(struct gs_program *program)
{
    size_t i;
    if (!program)
        return;
    for (i = 0; i < program->function_count; ++i) {
        free(program->functions[i].code);
        free(program->functions[i].locals);
        free(program->functions[i].native_index);
#ifdef __QDOS__
        free(program->functions[i].entries);
#endif
    }
    for (i = 0; i < program->global_count; ++i) {
        gs_slot_destroy(program->globals[i]->slot);
        free(program->globals[i]);
    }
    for (i = 0; i < program->source_count; ++i)
        gs_source_clear(&program->sources[i]);
    free(program->functions);
    free(program->globals);
    free(program->sources);
    free(program->bytecode);
    free(program->native_blocks);
    free(program);
}

const char *gs_program_error(const struct gs_program *program) { return program->error; }
size_t gs_program_functions(const struct gs_program *program)
{
    return program->function_count;
}

const char *gs_program_function_name(const struct gs_program *program, int index)
{
    return index >= 0 && (size_t)index < program->function_count ?
           program->functions[index].name : NULL;
}

static unsigned int function_bucket(const char *name)
{
    unsigned int hash = 0;
    while (*name)
        hash = hash * 31U + (unsigned char)*name++;
    return hash % 257U;
}

void gs_index_function(struct gs_program *program, size_t index)
{
    struct gs_function *fn = &program->functions[index];
    unsigned int bucket = function_bucket(fn->name);
    fn->next_named = program->function_buckets[bucket];
    program->function_buckets[bucket] = index + 1;
}

int gs_program_find(const struct gs_program *program, const char *name)
{
    int slot;
    for (slot = program->function_buckets[function_bucket(name)]; slot;
         slot = program->functions[slot - 1].next_named)
        if (!strcmp(name, program->functions[slot - 1].name))
            return slot - 1;
    return -1;
}

static int find_global(const struct gs_program *program, const char *name)
{
    size_t i;
    for (i = 0; i < program->global_count; ++i)
        if (!strcmp(name, program->globals[i]->name))
            return i;
    return -1;
}

const struct gs_value *gs_program_global_value(const struct gs_program *program, const char *name)
{
    int index = find_global(program, name);
    return index < 0 ? NULL : &program->globals[index]->slot->value;
}

void gs_program_set_global_int(struct gs_program *program, const char *name, int value)
{
    int index = find_global(program, name);
    struct gs_global *global;

    if (index < 0)
        return;
    global = program->globals[index];
    /* GS scripts can assign to names declared with #def. */
    if (global->slot->value.type == GS_INT)
        global->slot->value.data.integer = value;
}

static int emit(struct compiler *compiler, int opcode, int operand)
{
    struct gs_function *fn = compiler->function;
    struct gs_instruction *instruction;
    if (fn->count == INT_MAX ||
        !gs_grow((void **)&fn->code, &fn->capacity, fn->count + 1, sizeof(*fn->code)))
        return compile_error(compiler, NULL, "Out of memory generating code");
    instruction = &fn->code[fn->count++];
    instruction->opcode = opcode;
    instruction->operand = operand;
    instruction->extra.text = NULL;
    return 1;
}

static int emit_name(struct compiler *compiler, int opcode, int operand, const char *name)
{
    if (!emit(compiler, opcode, operand))
        return 0;
    compiler->function->code[compiler->function->count - 1].extra.text = name;
    return 1;
}

static int add_local(struct compiler *compiler, const char *name)
{
    struct gs_function *fn = compiler->function;
    if (fn->local_count == INT_MAX || !gs_grow((void **)&fn->locals, &fn->local_capacity,
                                               fn->local_count + 1, sizeof(*fn->locals))) {
        compile_error(compiler, NULL, "Out of memory defining local");
        return -1;
    }
    fn->locals[fn->local_count] = name;
    return fn->local_count++;
}

static int variable(struct compiler *compiler, const gsNode *node)
{
    struct gs_function *fn = compiler->function;
    size_t i;
    int index;

    for (i = 0; i < fn->local_count; ++i)
        if (!strcmp(node->m_str, fn->locals[i]))
            return emit(compiler, GSOP_PUSHLOC, i);
    index = find_global(compiler->program, node->m_str);
    if (index >= 0)
        return emit(compiler, GSOP_PUSHGLB, index);
    index = add_local(compiler, node->m_str);
    return index >= 0 && emit(compiler, GSOP_PUSHLOC, index);
}

static int expression(struct compiler *compiler, const gsNode *node);

static int arguments(struct compiler *compiler, const gsNode *node, int *count)
{
    *count = 0;
    for (; node; node = node->m_next) {
        if (!expression(compiler, node))
            return 0;
        ++*count;
    }
    return 1;
}

static int conditional(struct compiler *compiler, const gsNode *node, int statement);
static int statements(struct compiler *compiler, const gsNode *node);

static int expression(struct compiler *compiler, const gsNode *node)
{
    int count;
    const gsNode *a, *b;
    if (!node)
        return compile_error(compiler, node, "Missing expression");
    a = node->m_child[0];
    b = node->m_child[1];
    switch (node->m_type) {
    case GSNODE_CALL:
        if (!arguments(compiler, a, &count))
            return 0;
        if (!strcmp(node->m_str, "call"))
            return count ? emit(compiler, GSOP_CALL, count - 1)
                         : compile_error(compiler, node, "Missing dynamic call target");
        return emit_name(compiler, GS_INTERNAL_CALL, count, node->m_str);
    case GSNODE_OBJ:
        switch (node->m_data) {
        case GS_NUL:
            return emit(compiler, GSOP_PUSHNUL, 0);
        case GS_PTR:
            return emit(compiler, GSOP_PUSHPTR, 0);
        case GS_INT:
            return emit(compiler, GSOP_PUSHINT, node->m_int);
        case GS_FLT:
            if (!emit(compiler, GSOP_PUSHFLT, 0))
                return 0;
            compiler->function->code[compiler->function->count - 1].extra.real = node->m_flt;
            return 1;
        case GS_STR:
            return emit_name(compiler, GSOP_PUSHSTR, 0, node->m_str);
        case GS_TAB:
            return arguments(compiler, a, &count) && emit(compiler, GSOP_PUSHTAB, count);
        }
        break;
    case GSNODE_VAR:
        return node->m_str ? variable(compiler, node)
                           : expression(compiler, a) && emit(compiler, GSOP_VAR, 0);
    case GSNODE_IDX:
        return expression(compiler, a) && expression(compiler, b) &&
               emit(compiler, GSOP_IDX, 0);
    case GSNODE_NEW:
        return expression(compiler, a) && emit(compiler, GSOP_NEW, node->m_data);
    case GSNODE_CAST:
        return expression(compiler, a) &&
               emit_name(compiler, GSOP_CAST, node->m_data, node->m_str);
    case GSNODE_OP2:
        return expression(compiler, a) && expression(compiler, b) &&
               emit(compiler, node->m_data, 0);
    case GSNODE_OP1:
        return expression(compiler, a) && emit(compiler, node->m_data, 0);
    case GSNODE_IFEXP:
        return conditional(compiler, node, 0);
    }
    return compile_error(compiler, node, "Unsupported expression");
}

static int conditional(struct compiler *compiler, const gsNode *node, int statement)
{
    struct gs_function *fn = compiler->function;
    size_t skip, end;
    if (!expression(compiler, node->m_child[0]))
        return 0;
    skip = fn->count;
    if (!emit(compiler, GSOP_JZ, 0) || !(statement ? statements(compiler, node->m_child[1])
                                                   : expression(compiler, node->m_child[1])))
        return 0;
    if (node->m_child[2]) {
        end = fn->count;
        if (!emit(compiler, GSOP_JMP, 0))
            return 0;
        fn->code[skip].operand = fn->count;
        if (!(statement ? statements(compiler, node->m_child[2])
                        : expression(compiler, node->m_child[2])))
            return 0;
        fn->code[end].operand = fn->count;
    } else {
        fn->code[skip].operand = fn->count;
    }
    return 1;
}

static void link_loop(struct gs_function *fn, size_t start, size_t end, int next)
{
    size_t i;
    for (i = start; i < end; ++i) {
        struct gs_instruction *instruction = &fn->code[i];
        if (instruction->opcode == GS_INTERNAL_BREAK) {
            instruction->opcode = GSOP_JMP;
            instruction->operand = fn->count;
        } else if (instruction->opcode == GS_INTERNAL_CONTINUE) {
            instruction->opcode = GSOP_JMP;
            instruction->operand = next;
        }
    }
}

static int loop(struct compiler *compiler, const gsNode *node)
{
    struct gs_function *fn = compiler->function;
    size_t begin, skip, body, end, next;
    const int kind = node->m_type;
    if (kind == GSNODE_DO) {
        begin = fn->count;
        if (!statements(compiler, node->m_child[0]))
            return 0;
        next = fn->count;
        if (!expression(compiler, node->m_child[1]) || !emit(compiler, GSOP_JNZ, begin))
            return 0;
        link_loop(fn, begin, next, next);
        return 1;
    }
    if (kind == GSNODE_FOR && !statements(compiler, node->m_child[0]))
        return 0;
    begin = fn->count;
    if (!expression(compiler, node->m_child[kind == GSNODE_FOR ? 1 : 0]))
        return 0;
    skip = fn->count;
    if (!emit(compiler, GSOP_JZ, 0))
        return 0;
    body = fn->count;
    if (!statements(compiler, node->m_child[kind == GSNODE_FOR ? 3 : 1]))
        return 0;
    end = fn->count;
    next = kind == GSNODE_FOR ? end : begin;
    if ((kind == GSNODE_FOR && !statements(compiler, node->m_child[2])) ||
        !emit(compiler, GSOP_JMP, begin))
        return 0;
    fn->code[skip].operand = fn->count;
    link_loop(fn, body, end, next);
    return 1;
}

static int statement_one(struct compiler *compiler, const gsNode *node)
{
    const gsNode *a = node->m_child[0], *b = node->m_child[1];
    switch (node->m_type) {
    case GSNODE_CALL:
        return expression(compiler, node);
    case GSNODE_RET:
        return (!a || expression(compiler, a)) && emit(compiler, GSOP_RET, !!a);
    case GSNODE_ASG0:
        return expression(compiler, a) && expression(compiler, b) &&
               emit(compiler, GSOP_SET, 0);
    case GSNODE_ASG1:
    case GSNODE_ASG2:
        return expression(compiler, a) && expression(compiler, a) &&
               emit(compiler, GSOP_GET, 0) && (!b || expression(compiler, b)) &&
               emit(compiler, node->m_data, 0) && emit(compiler, GSOP_SET, 0);
    case GSNODE_ASG3:
        return expression(compiler, a) && expression(compiler, b) &&
               expression(compiler, node->m_child[2]) && emit(compiler, GSOP_SETI, 0);
    case GSNODE_COD0:
        return emit(compiler, node->m_data, 0);
    case GSNODE_BLOCK:
        return statements(compiler, a);
    case GSNODE_IF:
        return conditional(compiler, node, 1);
    case GSNODE_DO:
    case GSNODE_WHILE:
    case GSNODE_FOR:
        return loop(compiler, node);
    case GSNODE_BREAK:
        return emit(compiler, GS_INTERNAL_BREAK, 0);
    case GSNODE_CONTINUE:
        return emit(compiler, GS_INTERNAL_CONTINUE, 0);
    case GSNODE_GOTO:
        return emit_name(compiler, GS_INTERNAL_GOTO, 0, node->m_str);
    case GSNODE_LABEL:
        return emit_name(compiler, GS_INTERNAL_LABEL, 0, node->m_str);
    }
    return compile_error(compiler, node, "Unsupported statement");
}

static int statements(struct compiler *compiler, const gsNode *node)
{
    for (; node; node = node->m_next)
        if (!statement_one(compiler, node))
            return 0;
    return 1;
}

static int link_function(struct compiler *compiler)
{
    struct gs_function *fn = compiler->function;
    size_t i, j;
    for (i = 0; i < fn->count; ++i) {
        struct gs_instruction *instruction = &fn->code[i];
        if (instruction->opcode == GS_INTERNAL_GOTO) {
            for (j = 0; j < fn->count; ++j)
                if (fn->code[j].opcode == GS_INTERNAL_LABEL &&
                    !strcmp(instruction->extra.text, fn->code[j].extra.text))
                    break;
            if (j == fn->count)
                return compile_error(compiler, NULL, "Unknown jump label");
            instruction->opcode = GSOP_JMP;
            instruction->operand = j;
        } else if (instruction->opcode == GS_INTERNAL_BREAK ||
                   instruction->opcode == GS_INTERNAL_CONTINUE) {
            return compile_error(compiler, NULL, "Loop control outside a loop");
        }
    }
    return 1;
}

static int compile_function(struct compiler *compiler, const gsNode *node)
{
    struct gs_program *program = compiler->program;
    struct gs_function *fn;
    const gsNode *argument;
    int index;

    if (!node->m_str)
        return 1; /* Forward declaration. Calls are resolved at execution. */
    index = gs_program_find(program, node->m_str);
    if (index >= 0)
        return compile_error(compiler, node, "Duplicate function");
    if (program->function_count == INT_MAX ||
        !gs_grow((void **)&program->functions, &program->function_capacity,
                 program->function_count + 1, sizeof(*fn)))
        return compile_error(compiler, node, "Out of memory defining function");
    fn = &program->functions[program->function_count++];
    memset(fn, 0, sizeof(*fn));
    fn->name = node->m_str;
    gs_index_function(program, program->function_count - 1);
    compiler->function = fn;
    for (argument = node->m_child[0]; argument; argument = argument->m_next) {
        if (add_local(compiler, argument->m_str) < 0)
            return 0;
        ++fn->parameters;
    }
    return statements(compiler, node->m_child[1]) && emit(compiler, GSOP_RET, 0) &&
           link_function(compiler);
}

static int define_global(struct compiler *compiler, const gsNode *node, const char *name,
                         int type, const gsNode *initial, int constant)
{
    struct gs_program *program = compiler->program;
    struct gs_global *global;
    int index = find_global(program, name);

    if (index >= 0) {
        global = program->globals[index];
        if (global->constant != constant ||
            (global->slot->value.type != GS_NUL && global->slot->value.type != type))
            return compile_error(compiler, node, "Conflicting global declaration");
        if (!constant && global->slot->value.type == type)
            return 1;
        gs_value_clear(&global->slot->value);
    } else {
        if (program->global_count == INT_MAX ||
            !gs_grow((void **)&program->globals, &program->global_capacity,
                     program->global_count + 1, sizeof(*program->globals)) ||
            !(global = calloc(1, sizeof(*global))))
            return compile_error(compiler, node, "Out of memory defining global");
        global->slot = gs_slot_create();
        if (!global->slot) {
            free(global);
            return compile_error(compiler, node, "Out of memory defining global");
        }
        program->globals[program->global_count++] = global;
    }
    global->name = name;
    global->constant = constant;
    global->slot->value.type = type;
    if (initial && type == GS_INT)
        global->slot->value.data.integer = initial->m_int;
    if (initial && type == GS_FLT)
        global->slot->value.data.real = initial->m_flt;
    if (initial && type == GS_STR && !gs_value_string(&global->slot->value, initial->m_str))
        return compile_error(compiler, node, "Out of memory defining string");
    return 1;
}

static int compile_file(struct compiler *compiler, const char *path, unsigned int depth);

static int top_level(struct compiler *compiler, const gsNode *node, unsigned int depth)
{
    const gsNode *entry;
    int found;
    switch (node->m_type) {
    case GSNODE_DECFN:
        return compile_function(compiler, node);
    case GSNODE_INCLUDE:
        return compile_file(compiler, node->m_str, depth + 1);
    case GSNODE_DEFINE:
        entry = node->m_child[0];
        return define_global(compiler, node, node->m_str, entry->m_data, entry, 1);
    case GSNODE_DECVAR:
        for (entry = node->m_child[0]; entry; entry = entry->m_next)
            if (!define_global(compiler, entry, entry->m_str, node->m_data, NULL, 0))
                return 0;
        return 1;
    case GSNODE_IFDEF:
    case GSNODE_IFNDEF:
        found = find_global(compiler->program, node->m_str) >= 0;
        return (found != (node->m_type == GSNODE_IFDEF)) ||
               top_level(compiler, node->m_child[0], depth);
    case GSNODE_SCOPE:
        return compile_error(compiler, node, "Dynamic scopes are unavailable");
    case GSNODE_ABORT:
        return compile_error(compiler, node, "GS source requested abort");
    }
    return compile_error(compiler, node, "Unsupported top-level statement");
}

static int compile_file(struct compiler *compiler, const char *path, unsigned int depth)
{
    struct gs_program *program = compiler->program;
    struct compiler included = *compiler;
    struct pak_entry entry;
    struct gs_source source;
    unsigned char *bytes;
    const char *error;
    const gsNode *node;

    included.path = path;
    if (depth >= 32)
        return compile_error(&included, NULL, "GS include depth exceeded");
    if (!pak_find(compiler->pak, path, &entry))
        return compile_error(&included, NULL, "Missing GS include");
    error = pak_read(compiler->pak, &entry, &bytes);
    if (error)
        return compile_error(&included, NULL, error);
    if (!gs_source_parse(&source, bytes, entry.size)) {
        sprintf(program->error, "%.104s:%d: %.112s", path, source.error_line, source.error);
        free(bytes);
        return 0;
    }
    free(bytes);
    if (!gs_grow((void **)&program->sources, &program->source_capacity,
                 program->source_count + 1, sizeof(source))) {
        gs_source_clear(&source);
        return compile_error(&included, NULL, "Out of memory saving GS source");
    }
    program->sources[program->source_count++] = source;
    for (node = source.tree; node; node = node->m_next)
        if (!top_level(&included, node, depth))
            return 0;
    return 1;
}

int gs_program_load(struct gs_program *program, const struct pak *pak, const char *path)
{
    struct compiler compiler;
    compiler.program = program;
    compiler.pak = pak;
    compiler.function = NULL;
    compiler.path = path;
    return compile_file(&compiler, path, 0);
}

static void fix_menu_choices(struct gs_program *program, const char *function,
                             const char *dialog, int old_count, int count)
{
    int index = gs_program_find(program, function);
    size_t pc, call;
    struct gs_function *menu;
    struct gs_instruction *op;

    if (index < 0)
        return;
    menu = &program->functions[index];
    for (pc = 0; pc + 4 < menu->count; ++pc) {
        op = &menu->code[pc];
        if (op[0].opcode != GSOP_PUSHSTR || !op[0].extra.text ||
            strcmp(op[0].extra.text, dialog) ||
            op[1].opcode != GS_INTERNAL_CALL || op[1].operand != 1 ||
            !op[1].extra.text || strcmp(op[1].extra.text, "gs_fid") ||
            op[2].opcode != GSOP_PUSHINT || op[2].operand != old_count)
            continue;
        if (op[3].opcode == GSOP_PUSHINT && op[3].operand == 0)
            call = 4;
        else if (op[3].opcode == GSOP_PUSHLOC && op[4].opcode == GSOP_GET)
            call = 5; /* Options keeps the selected row after changing a setting. */
        else
            continue;
        if (pc + call >= menu->count || op[call].opcode != GS_INTERNAL_CALL ||
            op[call].operand != 3 || !op[call].extra.text ||
            strcmp(op[call].extra.text, "RunDialogSelect"))
            continue;
        op[2].operand = count;
        /* An older script cache may have native blocks for the unpatched code. */
        free(menu->native_index);
        menu->native_index = NULL;
        break;
    }
}

void gs_program_apply_pak_fixes(struct gs_program *program, struct pak *pak)
{
    unsigned long size, crc = pak_fingerprint(pak, &size);

    /* Dizzy 3.5 v2 specifies more choices than these dialogs display. */
    if (size != 738007UL || crc != 0xe8b5267fUL)
        return;
    fix_menu_choices(program, "OpenDialogGameMenu", "DialogGameMenu", 6, 4);
    fix_menu_choices(program, "OpenDialogNoGame", "DialogNoGameMenu", 5, 3);
    fix_menu_choices(program, "OpenDialogMainMenu", "DialogMainMenu", 5, 4);
    fix_menu_choices(program, "OpenDialogOptions", "DialogOptions", 5, 4);
    fix_menu_choices(program, "OpenDialogGameType", "DialogGameType", 6, 2);
}

int gs_program_register_game_constants(struct gs_program *program)
{
    static const struct {
        const char *name;
        int value;
    } constants[] = {
#include "gs_game_constants.h"
    };
    struct compiler compiler;
    gsNode value;
    size_t i;

    memset(&compiler, 0, sizeof(compiler));
    memset(&value, 0, sizeof(value));
    compiler.program = program;
    compiler.path = "Game constants";
    for (i = 0; i < sizeof(constants) / sizeof(constants[0]); ++i) {
        value.m_int = constants[i].value;
        if (!define_global(&compiler, NULL, constants[i].name, GS_INT, &value, 1))
            return 0;
    }
    return 1;
}

#include "runtime_private.h"

#include <ctype.h>
#include <limits.h>

#define GS_MACHINE_STACK 1024
#define GS_MACHINE_FRAMES 128

struct gs_frame {
    struct gs_function *function;
    size_t pc, base;
    struct gs_slot **locals;
};

#ifdef __QDOS__
struct gs_native_args {
    struct gs_slot **locals;
    struct gs_global **globals;
    struct gs_value *inputs;
    int *outputs;
};
#endif

struct gs_machine {
    struct gs_program *program;
    gs_native native;
    void *context;
    struct gs_value stack[GS_MACHINE_STACK];
    struct gs_frame frames[GS_MACHINE_FRAMES];
    size_t used, depth;
    int yielded;
    struct gs_value result;
    char error[192];
#ifdef __QDOS__
    struct gs_native_args aot_args;
    int aot_values[GS_NATIVE_LIMIT];
#endif
};

static int machine_error(struct gs_machine *vm, const char *message)
{
    const char *function = vm->depth ? vm->frames[vm->depth - 1].function->name : "(GS)";
    sprintf(vm->error, "%.70s: %.110s", function, message);
    return 0;
}

static void clear_stack(struct gs_machine *vm, size_t base)
{
    while (vm->used > base)
        gs_value_clear(&vm->stack[--vm->used]);
}

static void end_frame(struct gs_machine *vm)
{
    struct gs_frame *frame = &vm->frames[--vm->depth];
    size_t i;
    clear_stack(vm, frame->base);
    for (i = 0; i < frame->function->local_count; ++i)
        gs_slot_destroy(frame->locals[i]);
    free(frame->locals);
}

static void reset(struct gs_machine *vm)
{
    while (vm->depth)
        end_frame(vm);
    clear_stack(vm, 0);
    gs_value_clear(&vm->result);
    vm->error[0] = 0;
    vm->yielded = 0;
}

struct gs_machine *gs_machine_create(struct gs_program *program, gs_native native,
                                     void *context)
{
    struct gs_machine *vm = calloc(1, sizeof(*vm));
    if (vm) {
        vm->program = program;
        vm->native = native;
        vm->context = context;
    }
    return vm;
}

void gs_machine_destroy(struct gs_machine *vm)
{
    if (vm) {
        reset(vm);
        free(vm);
    }
}

const char *gs_machine_error(const struct gs_machine *vm) { return vm->error; }
const struct gs_value *gs_machine_result(const struct gs_machine *vm) { return &vm->result; }

static int begin_frame(struct gs_machine *vm, int index, int argc, size_t base)
{
    struct gs_frame *frame;
    struct gs_function *fn;
    size_t i;
    if (index < 0 || (size_t)index >= vm->program->function_count)
        return machine_error(vm, "Unknown function");
    if (vm->depth == GS_MACHINE_FRAMES)
        return machine_error(vm, "GS call stack overflow");
    fn = &vm->program->functions[index];
    if (argc > fn->parameters)
        return machine_error(vm, "Too many function arguments");
    frame = &vm->frames[vm->depth];
    frame->locals = fn->local_count ? calloc(fn->local_count, sizeof(*frame->locals)) : NULL;
    if (fn->local_count && !frame->locals)
        return machine_error(vm, "Out of memory creating locals");
    frame->function = fn;
    frame->pc = 0;
    frame->base = base;
    for (i = 0; i < fn->local_count; ++i) {
        frame->locals[i] = gs_slot_create();
        if (!frame->locals[i]) {
            while (i)
                gs_slot_destroy(frame->locals[--i]);
            free(frame->locals);
            return machine_error(vm, "Out of memory creating local");
        }
    }
    for (i = 0; i < (size_t)argc; ++i) {
        frame->locals[i]->value = vm->stack[base + i];
        memset(&vm->stack[base + i], 0, sizeof(vm->stack[0]));
    }
    clear_stack(vm, base);
    ++vm->depth;
    return 1;
}

static int push(struct gs_machine *vm, struct gs_value value)
{
    if (vm->used == GS_MACHINE_STACK) {
        gs_value_clear(&value);
        return machine_error(vm, "GS value stack overflow");
    }
    vm->stack[vm->used++] = value;
    return 1;
}

static struct gs_value pop(struct gs_machine *vm)
{
    struct gs_value value = gs_value_int(0);
    if (vm->used == vm->frames[vm->depth - 1].base) {
        value.type = GS_NUL;
        machine_error(vm, "GS value stack underflow");
    } else {
        value = vm->stack[--vm->used];
    }
    return value;
}

int gs_machine_start(struct gs_machine *vm, int function, int argc,
                     const struct gs_value *argv)
{
    int i;
    reset(vm);
    if (argc < 0 || argc >= GS_MACHINE_STACK)
        return machine_error(vm, "Invalid argument count");
    for (i = 0; i < argc; ++i) {
        struct gs_value argument;
        memset(&argument, 0, sizeof(argument));
        if (!gs_value_copy(&argument, &argv[i]))
            return machine_error(vm, "Out of memory copying argument");
        if (!push(vm, argument))
            return 0;
    }
    return begin_frame(vm, function, argc, 0);
}

static int truth(const struct gs_value *value)
{
    switch (value->type) {
    case GS_INT:
        return value->data.integer != 0;
    case GS_FLT:
        return value->data.real != 0;
    case GS_STR:
        return value->data.string != NULL;
    case GS_TAB:
        return value->data.cells != NULL;
    case GS_REF:
        return gs_value_referent(value) != NULL;
    case GS_PTR:
        return value->data.pointer != NULL;
    }
    return 0;
}

static struct gs_value real_value(float real)
{
    struct gs_value value = gs_value_int(0);
    value.type = GS_FLT;
    value.data.real = real;
    return value;
}

static const char *string_value(const struct gs_value *value)
{
    return value->data.string ? value->data.string : "";
}

static int concatenate(struct gs_value *value, const struct gs_value *a,
                       const struct gs_value *b)
{
    size_t left, right;
    if (a->type == GS_TAB) {
        int i;
        if (a->size > INT_MAX - b->size || !gs_value_table(value, a->size + b->size))
            return 0;
        for (i = 0; i < value->size; ++i) {
            const struct gs_value *item =
                i < a->size ? &a->data.cells[i]->value : &b->data.cells[i - a->size]->value;
            if (!gs_value_copy(&value->data.cells[i]->value, item)) {
                gs_value_clear(value);
                return 0;
            }
        }
        return 1;
    }
    if (!a->data.string && !b->data.string) {
        value->type = GS_STR;
        return 1;
    }
    left = strlen(string_value(a));
    right = strlen(string_value(b));
    if (left >= INT_MAX || right >= INT_MAX - left)
        return 0;
    value->data.string = malloc(left + right + 1);
    if (!value->data.string)
        return 0;
    memcpy(value->data.string, string_value(a), left);
    memcpy(value->data.string + left, string_value(b), right + 1);
    value->type = GS_STR;
    value->size = left + right + 1;
    return 1;
}

static int comparison(int opcode, int relation)
{
    switch (opcode) {
    case GSOP_CPE:
        return relation == 0;
    case GSOP_CPNE:
        return relation != 0;
    case GSOP_CPL:
        return relation < 0;
    case GSOP_CPLE:
        return relation <= 0;
    case GSOP_CPG:
        return relation > 0;
    case GSOP_CPGE:
        return relation >= 0;
    }
    return 0;
}

static int numeric(struct gs_machine *vm, int opcode, const struct gs_value *a,
                   const struct gs_value *b, struct gs_value *result)
{
    int x, y, relation, value;
    float r, s;
    unsigned int magnitude, divisor;

    if (opcode == GSOP_ANDAND || opcode == GSOP_OROR) {
        *result =
            gs_value_int(opcode == GSOP_ANDAND ? truth(a) && truth(b) : truth(a) || truth(b));
        return 1;
    }
    if (a->type != b->type)
        return machine_error(vm, "Incompatible operand types");
    if (opcode == GSOP_ADD && (a->type == GS_STR || a->type == GS_TAB))
        return concatenate(result, a, b) || machine_error(vm, "Out of memory concatenating");
    if (opcode >= GSOP_CPE && opcode <= GSOP_CPGE) {
        switch (a->type) {
        case GS_INT:
            x = a->data.integer;
            y = b->data.integer;
            relation = (x > y) - (x < y);
            break;
        case GS_FLT:
            r = a->data.real;
            s = b->data.real;
            relation = (r > s) - (r < s);
            break;
        case GS_STR:
            if (opcode != GSOP_CPE && opcode != GSOP_CPNE)
                return machine_error(vm, "Unsupported string comparison");
            relation = (!a->data.string != !b->data.string) ||
                       strcmp(string_value(a), string_value(b));
            break;
        case GS_PTR:
            if (opcode != GSOP_CPE && opcode != GSOP_CPNE)
                return machine_error(vm, "Unsupported pointer comparison");
            relation = a->data.pointer != b->data.pointer;
            break;
        default:
            return machine_error(vm, "Invalid comparison operands");
        }
        *result = gs_value_int(comparison(opcode, relation));
        return 1;
    }
    if (a->type == GS_FLT) {
        r = a->data.real;
        s = b->data.real;
        switch (opcode) {
        case GSOP_ADD:
            *result = real_value(r + s);
            return 1;
        case GSOP_SUB:
            *result = real_value(r - s);
            return 1;
        case GSOP_MUL:
            *result = real_value(r * s);
            return 1;
        case GSOP_DIV:
            if (!s)
                return machine_error(vm, "Division by zero");
            *result = real_value(r / s);
            return 1;
        }
    }
    if (a->type != GS_INT)
        return machine_error(vm, "Expected integer operands");
    x = a->data.integer;
    y = b->data.integer;
    switch (opcode) {
    case GSOP_ADD:
        value = (unsigned int)x + (unsigned int)y;
        break;
    case GSOP_SUB:
        value = (unsigned int)x - (unsigned int)y;
        break;
    case GSOP_MUL:
        value = (unsigned int)x * (unsigned int)y;
        break;
    case GSOP_DIV:
    case GSOP_MOD:
        if (!y)
            return machine_error(vm, "Division by zero");
        magnitude = x < 0 ? 0U - (unsigned int)x : (unsigned int)x;
        divisor = y < 0 ? 0U - (unsigned int)y : (unsigned int)y;
        if (opcode == GSOP_DIV) {
            magnitude /= divisor;
            value = (x < 0) != (y < 0) ? 0U - magnitude : magnitude;
        } else {
            magnitude %= divisor;
            value = x < 0 ? 0U - magnitude : magnitude;
        }
        break;
    case GSOP_AND:
        value = x & y;
        break;
    case GSOP_OR:
        value = x | y;
        break;
    case GSOP_XOR:
        value = x ^ y;
        break;
    case GSOP_SHL:
        value = (unsigned int)x << ((unsigned int)y & 31);
        break;
    case GSOP_SHR:
        value = (unsigned int)x >> ((unsigned int)y & 31);
        break;
    default:
        return machine_error(vm, "Unsupported binary operation");
    }
    *result = gs_value_int(value);
    return 1;
}

static int binary(struct gs_machine *vm, int opcode)
{
    struct gs_value b = pop(vm), a = pop(vm), result;
    int ok;
    memset(&result, 0, sizeof(result));
    ok = !vm->error[0] && numeric(vm, opcode, &a, &b, &result);
    gs_value_clear(&a);
    gs_value_clear(&b);
    if (!ok)
        gs_value_clear(&result);
    return ok && push(vm, result);
}

static int format_integer(char *buffer, const char *format, int value)
{
    const char *cursor = format;
    unsigned int width = 0;

    if (*cursor++ != '%')
        return 0;
    while (*cursor >= '0' && *cursor <= '9') {
        width = width * 10 + (*cursor++ - '0');
        if (width > 64 || cursor - format > 4)
            return 0;
    }
    if (!*cursor || cursor[1])
        return 0;
    if (*cursor == 'd' || *cursor == 'i')
        sprintf(buffer, format, value);
    else if (*cursor == 'x' || *cursor == 'X' || *cursor == 'u')
        sprintf(buffer, format, (unsigned int)value);
    else
        return 0;
    return 1;
}

static int cast_value(struct gs_machine *vm, const struct gs_instruction *op,
                      const struct gs_value *from, struct gs_value *to)
{
    char buffer[96];
    int type = op->operand;
    if (op->extra.text) {
        if (type != GS_STR || from->type != GS_INT ||
            !format_integer(buffer, op->extra.text, from->data.integer))
            return machine_error(vm, "Unsupported formatted cast");
        return gs_value_string(to, buffer) ||
               machine_error(vm, "Out of memory casting string");
    }
    if (from->type == type)
        return gs_value_copy(to, from) || machine_error(vm, "Out of memory copying value");
    if (type == GS_INT) {
        if (from->type == GS_FLT &&
            ((double)from->data.real < INT_MIN || (double)from->data.real > INT_MAX))
            return machine_error(vm, "Float is outside integer range");
        *to = gs_value_int(from->type == GS_FLT   ? (int)from->data.real
                           : from->type == GS_STR ? strtol(string_value(from), NULL, 10)
                                                  : 0);
    } else if (type == GS_FLT) {
        *to = real_value(from->type == GS_INT   ? (float)from->data.integer
                         : from->type == GS_STR ? (float)atof(string_value(from))
                                                : 0);
    } else if (type == GS_STR) {
        if (from->type == GS_INT)
            sprintf(buffer, "%d", from->data.integer);
        else if (from->type == GS_FLT)
            sprintf(buffer, "%f", (double)from->data.real);
        return gs_value_string(to,
                               from->type == GS_INT || from->type == GS_FLT ? buffer : NULL) ||
               machine_error(vm, "Out of memory casting string");
    } else if (type == GS_PTR) {
        to->type = GS_PTR;
    }
    return 1;
}

static int unary(struct gs_machine *vm, const struct gs_instruction *instruction)
{
    struct gs_value a = pop(vm), result, *ref;
    int opcode = instruction->opcode;
    int x, ok = !vm->error[0];

    memset(&result, 0, sizeof(result));
    if (!ok)
        goto done;
    if (opcode == GSOP_GET || opcode == GSOP_TYPEOF || opcode == GSOP_SIZEOF) {
        ref = gs_value_referent(&a);
        if (!ref)
            ok = machine_error(vm, "Invalid reference");
        else if (opcode == GSOP_GET)
            ok = gs_value_copy(&result, ref) ||
                 machine_error(vm, "Out of memory copying value");
        else
            result = gs_value_int(opcode == GSOP_TYPEOF ? ref->type : ref->size);
    } else if (opcode == GSOP_NOT) {
        result = gs_value_int(!truth(&a));
    } else if (opcode == GSOP_CAST) {
        ok = cast_value(vm, instruction, &a, &result);
    } else if (a.type == GS_INT) {
        x = a.data.integer;
        switch (opcode) {
        case GSOP_SGN:
            result = gs_value_int(0U - (unsigned int)x);
            break;
        case GSOP_INC:
            result = gs_value_int((unsigned int)x + 1U);
            break;
        case GSOP_DEC:
            result = gs_value_int((unsigned int)x - 1U);
            break;
        case GSOP_INV:
            result = gs_value_int(~x);
            break;
        default:
            ok = machine_error(vm, "Unsupported unary operation");
        }
    } else if (a.type == GS_FLT && opcode == GSOP_SGN) {
        result = real_value(-a.data.real);
    } else {
        ok = machine_error(vm, "Invalid unary operand");
    }
done:
    gs_value_clear(&a);
    if (!ok)
        gs_value_clear(&result);
    return ok && push(vm, result);
}

static int set_value(struct gs_machine *vm)
{
    struct gs_value b = pop(vm), a = pop(vm), *ref = gs_value_referent(&a);
    int ok = !vm->error[0];

    if (ok && !ref)
        ok = machine_error(vm, "Invalid assignment target");
    if (ok && b.type != GS_NUL) {
        if (ref->type != GS_NUL && ref->type != b.type) {
            ok = machine_error(vm, "Assignment changes the value type");
        } else {
            gs_value_clear(ref);
            *ref = b;
            memset(&b, 0, sizeof(b));
        }
    }
    gs_value_clear(&a);
    gs_value_clear(&b);
    return ok;
}

static int index_value(struct gs_machine *vm, int opcode)
{
    struct gs_value c, b, a, *ref, result;
    int index, ok = 0;

    memset(&c, 0, sizeof(c));
    memset(&result, 0, sizeof(result));
    if (opcode == GSOP_SETI)
        c = pop(vm);
    b = pop(vm);
    a = pop(vm);
    ref = gs_value_referent(&a);
    index = b.data.integer;
    if (vm->error[0])
        goto done;
    if (!ref || b.type != GS_INT || index < 0 || index >= ref->size ||
        ref->type != (opcode == GSOP_IDX ? GS_TAB : GS_STR)) {
        machine_error(vm, "Invalid string or table index");
        goto done;
    }
    if (opcode == GSOP_IDX)
        result = gs_slot_ref(ref->data.cells[index]);
    else if (opcode == GSOP_GETI)
        result = gs_value_int((unsigned char)ref->data.string[index]);
    else if (c.type == GS_INT)
        ref->data.string[index] = (char)c.data.integer;
    else {
        machine_error(vm, "Expected character value");
        goto done;
    }
    ok = 1;
done:
    gs_value_clear(&c);
    gs_value_clear(&a);
    gs_value_clear(&b);
    return ok && (opcode == GSOP_SETI || push(vm, result));
}

static int create_value(struct gs_machine *vm, const struct gs_instruction *op)
{
    struct gs_value value, size;
    int i, n = op->operand, ok = 1;
    memset(&value, 0, sizeof(value));
    if (op->opcode == GSOP_PUSHTAB) {
        if ((size_t)n > vm->used - vm->frames[vm->depth - 1].base)
            return machine_error(vm, "Too few table elements");
        if (!gs_value_table(&value, n))
            return machine_error(vm, "Out of memory creating table");
        for (i = n; i > 0; --i)
            value.data.cells[i - 1]->value = pop(vm);
    } else {
        size = pop(vm);
        ok = !vm->error[0] && size.type == GS_INT && size.data.integer >= 0;
        n = size.data.integer;
        gs_value_clear(&size);
        if (!ok)
            return machine_error(vm, "Invalid allocation size");
        if (op->operand == GS_TAB) {
            if (!gs_value_table(&value, n))
                return machine_error(vm, "Out of memory creating table");
        } else {
            value.type = GS_STR;
            if (n && !(value.data.string = calloc((size_t)n + 1, 1)))
                return machine_error(vm, "Out of memory creating string");
            value.size = n;
        }
    }
    return push(vm, value);
}

static int split_string(const struct gs_value *text, int separator, struct gs_value *out)
{
    const char *start, *cursor;
    int count = 1, i = 0;
    if (text->type != GS_STR)
        return -1;
    if (!text->data.string)
        return gs_value_table(out, 0) ? 1 : -1;
    start = text->data.string;
    for (cursor = start; *cursor; ++cursor)
        if ((unsigned char)*cursor == separator)
            ++count;
    if (!gs_value_table(out, count))
        return -1;
    for (cursor = start;; ++cursor) {
        if (!*cursor || (unsigned char)*cursor == separator) {
            if (!gs_value_string_n(&out->data.cells[i++]->value, start, cursor - start))
                return -1;
            if (!*cursor)
                return 1;
            start = cursor + 1;
        }
    }
}

static int builtin(struct gs_machine *vm, const char *name, int argc,
                   const struct gs_value *argv, struct gs_value *result)
{
    const struct gs_value *value;
    size_t i;
    if (!strcmp(name, "gs_fid") && argc == 1 && argv[0].type == GS_STR) {
        *result = gs_value_int(gs_program_find(vm->program, string_value(&argv[0])));
        return 1;
    }
    if (!strcmp(name, "gs_gid") && argc == 1 && argv[0].type == GS_STR) {
        for (i = 0; i < vm->program->global_count; ++i)
            if (!strcmp(string_value(&argv[0]), vm->program->globals[i]->name))
                break;
        *result = gs_value_int(i < vm->program->global_count ? (int)i : -1);
        return 1;
    }
    if (!strcmp(name, "strsub") && argc >= 2 && argv[1].type == GS_INT) {
        const char *text;
        size_t start, length;
        value = gs_value_referent(&argv[0]);
        if (!value)
            value = &argv[0];
        if (value->type != GS_STR)
            return -1;
        text = string_value(value);
        length = strlen(text);
        start = argv[1].data.integer < 0 ? 0 : (size_t)argv[1].data.integer;
        if (start > length)
            start = length;
        length -= start;
        if (argc >= 3 && argv[2].type == GS_INT && argv[2].data.integer >= 0 &&
            (size_t)argv[2].data.integer < length)
            length = argv[2].data.integer;
        return gs_value_string_n(result, text + start, length) ? 1 : -1;
    }
    if (argc == 1 && (!strcmp(name, "strupr") || !strcmp(name, "strlwr"))) {
        char *text;
        value = gs_value_referent(&argv[0]);
        if (!value)
            value = &argv[0];
        if (value->type != GS_STR || !gs_value_string(result, value->data.string))
            return -1;
        for (text = result->data.string; text && *text; ++text)
            *text = !strcmp(name, "strupr") ? toupper((unsigned char)*text)
                                            : tolower((unsigned char)*text);
        return 1;
    }
    if (!strcmp(name, "strexplode") && argc == 2 && argv[1].type == GS_INT) {
        value = gs_value_referent(&argv[0]);
        return split_string(value ? value : &argv[0], argv[1].data.integer, result);
    }
    if (argc == 1 &&
        (!strcmp(name, "tabsize") || !strcmp(name, "strlen") || !strcmp(name, "strempty"))) {
        value = gs_value_referent(&argv[0]);
        if (!value)
            value = &argv[0];
        if (!strcmp(name, "tabsize") && value->type == GS_TAB) {
            *result = gs_value_int(value->size);
            return 1;
        }
        if (value->type == GS_STR) {
            *result =
                gs_value_int(!strcmp(name, "strempty") ? !*string_value(value)
                                                       : (int)strlen(string_value(value)));
            return 1;
        }
    }
    return 0;
}

static int call(struct gs_machine *vm, const struct gs_instruction *op)
{
    int index, argc = op->operand, handled;
    size_t base;
    struct gs_value target, result;
    const char *name = op->extra.text;
    char message[112];

    if (op->opcode == GSOP_CALL) {
        target = pop(vm);
        index = target.type == GS_INT ? target.data.integer : -1;
        gs_value_clear(&target);
    } else {
        index = gs_program_find(vm->program, name);
    }
    if (vm->error[0])
        return 0;
    if ((size_t)argc > vm->used - vm->frames[vm->depth - 1].base)
        return machine_error(vm, "Too few call arguments");
    base = vm->used - argc;
    if (!name)
        return begin_frame(vm, index, argc, base);
    memset(&result, 0, sizeof(result));
    handled = vm->native ? vm->native(vm->context, name, argc, vm->stack + base, &result) : 0;
    if (!handled && index >= 0)
        return begin_frame(vm, index, argc, base);
    if (!handled)
        handled = builtin(vm, name, argc, vm->stack + base, &result);
    clear_stack(vm, base);
    if (handled <= 0) {
        gs_value_clear(&result);
        sprintf(message, handled ? "Native call failed: %.80s" : "Unbound function: %.80s",
                name);
        return machine_error(vm, message);
    }
    vm->yielded = handled == 2;
    return push(vm, result);
}

typedef int (*gs_operation)(struct gs_machine *, struct gs_frame *,
                            const struct gs_instruction *);

#define OP(name) static int name(struct gs_machine *vm, \
                                 struct gs_frame *frame __attribute__((unused)), \
                                 const struct gs_instruction *op __attribute__((unused)))

OP(op_nop)
{
    (void)vm;
    return 1;
}

OP(op_suspend)
{
    (void)vm;
    return 2;
}

OP(op_null)
{
    struct gs_value value;
    memset(&value, 0, sizeof(value));
    return push(vm, value);
}

OP(op_integer)
{
    return push(vm, gs_value_int(op->operand));
}

OP(op_real)
{
    return push(vm, real_value(op->extra.real));
}

OP(op_string)
{
    struct gs_value value;
    return (gs_value_string(&value, op->extra.text) ||
            machine_error(vm, "Out of memory copying string")) && push(vm, value);
}

OP(op_pointer)
{
    struct gs_value value;
    memset(&value, 0, sizeof(value));
    value.type = GS_PTR;
    return push(vm, value);
}

OP(op_local)
{
    return push(vm, gs_slot_ref(frame->locals[op->operand]));
}

static int push_global(struct gs_machine *vm, int index)
{
    if (index < 0 || (size_t)index >= vm->program->global_count)
        return machine_error(vm, "Unknown global");
    return push(vm, gs_slot_ref(vm->program->globals[index]->slot));
}

OP(op_global)
{
    return push_global(vm, op->operand);
}

OP(op_var)
{
    struct gs_value value = pop(vm);
    int index = value.type == GS_INT ? value.data.integer : -1;
    gs_value_clear(&value);
    return !vm->error[0] && push_global(vm, index);
}

OP(op_pop)
{
    struct gs_value value = pop(vm);
    gs_value_clear(&value);
    return !vm->error[0];
}

OP(op_set)
{
    return set_value(vm);
}

OP(op_index)
{
    return index_value(vm, op->opcode);
}

OP(op_create)
{
    return create_value(vm, op);
}

OP(op_unary)
{
    return unary(vm, op);
}

OP(op_branch)
{
    struct gs_value value = pop(vm);
    int branch = truth(&value);
    gs_value_clear(&value);
    if (branch == (op->opcode == GSOP_JNZ))
        frame->pc = op->operand;
    return !vm->error[0];
}

OP(op_jump)
{
    (void)vm;
    frame->pc = op->operand;
    return 1;
}

OP(op_call)
{
    return call(vm, op);
}

OP(op_return)
{
    struct gs_value value;
    if (op->operand)
        value = pop(vm);
    else
        memset(&value, 0, sizeof(value));
    if (vm->error[0]) {
        gs_value_clear(&value);
        return 0;
    }
    end_frame(vm);
    if (vm->depth)
        return push(vm, value);
    vm->result = value;
    return 1;
}

OP(op_binary)
{
    return binary(vm, op->opcode);
}

#undef OP

static gs_operation operation_for(int opcode)
{
    switch (opcode) {
    case GSOP_NOP:
    case GS_INTERNAL_LABEL: return op_nop;
    case GSOP_STOP:
    case GSOP_BREAKPOINT: return op_suspend;
    case GSOP_PUSHNUL: return op_null;
    case GSOP_PUSHINT: return op_integer;
    case GSOP_PUSHFLT: return op_real;
    case GSOP_PUSHSTR: return op_string;
    case GSOP_PUSHPTR: return op_pointer;
    case GSOP_PUSHLOC: return op_local;
    case GSOP_PUSHGLB: return op_global;
    case GSOP_VAR: return op_var;
    case GSOP_POP: return op_pop;
    case GSOP_SET: return op_set;
    case GSOP_GETI:
    case GSOP_SETI:
    case GSOP_IDX: return op_index;
    case GSOP_NEW:
    case GSOP_PUSHTAB: return op_create;
    case GSOP_GET:
    case GSOP_TYPEOF:
    case GSOP_SIZEOF:
    case GSOP_CAST:
    case GSOP_NOT:
    case GSOP_SGN:
    case GSOP_INC:
    case GSOP_DEC:
    case GSOP_INV: return op_unary;
    case GSOP_JZ:
    case GSOP_JNZ: return op_branch;
    case GSOP_JMP: return op_jump;
    case GS_INTERNAL_CALL:
    case GSOP_CALL: return op_call;
    case GSOP_RET: return op_return;
    default: return op_binary;
    }
}

#ifdef __QDOS__
#define GS_ENTRY_SIZE 6

static void compile_entries(struct gs_program *program, struct gs_function *function)
{
    size_t pc;
    unsigned char *entry;

    if (!program->entry_cpu)
        program->entry_cpu = gs_68000_available() ? 1 : -1;
    if (program->entry_cpu < 0 || function->count > (size_t)-1 / GS_ENTRY_SIZE)
        return;

    function->entries = malloc(function->count * GS_ENTRY_SIZE);
    if (!function->entries)
        return;

    /* Link each GS instruction to its 68000 runtime operation. The absolute
       jump preserves the caller's arguments and returns directly to it. The
       target comes from the engine, never from the PAK or cache. */
    for (pc = 0, entry = function->entries; pc < function->count;
         ++pc, entry += GS_ENTRY_SIZE) {
        gs_operation target = operation_for(function->code[pc].opcode);
        unsigned long address = (unsigned long)target;

        if (target == op_nop || target == op_suspend) {
            entry[0] = 0x70; /* moveq #result,d0 */
            entry[1] = target == op_nop ? 1 : 2;
            entry[2] = 0x4e; /* rts */
            entry[3] = 0x75;
            entry[4] = 0;
            entry[5] = 0;
            continue;
        }
        entry[0] = 0x4e;
        entry[1] = 0xf9;
        entry[2] = address >> 24;
        entry[3] = address >> 16;
        entry[4] = address >> 8;
        entry[5] = address;
    }
}
#endif

int gs_machine_supply_int(struct gs_machine *vm, int value)
{
    if (!vm->yielded || !vm->used)
        return 0;
    gs_value_clear(&vm->stack[vm->used - 1]);
    vm->stack[vm->used - 1] = gs_value_int(value);
    return 1;
}

#ifdef __QDOS__
static int run_native_block(struct gs_machine *vm, struct gs_frame *frame,
                            const struct gs_native_block *block)
{
    int (*entry)(struct gs_native_args *) = (int (*)(struct gs_native_args *))block->entry;
    size_t base;
    unsigned int i;
    struct gs_value *value;

    if (vm->used - frame->base < block->inputs)
        return 0;
    base = vm->used - block->inputs;
    if (base + block->peak > GS_MACHINE_STACK)
        return 0;
    vm->aot_args.locals = frame->locals;
    vm->aot_args.globals = vm->program->globals;
    vm->aot_args.inputs = vm->stack + base;
    vm->aot_args.outputs = vm->aot_values;
    if (!entry(&vm->aot_args))
        return 0;
    for (i = 0; i < block->outputs; ++i) {
        value = &vm->stack[base + i];
        value->type = GS_INT;
        value->size = 0;
        value->data.integer = vm->aot_values[i];
    }
    vm->used = base + block->outputs;
    frame->pc += block->instructions;
    return 1;
}
#endif

static int read_integer_pair(struct gs_machine *vm, struct gs_frame *frame,
                             const struct gs_instruction *op)
{
    const struct gs_slot *slot;
    struct gs_value *value;
    int index = op->operand;

    if (op->opcode == GSOP_PUSHLOC) {
        slot = frame->locals[index];
    } else if (op->opcode == GSOP_PUSHGLB && index >= 0 &&
               (size_t)index < vm->program->global_count) {
        slot = vm->program->globals[index]->slot;
    } else {
        return 0;
    }
    if (slot->value.type != GS_INT || vm->used == GS_MACHINE_STACK)
        return 0;
    value = &vm->stack[vm->used++];
    *value = slot->value;
    frame->pc += 2;
    return 1;
}

enum gs_result gs_machine_run(struct gs_machine *vm, unsigned long operations)
{
    if (vm->error[0])
        return GS_FAILED;
    vm->yielded = 0;
    while (vm->depth && operations) {
        struct gs_frame *frame = &vm->frames[vm->depth - 1];
        const struct gs_instruction *instruction;
        gs_operation execute;
        int result;
        if (frame->pc >= frame->function->count) {
            machine_error(vm, "Instruction outside function");
            return GS_FAILED;
        }
#ifdef __QDOS__
        if (frame->function->native_index && vm->program->native_enabled) {
            unsigned int index = frame->function->native_index[frame->pc];
            if (index) {
                const struct gs_native_block *block = &vm->program->native_blocks[index - 1];
                if (block->instructions <= operations && run_native_block(vm, frame, block)) {
                    operations -= block->instructions;
                    continue;
                }
            }
        }
#endif
        instruction = &frame->function->code[frame->pc];
        if ((instruction->opcode == GSOP_PUSHLOC || instruction->opcode == GSOP_PUSHGLB) &&
            operations >= 2 && frame->pc + 1 < frame->function->count &&
            instruction[1].opcode == GSOP_GET && read_integer_pair(vm, frame, instruction)) {
            operations -= 2;
            continue;
        }
#ifdef __QDOS__
        if (!frame->function->entries_attempted) {
            frame->function->entries_attempted = 1;
            compile_entries(vm->program, frame->function);
        }
        if (frame->function->entries)
            execute = (gs_operation)(frame->function->entries + frame->pc * GS_ENTRY_SIZE);
        else
#endif
            execute = operation_for(instruction->opcode);
        --operations;
        ++frame->pc;
        result = execute(vm, frame, instruction);
        if (!result)
            return GS_FAILED;
        if (result == 2 || vm->yielded)
            return GS_SUSPENDED;
    }
    return vm->depth ? GS_SUSPENDED : GS_FINISHED;
}

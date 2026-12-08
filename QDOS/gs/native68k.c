#include "runtime_private.h"

/* The emitted functions use the QDOS GCC ABI, with one pointer argument.
   A0 points to the argument block, A1 is scratch, A2 saves the CPU stack.
   The native stack holds integers only; a failed type guard leaves GS state
   untouched and the interpreter resumes at the original instruction. */
struct emitter {
    struct gs_68000_code *out;
    unsigned int guards[GS_NATIVE_LIMIT * 2], guard_count;
};

static void emit_word(struct emitter *e, unsigned int word)
{
    unsigned int offset = e->out->size;
    e->out->code[offset] = word >> 8;
    e->out->code[offset + 1] = word;
    e->out->size += 2;
}

static void emit_long(struct emitter *e, unsigned int value)
{
    emit_word(e, value >> 16);
    emit_word(e, value);
}

static void check_integer(struct emitter *e, unsigned int offset)
{
    emit_word(e, 0x0ca9); /* cmpi.l #GS_INT,offset(a1) */
    emit_long(e, GS_INT);
    emit_word(e, offset);
    emit_word(e, 0x6600); /* bne.w fail */
    e->guards[e->guard_count++] = e->out->size;
    emit_word(e, 0);
    emit_word(e, 0x2f29); /* move.l value(a1),-(sp) */
    emit_word(e, offset + 8);
}

static void move_pointer(struct emitter *e, unsigned int offset)
{
    emit_word(e, 0x2269); /* movea.l offset(a1),a1 */
    emit_word(e, offset);
}

static int operation(const struct gs_function *fn, size_t pc, size_t globals,
                     int *consumed, int *produced)
{
    const struct gs_instruction *op = &fn->code[pc];

    *consumed = 0;
    *produced = 1;
    switch (op->opcode) {
    case GSOP_PUSHINT:
        return 1;
    case GSOP_PUSHLOC:
    case GSOP_PUSHGLB:
        if (pc + 1 < fn->count && fn->code[pc + 1].opcode == GSOP_GET &&
            op->operand >= 0 && op->operand < 8192 &&
            (size_t)op->operand < (op->opcode == GSOP_PUSHLOC ? fn->local_count : globals))
            return 2;
        return 0;
    case GSOP_NOT:
    case GSOP_SGN:
    case GSOP_INC:
    case GSOP_DEC:
    case GSOP_INV:
        *consumed = 1;
        return 1;
    case GSOP_ADD:
    case GSOP_SUB:
    case GSOP_AND:
    case GSOP_OR:
    case GSOP_XOR:
    case GSOP_SHL:
    case GSOP_SHR:
    case GSOP_CPE:
    case GSOP_CPNE:
    case GSOP_CPL:
    case GSOP_CPLE:
    case GSOP_CPG:
    case GSOP_CPGE:
        *consumed = 2;
        return 1;
    default:
        return 0;
    }
}

static void emit_operation(struct emitter *e, const struct gs_instruction *op, int operands)
{
    int instruction = op->opcode;

    if (!operands) {
        if (instruction == GSOP_PUSHINT) {
            emit_word(e, 0x2f3c); /* move.l #literal,-(sp) */
            emit_long(e, op->operand);
        } else {
            if (instruction == GSOP_PUSHLOC) {
                emit_word(e, 0x2250); /* movea.l (a0),a1 */
            } else {
                emit_word(e, 0x2268); /* movea.l 4(a0),a1 */
                emit_word(e, 4);
            }
            move_pointer(e, 4U * op->operand);
            if (instruction == GSOP_PUSHGLB)
                move_pointer(e, 4);
            check_integer(e, 0);
        }
        return;
    }
    if (operands == 2)
        emit_word(e, 0x221f); /* move.l (sp)+,d1 */
    emit_word(e, 0x2017); /* move.l (sp),d0 */
    switch (instruction) {
    case GSOP_ADD: emit_word(e, 0xd081); break;
    case GSOP_SUB: emit_word(e, 0x9081); break;
    case GSOP_AND: emit_word(e, 0xc081); break;
    case GSOP_OR: emit_word(e, 0x8081); break;
    case GSOP_XOR: emit_word(e, 0xb380); break;
    case GSOP_SGN: emit_word(e, 0x4480); break;
    case GSOP_INC: emit_word(e, 0x5280); break;
    case GSOP_DEC: emit_word(e, 0x5380); break;
    case GSOP_INV: emit_word(e, 0x4680); break;
    case GSOP_SHL:
    case GSOP_SHR:
        emit_word(e, 0xc2bc); /* andi.l #31,d1 */
        emit_long(e, 31);
        emit_word(e, instruction == GSOP_SHL ? 0xe3a8 : 0xe2a8);
        break;
    default: {
        const unsigned int conditions[] = {0x57c0, 0x56c0, 0x5dc0, 0x5fc0, 0x5ec0, 0x5cc0};
        emit_word(e, instruction == GSOP_NOT ? 0x4a80 : 0xb081); /* tst.l or cmp.l */
        emit_word(e, instruction == GSOP_NOT ? 0x57c0 : conditions[instruction - GSOP_CPE]);
        emit_word(e, 0xc0bc); /* andi.l #1,d0 */
        emit_long(e, 1);
        break;
    }
    }
    emit_word(e, 0x2e80); /* move.l d0,(sp) */
}

int gs_emit_68000(const struct gs_function *fn, size_t pc, size_t globals,
                  struct gs_68000_code *out)
{
    struct emitter e;
    size_t at;
    int inputs = 0, depth = 0, peak = 0, arithmetic = 0, fused = 0;
    int used, made, steps, i;
    unsigned int failed;

    for (at = pc; at < fn->count && at - pc < GS_NATIVE_LIMIT; at += steps) {
        steps = operation(fn, at, globals, &used, &made);
        if (!steps || at + steps - pc > GS_NATIVE_LIMIT)
            break;
        if (depth < used)
            inputs += used - depth, depth = used;
        arithmetic += used != 0;
        fused += steps == 2;
        depth += made - used;
    }
    if (at - pc < 3 || (!arithmetic && fused < 2))
        return 0;

    e.out = out;
    e.guard_count = 0;
    out->size = 0;
    out->instructions = at - pc;
    out->inputs = inputs;
    out->outputs = depth;
    emit_word(&e, 0x2f0a); /* move.l a2,-(sp) */
    emit_word(&e, 0x244f); /* movea.l sp,a2 */
    emit_word(&e, 0x206f); /* movea.l 8(sp),a0 */
    emit_word(&e, 8);
    if (inputs) {
        emit_word(&e, 0x2268); /* movea.l 8(a0),a1 */
        emit_word(&e, 8);
        for (i = 0; i < inputs; ++i)
            check_integer(&e, i * 12);
    }
    depth = peak = inputs;
    for (at = pc; at < pc + out->instructions; at += steps) {
        steps = operation(fn, at, globals, &used, &made);
        emit_operation(&e, &fn->code[at], used);
        depth += made - used;
        if (depth > peak)
            peak = depth;
    }
    out->peak = peak;
    emit_word(&e, 0x2268); /* movea.l 12(a0),a1 */
    emit_word(&e, 12);
    for (i = depth - 1; i >= 0; --i) {
        emit_word(&e, 0x235f); /* move.l (sp)+,offset(a1) */
        emit_word(&e, i * 4);
    }
    emit_word(&e, 0x7001); /* moveq #1,d0 */
    emit_word(&e, 0x6002); /* bra.s done */
    failed = out->size;
    emit_word(&e, 0x7000); /* moveq #0,d0 */
    emit_word(&e, 0x2e4a); /* movea.l a2,sp */
    emit_word(&e, 0x245f); /* movea.l (sp)+,a2 */
    emit_word(&e, 0x4e75); /* rts */
    for (i = 0; i < (int)e.guard_count; ++i) {
        unsigned int offset = e.guards[i], displacement = failed - offset;
        out->code[offset] = displacement >> 8;
        out->code[offset + 1] = displacement;
    }
    return 1;
}

#include "runtime_private.h"

#include <limits.h>

static void slot_release(struct gs_slot *slot)
{
    if (slot && !--slot->refs)
        free(slot);
}

struct gs_slot *gs_slot_create(void)
{
    struct gs_slot *slot = calloc(1, sizeof(*slot));
    if (slot) {
        slot->refs = 1;
        slot->alive = 1;
    }
    return slot;
}

void gs_slot_destroy(struct gs_slot *slot)
{
    if (slot) {
        slot->alive = 0;
        gs_value_clear(&slot->value);
        slot_release(slot);
    }
}

struct gs_value gs_slot_ref(struct gs_slot *slot)
{
    struct gs_value value;
    memset(&value, 0, sizeof(value));
    value.type = GS_REF;
    value.data.pointer = slot;
    if (slot)
        ++slot->refs;
    return value;
}

struct gs_value *gs_value_referent(const struct gs_value *reference)
{
    struct gs_slot *slot;
    if (reference->type != GS_REF)
        return NULL;
    slot = reference->data.pointer;
    return slot && slot->alive ? &slot->value : NULL;
}

void gs_value_clear(struct gs_value *value)
{
    int i;
    switch (value->type) {
    case GS_STR:
        free(value->data.string);
        break;
    case GS_TAB:
        for (i = 0; i < value->size; ++i)
            gs_slot_destroy(value->data.cells[i]);
        free(value->data.cells);
        break;
    case GS_REF:
        slot_release(value->data.pointer);
        break;
    }
    memset(value, 0, sizeof(*value));
}

struct gs_value gs_value_int(int integer)
{
    struct gs_value value;
    memset(&value, 0, sizeof(value));
    value.type = GS_INT;
    value.data.integer = integer;
    return value;
}

int gs_value_string_n(struct gs_value *value, const char *text, size_t length)
{
    char *copy = NULL;
    if (text) {
        if (length >= INT_MAX || !(copy = malloc(length + 1)))
            return 0;
        memcpy(copy, text, length);
        copy[length] = 0;
    }
    value->type = GS_STR;
    value->size = text ? length + 1 : 0;
    value->data.string = copy;
    return 1;
}

int gs_value_string(struct gs_value *value, const char *text)
{
    return gs_value_string_n(value, text, text ? strlen(text) : 0);
}

int gs_value_table(struct gs_value *value, int size)
{
    int i;

    if (size < 0 || (size_t)size > (size_t)-1 / sizeof(*value->data.cells))
        return 0;
    value->type = GS_TAB;
    if (!size)
        return 1;
    value->data.cells = calloc(size, sizeof(*value->data.cells));
    if (!value->data.cells)
        return 0;
    value->size = size;
    for (i = 0; i < size; ++i) {
        value->data.cells[i] = gs_slot_create();
        if (!value->data.cells[i]) {
            gs_value_clear(value);
            return 0;
        }
    }
    return 1;
}

int gs_value_copy(struct gs_value *dst, const struct gs_value *src)
{
    int i;
    if (src->type == GS_STR && src->size) {
        char *copy = malloc((size_t)src->size + 1);
        if (!copy)
            return 0;
        memcpy(copy, src->data.string, src->size);
        copy[src->size] = 0;
        *dst = *src;
        dst->data.string = copy;
        return 1;
    }
    if (src->type == GS_TAB) {
        if (!gs_value_table(dst, src->size))
            return 0;
        for (i = 0; i < src->size; ++i) {
            if (!gs_value_copy(&dst->data.cells[i]->value, &src->data.cells[i]->value)) {
                gs_value_clear(dst);
                return 0;
            }
        }
        return 1;
    }
    if (src->type == GS_REF) {
        *dst = gs_slot_ref(src->data.pointer);
        return 1;
    }
    *dst = *src;
    return 1;
}

#include "frontend.h"

#include <limits.h>
#include <setjmp.h>
#include <string.h>

struct gs_allocation {
    struct gs_allocation *next;
    union {
        double real;
        void *pointer;
    } payload;
};

static struct gs_source *current_source;
static jmp_buf out_of_memory;

void *gs_source_alloc(size_t size)
{
    struct gs_allocation *memory;
    size_t prefix = offsetof(struct gs_allocation, payload);
    if (size < sizeof(memory->payload))
        size = sizeof(memory->payload);
    if (size > (size_t)-1 - prefix ||
        !(memory = malloc(prefix + size)))
        longjmp(out_of_memory, 1);
    memory->next = current_source->memory;
    current_source->memory = memory;
    return &memory->payload;
}

gsNode *gs_node(int type, int line, int data, int integer, float real, char *text,
                gsNode *first, gsNode *second, gsNode *third, gsNode *fourth)
{
    gsNode *node = gs_source_alloc(sizeof(*node));
    memset(node, 0, sizeof(*node));
    node->m_type = type;
    node->m_line = line;
    node->m_data = data;
    node->m_int = integer;
    node->m_flt = real;
    node->m_str = text;
    node->m_child[0] = first;
    node->m_child[1] = second;
    node->m_child[2] = third;
    node->m_child[3] = fourth;
    return node;
}

void gs_source_clear(struct gs_source *source)
{
    while (source->memory) {
        struct gs_allocation *memory = source->memory;
        source->memory = memory->next;
        free(memory);
    }
    source->tree = NULL;
}

int gs_source_parse(struct gs_source *source, unsigned char *text, size_t size)
{
    YY_BUFFER_STATE buffer;

    memset(source, 0, sizeof(*source));
    if (size > INT_MAX - 2 || memchr(text, 0, size)) {
        strcpy(source->error, "Invalid GS source buffer");
        return 0;
    }
    text[size] = text[size + 1] = 0;
    buffer = YYScanBuffer((char *)text, size + 2);
    if (!buffer) {
        strcpy(source->error, "Could not initialise GS scanner");
        return 0;
    }

    current_source = source;
    if (setjmp(out_of_memory)) {
        strcpy(source->error, "Out of memory parsing GS");
    } else {
        source->tree = gs_parse_tree();
        if (gs_parse_failed())
            strcpy(source->error, gs_parse_error_text());
    }
    source->error_line = gs_parse_error_line();
    YYDeleteBuffer(buffer);
    current_source = NULL;
    if (source->error[0]) {
        gs_source_clear(source);
        return 0;
    }
    return 1;
}

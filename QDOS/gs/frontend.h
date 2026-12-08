#ifndef DIZZY_GS_FRONTEND_H
#define DIZZY_GS_FRONTEND_H

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gs_constants.h"

typedef struct gs_node gsNode;
struct gs_node {
    int m_type, m_line, m_data, m_dataex, m_int;
    float m_flt;
    char *m_str;
    gsNode *m_parent, *m_prev, *m_next, *m_child[4];
};

struct gs_allocation;
struct gs_source {
    gsNode *tree;
    struct gs_allocation *memory;
    int error_line;
    char error[256];
};

/* The scanner temporarily modifies the buffer. Supply size + 2 writable bytes. */
int gs_source_parse(struct gs_source *source, unsigned char *text, size_t size);
void gs_source_clear(struct gs_source *source);

/* Shared with the scanner and parser. */
typedef struct yy_buffer_state *YY_BUFFER_STATE;
YY_BUFFER_STATE YYScanBuffer(char *buffer, int size);
void YYDeleteBuffer(YY_BUFFER_STATE buffer);
int yylex(void);
gsNode *gs_parse_tree(void);
int gs_parse_failed(void);
char *gs_parse_error_text(void);
int gs_parse_error_line(void);

void *gs_source_alloc(size_t size);
gsNode *gs_node(int type, int line, int data, int integer, float real, char *text,
                gsNode *first, gsNode *second, gsNode *third, gsNode *fourth);

#endif

#ifndef DIZZY_QDOS_PAK_H
#define DIZZY_QDOS_PAK_H

#include <stdio.h>

struct pak {
    FILE *file;
    char *path;
    unsigned long fingerprint_size, fingerprint_crc;
    unsigned char *directory;
    unsigned long count;
    unsigned long directory_size;
};

struct pak_entry {
    unsigned long flags;
    unsigned long offset;
    unsigned long packed_size;
    unsigned long size;
    const char *name;
};

/* On success, close with pak_close. An entry's name is valid until close. */
const char *pak_open(struct pak *pak, const char *path);
void pak_close(struct pak *pak);
unsigned long pak_fingerprint(struct pak *pak, unsigned long *size);
int pak_next(const struct pak *pak, const unsigned char **cursor,
             struct pak_entry *entry);
int pak_find(const struct pak *pak, const char *name, struct pak_entry *entry);
const char *pak_extract(const struct pak *pak, const struct pak_entry *entry,
                        FILE *output);

/* On success, free the returned buffer. It has two extra NUL bytes. */
const char *pak_read(const struct pak *pak, const struct pak_entry *entry,
                     unsigned char **bytes);

#endif

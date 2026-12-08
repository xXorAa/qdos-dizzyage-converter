#include "pak.h"
#include "F9PakFormat.h"
#include "zlib.h"

#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static void read_entry(const unsigned char *bytes, struct pak_entry *entry)
{
    entry->flags = f9_pak_read32(bytes);
    entry->offset = f9_pak_read32(bytes + 4);
    entry->packed_size = f9_pak_read32(bytes + 8);
    entry->size = f9_pak_read32(bytes + 12);
    entry->name = (const char *)(bytes + F9_PAK_ENTRY_SIZE);
}

static int valid_directory(const struct pak *pak, unsigned long size,
                           unsigned long data_end)
{
    const unsigned char *cursor = pak->directory;
    struct pak_entry entry;
    unsigned long index;

    for (index = 0; index < pak->count; ++index) {
        const unsigned char *end;

        if (size <= F9_PAK_ENTRY_SIZE)
            return 0;
        end = memchr(cursor + F9_PAK_ENTRY_SIZE, 0, size - F9_PAK_ENTRY_SIZE);
        if (!end || end == cursor + F9_PAK_ENTRY_SIZE)
            return 0;
        read_entry(cursor, &entry);
        if (entry.offset < F9_PAK_HEADER_SIZE || entry.offset > data_end ||
            entry.packed_size > data_end - entry.offset ||
            (!entry.packed_size && entry.size) ||
            (!(entry.flags & F9_PAK_COMPRESSED) &&
             entry.packed_size != entry.size))
            return 0;
        size -= end + 1 - cursor;
        cursor = end + 1;
    }
    return size == 0;
}

static const char *load_directory(struct pak *pak)
{
    unsigned char header[F9_PAK_HEADER_SIZE];
    unsigned char *packed;
    unsigned long offset, packed_size, size, checksum, index, actual_size;
    long length;
    const char *error = NULL;

    if (fread(header, 1, sizeof(header), pak->file) != sizeof(header) ||
        memcmp(header, "PAK", 3) || header[3] != F9_PAK_VERSION)
        return "Expected a PAK v2 header";
    if (fseek(pak->file, 0, SEEK_END) || (length = ftell(pak->file)) < 0)
        return "Could not measure archive";

    pak->count = f9_pak_read32(header + 4);
    offset = f9_pak_read32(header + 8);
    packed_size = f9_pak_read32(header + 12);
    size = f9_pak_read32(header + 16);
    if (offset < sizeof(header) || offset > (unsigned long)length ||
        packed_size > (unsigned long)length - offset ||
        pak->count > size / (F9_PAK_ENTRY_SIZE + 2) ||
        size > (size_t)-1 || packed_size > UINT_MAX || size > UINT_MAX)
        return "Invalid archive directory bounds";
    if (!pak->count && !size)
        return NULL;
    if (!packed_size || fseek(pak->file, (long)offset, SEEK_SET))
        return "Could not seek to archive directory";

    pak->directory_size = size;
    packed = malloc(packed_size);
    pak->directory = malloc(size);
    if (!packed || !pak->directory)
        error = "Out of memory loading archive directory";
    else if (fread(packed, 1, packed_size, pak->file) != packed_size)
        error = "Could not read archive directory";
    else {
        checksum = 0;
        for (index = 0; index < packed_size; ++index)
            checksum = (checksum + packed[index]) & 0xffffffffUL;
        actual_size = size;
        if (checksum != f9_pak_read32(header + 20))
            error = "Archive directory checksum mismatch";
        else if (uncompress(pak->directory, &actual_size, packed, packed_size)
                 != Z_OK || actual_size != size ||
                 !valid_directory(pak, size, offset))
            error = "Invalid archive directory";
    }
    free(packed);
    return error;
}

const char *pak_open(struct pak *pak, const char *path)
{
    const char *error;
    size_t length = strlen(path) + 1;

    memset(pak, 0, sizeof(*pak));
    pak->path = malloc(length);
    if (!pak->path)
        return "Out of memory saving PAK filename";
    memcpy(pak->path, path, length);
    pak->file = fopen(path, "rb");
    error = pak->file ? load_directory(pak) : "Could not open archive";
    if (error)
        pak_close(pak);
    return error;
}

unsigned long pak_fingerprint(struct pak *pak, unsigned long *size)
{
    unsigned char buffer[4096];
    unsigned long crc = crc32(0, Z_NULL, 0);
    size_t count;
    long position = ftell(pak->file);

    if (pak->fingerprint_size) {
        *size = pak->fingerprint_size;
        return pak->fingerprint_crc;
    }
    *size = 0;
    if (position < 0 || fseek(pak->file, 0, SEEK_SET))
        return 0;
    while ((count = fread(buffer, 1, sizeof(buffer), pak->file)) != 0) {
        crc = crc32(crc, buffer, count);
        *size += count;
    }
    if (ferror(pak->file))
        *size = 0;
    clearerr(pak->file);
    if (fseek(pak->file, position, SEEK_SET))
        *size = 0;
    pak->fingerprint_size = *size;
    pak->fingerprint_crc = crc;
    return crc;
}

void pak_close(struct pak *pak)
{
    if (pak->file)
        fclose(pak->file);
    free(pak->directory);
    free(pak->path);
    memset(pak, 0, sizeof(*pak));
}

int pak_next(const struct pak *pak, const unsigned char **cursor,
             struct pak_entry *entry)
{
    if (!*cursor)
        *cursor = pak->directory;
    if (!*cursor || *cursor == pak->directory + pak->directory_size)
        return 0;
    read_entry(*cursor, entry);
    *cursor = (const unsigned char *)entry->name + strlen(entry->name) + 1;
    return 1;
}

static int path_character(unsigned char character)
{
    return character == '\\' ? '/' : tolower(character);
}

static int same_path(const char *left, const char *right)
{
    while (*left && path_character(*left) == path_character(*right)) {
        ++left;
        ++right;
    }
    return *left == *right;
}

int pak_find(const struct pak *pak, const char *name, struct pak_entry *entry)
{
    const unsigned char *cursor = NULL;
    while (pak_next(pak, &cursor, entry)) {
        if (same_path(entry->name, name))
            return 1;
    }
    return 0;
}

typedef int (*member_sink)(void *, const unsigned char *, size_t);

static int write_file(void *output, const unsigned char *bytes, size_t size)
{
    return fwrite(bytes, 1, size, (FILE *)output) == size;
}

static int write_memory(void *output, const unsigned char *bytes, size_t size)
{
    unsigned char **cursor = output;
    memcpy(*cursor, bytes, size);
    *cursor += size;
    return 1;
}

static const char *copy_member(FILE *file, unsigned long remaining,
                               member_sink write, void *output)
{
    unsigned char buffer[2048];

    while (remaining) {
        size_t chunk = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
        if (fread(buffer, 1, chunk, file) != chunk)
            return "Could not read archive member";
        if (!write(output, buffer, chunk))
            return "Could not write output";
        remaining -= chunk;
    }
    return NULL;
}

static const char *inflate_member(FILE *file, const struct pak_entry *entry,
                                  member_sink write, void *output)
{
    unsigned char input[2048], decoded[2048];
    unsigned long remaining = entry->packed_size;
    unsigned long unwritten = entry->size;
    z_stream stream;
    const char *error = NULL;
    int status;

    memset(&stream, 0, sizeof(stream));
    if (inflateInit(&stream) != Z_OK)
        return "Could not initialise decompression";

    do {
        size_t produced;
        if (!stream.avail_in && remaining) {
            size_t chunk = remaining < sizeof(input) ? remaining : sizeof(input);
            if (fread(input, 1, chunk, file) != chunk) {
                error = "Could not read compressed member";
                break;
            }
            stream.next_in = input;
            stream.avail_in = chunk;
            remaining -= chunk;
        }
        stream.next_out = decoded;
        stream.avail_out = sizeof(decoded);
        status = inflate(&stream, Z_NO_FLUSH);
        produced = sizeof(decoded) - stream.avail_out;
        if ((status != Z_OK && status != Z_STREAM_END) || produced > unwritten) {
            error = "Invalid compressed member";
            break;
        }
        if (!write(output, decoded, produced)) {
            error = "Could not write output";
            break;
        }
        unwritten -= produced;
    } while (status != Z_STREAM_END);

    if (!error && (unwritten || remaining || stream.avail_in))
        error = "Compressed member size mismatch";
    inflateEnd(&stream);
    return error;
}

static const char *read_member(const struct pak *pak, const struct pak_entry *entry,
                               member_sink write, void *output)
{
    if (entry->flags & F9_PAK_PROTECTED)
        return "Protected archive member";
    if (fseek(pak->file, (long)entry->offset, SEEK_SET))
        return "Could not seek to archive member";
    if ((entry->flags & F9_PAK_COMPRESSED) && entry->packed_size)
        return inflate_member(pak->file, entry, write, output);
    return copy_member(pak->file, entry->size, write, output);
}


const char *pak_extract(const struct pak *pak, const struct pak_entry *entry,
                        FILE *output)
{
    return read_member(pak, entry, write_file, output);
}

const char *pak_read(const struct pak *pak, const struct pak_entry *entry,
                     unsigned char **bytes)
{
    unsigned char *cursor;
    const char *error;
    *bytes = NULL;
    if (entry->size > (size_t)-1 - 2)
        return "Archive member is too large";
    cursor = *bytes = malloc((size_t)entry->size + 2);
    if (!cursor)
        return "Out of memory loading archive member";
    error = read_member(pak, entry, write_memory, &cursor);
    if (error) {
        free(*bytes);
        *bytes = NULL;
    } else {
        cursor[0] = cursor[1] = 0;
    }
    return error;
}

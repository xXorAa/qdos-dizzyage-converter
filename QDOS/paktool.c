#include "pak.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef __QDOS__
long _stack = 16384;
#endif

static const char *extract_member(const struct pak *pak, const char *name,
                                  const char *destination)
{
    struct pak_entry entry;
    FILE *output;
    const char *error;
    int fd;

    if (!pak_find(pak, name, &entry))
        return "Archive member not found";
    fd = open(destination, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd < 0)
        return "Could not create new output file";
    output = fdopen(fd, "wb");
    if (!output) {
        close(fd);
        remove(destination);
        return "Could not open output stream";
    }
    error = pak_extract(pak, &entry, output);
    if (fclose(output) && !error)
        error = "Could not close output file";
    if (error)
        remove(destination);
    return error;
}

int main(int argc, char **argv)
{
    struct pak pak;
    struct pak_entry entry;
    const unsigned char *cursor = NULL;
    const char *error;
    int list = argc == 3 && !strcmp(argv[1], "list");
    int extract = argc == 5 && !strcmp(argv[1], "extract");

    if (!list && !extract) {
        fputs("Usage: dizzy_pak list ARCHIVE\n"
              "       dizzy_pak extract ARCHIVE MEMBER OUTPUT\n", stderr);
        return EXIT_FAILURE;
    }
    error = pak_open(&pak, argv[2]);
    if (!error) {
        if (list) {
            while (pak_next(&pak, &cursor, &entry))
                printf("%10lu  %s\n", entry.size, entry.name);
        } else {
            error = extract_member(&pak, argv[3], argv[4]);
        }
        pak_close(&pak);
    }
    if (error) {
        fprintf(stderr, "%s\n", error);
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

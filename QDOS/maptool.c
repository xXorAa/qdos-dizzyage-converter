#include "map.h"

#include <errno.h>
#include <stdlib.h>

static int read_coordinate(const char *text, long *coordinate)
{
    char *end;
    errno = 0;
    *coordinate = strtol(text, &end, 10);
    return end != text && !*end && !errno;
}

int main(int argc, char **argv)
{
    struct diz_map map;
    struct diz_brush *brush;
    const char *error;
    FILE *input;
    long x = 0, y = 0;
    size_t cursor = 0;

    if (argc != 2 &&
        (argc != 4 || !read_coordinate(argv[2], &x) ||
         !read_coordinate(argv[3], &y))) {
        fputs("Usage: dizzy_map MAPFILE [ROOM_X ROOM_Y]\n", stderr);
        return EXIT_FAILURE;
    }

    input = fopen(argv[1], "rb");
    if (!input) {
        fputs("Could not open map\n", stderr);
        return EXIT_FAILURE;
    }
    diz_map_init(&map);
    error = diz_map_load(&map, input);
    fclose(input);
    if (error) {
        fprintf(stderr, "%s\n", error);
        return EXIT_FAILURE;
    }
    if (argc == 4 && !diz_map_room(&map, x, y)) {
        fputs("Room is outside the map\n", stderr);
        diz_map_clear(&map);
        return EXIT_FAILURE;
    }
    printf("Map %ld x %ld rooms, room %ld x %ld pixels\n"
           "%lu brushes, %lu objects\n", map.width, map.height,
           map.room_width, map.room_height,
           (unsigned long)map.brush_count, (unsigned long)map.object_count);
    if (argc == 4) {
        while ((brush = diz_map_next_brush(&map, x, y, &cursor)) != NULL)
            printf("Brush %ld: tile %ld at %ld,%ld\n",
                   brush->data[BRUSH_ID], brush->data[BRUSH_TILE],
                   brush->data[BRUSH_X], brush->data[BRUSH_Y]);
    }
    diz_map_clear(&map);
    return EXIT_SUCCESS;
}

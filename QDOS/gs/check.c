#include "resources.h"
#include "runtime.h"

#ifdef __QDOS__
long _stack = 131072;
#endif

int main(int argc, char **argv)
{
    struct pak pak;
    struct pak_entry entry;
    const unsigned char *cursor = NULL;
    unsigned char *bytes;
    struct gs_source source;
    const char *error;
    struct gs_program *program;
    struct gs_machine *machine;
    int function;
    enum gs_result status;
    unsigned int count = 0, failures = 0;

    if (argc < 2 || argc > 3) {
        fputs("Usage: dizzy_gscheck PAKFILE [FUNCTION]\n", stderr);
        return EXIT_FAILURE;
    }
    error = pak_open(&pak, argv[1]);
    if (error) {
        fprintf(stderr, "%s\n", error);
        return EXIT_FAILURE;
    }
    while (pak_next(&pak, &cursor, &entry)) {
        if (!diz_asset_path(entry.name, "data/scripts/", ".gs"))
            continue;
        error = pak_read(&pak, &entry, &bytes);
        if (error) {
            fprintf(stderr, "%s: %s\n", entry.name, error);
            ++failures;
            continue;
        }
        if (gs_source_parse(&source, bytes, entry.size)) {
            ++count;
        } else {
            fprintf(stderr, "%s:%d: %s\n", entry.name, source.error_line, source.error);
            ++failures;
        }
        gs_source_clear(&source);
        free(bytes);
    }
    printf("%u GS files parsed, %u errors\n", count, failures);
    if (!count || failures) {
        pak_close(&pak);
        return EXIT_FAILURE;
    }

    program = gs_program_create();
    if (!program) {
        pak_close(&pak);
        return EXIT_FAILURE;
    }
    if (!gs_program_register_game_constants(program) ||
        !gs_program_load(program, &pak, "data/scripts/dizzy.gs")) {
        fprintf(stderr, "%s\n", gs_program_error(program));
        ++failures;
    } else {
        printf("%lu GS functions compiled\n", (unsigned long)gs_program_functions(program));
    }
    if (!failures && argc == 3) {
        function = gs_program_find(program, argv[2]);
        machine = gs_machine_create(program, NULL, NULL);
        if (!machine || !gs_machine_start(machine, function, 0, NULL)) {
            fprintf(stderr, "Could not start %s\n", argv[2]);
            ++failures;
        } else {
            status = gs_machine_run(machine, 100000);
            if (status == GS_FINISHED) {
                const struct gs_value *result = gs_machine_result(machine);
                if (result->type == GS_INT)
                    printf("%d\n", result->data.integer);
                else if (result->type == GS_STR && result->data.string)
                    puts(result->data.string);
                else
                    printf("Result type %d\n", result->type);
            } else {
                fprintf(stderr, "%s\n",
                        status == GS_FAILED ? gs_machine_error(machine)
                                            : "Function suspended");
                ++failures;
            }
        }
        gs_machine_destroy(machine);
    }
    gs_program_destroy(program);
    pak_close(&pak);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}

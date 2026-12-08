#include "resources.h"
#include "runtime.h"

int main(int argc, char **argv)
{
    struct pak pak;
    struct diz_settings settings;
    struct gs_program *program;
    const char *error;
    FILE *output;
    int written, native = argc == 3;
    unsigned int blocks;

    if (!native && (argc != 4 || strcmp(argv[3], "--bytecode-only"))) {
        fprintf(stderr, "Usage: %s PAKFILE BYTECODEFILE [--bytecode-only]\n", argv[0]);
        return EXIT_FAILURE;
    }
    error = pak_open(&pak, argv[1]);
    if (error) {
        fprintf(stderr, "%s: %s\n", argv[1], error);
        return EXIT_FAILURE;
    }
    error = diz_load_settings(&pak, &settings);
    if (error) {
        fprintf(stderr, "%s: %s\n", argv[1], error);
        pak_close(&pak);
        return EXIT_FAILURE;
    }
    program = gs_program_create();
    if (!program || !gs_program_register_game_constants(program) ||
        !gs_program_load(program, &pak, "data/scripts/dizzy.gs")) {
        fprintf(stderr, "%s: %s\n", argv[1],
                program ? gs_program_error(program) : "Out of memory compiling GS");
        gs_program_destroy(program);
        pak_close(&pak);
        return EXIT_FAILURE;
    }
    gs_program_apply_pak_fixes(program, &pak);
    output = gs_program_find(program, "MainMenu") >= 0 ? fopen(argv[2], "wb") : NULL;
    written = output && gs_program_write_cache(program, &pak, output, native, &blocks);
    if (output && fclose(output))
        written = 0;
    if (written)
        printf("%lu GS functions compiled, %u native 68000 blocks\n",
               (unsigned long)gs_program_functions(program), blocks);
    else
        fprintf(stderr, "%s: %s\n", argv[1], gs_program_find(program, "MainMenu") < 0 ?
                "Missing MainMenu entry point" : "Could not write GS bytecode");
    gs_program_destroy(program);
    pak_close(&pak);
    return written ? EXIT_SUCCESS : EXIT_FAILURE;
}

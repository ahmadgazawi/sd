// [COPIED]: This build system structure uses the nob.h single-header library by Tsoding
// Source: https://github.com/tsoding/nob.h
#define NOB_IMPLEMENTATION
#define NOB_STRIP_PREFIX
#include "thirdparty/nob.h"

// Appends common compiler flags and include directories to the command
void compile_common(Cmd *cmd) {
    cmd_append(cmd, "cc");
    cmd_append(cmd, "-Wall", "-Wextra", "-O3", "-march=native"); // Enable aggressive optimizations
    cmd_append(cmd, "-Ithirdparty", "-Ibuild"); // Include paths for headers
}

// Compiles third-party STB libraries into object files (.o) in parallel (Incremental Build)
bool rebuild_thirdparty(void) {
    Procs procs = {0};
    Cmd cmd = {0};

    // Array of third-party libraries to pre-compile
    struct {
        const char *output;
        const char *input;
        const char *macro;
    } stb_headers[] = {
        { "build/stb_truetype.o", "thirdparty/stb_truetype.h", "-DSTB_TRUETYPE_IMPLEMENTATION" },
        { "build/stb_vorbis.o",   "thirdparty/stb_vorbis.c",   NULL },
    };

    for (size_t i = 0; i < ARRAY_LEN(stb_headers); ++i) {
        // Check if the source file has changed since the last build
        int rebuild = needs_rebuild1(stb_headers[i].output, stb_headers[i].input);
        if (rebuild < 0) return false;
        if (rebuild) {
            compile_common(&cmd);
            if (stb_headers[i].macro) cmd_append(&cmd, stb_headers[i].macro);
            cmd_append(&cmd, "-x", "c", "-c", stb_headers[i].input);
            cmd_append(&cmd, "-o", stb_headers[i].output);
            // Run compilation asynchronously in parallel
            if (!cmd_run(&cmd, .async = &procs)) return false;
        }
    }
    return procs_flush(&procs); // Wait for all parallel processes to finish
}

int main(int argc, char **argv) {
    // Automatically rebuild nob.c if its source file was modified
    NOB_GO_REBUILD_URSELF(argc, argv);

    if (!mkdir_if_not_exists("build")) return 1;
    if (!rebuild_thirdparty()) return 1;

    Cmd cmd = {0};

    // 1. Compile the font generator meta-program (TTF to C header)
    compile_common(&cmd);
    cmd_append(&cmd, "src_build/ttf2c.c", "build/stb_truetype.o", "-lm", "-o", "build/ttf2c");
    if (!cmd_run(&cmd)) return 1;

    // 2. Run the font generator to bake the TTF font into a C header inside build/
    cmd_append(&cmd, "./build/ttf2c", "-i", "assets/fonts/font.ttf", "-o", "build/font_atlas.h", "-n", "my_font");
    if (!cmd_run(&cmd)) return 1;

    // 3. Compile the main game and link against X11, PulseAudio, and math libraries
    compile_common(&cmd);
    cmd_append(&cmd, "src/main.c", "src/game.c", "build/stb_vorbis.o");
    cmd_append(&cmd, "-lX11", "-lpulse", "-lpulse-simple", "-lm");
    cmd_append(&cmd, "-o", "build/game");
    if (!cmd_run(&cmd)) return 1;

    return 0;
}

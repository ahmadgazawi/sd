#include <stdio.h>
#include <stdlib.h>

// [COPIED]: stb_truetype library from nothings/stb for rasterizing TrueType fonts
// Source: https://github.com/nothings/stb
#include "stb_truetype.h"

// [COPIED]: nob.h library for file I/O and string builder utilities
#define NOB_IMPLEMENTATION
#define NOB_STRIP_PREFIX
#include "nob.h"

#define ATLAS_WIDTH 512
#define ATLAS_HEIGHT 512

// Entry point: reads a .ttf font file, bakes ASCII glyphs into a bitmap, and outputs a C header
int main(int argc, char **argv) {
    if (argc < 7) {
        fprintf(stderr, "Usage: %s -i <font.ttf> -o <output.h> -n <var_name>\n", argv[0]);
        return 1;
    }

    const char *input_path = argv[2];
    const char *output_path = argv[4];
    const char *name = argv[6];

    // Read the entire TTF file into memory
    String_Builder font_data = {0};
    if (!read_entire_file(input_path, &font_data)) return 1;

    unsigned char temp_bitmap[ATLAS_WIDTH * ATLAS_HEIGHT];
    stbtt_bakedchar cdata[95]; // Glyph metrics and bounding boxes for 95 printable ASCII characters

    // [COPIED API CALL]: Bake 32px font glyphs (ASCII 32 to 126) into the grayscale bitmap
    int unused_rows = stbtt_BakeFontBitmap((unsigned char*)font_data.items, 0, 32.0f,
                                           temp_bitmap, ATLAS_WIDTH, ATLAS_HEIGHT,
                                           32, 95, cdata);
    if (unused_rows <= 0) {
        fprintf(stderr, "Error: Font could not fit in atlas!\n");
        return 1;
    }

    // Generate the C header source code
    String_Builder out = {0};
    sb_appendf(&out, "#pragma once\n\n");
    sb_appendf(&out, "#define %s_width %d\n", name, ATLAS_WIDTH);
    sb_appendf(&out, "#define %s_height %d\n", name, unused_rows);
    sb_appendf(&out, "#define %s_first_char 32\n\n", name);

    // Serialize glyph metadata (bounding boxes, offsets, and cursor advance)
    sb_appendf(&out, "stbtt_bakedchar %s_cdata[95] = {\n", name);
    for (int i = 0; i < 95; ++i) {
        sb_appendf(&out, "    { %d, %d, %d, %d, %ff, %ff, %ff },\n",
                   cdata[i].x0, cdata[i].y0, cdata[i].x1, cdata[i].y1,
                   cdata[i].xoff, cdata[i].yoff, cdata[i].xadvance);
    }
    sb_appendf(&out, "};\n\n");

    // Serialize raw alpha values (0-255) for the baked font texture
    sb_appendf(&out, "unsigned char %s_pixels[%d] = {\n", name, ATLAS_WIDTH * unused_rows);
    for (int i = 0; i < ATLAS_WIDTH * unused_rows; ++i) {
        sb_appendf(&out, "0x%02X, ", temp_bitmap[i]);
        if ((i + 1) % 20 == 0) sb_appendf(&out, "\n");
    }
    sb_appendf(&out, "};\n");

    // Write the generated header file to disk
    if (!write_entire_file(output_path, out.items, out.count)) return 1;
    printf("Generated font header: %s\n", output_path);
    return 0;
}

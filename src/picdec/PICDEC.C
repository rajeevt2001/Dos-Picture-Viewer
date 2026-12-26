/* Build for DOS with Open Watcom: wcl386 -bt=dos -l=causeway -ot PICDEC.C */
#include <stdio.h>
#include <stdlib.h>

#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_SIMD
#define STBI_NO_LINEAR
#define STBI_MAX_DIMENSIONS 8191
#define STB_IMAGE_IMPLEMENTATION
#include "STBIMAGE.H"

static void put32(unsigned char *out, unsigned long value) {
    out[0] = (unsigned char)value;
    out[1] = (unsigned char)(value >> 8);
    out[2] = (unsigned char)(value >> 16);
    out[3] = (unsigned char)(value >> 24);
}

static int write_bitmap(const char *path, const unsigned char *pixels, int width, int height) {
    unsigned long stride = ((unsigned long)width * 3 + 3) & ~3UL;
    unsigned long size = stride * height;
    unsigned char header[54] = { 'B', 'M' };
    unsigned char *row = (unsigned char *)calloc(stride, 1);
    FILE *file;
    int y, x, ok;

    if (!row) return 0;
    file = fopen(path, "wb");
    if (!file) {
        free(row);
        return 0;
    }
    put32(header + 2, 54 + size);
    put32(header + 10, 54);
    put32(header + 14, 40);
    put32(header + 18, width);
    put32(header + 22, (unsigned long)-height);
    header[26] = 1;
    header[28] = 24;
    put32(header + 34, size);

    ok = fwrite(header, 1, sizeof(header), file) == sizeof(header);
    for (y = 0; ok && y < height; ++y) {
        for (x = 0; x < width; ++x) {
            unsigned alpha = pixels[3];
            row[x * 3]     = (unsigned char)((pixels[2] * alpha + 127) / 255);
            row[x * 3 + 1] = (unsigned char)((pixels[1] * alpha + 127) / 255);
            row[x * 3 + 2] = (unsigned char)((pixels[0] * alpha + 127) / 255);
            pixels += 4;
        }
        ok = fwrite(row, 1, stride, file) == stride;
    }
    if (fclose(file)) ok = 0;
    free(row);
    return ok;
}

int main(int argc, char **argv) {
    char source[128];
    FILE *request;
    unsigned char *pixels;
    int width, height, channels, ok;

    /* A short DOS command tail contains only the temporary request/output name. */
    if (argc != 2) return 1;
    request = fopen(argv[1], "rb");
    if (!request) return 1;
    ok = fgets(source, sizeof(source), request) != NULL;
    fclose(request);
    if (!ok) return 1;

    pixels = stbi_load(source, &width, &height, &channels, 4);
    if (!pixels) return 1;
    ok = write_bitmap(argv[1], pixels, width, height);
    stbi_image_free(pixels);
    return ok ? 0 : 1;
}

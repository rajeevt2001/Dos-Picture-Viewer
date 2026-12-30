#include <dos.h>
#include <dir.h>
#include <conio.h>
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>       
#include <stdio.h> 
#ifdef __TURBOC__
#include <alloc.h>
#include <io.h>
#include <process.h>
#define outportw outport
typedef union REGS BiosRegs;
typedef unsigned char huge *ScreenBuffer;

static void bios_interrupt(int vector, BiosRegs *regs) {
    int86(vector, regs, regs);
}

static void copy_to_vram(const void far *source, unsigned count, unsigned long address) {
    memcpy(MK_FP((unsigned)(address >> 4), (unsigned)(address & 15)), source, count);
}

static ScreenBuffer allocate_screen(unsigned long size) {
    return (ScreenBuffer)farmalloc(size);
}

static void free_screen(ScreenBuffer buffer) {
    if (buffer) farfree(buffer);
}

static void copy_screen(ScreenBuffer dest, ScreenBuffer source, unsigned width, int rows) {
    unsigned long remaining = (unsigned long)width * rows;
    unsigned long dest_address = 16UL * FP_SEG(dest) + FP_OFF(dest);
    unsigned long source_address = 16UL * FP_SEG(source) + FP_OFF(source);
    while (remaining) {
        unsigned count = remaining > 32768UL ? 32768U : (unsigned)remaining;
        movedata((unsigned)(source_address >> 4), (unsigned)(source_address & 15),
                 (unsigned)(dest_address >> 4), (unsigned)(dest_address & 15), count);
        dest_address += count;
        source_address += count;
        remaining -= count;
    }
}

static void clear_screen(ScreenBuffer dest, unsigned width, int rows) {
    unsigned long remaining = (unsigned long)width * rows;
    unsigned long address = 16UL * FP_SEG(dest) + FP_OFF(dest);
    // Normalize each chunk so the far-memory write stays in one segment.
    while (remaining) {
        unsigned count = remaining > 32768UL ? 32768U : (unsigned)remaining;
        _fmemset(MK_FP((unsigned)(address >> 4), (unsigned)(address & 15)), 0, count);
        address += count;
        remaining -= count;
    }
}
#else
#include <pc.h>
#include <dpmi.h>
#include <go32.h>
#include <sys/movedata.h>
#include <sys/stat.h>
#define STBI_ONLY_BMP
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_SIMD
#define STBI_MAX_DIMENSIONS 8191
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

typedef __dpmi_regs BiosRegs;
typedef unsigned char *ScreenBuffer;
#define bios_interrupt __dpmi_int
#define copy_to_vram dosmemput

static ScreenBuffer allocate_screen(unsigned long size) {
    return (ScreenBuffer)malloc(size);
}

static void free_screen(ScreenBuffer buffer) {
    free(buffer);
}

static void copy_screen(ScreenBuffer dest, ScreenBuffer source, unsigned width, int rows) {
    memcpy(dest, source, (unsigned long)width * rows);
}

static void clear_screen(ScreenBuffer dest, unsigned width, int rows) {
    memset(dest, 0, (unsigned long)width * rows);
}
#endif


typedef struct { unsigned char r, g, b; } RGBColor;

enum VideoLayout {
    VGA_CHAINED_256, VGA_PLANAR_256, VGA_PLANAR_16, VGA_TEXT,
    VBE_INDEXED, VBE_RGB555, VBE_RGB565,
    VBE_RGB888, VBE_RGB8888 // 16M colours: 3 or 4 bytes per pixel
};

struct DisplayMode {
    VideoLayout layout;
    int width;
    int height;
    int image_height; // Logical framebuffer rows before scaling to VGA output
};

// Built-in modes. Their indexes are stored in PICVIEW.CFG, so append new ones at the end.
static const DisplayMode builtin_display_modes[] = {
    { VGA_CHAINED_256, 320, 200, 200 }, // 0: 16:10
    { VGA_PLANAR_256,  320, 240, 240 }, // 1: 4:3
    { VGA_CHAINED_256, 320, 200, 180 }, // 2: 16:9
    { VGA_PLANAR_256,  400, 300, 300 }, // 3: 4:3
    { VGA_PLANAR_256,  400, 300, 250 }, // 4: 16:10
    { VGA_PLANAR_256,  400, 300, 225 }, // 5: 16:9
    { VGA_PLANAR_16,   640, 400, 360 }, // 6: 16:9
    { VGA_PLANAR_16,   640, 480, 480 }, // 7: 4:3
    { VGA_PLANAR_16,   640, 400, 400 }, // 8: 16:10
    { VGA_TEXT,         80,  50,  50 }, // 9: 80x25 text with half-blocks
    { VGA_PLANAR_16,   800, 600, 600 }, // 10: 4:3
    { VGA_PLANAR_16,   800, 600, 500 }, // 11: 16:10
    { VGA_PLANAR_16,   800, 600, 450 }, // 12: 16:9
    { VBE_RGB555,     320, 200, 200 }, // 13
    { VBE_RGB565,     320, 200, 200 }, // 14
    { VBE_INDEXED,    640, 400, 360 }, // 15
    { VBE_INDEXED,    640, 480, 480 }, // 16
    { VBE_INDEXED,    640, 400, 400 }, // 17
    { VBE_INDEXED,    800, 600, 600 }, // 18
    { VBE_INDEXED,    800, 600, 500 }, // 19
    { VBE_INDEXED,    800, 600, 450 }, // 20
    { VGA_TEXT,         80, 100, 100 }, // 80x50
    { VGA_TEXT,        132,  50,  50 }, // 132x25
    { VGA_TEXT,        132,  86,  86 }, // 132x43
    { VBE_INDEXED,   1024,  768,  768 }, // 24
    { VBE_RGB555,    1024,  768,  768 },
    { VBE_RGB565,    1024,  768,  768 },
    { VBE_INDEXED,   1280, 1024, 1024 }, // 27
    { VBE_RGB555,    1280, 1024, 1024 },
    { VBE_RGB565,    1280, 1024, 1024 },
    { VBE_INDEXED,   1280,  720,  720 }, // 30
    { VBE_RGB555,    1280,  720,  720 },
    { VBE_RGB565,    1280,  720,  720 },
    { VBE_INDEXED,   1920, 1080, 1080 }, // 33
    { VBE_RGB555,    1920, 1080, 1080 },
    { VBE_RGB565,    1920, 1080, 1080 },
    { VBE_INDEXED,   1024,  768,  640 }, // 36: 16:10
    { VBE_RGB555,    1024,  768,  640 },
    { VBE_RGB565,    1024,  768,  640 },
    { VBE_INDEXED,   1024,  768,  576 }, // 39: 16:9
    { VBE_RGB555,    1024,  768,  576 },
    { VBE_RGB565,    1024,  768,  576 },
    { VBE_INDEXED,   1280, 1024,  800 }, // 42: 16:10
    { VBE_RGB555,    1280, 1024,  800 },
    { VBE_RGB565,    1280, 1024,  800 },
    { VBE_INDEXED,   1280, 1024,  720 }, // 45: 16:9
    { VBE_RGB555,    1280, 1024,  720 },
    { VBE_RGB565,    1280, 1024,  720 },
    { VBE_RGB555,     640,  400,  400 }, // 48: 32K/64K at 640 and 800 wide
    { VBE_RGB565,     640,  400,  400 },
    { VBE_RGB555,     640,  400,  360 },
    { VBE_RGB565,     640,  400,  360 },
    { VBE_RGB555,     640,  480,  480 },
    { VBE_RGB565,     640,  480,  480 },
    { VBE_RGB555,     800,  600,  600 },
    { VBE_RGB565,     800,  600,  600 },
    { VBE_RGB555,     800,  600,  500 },
    { VBE_RGB565,     800,  600,  500 },
    { VBE_RGB555,     800,  600,  450 },
    { VBE_RGB565,     800,  600,  450 },
};

static const int builtin_mode_count = sizeof(builtin_display_modes) / sizeof(builtin_display_modes[0]);
// Room for the extra resolutions the video card reports (filled by detect_display_modes).
#define MAX_DISPLAY_MODES 128
static DisplayMode display_modes[MAX_DISPLAY_MODES];
static int mode_count = builtin_mode_count;

static const DisplayMode *display_mode = &display_modes[0];
static int full_screen_view = 0;
static int pointer_visible = 1;
static int mouse_installed = 0;

static int is_banked_mode() {
    return display_mode->layout >= VBE_INDEXED;
}

static int is_high_color() {
    return display_mode->layout >= VBE_RGB555;
}

static int palette_color_count(const DisplayMode &mode) {
    if (mode.layout >= VBE_RGB555) return 0;
    if (mode.layout == VGA_PLANAR_16 || mode.layout == VGA_TEXT) return 16;
    return 256;
}


static char window_title[128];

int mouse_x = 0, mouse_y = 0;

int SCREEN_WIDTH = 320;
int SCREEN_HEIGHT = 200;

#define LIGHT_GREY 7
#define DARK_GREY 8
#define BLACK 0
#define ACCENT 1     // button highlight: the picture's dominant colour
#define WHITE 15     // text on the highlight, and the mouse arrow
#define TEXT_WHITE 15
#define TEXT_HIGHLIGHT 0x1F // bright white on ACCENT
#define KEY_UP 72
#define KEY_DOWN 80
#define KEY_LEFT 75
#define KEY_RIGHT 77
#define KEY_ESC 27
#define KEY_PAGE_UP 73
#define KEY_PAGE_DOWN 81
#define KEY_F4 62
#define KEY_F11 133

static const int ui_font_height = 10;
static const int ui_font_max_width = 11;
static const int ui_menu_divider = 30;
static const int ui_title_divider = 60;
static const int ui_header_text_y = 1;

static int ui_skin = 0; // graphics modes: 0 = the small letters, 1 = the text-mode look in 8x16 letters
static int skin_on();

struct UiGlyph {
    unsigned char width;
    unsigned long rows[ui_font_height];
};

// Tahoma Bold rasterized at 9 pixels with 8x supersampling.
// Each row holds 11 two-bit coverage values, left aligned in the low 22 bits.
static const UiGlyph ui_font[95] = {
    { 2, { 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL } }, // 32 space
    { 3, { 0x000000UL, 0x090000UL, 0x1E0000UL, 0x1E0000UL, 0x1E0000UL, 0x1D0000UL, 0x050000UL, 0x1E0000UL, 0x040000UL, 0x000000UL } }, // 33 !
    { 4, { 0x000000UL, 0x1A8000UL, 0x1EC000UL, 0x198000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL } }, // 34 "
    { 7, { 0x000000UL, 0x008800UL, 0x01DD00UL, 0x0BFF00UL, 0x036800UL, 0x1BBD00UL, 0x1FB900UL, 0x0A7000UL, 0x000000UL, 0x000000UL } }, // 35 #
    { 6, { 0x000000UL, 0x024000UL, 0x0BE000UL, 0x2FA000UL, 0x2F9000UL, 0x07F400UL, 0x16B800UL, 0x1FE000UL, 0x028000UL, 0x014000UL } }, // 36 $
    { 11, { 0x000000UL, 0x064140UL, 0x1ED380UL, 0x2CDB00UL, 0x1EDDBCUL, 0x0A69CEUL, 0x0036CEUL, 0x00A1FCUL, 0x004010UL, 0x000000UL } }, // 37 %
    { 7, { 0x000000UL, 0x069000UL, 0x1EF000UL, 0x1EB000UL, 0x0FDD00UL, 0x2EFD00UL, 0x2D7C00UL, 0x1FFF00UL, 0x014100UL, 0x000000UL } }, // 38 &
    { 2, { 0x000000UL, 0x1C0000UL, 0x1C0000UL, 0x180000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL } }, // 39 '
    { 4, { 0x000000UL, 0x038000UL, 0x0B0000UL, 0x1D0000UL, 0x2C0000UL, 0x2C0000UL, 0x2C0000UL, 0x1D0000UL, 0x0F0000UL, 0x078000UL } }, // 40 (
    { 4, { 0x000000UL, 0x1D0000UL, 0x0F0000UL, 0x074000UL, 0x038000UL, 0x03C000UL, 0x038000UL, 0x038000UL, 0x0B0000UL, 0x1D0000UL } }, // 41 )
    { 5, { 0x000000UL, 0x024000UL, 0x1BE000UL, 0x0BD000UL, 0x1BA000UL, 0x014000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL } }, // 42 *
    { 6, { 0x000000UL, 0x000000UL, 0x024000UL, 0x038000UL, 0x2BA400UL, 0x3FF800UL, 0x038000UL, 0x034000UL, 0x000000UL, 0x000000UL } }, // 43 +
    { 3, { 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x090000UL, 0x2C0000UL, 0x380000UL, 0x240000UL } }, // 44 ,
    { 4, { 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x1A4000UL, 0x2F8000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL } }, // 45 -
    { 3, { 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x190000UL, 0x1D0000UL, 0x040000UL, 0x000000UL } }, // 46 .
    { 5, { 0x000000UL, 0x009000UL, 0x01D000UL, 0x02C000UL, 0x038000UL, 0x074000UL, 0x0B0000UL, 0x0E0000UL, 0x1D0000UL, 0x180000UL } }, // 47 /
    { 6, { 0x000000UL, 0x069000UL, 0x1FF000UL, 0x2C7400UL, 0x2C7800UL, 0x2C7800UL, 0x2DB400UL, 0x0FE000UL, 0x014000UL, 0x000000UL } }, // 48 0
    { 5, { 0x000000UL, 0x060000UL, 0x2F0000UL, 0x2F0000UL, 0x0B0000UL, 0x0B0000UL, 0x0F4000UL, 0x3FD000UL, 0x154000UL, 0x000000UL } }, // 49 1
    { 6, { 0x000000UL, 0x0A9000UL, 0x1FF000UL, 0x00B400UL, 0x00B000UL, 0x02D000UL, 0x0B9000UL, 0x1FF800UL, 0x055000UL, 0x000000UL } }, // 50 2
    { 6, { 0x000000UL, 0x0A9000UL, 0x1FF400UL, 0x00B400UL, 0x03E000UL, 0x01B400UL, 0x14B400UL, 0x2FE000UL, 0x054000UL, 0x000000UL } }, // 51 3
    { 6, { 0x000000UL, 0x009000UL, 0x02F000UL, 0x0BF000UL, 0x1DF000UL, 0x3EF800UL, 0x2AF800UL, 0x00F000UL, 0x000000UL, 0x000000UL } }, // 52 4
    { 6, { 0x000000UL, 0x0AA000UL, 0x1FF400UL, 0x1E0000UL, 0x1FF000UL, 0x00B800UL, 0x14B400UL, 0x2FE000UL, 0x054000UL, 0x000000UL } }, // 53 5
    { 6, { 0x000000UL, 0x01A000UL, 0x0BA000UL, 0x1E4000UL, 0x2FF400UL, 0x2D7800UL, 0x1D7800UL, 0x0BF000UL, 0x014000UL, 0x000000UL } }, // 54 6
    { 6, { 0x000000UL, 0x1AA400UL, 0x1FF800UL, 0x00B400UL, 0x01E000UL, 0x03C000UL, 0x078000UL, 0x0F0000UL, 0x040000UL, 0x000000UL } }, // 55 7
    { 6, { 0x000000UL, 0x069000UL, 0x1EF400UL, 0x2D7400UL, 0x0FE000UL, 0x1DB400UL, 0x2C7800UL, 0x1FF400UL, 0x014000UL, 0x000000UL } }, // 56 8
    { 6, { 0x000000UL, 0x068000UL, 0x1FF000UL, 0x2C7400UL, 0x2EB800UL, 0x0BF400UL, 0x00F000UL, 0x1FD000UL, 0x050000UL, 0x000000UL } }, // 57 9
    { 2, { 0x000000UL, 0x000000UL, 0x000000UL, 0x380000UL, 0x380000UL, 0x000000UL, 0x240000UL, 0x380000UL, 0x100000UL, 0x000000UL } }, // 58 :
    { 3, { 0x000000UL, 0x000000UL, 0x000000UL, 0x0E0000UL, 0x0E0000UL, 0x000000UL, 0x0A0000UL, 0x1D0000UL, 0x2C0000UL, 0x240000UL } }, // 59 ;
    { 7, { 0x000000UL, 0x000000UL, 0x000500UL, 0x00BE00UL, 0x0BE000UL, 0x1F8000UL, 0x02F900UL, 0x001A00UL, 0x000000UL, 0x000000UL } }, // 60 <
    { 6, { 0x000000UL, 0x000000UL, 0x000000UL, 0x2AA400UL, 0x2AA400UL, 0x155000UL, 0x3FF800UL, 0x000000UL, 0x000000UL, 0x000000UL } }, // 61 =
    { 6, { 0x000000UL, 0x000000UL, 0x200000UL, 0x3E4000UL, 0x06F400UL, 0x01F800UL, 0x2F9000UL, 0x380000UL, 0x000000UL, 0x000000UL } }, // 62 >
    { 5, { 0x000000UL, 0x1A8000UL, 0x2FE000UL, 0x00F000UL, 0x02D000UL, 0x0B4000UL, 0x060000UL, 0x0B4000UL, 0x010000UL, 0x000000UL } }, // 63 ?
    { 8, { 0x000000UL, 0x01A800UL, 0x07AB00UL, 0x0DAB80UL, 0x2A9DC0UL, 0x2B4DC0UL, 0x1EEE80UL, 0x0EAA40UL, 0x02A800UL, 0x001000UL } }, // 64 @
    { 6, { 0x000000UL, 0x028000UL, 0x03E000UL, 0x0BF000UL, 0x0FB000UL, 0x0FB800UL, 0x2FFC00UL, 0x3C2C00UL, 0x100400UL, 0x000000UL } }, // 65 A
    { 6, { 0x000000UL, 0x0A9000UL, 0x1FF800UL, 0x1D7800UL, 0x1FF400UL, 0x1E7C00UL, 0x1E7C00UL, 0x1FF400UL, 0x054000UL, 0x000000UL } }, // 66 B
    { 6, { 0x000000UL, 0x02A400UL, 0x0FFC00UL, 0x2E0400UL, 0x2C0000UL, 0x2D0000UL, 0x1E1800UL, 0x0BF800UL, 0x005000UL, 0x000000UL } }, // 67 C
    { 7, { 0x000000UL, 0x0A9000UL, 0x1FF800UL, 0x1E2D00UL, 0x1E0E00UL, 0x1E1E00UL, 0x1E7D00UL, 0x1FF400UL, 0x050000UL, 0x000000UL } }, // 68 D
    { 6, { 0x000000UL, 0x0AA000UL, 0x1FF400UL, 0x1E0000UL, 0x1FF000UL, 0x1E5000UL, 0x1E5000UL, 0x1FF400UL, 0x055000UL, 0x000000UL } }, // 69 E
    { 6, { 0x000000UL, 0x0AA000UL, 0x1FF400UL, 0x1E0000UL, 0x1FF000UL, 0x1E5000UL, 0x1D0000UL, 0x1E0000UL, 0x040000UL, 0x000000UL } }, // 70 F
    { 7, { 0x000000UL, 0x02A400UL, 0x0FFD00UL, 0x2E0400UL, 0x2C6800UL, 0x2CBD00UL, 0x1F2D00UL, 0x0BFD00UL, 0x005000UL, 0x000000UL } }, // 71 G
    { 7, { 0x000000UL, 0x091900UL, 0x1E2D00UL, 0x1E2D00UL, 0x1FFD00UL, 0x1E6D00UL, 0x1E1D00UL, 0x1E2D00UL, 0x040400UL, 0x000000UL } }, // 72 H
    { 4, { 0x000000UL, 0x1A8000UL, 0x2FC000UL, 0x0B0000UL, 0x0B0000UL, 0x0B0000UL, 0x0B4000UL, 0x2FC000UL, 0x054000UL, 0x000000UL } }, // 73 I
    { 4, { 0x000000UL, 0x0A8000UL, 0x1FC000UL, 0x02C000UL, 0x02C000UL, 0x02C000UL, 0x17C000UL, 0x3F8000UL, 0x140000UL, 0x000000UL } }, // 74 J
    { 7, { 0x000000UL, 0x091800UL, 0x1D7C00UL, 0x1EF000UL, 0x1FD000UL, 0x1FE000UL, 0x1DB800UL, 0x1D3D00UL, 0x040400UL, 0x000000UL } }, // 75 K
    { 6, { 0x000000UL, 0x090000UL, 0x1E0000UL, 0x1E0000UL, 0x1E0000UL, 0x1E0000UL, 0x1E5000UL, 0x1FF400UL, 0x055000UL, 0x000000UL } }, // 76 L
    { 8, { 0x000000UL, 0x090640UL, 0x1F0F80UL, 0x1F9F80UL, 0x1FFF80UL, 0x1DF780UL, 0x1D6780UL, 0x1D0780UL, 0x040100UL, 0x000000UL } }, // 77 M
    { 7, { 0x000000UL, 0x0A0900UL, 0x1F4E00UL, 0x1FDE00UL, 0x1EEE00UL, 0x1DBD00UL, 0x1D3E00UL, 0x1D2D00UL, 0x040400UL, 0x000000UL } }, // 78 N
    { 7, { 0x000000UL, 0x02A000UL, 0x0FFC00UL, 0x2D1E00UL, 0x2C0F00UL, 0x2C0E00UL, 0x1E2E00UL, 0x0BF800UL, 0x005000UL, 0x000000UL } }, // 79 O
    { 6, { 0x000000UL, 0x0A9000UL, 0x1FF800UL, 0x1D3C00UL, 0x1EB800UL, 0x1FE000UL, 0x1E0000UL, 0x1E0000UL, 0x040000UL, 0x000000UL } }, // 80 P
    { 7, { 0x000000UL, 0x02A000UL, 0x0FFC00UL, 0x2D1E00UL, 0x2C0F00UL, 0x2C0E00UL, 0x1E2D00UL, 0x0BF800UL, 0x00B500UL, 0x007E00UL } }, // 81 Q
    { 7, { 0x000000UL, 0x0A9000UL, 0x1FF800UL, 0x1D3C00UL, 0x1EB800UL, 0x1FF000UL, 0x1D7800UL, 0x1E2D00UL, 0x040500UL, 0x000000UL } }, // 82 R
    { 6, { 0x000000UL, 0x06A000UL, 0x1FB800UL, 0x2D0000UL, 0x1FE000UL, 0x06F800UL, 0x247800UL, 0x2FF000UL, 0x014000UL, 0x000000UL } }, // 83 S
    { 6, { 0x000000UL, 0x2AA400UL, 0x3FF800UL, 0x038000UL, 0x038000UL, 0x038000UL, 0x038000UL, 0x038000UL, 0x010000UL, 0x000000UL } }, // 84 T
    { 7, { 0x000000UL, 0x191800UL, 0x2D2D00UL, 0x1D2D00UL, 0x1D2D00UL, 0x1D2D00UL, 0x1E3C00UL, 0x0BF800UL, 0x014000UL, 0x000000UL } }, // 85 U
    { 6, { 0x000000UL, 0x281800UL, 0x3C3C00UL, 0x1D3800UL, 0x0E7400UL, 0x0BF000UL, 0x07E000UL, 0x03D000UL, 0x004000UL, 0x000000UL } }, // 86 V
    { 9, { 0x000000UL, 0x182460UL, 0x2C7CF0UL, 0x1DBCF0UL, 0x0EFEE0UL, 0x0FEFD0UL, 0x0BCBC0UL, 0x07CB80UL, 0x010100UL, 0x000000UL } }, // 87 W
    { 6, { 0x000000UL, 0x281800UL, 0x2E7800UL, 0x0BF000UL, 0x03D000UL, 0x07E000UL, 0x0FB400UL, 0x2D3C00UL, 0x100400UL, 0x000000UL } }, // 88 X
    { 6, { 0x000000UL, 0x281800UL, 0x2D3C00UL, 0x0FB000UL, 0x07E000UL, 0x03C000UL, 0x03C000UL, 0x03C000UL, 0x004000UL, 0x000000UL } }, // 89 Y
    { 6, { 0x000000UL, 0x1AA400UL, 0x2FF400UL, 0x01F000UL, 0x03C000UL, 0x0B4000UL, 0x2F5000UL, 0x2FF800UL, 0x055000UL, 0x000000UL } }, // 90 Z
    { 4, { 0x000000UL, 0x1F8000UL, 0x1E4000UL, 0x1C0000UL, 0x1D0000UL, 0x1D0000UL, 0x1D0000UL, 0x1C0000UL, 0x1E4000UL, 0x1F8000UL } }, // 91 [
    { 4, { 0x000000UL, 0x240000UL, 0x380000UL, 0x2C0000UL, 0x0D0000UL, 0x0E0000UL, 0x0B0000UL, 0x074000UL, 0x038000UL, 0x018000UL } }, // 92 backslash
    { 4, { 0x000000UL, 0x1F4000UL, 0x0B8000UL, 0x038000UL, 0x038000UL, 0x038000UL, 0x038000UL, 0x038000UL, 0x078000UL, 0x1F4000UL } }, // 93 ]
    { 6, { 0x000000UL, 0x024000UL, 0x0BC000UL, 0x1DE000UL, 0x387400UL, 0x101400UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL } }, // 94 ^
    { 6, { 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x155400UL, 0x2AA800UL } }, // 95 _
    { 3, { 0x140000UL, 0x1D0000UL, 0x050000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL, 0x000000UL } }, // 96 `
    { 5, { 0x000000UL, 0x000000UL, 0x000000UL, 0x1FD000UL, 0x05F000UL, 0x1FF000UL, 0x3CB000UL, 0x2FF000UL, 0x051000UL, 0x000000UL } }, // 97 a
    { 6, { 0x000000UL, 0x1D0000UL, 0x2D0000UL, 0x1FE000UL, 0x1EB800UL, 0x1C3800UL, 0x1D7800UL, 0x1FF000UL, 0x044000UL, 0x000000UL } }, // 98 b
    { 5, { 0x000000UL, 0x000000UL, 0x000000UL, 0x0BE000UL, 0x2E6000UL, 0x3C0000UL, 0x2D1000UL, 0x0FE000UL, 0x014000UL, 0x000000UL } }, // 99 c
    { 6, { 0x000000UL, 0x007000UL, 0x00B400UL, 0x0BF400UL, 0x2EB400UL, 0x3C7400UL, 0x2DB400UL, 0x1FF400UL, 0x011000UL, 0x000000UL } }, // 100 d
    { 6, { 0x000000UL, 0x000000UL, 0x000000UL, 0x0BE000UL, 0x2DB400UL, 0x2FF400UL, 0x2D1000UL, 0x0FF400UL, 0x014000UL, 0x000000UL } }, // 101 e
    { 4, { 0x000000UL, 0x0B8000UL, 0x1E4000UL, 0x3F4000UL, 0x2E4000UL, 0x1D0000UL, 0x1D0000UL, 0x1D0000UL, 0x040000UL, 0x000000UL } }, // 102 f
    { 6, { 0x000000UL, 0x000000UL, 0x000000UL, 0x0BF400UL, 0x2EB400UL, 0x3C7400UL, 0x2DB400UL, 0x0FF400UL, 0x09F000UL, 0x1FD000UL } }, // 103 g
    { 6, { 0x000000UL, 0x1D0000UL, 0x2D0000UL, 0x1FF000UL, 0x1EB400UL, 0x1C7400UL, 0x1D7400UL, 0x1D7400UL, 0x041000UL, 0x000000UL } }, // 104 h
    { 3, { 0x000000UL, 0x1D0000UL, 0x180000UL, 0x1D0000UL, 0x1D0000UL, 0x1D0000UL, 0x1D0000UL, 0x1D0000UL, 0x040000UL, 0x000000UL } }, // 105 i
    { 4, { 0x000000UL, 0x038000UL, 0x028000UL, 0x0B8000UL, 0x07C000UL, 0x03C000UL, 0x03C000UL, 0x03C000UL, 0x07C000UL, 0x1F4000UL } }, // 106 j
    { 6, { 0x000000UL, 0x1D0000UL, 0x2D0000UL, 0x1DB400UL, 0x1EE000UL, 0x1FC000UL, 0x1EE000UL, 0x1DB400UL, 0x041000UL, 0x000000UL } }, // 107 k
    { 3, { 0x000000UL, 0x1D0000UL, 0x2D0000UL, 0x1D0000UL, 0x1D0000UL, 0x1D0000UL, 0x1D0000UL, 0x1D0000UL, 0x040000UL, 0x000000UL } }, // 108 l
    { 9, { 0x000000UL, 0x000000UL, 0x000000UL, 0x1EEB80UL, 0x1EBAC0UL, 0x1C71D0UL, 0x1D72D0UL, 0x1D72D0UL, 0x041040UL, 0x000000UL } }, // 109 m
    { 6, { 0x000000UL, 0x000000UL, 0x000000UL, 0x1EF000UL, 0x1EB400UL, 0x1C7400UL, 0x1D7400UL, 0x1D7400UL, 0x041000UL, 0x000000UL } }, // 110 n
    { 6, { 0x000000UL, 0x000000UL, 0x000000UL, 0x0BE000UL, 0x2DB400UL, 0x3C3800UL, 0x2C7400UL, 0x1FE000UL, 0x014000UL, 0x000000UL } }, // 111 o
    { 6, { 0x000000UL, 0x000000UL, 0x000000UL, 0x1EE000UL, 0x1EB800UL, 0x1C3800UL, 0x1D7800UL, 0x1FF000UL, 0x1D4000UL, 0x1D0000UL } }, // 112 p
    { 6, { 0x000000UL, 0x000000UL, 0x000000UL, 0x0BF400UL, 0x2EB400UL, 0x3C7400UL, 0x2DB400UL, 0x1FF400UL, 0x01B400UL, 0x007400UL } }, // 113 q
    { 4, { 0x000000UL, 0x000000UL, 0x000000UL, 0x1EC000UL, 0x1F8000UL, 0x1D0000UL, 0x1D0000UL, 0x1D0000UL, 0x040000UL, 0x000000UL } }, // 114 r
    { 5, { 0x000000UL, 0x000000UL, 0x000000UL, 0x1FD000UL, 0x2D5000UL, 0x1F9000UL, 0x16E000UL, 0x2FD000UL, 0x050000UL, 0x000000UL } }, // 115 s
    { 4, { 0x000000UL, 0x040000UL, 0x1D0000UL, 0x3F8000UL, 0x2E4000UL, 0x1D0000UL, 0x1E0000UL, 0x0F8000UL, 0x014000UL, 0x000000UL } }, // 116 t
    { 6, { 0x000000UL, 0x000000UL, 0x000000UL, 0x1C7400UL, 0x2D7400UL, 0x2C7400UL, 0x2DB400UL, 0x1FF400UL, 0x011000UL, 0x000000UL } }, // 117 u
    { 6, { 0x000000UL, 0x000000UL, 0x000000UL, 0x287400UL, 0x2CF000UL, 0x0EE000UL, 0x0FC000UL, 0x078000UL, 0x010000UL, 0x000000UL } }, // 118 v
    { 8, { 0x000000UL, 0x000000UL, 0x000000UL, 0x2CB2C0UL, 0x2DF7C0UL, 0x1EFB40UL, 0x0FAF00UL, 0x0B5F00UL, 0x010400UL, 0x000000UL } }, // 119 w
    { 6, { 0x000000UL, 0x000000UL, 0x000000UL, 0x2CB400UL, 0x0FE000UL, 0x07C000UL, 0x0FE000UL, 0x2DB400UL, 0x101000UL, 0x000000UL } }, // 120 x
    { 5, { 0x000000UL, 0x000000UL, 0x000000UL, 0x287000UL, 0x2CF000UL, 0x0EE000UL, 0x0BC000UL, 0x078000UL, 0x074000UL, 0x0B0000UL } }, // 121 y
    { 5, { 0x000000UL, 0x000000UL, 0x000000UL, 0x2FE000UL, 0x17D000UL, 0x078000UL, 0x1E0000UL, 0x3FE000UL, 0x054000UL, 0x000000UL } }, // 122 z
    { 5, { 0x000000UL, 0x01F000UL, 0x03D000UL, 0x038000UL, 0x074000UL, 0x2E0000UL, 0x074000UL, 0x038000UL, 0x03D000UL, 0x01F000UL } }, // 123 {
    { 2, { 0x000000UL, 0x280000UL, 0x380000UL, 0x380000UL, 0x380000UL, 0x380000UL, 0x380000UL, 0x380000UL, 0x380000UL, 0x280000UL } }, // 124 |
    { 6, { 0x000000UL, 0x1E0000UL, 0x078000UL, 0x03C000UL, 0x02D000UL, 0x00F800UL, 0x02D000UL, 0x03C000UL, 0x078000UL, 0x1E4000UL } }, // 125 }
    { 7, { 0x000000UL, 0x000000UL, 0x000000UL, 0x010100UL, 0x0FC700UL, 0x1CFE00UL, 0x182800UL, 0x000000UL, 0x000000UL, 0x000000UL } }, // 126 ~
};

static const int ui_large_font_height = 19;
static const int ui_large_font_groups = 4;
struct UiLargeGlyph {
    unsigned char width;
    unsigned char rows[ui_large_font_height][ui_large_font_groups];
};

// Tahoma Regular rasterized at 18 pixels with 8x supersampling for wide graphics modes.
#ifdef __TURBOC__
static const UiLargeGlyph far ui_large_font[95] = {
#else
static const UiLargeGlyph ui_large_font[95] = {
#endif
    { 5, { // 32 space
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 2, { // 33 !
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0x60, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0x10, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 6, { // 34 "
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xA1, 0x90, 0x00, 0x00 },
        { 0xF2, 0xD0, 0x00, 0x00 },
        { 0xF2, 0xD0, 0x00, 0x00 },
        { 0xF2, 0xC0, 0x00, 0x00 },
        { 0xF1, 0xC0, 0x00, 0x00 },
        { 0x51, 0x80, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 11, { // 35 #
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x70, 0xA0, 0x00 },
        { 0x00, 0xB0, 0xD0, 0x00 },
        { 0x00, 0xE1, 0xC0, 0x00 },
        { 0x15, 0xE6, 0xD4, 0x00 },
        { 0x2F, 0xFF, 0xFC, 0x00 },
        { 0x02, 0xC3, 0x40, 0x00 },
        { 0x03, 0x87, 0x00, 0x00 },
        { 0x03, 0x4B, 0x00, 0x00 },
        { 0xBF, 0xFF, 0xF0, 0x00 },
        { 0x6F, 0xAE, 0xA0, 0x00 },
        { 0x0A, 0x1C, 0x00, 0x00 },
        { 0x0D, 0x2C, 0x00, 0x00 },
        { 0x1C, 0x38, 0x00, 0x00 },
        { 0x00, 0x10, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 8, { // 36 $
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x01, 0x80, 0x00, 0x00 },
        { 0x02, 0x80, 0x00, 0x00 },
        { 0x06, 0xD4, 0x00, 0x00 },
        { 0x2F, 0xFE, 0x00, 0x00 },
        { 0xB6, 0x8A, 0x00, 0x00 },
        { 0xF2, 0x80, 0x00, 0x00 },
        { 0xF2, 0x80, 0x00, 0x00 },
        { 0xBF, 0xD0, 0x00, 0x00 },
        { 0x1F, 0xFD, 0x00, 0x00 },
        { 0x02, 0xEF, 0x00, 0x00 },
        { 0x02, 0x8B, 0x00, 0x00 },
        { 0x42, 0x8B, 0x00, 0x00 },
        { 0xF6, 0xEE, 0x00, 0x00 },
        { 0xBF, 0xF8, 0x00, 0x00 },
        { 0x02, 0x80, 0x00, 0x00 },
        { 0x02, 0x80, 0x00, 0x00 },
        { 0x02, 0x80, 0x00, 0x00 },
        { 0x00, 0x40, 0x00, 0x00 },
    } },
    { 16, { // 37 %
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x05, 0x00, 0x00, 0x00 },
        { 0x3F, 0xD0, 0x0B, 0x00 },
        { 0xB4, 0xF0, 0x1D, 0x00 },
        { 0xE0, 0xB0, 0x3C, 0x00 },
        { 0xE0, 0xB4, 0x74, 0x00 },
        { 0xE0, 0xB4, 0xF0, 0x00 },
        { 0xF0, 0xF1, 0xD1, 0x90 },
        { 0x7F, 0xE3, 0x8B, 0xFC },
        { 0x1A, 0x47, 0x1E, 0x1E },
        { 0x00, 0x0E, 0x2D, 0x0F },
        { 0x00, 0x2C, 0x2D, 0x0F },
        { 0x00, 0x38, 0x2D, 0x0F },
        { 0x00, 0xB0, 0x1E, 0x1E },
        { 0x00, 0xE0, 0x0B, 0xFC },
        { 0x00, 0x40, 0x01, 0x90 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 13, { // 38 &
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x50, 0x00, 0x00 },
        { 0x0B, 0xFD, 0x00, 0x00 },
        { 0x1E, 0x1F, 0x00, 0x00 },
        { 0x2C, 0x0B, 0x40, 0x00 },
        { 0x2D, 0x0F, 0x00, 0x00 },
        { 0x1F, 0x6E, 0x00, 0x00 },
        { 0x07, 0xF4, 0x78, 0x00 },
        { 0x1E, 0xF4, 0x78, 0x00 },
        { 0x3C, 0x3D, 0x38, 0x00 },
        { 0x78, 0x0F, 0xB4, 0x00 },
        { 0x78, 0x03, 0xF0, 0x00 },
        { 0x7C, 0x01, 0xF4, 0x00 },
        { 0x3E, 0x5B, 0xBD, 0x00 },
        { 0x0F, 0xFE, 0x1F, 0x40 },
        { 0x01, 0x50, 0x01, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 2, { // 39 '
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xA0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0x50, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 5, { // 40 (
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x02, 0x80, 0x00, 0x00 },
        { 0x0B, 0x80, 0x00, 0x00 },
        { 0x1E, 0x00, 0x00, 0x00 },
        { 0x3C, 0x00, 0x00, 0x00 },
        { 0x78, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xE0, 0x00, 0x00, 0x00 },
        { 0xE0, 0x00, 0x00, 0x00 },
        { 0xE0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0x78, 0x00, 0x00, 0x00 },
        { 0x3C, 0x00, 0x00, 0x00 },
        { 0x1E, 0x00, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x02, 0x80, 0x00, 0x00 },
    } },
    { 5, { // 41 )
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xA0, 0x00, 0x00, 0x00 },
        { 0xB8, 0x00, 0x00, 0x00 },
        { 0x2D, 0x00, 0x00, 0x00 },
        { 0x0F, 0x00, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x03, 0x80, 0x00, 0x00 },
        { 0x03, 0xC0, 0x00, 0x00 },
        { 0x02, 0xC0, 0x00, 0x00 },
        { 0x02, 0xC0, 0x00, 0x00 },
        { 0x02, 0xC0, 0x00, 0x00 },
        { 0x02, 0xC0, 0x00, 0x00 },
        { 0x03, 0xC0, 0x00, 0x00 },
        { 0x03, 0x80, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x0F, 0x00, 0x00, 0x00 },
        { 0x2D, 0x00, 0x00, 0x00 },
        { 0x78, 0x00, 0x00, 0x00 },
        { 0xA0, 0x00, 0x00, 0x00 },
    } },
    { 8, { // 42 *
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x02, 0x40, 0x00, 0x00 },
        { 0x02, 0x80, 0x00, 0x00 },
        { 0xB2, 0x8E, 0x00, 0x00 },
        { 0x2F, 0xF8, 0x00, 0x00 },
        { 0x0B, 0xE0, 0x00, 0x00 },
        { 0x2F, 0xF8, 0x00, 0x00 },
        { 0xB2, 0x8E, 0x00, 0x00 },
        { 0x02, 0x80, 0x00, 0x00 },
        { 0x01, 0x40, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 11, { // 43 +
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x34, 0x00, 0x00 },
        { 0x00, 0x78, 0x00, 0x00 },
        { 0x00, 0x74, 0x00, 0x00 },
        { 0x00, 0x34, 0x00, 0x00 },
        { 0x65, 0xB9, 0x64, 0x00 },
        { 0xBF, 0xFF, 0xFC, 0x00 },
        { 0x00, 0x78, 0x00, 0x00 },
        { 0x00, 0x34, 0x00, 0x00 },
        { 0x00, 0x74, 0x00, 0x00 },
        { 0x00, 0x78, 0x00, 0x00 },
        { 0x00, 0x24, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 4, { // 44 ,
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x19, 0x00, 0x00, 0x00 },
        { 0x3D, 0x00, 0x00, 0x00 },
        { 0x78, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xE0, 0x00, 0x00, 0x00 },
        { 0x40, 0x00, 0x00, 0x00 },
    } },
    { 6, { // 45 -
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x2A, 0x90, 0x00, 0x00 },
        { 0x7F, 0xF0, 0x00, 0x00 },
        { 0x15, 0x50, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 3, { // 46 .
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x24, 0x00, 0x00, 0x00 },
        { 0x7C, 0x00, 0x00, 0x00 },
        { 0x7C, 0x00, 0x00, 0x00 },
        { 0x10, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 7, { // 47 /
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x24, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xF0, 0x00, 0x00 },
        { 0x00, 0xE0, 0x00, 0x00 },
        { 0x01, 0xD0, 0x00, 0x00 },
        { 0x02, 0xC0, 0x00, 0x00 },
        { 0x03, 0x80, 0x00, 0x00 },
        { 0x07, 0x40, 0x00, 0x00 },
        { 0x0B, 0x00, 0x00, 0x00 },
        { 0x0E, 0x00, 0x00, 0x00 },
        { 0x1D, 0x00, 0x00, 0x00 },
        { 0x2C, 0x00, 0x00, 0x00 },
        { 0x3C, 0x00, 0x00, 0x00 },
        { 0x38, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xE0, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 10, { // 48 0
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x50, 0x00, 0x00 },
        { 0x0B, 0xFD, 0x00, 0x00 },
        { 0x1F, 0x5F, 0x40, 0x00 },
        { 0x2C, 0x07, 0x80, 0x00 },
        { 0x3C, 0x03, 0xC0, 0x00 },
        { 0x38, 0x02, 0xC0, 0x00 },
        { 0x78, 0x02, 0xD0, 0x00 },
        { 0x78, 0x02, 0xD0, 0x00 },
        { 0x78, 0x02, 0xD0, 0x00 },
        { 0x78, 0x02, 0xC0, 0x00 },
        { 0x3C, 0x03, 0xC0, 0x00 },
        { 0x3C, 0x03, 0x80, 0x00 },
        { 0x1F, 0x5F, 0x40, 0x00 },
        { 0x0B, 0xFE, 0x00, 0x00 },
        { 0x01, 0x54, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 7, { // 49 1
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x07, 0x40, 0x00, 0x00 },
        { 0x6F, 0x40, 0x00, 0x00 },
        { 0xFF, 0x40, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x0B, 0x00, 0x00, 0x00 },
        { 0x5B, 0x90, 0x00, 0x00 },
        { 0xFF, 0xF8, 0x00, 0x00 },
        { 0x15, 0x50, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 9, { // 50 2
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x05, 0x40, 0x00, 0x00 },
        { 0xBF, 0xF4, 0x00, 0x00 },
        { 0xF9, 0xBD, 0x00, 0x00 },
        { 0x40, 0x2E, 0x00, 0x00 },
        { 0x00, 0x1E, 0x00, 0x00 },
        { 0x00, 0x2E, 0x00, 0x00 },
        { 0x00, 0x3D, 0x00, 0x00 },
        { 0x00, 0xB8, 0x00, 0x00 },
        { 0x01, 0xF0, 0x00, 0x00 },
        { 0x07, 0xC0, 0x00, 0x00 },
        { 0x1F, 0x00, 0x00, 0x00 },
        { 0x78, 0x00, 0x00, 0x00 },
        { 0xFA, 0xAA, 0x00, 0x00 },
        { 0xFF, 0xFF, 0x40, 0x00 },
        { 0x15, 0x55, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 9, { // 51 3
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x01, 0x50, 0x00, 0x00 },
        { 0x2F, 0xFE, 0x00, 0x00 },
        { 0x3E, 0x6F, 0x40, 0x00 },
        { 0x10, 0x07, 0x80, 0x00 },
        { 0x00, 0x07, 0x80, 0x00 },
        { 0x00, 0x0F, 0x40, 0x00 },
        { 0x01, 0xFD, 0x00, 0x00 },
        { 0x01, 0xFE, 0x00, 0x00 },
        { 0x00, 0x0B, 0x80, 0x00 },
        { 0x00, 0x03, 0xC0, 0x00 },
        { 0x00, 0x03, 0xC0, 0x00 },
        { 0x00, 0x07, 0x80, 0x00 },
        { 0x79, 0x6F, 0x40, 0x00 },
        { 0x3F, 0xFD, 0x00, 0x00 },
        { 0x05, 0x50, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 10, { // 52 4
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x1F, 0x00, 0x00 },
        { 0x00, 0x3F, 0x00, 0x00 },
        { 0x00, 0xFF, 0x00, 0x00 },
        { 0x03, 0xCF, 0x00, 0x00 },
        { 0x0B, 0x4F, 0x00, 0x00 },
        { 0x2D, 0x0F, 0x00, 0x00 },
        { 0x78, 0x0F, 0x00, 0x00 },
        { 0xBF, 0xFF, 0xE0, 0x00 },
        { 0x6A, 0xAF, 0x90, 0x00 },
        { 0x00, 0x0F, 0x00, 0x00 },
        { 0x00, 0x0F, 0x00, 0x00 },
        { 0x00, 0x0F, 0x00, 0x00 },
        { 0x00, 0x0F, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 8, { // 53 5
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x7F, 0xFF, 0x00, 0x00 },
        { 0x7E, 0xAA, 0x00, 0x00 },
        { 0x74, 0x00, 0x00, 0x00 },
        { 0x78, 0x00, 0x00, 0x00 },
        { 0x78, 0x00, 0x00, 0x00 },
        { 0x7F, 0xF4, 0x00, 0x00 },
        { 0x6A, 0xBD, 0x00, 0x00 },
        { 0x00, 0x1F, 0x00, 0x00 },
        { 0x00, 0x0F, 0x00, 0x00 },
        { 0x00, 0x0F, 0x00, 0x00 },
        { 0x00, 0x1F, 0x00, 0x00 },
        { 0xE5, 0x7D, 0x00, 0x00 },
        { 0xBF, 0xF4, 0x00, 0x00 },
        { 0x15, 0x40, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 10, { // 54 6
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x15, 0x00, 0x00 },
        { 0x01, 0xFF, 0x40, 0x00 },
        { 0x0B, 0xE6, 0x40, 0x00 },
        { 0x1F, 0x00, 0x00, 0x00 },
        { 0x2D, 0x00, 0x00, 0x00 },
        { 0x3C, 0x54, 0x00, 0x00 },
        { 0x3F, 0xFE, 0x00, 0x00 },
        { 0x7E, 0x5B, 0xC0, 0x00 },
        { 0x78, 0x03, 0xD0, 0x00 },
        { 0x78, 0x02, 0xD0, 0x00 },
        { 0x3C, 0x02, 0xD0, 0x00 },
        { 0x3C, 0x03, 0xC0, 0x00 },
        { 0x1F, 0x5B, 0x80, 0x00 },
        { 0x0B, 0xFE, 0x00, 0x00 },
        { 0x00, 0x54, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 9, { // 55 7
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xFF, 0xFF, 0x40, 0x00 },
        { 0xAA, 0xAF, 0x40, 0x00 },
        { 0x00, 0x0F, 0x00, 0x00 },
        { 0x00, 0x1E, 0x00, 0x00 },
        { 0x00, 0x3C, 0x00, 0x00 },
        { 0x00, 0x78, 0x00, 0x00 },
        { 0x00, 0xF0, 0x00, 0x00 },
        { 0x02, 0xE0, 0x00, 0x00 },
        { 0x03, 0xC0, 0x00, 0x00 },
        { 0x0B, 0x80, 0x00, 0x00 },
        { 0x0F, 0x00, 0x00, 0x00 },
        { 0x2E, 0x00, 0x00, 0x00 },
        { 0x3C, 0x00, 0x00, 0x00 },
        { 0x10, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 10, { // 56 8
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x50, 0x00, 0x00 },
        { 0x0B, 0xFE, 0x00, 0x00 },
        { 0x2E, 0x0B, 0x80, 0x00 },
        { 0x3C, 0x03, 0xC0, 0x00 },
        { 0x3C, 0x03, 0xC0, 0x00 },
        { 0x2E, 0x07, 0x80, 0x00 },
        { 0x0B, 0xEE, 0x00, 0x00 },
        { 0x0B, 0xFE, 0x00, 0x00 },
        { 0x2D, 0x1B, 0x80, 0x00 },
        { 0x78, 0x03, 0xD0, 0x00 },
        { 0x78, 0x02, 0xD0, 0x00 },
        { 0x7C, 0x02, 0xD0, 0x00 },
        { 0x2E, 0x0B, 0x80, 0x00 },
        { 0x0B, 0xFE, 0x00, 0x00 },
        { 0x01, 0xA4, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 10, { // 57 9
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x50, 0x00, 0x00 },
        { 0x0B, 0xFD, 0x00, 0x00 },
        { 0x2E, 0x5F, 0x40, 0x00 },
        { 0x3C, 0x07, 0x80, 0x00 },
        { 0x78, 0x03, 0xC0, 0x00 },
        { 0x78, 0x02, 0xD0, 0x00 },
        { 0x78, 0x02, 0xD0, 0x00 },
        { 0x3E, 0x5B, 0xD0, 0x00 },
        { 0x1F, 0xFF, 0xC0, 0x00 },
        { 0x01, 0x93, 0xC0, 0x00 },
        { 0x00, 0x03, 0x80, 0x00 },
        { 0x00, 0x0B, 0x40, 0x00 },
        { 0x05, 0x7E, 0x00, 0x00 },
        { 0x1F, 0xF8, 0x00, 0x00 },
        { 0x05, 0x40, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 3, { // 58 :
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xA4, 0x00, 0x00, 0x00 },
        { 0xF4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x64, 0x00, 0x00, 0x00 },
        { 0xF4, 0x00, 0x00, 0x00 },
        { 0xF4, 0x00, 0x00, 0x00 },
        { 0x10, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 4, { // 59 ;
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x29, 0x00, 0x00, 0x00 },
        { 0x3D, 0x00, 0x00, 0x00 },
        { 0x2D, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x19, 0x00, 0x00, 0x00 },
        { 0x2E, 0x00, 0x00, 0x00 },
        { 0x3C, 0x00, 0x00, 0x00 },
        { 0x38, 0x00, 0x00, 0x00 },
        { 0x74, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0x50, 0x00, 0x00, 0x00 },
    } },
    { 11, { // 60 <
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x14, 0x00 },
        { 0x00, 0x01, 0xF4, 0x00 },
        { 0x00, 0x2F, 0xD0, 0x00 },
        { 0x02, 0xFD, 0x00, 0x00 },
        { 0x2F, 0x90, 0x00, 0x00 },
        { 0x7E, 0x00, 0x00, 0x00 },
        { 0x1B, 0xE0, 0x00, 0x00 },
        { 0x01, 0xBE, 0x00, 0x00 },
        { 0x00, 0x1B, 0xE0, 0x00 },
        { 0x00, 0x01, 0xB4, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 11, { // 61 =
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x15, 0x55, 0x50, 0x00 },
        { 0x7F, 0xFF, 0xF8, 0x00 },
        { 0x15, 0x55, 0x50, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x6A, 0xAA, 0xA4, 0x00 },
        { 0x7F, 0xFF, 0xF8, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 10, { // 62 >
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x80, 0x00, 0x00, 0x00 },
        { 0xF8, 0x00, 0x00, 0x00 },
        { 0x6F, 0x80, 0x00, 0x00 },
        { 0x06, 0xF9, 0x00, 0x00 },
        { 0x00, 0x2F, 0x80, 0x00 },
        { 0x00, 0x0B, 0xE0, 0x00 },
        { 0x00, 0x7F, 0x40, 0x00 },
        { 0x0B, 0xF4, 0x00, 0x00 },
        { 0xBF, 0x40, 0x00, 0x00 },
        { 0xE4, 0x00, 0x00, 0x00 },
        { 0x40, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 7, { // 63 ?
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x05, 0x40, 0x00, 0x00 },
        { 0xFF, 0xE0, 0x00, 0x00 },
        { 0xE5, 0xB8, 0x00, 0x00 },
        { 0x00, 0x3C, 0x00, 0x00 },
        { 0x00, 0x3C, 0x00, 0x00 },
        { 0x00, 0x3C, 0x00, 0x00 },
        { 0x00, 0xF4, 0x00, 0x00 },
        { 0x07, 0xD0, 0x00, 0x00 },
        { 0x0F, 0x00, 0x00, 0x00 },
        { 0x0F, 0x00, 0x00, 0x00 },
        { 0x0A, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x0E, 0x00, 0x00, 0x00 },
        { 0x0F, 0x00, 0x00, 0x00 },
        { 0x04, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 15, { // 64 @
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x05, 0x40, 0x00 },
        { 0x00, 0xBF, 0xF9, 0x00 },
        { 0x07, 0xD0, 0x1F, 0x40 },
        { 0x1E, 0x00, 0x02, 0xC0 },
        { 0x3C, 0x1F, 0xA4, 0xE0 },
        { 0x74, 0xBE, 0xF8, 0x70 },
        { 0xB0, 0xE0, 0x38, 0x34 },
        { 0xE1, 0xD0, 0x38, 0x38 },
        { 0xE2, 0xD0, 0x38, 0x38 },
        { 0xE1, 0xD0, 0x38, 0x34 },
        { 0xB0, 0xE0, 0x78, 0x30 },
        { 0x70, 0xBE, 0xF9, 0xB0 },
        { 0x3C, 0x2F, 0x6F, 0xD0 },
        { 0x1E, 0x00, 0x00, 0x00 },
        { 0x07, 0xE5, 0x54, 0x00 },
        { 0x00, 0xBF, 0xF8, 0x00 },
        { 0x00, 0x01, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 11, { // 65 A
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0xB8, 0x00, 0x00 },
        { 0x01, 0xFC, 0x00, 0x00 },
        { 0x02, 0xEE, 0x00, 0x00 },
        { 0x03, 0xCF, 0x00, 0x00 },
        { 0x07, 0x8B, 0x00, 0x00 },
        { 0x0B, 0x47, 0x80, 0x00 },
        { 0x0F, 0x03, 0xC0, 0x00 },
        { 0x1E, 0x03, 0xC0, 0x00 },
        { 0x2F, 0xFF, 0xE0, 0x00 },
        { 0x3E, 0xAA, 0xF0, 0x00 },
        { 0x78, 0x00, 0xF0, 0x00 },
        { 0xB4, 0x00, 0xB8, 0x00 },
        { 0xF0, 0x00, 0x3C, 0x00 },
        { 0x40, 0x00, 0x04, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 10, { // 66 B
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xBF, 0xFD, 0x00, 0x00 },
        { 0xBA, 0xAF, 0x40, 0x00 },
        { 0xB0, 0x07, 0x80, 0x00 },
        { 0xB4, 0x07, 0x80, 0x00 },
        { 0xB0, 0x0B, 0x40, 0x00 },
        { 0xBF, 0xFD, 0x00, 0x00 },
        { 0xBF, 0xFF, 0x40, 0x00 },
        { 0xB4, 0x07, 0xC0, 0x00 },
        { 0xB4, 0x02, 0xD0, 0x00 },
        { 0xB4, 0x02, 0xD0, 0x00 },
        { 0xB0, 0x03, 0xC0, 0x00 },
        { 0xBA, 0xAF, 0x80, 0x00 },
        { 0xBF, 0xFD, 0x00, 0x00 },
        { 0x15, 0x40, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 11, { // 67 C
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x15, 0x00, 0x00 },
        { 0x02, 0xFF, 0xE4, 0x00 },
        { 0x0B, 0xE6, 0xB8, 0x00 },
        { 0x1F, 0x00, 0x18, 0x00 },
        { 0x3C, 0x00, 0x00, 0x00 },
        { 0x7C, 0x00, 0x00, 0x00 },
        { 0x78, 0x00, 0x00, 0x00 },
        { 0x78, 0x00, 0x00, 0x00 },
        { 0x78, 0x00, 0x00, 0x00 },
        { 0x78, 0x00, 0x00, 0x00 },
        { 0x3C, 0x00, 0x00, 0x00 },
        { 0x2E, 0x00, 0x18, 0x00 },
        { 0x0F, 0xD5, 0xB8, 0x00 },
        { 0x02, 0xFF, 0xE4, 0x00 },
        { 0x00, 0x15, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 11, { // 68 D
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xBF, 0xF9, 0x00, 0x00 },
        { 0xBA, 0xBF, 0x80, 0x00 },
        { 0xB0, 0x07, 0xE0, 0x00 },
        { 0xB4, 0x00, 0xF4, 0x00 },
        { 0xB4, 0x00, 0xB8, 0x00 },
        { 0xB4, 0x00, 0x78, 0x00 },
        { 0xB4, 0x00, 0x3C, 0x00 },
        { 0xB4, 0x00, 0x78, 0x00 },
        { 0xB4, 0x00, 0x78, 0x00 },
        { 0xB4, 0x00, 0xF4, 0x00 },
        { 0xB0, 0x02, 0xE0, 0x00 },
        { 0xBA, 0xAF, 0x80, 0x00 },
        { 0xBF, 0xFD, 0x00, 0x00 },
        { 0x15, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 9, { // 69 E
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xBF, 0xFF, 0x80, 0x00 },
        { 0xBA, 0xAA, 0x40, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xBF, 0xFF, 0x40, 0x00 },
        { 0xBF, 0xFF, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xBA, 0xAA, 0x40, 0x00 },
        { 0xBF, 0xFF, 0x80, 0x00 },
        { 0x15, 0x55, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 9, { // 70 F
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xBF, 0xFF, 0x40, 0x00 },
        { 0xBA, 0xAA, 0x40, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xBF, 0xFF, 0x00, 0x00 },
        { 0xBF, 0xFF, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0x10, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 12, { // 71 G
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x15, 0x00, 0x00 },
        { 0x01, 0xFF, 0xF8, 0x00 },
        { 0x0B, 0xE5, 0xBD, 0x00 },
        { 0x1F, 0x00, 0x09, 0x00 },
        { 0x3D, 0x00, 0x00, 0x00 },
        { 0x7C, 0x00, 0x00, 0x00 },
        { 0x78, 0x00, 0x00, 0x00 },
        { 0x78, 0x06, 0xA8, 0x00 },
        { 0x78, 0x0B, 0xFD, 0x00 },
        { 0x7C, 0x00, 0x2D, 0x00 },
        { 0x3C, 0x00, 0x2D, 0x00 },
        { 0x2E, 0x00, 0x2D, 0x00 },
        { 0x0B, 0xE5, 0x7D, 0x00 },
        { 0x02, 0xFF, 0xF8, 0x00 },
        { 0x00, 0x15, 0x40, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 10, { // 72 H
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0xF0, 0x00 },
        { 0xB4, 0x00, 0xF0, 0x00 },
        { 0xB4, 0x00, 0xF0, 0x00 },
        { 0xB4, 0x00, 0xF0, 0x00 },
        { 0xB4, 0x00, 0xF0, 0x00 },
        { 0xBF, 0xFF, 0xF0, 0x00 },
        { 0xBF, 0xFF, 0xF0, 0x00 },
        { 0xB0, 0x00, 0xF0, 0x00 },
        { 0xB4, 0x00, 0xF0, 0x00 },
        { 0xB4, 0x00, 0xF0, 0x00 },
        { 0xB4, 0x00, 0xF0, 0x00 },
        { 0xB4, 0x00, 0xF0, 0x00 },
        { 0xB4, 0x00, 0xF0, 0x00 },
        { 0x10, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 6, { // 73 I
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x7F, 0xF0, 0x00, 0x00 },
        { 0x2B, 0x90, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x1B, 0x90, 0x00, 0x00 },
        { 0x7F, 0xF0, 0x00, 0x00 },
        { 0x15, 0x50, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 7, { // 74 J
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x1F, 0xF4, 0x00, 0x00 },
        { 0x0A, 0xB4, 0x00, 0x00 },
        { 0x00, 0x74, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x96, 0xF0, 0x00, 0x00 },
        { 0xFF, 0xD0, 0x00, 0x00 },
        { 0x15, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 10, { // 75 K
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xB4, 0x03, 0xD0, 0x00 },
        { 0xB4, 0x0F, 0x40, 0x00 },
        { 0xB4, 0x2D, 0x00, 0x00 },
        { 0xB4, 0xB8, 0x00, 0x00 },
        { 0xB2, 0xE0, 0x00, 0x00 },
        { 0xBB, 0x80, 0x00, 0x00 },
        { 0xBF, 0x80, 0x00, 0x00 },
        { 0xBA, 0xE0, 0x00, 0x00 },
        { 0xB0, 0xF4, 0x00, 0x00 },
        { 0xB4, 0x7D, 0x00, 0x00 },
        { 0xB4, 0x1F, 0x00, 0x00 },
        { 0xB4, 0x0B, 0x80, 0x00 },
        { 0xB4, 0x03, 0xE0, 0x00 },
        { 0x10, 0x00, 0x50, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 8, { // 76 L
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xBA, 0xAA, 0x00, 0x00 },
        { 0xBF, 0xFF, 0x00, 0x00 },
        { 0x15, 0x54, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 12, { // 77 M
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xBC, 0x00, 0x3E, 0x00 },
        { 0xBE, 0x00, 0xBE, 0x00 },
        { 0xBF, 0x00, 0xFE, 0x00 },
        { 0xB7, 0x41, 0xDE, 0x00 },
        { 0xB3, 0xC3, 0x8E, 0x00 },
        { 0xB1, 0xD3, 0x4E, 0x00 },
        { 0xB0, 0xEB, 0x1E, 0x00 },
        { 0xB0, 0xBD, 0x1E, 0x00 },
        { 0xB0, 0x3C, 0x1E, 0x00 },
        { 0xB0, 0x14, 0x1E, 0x00 },
        { 0xB0, 0x00, 0x1E, 0x00 },
        { 0xB0, 0x00, 0x1E, 0x00 },
        { 0xB0, 0x00, 0x1E, 0x00 },
        { 0x10, 0x00, 0x04, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 10, { // 78 N
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xBD, 0x00, 0xF0, 0x00 },
        { 0xBE, 0x00, 0xF0, 0x00 },
        { 0xBF, 0x40, 0xF0, 0x00 },
        { 0xB7, 0x80, 0xF0, 0x00 },
        { 0xB2, 0xD0, 0xF0, 0x00 },
        { 0xB0, 0xE0, 0xF0, 0x00 },
        { 0xB0, 0xB4, 0xF0, 0x00 },
        { 0xB0, 0x38, 0xF0, 0x00 },
        { 0xB0, 0x2D, 0xF0, 0x00 },
        { 0xB0, 0x0F, 0xF0, 0x00 },
        { 0xB0, 0x0B, 0xF0, 0x00 },
        { 0xB0, 0x03, 0xF0, 0x00 },
        { 0xB0, 0x02, 0xF0, 0x00 },
        { 0x10, 0x00, 0x40, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 13, { // 79 O
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x15, 0x00, 0x00 },
        { 0x02, 0xFF, 0xE0, 0x00 },
        { 0x0B, 0xE6, 0xF8, 0x00 },
        { 0x2E, 0x00, 0x3D, 0x00 },
        { 0x3C, 0x00, 0x1F, 0x00 },
        { 0x78, 0x00, 0x0F, 0x00 },
        { 0x78, 0x00, 0x0B, 0x40 },
        { 0x78, 0x00, 0x0B, 0x40 },
        { 0x78, 0x00, 0x0B, 0x40 },
        { 0x78, 0x00, 0x0F, 0x00 },
        { 0x3C, 0x00, 0x0F, 0x00 },
        { 0x2E, 0x00, 0x2E, 0x00 },
        { 0x0F, 0x95, 0xF8, 0x00 },
        { 0x02, 0xFF, 0xE0, 0x00 },
        { 0x00, 0x19, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 9, { // 80 P
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xBF, 0xF8, 0x00, 0x00 },
        { 0xBA, 0xBF, 0x00, 0x00 },
        { 0xB0, 0x0B, 0x80, 0x00 },
        { 0xB4, 0x07, 0x80, 0x00 },
        { 0xB4, 0x07, 0x80, 0x00 },
        { 0xB0, 0x0B, 0x40, 0x00 },
        { 0xB9, 0x6F, 0x00, 0x00 },
        { 0xBF, 0xF8, 0x00, 0x00 },
        { 0xB9, 0x40, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0x10, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 13, { // 81 Q
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x15, 0x00, 0x00 },
        { 0x02, 0xFF, 0xE0, 0x00 },
        { 0x0B, 0xE6, 0xF8, 0x00 },
        { 0x2E, 0x00, 0x3D, 0x00 },
        { 0x3C, 0x00, 0x1F, 0x00 },
        { 0x78, 0x00, 0x0F, 0x00 },
        { 0x78, 0x00, 0x0B, 0x40 },
        { 0x78, 0x00, 0x0B, 0x40 },
        { 0x78, 0x00, 0x0B, 0x40 },
        { 0x78, 0x00, 0x0F, 0x00 },
        { 0x3C, 0x00, 0x0F, 0x00 },
        { 0x2E, 0x00, 0x2D, 0x00 },
        { 0x0F, 0x95, 0xF8, 0x00 },
        { 0x02, 0xFF, 0xE0, 0x00 },
        { 0x00, 0x1B, 0x80, 0x00 },
        { 0x00, 0x03, 0xD1, 0x00 },
        { 0x00, 0x01, 0xFF, 0x40 },
        { 0x00, 0x00, 0x6A, 0x00 },
    } },
    { 11, { // 82 R
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xBF, 0xF8, 0x00, 0x00 },
        { 0xBA, 0xBF, 0x00, 0x00 },
        { 0xB0, 0x0B, 0x80, 0x00 },
        { 0xB4, 0x07, 0x80, 0x00 },
        { 0xB4, 0x07, 0x80, 0x00 },
        { 0xB0, 0x0F, 0x40, 0x00 },
        { 0xBA, 0xBE, 0x00, 0x00 },
        { 0xBF, 0xF4, 0x00, 0x00 },
        { 0xB4, 0xB8, 0x00, 0x00 },
        { 0xB4, 0x2E, 0x00, 0x00 },
        { 0xB4, 0x0F, 0x80, 0x00 },
        { 0xB4, 0x03, 0xD0, 0x00 },
        { 0xB4, 0x01, 0xF4, 0x00 },
        { 0x10, 0x00, 0x10, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 10, { // 83 S
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x54, 0x00, 0x00 },
        { 0x0B, 0xFF, 0x80, 0x00 },
        { 0x2F, 0x9B, 0xD0, 0x00 },
        { 0x3C, 0x00, 0x50, 0x00 },
        { 0x78, 0x00, 0x00, 0x00 },
        { 0x3D, 0x00, 0x00, 0x00 },
        { 0x2F, 0x94, 0x00, 0x00 },
        { 0x0B, 0xFF, 0x40, 0x00 },
        { 0x00, 0x6F, 0xD0, 0x00 },
        { 0x00, 0x02, 0xE0, 0x00 },
        { 0x00, 0x01, 0xE0, 0x00 },
        { 0x60, 0x02, 0xE0, 0x00 },
        { 0x7E, 0x5B, 0xC0, 0x00 },
        { 0x2F, 0xFF, 0x40, 0x00 },
        { 0x01, 0x54, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 11, { // 84 T
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xFF, 0xFF, 0xF8, 0x00 },
        { 0xAA, 0xFA, 0xA4, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0x10, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 10, { // 85 U
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0xE0, 0x00 },
        { 0xF0, 0x00, 0xF0, 0x00 },
        { 0xF0, 0x00, 0xF0, 0x00 },
        { 0xF0, 0x00, 0xF0, 0x00 },
        { 0xF0, 0x00, 0xF0, 0x00 },
        { 0xF0, 0x00, 0xF0, 0x00 },
        { 0xF0, 0x00, 0xF0, 0x00 },
        { 0xF0, 0x00, 0xF0, 0x00 },
        { 0xF0, 0x00, 0xF0, 0x00 },
        { 0xB0, 0x01, 0xE0, 0x00 },
        { 0xB8, 0x02, 0xE0, 0x00 },
        { 0x3E, 0x5B, 0xC0, 0x00 },
        { 0x1F, 0xFF, 0x40, 0x00 },
        { 0x01, 0x54, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 11, { // 86 V
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x38, 0x00 },
        { 0xB4, 0x00, 0xB8, 0x00 },
        { 0x78, 0x00, 0xF0, 0x00 },
        { 0x3C, 0x00, 0xE0, 0x00 },
        { 0x2D, 0x02, 0xD0, 0x00 },
        { 0x1F, 0x03, 0xC0, 0x00 },
        { 0x0F, 0x03, 0x80, 0x00 },
        { 0x0B, 0x4B, 0x40, 0x00 },
        { 0x03, 0x8F, 0x00, 0x00 },
        { 0x03, 0xDE, 0x00, 0x00 },
        { 0x02, 0xFD, 0x00, 0x00 },
        { 0x00, 0xFC, 0x00, 0x00 },
        { 0x00, 0xB8, 0x00, 0x00 },
        { 0x00, 0x10, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 16, { // 87 W
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xB4, 0x02, 0xD0, 0x0B },
        { 0x78, 0x03, 0xE0, 0x0F },
        { 0x38, 0x07, 0xF0, 0x1E },
        { 0x3C, 0x0B, 0xB0, 0x2D },
        { 0x2D, 0x0E, 0x74, 0x3C },
        { 0x1E, 0x0E, 0x38, 0x3C },
        { 0x0E, 0x1D, 0x3C, 0x78 },
        { 0x0F, 0x2C, 0x2C, 0xB4 },
        { 0x0B, 0x2C, 0x1C, 0xB0 },
        { 0x07, 0xB8, 0x0E, 0xF0 },
        { 0x03, 0xF4, 0x0F, 0xE0 },
        { 0x03, 0xF0, 0x0B, 0xD0 },
        { 0x02, 0xE0, 0x07, 0xC0 },
        { 0x00, 0x40, 0x01, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 11, { // 88 X
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xB8, 0x00, 0xB4, 0x00 },
        { 0x3D, 0x01, 0xE0, 0x00 },
        { 0x1F, 0x03, 0xC0, 0x00 },
        { 0x0B, 0x8B, 0x40, 0x00 },
        { 0x03, 0xDE, 0x00, 0x00 },
        { 0x01, 0xFC, 0x00, 0x00 },
        { 0x00, 0xF8, 0x00, 0x00 },
        { 0x01, 0xFC, 0x00, 0x00 },
        { 0x03, 0xEE, 0x00, 0x00 },
        { 0x0B, 0x4F, 0x40, 0x00 },
        { 0x1E, 0x07, 0xC0, 0x00 },
        { 0x3C, 0x02, 0xE0, 0x00 },
        { 0xB8, 0x00, 0xF4, 0x00 },
        { 0x50, 0x00, 0x10, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 11, { // 89 Y
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0xB4, 0x00 },
        { 0x7C, 0x01, 0xE0, 0x00 },
        { 0x2E, 0x03, 0xC0, 0x00 },
        { 0x0F, 0x07, 0x80, 0x00 },
        { 0x07, 0x8F, 0x00, 0x00 },
        { 0x03, 0xED, 0x00, 0x00 },
        { 0x01, 0xF8, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x00, 0x10, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 10, { // 90 Z
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x7F, 0xFF, 0xE0, 0x00 },
        { 0x2A, 0xAB, 0xE0, 0x00 },
        { 0x00, 0x03, 0xC0, 0x00 },
        { 0x00, 0x0F, 0x40, 0x00 },
        { 0x00, 0x2E, 0x00, 0x00 },
        { 0x00, 0x7C, 0x00, 0x00 },
        { 0x00, 0xF4, 0x00, 0x00 },
        { 0x02, 0xE0, 0x00, 0x00 },
        { 0x07, 0x80, 0x00, 0x00 },
        { 0x0F, 0x00, 0x00, 0x00 },
        { 0x2D, 0x00, 0x00, 0x00 },
        { 0x7E, 0xAA, 0x90, 0x00 },
        { 0xBF, 0xFF, 0xF0, 0x00 },
        { 0x15, 0x55, 0x40, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 5, { // 91 [
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x6A, 0x80, 0x00, 0x00 },
        { 0xBF, 0xC0, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0xBF, 0xC0, 0x00, 0x00 },
        { 0x6A, 0x80, 0x00, 0x00 },
    } },
    { 7, { // 92 backslash
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x60, 0x00, 0x00, 0x00 },
        { 0x78, 0x00, 0x00, 0x00 },
        { 0x3C, 0x00, 0x00, 0x00 },
        { 0x2C, 0x00, 0x00, 0x00 },
        { 0x1D, 0x00, 0x00, 0x00 },
        { 0x0E, 0x00, 0x00, 0x00 },
        { 0x0B, 0x00, 0x00, 0x00 },
        { 0x07, 0x40, 0x00, 0x00 },
        { 0x03, 0x80, 0x00, 0x00 },
        { 0x02, 0xC0, 0x00, 0x00 },
        { 0x01, 0xD0, 0x00, 0x00 },
        { 0x00, 0xE0, 0x00, 0x00 },
        { 0x00, 0xF0, 0x00, 0x00 },
        { 0x00, 0xB0, 0x00, 0x00 },
        { 0x00, 0x38, 0x00, 0x00 },
        { 0x00, 0x3C, 0x00, 0x00 },
        { 0x00, 0x2C, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 5, { // 93 ]
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xAA, 0x40, 0x00, 0x00 },
        { 0xBF, 0x80, 0x00, 0x00 },
        { 0x03, 0x80, 0x00, 0x00 },
        { 0x03, 0x80, 0x00, 0x00 },
        { 0x03, 0x80, 0x00, 0x00 },
        { 0x03, 0x80, 0x00, 0x00 },
        { 0x03, 0x80, 0x00, 0x00 },
        { 0x03, 0x80, 0x00, 0x00 },
        { 0x03, 0x80, 0x00, 0x00 },
        { 0x03, 0x80, 0x00, 0x00 },
        { 0x03, 0x80, 0x00, 0x00 },
        { 0x03, 0x80, 0x00, 0x00 },
        { 0x03, 0x80, 0x00, 0x00 },
        { 0x03, 0x80, 0x00, 0x00 },
        { 0x03, 0x80, 0x00, 0x00 },
        { 0x03, 0x80, 0x00, 0x00 },
        { 0xFF, 0x80, 0x00, 0x00 },
        { 0xAA, 0x40, 0x00, 0x00 },
    } },
    { 11, { // 94 ^
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x78, 0x00, 0x00 },
        { 0x00, 0xFD, 0x00, 0x00 },
        { 0x02, 0xCF, 0x00, 0x00 },
        { 0x07, 0x47, 0x80, 0x00 },
        { 0x0F, 0x02, 0xD0, 0x00 },
        { 0x2C, 0x00, 0xF0, 0x00 },
        { 0x78, 0x00, 0x78, 0x00 },
        { 0x50, 0x00, 0x04, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 10, { // 95 _
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xAA, 0xAA, 0xA0, 0x00 },
        { 0xFF, 0xFF, 0xF0, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 4, { // 96 `
        { 0x64, 0x00, 0x00, 0x00 },
        { 0x3C, 0x00, 0x00, 0x00 },
        { 0x1E, 0x00, 0x00, 0x00 },
        { 0x0A, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 9, { // 97 a
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x2F, 0xF9, 0x00, 0x00 },
        { 0x2E, 0xAF, 0x00, 0x00 },
        { 0x00, 0x0B, 0x40, 0x00 },
        { 0x00, 0x5B, 0x80, 0x00 },
        { 0x1B, 0xFF, 0x80, 0x00 },
        { 0x3E, 0x47, 0x80, 0x00 },
        { 0x78, 0x07, 0x80, 0x00 },
        { 0xB4, 0x07, 0x80, 0x00 },
        { 0x7D, 0x6F, 0x80, 0x00 },
        { 0x2F, 0xFB, 0x80, 0x00 },
        { 0x05, 0x41, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 9, { // 98 b
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xA0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF7, 0xF8, 0x00, 0x00 },
        { 0xFF, 0xBE, 0x00, 0x00 },
        { 0xF4, 0x0F, 0x40, 0x00 },
        { 0xF0, 0x07, 0x80, 0x00 },
        { 0xF0, 0x07, 0x80, 0x00 },
        { 0xF0, 0x07, 0x80, 0x00 },
        { 0xF0, 0x07, 0x80, 0x00 },
        { 0xF0, 0x0B, 0x40, 0x00 },
        { 0xF9, 0x6E, 0x00, 0x00 },
        { 0xFF, 0xF8, 0x00, 0x00 },
        { 0x01, 0x50, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 9, { // 99 c
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x06, 0xFE, 0x00, 0x00 },
        { 0x1F, 0xAF, 0x40, 0x00 },
        { 0x3D, 0x01, 0x00, 0x00 },
        { 0x78, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0xB4, 0x00, 0x00, 0x00 },
        { 0x78, 0x00, 0x00, 0x00 },
        { 0x3C, 0x00, 0x00, 0x00 },
        { 0x2E, 0x5B, 0x40, 0x00 },
        { 0x0B, 0xFF, 0x00, 0x00 },
        { 0x00, 0x54, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 9, { // 100 d
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x02, 0x80, 0x00 },
        { 0x00, 0x03, 0xC0, 0x00 },
        { 0x00, 0x03, 0xC0, 0x00 },
        { 0x00, 0x03, 0xC0, 0x00 },
        { 0x07, 0xFB, 0xC0, 0x00 },
        { 0x1F, 0xAF, 0xC0, 0x00 },
        { 0x3D, 0x03, 0xC0, 0x00 },
        { 0x78, 0x03, 0xC0, 0x00 },
        { 0x74, 0x03, 0xC0, 0x00 },
        { 0xB4, 0x03, 0xC0, 0x00 },
        { 0x78, 0x03, 0xC0, 0x00 },
        { 0x78, 0x03, 0xC0, 0x00 },
        { 0x2E, 0x6F, 0xC0, 0x00 },
        { 0x0F, 0xFB, 0xC0, 0x00 },
        { 0x01, 0x50, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 9, { // 101 e
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x07, 0xFD, 0x00, 0x00 },
        { 0x1F, 0xAF, 0x40, 0x00 },
        { 0x3C, 0x03, 0xC0, 0x00 },
        { 0x78, 0x02, 0xC0, 0x00 },
        { 0x7F, 0xFF, 0xC0, 0x00 },
        { 0xBA, 0xAA, 0x40, 0x00 },
        { 0x74, 0x00, 0x00, 0x00 },
        { 0x3C, 0x00, 0x00, 0x00 },
        { 0x2F, 0x56, 0xC0, 0x00 },
        { 0x0B, 0xFF, 0x80, 0x00 },
        { 0x00, 0x54, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 7, { // 102 f
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x02, 0xA4, 0x00, 0x00 },
        { 0x0F, 0xF8, 0x00, 0x00 },
        { 0x1E, 0x00, 0x00, 0x00 },
        { 0x2C, 0x00, 0x00, 0x00 },
        { 0xBF, 0xE0, 0x00, 0x00 },
        { 0xBF, 0xA0, 0x00, 0x00 },
        { 0x2C, 0x00, 0x00, 0x00 },
        { 0x2D, 0x00, 0x00, 0x00 },
        { 0x2D, 0x00, 0x00, 0x00 },
        { 0x2D, 0x00, 0x00, 0x00 },
        { 0x2D, 0x00, 0x00, 0x00 },
        { 0x2D, 0x00, 0x00, 0x00 },
        { 0x2D, 0x00, 0x00, 0x00 },
        { 0x2D, 0x00, 0x00, 0x00 },
        { 0x04, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 9, { // 103 g
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x07, 0xFA, 0x80, 0x00 },
        { 0x1F, 0xAF, 0xC0, 0x00 },
        { 0x3C, 0x03, 0xC0, 0x00 },
        { 0x78, 0x03, 0xC0, 0x00 },
        { 0xB4, 0x03, 0xC0, 0x00 },
        { 0xB4, 0x03, 0xC0, 0x00 },
        { 0x78, 0x03, 0xC0, 0x00 },
        { 0x3C, 0x07, 0xC0, 0x00 },
        { 0x2F, 0xBF, 0xC0, 0x00 },
        { 0x0B, 0xF7, 0xC0, 0x00 },
        { 0x00, 0x03, 0xC0, 0x00 },
        { 0x10, 0x0B, 0x80, 0x00 },
        { 0x2F, 0xFF, 0x00, 0x00 },
        { 0x1B, 0xF8, 0x00, 0x00 },
    } },
    { 8, { // 104 h
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xA0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF6, 0xF8, 0x00, 0x00 },
        { 0xFF, 0xBE, 0x00, 0x00 },
        { 0xF8, 0x0F, 0x00, 0x00 },
        { 0xF0, 0x0F, 0x00, 0x00 },
        { 0xF0, 0x0B, 0x00, 0x00 },
        { 0xF0, 0x0B, 0x00, 0x00 },
        { 0xF0, 0x0B, 0x00, 0x00 },
        { 0xF0, 0x0B, 0x00, 0x00 },
        { 0xF0, 0x0B, 0x00, 0x00 },
        { 0xF0, 0x0B, 0x00, 0x00 },
        { 0x10, 0x01, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 2, { // 105 i
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x10, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xA0, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xA0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0x10, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 5, { // 106 j
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x03, 0xC0, 0x00, 0x00 },
        { 0x02, 0x80, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x2F, 0x80, 0x00, 0x00 },
        { 0x1B, 0xC0, 0x00, 0x00 },
        { 0x02, 0xC0, 0x00, 0x00 },
        { 0x03, 0xC0, 0x00, 0x00 },
        { 0x03, 0xC0, 0x00, 0x00 },
        { 0x03, 0xC0, 0x00, 0x00 },
        { 0x03, 0xC0, 0x00, 0x00 },
        { 0x03, 0xC0, 0x00, 0x00 },
        { 0x03, 0xC0, 0x00, 0x00 },
        { 0x03, 0xC0, 0x00, 0x00 },
        { 0x03, 0xC0, 0x00, 0x00 },
        { 0x03, 0xC0, 0x00, 0x00 },
        { 0xBF, 0x40, 0x00, 0x00 },
        { 0xBD, 0x00, 0x00, 0x00 },
    } },
    { 8, { // 107 k
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xA0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x2D, 0x00, 0x00 },
        { 0xF0, 0x78, 0x00, 0x00 },
        { 0xF1, 0xE0, 0x00, 0x00 },
        { 0xF7, 0x80, 0x00, 0x00 },
        { 0xFF, 0x00, 0x00, 0x00 },
        { 0xFB, 0x80, 0x00, 0x00 },
        { 0xF2, 0xE0, 0x00, 0x00 },
        { 0xF0, 0xF4, 0x00, 0x00 },
        { 0xF0, 0x3D, 0x00, 0x00 },
        { 0xF0, 0x1F, 0x00, 0x00 },
        { 0x10, 0x01, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 2, { // 108 l
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xA0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xB0, 0x00, 0x00, 0x00 },
        { 0x10, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 13, { // 109 m
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xA7, 0xF4, 0xBE, 0x00 },
        { 0xFF, 0xBE, 0xEF, 0x80 },
        { 0xF4, 0x2F, 0x03, 0xC0 },
        { 0xF0, 0x1E, 0x02, 0xC0 },
        { 0xF0, 0x1E, 0x02, 0xC0 },
        { 0xF0, 0x1E, 0x02, 0xC0 },
        { 0xF0, 0x1E, 0x02, 0xC0 },
        { 0xF0, 0x1E, 0x02, 0xC0 },
        { 0xF0, 0x1E, 0x02, 0xC0 },
        { 0xF0, 0x1E, 0x02, 0xC0 },
        { 0x10, 0x04, 0x00, 0x40 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 8, { // 110 n
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xA6, 0xF8, 0x00, 0x00 },
        { 0xFF, 0xBE, 0x00, 0x00 },
        { 0xF8, 0x0F, 0x00, 0x00 },
        { 0xF0, 0x0F, 0x00, 0x00 },
        { 0xF0, 0x0B, 0x00, 0x00 },
        { 0xF0, 0x0B, 0x00, 0x00 },
        { 0xF0, 0x0B, 0x00, 0x00 },
        { 0xF0, 0x0B, 0x00, 0x00 },
        { 0xF0, 0x0B, 0x00, 0x00 },
        { 0xF0, 0x0B, 0x00, 0x00 },
        { 0x10, 0x01, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 10, { // 111 o
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x07, 0xFD, 0x00, 0x00 },
        { 0x1F, 0xAF, 0x40, 0x00 },
        { 0x3C, 0x03, 0xC0, 0x00 },
        { 0x78, 0x02, 0xD0, 0x00 },
        { 0xB4, 0x02, 0xD0, 0x00 },
        { 0xB4, 0x01, 0xD0, 0x00 },
        { 0x78, 0x02, 0xD0, 0x00 },
        { 0x3C, 0x03, 0xC0, 0x00 },
        { 0x2E, 0x5B, 0x80, 0x00 },
        { 0x0B, 0xFE, 0x00, 0x00 },
        { 0x01, 0x54, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 9, { // 112 p
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xA7, 0xF8, 0x00, 0x00 },
        { 0xFF, 0xBE, 0x00, 0x00 },
        { 0xF4, 0x0F, 0x40, 0x00 },
        { 0xF0, 0x07, 0x80, 0x00 },
        { 0xF0, 0x07, 0x80, 0x00 },
        { 0xF0, 0x07, 0x80, 0x00 },
        { 0xF0, 0x07, 0x40, 0x00 },
        { 0xF0, 0x0F, 0x00, 0x00 },
        { 0xF9, 0x6E, 0x00, 0x00 },
        { 0xFF, 0xF8, 0x00, 0x00 },
        { 0xF1, 0x50, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xA0, 0x00, 0x00, 0x00 },
    } },
    { 9, { // 113 q
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x07, 0xFA, 0x80, 0x00 },
        { 0x1F, 0xAF, 0xC0, 0x00 },
        { 0x3C, 0x03, 0xC0, 0x00 },
        { 0x78, 0x03, 0xC0, 0x00 },
        { 0xB4, 0x03, 0xC0, 0x00 },
        { 0xB4, 0x03, 0xC0, 0x00 },
        { 0x78, 0x03, 0xC0, 0x00 },
        { 0x3C, 0x03, 0xC0, 0x00 },
        { 0x2E, 0x6F, 0xC0, 0x00 },
        { 0x0F, 0xFB, 0xC0, 0x00 },
        { 0x01, 0x43, 0xC0, 0x00 },
        { 0x00, 0x03, 0xC0, 0x00 },
        { 0x00, 0x03, 0xC0, 0x00 },
        { 0x00, 0x02, 0x80, 0x00 },
    } },
    { 6, { // 114 r
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xA2, 0x90, 0x00, 0x00 },
        { 0xFF, 0xE0, 0x00, 0x00 },
        { 0xF9, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0xF0, 0x00, 0x00, 0x00 },
        { 0x10, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 8, { // 115 s
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x0B, 0xF9, 0x00, 0x00 },
        { 0x3E, 0xAE, 0x00, 0x00 },
        { 0x78, 0x05, 0x00, 0x00 },
        { 0x78, 0x00, 0x00, 0x00 },
        { 0x3F, 0xA0, 0x00, 0x00 },
        { 0x0B, 0xFD, 0x00, 0x00 },
        { 0x00, 0x6E, 0x00, 0x00 },
        { 0x00, 0x0F, 0x00, 0x00 },
        { 0xB9, 0x6E, 0x00, 0x00 },
        { 0x7F, 0xF8, 0x00, 0x00 },
        { 0x05, 0x50, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 6, { // 116 t
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x18, 0x00, 0x00, 0x00 },
        { 0x2C, 0x00, 0x00, 0x00 },
        { 0x2C, 0x00, 0x00, 0x00 },
        { 0xBF, 0xF0, 0x00, 0x00 },
        { 0xBE, 0xA0, 0x00, 0x00 },
        { 0x2C, 0x00, 0x00, 0x00 },
        { 0x2C, 0x00, 0x00, 0x00 },
        { 0x2C, 0x00, 0x00, 0x00 },
        { 0x2C, 0x00, 0x00, 0x00 },
        { 0x2C, 0x00, 0x00, 0x00 },
        { 0x2C, 0x00, 0x00, 0x00 },
        { 0x2E, 0x50, 0x00, 0x00 },
        { 0x0F, 0xF0, 0x00, 0x00 },
        { 0x01, 0x50, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 8, { // 117 u
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xA0, 0x0A, 0x00, 0x00 },
        { 0xF0, 0x0F, 0x00, 0x00 },
        { 0xF0, 0x0F, 0x00, 0x00 },
        { 0xF0, 0x0F, 0x00, 0x00 },
        { 0xF0, 0x0F, 0x00, 0x00 },
        { 0xF0, 0x0F, 0x00, 0x00 },
        { 0xF0, 0x0F, 0x00, 0x00 },
        { 0xF0, 0x0F, 0x00, 0x00 },
        { 0xB9, 0xBF, 0x00, 0x00 },
        { 0x3F, 0xEF, 0x00, 0x00 },
        { 0x05, 0x41, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 9, { // 118 v
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xA0, 0x02, 0x80, 0x00 },
        { 0xB4, 0x07, 0x80, 0x00 },
        { 0x3C, 0x0B, 0x40, 0x00 },
        { 0x2C, 0x0F, 0x00, 0x00 },
        { 0x1E, 0x1E, 0x00, 0x00 },
        { 0x0F, 0x2C, 0x00, 0x00 },
        { 0x0B, 0x78, 0x00, 0x00 },
        { 0x07, 0xF4, 0x00, 0x00 },
        { 0x03, 0xF0, 0x00, 0x00 },
        { 0x02, 0xE0, 0x00, 0x00 },
        { 0x00, 0x40, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 13, { // 119 w
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xA0, 0x0A, 0x02, 0xC0 },
        { 0xB4, 0x1F, 0x03, 0xC0 },
        { 0x38, 0x2F, 0x43, 0x80 },
        { 0x3C, 0x3B, 0x87, 0x40 },
        { 0x2C, 0x72, 0xCB, 0x40 },
        { 0x1D, 0xB1, 0xCB, 0x00 },
        { 0x0E, 0xE0, 0xEE, 0x00 },
        { 0x0F, 0xD0, 0xBD, 0x00 },
        { 0x0B, 0xC0, 0x7C, 0x00 },
        { 0x07, 0x80, 0x3C, 0x00 },
        { 0x01, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 9, { // 120 x
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xB4, 0x07, 0x80, 0x00 },
        { 0x3C, 0x0F, 0x40, 0x00 },
        { 0x1E, 0x2D, 0x00, 0x00 },
        { 0x0B, 0xB8, 0x00, 0x00 },
        { 0x03, 0xF0, 0x00, 0x00 },
        { 0x02, 0xF0, 0x00, 0x00 },
        { 0x07, 0xF8, 0x00, 0x00 },
        { 0x0F, 0x3D, 0x00, 0x00 },
        { 0x3D, 0x1F, 0x00, 0x00 },
        { 0xB8, 0x0B, 0x80, 0x00 },
        { 0x50, 0x01, 0x40, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 9, { // 121 y
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xA0, 0x02, 0x80, 0x00 },
        { 0xB4, 0x07, 0x80, 0x00 },
        { 0x3C, 0x0B, 0x40, 0x00 },
        { 0x2D, 0x0F, 0x00, 0x00 },
        { 0x1E, 0x1D, 0x00, 0x00 },
        { 0x0F, 0x2C, 0x00, 0x00 },
        { 0x0B, 0x78, 0x00, 0x00 },
        { 0x07, 0xF4, 0x00, 0x00 },
        { 0x02, 0xF0, 0x00, 0x00 },
        { 0x02, 0xD0, 0x00, 0x00 },
        { 0x02, 0xC0, 0x00, 0x00 },
        { 0x07, 0x80, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x0A, 0x00, 0x00, 0x00 },
    } },
    { 8, { // 122 z
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x7F, 0xFA, 0x00, 0x00 },
        { 0x6A, 0xBE, 0x00, 0x00 },
        { 0x00, 0x3C, 0x00, 0x00 },
        { 0x00, 0xB4, 0x00, 0x00 },
        { 0x02, 0xE0, 0x00, 0x00 },
        { 0x07, 0xC0, 0x00, 0x00 },
        { 0x0F, 0x00, 0x00, 0x00 },
        { 0x2D, 0x00, 0x00, 0x00 },
        { 0x7D, 0x55, 0x00, 0x00 },
        { 0xBF, 0xFF, 0x00, 0x00 },
        { 0x15, 0x54, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
    { 8, { // 123 {
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x2A, 0x00, 0x00 },
        { 0x00, 0xFE, 0x00, 0x00 },
        { 0x01, 0xE0, 0x00, 0x00 },
        { 0x02, 0xC0, 0x00, 0x00 },
        { 0x02, 0xC0, 0x00, 0x00 },
        { 0x02, 0xC0, 0x00, 0x00 },
        { 0x02, 0xC0, 0x00, 0x00 },
        { 0x07, 0x80, 0x00, 0x00 },
        { 0x7E, 0x00, 0x00, 0x00 },
        { 0x7E, 0x00, 0x00, 0x00 },
        { 0x07, 0x80, 0x00, 0x00 },
        { 0x02, 0xC0, 0x00, 0x00 },
        { 0x02, 0xC0, 0x00, 0x00 },
        { 0x02, 0xC0, 0x00, 0x00 },
        { 0x02, 0xC0, 0x00, 0x00 },
        { 0x01, 0xE0, 0x00, 0x00 },
        { 0x00, 0xBE, 0x00, 0x00 },
        { 0x00, 0x1A, 0x00, 0x00 },
    } },
    { 3, { // 124 |
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x64, 0x00, 0x00, 0x00 },
        { 0x74, 0x00, 0x00, 0x00 },
        { 0x74, 0x00, 0x00, 0x00 },
        { 0x74, 0x00, 0x00, 0x00 },
        { 0x74, 0x00, 0x00, 0x00 },
        { 0x74, 0x00, 0x00, 0x00 },
        { 0x74, 0x00, 0x00, 0x00 },
        { 0x74, 0x00, 0x00, 0x00 },
        { 0x74, 0x00, 0x00, 0x00 },
        { 0x74, 0x00, 0x00, 0x00 },
        { 0x74, 0x00, 0x00, 0x00 },
        { 0x74, 0x00, 0x00, 0x00 },
        { 0x74, 0x00, 0x00, 0x00 },
        { 0x74, 0x00, 0x00, 0x00 },
        { 0x74, 0x00, 0x00, 0x00 },
        { 0x74, 0x00, 0x00, 0x00 },
        { 0x74, 0x00, 0x00, 0x00 },
        { 0x24, 0x00, 0x00, 0x00 },
    } },
    { 8, { // 125 }
        { 0x00, 0x00, 0x00, 0x00 },
        { 0xA4, 0x00, 0x00, 0x00 },
        { 0xBE, 0x00, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0x07, 0x40, 0x00, 0x00 },
        { 0x07, 0x40, 0x00, 0x00 },
        { 0x07, 0x40, 0x00, 0x00 },
        { 0x07, 0x80, 0x00, 0x00 },
        { 0x02, 0xD0, 0x00, 0x00 },
        { 0x00, 0xBD, 0x00, 0x00 },
        { 0x00, 0xBD, 0x00, 0x00 },
        { 0x02, 0xD0, 0x00, 0x00 },
        { 0x07, 0x80, 0x00, 0x00 },
        { 0x07, 0x40, 0x00, 0x00 },
        { 0x07, 0x40, 0x00, 0x00 },
        { 0x07, 0x40, 0x00, 0x00 },
        { 0x0B, 0x40, 0x00, 0x00 },
        { 0xFE, 0x00, 0x00, 0x00 },
        { 0xA4, 0x00, 0x00, 0x00 },
    } },
    { 11, { // 126 ~
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x1F, 0xC0, 0x2C, 0x00 },
        { 0x3E, 0xF0, 0x2C, 0x00 },
        { 0xB0, 0x7C, 0x38, 0x00 },
        { 0xF0, 0x1F, 0xF0, 0x00 },
        { 0xA0, 0x06, 0x90, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
        { 0x00, 0x00, 0x00, 0x00 },
    } },
};

// Dynamic Memory Pointer for our Screen Buffer!
ScreenBuffer screen_buffer = NULL;
ScreenBuffer background_buffer = NULL;

static const int bmp_sample_limit = 4096;
#ifdef __TURBOC__
RGBColor far sample_buffer[bmp_sample_limit];
static unsigned char far bmp_indices[32768];
static unsigned char far bmp_indices_valid[4096];
// Six-bit DAC colour cache: 16K slots in real mode, every colour in 32-bit.
#define DAC_CACHE_BITS 14
static unsigned char far bmp_dac_indices[1U << DAC_CACHE_BITS];
static unsigned char far bmp_dac_tags[1U << DAC_CACHE_BITS];
#else
static RGBColor sample_buffer[bmp_sample_limit];
static unsigned char bmp_indices[32768];
static unsigned char bmp_indices_valid[4096];
#define DAC_CACHE_BITS 18
static unsigned char bmp_dac_indices[1UL << DAC_CACHE_BITS];
static unsigned char bmp_dac_tags[1UL << DAC_CACHE_BITS];
#endif

RGBColor current_palette[256];
static RGBColor match_palette_5[256];
static RGBColor match_palette_6[256];
static int palette_size = 0;
static unsigned char picture_palette_entries[256];
static int image_palette_samples = 0;
static int image_palette_colors = 256;
static int image_palette_text = 0;

static int is_ui_palette_entry(int index) {
    // The text interface uses black (0) and light grey (7), plus the highlight.
    if (index == ACCENT) return 1;
    if (image_palette_text) return index == 0 || index == 7 || index == TEXT_WHITE;
    return index == BLACK || index == DARK_GREY || index == LIGHT_GREY || index == WHITE;
}

// UI entries that the picture may use too.
static const unsigned char text_shared_entries[] = {0, 7, ACCENT, TEXT_WHITE};
static const unsigned char graphics_shared_entries[] = {ACCENT, WHITE};
static RGBColor accent_color = {90, 90, 90};

// Sorting helpers for Median Cut
int cmpR(const void* a, const void* b) { return ((RGBColor*)a)->r - ((RGBColor*)b)->r; }
int cmpG(const void* a, const void* b) { return ((RGBColor*)a)->g - ((RGBColor*)b)->g; }
int cmpB(const void* a, const void* b) { return ((RGBColor*)a)->b - ((RGBColor*)b)->b; }

static void add_palette_color(int start, int end) {
    long r = 0, g = 0, b = 0;
    int count = end - start;
    if (count == 0) return;
    for (int i = start; i < end; ++i) {
        r += sample_buffer[i].r; g += sample_buffer[i].g; b += sample_buffer[i].b;
    }
    RGBColor &color = current_palette[picture_palette_entries[palette_size++]];
    color.r = r / count;
    color.g = g / count;
    color.b = b / count;
}

struct PaletteBox {
    int start, end, channel, low, high;
    long priority;
};

static PaletteBox measure_palette_box(int start, int end) {
    int min_r = 255, max_r = 0, min_g = 255, max_g = 0, min_b = 255, max_b = 0;
    for (int i = start; i < end; i++) {
        if (sample_buffer[i].r < min_r) min_r = sample_buffer[i].r;
        if (sample_buffer[i].r > max_r) max_r = sample_buffer[i].r;
        if (sample_buffer[i].g < min_g) min_g = sample_buffer[i].g;
        if (sample_buffer[i].g > max_g) max_g = sample_buffer[i].g;
        if (sample_buffer[i].b < min_b) min_b = sample_buffer[i].b;
        if (sample_buffer[i].b > max_b) max_b = sample_buffer[i].b;
    }

    int range_r = max_r - min_r;
    int range_g = max_g - min_g;
    int range_b = max_b - min_b;

    PaletteBox box = {start, end, 0, min_r, max_r, 0};
    if (range_g > range_r && range_g >= range_b) {
        box.channel = 1; box.low = min_g; box.high = max_g;
    } else if (range_b > range_r && range_b > range_g) {
        box.channel = 2; box.low = min_b; box.high = max_b;
    }
    int range = box.high - box.low;
    box.priority = (long)(end - start) * range * range;
    return box;
}

static void sort_palette_box(const PaletteBox &box) {
    if (box.channel == 0) qsort(&sample_buffer[box.start], box.end - box.start, sizeof(RGBColor), cmpR);
    else if (box.channel == 1) qsort(&sample_buffer[box.start], box.end - box.start, sizeof(RGBColor), cmpG);
    else qsort(&sample_buffer[box.start], box.end - box.start, sizeof(RGBColor), cmpB);
}

static void median_cut(int start, int end, int target_colors) {
    if (target_colors == 1 || start >= end - 1) {
        add_palette_color(start, end);
        return;
    }
    sort_palette_box(measure_palette_box(start, end));
    int mid = start + (end - start) / 2;
    median_cut(start, mid, target_colors / 2);
    median_cut(mid, end, target_colors - (target_colors / 2));
}

static void build_small_image_palette(int slots) {
    PaletteBox boxes[16];
    boxes[0] = measure_palette_box(0, image_palette_samples);
    int count = 1;
    while (count < slots) {
        int largest = 0;
        for (int i = 1; i < count; ++i) {
            if (boxes[i].priority > boxes[largest].priority) largest = i;
        }
        PaletteBox box = boxes[largest];
        if (!box.priority) break;
        // Split the color range so a small highlight can get its own entry.
        sort_palette_box(box);
        int threshold = (box.low + box.high) / 2;
        int split = box.start + 1;
        for (; split < box.end; ++split) {
            const RGBColor &color = sample_buffer[split];
            int value = box.channel == 0 ? color.r : (box.channel == 1 ? color.g : color.b);
            if (value > threshold) break;
        }
        boxes[largest] = measure_palette_box(box.start, split);
        boxes[count++] = measure_palette_box(split, box.end);
    }
    for (int i = 0; i < count; ++i) add_palette_color(boxes[i].start, boxes[i].end);
}

static int apply_banked_palette();

static int planar_palette_pending;
static RGBColor pending_planar_palette[16];

static void write_vga_palette(const RGBColor *palette, int num_colors) {
    if (num_colors == 16) {
        inportb(0x3DA); 
        for(int i = 0; i < 16; i++) { outportb(0x3C0, i); outportb(0x3C0, i); }
        outportb(0x3C0, 0x20); 
    }
    outportb(0x3C8, 0); 
    for(int i = 0; i < num_colors; i++) {
        outportb(0x3C9, palette[i].r / 4);
        outportb(0x3C9, palette[i].g / 4);
        outportb(0x3C9, palette[i].b / 4);
    }
}

static void apply_hardware_palette(int num_colors) {
    if (!num_colors || apply_banked_palette()) return;
    if (num_colors == 16 && display_mode->layout == VGA_PLANAR_16) {
        memcpy(pending_planar_palette, current_palette, sizeof(pending_planar_palette));
        planar_palette_pending = 1;
    } else {
        write_vga_palette(current_palette, num_colors);
    }
}

// --- Colour palette change on every scanline (16-colour modes) ---
// The picture's palette entries are rewritten while the monitor draws, so each
// scanline can have its own colours. The UI entries never change.
struct ScanlineChange { unsigned char index, r, g, b; };
#ifdef __TURBOC__
#define PV_FAR far
#pragma codeseg PVRAST_TEXT
#else
#define PV_FAR
#endif
static const int scanline_table_size = 1025;
static ScanlineChange PV_FAR scanline_changes[scanline_table_size]; // [y] is loaded before line y
static unsigned char scanline_first[16][3];  // six-bit palette at the top of the screen
static int scanline_last;                    // last output line with a change
static int scanline_palette = 0;             // the setting
static int scanline_preview = 0;             // dragging: quick preview, fixed palette
static int scanline_ready = 0;               // the picture on screen needs scanline_frame()
static int scanline_dirty = 0;               // the DAC does not hold current_palette
static int scanline_rendering = 0;
static unsigned scanline_ticks32;            // PIT ticks per 32 scanlines, 0 = not measured
static int scanline_old_port61 = -1;

static int is_ui_palette_entry(int index);

static int sixteen_color_layout(VideoLayout layout) {
    return layout == VGA_PLANAR_16 || layout == VGA_TEXT;
}

static int scanline_enabled() {
    return scanline_palette && sixteen_color_layout(display_mode->layout);
}

// Hide the picture (its entries go black) while no scanline changes are running.
static void scanline_blank() {
    for (int i = 0; i < 16; ++i) {
        if (is_ui_palette_entry(i)) continue;
        outportb(0x3C8, i);
        outportb(0x3C9, 0); outportb(0x3C9, 0); outportb(0x3C9, 0);
    }
    scanline_dirty = 1;
}

static void scanline_stop() {
    if (!scanline_ready) return;
    scanline_ready = 0;
    scanline_blank();
}

// Timer channel 2 (the speaker's, with the speaker off) as a free-running clock.
static unsigned short scanline_clock() {
    outportb(0x43, 0x80);
    unsigned low = inportb(0x42);
    unsigned high = inportb(0x42);
    return (unsigned short)(0 - (low | (high << 8)));
}

static int scanline_wait(int blank) {
    for (unsigned n = 0; n < 60000U; ++n) if ((inportb(0x3DA) & 1) == blank) return 1;
    return 0;
}

static int measure_scanlines() {
    if (scanline_old_port61 < 0) {
        scanline_old_port61 = inportb(0x61);
        outportb(0x61, (scanline_old_port61 & 0xFC) | 1);
        outportb(0x43, 0xB4);
        outportb(0x42, 0); outportb(0x42, 0);
    }
    unsigned best = 0xFFFF;
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (!scanline_wait(1) || !scanline_wait(0)) return 0;
        unsigned short start = scanline_clock();
        for (int line = 0; line < 32; ++line) if (!scanline_wait(1) || !scanline_wait(0)) return 0;
        unsigned ticks = (unsigned short)(scanline_clock() - start);
        if (ticks < best) best = ticks;
    }
    if (best < 500 || best > 3000) return 0;
    scanline_ticks32 = best;
    return 1;
}

static void scanline_release() {
    if (scanline_old_port61 >= 0) outportb(0x61, scanline_old_port61);
    scanline_old_port61 = -1;
}

// Show one frame. Interrupts stay enabled; the clock finds the lines one of them
// used up, and their changes are then caught up at once. Returns 0 if the
// card's status bits do not work.
static int scanline_frame() {
    if (!scanline_ticks32 && !measure_scanlines()) return 0;
    // Vertical blanking: display disabled for longer than half a scanline.
    unsigned half = scanline_ticks32 / 64;
    unsigned short start = scanline_clock(), previous = start;
    for (unsigned n = 0; ; ++n) {
        if (n == 60000U) return 0;
        int blank = inportb(0x3DA) & 1;
        unsigned short now = scanline_clock();
        // A gap between two polls was an interrupt: it proves nothing about blanking.
        if (!blank || (unsigned short)(now - previous) > half / 2) start = now;
        else if ((unsigned short)(now - start) > half) break;
        previous = now;
    }
    outportb(0x3C8, 0);
    for (int i = 0; i < 16; ++i) {
        outportb(0x3C9, scanline_first[i][0]);
        outportb(0x3C9, scanline_first[i][1]);
        outportb(0x3C9, scanline_first[i][2]);
    }
    if (!(inportb(0x3DA) & 1)) return 1; // Too late for this frame.
    if (!scanline_wait(0)) return 0;

    unsigned late = scanline_ticks32 / 32 + scanline_ticks32 / 64;
    unsigned short last = scanline_clock();
    const ScanlineChange PV_FAR *change = scanline_changes + 1;
    const ScanlineChange PV_FAR *end = scanline_changes + scanline_last + 1;
    while (change < end) {
        // The DAC takes a colour at its third byte: send two early, one in the gap.
        outportb(0x3C8, change->index);
        outportb(0x3C9, change->r);
        outportb(0x3C9, change->g);
        unsigned char blue = change->b;
        if (!scanline_wait(1)) return 0;
        outportb(0x3C9, blue);
        ++change;
        if (!scanline_wait(0)) return 0;
        unsigned short now = scanline_clock();
        unsigned passed = (unsigned short)(now - last);
        last = now;
        if (passed > late) {
            unsigned missed = (unsigned)((passed * 32UL + scanline_ticks32 / 2) / scanline_ticks32) - 1;
            for (; missed && change < end; --missed, ++change) {
                outportb(0x3C8, change->index);
                outportb(0x3C9, change->r);
                outportb(0x3C9, change->g);
                outportb(0x3C9, change->b);
            }
        }
    }
    return 1;
}
// Find the picture's dominant colour: the strongest of 24 hues, with vivid colours
// counting more, made dark enough for bright white text. Grey pictures get grey.
static void choose_accent_color() {
    static long weight[24], sums[24][3];
    memset(weight, 0, sizeof(weight));
    memset(sums, 0, sizeof(sums));
    int i, c;
    for (i = 0; i < image_palette_samples; ++i) {
        int r = sample_buffer[i].r, g = sample_buffer[i].g, b = sample_buffer[i].b;
        int high = r > g ? r : g, low = r < g ? r : g;
        if (b > high) high = b;
        if (b < low) low = b;
        int range = high - low;
        if (range < 24) continue;
        int hue;
        if (high == r) hue = (g - b) * 4 / range;
        else if (high == g) hue = 8 + (b - r) * 4 / range;
        else hue = 16 + (r - g) * 4 / range;
        hue = (hue + 24) % 24;
        if (range > 64) range = 64; // a small bright spot must not win
        weight[hue] += range;
        sums[hue][0] += (long)r * range;
        sums[hue][1] += (long)g * range;
        sums[hue][2] += (long)b * range;
    }
    int best = 0;
    long best_score = -1;
    for (i = 0; i < 24; ++i) {
        long score = weight[(i + 23) % 24] + 2 * weight[i] + weight[(i + 1) % 24];
        if (score > best_score) { best_score = score; best = i; }
    }
    int before = (best + 23) % 24, after = (best + 1) % 24;
    long total = weight[before] + weight[best] + weight[after];
    accent_color.r = accent_color.g = accent_color.b = 90;
    if (total < image_palette_samples) return;
    long color[3], strongest = 1;
    for (c = 0; c < 3; ++c) {
        color[c] = (sums[before][c] + sums[best][c] + sums[after][c]) / total;
        if (color[c] > strongest) strongest = color[c];
    }
    long light = (color[0] * 30 + color[1] * 59 + color[2] * 11) / 100;
    long wanted = light > 95 ? 95 : (light < 60 ? 60 : light);
    if (light < 1) light = 1;
    if (strongest * wanted / light > 255) { wanted = 255; light = strongest; }
    accent_color.r = (unsigned char)(color[0] * wanted / light);
    accent_color.g = (unsigned char)(color[1] * wanted / light);
    accent_color.b = (unsigned char)(color[2] * wanted / light);
}
#ifdef __TURBOC__
#pragma codeseg PICVIEW_TEXT
#endif

static void set_palette_color(int index, unsigned char red, unsigned char green, unsigned char blue) {
    RGBColor &color = current_palette[index];
    color.r = red;
    color.g = green;
    color.b = blue;
}
static void set_highlight_palette(int white) {
    set_palette_color(ACCENT, accent_color.r, accent_color.g, accent_color.b);
    set_palette_color(white, 255, 255, 255);
}
static void init_graphics_ui_palette() {
    set_highlight_palette(WHITE);
    set_palette_color(BLACK, 0, 0, 0);
    set_palette_color(DARK_GREY, 70, 70, 70);
    set_palette_color(LIGHT_GREY, 170, 170, 170);
}

void build_icm_and_apply_hardware(int num_colors) {
    if (image_palette_text) {
        set_palette_color(0, 0, 0, 0);
        set_palette_color(7, 170, 170, 170);
        set_highlight_palette(TEXT_WHITE);
    } else {
        init_graphics_ui_palette();
    }

    for (int index = 0; index < num_colors; ++index) {
        const RGBColor &color = current_palette[index];
        RGBColor coarse = {color.r >> 3, color.g >> 3, color.b >> 3};
        RGBColor dac = {color.r >> 2, color.g >> 2, color.b >> 2};
        match_palette_5[index] = coarse;
        match_palette_6[index] = dac;
    }
    memset(bmp_indices_valid, 0, sizeof(bmp_indices_valid));
    memset(bmp_dac_tags, 0, sizeof(bmp_dac_tags));
    apply_hardware_palette(num_colors);
}

static unsigned stretch_blend_keys[2048];
static unsigned char stretch_blend_values[2048];
static unsigned char stretch_16_blends[256];
static int stretch_16_ready;

static void refresh_image_palette() {
    if (!image_palette_samples) return;

    choose_accent_color();
    image_palette_colors = palette_color_count(*display_mode);
    image_palette_text = display_mode->layout == VGA_TEXT;
    memset(stretch_blend_keys, 0, sizeof(stretch_blend_keys));
    stretch_16_ready = 0;
    memset(current_palette, 0, sizeof(current_palette));
    palette_size = 0;
    if (!image_palette_colors) {
        init_graphics_ui_palette();
        return;
    }
    int slots = 0;
    for (int index = 0; index < image_palette_colors; ++index) {
        if (!is_ui_palette_entry(index)) picture_palette_entries[slots++] = index;
    }
    if (image_palette_colors == 16) build_small_image_palette(slots);
    else median_cut(0, image_palette_samples, slots);
    // Match pictures against the shared UI colors as well as the adaptive colors.
    const unsigned char *shared = image_palette_text ? text_shared_entries : graphics_shared_entries;
    int shared_count = image_palette_text ? sizeof(text_shared_entries) : sizeof(graphics_shared_entries);
    for (int i = 0; i < shared_count; ++i) picture_palette_entries[palette_size++] = shared[i];
    build_icm_and_apply_hardware(image_palette_colors);
}


static unsigned long viewer_ticks();

static unsigned long elapsed_viewer_ticks(unsigned long start) {
    unsigned long now = viewer_ticks();
    return now >= start ? now - start : now + 0x1800B0UL - start;
}

void wait_for_vsync() {
    unsigned long start = viewer_ticks();
    unsigned polls = 0;
    while (inportb(0x3DA) & 8) {
        if (!(++polls & 1023) && elapsed_viewer_ticks(start) >= 2) return;
    }
    while (!(inportb(0x3DA) & 8)) {
        if (!(++polls & 1023) && elapsed_viewer_ticks(start) >= 2) return;
    }
}

static unsigned mode_x_page_size;
static unsigned mode_x_visible_page = 0;

static int uses_mode_x_pages() {
    return display_mode->layout == VGA_PLANAR_256;
}

static int uses_packed_framebuffer() {
    return display_mode->layout == VGA_PLANAR_16;
}

static int framebuffer_stride() {
    return uses_packed_framebuffer() ? SCREEN_WIDTH / 2 : SCREEN_WIDTH;
}

static int uses_software_cursor() {
    return is_banked_mode() || display_mode->layout != VGA_PLANAR_16 || display_mode->width == 800;
}

static int uses_driver_cursor(const DisplayMode *mode) {
    return mode->layout == VGA_PLANAR_16 && mode->width != 800;
}

static int framebuffer_height() {
    return display_mode->image_height;
}

static int output_to_framebuffer_y(int output_y) {
    return (int)((long)output_y * SCREEN_HEIGHT / display_mode->height);
}

static void blit_screen_rows(int start_y, int end_y, unsigned page, int left = 0, int right = 0, int sync = 1);
void update_screen() {
    if (is_banked_mode()) return; // The renderer writes directly to banked video memory.
    if (display_mode->layout == VGA_CHAINED_256) {
        wait_for_vsync();
        blit_screen_rows(0, SCREEN_HEIGHT, 0);
    } 
    else if (uses_mode_x_pages()) {
        unsigned next_page = mode_x_page_size - mode_x_visible_page;
        blit_screen_rows(0, SCREEN_HEIGHT, next_page);
        // Both pages have a zero low byte. One CRTC write changes the whole address.
        outportw(0x3D4, (next_page & 0xFF00) | 0x0C);
        wait_for_vsync();
        mode_x_visible_page = next_page;
    }
    else if (display_mode->layout == VGA_PLANAR_16) {
        blit_screen_rows(0, SCREEN_HEIGHT, 0);
    }

}

#ifdef __TURBOC__
typedef const unsigned char far *BlitRow;
typedef unsigned char far *IndexedRow;
#else
typedef const unsigned char *BlitRow;
typedef unsigned char *IndexedRow;
#endif
static unsigned char match_bmp_color(int red, int green, int blue, const RGBColor *palette) {
    int best_distance = 3 * 63 * 63 + 1;
    unsigned char best = 0;
    for (int i = 0; i < palette_size; ++i) {
        unsigned char index = picture_palette_entries[i];
        const RGBColor &color = palette[index];
        // Stop adding channels once this entry is already worse than the best.
        int d = red - color.r;
        int distance = d * d;
        if (distance >= best_distance) continue;
        d = green - color.g;
        distance += d * d;
        if (distance >= best_distance) continue;
        d = blue - color.b;
        distance += d * d;
        if (distance < best_distance) {
            best = index;
            best_distance = distance;
            if (!distance) break;
        }
    }
    return best;
}

// Six-bit working palette of the row being drawn, and weighted squares of
// -63..63 (the eye sees green best, then red).
static unsigned char row_palette[16][3];
static int square_red[127], square_green[127], square_blue[127];
// The picture uses its own entries and black, not the UI's greys: those stay
// visible when the picture is hidden while a new one is drawn.
static unsigned char row_entries[16];
static int row_entry_count;
static unsigned char row_stamp; // 1-15: marks the bmp_indices entries valid for this row

static unsigned char find_row_index(int red, int green, int blue) {
    unsigned bucket = ((unsigned)red << 10) | (green << 5) | blue;
    unsigned char known = bmp_indices[bucket];
    if ((known >> 4) == row_stamp) return known & 15;
    const int *r = square_red + 63 + ((red << 1) | (red >> 4));
    const int *g = square_green + 63 + ((green << 1) | (green >> 4));
    const int *b = square_blue + 63 + ((blue << 1) | (blue >> 4));
    int best = 0, best_distance = 32767;
    for (int n = 0; n < row_entry_count; ++n) {
        int i = row_entries[n];
        const unsigned char *color = row_palette[i];
        int distance = g[-(int)color[1]];
        if (distance >= best_distance) continue;
        distance += r[-(int)color[0]];
        if (distance >= best_distance) continue;
        distance += b[-(int)color[2]];
        if (distance < best_distance) { best = i; best_distance = distance; }
    }
    bmp_indices[bucket] = (unsigned char)((row_stamp << 4) | best);
    return (unsigned char)best;
}

static inline unsigned char find_bmp_index(int red, int green, int blue) {
    if (scanline_rendering) return find_row_index(red, green, blue);
    int bucket = (red << 10) | (green << 5) | blue;
    unsigned char mask = 1 << (bucket & 7);
    unsigned char &valid = bmp_indices_valid[bucket >> 3];
    if (!(valid & mask)) {
        bmp_indices[bucket] = match_bmp_color(red, green, blue, match_palette_5);
        valid |= mask;
    }
    return bmp_indices[bucket];
}

static unsigned char find_picture_index(int red, int green, int blue) {
    if (image_palette_colors != 256) return find_bmp_index(red >> 3, green >> 3, blue >> 3);
    // Match the VGA DAC's six-bit channels. Keep the cache small enough for DOS RAM.
    unsigned r = red >> 2, g = green >> 2, b = blue >> 2;
    // The slot stores the other two DAC components exactly; the tag supplies
    // red.  This makes every cached six-bit RGB value unambiguous.
    unsigned long key = ((unsigned long)r << 12) | (g << 6) | b;
    unsigned slot = (unsigned)(key & ((1UL << DAC_CACHE_BITS) - 1));
    unsigned char tag = (unsigned char)((r >> (DAC_CACHE_BITS - 12)) + 1);
    if (bmp_dac_tags[slot] != tag) {
        bmp_dac_indices[slot] = match_bmp_color(r, g, b, match_palette_6);
        bmp_dac_tags[slot] = tag;
    }
    return bmp_dac_indices[slot];
}

static int uses_filtered_stretch() {
    // Blending two rows makes no sense when each has its own palette.
    return !scanline_ready && image_palette_samples && SCREEN_HEIGHT * 10L == display_mode->height * 9L;
}

static unsigned char blend_stretch_colors(unsigned char a, unsigned char b) {
    if (a == b) return a;
    const RGBColor &first = current_palette[a];
    const RGBColor &second = current_palette[b];
    int r = (first.r + second.r + 1) >> 4;
    int g = (first.g + second.g + 1) >> 4;
    int blue = (first.b + second.b + 1) >> 4;
    if (is_ui_palette_entry(a) && is_ui_palette_entry(b) &&
        a != ACCENT && b != ACCENT && a != WHITE && b != WHITE) {
        // UI-only pairs retain their antialiasing shades when scanlines are stretched.
        int best_distance = 2884;
        unsigned char best = 0;
        for (int i = 0; i < 16; ++i) {
            if (!is_ui_palette_entry(i) || i == ACCENT || i == WHITE) continue;
            int dr = r - (current_palette[i].r >> 3);
            int dg = g - (current_palette[i].g >> 3);
            int db = blue - (current_palette[i].b >> 3);
            int distance = dr * dr + dg * dg + db * db;
            if (distance < best_distance) {
                best_distance = distance;
                best = (unsigned char)i;
            }
        }
        return best;
    }
    return find_bmp_index(r, g, blue);
}

static unsigned char cached_stretch_blend(unsigned char a, unsigned char b) {
    if (a == b) return a;
    if (a > b) { unsigned char t = a; a = b; b = t; }
    unsigned key = ((unsigned)a << 8) | b;
    unsigned slot = ((unsigned)a * 257U + (unsigned)b * 73U) & 2047;
    if (stretch_blend_keys[slot] != key) {
        stretch_blend_values[slot] = blend_stretch_colors(a, b);
        stretch_blend_keys[slot] = key;
    }
    return stretch_blend_values[slot];
}

static BlitRow filtered_output_row(int y, int stride, int filter) {
    int source_y = output_to_framebuffer_y(y);
    BlitRow first = (BlitRow)(screen_buffer + (unsigned long)source_y * stride);
    // A 9-to-10 stretch inserts one scanline per group. Interpolate the extra
    // scanline between its neighbors while keeping the original rows sharp.
    if (!filter || y % 10 != 1) return first;

    BlitRow second = (BlitRow)(screen_buffer + (unsigned long)(source_y + 1) * stride);
    static unsigned char filtered[640];
    if (image_palette_colors == 16) {
        if (!stretch_16_ready) {
            for (int pair = 0; pair < 256; ++pair) {
                stretch_16_blends[pair] = blend_stretch_colors(pair >> 4, pair & 15);
            }
            stretch_16_ready = 1;
        }
        for (int x = 0; x < stride; ++x) {
            unsigned a = first[x];
            unsigned b = second[x];
            unsigned high = stretch_16_blends[(a & 0xF0) | (b >> 4)];
            unsigned low = stretch_16_blends[((a & 15) << 4) | (b & 15)];
            filtered[x] = (high << 4) | low;
        }
    } else {
        for (int col = 0; col < SCREEN_WIDTH; ++col) {
            filtered[col] = cached_stretch_blend(first[col], second[col]);
        }
    }
    return filtered;
}


#ifdef __TURBOC__
// Read four packed pairs per VGA byte. Keep the row and staging pointers
// in segment registers throughout the loop to avoid a far access per pixel.
static void pack_vga_plane_row(BlitRow row, unsigned char far *dest,
                               unsigned columns, unsigned table_offset) {
    asm {
        push ds
        push si
        push di
        les di, dest
        lds si, row
        mov bx, table_offset
        mov cx, columns
        cld
    }
pack_next_byte:
    asm {
        lodsb
        db 36h                  // SS override for XLAT: the table is on the caller's stack.
        xlat
        mov ah, al
        shl ah, 1
        shl ah, 1
        lodsb
        db 36h
        xlat
        or ah, al
        shl ah, 1
        shl ah, 1
        lodsb
        db 36h
        xlat
        or ah, al
        shl ah, 1
        shl ah, 1
        lodsb
        db 36h
        xlat
        or al, ah
        stosb
        loop pack_next_byte
        pop di
        pop si
        pop ds
    }
}
#endif

static void copy_vga_plane_rows(BlitRow source, unsigned count, unsigned long address,
                                unsigned columns, unsigned stride) {
    if (columns == stride) {
        copy_to_vram(source, count, address);
    } else {
        for (unsigned start = 0; start < count; start += columns) {
            copy_to_vram(source + start, columns, address);
            address += stride;
        }
    }
}

#ifdef __TURBOC__
static unsigned char far plane_buffer[16384];
#else
static unsigned char plane_buffer[16384];
#endif

// Push only the requested scanlines to VRAM.
static void blit_screen_rows(int start_y, int end_y, unsigned page, int left, int right, int sync) {
    if (start_y < 0) start_y = 0;
    if (end_y > SCREEN_HEIGHT) end_y = SCREEN_HEIGHT;
    if (end_y <= start_y) return;

    int filter = uses_filtered_stretch();
    if (filter && start_y > 0) --start_y; // The preceding inserted row can sample this row.

    // Include every physical row that samples the dirty logical interval.
    int output_height = display_mode->height;
    int first = (int)(((long)start_y * output_height + SCREEN_HEIGHT - 1) / SCREEN_HEIGHT);
    int last = (int)(((long)end_y * output_height + SCREEN_HEIGHT - 1) / SCREEN_HEIGHT);

    if (display_mode->layout == VGA_CHAINED_256) {
        if (right && (left || right < SCREEN_WIDTH)) {
            for (int y = first; y < last; ++y) {
                unsigned long offset = (unsigned long)y * SCREEN_WIDTH + left;
                copy_to_vram(filtered_output_row(y, SCREEN_WIDTH, filter) + left,
                             right - left, 0xA0000UL + offset);
            }
            return;
        }
        if (SCREEN_HEIGHT == output_height) {
            unsigned long offset = (unsigned long)start_y * SCREEN_WIDTH;
            copy_to_vram(screen_buffer + offset, (unsigned long)(end_y - start_y) * SCREEN_WIDTH,
                         0xA0000UL + offset);
        } else {
            for (int y = first; y < last; ++y) {
                copy_to_vram(filtered_output_row(y, SCREEN_WIDTH, filter), SCREEN_WIDTH,
                             0xA0000UL + (unsigned long)y * SCREEN_WIDTH);
            }
        }
        return;
    }

    int bitplanes = display_mode->layout == VGA_PLANAR_16;
    int pixels_per_byte = bitplanes ? 8 : 4;
    int plane_bytes = SCREEN_WIDTH / pixels_per_byte;
    if (!right) right = SCREEN_WIDTH;
    int column = left / pixels_per_byte;
    int columns = (right - left) / pixels_per_byte;
    if (columns <= 0) return;
    if (bitplanes) {
        outportw(0x3CE, 0x0001); // Disable set/reset
        outportw(0x3CE, 0x0003); // No rotate or logical operation
        outportw(0x3CE, 0x0005); // VGA write mode 0
        outportw(0x3CE, 0xFF08); // Write all bits
    }
    int packed_pixels = uses_packed_framebuffer();
    int stride = framebuffer_stride();
    unsigned char pairs[4][256];
    if (packed_pixels) {
        for (int plane = 0; plane < 4; ++plane) {
            int mask = 1 << plane;
            for (int value = 0; value < 256; ++value) {
                pairs[plane][value] = (((value >> 4) & mask) != 0) * 2 + ((value & mask) != 0);
            }
        }
    }

    // Finish all four color planes of each band before moving on so
    // intermediate colors are confined to the band being transferred.
    int banded = packed_pixels;
    int band_rows = banded ? sizeof(plane_buffer) / (4 * columns) : last - first;
    for (int band = first; band < last; band += band_rows) {
        int end = band + band_rows < last ? band + band_rows : last;
        unsigned plane_size = (unsigned)columns * (end - band);
        int stage_all_planes = banded || (columns != plane_bytes && 4UL * plane_size <= sizeof(plane_buffer));
        for (int p = 0; p < 4; ++p) {
            unsigned offset = stage_all_planes ? (unsigned)p * plane_size : 0;
            int mask = 1 << p;
            unsigned long address = 0xA0000UL + page + (unsigned)band * plane_bytes + column;
            if (!stage_all_planes) outportw(0x3C4, 0x02 | (mask << 8));
            for (int y = band; y < end; ++y) {
                if (!stage_all_planes && offset + columns > sizeof(plane_buffer)) {
                    copy_vga_plane_rows(plane_buffer, offset, address, columns, plane_bytes);
                    address += (unsigned long)(offset / columns) * plane_bytes;
                    offset = 0;
                }
                BlitRow row = filtered_output_row(y, stride, filter);
                if (packed_pixels) {
#ifdef __TURBOC__
                    pack_vga_plane_row(row + left / 2, plane_buffer + offset, columns, FP_OFF(pairs[p]));
                    offset += columns;
#else
                    for (int byte = left / 2; byte < right / 2; byte += 4) {
                        plane_buffer[offset++] = (pairs[p][row[byte]] << 6) | (pairs[p][row[byte + 1]] << 4) |
                                                 (pairs[p][row[byte + 2]] << 2) | pairs[p][row[byte + 3]];
                    }
#endif
                } else if (bitplanes) {
                    for (int x = left; x < right; x += 8) {
                        plane_buffer[offset++] = ((row[x] & mask) != 0) * 128 |
                                                 ((row[x + 1] & mask) != 0) * 64 |
                                                 ((row[x + 2] & mask) != 0) * 32 |
                                                 ((row[x + 3] & mask) != 0) * 16 |
                                                 ((row[x + 4] & mask) != 0) * 8 |
                                                 ((row[x + 5] & mask) != 0) * 4 |
                                                 ((row[x + 6] & mask) != 0) * 2 |
                                                 ((row[x + 7] & mask) != 0);
                    }
                } else {
                    for (int pixel = left + p; pixel < right; pixel += 4) {
                        plane_buffer[offset++] = row[pixel];
                    }
                }
            }
            if (!stage_all_planes) {
                copy_vga_plane_rows(plane_buffer, offset, address, columns, plane_bytes);
            }
        }
        if (stage_all_planes) {
            // Finish packing the rectangle before touching the visible VGA planes.
            if (band == first) {
                if (sync && !scanline_ready) wait_for_vsync();
                if (banded && planar_palette_pending) {
                    write_vga_palette(pending_planar_palette, 16);
                    planar_palette_pending = 0;
                }
            }
            for (int plane = 0; plane < 4; ++plane) {
                outportw(0x3C4, 0x02 | ((1 << plane) << 8));
                unsigned long address = 0xA0000UL + page + (unsigned)band * plane_bytes + column;
                unsigned source = (unsigned)plane * plane_size;
                copy_vga_plane_rows(plane_buffer + source, plane_size, address, columns, plane_bytes);
            }
        }
    }
}


static void update_cursor_rows(int old_x, int old_y, int new_x, int new_y) {
    if (uses_packed_framebuffer() && SCREEN_WIDTH == 800) {
        if (old_y >= 0 && old_x >= 0 && old_x < SCREEN_WIDTH) {
            int right = (old_x + 15) & ~7;
            if (right > SCREEN_WIDTH) right = SCREEN_WIDTH;
            blit_screen_rows(old_y, old_y + 12, 0, old_x & ~7, right);
        }
        if (new_y >= 0 && new_x >= 0 && new_x < SCREEN_WIDTH && (old_x != new_x || old_y != new_y)) {
            int right = (new_x + 15) & ~7;
            if (right > SCREEN_WIDTH) right = SCREEN_WIDTH;
            blit_screen_rows(new_y, new_y + 12, 0, new_x & ~7, right, old_y < 0);
        }
        return;
    }
    if (old_y < 0) old_y = new_y;
    if (new_y < 0) new_y = old_y;
    if (old_y < 0) return;
    int top = old_y < new_y ? old_y : new_y;
    int bottom = old_y > new_y ? old_y : new_y;
    if (uses_mode_x_pages() || uses_packed_framebuffer()) wait_for_vsync();
    if (bottom > top + 12) {
        blit_screen_rows(top, top + 12, mode_x_visible_page);
        top = bottom;
    }
    blit_screen_rows(top, bottom + 12, mode_x_visible_page);
}

// --- HARDWARE & MOUSE ---
static unsigned char read_crtc(unsigned char index) {
    outportb(0x3D4, index);
    return inportb(0x3D5);
}

static void write_attribute(unsigned char index, unsigned char value) {
    inportb(0x3DA);
    outportb(0x3C0, index);
    outportb(0x3C0, value);
}

struct VbeWindow {
    unsigned segment;
    unsigned long start;
};

struct VbeDisplay {
    unsigned pitch, bank_step, window_size_kb;
    int read_window, write_window;
    int vga_compatible;
    int extra_pages;
    unsigned char rgb_bits[3], rgb_shift[3];
    VbeWindow windows[2];
};

static VbeDisplay vbe_display;
static unsigned long vbe_visible_base, vbe_frame_base, vbe_second_page;
static VbeDisplay detected_banked[MAX_DISPLAY_MODES];
static int detected_vbe_mode[MAX_DISPLAY_MODES];
static int detected_planar_800 = -1;
static int detected_vga;
static unsigned detected_vbe_version;
static char detected_oem[48];

static unsigned vbe_word(const unsigned char *bytes) {
    return bytes[0] | ((unsigned)bytes[1] << 8);
}

static void read_real_memory(void *dest, unsigned count, unsigned long address) {
#ifdef __TURBOC__
    movedata((unsigned)(address >> 4), (unsigned)(address & 15), FP_SEG(dest), FP_OFF(dest), count);
#else
    dosmemget(address, count, dest);
#endif
}

static unsigned long viewer_ticks() {
    unsigned long ticks;
    read_real_memory(&ticks, sizeof(ticks), 0x46CUL);
    return ticks;
}

static int vbe_buffer_call(BiosRegs &regs, unsigned char *data, unsigned count) {
#ifdef __TURBOC__
    (void)count;
    struct SREGS segments;
    segread(&segments);
    segments.es = FP_SEG(data);
    regs.x.di = FP_OFF(data);
    int86x(0x10, &regs, &regs, &segments);
#else
    dosmemput(data, count, __tb);
    regs.x.es = __tb >> 4;
    regs.x.di = __tb & 15;
    bios_interrupt(0x10, &regs);
    dosmemget(__tb, count, data);
#endif
    return regs.x.ax == 0x004F;
}

static int vbe_mode_info(unsigned number, unsigned char *info) {
    memset(info, 0, 256);
    BiosRegs regs;
    memset(&regs, 0, sizeof(regs));
    regs.x.ax = 0x4F01;
    regs.x.cx = number;
    return vbe_buffer_call(regs, info, 256);
}

static int match_banked_mode(const unsigned char *info, const DisplayMode &mode, VbeDisplay &result) {
    unsigned attributes = vbe_word(info);
    if ((attributes & 0x51) != 0x11 || vbe_word(info + 18) != mode.width ||
        vbe_word(info + 20) != mode.height || info[24] != 1) return 0;
    result.vga_compatible = !(attributes & 0x20);
    result.extra_pages = detected_vbe_version >= 0x0300 ? info[52] : info[29];
    int direct = mode.layout >= VBE_RGB555;
    int true_color = mode.layout >= VBE_RGB888;
    int bytes = mode.layout == VBE_RGB888 ? 3 : mode.layout == VBE_RGB8888 ? 4 : direct ? 2 : 1;
    if (true_color) {
        // 16M colours: whole bytes per channel, as 24- or 32-bit pixels.
        if (info[27] != 6 || info[25] != bytes * 8 ||
            info[31] != 8 || info[33] != 8 || info[35] != 8) return 0;
    } else if (direct) {
        unsigned char green = mode.layout == VBE_RGB555 ? 5 : 6;
        if (info[27] != 6 || (info[25] != 15 && info[25] != 16) ||
            info[31] != 5 || info[33] != green || info[35] != 5) return 0;
    }
    if (direct) {
        unsigned long used = 0;
        for (int i = 0; i < 3; ++i) {
            unsigned char bits = info[31 + i * 2], shift = info[32 + i * 2];
            if (shift + bits > bytes * 8 || (true_color && (shift & 7))) return 0;
            unsigned long mask = ((1UL << bits) - 1) << shift;
            if (used & mask) return 0;
            used |= mask;
            result.rgb_bits[i] = bits;
            result.rgb_shift[i] = shift;
        }
    } else if (info[25] != 8 || info[27] != 4) {
        return 0;
    }

    result.pitch = vbe_word(info + 16);
    unsigned granularity = vbe_word(info + 4);
    result.window_size_kb = vbe_word(info + 6);
    if (result.pitch < (unsigned long)mode.width * bytes || !granularity ||
        !result.window_size_kb || result.window_size_kb > 64 ||
        result.window_size_kb % granularity) return 0;
    result.bank_step = result.window_size_kb / granularity;
    result.read_window = result.write_window = -1;
    for (int w = 0; w < 2; ++w) {
        result.windows[w].segment = vbe_word(info + 8 + w * 2);
        result.windows[w].start = ~0UL;
        if (!result.windows[w].segment) continue;
        unsigned flags = info[2 + w];
        if (result.read_window < 0 && (flags & 3) == 3) result.read_window = w;
        if (result.write_window < 0 && (flags & 5) == 5) result.write_window = w;
    }
    return result.read_window >= 0 && result.write_window >= 0;
}

static unsigned preferred_banked_mode(const DisplayMode &mode) {
    // Standard VESA numbers win; otherwise the first mode in the BIOS list that matches.
    if (mode.layout >= VBE_RGB888) {
        // VESA 16M-colour numbers: 320x200 10Fh, 640x480 112h, 800x600 115h.
        if (mode.width == 320 && mode.height == 200) return 0x10F;
        if (mode.width == 640 && mode.height == 480) return 0x112;
        if (mode.width == 800 && mode.height == 600) return 0x115;
        return 0xFFFF;
    }
    int hi = mode.layout >= VBE_RGB555 ? (mode.layout == VBE_RGB565 ? 1 : 0) : -1;
    if (mode.width == 320 && mode.height == 200) return hi < 0 ? 0xFFFF : 0x10D + hi;
    if (mode.width == 640 && mode.height == 480) return hi < 0 ? 0x101 : 0x110 + hi;
    if (mode.width == 800 && mode.height == 600) return hi < 0 ? 0x103 : 0x113 + hi;
    if (mode.width == 640 && mode.height == 400 && hi < 0) return 0x100;
    return 0xFFFF;
}

// Aspect groups used by the Display settings: 0 = 4:3 or 5:4, 1 = 16:10, 2 = 16:9.
static int ratio_group(long width, long height) {
    // Compare width/height against 1.29 (between 5:4 and 4:3 is group 0) and 1.69.
    if (width * 100 < height * 145) return 0;
    if (width * 100 < height * 169) return 1;
    return 2;
}

static int find_display_mode(VideoLayout layout, int width, int height, int image_height) {
    for (int i = 0; i < mode_count; ++i) {
        const DisplayMode &m = display_modes[i];
        if (m.layout == layout && m.width == width && m.height == height && m.image_height == image_height) return i;
    }
    return -1;
}

static int display_mode_available(int index);

static int layout_depth(VideoLayout layout) {
    if (layout == VBE_RGB555) return 15;
    if (layout == VBE_RGB565) return 16;
    if (layout >= VBE_RGB888) return 24;
    return layout == VGA_PLANAR_16 || layout == VGA_TEXT ? 4 : 8;
}

// Square pixels only: 4:3, 5:4, 16:10 or 16:9 within 3%. (Some cards list
// 320x400 or 320x480, which would show pictures squashed.)
static int standard_ratio(long width, long height) {
    static const int ratios[][2] = {{4, 3}, {5, 4}, {16, 10}, {16, 9}};
    for (int i = 0; i < 4; ++i) {
        long a = width * ratios[i][1], b = height * ratios[i][0];
        long difference = a > b ? a - b : b - a;
        if (difference * 100 <= b * 3) return 1;
    }
    return 0;
}

static void add_card_display_mode(VideoLayout layout, int width, int height, int image_height) {
    if (mode_count >= MAX_DISPLAY_MODES || find_display_mode(layout, width, height, image_height) >= 0) return;
    // A working mode already shows this picture size in these colours.
    for (int i = 0; i < mode_count; ++i) {
        const DisplayMode &m = display_modes[i];
        if (m.layout != VGA_TEXT && m.width == width && m.image_height == image_height &&
            layout_depth(m.layout) == layout_depth(layout) && display_mode_available(i)) return;
    }
    DisplayMode &m = display_modes[mode_count];
    m.layout = layout;
    m.width = width;
    m.height = height;
    m.image_height = image_height;
    detected_vbe_mode[mode_count] = -1;
    ++mode_count;
}

// Add a resolution the card reports that the built-in table lacks, with
// letterboxed 16:10 and 16:9 views on 4:3 and 5:4 screens.
static void add_card_resolution(const unsigned char *info) {
    unsigned attributes = vbe_word(info);
    if ((attributes & 0x13) != 0x13 || info[24] != 1) return; // supported graphics, details given
    int width = vbe_word(info + 18), height = vbe_word(info + 20);
    if (width < 320 || width > 2048 || height < 200 || height > 1536 || (width & 7) ||
        !standard_ratio(width, height)) return;
    VideoLayout layout;
    if (info[27] == 4 && info[25] == 8) layout = VBE_INDEXED;
    else if (info[27] == 6 && info[25] == 15) layout = VBE_RGB555;
    else if (info[27] == 6 && info[25] == 16) layout = info[33] == 5 ? VBE_RGB555 : VBE_RGB565;
    else if (info[27] == 6 && info[25] == 24) layout = VBE_RGB888;
    else if (info[27] == 6 && info[25] == 32) layout = VBE_RGB8888;
    else return;
    add_card_display_mode(layout, width, height, height);
}

// Every width gets every aspect. A size the card offers natively (1280x720) is used
// as is; a missing one is made by stretching a taller mode of the same width
// (1280x720 drawn in 1280x1024 for a widescreen monitor that stretches the picture).
static void add_stretched_views() {
    int count = mode_count;
    for (int i = 0; i < count; ++i) {
        DisplayMode base = display_modes[i];
        if (base.layout < VBE_INDEXED || base.image_height != base.height || detected_vbe_mode[i] < 0) continue;
        const int targets[] = {base.width * 3 / 4, base.width * 10 / 16, base.width * 9 / 16};
        for (int t = 0; t < 3; ++t) {
            if (targets[t] >= base.height || mode_count >= MAX_DISPLAY_MODES) continue;
            int before = mode_count;
            add_card_display_mode(base.layout, base.width, base.height, targets[t]);
            if (mode_count == before) continue;
            detected_vbe_mode[before] = detected_vbe_mode[i];
            detected_banked[before] = detected_banked[i];
        }
    }
}

static int matches_planar_800(unsigned number, const unsigned char *info) {
    unsigned attributes = vbe_word(info);
    if (!detected_vga || (attributes & 0x61) != 1 ||
        vbe_word(info + 16) != 100 || vbe_word(info + 8) != 0xA000) return 0;
    if ((number == 0x102 || number == 0x6A) && detected_vbe_version < 0x0102 &&
        !(attributes & 2)) return 1;
    return (attributes & 0x10) && vbe_word(info + 18) == 800 && vbe_word(info + 20) == 600 &&
           info[24] == 4 && info[25] == 4 && info[27] == 3;
}

static void register_vbe_mode(unsigned number) {
    unsigned char info[256];
    if (!vbe_mode_info(number, info)) return;
    if ((detected_planar_800 < 0 || number == 0x102 ||
         (number == 0x6A && detected_planar_800 != 0x102)) && matches_planar_800(number, info)) {
        detected_planar_800 = number;
    }
    add_card_resolution(info);
    for (int i = 0; i < mode_count; ++i) {
        const DisplayMode &mode = display_modes[i];
        if (mode.layout == VGA_TEXT && mode.width == 132) {
            unsigned preferred = mode.height == 86 ? 0x10A : 0x109;
            if ((detected_vbe_mode[i] < 0 || number == preferred) &&
                (vbe_word(info) & 0x39) == 9 && vbe_word(info + 18) == 132 &&
                vbe_word(info + 20) == mode.height / 2) detected_vbe_mode[i] = number;
            continue;
        }
        if (mode.layout < VBE_INDEXED ||
            (detected_vbe_mode[i] >= 0 && number != preferred_banked_mode(mode))) continue;
        VbeDisplay candidate;
        memset(&candidate, 0, sizeof(candidate));
        if (match_banked_mode(info, mode, candidate)) {
            detected_vbe_mode[i] = number;
            detected_banked[i] = candidate;
        }
    }
}

static unsigned long vbe_far_address(const unsigned char *pointer) {
    return 16UL * vbe_word(pointer + 2) + vbe_word(pointer);
}

static void detect_display_modes() {
    memcpy(display_modes, builtin_display_modes, sizeof(builtin_display_modes));
    mode_count = builtin_mode_count;
    for (int i = 0; i < MAX_DISPLAY_MODES; ++i) detected_vbe_mode[i] = -1;
    BiosRegs regs;
    memset(&regs, 0, sizeof(regs));
    regs.x.ax = 0x1A00;
    bios_interrupt(0x10, &regs);
    detected_vga = (regs.x.ax & 255) == 0x1A;

    // Read the adapter information and mode list before changing video modes.
    unsigned char info[512];
    memset(info, 0, sizeof(info));
    memcpy(info, "VBE2", 4);
    memset(&regs, 0, sizeof(regs));
    regs.x.ax = 0x4F00;
    if (!vbe_buffer_call(regs, info, sizeof(info)) || memcmp(info, "VESA", 4)) return;
    detected_vbe_version = vbe_word(info + 4);

    unsigned long address = vbe_far_address(info + 6);
    for (int j = 0; address && address < 0x100000UL && j < (int)sizeof(detected_oem) - 1; ++j, ++address) {
        unsigned char c;
        read_real_memory(&c, 1, address);
        if (!c) break;
        detected_oem[j] = c >= 32 && c <= 126 ? c : ' ';
    }

    // A BIOS can place the list inside its result buffer. Copy the mode words
    // before calling 4F01h, which may reuse the same real-mode buffer.
    unsigned short numbers[256];
    int count = 0;
    address = vbe_far_address(info + 14);
    while (address && address <= 0xFFFFEUL && count < (int)(sizeof(numbers) / sizeof(numbers[0]))) {
        unsigned short number;
        read_real_memory(&number, sizeof(number), address);
        if (number == 0xFFFF) break;
        numbers[count++] = number;
        address += 2;
    }
    for (int k = 0; k < count; ++k) {
        if (numbers[k] >= 0x14 && numbers[k] <= 0x3FFF) register_vbe_mode(numbers[k]);
    }
    // The VESA 6Ah legacy alias can be exposed separately from the VBE list.
    if (detected_planar_800 < 0) register_vbe_mode(0x6A);
    add_stretched_views();
}

static int display_mode_available(int index) {
    const DisplayMode &mode = display_modes[index];
    if (mode.layout >= VBE_INDEXED || (mode.layout == VGA_TEXT && mode.width == 132))
        return detected_vbe_mode[index] >= 0;
    if (mode.width == 400 || mode.width == 800) return detected_planar_800 >= 0;
    return detected_vga;
}

static int vbe_select_window(int window, unsigned long offset) {
    VbeWindow &state = vbe_display.windows[window];
    unsigned long size = (unsigned long)vbe_display.window_size_kb * 1024;
    if (state.start != ~0UL && offset >= state.start && offset - state.start < size) return 1;
    unsigned bank = (unsigned)(offset / size);
    BiosRegs regs;
    memset(&regs, 0, sizeof(regs));
    regs.x.ax = 0x4F05;
    regs.x.bx = window;
    regs.x.dx = bank * vbe_display.bank_step;
    bios_interrupt(0x10, &regs);
    if (regs.x.ax != 0x004F) return 0;
    state.start = (unsigned long)bank * size;
    return 1;
}

static int vbe_set_palette(unsigned char *colors) {
    BiosRegs regs;
    memset(&regs, 0, sizeof(regs));
    regs.x.ax = 0x4F09;
    regs.x.cx = 256;
    return vbe_buffer_call(regs, colors, 256 * 4);
}

static int apply_banked_palette() {
    if (!is_banked_mode() || vbe_display.vga_compatible) return 0;
    unsigned char colors[256 * 4];
    for (int i = 0; i < 256; ++i) {
        colors[i * 4] = current_palette[i].b / 4;
        colors[i * 4 + 1] = current_palette[i].g / 4;
        colors[i * 4 + 2] = current_palette[i].r / 4;
        colors[i * 4 + 3] = 0;
    }
    vbe_set_palette(colors);
    return 1;
}

static int set_banked_video_mode() {
    int index = (int)(display_mode - display_modes);
    int number = detected_vbe_mode[index];
    if (number < 0) return 0;
    vbe_display = detected_banked[index];
    vbe_visible_base = vbe_frame_base = vbe_second_page = 0;
    BiosRegs regs;
    memset(&regs, 0, sizeof(regs));
    regs.x.ax = 0x4F02;
    regs.x.bx = number;
    bios_interrupt(0x10, &regs);
    if (regs.x.ax != 0x004F) return 0;

    unsigned long last = (unsigned long)vbe_display.pitch * display_mode->height - 1;
    if (!vbe_select_window(vbe_display.write_window, last) ||
        !vbe_select_window(vbe_display.read_window, last)) return 0;
    if (display_mode->width >= 640 && detected_vbe_version >= 0x0200 && vbe_display.extra_pages) {
        // Verify both bank windows can reach the end of a second complete image.
        if (vbe_select_window(vbe_display.write_window, 2 * last + 1) &&
            vbe_select_window(vbe_display.read_window, 2 * last + 1)) {
            vbe_second_page = last + 1;
        }
    }
    if (is_high_color()) {
        init_graphics_ui_palette();
    } else if (!vbe_display.vga_compatible) {
        unsigned char blank_palette[256 * 4];
        memset(blank_palette, 0, sizeof(blank_palette));
        if (!vbe_set_palette(blank_palette)) return 0;
    }
    return 1;
}

static void banked_transfer(unsigned long offset, void *buffer, unsigned count, int read) {
    offset += vbe_frame_base;
    int window = read ? vbe_display.read_window : vbe_display.write_window;
    VbeWindow &state = vbe_display.windows[window];
    unsigned long size = (unsigned long)vbe_display.window_size_kb * 1024;
#ifdef __TURBOC__
    unsigned long memory = 16UL * FP_SEG(buffer) + FP_OFF(buffer);
#else
    unsigned char *memory = (unsigned char *)buffer;
#endif
    while (count && vbe_select_window(window, offset)) {
        unsigned within = (unsigned)(offset - state.start);
        unsigned long available = size - within;
        unsigned chunk = count;
        if (chunk > available) chunk = (unsigned)available;
        unsigned long address = 16UL * state.segment + within;
#ifdef __TURBOC__
        unsigned video_seg = (unsigned)(address >> 4), video_off = (unsigned)(address & 15);
        unsigned ram_seg = (unsigned)(memory >> 4), ram_off = (unsigned)(memory & 15);
        if (read) movedata(video_seg, video_off, ram_seg, ram_off, chunk);
        else movedata(ram_seg, ram_off, video_seg, video_off, chunk);
#else
        if (read) read_real_memory(memory, chunk, address);
        else copy_to_vram(memory, chunk, address);
#endif
        offset += chunk;
        memory += chunk;
        count -= chunk;
    }
}

static int banked_bytes_per_pixel() {
    if (display_mode->layout == VBE_RGB888) return 3;
    if (display_mode->layout == VBE_RGB8888) return 4;
    return is_high_color() ? 2 : 1;
}

static int is_true_color() {
    return display_mode->layout >= VBE_RGB888;
}

static int banked_output_row(int y) {
    if (display_mode->height == SCREEN_HEIGHT) return y;
    return (int)(((long)y * display_mode->height + SCREEN_HEIGHT - 1) / SCREEN_HEIGHT);
}

static void write_banked_row(int x, int y, void *row, int pixels) {
    int bytes = banked_bytes_per_pixel();
    int end = banked_output_row(y + 1);
    for (int physical_y = banked_output_row(y); physical_y < end; ++physical_y) {
        unsigned long offset = (unsigned long)physical_y * vbe_display.pitch + x * bytes;
        banked_transfer(offset, row, pixels * bytes, 0);
    }
}

static unsigned pack_banked_rgb(const RGBColor &color) {
    return (((unsigned)color.r >> (8 - vbe_display.rgb_bits[0])) << vbe_display.rgb_shift[0]) |
           (((unsigned)color.g >> (8 - vbe_display.rgb_bits[1])) << vbe_display.rgb_shift[1]) |
           (((unsigned)color.b >> (8 - vbe_display.rgb_bits[2])) << vbe_display.rgb_shift[2]);
}

// Store one direct-colour pixel (2, 3 or 4 bytes) at dest.
static void store_banked_rgb(unsigned char *dest, const RGBColor &color) {
    if (!is_true_color()) {
        unsigned value = pack_banked_rgb(color);
        dest[0] = (unsigned char)value;
        dest[1] = (unsigned char)(value >> 8);
        return;
    }
    if (display_mode->layout == VBE_RGB8888) dest[3] = 0;
    dest[vbe_display.rgb_shift[0] >> 3] = color.r;
    dest[vbe_display.rgb_shift[1] >> 3] = color.g;
    dest[vbe_display.rgb_shift[2] >> 3] = color.b;
}

static void fill_banked_row(int x, int y, int pixels, unsigned char color) {
    static unsigned char words[1600];
    int bytes = banked_bytes_per_pixel();
    int capacity = sizeof(words) / bytes;
    int count = pixels < capacity ? pixels : capacity;
    if (is_high_color()) {
        store_banked_rgb(words, current_palette[color]);
        for (int i = 1; i < count; ++i) memcpy(words + i * bytes, words, bytes);
    } else {
        memset(words, color, count);
    }
    for (int start = 0; start < pixels; start += capacity) {
        int remaining = pixels - start;
        write_banked_row(x + start, y, words, remaining < capacity ? remaining : capacity);
    }
}

// Set when the screen shows a picture view that panning may slide (see scroll_view).
static int drawn_view_valid = 0;

static void clear_current_frame() {
    drawn_view_valid = 0;
    if (!is_banked_mode()) {
        clear_screen(screen_buffer, framebuffer_stride(), SCREEN_HEIGHT);
        return;
    }

    // The VBE mode check covers pitch * height, including scanline padding.
    // Clear contiguous spans so bank selection and far setup are paid per span.
    unsigned long size = (unsigned long)vbe_display.pitch * display_mode->height;
#ifdef __TURBOC__
    int window = vbe_display.write_window;
    VbeWindow &state = vbe_display.windows[window];
    unsigned long window_size = (unsigned long)vbe_display.window_size_kb * 1024;
    unsigned long offset = vbe_frame_base;
    unsigned long end = offset + size;
    while (offset < end && vbe_select_window(window, offset)) {
        unsigned within = (unsigned)(offset - state.start);
        unsigned long span = window_size - within;
        if (span > end - offset) span = end - offset;
        unsigned count = span > 32768UL ? 32768U : (unsigned)span;
        unsigned long address = 16UL * state.segment + within;
        _fmemset(MK_FP((unsigned)(address >> 4), (unsigned)(address & 15)), 0, count);
        offset += count;
    }
#else
    static unsigned char blank[1600];
    for (unsigned long offset = 0; offset < size; offset += sizeof(blank)) {
        unsigned count = size - offset < sizeof(blank) ? (unsigned)(size - offset) : sizeof(blank);
        banked_transfer(offset, blank, count, 0);
    }
#endif
}

static int begin_banked_frame() {
    if (!vbe_second_page) return 0;
    vbe_frame_base = vbe_second_page - vbe_visible_base;
    return 1;
}

static int vbe_set_display_start(unsigned row, int retrace) {
    BiosRegs regs;
    memset(&regs, 0, sizeof(regs));
    regs.x.ax = 0x4F07;
    regs.x.bx = retrace ? 0x80 : 0;
    regs.x.dx = row;
    bios_interrupt(0x10, &regs);
    return regs.x.ax == 0x004F;
}

static int vbe_display_start_is(unsigned row) {
    BiosRegs regs;
    memset(&regs, 0, sizeof(regs));
    regs.x.ax = 0x4F07;
    regs.x.bx = 1;
    bios_interrupt(0x10, &regs);
    return regs.x.ax == 0x004F && regs.x.cx == 0 && regs.x.dx == row;
}

static void present_banked_frame() {
    unsigned row = vbe_frame_base ? display_mode->height : 0;
    if (vbe_set_display_start(row, 1) && vbe_display_start_is(row)) {
        vbe_visible_base = vbe_frame_base;
        return;
    }

    // Keep using the visible page if the adapter rejects display-start changes.
    vbe_set_display_start(vbe_visible_base ? display_mode->height : 0, 0);
    unsigned long completed_base = vbe_frame_base;
    unsigned long size = (unsigned long)vbe_display.pitch * display_mode->height;
    for (unsigned long offset = 0; offset < size; offset += sizeof(plane_buffer)) {
        unsigned count = size - offset < sizeof(plane_buffer) ? (unsigned)(size - offset) : sizeof(plane_buffer);
        vbe_frame_base = completed_base;
        banked_transfer(offset, plane_buffer, count, 1);
        vbe_frame_base = vbe_visible_base;
        banked_transfer(offset, plane_buffer, count, 0);
    }
    vbe_second_page = 0;
}

static void transfer_banked_rectangle(int x, int y, int width, int height,
                                      void *buffer, int read) {
    int bytes = banked_bytes_per_pixel();
    unsigned row_bytes = width * bytes;
    int end = banked_output_row(y + height);
#ifdef __TURBOC__
    unsigned long memory = 16UL * FP_SEG(buffer) + FP_OFF(buffer);
#else
    unsigned char *memory = (unsigned char *)buffer;
#endif
    for (int physical_y = banked_output_row(y); physical_y < end; ++physical_y) {
        unsigned long offset = (unsigned long)physical_y * vbe_display.pitch + x * bytes;
#ifdef __TURBOC__
        void *row = MK_FP((unsigned)(memory >> 4), (unsigned)(memory & 15));
#else
        void *row = memory;
#endif
        banked_transfer(offset, row, row_bytes, read);
        memory += row_bytes;
    }
}

static void filter_banked_stretch(int x, int y, int width, int height) {
    if (is_high_color() || !uses_filtered_stretch()) return;
    static unsigned char before[800], after[800];
    int first = banked_output_row(y);
    int end = banked_output_row(y + height);
    for (int row = first + (11 - first % 10) % 10; row < end && row + 1 < display_mode->height; row += 10) {
        // Work in 800-pixel pieces so screens wider than 800 fit the buffers.
        for (int done = 0; done < width; done += 800) {
            int count = width - done > 800 ? 800 : width - done;
            unsigned long offset = (unsigned long)row * vbe_display.pitch + x + done;
            banked_transfer(offset - vbe_display.pitch, before, count, 1);
            banked_transfer(offset + vbe_display.pitch, after, count, 1);
            for (int col = 0; col < count; ++col) before[col] = cached_stretch_blend(before[col], after[col]);
            banked_transfer(offset, before, count, 0);
        }
    }
}

static int set_vbe_800x600() {
    BiosRegs r; memset(&r, 0, sizeof(r));
    r.x.ax = 0x4F02;
    if (detected_planar_800 < 0) return 0;
    r.x.bx = detected_planar_800;
    bios_interrupt(0x10, &r);
    if (r.x.ax != 0x004F) {
        if (detected_planar_800 != 0x6A) return 0;
        r.x.ax = 0x006A;
        bios_interrupt(0x10, &r);
        r.x.ax = 0x0F00;
        bios_interrupt(0x10, &r);
        if ((r.x.ax & 0x7F) != 0x6A) return 0;
    }

    // Check that the legacy CRTC exposes the 800x600 display timing.
    unsigned char overflow = read_crtc(0x07);
    int last_line = read_crtc(0x12) | ((overflow & 0x02) << 7)
                                   | ((overflow & 0x40) << 3);
    return read_crtc(0x01) == 99 && last_line == 599;
}

static int set_400x300_mode_x() {
    if (!set_vbe_800x600()) return 0;

    // Keep the BIOS clock, display totals, blanking and sync. The VGA
    // 256-color shift mode emits four pixels per eight-dot character.
    outportw(0x3C4, 0x0604); // Extended memory, planar addressing
    outportw(0x3C4, 0x0F02); // Enable all four write planes
    outportw(0x3CE, 0x0001); // Disable set/reset for CPU writes
    outportw(0x3CE, 0x0003); // No rotate or logical operation
    outportw(0x3CE, 0x4005); // 256-color shift, write mode 0
    outportw(0x3CE, 0xFF08); // Write every bit
    outportw(0x3CE, 0x0506); // Graphics, A0000 64 KiB aperture
    outportw(0x3D4, 0x0014); // Disable doubleword addressing
    outportw(0x3D4, 0xE317); // Byte addressing
    outportw(0x3D4, 0x3213); // 50 words = 100 bytes per plane per row
    outportw(0x3D4, (read_crtc(0x09) & 0x60) << 8 | 0x0109); // Two scanlines per row
    // Mode 102h leaves the EGA attribute palette (6 -> 14h, 8-15 -> 38h-3Fh).
    // The 256-color pipeline still passes each pixel nibble through these
    // registers, so map them 1:1 as mode 13h does.
    for (int i = 0; i < 16; ++i) write_attribute(i, i);
    write_attribute(0x10, 0x41); // Graphics, 8-bit color
    write_attribute(0x13, 0x00); // No horizontal panning
    write_attribute(0x14, 0x00); // No palette index override
    outportb(0x3C6, 0xFF);
    inportb(0x3DA);
    outportb(0x3C0, 0x20); // Enable video output
    return 1;
}

static void set_640x400_timing() {
    // Mode 12h supplies 640-dot horizontal timing and 16-color addressing.
    // Use the VGA 400-line vertical timing with one scanline per memory row.
    unsigned char misc = inportb(0x3CC);
    outportw(0x3C4, 0x0100);
    outportb(0x3C2, (misc & 0x3F) | 0x40);
    outportw(0x3C4, 0x0300);
    outportw(0x3D4, (read_crtc(0x11) & 0x7F) << 8 | 0x11);
    outportw(0x3D4, 0xBF06); outportw(0x3D4, 0x1F07);
    outportw(0x3D4, 0x4009); outportw(0x3D4, 0x9C10);
    outportw(0x3D4, 0x8F12); outportw(0x3D4, 0x9615);
    outportw(0x3D4, 0xB916); outportw(0x3D4, 0x8E11);
}

void set_text_mode();
static int allocate_wide_bmp_rows();
static void free_wide_bmp_rows();

static void free_video_buffers() {
    free_wide_bmp_rows();
    free_screen(screen_buffer);
    free_screen(background_buffer);
    screen_buffer = NULL;
    background_buffer = NULL;
}

static void allocate_video_buffers() {
    free_video_buffers();
    if (is_banked_mode()) {
        if (!allocate_wide_bmp_rows()) {
            set_text_mode();
            fprintf(stderr, "Not enough DOS RAM for the VBE scanlines.\n");
            exit(1);
        }
        return;
    }
    // Reserve space for the tallest logical frame in this hardware mode.
    unsigned long frame_size = (unsigned long)framebuffer_stride() * display_mode->height;
    screen_buffer = allocate_screen(frame_size);
    // 640-wide modes use the driver cursor. 800-wide modes save only the cursor rectangle.
    int needs_background = display_mode->layout < VGA_PLANAR_16;
    background_buffer = needs_background ? allocate_screen(frame_size) : NULL;
    if (!screen_buffer || (needs_background && !background_buffer)) {
        BiosRegs r; memset(&r, 0, sizeof(r));
        r.x.ax = 0x0003;
        bios_interrupt(0x10, &r);
        fprintf(stderr, "Not enough DOS RAM for the screen buffers.\n");
        exit(1);
    }
}


static const int text_cursor_char = 0x0D;

// PAL's arrow at the two standard VGA font heights.
static unsigned char text_arrow16[] = {
    0x00, 0x00, 0x80, 0xC0, 0xE0, 0xF0, 0xF8, 0xFC,
    0xFE, 0xFF, 0xFF, 0xF8, 0xEC, 0xCC, 0x86, 0x02
};
static unsigned char text_arrow8[] = {
    0x00, 0x80, 0xE0, 0xF8, 0xFE, 0xFF, 0xEC, 0x86
};
#ifdef __TURBOC__
static unsigned short far text_cells[132 * 50];
#else
static unsigned short text_cells[132 * 50];
#endif
static int text_cursor_cell = -1;
static unsigned short text_cursor_saved; // what the arrow covers

static void install_text_arrow() {
    unsigned short height = 0;
    read_real_memory(&height, sizeof(height), 0x485UL);
    if (height < 1 || height > 32) height = 16;
    unsigned char glyph[32];
    unsigned char *source = height <= 8 ? text_arrow8 : text_arrow16;
    int source_height = height <= 8 ? 8 : 16;
    for (int i = 0; i < height; ++i) glyph[i] = source[i * source_height / height];
#ifdef __TURBOC__
    struct REGPACK r;
    memset(&r, 0, sizeof(r));
    r.r_ax = 0x1100;
    r.r_bx = height << 8;
    r.r_cx = 1;
    r.r_dx = text_cursor_char;
    r.r_es = FP_SEG(glyph);
    r.r_bp = FP_OFF(glyph);
    intr(0x10, &r);
#else
    BiosRegs r;
    memset(&r, 0, sizeof(r));
    dosmemput(glyph, height, __tb);
    r.x.ax = 0x1100;
    r.x.bx = height << 8;
    r.x.cx = 1;
    r.x.dx = text_cursor_char;
    r.x.es = __tb >> 4;
    r.x.bp = __tb & 15;
    bios_interrupt(0x10, &r);
#endif
}

static int set_viewer_text_mode() {
    BiosRegs r;
    memset(&r, 0, sizeof(r));
    if (SCREEN_WIDTH == 132) {
        r.x.ax = 0x4F02;
        r.x.bx = detected_vbe_mode[display_mode - display_modes];
        bios_interrupt(0x10, &r);
        if (r.x.ax != 0x004F) return 0;
    } else {
        r.x.ax = 3;
        bios_interrupt(0x10, &r);
        if (SCREEN_HEIGHT == 100) {
            r.x.ax = 0x1112;
            r.x.bx = 0;
            bios_interrupt(0x10, &r);
        }
    }
    unsigned short cols = 0, crtc = 0;
    unsigned char rows = 0;
    read_real_memory(&cols, sizeof(cols), 0x44AUL);
    read_real_memory(&rows, sizeof(rows), 0x484UL);
    read_real_memory(&crtc, sizeof(crtc), 0x463UL);
    if (cols != SCREEN_WIDTH || rows + 1 != SCREEN_HEIGHT / 2 || crtc != 0x3D4) return 0;
    r.x.ax = 0x1003;
    r.x.bx = 0;
    bios_interrupt(0x10, &r);
    r.x.ax = 0x0100;
    r.x.cx = 0x2000;
    bios_interrupt(0x10, &r);
    install_text_arrow();
    text_cursor_cell = -1;
    return 1;
}

static int set_custom_video_mode(int allow_failure = 0) {
    if (!display_mode_available((int)(display_mode - display_modes))) {
        if (allow_failure) return 0;
        set_text_mode();
        fprintf(stderr, "The video BIOS does not offer this PicView mode.\n");
        exit(1);
    }
    mode_x_visible_page = 0;
    planar_palette_pending = 0;
    scanline_ready = scanline_dirty = 0;
    scanline_ticks32 = 0;
    SCREEN_WIDTH = display_mode->width;
    SCREEN_HEIGHT = framebuffer_height();
    if (uses_mode_x_pages()) {
        mode_x_page_size = ((unsigned)(SCREEN_WIDTH / 4) * display_mode->height + 255U) & 0xFF00U;
    }
    BiosRegs r; memset(&r, 0, sizeof(r));

    if (display_mode->layout == VGA_TEXT) {
        if (!set_viewer_text_mode()) {
            if (allow_failure) return 0;
            set_text_mode();
            fprintf(stderr, "The BIOS could not set this text mode.\n");
            exit(1);
        }
    } else if (is_banked_mode()) {
        if (!set_banked_video_mode()) {
            if (allow_failure) return 0;
            r.x.ax = 0x0003; bios_interrupt(0x10, &r);
            fprintf(stderr, "This VBE display mode is unavailable.\n");
            exit(1);
        }
    } else if (SCREEN_WIDTH == 800) {
        if (!set_vbe_800x600()) {
            if (allow_failure) return 0;
            r.x.ax = 0x0003; bios_interrupt(0x10, &r);
            fprintf(stderr, "800-wide modes require VGA-compatible VBE mode 102h.\n");
            exit(1);
        }
    } else if (display_mode->layout == VGA_PLANAR_16) {
        r.x.ax = 0x0012; bios_interrupt(0x10, &r);
        if (display_mode->height == 400) set_640x400_timing();
    } else if (SCREEN_WIDTH == 400) {
        if (!set_400x300_mode_x()) {
            if (allow_failure) return 0;
            r.x.ax = 0x0003; bios_interrupt(0x10, &r);
            fprintf(stderr, "400x300 requires VGA-compatible VBE 800x600 mode 102h.\n");
            exit(1);
        }
    } else {
        r.x.ax = 0x0013; bios_interrupt(0x10, &r);
        if (display_mode->layout == VGA_PLANAR_256) { // 320x240 Mode X
            outportw(0x3C4, 0x0604); outportw(0x3C4, 0x0100);
            outportb(0x3C2, 0xE3);   outportw(0x3C4, 0x0300);
            outportw(0x3D4, (read_crtc(0x11) & 0x7F) << 8 | 0x11);
            outportw(0x3D4, 0x0D06); outportw(0x3D4, 0x3E07);
            outportw(0x3D4, 0x4109); outportw(0x3D4, 0xEA10);
            outportw(0x3D4, 0xAC11); outportw(0x3D4, 0xDF12);
            outportw(0x3D4, 0x0014); outportw(0x3D4, 0xE715);
            outportw(0x3D4, 0x0616); outportw(0x3D4, 0xE317);
            outportw(0x3C4, 0x0F02);
        }
    }

    allocate_video_buffers();
    return 1;
}

void init_mouse() {
    BiosRegs r; memset(&r, 0, sizeof(r));
    bios_interrupt(0x33, &r);
    mouse_installed = r.x.ax == 0xFFFF;
    if (!mouse_installed) return;

    memset(&r, 0, sizeof(r));
    r.x.ax = 0x0007;
    if (display_mode->layout == VGA_TEXT) r.x.dx = SCREEN_WIDTH * 8 - 1;
    else r.x.dx = display_mode->layout == VGA_PLANAR_16 || is_banked_mode() ? SCREEN_WIDTH - 1 : 2 * SCREEN_WIDTH - 1;
    bios_interrupt(0x33, &r);

    memset(&r, 0, sizeof(r));
    r.x.ax = 0x0008;
    r.x.dx = display_mode->layout == VGA_TEXT ? SCREEN_HEIGHT * 4 - 1 : display_mode->height - 1;
    bios_interrupt(0x33, &r);
    if (is_banked_mode()) vbe_display.windows[0].start = vbe_display.windows[1].start = ~0UL;
}

void show_mouse() {
    BiosRegs r; memset(&r, 0, sizeof(r));
    r.x.ax = 0x0001; bios_interrupt(0x33, &r);
}

void hide_mouse() {
    BiosRegs r; memset(&r, 0, sizeof(r));
    r.x.ax = 0x0002; bios_interrupt(0x33, &r);
}

void get_mouse_status(int *x, int *y, int *click) {
    if (!mouse_installed) { *x = *y = -1; *click = 0; return; }
    BiosRegs r; 
    memset(&r, 0, sizeof(r));
    r.x.ax = 0x0003; 
    bios_interrupt(0x33, &r);
    *click = r.x.bx & 1; 

    if (display_mode->layout == VGA_PLANAR_16 || is_banked_mode()) {
        *x = r.x.cx; *y = output_to_framebuffer_y(r.x.dx);
    } else if (display_mode->layout == VGA_TEXT) {
        *x = r.x.cx / 8;
        *y = r.x.dx / 4;
    } else {
        *x = r.x.cx / 2;
        *y = SCREEN_HEIGHT == display_mode->height ? r.x.dx : output_to_framebuffer_y(r.x.dx);
    }
}

void set_text_mode() {
    BiosRegs r; memset(&r, 0, sizeof(r));
    r.x.ax = 0x0003; bios_interrupt(0x10, &r);
}

// --- DYNAMIC PRIMITIVES ---
static int settings_clip_active;
static int settings_clip_left, settings_clip_top, settings_clip_right, settings_clip_bottom;

static unsigned char read_packed_pixel(int x, int y) {
    unsigned char pair = screen_buffer[(unsigned long)y * (SCREEN_WIDTH / 2) + x / 2];
    return (x & 1) ? (pair & 15) : (pair >> 4);
}

void put_pixel(int x, int y, unsigned char color) {
    if (x < 0 || x >= SCREEN_WIDTH || y < 0 || y >= SCREEN_HEIGHT) return;
    if (settings_clip_active && (x < settings_clip_left || x >= settings_clip_right ||
                                y < settings_clip_top || y >= settings_clip_bottom)) return;
    if (is_banked_mode()) {
        fill_banked_row(x, y, 1, color);
    } else if (uses_packed_framebuffer()) {
        unsigned long offset = (unsigned long)y * (SCREEN_WIDTH / 2) + x / 2;
        unsigned char pair = screen_buffer[offset];
        screen_buffer[offset] = (x & 1) ? ((pair & 0xF0) | (color & 15))
                                       : ((pair & 15) | ((color & 15) << 4));
    } else {
        screen_buffer[(unsigned long)y * SCREEN_WIDTH + x] = color;
    }
}

static void write_banked_image_row(int x, int y, ScreenBuffer source, int width);

static void write_image_row(int x, int y, ScreenBuffer source, int width) {
    if (is_banked_mode()) {
        write_banked_image_row(x, y, source, width);
        return;
    }
    if (!uses_packed_framebuffer()) {
        copy_screen(screen_buffer + (unsigned long)y * SCREEN_WIDTH + x, source, width, 1);
        return;
    }

#ifdef __TURBOC__
    unsigned char far *row = (unsigned char far *)(screen_buffer + (unsigned long)y * (SCREEN_WIDTH / 2) + x / 2);
    const unsigned char far *pixels = (const unsigned char far *)source;
#else
    unsigned char *row = screen_buffer + (unsigned long)y * (SCREEN_WIDTH / 2) + x / 2;
    const unsigned char *pixels = source;
#endif
    if (x & 1) {
        *row = (*row & 0xF0) | (*pixels & 15);
        ++row;
        ++pixels;
        --width;
    }
    while (width >= 2) {
        *row++ = ((pixels[0] & 15) << 4) | (pixels[1] & 15);
        pixels += 2;
        width -= 2;
    }
    if (width) *row = (*row & 15) | ((*pixels & 15) << 4);
}


void draw_hline(int x, int y, int length, unsigned char color) {
    if (y < 0 || y >= SCREEN_HEIGHT || x >= SCREEN_WIDTH || length <= 0) return;
    if (settings_clip_active) {
        if (y < settings_clip_top || y >= settings_clip_bottom || x >= settings_clip_right) return;
        if (x < settings_clip_left) { length -= settings_clip_left - x; x = settings_clip_left; }
        if (length > settings_clip_right - x) length = settings_clip_right - x;
    }
    if (x < 0) { length += x; x = 0; }
    if (length > SCREEN_WIDTH - x) length = SCREEN_WIDTH - x;
    if (length <= 0) return;
    if (is_banked_mode()) {
        fill_banked_row(x, y, length, color);
        return;
    }

    int stride = framebuffer_stride();
    if (uses_packed_framebuffer()) {
        if (x & 1) { put_pixel(x++, y, color); --length; }
        if (length & 1) put_pixel(x + length - 1, y, color);
        x /= 2;
        length /= 2;
        color = (color & 15) * 17;
    }
    if (!length) return;

    ScreenBuffer dest = screen_buffer + (unsigned long)y * stride + x;
#ifdef __TURBOC__
    unsigned long address = 16UL * FP_SEG(dest) + FP_OFF(dest);
    _fmemset(MK_FP((unsigned)(address >> 4), (unsigned)(address & 15)), color, length);
#else
    memset(dest, color, length);
#endif
}

void draw_vline(int x, int y, int length, unsigned char color) {
    for (int i = 0; i < length; i++) put_pixel(x, y + i, color);
}

void draw_rectangle(int x, int y, int width, int height, unsigned char color) {
    if (width <= 0 || height <= 0) return;
    draw_hline(x, y, width, color);
    draw_hline(x, y + height - 1, width, color);
    draw_vline(x, y, height, color);
    draw_vline(x + width - 1, y, height, color);
}

void fill_rectangle(int x, int y, int width, int height, unsigned char color) {
    if (width <= 0 || height <= 0) return;
    for (int i = 0; i < height; i++) {
        draw_hline(x, y + i, width, color);
    }
}

static unsigned ui_glyph_index(unsigned char c) {
    if (c < 32 || c > 126) c = '?';
    return c - 32;
}

static int ui_scale() {
    return SCREEN_WIDTH >= 640 && !skin_on() ? 2 : 1; // skin 2 counts in pixels
}

static int ui_width() {
    return SCREEN_WIDTH / ui_scale();
}

static int ui_height() {
    return SCREEN_HEIGHT / ui_scale();
}

static int ui_text_width(const char *text) {
    int scale = ui_scale();
    int width = 0;
    for (const char *p = text; *p; ++p) {
        unsigned index = ui_glyph_index(*p);
        width += (scale == 2 ? ui_large_font[index].width : ui_font[index].width) + scale;
    }
    return width ? (width - 1) / scale : 0;
}

static void draw_ui_char(int x, int y, const UiGlyph &glyph, const unsigned char *colors) {
    for (int row = 0; row < ui_font_height; ++row) {
        unsigned long pixels = glyph.rows[row];
        for (int col = 0; col < glyph.width; ++col) {
            int coverage = (int)(pixels >> (2 * (ui_font_max_width - 1))) & 3;
            if (coverage) put_pixel(x + col, y + row, colors[coverage]);
            pixels <<= 2;
        }
    }
}

static void draw_large_ui_char(int x, int y, const UiLargeGlyph &glyph, const unsigned char *colors) {
    for (int row = 0; row < ui_large_font_height; ++row) {
        for (int group = 0; group * 4 < glyph.width; ++group) {
            unsigned char pixels = glyph.rows[row][group];
            for (int bit = 0; pixels && bit < 4; ++bit) {
                int coverage = pixels >> 6;
                if (coverage) put_pixel(x + group * 4 + bit, y + row, colors[coverage]);
                pixels <<= 2;
            }
        }
    }
}

void draw_ui_text(int x, int y, const char *str, int right_edge = 0, int dim = 0, int hover = 0) {
    int scale = ui_scale();
    int right = right_edge ? right_edge * scale : SCREEN_WIDTH;
    x *= scale;
    y *= scale;
    static const unsigned char normal_colors[] = {BLACK, DARK_GREY, DARK_GREY, LIGHT_GREY};
    static const unsigned char dim_colors[] = {BLACK, BLACK, DARK_GREY, DARK_GREY};
    static const unsigned char hover_colors[] = {ACCENT, ACCENT, LIGHT_GREY, WHITE};
    const unsigned char *colors = hover ? hover_colors : (dim ? dim_colors : normal_colors);

    while (*str) {
        unsigned index = ui_glyph_index(*str++);
        if (scale == 2) {
            const UiLargeGlyph &large = ui_large_font[index];
            if (x + large.width > right) break;
            draw_large_ui_char(x, y, large, colors);
            x += large.width + 2;
        } else {
            const UiGlyph &small = ui_font[index];
            if (x + small.width > right) break;
            draw_ui_char(x, y, small, colors);
            x += small.width + 1;
        }
    }
}


enum UiAction {
    UI_NONE, UI_PREVIOUS, UI_FIT, UI_NEXT, UI_ZOOM_IN, UI_ZOOM_OUT, UI_DITHER, UI_EXIT, UI_OPEN, UI_SETTINGS, UI_SETTINGS_BACK, UI_SETTINGS_TEST, UI_SETTINGS_COLORS, UI_SETTINGS_SAVE,
    UI_SETTINGS_KEEP, UI_SETTINGS_REVERT, UI_SETTINGS_TAB, UI_SETTINGS_DISPLAY, UI_SETTINGS_GRAPHICS,
    UI_SETTINGS_TEXT, UI_SETTINGS_SLIDESHOW, UI_HOVER_OFF, UI_HOVER_ON,
    UI_SLIDE_SHORTER, UI_SLIDE_LONGER, UI_FULLSCREEN, UI_SLIDESHOW, UI_PAUSE_SLIDESHOW, UI_IMAGE_INFO,
    UI_ROTATE_LEFT, UI_ROTATE_RIGHT, UI_SCANLINE_PALETTE, UI_SKIN_1, UI_SKIN_2
};

enum UiMenu { UI_MENU_NONE, UI_MENU_FILE, UI_MENU_VIEW };
enum FrameButton { FRAME_NONE = -1, FRAME_FILE, FRAME_VIEW, FRAME_CLOSE,
                   FRAME_ROTATE_LEFT, FRAME_FIT, FRAME_PREV, FRAME_SLIDESHOW, FRAME_NEXT,
                   FRAME_FULLSCREEN, FRAME_ROTATE_RIGHT,
                   FRAME_BUTTON_COUNT };
static int hovered_frame_button = FRAME_NONE;
static int hovered_menu_row = -1;
static int setting_hover_effects = 1;

struct UiItem {
    UiAction action;
    const char *label;
};

static const UiItem footer_items[] = {
    { UI_ROTATE_LEFT, "RotL" }, { UI_FIT, "\035" }, { UI_PREVIOUS, "|\021" },
    { UI_SLIDESHOW, "\020" }, { UI_NEXT, "\020|" }, { UI_FULLSCREEN, "[]" },
    { UI_ROTATE_RIGHT, "RotR" }
};
static const UiItem file_items[] = {
    { UI_OPEN, "Open... Ctrl+O" }, { UI_PREVIOUS, "Previous" },
    { UI_NEXT, "Next" }, { UI_EXIT, "Exit" }
};
static const UiItem view_items[] = {
    { UI_FIT, "Fit image" }, { UI_ZOOM_IN, "Zoom in" },
    { UI_ZOOM_OUT, "Zoom out" }, { UI_DITHER, "Dither" },
    { UI_SETTINGS, "Settings... F4" }, { UI_FULLSCREEN, "Full screen  F" },
    { UI_SLIDESHOW, "Slideshow  F11" }, { UI_IMAGE_INFO, "Image Info  I" },
    { UI_ROTATE_LEFT, "Rotate left  [" }, { UI_ROTATE_RIGHT, "Rotate right  ]" }
};

static const int footer_button_widths[] = {16, 16, 16, 16, 16, 16, 16};
static const int text_footer_widths[] = {6, 3, 4, 3, 4, 4, 6};
static const int ui_header_bottom = 11;
static const int ui_footer_height = 15;
static const int footer_button_height = ui_footer_height - 2;
static const int menu_row_height = ui_font_height + 4;

static int footer_button_x(int index, const int *widths, int available, int gap) {
    int offset = 0;
    int width = 0;
    const int count = FRAME_BUTTON_COUNT - FRAME_ROTATE_LEFT;
    for (int i = 0; i < count; ++i) {
        if (i == index) offset = width;
        width += widths[i];
        if (i + 1 < count) width += gap;
    }
    return (available - width) / 2 + offset;
}

static int footer_button_y() {
    return ui_height() - ui_footer_height + 1;
}

static const UiItem *menu_items(UiMenu menu, int *count) {
    if (menu == UI_MENU_FILE) {
        *count = sizeof(file_items) / sizeof(file_items[0]);
        return file_items;
    }
    *count = sizeof(view_items) / sizeof(view_items[0]);
    return view_items;
}

static const char *widest_menu_label(const UiItem &item) {
    return item.action == UI_DITHER ? "Dither diffusion" : item.label;
}

static int skin_menu_width(UiMenu menu);
static int menu_width(UiMenu menu) {
    if (skin_on()) return skin_menu_width(menu);
    int count, widest = 0;
    const UiItem *items = menu_items(menu, &count);
    for (int i = 0; i < count; ++i) {
        int width = ui_text_width(widest_menu_label(items[i]));
        if (width > widest) widest = width;
    }
    return (widest + 13) & ~1; // border and 5 pixels on each side
}

static int text_menu_width(UiMenu menu) {
    int count, widest = 0;
    const UiItem *items = menu_items(menu, &count);
    for (int i = 0; i < count; ++i) {
        int width = strlen(widest_menu_label(items[i]));
        if (width > widest) widest = width;
    }
    return widest + 4; // border and a space on each side
}

// Skin 2: the lines of the frame, in pixels. From 640 pixels on they lie where a
// text screen has them; smaller screens get narrow bars.
static int skin_wide() { return SCREEN_WIDTH >= 640; }
static int skin_line() { return skin_wide() ? 2 : 1; }      // width of an upright line
static int skin_left() { return skin_wide() ? 3 : 0; }
static int skin_top() { return skin_wide() ? 7 : 0; }
static int skin_menu_pad() { return skin_wide() ? 8 : 2; }  // above and below the items
static int skin_text_pad() { return skin_wide() ? 13 : 8; } // from a line to its text
static int header_bottom() {
    if (!skin_on()) return ui_header_bottom;
    return skin_wide() ? 39 : 21;
}
// 16 pixels a row, a little less where a long menu would not fit (320x180).
static int skin_row_height(UiMenu menu) {
    int count;
    menu_items(menu, &count);
    int fit = (SCREEN_HEIGHT - header_bottom() - 2 * skin_menu_pad() - 2) / count;
    return fit < 16 ? fit : 16;
}
static int footer_top() {
    if (!skin_on()) return ui_height() - ui_footer_height;
    return SCREEN_HEIGHT - (skin_wide() ? 40 : 24);
}

static int menu_x(UiMenu menu) {
    if (skin_on()) return menu == UI_MENU_FILE ? skin_left() : (skin_wide() ? 59 : 47);
    return menu == UI_MENU_FILE ? 2 : ui_menu_divider;
}

static int graphics_menu_row_at(UiMenu menu, int x, int y) {
    int left = menu_x(menu);
    int top = ui_header_bottom + 1;
    if (skin_on()) top = header_bottom() + skin_menu_pad();
    if (x <= left || x >= left + menu_width(menu) - 1 || y <= top) return -1;

    int count;
    menu_items(menu, &count);
    int row = (y - top - 1) / (skin_on() ? skin_row_height(menu) : menu_row_height);
    return row < count ? row : -1;
}

static UiAction menu_action_at(UiMenu menu, int x, int y) {
    int count;
    const UiItem *items = menu_items(menu, &count);
    int row = graphics_menu_row_at(menu, x, y);
    return row < 0 ? UI_NONE : items[row].action;
}

static void fill_ui_rectangle(int x, int y, int width, int height, unsigned char color) {
    int scale = ui_scale();
    fill_rectangle(x * scale, y * scale, width * scale, height * scale, color);
}

static void draw_ui_rectangle(int x, int y, int width, int height, unsigned char color) {
    if (ui_scale() == 1) {
        draw_rectangle(x, y, width, height, color);
        return;
    }
    fill_ui_rectangle(x, y, width, 1, color);
    fill_ui_rectangle(x, y + height - 1, width, 1, color);
    fill_ui_rectangle(x, y + 1, 1, height - 2, color);
    fill_ui_rectangle(x + width - 1, y + 1, 1, height - 2, color);
}


struct MenuBounds {
    int x, y, width, height;
};

static MenuBounds settings_controls[56];
static int settings_control_count;
static int settings_record_controls;
static int settings_mouse_x = -1, settings_mouse_y = -1;

static int settings_control_hover(int x, int y, int width, int height, int enabled = 1) {
    if (!enabled) return 0;
    if (settings_record_controls && settings_control_count < (int)(sizeof(settings_controls) / sizeof(settings_controls[0]))) {
        MenuBounds box = {x, y, width, height};
        settings_controls[settings_control_count++] = box;
    }
    return setting_hover_effects && settings_mouse_x >= x && settings_mouse_x < x + width &&
           settings_mouse_y >= y && settings_mouse_y < y + height;
}

static const char *frame_button_label(int button) {
    static const char *header[] = {"File", "View", "X"};
    return button < FRAME_ROTATE_LEFT ? header[button] : footer_items[button - FRAME_ROTATE_LEFT].label;
}

static MenuBounds skin_button_bounds(int button);
static MenuBounds graphics_button_bounds(int button) {
    if (skin_on()) return skin_button_bounds(button);
    MenuBounds bounds = {1, 1, ui_menu_divider - 1, ui_header_bottom - 1};
    if (button == FRAME_VIEW) {
        bounds.x = ui_menu_divider + 1;
        bounds.width = ui_title_divider - bounds.x;
    } else if (button == FRAME_CLOSE) {
        bounds.x = ui_width() - 14;
        bounds.width = 13;
    } else if (button >= FRAME_ROTATE_LEFT) {
        int index = button - FRAME_ROTATE_LEFT;
        bounds.x = footer_button_x(index, footer_button_widths, ui_width(), 3);
        bounds.y = footer_button_y();
        bounds.width = footer_button_widths[index];
        bounds.height = footer_button_height;
    }
    return bounds;
}

static int button_contains(const MenuBounds &bounds, int x, int y) {
    return x >= bounds.x && x < bounds.x + bounds.width &&
           y >= bounds.y && y < bounds.y + bounds.height;
}

static int graphics_button_at(int x, int y) {
    for (int button = FRAME_FILE; button < FRAME_BUTTON_COUNT; ++button) {
        if (button_contains(graphics_button_bounds(button), x, y)) return button;
    }
    return FRAME_NONE;
}

// Coverage masks for the clockwise arrow at each UI scale.
static const unsigned long rotate_icon_small[12][2] = {
    {0xC0UL, 0x0UL},
    {0xF0UL, 0x60UL},
    {0x1F0UL, 0xF0UL},
    {0x3E4UL, 0x1C0UL},
    {0x3CCUL, 0x304UL},
    {0x606UL, 0x204UL},
    {0x606UL, 0x204UL},
    {0x70EUL, 0x204UL},
    {0x30CUL, 0x30CUL},
    {0x3FCUL, 0x1F8UL},
    {0xF0UL, 0x60UL},
    {0x0UL, 0x0UL},
};
static const unsigned long rotate_icon_large[22][2] = {
    {0x3000UL, 0x2000UL},
    {0x7C00UL, 0x3800UL},
    {0x3E00UL, 0x3C00UL},
    {0x1F00UL, 0xF00UL},
    {0x7F80UL, 0x3F00UL},
    {0x1FF00UL, 0xFE00UL},
    {0x3FE30UL, 0x1FC00UL},
    {0x3F870UL, 0x3F830UL},
    {0x7B078UL, 0x30030UL},
    {0x70038UL, 0x70038UL},
    {0x70038UL, 0x70038UL},
    {0x70038UL, 0x60018UL},
    {0x70038UL, 0x60018UL},
    {0x70038UL, 0x70038UL},
    {0x78078UL, 0x30030UL},
    {0x38070UL, 0x38070UL},
    {0x3E1F0UL, 0x1C0E0UL},
    {0x1FFE0UL, 0x1FFE0UL},
    {0xFFC0UL, 0x7F80UL},
    {0x3F00UL, 0x1E00UL},
    {0x0UL, 0x0UL},
    {0x0UL, 0x0UL},
};

static unsigned char icon_color = LIGHT_GREY;

static void draw_rotate_icon(const MenuBounds &box, int clockwise) {
    int scale = ui_scale();
    int size = scale == 2 ? 22 : 12;
    const unsigned long (*rows)[2] = scale == 2 ? rotate_icon_large : rotate_icon_small;
    int left = box.x * scale + (box.width * scale - size) / 2;
    int top = box.y * scale + (box.height * scale - size) / 2;
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            unsigned long mask = 1UL << (clockwise ? size - 1 - x : x);
            if (rows[y][0] & mask) {
                put_pixel(left + x, top + y, rows[y][1] & mask ? icon_color : (icon_color == WHITE ? LIGHT_GREY : DARK_GREY));
            }
        }
    }
}

static void draw_navigation_icon(const MenuBounds &box, int button) {
    const int size = 9;
    const int radius = size / 2;
    int left = box.x + (box.width - size) / 2;
    int top = box.y + (box.height - size) / 2;
    if (button == FRAME_SLIDESHOW) left += 2;
    else fill_ui_rectangle(left + (button == FRAME_NEXT ? size - 1 : 0), top, 1, size, icon_color);
    for (int row = 0; row < size; ++row) {
        int length = radius + 1 - abs(row - radius);
        int x = button == FRAME_PREV ? left + size - length : left;
        fill_ui_rectangle(x, top + row, length, 1, icon_color);
    }
}

static void draw_fullscreen_icon(const MenuBounds &box) {
    const int size = 9;
    const int corner = 3;
    int left = box.x + (box.width - size) / 2;
    int top = box.y + (box.height - size) / 2;
    int right = left + size - 1;
    int bottom = top + size - 1;
    fill_ui_rectangle(left, top, corner, 1, icon_color);
    fill_ui_rectangle(right - corner + 1, top, corner, 1, icon_color);
    fill_ui_rectangle(left, bottom, corner, 1, icon_color);
    fill_ui_rectangle(right - corner + 1, bottom, corner, 1, icon_color);
    fill_ui_rectangle(left, top + 1, 1, corner - 1, icon_color);
    fill_ui_rectangle(right, top + 1, 1, corner - 1, icon_color);
    fill_ui_rectangle(left, bottom - corner + 1, 1, corner - 1, icon_color);
    fill_ui_rectangle(right, bottom - corner + 1, 1, corner - 1, icon_color);
}

static void draw_fit_icon(const MenuBounds &box) {
    int scale = ui_scale();
    int radius = 5 * scale;
    int x = box.x * scale + (box.width * scale - 1) / 2;
    int y = box.y * scale + (box.height * scale - 1) / 2;
    draw_hline(x - radius, y, 2 * radius + 1, icon_color);
    draw_vline(x, y - radius, 2 * radius + 1, icon_color);
    for (int step = 1; step < 2 * scale; ++step) {
        int width = 2 * step + 1;
        int distance = radius - step;
        draw_hline(x - step, y - distance, width, icon_color);
        draw_hline(x - step, y + distance, width, icon_color);
        draw_vline(x - distance, y - step, width, icon_color);
        draw_vline(x + distance, y - step, width, icon_color);
    }
}

// --- Skin 2: the look of the text-mode programs, drawn with the video card's 8x16 letters ---
#ifdef __TURBOC__
#pragma codeseg PVSKIN_TEXT
#endif
static unsigned char skin_font[256 * 16];
static int skin_font_ready = 0;
static UiMenu skin_open_menu = UI_MENU_NONE; // its title stays lit

static int skin_on() {
    return ui_skin && display_mode->layout != VGA_TEXT;
}

static void load_skin_font() {
    skin_font_ready = 1;
#ifdef __TURBOC__
    struct REGPACK r;
    memset(&r, 0, sizeof(r));
    r.r_ax = 0x1130;
    r.r_bx = 0x0600;
    intr(0x10, &r);
    unsigned long address = 16UL * r.r_es + r.r_bp;
#else
    BiosRegs r;
    memset(&r, 0, sizeof(r));
    r.x.ax = 0x1130;
    r.x.bx = 0x0600;
    bios_interrupt(0x10, &r);
    unsigned long address = 16UL * r.x.es + r.x.bp;
#endif
    read_real_memory(skin_font, sizeof(skin_font), address);
}

static void draw_skin_char(int x, int y, unsigned char c, unsigned char color) {
    if (!skin_font_ready) load_skin_font();
    for (int row = 0; row < 16; ++row) {
        int bits = skin_font[c * 16 + row];
        for (int col = 0; bits; ++col, bits = (bits << 1) & 0xFF) {
            if (!(bits & 0x80)) continue;
            int length = 1;
            while (bits & (0x80 >> length)) ++length;
            draw_hline(x + col, y + row, length, color);
            col += length - 1;
            bits = (bits << (length - 1)) & 0xFF;
        }
    }
}

static void draw_skin_text(int x, int y, const char *text, unsigned char color, int limit = 0) {
    if (!limit) limit = SCREEN_WIDTH;
    for (; *text && x + 8 <= limit; ++text, x += 8) draw_skin_char(x, y, (unsigned char)*text, color);
}

static const int skin_wide_buttons[] = {34, 34, 34, 34, 34, 34, 34};
static const int skin_small_buttons[] = {24, 24, 24, 24, 24, 24, 24};

static MenuBounds skin_button_bounds(int button) {
    int wide = skin_wide();
    MenuBounds box = {skin_left() + skin_line(), skin_top() + 1, 0, header_bottom() - skin_top() - 1};
    if (button == FRAME_FILE) box.width = menu_x(UI_MENU_VIEW) - box.x;
    else if (button == FRAME_VIEW) {
        box.x = menu_x(UI_MENU_VIEW) + skin_line();
        box.width = (wide ? 115 : 95) - box.x;
    } else if (button == FRAME_CLOSE) {
        box.x = SCREEN_WIDTH - (wide ? 35 : 23);
        box.width = wide ? 30 : 22;
    } else {
        box.width = wide ? 34 : 24;
        box.x = footer_button_x(button - FRAME_ROTATE_LEFT, wide ? skin_wide_buttons : skin_small_buttons,
                                SCREEN_WIDTH, wide ? 10 : 3);
        box.y = footer_top() + (wide ? 4 : 3);
        box.height = wide ? 24 : 18;
    }
    return box;
}

static void draw_skin_button(int button) {
    MenuBounds box = skin_button_bounds(button);
    int lit = button == hovered_frame_button ||
              (button == FRAME_FILE && skin_open_menu == UI_MENU_FILE) ||
              (button == FRAME_VIEW && skin_open_menu == UI_MENU_VIEW);
    const char *label = frame_button_label(button);
    int text_width = 8 * (int)strlen(label);
    int text_x = box.x + (box.width - text_width) / 2;
    int text_y = box.y + (box.height - 16) / 2;
    fill_rectangle(box.x, box.y, box.width, box.height, BLACK);
    if (button >= FRAME_ROTATE_LEFT) {
        if (lit) fill_rectangle(box.x, text_y, box.width, 16, ACCENT);
        if (button == FRAME_ROTATE_LEFT || button == FRAME_ROTATE_RIGHT) {
            icon_color = lit ? WHITE : LIGHT_GREY;
            draw_rotate_icon(box, button == FRAME_ROTATE_RIGHT);
            return;
        }
    } else if (lit) {
        int margin = skin_wide() ? 8 : 4;
        fill_rectangle(text_x - margin, text_y, text_width + 2 * margin, 16, ACCENT);
    }
    draw_skin_text(text_x, text_y, label, lit ? WHITE : LIGHT_GREY);
}

static void relight_skin_menus(UiMenu open) {
    skin_open_menu = open;
    draw_skin_button(FRAME_FILE);
    draw_skin_button(FRAME_VIEW);
}

// The shortcut key at the end of a menu label, or NULL.
static const char *skin_menu_key(const char *label) {
    const char *gap = strstr(label, "  ");
    if (gap) return gap + 2;
    gap = strstr(label, "... ");
    return gap ? gap + 4 : NULL;
}

static int skin_label_length(const char *label) {
    const char *key = skin_menu_key(label);
    int length = key ? (int)(key - label) : (int)strlen(label);
    while (length && label[length - 1] == ' ') --length;
    return length;
}

static int skin_menu_width(UiMenu menu) {
    int count, plain = 0, keyed = 0, keys = 0;
    const UiItem *items = menu_items(menu, &count);
    for (int i = 0; i < count; ++i) {
        const char *label = widest_menu_label(items[i]);
        const char *key = skin_menu_key(label);
        int length = skin_label_length(label);
        if (length > plain) plain = length;
        if (key && length > keyed) keyed = length;
        if (key && (int)strlen(key) > keys) keys = (int)strlen(key);
    }
    if (keyed + 2 + keys > plain) plain = keyed + 2 + keys;
    return 8 * plain + 2 * skin_text_pad();
}

static void draw_skin_menu_item(const MenuBounds &box, const char *label, int lit) {
    int margin = skin_wide() ? 2 : 1;
    unsigned char color = lit ? WHITE : LIGHT_GREY;
    fill_rectangle(box.x, box.y, box.width, box.height, BLACK);
    if (lit) fill_rectangle(box.x + margin, box.y, box.width - 2 * margin, box.height, ACCENT);
    int pad = skin_text_pad() - skin_line();
    int length = skin_label_length(label);
    draw_skin_text(box.x + pad, box.y, label, color, box.x + pad + 8 * length);
    const char *key = skin_menu_key(label);
    if (key) draw_skin_text(box.x + box.width - pad - 8 * (int)strlen(key), box.y, key, color);
}

static const char *display_aspect(const DisplayMode &mode);

static void draw_skin_frame(float zoom) {
    int wide = skin_wide(), line = skin_line();
    int left = skin_left(), top = skin_top(), header = header_bottom(), footer = footer_top();
    int bottom = SCREEN_HEIGHT - 1 - top, right = SCREEN_WIDTH - left - (wide ? 2 : 1) - line + 1;
    if (wide) right = SCREEN_WIDTH - 5;
    int width = right + line - left;
    int title = wide ? 115 : 95, close = SCREEN_WIDTH - (wide ? 37 : 24);

    fill_rectangle(title + line, top + 1, close - title - line, header - top - 1, BLACK);
    fill_rectangle(left, top, width, 1, LIGHT_GREY);
    fill_rectangle(left, header, width, 1, LIGHT_GREY);
    fill_rectangle(left, footer, width, 1, LIGHT_GREY);
    fill_rectangle(left, bottom, width, 1, LIGHT_GREY);
    fill_rectangle(left, top, line, bottom - top + 1, LIGHT_GREY);
    fill_rectangle(right, top, line, bottom - top + 1, LIGHT_GREY);
    fill_rectangle(menu_x(UI_MENU_VIEW), top, line, header - top, LIGHT_GREY);
    fill_rectangle(title, top, line, header - top, LIGHT_GREY);
    fill_rectangle(close, top, line, header - top, LIGHT_GREY);
    for (int button = FRAME_FILE; button < FRAME_BUTTON_COUNT; ++button) draw_skin_button(button);

    char suffix[20];
    suffix[0] = '\0';
    if (zoom > 0) sprintf(suffix, " - %ld%%", (long)(zoom * 100 + 0.5f));
    int text_y = top + (header - top - 15) / 2;
    int title_x = title + skin_text_pad();
    int suffix_x = title_x + 8 * (int)strlen(window_title);
    int last_x = close - 4 - 8 * (int)strlen(suffix);
    if (suffix_x > last_x) suffix_x = title_x + (last_x - title_x) / 8 * 8;
    draw_skin_text(title_x, text_y, window_title, LIGHT_GREY, suffix_x);
    draw_skin_text(suffix_x, text_y, suffix, LIGHT_GREY, close);

    if (zoom > 0) {
        MenuBounds first = skin_button_bounds(FRAME_ROTATE_LEFT);
        int y = first.y + (first.height - 16) / 2, x = wide ? 16 : 6;
        sprintf(suffix, "%dx%d", SCREEN_WIDTH, SCREEN_HEIGHT);
        draw_skin_text(x, y, suffix, LIGHT_GREY, first.x - 2);
        const char *aspect = display_aspect(*display_mode);
        draw_skin_text(SCREEN_WIDTH - x - 8 * (int)strlen(aspect), y, aspect, LIGHT_GREY);
    }
}
#ifdef __TURBOC__
#pragma codeseg PICVIEW_TEXT
#endif

static void draw_graphics_button(int button) {
    if (skin_on()) { draw_skin_button(button); return; }
    MenuBounds box = graphics_button_bounds(button);
    int hover = button == hovered_frame_button;
    fill_ui_rectangle(box.x, box.y, box.width, box.height, hover ? ACCENT : BLACK);
    icon_color = hover ? WHITE : LIGHT_GREY;
    if (button == FRAME_ROTATE_LEFT || button == FRAME_ROTATE_RIGHT) {
        draw_rotate_icon(box, button == FRAME_ROTATE_RIGHT);
        return;
    }
    if (button == FRAME_PREV || button == FRAME_SLIDESHOW || button == FRAME_NEXT) {
        draw_navigation_icon(box, button);
        return;
    }
    if (button == FRAME_FULLSCREEN) {
        draw_fullscreen_icon(box);
        return;
    }
    if (button == FRAME_FIT) {
        draw_fit_icon(box);
        return;
    }
    const char *label = frame_button_label(button);
    int text_height = ui_scale() == 2 ? (ui_large_font_height + 1) / 2 : ui_font_height;
    draw_ui_text(box.x + (box.width - ui_text_width(label)) / 2,
                 box.y + (box.height - text_height) / 2, label, box.x + box.width, 0, hover);
}

static MenuBounds menu_bounds(UiMenu menu) {
    int count;
    menu_items(menu, &count);
    MenuBounds bounds;
    if (skin_on()) {
        // Even edges, because two pixels share a byte in the 16-colour buffer.
        bounds.x = menu_x(menu) & ~1;
        bounds.y = header_bottom() + 1;
        bounds.width = (menu_x(menu) + menu_width(menu) + 1 - bounds.x) & ~1;
        bounds.height = count * skin_row_height(menu) + 2 * skin_menu_pad() + 1;
        return bounds;
    }
    int scale = ui_scale();
    bounds.x = menu_x(menu) * scale;
    bounds.y = (ui_header_bottom + 1) * scale;
    bounds.width = menu_width(menu) * scale;
    bounds.height = (count * menu_row_height + 2) * scale;
    return bounds;
}

static ScreenBuffer menu_underlay = NULL;
static MenuBounds saved_menu_bounds;

static void release_menu_underlay() {
    free_screen(menu_underlay);
    menu_underlay = NULL;
}

static void copy_menu_underlay(int restore) {
    if (is_banked_mode()) {
        const MenuBounds &bounds = saved_menu_bounds;
        transfer_banked_rectangle(bounds.x, bounds.y, bounds.width, bounds.height, menu_underlay, !restore);
        return;
    }
    int pixels_per_byte = uses_packed_framebuffer() ? 2 : 1;
    int width = saved_menu_bounds.width / pixels_per_byte;
    int stride = framebuffer_stride();
    ScreenBuffer line = screen_buffer + (unsigned long)saved_menu_bounds.y * stride
                        + saved_menu_bounds.x / pixels_per_byte;
    for (int row = 0; row < saved_menu_bounds.height; ++row) {
        ScreenBuffer video_row = line + (unsigned long)row * stride;
        ScreenBuffer saved = menu_underlay + (unsigned long)row * width;
        if (restore) copy_screen(video_row, saved, width, 1);
        else copy_screen(saved, video_row, width, 1);
    }
}

static int save_menu_underlay(UiMenu menu) {
    saved_menu_bounds = menu_bounds(menu);
    unsigned long size = (unsigned long)saved_menu_bounds.width * saved_menu_bounds.height;
    if (is_banked_mode()) {
        int rows = banked_output_row(saved_menu_bounds.y + saved_menu_bounds.height) -
                   banked_output_row(saved_menu_bounds.y);
        size = (unsigned long)saved_menu_bounds.width * rows * banked_bytes_per_pixel();
    } else if (uses_packed_framebuffer()) size /= 2;
    menu_underlay = allocate_screen(size);
    if (!menu_underlay) return 0;
    copy_menu_underlay(0);
    return 1;
}


static const char *menu_item_label(const UiItem &item, int dither_mode) {
    static const char *dither_labels[] = {"Dither off", "Dither ordered", "Dither diffusion"};
    return item.action == UI_DITHER ? dither_labels[dither_mode] : item.label;
}

static MenuBounds graphics_menu_item_bounds(UiMenu menu, int row) {
    MenuBounds box = {menu_x(menu) + 1, ui_header_bottom + 2 + row * menu_row_height,
                      menu_width(menu) - 2, menu_row_height};
    if (skin_on()) {
        box.x = menu_x(menu) + skin_line();
        box.y = header_bottom() + 1 + skin_menu_pad() + row * skin_row_height(menu);
        box.width = menu_width(menu) - 2 * skin_line();
        box.height = skin_row_height(menu);
    }
    return box;
}

static void draw_graphics_menu_item(UiMenu menu, int row, const UiItem &item, int dither_mode,
                                    int clear_background = 1) {
    MenuBounds box = graphics_menu_item_bounds(menu, row);
    int hover = row == hovered_menu_row;
    if (skin_on()) { draw_skin_menu_item(box, menu_item_label(item, dither_mode), hover); return; }
    int background = hover ? ACCENT : BLACK;
    if (hover || clear_background) fill_ui_rectangle(box.x, box.y, box.width, box.height, background);
    draw_ui_text(box.x + 5, box.y + 2, menu_item_label(item, dither_mode),
                 box.x + box.width - 3, 0, hover);
}

static void draw_ui_menu(UiMenu menu, int dither_mode) {
    int count;
    const UiItem *items = menu_items(menu, &count);
    int x = menu_x(menu);
    int y = ui_header_bottom + 1;
    int height = count * menu_row_height + 2;
    int width = menu_width(menu);
    if (skin_on()) {
        // The title bar's line is the menu's top border.
        y = header_bottom() + 1;
        height = count * skin_row_height(menu) + 2 * skin_menu_pad() + 1;
        fill_rectangle(x, y, width, height, BLACK);
        fill_rectangle(x, y, skin_line(), height, LIGHT_GREY);
        fill_rectangle(x + width - skin_line(), y, skin_line(), height, LIGHT_GREY);
        fill_rectangle(x, y + height - 1, width, 1, LIGHT_GREY);
        for (int item = 0; item < count; ++item) draw_graphics_menu_item(menu, item, items[item], dither_mode, 0);
        return;
    }
    fill_ui_rectangle(x, y, width, height, BLACK);
    draw_ui_rectangle(x, y, width, height, LIGHT_GREY);
    for (int i = 0; i < count; ++i) {
        draw_graphics_menu_item(menu, i, items[i], dither_mode, 0);
    }
}

#ifdef __TURBOC__
// The Settings screens get their own 16-bit code segment.
#pragma codeseg PVSET_TEXT
#endif

static int aspect_group(const DisplayMode &mode) {
    return ratio_group(mode.width, mode.image_height);
}

static const char *display_aspect(const DisplayMode &mode) {
    if (mode.layout == VGA_TEXT) return "";
    long w = mode.width, h = mode.image_height;
    if (w * 3 == h * 4) return "4:3";
    if (w * 4 == h * 5) return "5:4";
    if (w * 10 == h * 16) return "16:10";
    if (w * 9 == h * 16) return "16:9";
    static const char *nearest[] = {"4:3", "16:10", "16:9"};
    return nearest[aspect_group(mode)];
}

static const int settings_grid_x = 16;
static const int settings_aspect_y = 45;
static const int settings_colors_y = 60;
static const int settings_list_label_y = 77;
static const int settings_grid_y = 88;
static const int settings_row_height = 11;
static const int settings_cell_height = 11;
static const int settings_picker_x = 64;
static const int settings_picker_height = 13;
static const int settings_skin_y = 120;
static const char *settings_aspects[] = {"4:3 / 5:4", "16:10", "16:9"};
static const int settings_aspect_widths[] = {58, 40, 36};
static const int settings_depths[] = {4, 8, 15, 16, 24};
static const char *settings_depth_labels[] = {"16", "256", "32K", "64K", "16M"};
static const int settings_depth_count = 5;
static const int settings_depth_width = 30;
static const int settings_button_width = 50;
static const int settings_button_height = 15;
static const int settings_list_max = 20;

static int same_resolution(const DisplayMode &a, const DisplayMode &b) {
    return a.width == b.width && a.height == b.height && a.image_height == b.image_height;
}

// Same picture size, whatever the output mode (a letterboxed 1280x720 or a native one).
static int same_picture(const DisplayMode &a, const DisplayMode &b) {
    return a.width == b.width && a.image_height == b.image_height && (a.layout == VGA_TEXT) == (b.layout == VGA_TEXT);
}

static int display_depth(const DisplayMode &mode) {
    return layout_depth(mode.layout);
}

static const char *display_color_label(const DisplayMode &mode) {
    int depth = display_depth(mode);
    for (int d = 0; d < settings_depth_count; ++d) {
        if (settings_depths[d] == depth) return settings_depth_labels[d];
    }
    return "256";
}

// Pick the mode that shows `base`'s picture size: an available one with the wanted
// colour depth (a native screen before a letterboxed one), else any available depth.
static int mode_with_depth(int base, int depth) {
    const DisplayMode &want = display_modes[base];
    int best = -1, best_score = -1;
    for (int i = 0; i < mode_count; ++i) {
        const DisplayMode &m = display_modes[i];
        if (!same_picture(want, m)) continue;
        int score = 0;
        if (display_mode_available(i)) score += 8;
        if (display_depth(m) == depth) score += 4;
        if (m.height == m.image_height) score += 2;
        if (i == base) score += 1;
        if (score > best_score) { best = i; best_score = score; }
    }
    return best >= 0 ? best : base;
}

static int depth_available(int base, int depth) {
    for (int i = 0; i < mode_count; ++i) {
        if (same_picture(display_modes[base], display_modes[i]) && display_mode_available(i) &&
            display_depth(display_modes[i]) == depth) return 1;
    }
    return 0;
}

static int next_settings_depth(int selected, int depth) {
    int start = 0;
    while (start < settings_depth_count && settings_depths[start] != depth) ++start;
    for (int step = 1; step <= settings_depth_count; ++step) {
        int next = settings_depths[(start + step) % settings_depth_count];
        if (depth_available(selected, next)) return next;
    }
    return depth;
}

static int resolution_available(int base) {
    return display_mode_available(mode_with_depth(base, display_depth(display_modes[base])));
}

// One entry per picture size in an aspect group, smallest first. Unavailable sizes
// stay in the list (greyed); sizes only the card offers are added at the end of the table.
static int settings_resolution_list(int aspect, int *list) {
    int count = 0;
    for (int i = 0; i < mode_count; ++i) {
        const DisplayMode &m = display_modes[i];
        if (m.layout == VGA_TEXT || aspect_group(m) != aspect) continue;
        int duplicate = 0;
        for (int j = 0; j < count && !duplicate; ++j) duplicate = same_picture(display_modes[list[j]], m);
        if (duplicate) continue;
        if (count == settings_list_max) break;
        int at = count++;
        while (at > 0) {
            const DisplayMode &p = display_modes[list[at - 1]];
            if (p.width < m.width || (p.width == m.width && p.image_height <= m.image_height)) break;
            list[at] = list[at - 1];
            --at;
        }
        list[at] = i;
    }
    return count;
}

static int settings_text_list(int *list) {
    int count = 0;
    for (int i = 0; i < mode_count && count < settings_list_max; ++i) {
        if (display_modes[i].layout == VGA_TEXT) list[count++] = i;
    }
    return count;
}

// Move to another aspect group, keeping the width (or the nearest one) and the colours.
static int settings_mode_for_aspect(int selected, int aspect, int depth) {
    int list[settings_list_max];
    int count = settings_resolution_list(aspect, list);
    int width = display_modes[selected].width, best = -1, best_distance = 0;
    for (int pass = 0; pass < 2 && best < 0; ++pass) {
        for (int i = 0; i < count; ++i) {
            if (!pass && !resolution_available(list[i])) continue;
            int distance = display_modes[list[i]].width - width;
            if (distance < 0) distance = -distance;
            if (best < 0 || distance < best_distance) { best = list[i]; best_distance = distance; }
        }
    }
    return best < 0 ? selected : mode_with_depth(best, depth);
}

static int first_graphics_mode() {
    for (int i = 0; i < mode_count; ++i) {
        if (display_modes[i].layout != VGA_TEXT && display_mode_available(i)) return i;
    }
    return 0;
}

static int first_text_mode() {
    for (int i = 0; i < mode_count; ++i) {
        if (display_modes[i].layout == VGA_TEXT && display_mode_available(i)) return i;
    }
    return 9;
}

static int settings_list_columns(int count) {
    return count > 12 ? 4 : 3;
}

static int settings_column_width(int columns) {
    return (ui_width() - 2 * settings_grid_x) / columns;
}

static int settings_aspect_x(int aspect) {
    int x = settings_picker_x;
    for (int i = 0; i < aspect; ++i) x += settings_aspect_widths[i] + 4;
    return x;
}

static void settings_choose_aspect(int *selected, int depth, int aspect) {
    *selected = settings_mode_for_aspect(*selected, aspect, depth);
}

// `depth` is the colour count the user asked for; it is kept when the resolution
// changes, and used again whenever the new resolution offers it.
static void settings_choose_depth(int *selected, int *depth, int wanted) {
    if (!depth_available(*selected, wanted)) return;
    *depth = wanted;
    *selected = mode_with_depth(*selected, wanted);
}

enum SettingsTab { SETTINGS_DISPLAY, SETTINGS_GRAPHICS, SETTINGS_TEXT, SETTINGS_SLIDESHOW, SETTINGS_TAB_COUNT };
static SettingsTab settings_tab = SETTINGS_DISPLAY;
static const UiAction settings_tab_actions[] = {
    UI_SETTINGS_DISPLAY, UI_SETTINGS_GRAPHICS, UI_SETTINGS_TEXT, UI_SETTINGS_SLIDESHOW
};
static const int graphics_settings_edges[] = {0, 56, 120, 160, 231};
static const char *settings_tab_labels[] = {"Display", "Graphics", "Text", "Slideshow"};
static const char *settings_dither_labels[] = {"Dither: Off", "Dither: Ordered", "Dither: Diffusion"};

static int graphics_settings_hover(int x, int y, int width, int height, int enabled = 1) {
    int hover = settings_control_hover(x, y, width, height, enabled);
    if (hover) fill_ui_rectangle(x, y, width, height, ACCENT);
    return hover;
}

static void draw_settings_button(int x, int y, const char *label, int enabled = 1) {
    int color = enabled ? LIGHT_GREY : DARK_GREY;
    int hover = graphics_settings_hover(x, y, settings_button_width, settings_button_height, enabled);
    draw_ui_rectangle(x, y, settings_button_width, settings_button_height, color);
    draw_ui_text(x + (settings_button_width - ui_text_width(label)) / 2, y + 3, label, 0, !enabled, hover);
}

// One choice in the Aspect or Colors row: the chosen one gets a light frame.
static void draw_settings_picker(int x, int y, int width, const char *label, int chosen, int enabled) {
    int hover = graphics_settings_hover(x, y, width, settings_picker_height, enabled);
    if (chosen) fill_ui_rectangle(x, y, width, settings_picker_height, ACCENT);
    draw_ui_rectangle(x, y, width, settings_picker_height, chosen ? LIGHT_GREY : DARK_GREY);
    draw_ui_text(x + (width - ui_text_width(label)) / 2, y + 2, label, 0, !enabled, hover || chosen);
}

static const int minimum_slide_seconds = 1;
static const int maximum_slide_seconds = 60;
static int slide_seconds = 5;

static UiAction slideshow_settings_key(int key) {
    switch (key) {
        case KEY_ESC:
        case 256 + KEY_F4: return UI_SETTINGS_BACK;
        case 't':
        case 'T': return UI_SETTINGS_TAB;
        case 's':
        case 'S': return UI_SETTINGS_SAVE;
        case '-':
        case 256 + KEY_LEFT: return UI_SLIDE_SHORTER;
        case '+':
        case '=':
        case 256 + KEY_RIGHT: return UI_SLIDE_LONGER;
    }
    return UI_NONE;
}

static const char scanline_label[] = "Use color palette change on every scanline";
static const int scanline_option_height = 12;

// Only 16-colour modes offer it.
static int scanline_option_offered(int selected) {
    return sixteen_color_layout(display_modes[selected].layout);
}

static int scanline_option_width() {
    return ui_text_width(scanline_label) + 26;
}

static int settings_grid_bottom(int selected, int dither_y) {
    return dither_y - 2 - (scanline_option_offered(selected) ? scanline_option_height + 1 : 0);
}

static void draw_display_settings(int selected, int depth, int dither_mode, const char *message) {
    int width = ui_width();
    int height = ui_height();
    int button_x = width - settings_grid_x - settings_button_width;
    int apply_y = height - 25;
    draw_ui_rectangle(0, 0, width, height, LIGHT_GREY);
    fill_ui_rectangle(0, 14, width, 1, LIGHT_GREY);
    fill_ui_rectangle(63, 1, 1, 13, LIGHT_GREY);
    fill_ui_rectangle(width - 17, 1, 1, 13, LIGHT_GREY);
    draw_ui_text(6, 3, "Settings");
    int close_hover = graphics_settings_hover(width - 16, 1, 15, 13);
    draw_ui_text(width - 13, 3, "X", 0, 0, close_hover);

    int text_tab = settings_tab == SETTINGS_TEXT;
    fill_ui_rectangle(0, 30, width, 1, LIGHT_GREY);
    for (int tab = 0; tab < SETTINGS_TAB_COUNT; ++tab) {
        int x = graphics_settings_edges[tab];
        int next = graphics_settings_edges[tab + 1];
        if (tab == settings_tab) {
            fill_ui_rectangle(x + 1, 30, next - x - 1, 1, BLACK);
            fill_ui_rectangle(x + 4, 17, next - x - 8, 11, ACCENT);
        }
        int hover = graphics_settings_hover(x + 1, 15, next - x - 1, 15);
        fill_ui_rectangle(next, 15, 1, 15, LIGHT_GREY);
        draw_ui_text(x + 7, 18, settings_tab_labels[tab], next - 3, 0, hover || tab == settings_tab);
    }
    fill_ui_rectangle(button_x - 4, 15, 1, 15, LIGHT_GREY);
    int back_hover = graphics_settings_hover(button_x - 3, 15, width - button_x + 2, 15);
    draw_ui_text(button_x, 18, "< Back", 0, 0, back_hover);

    char text[80];
    if (settings_tab == SETTINGS_GRAPHICS) {
        draw_ui_text(settings_grid_x, 45, "Hover Effects");
        for (int option = 0; option < 2; ++option) {
            int y = 60 + option * 14;
            int hover = graphics_settings_hover(22, y, 68, 13);
            sprintf(text, "(%c) %s", setting_hover_effects == option ? '*' : ' ', option ? "On" : "Off");
            draw_ui_text(26, y + 1, text, 0, 0, hover);
        }
        int dither_hover = graphics_settings_hover(16, 96, 124, settings_button_height);
        draw_ui_rectangle(16, 96, 124, settings_button_height, LIGHT_GREY);
        draw_ui_text(22, 99, settings_dither_labels[dither_mode], 0, 0, dither_hover);
        draw_ui_text(settings_grid_x, settings_skin_y + 2, "Skin");
        for (int skin = 0; skin < 2; ++skin) {
            sprintf(text, "Skin %d", skin + 1);
            draw_settings_picker(settings_picker_x + skin * 50, settings_skin_y, 46, text, ui_skin == skin, 1);
        }
        if (message) draw_ui_text(settings_grid_x, apply_y + 3, message, button_x - 4);
        draw_settings_button(button_x, apply_y, "Save");
        return;
    }
    if (settings_tab == SETTINGS_SLIDESHOW) {
        draw_ui_text(settings_grid_x, 45, "Time per picture");
        draw_settings_button(16, 63, "-", slide_seconds > minimum_slide_seconds);
        draw_settings_button(142, 63, "+", slide_seconds < maximum_slide_seconds);
        sprintf(text, "%d sec", slide_seconds);
        draw_ui_text(77, 66, text);
        if (message) draw_ui_text(settings_grid_x, apply_y + 3, message, button_x - 4);
        draw_settings_button(button_x, apply_y, "Save");
        return;
    }
    if (detected_vbe_version) {
        sprintf(text, "VBE %u.%x  %.47s", detected_vbe_version >> 8, detected_vbe_version & 255, detected_oem);
    } else {
        strcpy(text, "VGA BIOS");
    }
    draw_ui_text(68, 5, text, button_x - 6);
    sprintf(text, "Current %dx%d  %s  %s colors", SCREEN_WIDTH, SCREEN_HEIGHT,
            display_aspect(*display_mode), display_color_label(*display_mode));
    draw_ui_text(settings_grid_x, 34, text);

    int list[settings_list_max];
    int dither_y = apply_y - 19;
    if (text_tab) {
        int count = settings_text_list(list);
        for (int i = 0; i < count; ++i) {
            const DisplayMode &mode = display_modes[list[i]];
            int available = display_mode_available(list[i]);
            int y = settings_aspect_y + i * settings_row_height;
            int hover = graphics_settings_hover(settings_grid_x, y, 124, settings_cell_height, available);
            if (list[i] == selected) draw_ui_rectangle(settings_grid_x, y, 124, settings_cell_height, LIGHT_GREY);
            sprintf(text, "%s%dx%d", list[i] == (int)(display_mode - display_modes) ? "* " : "",
                    mode.width, mode.height / 2);
            draw_ui_text(settings_grid_x + (124 - ui_text_width(text)) / 2, y + 1, text, 0, !available, hover);
        }
    } else {
        const DisplayMode &chosen = display_modes[selected];
        int aspect = aspect_group(chosen);
        draw_ui_text(settings_grid_x, settings_aspect_y + 3, "Aspect");
        for (int a = 0; a < 3; ++a) {
            int enabled = settings_mode_for_aspect(selected, a, depth) != selected || a == aspect;
            draw_settings_picker(settings_aspect_x(a), settings_aspect_y, settings_aspect_widths[a],
                                 settings_aspects[a], a == aspect, enabled);
        }
        draw_ui_text(settings_grid_x, settings_colors_y + 3, "Colors");
        int shown_depth = display_depth(chosen);
        for (int d = 0; d < settings_depth_count; ++d) {
            draw_settings_picker(settings_picker_x + d * (settings_depth_width + 4), settings_colors_y,
                                 settings_depth_width, settings_depth_labels[d],
                                 settings_depths[d] == shown_depth, depth_available(selected, settings_depths[d]));
        }
        draw_ui_text(settings_grid_x, settings_list_label_y, "Resolution");
        int count = settings_resolution_list(aspect, list);
        int columns = settings_list_columns(count);
        int column_width = settings_column_width(columns);
        int rows = (settings_grid_bottom(selected, dither_y) - settings_grid_y) / settings_row_height;
        for (int i = 0; i < count && i / columns < rows; ++i) {
            const DisplayMode &mode = display_modes[list[i]];
            int available = resolution_available(list[i]);
            int x = settings_grid_x + (i % columns) * column_width;
            int y = settings_grid_y + (i / columns) * settings_row_height;
            int hover = graphics_settings_hover(x, y, column_width, settings_cell_height, available);
            if (same_picture(mode, chosen)) draw_ui_rectangle(x, y, column_width, settings_cell_height, LIGHT_GREY);
            sprintf(text, "%s%dx%d", same_picture(mode, *display_mode) ? "* " : "", mode.width, mode.image_height);
            draw_ui_text(x + (column_width - ui_text_width(text)) / 2, y + 1, text, 0, !available, hover);
        }
    }

    if (scanline_option_offered(selected)) {
        int y = dither_y - scanline_option_height - 1;
        int hover = graphics_settings_hover(settings_grid_x, y, scanline_option_width(), scanline_option_height);
        draw_ui_rectangle(settings_grid_x + 2, y + 1, 10, 10, LIGHT_GREY);
        if (scanline_palette) fill_ui_rectangle(settings_grid_x + 5, y + 4, 4, 4, LIGHT_GREY);
        draw_ui_text(settings_grid_x + 18, y + 1, scanline_label, 0, 0, hover);
    }
    int available = display_mode_available(selected);
    const DisplayMode &mode = display_modes[selected];
    int test_x = button_x - settings_button_width - 5;
    int dither_hover = graphics_settings_hover(settings_grid_x, dither_y, 124, settings_button_height);
    draw_ui_rectangle(settings_grid_x, dither_y, 124, settings_button_height, LIGHT_GREY);
    draw_ui_text(settings_grid_x + 6, dither_y + 3, settings_dither_labels[dither_mode], 0, 0, dither_hover);
    if (!available) message = "Unavailable on this BIOS.";
    if (message) {
        draw_ui_text(settings_grid_x, apply_y + 3, message, test_x - 4);
    } else {
        if (text_tab) sprintf(text, "%dx%d text, 16 colors", mode.width, mode.height / 2);
        else sprintf(text, "Output %dx%d, %s colors", mode.width, mode.height, display_color_label(mode));
        draw_ui_text(settings_grid_x, apply_y + 3, text, test_x - 4);
    }
    draw_settings_button(test_x, apply_y, "Test", available);
    draw_settings_button(button_x, apply_y, "Save", available);
}

static UiAction display_settings_click(int x, int y, int *selected, int *depth) {
    int text_tab = settings_tab == SETTINGS_TEXT;
    int button_x = ui_width() - settings_grid_x - settings_button_width;
    if (y >= 0 && y < 14 && x >= ui_width() - 16) return UI_SETTINGS_BACK;
    if (y >= 15 && y < 30) {
        if (x >= button_x - 3) return UI_SETTINGS_BACK;
        for (int tab = 0; tab < SETTINGS_TAB_COUNT; ++tab) {
            if (x > graphics_settings_edges[tab] && x < graphics_settings_edges[tab + 1]) return settings_tab_actions[tab];
        }
    }
    int apply_y = ui_height() - 25;
    int test_x = button_x - settings_button_width - 5;
    if (settings_tab == SETTINGS_GRAPHICS) {
        if (x >= button_x && x < button_x + settings_button_width &&
            y >= apply_y && y < apply_y + settings_button_height) return UI_SETTINGS_SAVE;
        if (x >= 22 && x < 90 && y >= 60 && y < 73) return UI_HOVER_OFF;
        if (x >= 22 && x < 90 && y >= 74 && y < 87) return UI_HOVER_ON;
        if (x >= 16 && x < 140 && y >= 96 && y < 96 + settings_button_height) return UI_DITHER;
        if (y >= settings_skin_y && y < settings_skin_y + settings_picker_height) {
            if (x >= settings_picker_x && x < settings_picker_x + 46) return UI_SKIN_1;
            if (x >= settings_picker_x + 50 && x < settings_picker_x + 96) return UI_SKIN_2;
        }
        return UI_NONE;
    }
    if (settings_tab == SETTINGS_SLIDESHOW) {
        if (x >= button_x && x < button_x + settings_button_width &&
            y >= apply_y && y < apply_y + settings_button_height) return UI_SETTINGS_SAVE;
        if (y >= 63 && y < 63 + settings_button_height) {
            if (x >= 16 && x < 16 + settings_button_width) return UI_SLIDE_SHORTER;
            if (x >= 142 && x < 142 + settings_button_width) return UI_SLIDE_LONGER;
        }
        return UI_NONE;
    }
    if (y >= apply_y && y < apply_y + settings_button_height) {
        if (x >= button_x && x < button_x + settings_button_width) return UI_SETTINGS_SAVE;
        if (x >= test_x && x < test_x + settings_button_width) return UI_SETTINGS_TEST;
    }
    int dither_y = apply_y - 19;
    if (x >= settings_grid_x && x < settings_grid_x + 124 && y >= dither_y && y < dither_y + settings_button_height) {
        return UI_DITHER;
    }
    int option_y = dither_y - scanline_option_height - 1;
    if (scanline_option_offered(*selected) && x >= settings_grid_x && x < settings_grid_x + scanline_option_width() &&
        y >= option_y && y < option_y + scanline_option_height) return UI_SCANLINE_PALETTE;

    int list[settings_list_max];
    if (text_tab) {
        int count = settings_text_list(list);
        int row = (y - settings_aspect_y) / settings_row_height;
        if (x >= settings_grid_x && x < settings_grid_x + 124 && y >= settings_aspect_y && row < count)
            *selected = list[row];
        return UI_NONE;
    }
    if (y >= settings_aspect_y && y < settings_aspect_y + settings_picker_height) {
        for (int a = 0; a < 3; ++a) {
            int left = settings_aspect_x(a);
            if (x >= left && x < left + settings_aspect_widths[a]) settings_choose_aspect(selected, *depth, a);
        }
        return UI_NONE;
    }
    if (y >= settings_colors_y && y < settings_colors_y + settings_picker_height) {
        for (int d = 0; d < settings_depth_count; ++d) {
            int left = settings_picker_x + d * (settings_depth_width + 4);
            if (x >= left && x < left + settings_depth_width) settings_choose_depth(selected, depth, settings_depths[d]);
        }
        return UI_NONE;
    }
    int count = settings_resolution_list(aspect_group(display_modes[*selected]), list);
    int columns = settings_list_columns(count);
    int column_width = settings_column_width(columns);
    int column = (x - settings_grid_x) / column_width;
    int row = (y - settings_grid_y) / settings_row_height;
    int item = row * columns + column;
    if (x >= settings_grid_x && column < columns && y >= settings_grid_y &&
        y < settings_grid_bottom(*selected, dither_y) && item < count)
        *selected = mode_with_depth(list[item], *depth);
    return UI_NONE;
}

static UiAction display_settings_key(int key, int *selected, int *depth) {
    if (key == 'l' || key == 'L') return UI_SETTINGS_SLIDESHOW;
    if (key == 'g' || key == 'G') return UI_SETTINGS_GRAPHICS;
    if (settings_tab == SETTINGS_SLIDESHOW) return slideshow_settings_key(key);
    if (settings_tab == SETTINGS_GRAPHICS) {
        switch (key) {
            case 'h': case 'H': return setting_hover_effects ? UI_HOVER_OFF : UI_HOVER_ON;
            case 256 + KEY_UP: return UI_HOVER_OFF;
            case 256 + KEY_DOWN: return UI_HOVER_ON;
            case 'd': case 'D': return UI_DITHER;
            case 'k': case 'K': return ui_skin ? UI_SKIN_1 : UI_SKIN_2;
            case 's': case 'S': return UI_SETTINGS_SAVE;
            case 't': case 'T': return UI_SETTINGS_TAB;
            case KEY_ESC: case 256 + KEY_F4: return UI_SETTINGS_BACK;
        }
        return UI_NONE;
    }
    int text_tab = settings_tab == SETTINGS_TEXT;
    int list[settings_list_max];
    int count = text_tab ? settings_text_list(list)
                         : settings_resolution_list(aspect_group(display_modes[*selected]), list);
    int columns = text_tab ? 1 : settings_list_columns(count);
    int at = 0;
    while (at < count && !same_picture(display_modes[list[at]], display_modes[*selected])) ++at;
    int move = 0;
    switch (key) {
        case 't':
        case 'T': return UI_SETTINGS_TAB;
        case KEY_ESC:
        case 256 + KEY_F4: return UI_SETTINGS_BACK;
        case 13: return UI_SETTINGS_TEST;
        case 's':
        case 'S': return UI_SETTINGS_SAVE;
        case 'd':
        case 'D': return UI_DITHER;
        case 'p':
        case 'P': return scanline_option_offered(*selected) ? UI_SCANLINE_PALETTE : UI_NONE;
        case 'c':
        case 'C': if (!text_tab) settings_choose_depth(selected, depth, next_settings_depth(*selected, *depth)); break;
        case 'a':
        case 'A':
            if (!text_tab) {
                int aspect = aspect_group(display_modes[*selected]);
                for (int step = 1; step < 3; ++step) {
                    int before = *selected;
                    settings_choose_aspect(selected, *depth, (aspect + step) % 3);
                    if (*selected != before) break;
                }
            }
            break;
        case 256 + KEY_LEFT: if (at % columns > 0) move = -1; break;
        case 256 + KEY_RIGHT: if (at % columns + 1 < columns) move = 1; break;
        case 256 + KEY_UP: move = -columns; break;
        case 256 + KEY_DOWN: move = columns; break;
    }
    if (move && at < count && at + move >= 0 && at + move < count) {
        *selected = text_tab ? list[at + move] : mode_with_depth(list[at + move], *depth);
    }
    return UI_NONE;
}

static void draw_display_confirmation(int seconds, int saving) {
    int x = (ui_width() - 220) / 2;
    int y = (ui_height() - 70) / 2;
    char text[56];
    draw_ui_rectangle(x, y, 220, 70, LIGHT_GREY);
    draw_ui_text(x + 12, y + 8, saving ? "Keep and save this mode?" : "Keep this display mode?");
    sprintf(text, "%dx%d  %s  %s colors", SCREEN_WIDTH, SCREEN_HEIGHT,
            display_aspect(*display_mode), display_color_label(*display_mode));
    draw_ui_text(x + 12, y + 22, text);
    sprintf(text, "Enter Keep   Esc Revert   %ds", seconds);
    draw_ui_text(x + 12, y + 35, text);
    draw_settings_button(x + 12, y + 48, "Keep");
    draw_settings_button(x + 158, y + 48, "Revert");
}

static UiAction display_confirmation_click(int x, int y) {
    int left = (ui_width() - 220) / 2;
    int top = (ui_height() - 70) / 2 + 48;
    if (y < top || y >= top + settings_button_height) return UI_NONE;
    if (x >= left + 12 && x < left + 12 + settings_button_width) return UI_SETTINGS_KEEP;
    if (x >= left + 158 && x < left + 158 + settings_button_width) return UI_SETTINGS_REVERT;
    return UI_NONE;
}

#ifdef __TURBOC__
#pragma codeseg PICVIEW_TEXT
#endif

static float image_fit_zoom();
static void draw_ui_frame(UiMenu menu = UI_MENU_NONE, float zoom = 0.0f, int dither_mode = 0) {
    if (skin_on()) {
        draw_skin_frame(zoom);
        if (menu != UI_MENU_NONE) draw_ui_menu(menu, dither_mode);
        return;
    }
    int w = ui_width();
    int h = ui_height();
    int footer = h - ui_footer_height;
    draw_ui_rectangle(0, 0, w, h, LIGHT_GREY);
    fill_ui_rectangle(0, ui_header_bottom, w, 1, LIGHT_GREY);
    fill_ui_rectangle(0, footer, w, 1, LIGHT_GREY);
    fill_ui_rectangle(ui_title_divider, 0, 1, ui_header_bottom, LIGHT_GREY);
    fill_ui_rectangle(ui_menu_divider, 0, 1, ui_header_bottom, LIGHT_GREY);
    fill_ui_rectangle(w - 15, 0, 1, ui_header_bottom, LIGHT_GREY);

    for (int button = FRAME_FILE; button < FRAME_BUTTON_COUNT; ++button) draw_graphics_button(button);
    char magnification[20];
    magnification[0] = '\0';
    if (zoom > 0) sprintf(magnification, " - %ld%%", (long)(zoom * 100 + 0.5f));
    int title_x = ui_title_divider + 5;
    int suffix_x = title_x + ui_text_width(window_title);
    int last_x = w - 16 - ui_text_width(magnification);
    if (suffix_x > last_x) suffix_x = last_x;
    draw_ui_text(title_x, ui_header_text_y, window_title, suffix_x);
    draw_ui_text(suffix_x, ui_header_text_y, magnification, w - 15);

    if (menu != UI_MENU_NONE) draw_ui_menu(menu, dither_mode);

    int button_y = footer_button_y();
    if (zoom > 0) {
        char size[20];
        sprintf(size, "%dx%d", SCREEN_WIDTH, SCREEN_HEIGHT);
        draw_ui_text(5, button_y + 2, size, graphics_button_bounds(FRAME_ROTATE_LEFT).x - 4);
        const char *aspect = display_aspect(*display_mode);
        draw_ui_text(w - ui_text_width(aspect) - 6, button_y + 2, aspect);
    }
}


// The text pages (settings, image info) are also drawn in graphics modes by skin 2:
// 8x16 letters on a grid of at most 128x48, in the middle of the screen.
static int text_columns() {
    if (display_mode->layout == VGA_TEXT) return SCREEN_WIDTH;
    return SCREEN_WIDTH / 8 < 128 ? SCREEN_WIDTH / 8 : 128;
}
static int text_row_count() {
    if (display_mode->layout == VGA_TEXT) return SCREEN_HEIGHT / 2;
    return SCREEN_HEIGHT / 16 < 48 ? SCREEN_HEIGHT / 16 : 48;
}
static int cell_left() { return (SCREEN_WIDTH - 8 * text_columns()) / 2; }
static int cell_top() { return (SCREEN_HEIGHT - 16 * text_row_count()) / 2; }
// The settings need 80 columns; below 640 pixels skin 1 draws them.
static int settings_in_cells() { return display_mode->layout == VGA_TEXT || (skin_on() && skin_wide()); }
static int cell_mouse_x() {
    if (display_mode->layout == VGA_TEXT) return mouse_x;
    return mouse_x < cell_left() ? -1 : (mouse_x - cell_left()) / 8;
}
static int cell_mouse_y() {
    if (display_mode->layout == VGA_TEXT) return mouse_y / 2;
    return mouse_y < cell_top() ? -1 : (mouse_y - cell_top()) / 16;
}

static void text_print(int x, int y, const char *label, int attr = 7, int limit = 0) {
    if (!limit || limit > text_columns()) limit = text_columns();
    int offset = y * text_columns() + x;
    while (*label && x++ < limit) text_cells[offset++] = (attr << 8) | (unsigned char)*label++;
}

static const int text_title_row = 1;
static const int text_tabs_row = 3;
static const int text_mode_row = 8;

static int text_bottom_row() {
    return text_row_count() - 1;
}

static void text_fill(int x, int y, int width, unsigned char glyph, int attr = 7) {
    int offset = y * text_columns() + x;
    for (int i = 0; i < width; ++i) text_cells[offset + i] = (attr << 8) | glyph;
}

static void text_rule(int y, int left, int right) {
    text_fill(0, y, text_columns(), 196);
    text_fill(0, y, 1, left);
    text_fill(text_columns() - 1, y, 1, right);
}

static void text_frame(int footer_rule = 1) {
    int bottom = text_bottom_row();
    text_rule(0, 218, 191);
    text_rule(bottom, 192, 217);
    for (int row = 1; row < bottom; ++row) {
        text_fill(0, row, 1, 179);
        text_fill(text_columns() - 1, row, 1, 179);
    }
    text_rule(2, 195, 180);
    if (footer_rule) text_rule(bottom - 2, 195, 180);
    text_fill(1, text_title_row, text_columns() - 2, ' ');
    text_fill(1, bottom - 1, text_columns() - 2, ' ');
}

static int text_hit(int x, int left, const char *label) {
    return x >= left && x < left + (int)strlen(label);
}

static int text_close_x() {
    return text_columns() - 5;
}

static const char text_save_label[] = " Save Settings ";
static const char text_test_label[] = " Test ";

static int text_save_x() {
    return text_columns() - sizeof(text_save_label) - 2;
}

static int text_test_x() {
    return text_save_x() - sizeof(text_test_label) - 3;
}

static void draw_text_settings_button(int x, const char *label, int enabled) {
    int y = text_bottom_row() - 2;
    int length = strlen(label);
    int hover = settings_control_hover(x - 1, y - 1, length + 2, 3, enabled);
    text_fill(x - 1, y - 1, 1, 218);
    text_fill(x, y - 1, length, 196);
    text_fill(x + length, y - 1, 1, 191);
    text_fill(x - 1, y, 1, 179);
    text_print(x, y, label, hover ? TEXT_HIGHLIGHT : 7);
    (void)enabled;
    text_fill(x + length, y, 1, 179);
    text_fill(x - 1, y + 1, 1, 192);
    text_fill(x, y + 1, length, 196);
    text_fill(x + length, y + 1, 1, 217);
}

static int text_settings_button_hit(int x, int y, int left, const char *label) {
    int row = text_bottom_row() - 2;
    return y >= row - 1 && y <= row + 1 && x >= left - 1 && x <= left + (int)strlen(label);
}

static const int text_menu_top = 3; // first item, right under the title line

static MenuBounds text_button_bounds(int button) {
    MenuBounds bounds = {1, text_title_row, 6, 1};
    if (button == FRAME_VIEW) bounds.x = 8;
    else if (button == FRAME_CLOSE) {
        bounds.x = text_close_x() + 1;
        bounds.width = 3;
    } else if (button >= FRAME_ROTATE_LEFT) {
        int index = button - FRAME_ROTATE_LEFT;
        bounds.x = footer_button_x(index, text_footer_widths, text_columns(), 1);
        bounds.y = text_bottom_row() - 1;
        bounds.width = text_footer_widths[index];
    }
    return bounds;
}

static int text_button_at(int x, int y) {
    for (int button = FRAME_FILE; button < FRAME_BUTTON_COUNT; ++button) {
        if (button_contains(text_button_bounds(button), x, y)) return button;
    }
    return FRAME_NONE;
}

static void draw_text_button(int button, UiMenu menu) {
    MenuBounds box = text_button_bounds(button);
    int color = 7;
    if (button == hovered_frame_button) color = TEXT_HIGHLIGHT;
    if ((button == FRAME_FILE && menu == UI_MENU_FILE) || (button == FRAME_VIEW && menu == UI_MENU_VIEW)) color = TEXT_HIGHLIGHT;
    const char *label = frame_button_label(button);
    text_fill(box.x, box.y, box.width, ' ', color);
    text_print(box.x + (box.width - (int)strlen(label)) / 2, box.y, label, color);
}

static int text_menu_left(UiMenu menu) {
    return menu == UI_MENU_FILE ? 0 : 7;
}

static int text_menu_row_at(UiMenu menu, int x, int y) {
    int left = text_menu_left(menu);
    int row = y - text_menu_top;
    int count;
    menu_items(menu, &count);
    return x > left && x < left + text_menu_width(menu) - 1 && row >= 0 && row < count ? row : -1;
}

static void draw_text_menu_item(UiMenu menu, int row, const UiItem &item, int dither_mode) {
    int x = text_menu_left(menu);
    int color = row == hovered_menu_row ? TEXT_HIGHLIGHT : 7;
    int y = text_menu_top + row, width = text_menu_width(menu);
    text_fill(x + 1, y, width - 2, ' ', color);
    text_print(x + 2, y, menu_item_label(item, dither_mode), color, x + width - 1);
}

static void draw_text_menu(UiMenu menu, int dither_mode) {
    int count;
    const UiItem *items = menu_items(menu, &count);
    int x = text_menu_left(menu);
    int width = text_menu_width(menu);
    int right = x + width - 1;
    int bottom = text_menu_top + count;
    // The title line is the menu's top border.
    if (x) text_fill(x, text_menu_top - 1, 1, 197);
    text_fill(right, text_menu_top - 1, 1, 194);
    for (int i = 0; i < count; ++i) {
        text_fill(x, text_menu_top + i, 1, 179);
        text_fill(right, text_menu_top + i, 1, 179);
        draw_text_menu_item(menu, i, items[i], dither_mode);
    }
    text_fill(x, bottom, width, 196);
    text_fill(x, bottom, 1, x ? 192 : 195);
    text_fill(right, bottom, 1, 217);
}

static void draw_text_view(float zoom, int paused, UiMenu menu = UI_MENU_NONE, int dither_mode = 0) {
    int rows = SCREEN_HEIGHT / 2;
    for (int y = 0; y < rows; ++y) {
        unsigned long offset = (unsigned long)y * SCREEN_WIDTH * 2;
        for (int x = 0; x < SCREEN_WIDTH; ++x) {
            unsigned top = screen_buffer[offset + x] & 15;
            unsigned bottom = screen_buffer[offset + SCREEN_WIDTH + x] & 15;
            text_cells[y * SCREEN_WIDTH + x] = (bottom << 12) | (top << 8) | 0xDF;
        }
    }
    if (!full_screen_view) {
        text_frame();
        const int dividers[] = {7, 14, SCREEN_WIDTH - 5};
        for (int i = 0; i < 3; ++i) {
            int x = dividers[i];
            text_fill(x, 0, 1, 194);
            text_fill(x, text_title_row, 1, 179);
            text_fill(x, 2, 1, 193);
        }
        for (int button = FRAME_FILE; button < FRAME_BUTTON_COUNT; ++button) draw_text_button(button, menu);
        char suffix[20] = "";
        if (zoom > 0) sprintf(suffix, " - %ld%%", (long)(zoom * 100 + 0.5f));
        int end = 16 + strlen(window_title);
        int limit = text_close_x() - 1 - (int)strlen(suffix);
        if (end > limit) end = limit;
        text_print(16, text_title_row, window_title, 7, end);
        text_print(end, text_title_row, suffix);

        char dimensions[16], aspect[16];
        sprintf(dimensions, "%dx%d", SCREEN_WIDTH, rows);
        text_print(2, rows - 2, dimensions);

        // Each text cell holds two logical image rows.
        int width = SCREEN_WIDTH, height = SCREEN_HEIGHT;
        if (width * 10 == height * 16) {
            strcpy(aspect, "16:10");
        } else {
            int divisor = width, remainder = height;
            while (remainder) {
                int next = divisor % remainder;
                divisor = remainder;
                remainder = next;
            }
            sprintf(aspect, "%d:%d", width / divisor, height / divisor);
        }
        text_print(SCREEN_WIDTH - 2 - strlen(aspect), rows - 2, aspect);
        if (menu != UI_MENU_NONE) draw_text_menu(menu, dither_mode);
    }
    if (paused) text_print(1, rows - 1, "Paused");
}

static UiAction text_view_click(int x, int y, UiMenu *menu) {
    int button = text_button_at(x, y);
    if (y == text_title_row) {
        if (button == FRAME_CLOSE) return UI_EXIT;
        UiMenu selected = UI_MENU_NONE;
        if (button == FRAME_FILE) selected = UI_MENU_FILE;
        if (button == FRAME_VIEW) selected = UI_MENU_VIEW;
        *menu = selected == *menu ? UI_MENU_NONE : selected;
        return UI_NONE;
    }
    if (*menu != UI_MENU_NONE) {
        int row = text_menu_row_at(*menu, x, y);
        int count;
        const UiItem *items = menu_items(*menu, &count);
        *menu = UI_MENU_NONE;
        if (row >= 0) return items[row].action;
        return UI_NONE;
    }
    if (button >= FRAME_ROTATE_LEFT) return footer_items[button - FRAME_ROTATE_LEFT].action;
    return UI_NONE;
}

static const int text_aspect_row = 8;
static const int text_depth_row = 9;
static const int text_resolution_row = 12;

static int text_dither_row() {
    return text_bottom_row() - 6;
}

static int text_list_column_width(int columns) {
    int width = (text_columns() - 4) / columns;
    return width > 16 ? 16 : width;
}

static int text_aspect_x(int aspect) {
    int x = 10;
    for (int i = 0; i < aspect; ++i) x += (int)strlen(settings_aspects[i]) + 3;
    return x;
}

static int text_depth_x(int depth_index) {
    return 10 + depth_index * 6;
}

// A choice in the Aspect or Colors row: the chosen one is shown inverted.
static void draw_text_picker(int x, int y, const char *label, int chosen, int enabled) {
    int width = (int)strlen(label);
    int hover = settings_control_hover(x, y, width, 1, enabled);
    int normal = enabled || display_mode->layout == VGA_TEXT ? 7 : 8;
    text_print(x, y, label, hover || chosen ? TEXT_HIGHLIGHT : normal);
}

static const int text_settings_edges[] = {0, 10, 21, 29, 42};

static void draw_text_settings_header(int active_tab) {
    int close = text_close_x();
    const int title_edges[] = {11, close};
    for (int i = 0; i < 2; ++i) {
        int x = title_edges[i];
        text_fill(x, 0, 1, 194);
        text_fill(x, text_title_row, 1, 179);
        text_fill(x, 2, 1, 193);
    }
    text_print(1, text_title_row, " Settings ");
    int close_hover = active_tab >= 0 && settings_control_hover(close + 1, text_title_row, 3, 1);
    text_print(close + 1, text_title_row, " X ", close_hover ? TEXT_HIGHLIGHT : 7);
    if (display_mode->layout != VGA_TEXT) text_print(13, text_title_row, window_title, 7, close - 1);
    if (active_tab < 0) return;

    int back_edge = text_columns() - 10;
    text_rule(4, 195, 180);
    for (int tab = 0; tab < SETTINGS_TAB_COUNT; ++tab) {
        int left = text_settings_edges[tab];
        int right = text_settings_edges[tab + 1];
        if (left) {
            text_fill(left, 2, 1, left == 11 || left == close ? 197 : 194);
            text_fill(left, text_tabs_row, 1, 179);
            text_fill(left, 4, 1, 193);
        }
        int hover = settings_control_hover(left + 1, text_tabs_row, right - left - 1, 1);
        int color = hover || (tab == active_tab && display_mode->layout == VGA_TEXT) ? TEXT_HIGHLIGHT : 7;
        text_fill(left + 1, text_tabs_row, right - left - 1, ' ', color);
        text_print(left + 2, text_tabs_row, settings_tab_labels[tab], color);
        if (tab == active_tab) text_fill(left + 1, 4, right - left - 1, ' ');
    }
    const int outer_edges[] = {text_settings_edges[SETTINGS_TAB_COUNT], back_edge};
    for (int edge = 0; edge < 2; ++edge) {
        int x = outer_edges[edge];
        text_fill(x, 2, 1, 194);
        text_fill(x, text_tabs_row, 1, 179);
        text_fill(x, 4, 1, 193);
    }
    int active_left = text_settings_edges[active_tab];
    int active_right = text_settings_edges[active_tab + 1];
    text_fill(active_left, 4, 1, active_left ? 217 : 179);
    text_fill(active_right, 4, 1, 192);
    int back_hover = settings_control_hover(back_edge + 1, text_tabs_row, 8, 1);
    text_fill(back_edge + 1, text_tabs_row, 8, ' ', back_hover ? TEXT_HIGHLIGHT : 7);
    text_print(back_edge + 2, text_tabs_row, "\x1B Back", back_hover ? TEXT_HIGHLIGHT : 7);
}

static void draw_text_settings(int selected, int depth, int dither_mode, const char *message, int seconds, int saving) {
    int bottom = text_bottom_row();
    for (int row = 0; row <= bottom; ++row) text_fill(0, row, text_columns(), ' ');
    text_frame(0);
    char line[80];
    int text_tab = settings_tab == SETTINGS_TEXT;
    draw_text_settings_header(seconds > 0 ? -1 : settings_tab);
    if (seconds > 0) {
        int center = (bottom - 5) / 2;
        int left = (text_columns() - 40) / 2;
        text_print(left, center, saving ? "Keep and save this mode?" : "Keep this display mode?");
        if (display_mode->layout == VGA_TEXT)
            sprintf(line, "%dx%d text   Reverting in %d s", SCREEN_WIDTH, SCREEN_HEIGHT / 2, seconds);
        else sprintf(line, "%dx%d  %s colors   Reverting in %d s", SCREEN_WIDTH, SCREEN_HEIGHT,
                     display_color_label(*display_mode), seconds);
        text_print(left, center + 2, line);
        int keep_hover = settings_control_hover(left, center + 4, 14, 1);
        int revert_hover = settings_control_hover(left + 22, center + 4, 14, 1);
        text_print(left, center + 4, "[Keep (Enter)]", keep_hover ? TEXT_HIGHLIGHT : 7);
        text_print(left + 22, center + 4, "[Revert (Esc)]", revert_hover ? TEXT_HIGHLIGHT : 7);
        return;
    }

    if (settings_tab == SETTINGS_GRAPHICS) {
        text_print(2, 6, "Hover Effects");
        for (int option = 0; option < 2; ++option) {
            int hover = settings_control_hover(4, 7 + option, 9, 1);
            sprintf(line, "(%c) %s", setting_hover_effects == option ? 7 : ' ', option ? "On " : "Off");
            text_fill(4, 7 + option, 9, ' ', hover ? TEXT_HIGHLIGHT : 7);
            text_print(4, 7 + option, line, hover ? TEXT_HIGHLIGHT : 7);
        }
        int dither_hover = settings_control_hover(2, 10, 20, 1);
        text_fill(2, 10, 20, ' ', dither_hover ? TEXT_HIGHLIGHT : 7);
        text_print(2, 10, settings_dither_labels[dither_mode], dither_hover ? TEXT_HIGHLIGHT : 7);
        text_print(2, 12, "Skin in graphics modes");
        for (int skin = 0; skin < 2; ++skin) {
            int hover = settings_control_hover(4, 13 + skin, 12, 1);
            sprintf(line, "(%c) Skin %d", ui_skin == skin ? 7 : ' ', skin + 1);
            text_fill(4, 13 + skin, 12, ' ', hover ? TEXT_HIGHLIGHT : 7);
            text_print(4, 13 + skin, line, hover ? TEXT_HIGHLIGHT : 7);
        }
        if (message) text_print(2, bottom - 4, message);
        draw_text_settings_button(text_save_x(), text_save_label, 1);
        return;
    }
    if (settings_tab == SETTINGS_SLIDESHOW) {
        text_print(2, 7, "Time per picture");
        int shorter = slide_seconds > minimum_slide_seconds;
        int longer = slide_seconds < maximum_slide_seconds;
        int shorter_hover = settings_control_hover(2, 9, 3, 1, shorter);
        int longer_hover = settings_control_hover(17, 9, 3, 1, longer);
        text_print(2, 9, shorter ? "[-]" : "   ", shorter_hover ? TEXT_HIGHLIGHT : 7);
        sprintf(line, "%d sec", slide_seconds);
        text_print(8, 9, line);
        text_print(17, 9, longer ? "[+]" : "   ", longer_hover ? TEXT_HIGHLIGHT : 7);
        if (message) text_print(2, bottom - 4, message);
        draw_text_settings_button(text_save_x(), text_save_label, 1);
        return;
    }

    int in_text = display_mode->layout == VGA_TEXT;
    if (in_text) sprintf(line, "Current %dx%d text", SCREEN_WIDTH, SCREEN_HEIGHT / 2);
    else sprintf(line, "Current %dx%d  %s  %s colors", SCREEN_WIDTH, SCREEN_HEIGHT,
                 display_aspect(*display_mode), display_color_label(*display_mode));
    text_print(2, 6, line);
    if (detected_vbe_version) {
        sprintf(line, "VBE %u.%x  %.47s", detected_vbe_version >> 8, detected_vbe_version & 255, detected_oem);
        text_print(in_text ? 26 : 40, 6, line, 7, text_columns() - 2);
    }
    int list[settings_list_max];
    int dither_row = text_dither_row();
    // Two UI colours only: '*' marks the active mode, '-' an unavailable one.
    if (text_tab) {
        int count = settings_text_list(list);
        for (int i = 0; i < count; ++i) {
            const DisplayMode &entry = display_modes[list[i]];
            int available = display_mode_available(list[i]);
            sprintf(line, "%c %dx%d", &entry == display_mode ? '*' : (available || !in_text ? ' ' : '-'),
                    entry.width, entry.height / 2);
            int y = text_mode_row + i;
            int hover = settings_control_hover(2, y, 15, 1, available);
            int attr = hover || selected == list[i] ? TEXT_HIGHLIGHT : (available || in_text ? 7 : 8);
            text_fill(2, y, 15, ' ', attr);
            text_print(3, y, line, attr);
        }
    } else {
        const DisplayMode &chosen = display_modes[selected];
        int aspect = aspect_group(chosen);
        text_print(2, text_aspect_row, "Aspect");
        for (int a = 0; a < 3; ++a) {
            int enabled = settings_mode_for_aspect(selected, a, depth) != selected || a == aspect;
            sprintf(line, "%c%s ", enabled || !in_text ? ' ' : '-', settings_aspects[a]);
            draw_text_picker(text_aspect_x(a), text_aspect_row, line, a == aspect, enabled);
        }
        text_print(2, text_depth_row, "Colors");
        int shown_depth = display_depth(chosen);
        for (int d = 0; d < settings_depth_count; ++d) {
            int enabled = depth_available(selected, settings_depths[d]);
            sprintf(line, "%c%-3s ", enabled || !in_text ? ' ' : '-', settings_depth_labels[d]);
            draw_text_picker(text_depth_x(d), text_depth_row, line, settings_depths[d] == shown_depth, enabled);
        }
        text_print(2, text_resolution_row - 1, "Resolution");
        int count = settings_resolution_list(aspect, list);
        int columns = settings_list_columns(count);
        int width = text_list_column_width(columns);
        for (int i = 0; i < count && text_resolution_row + i / columns < dither_row - 1; ++i) {
            const DisplayMode &entry = display_modes[list[i]];
            int available = resolution_available(list[i]);
            sprintf(line, "%c %dx%d", same_picture(entry, *display_mode) ? '*' : (available || !in_text ? ' ' : '-'),
                    entry.width, entry.image_height);
            int x = 2 + (i % columns) * width;
            int y = text_resolution_row + i / columns;
            int hover = settings_control_hover(x, y, width - 1, 1, available);
            int attr = hover || same_picture(entry, chosen) ? TEXT_HIGHLIGHT : (available || in_text ? 7 : 8);
            text_fill(x, y, width - 1, ' ', attr);
            text_print(x + 1, y, line, attr);
        }
    }
    int available = display_mode_available(selected);
    const char *dither[] = {"Off", "Ordered", "Diffusion"};
    int dither_hover = settings_control_hover(2, dither_row, 18, 1);
    sprintf(line, " Dither %s ", dither[dither_mode]);
    text_fill(2, dither_row, 18, ' ', dither_hover ? TEXT_HIGHLIGHT : 7);
    text_print(2, dither_row, line, dither_hover ? TEXT_HIGHLIGHT : 7);
    if (!text_tab) {
        const DisplayMode &chosen = display_modes[selected];
        sprintf(line, "Video output %dx%d, %s colors", chosen.width, chosen.height, display_color_label(chosen));
        text_print(24, dither_row, line, 7, text_columns() - 2);
    }
    if (scanline_option_offered(selected)) {
        sprintf(line, "[%c] %s", scanline_palette ? 'x' : ' ', scanline_label);
        int hover = settings_control_hover(2, dither_row + 1, (int)strlen(line) + 2, 1);
        text_fill(2, dither_row + 1, (int)strlen(line) + 2, ' ', hover ? TEXT_HIGHLIGHT : 7);
        text_print(3, dither_row + 1, line, hover ? TEXT_HIGHLIGHT : 7);
    }
    if (!available) message = "Unavailable on this BIOS.";
    if (message) text_print(2, bottom - 4, message);
    draw_text_settings_button(text_test_x(), text_test_label, available);
    draw_text_settings_button(text_save_x(), text_save_label, available);
}

static UiAction text_settings_click(int x, int y, int *selected, int *depth, int confirming) {
    int bottom = text_bottom_row();
    if (confirming) {
        int left = (text_columns() - 40) / 2;
        if (y == (bottom - 5) / 2 + 4) {
            if (text_hit(x, left, " Keep (Enter) ")) return UI_SETTINGS_KEEP;
            if (text_hit(x, left + 22, " Revert (Esc) ")) return UI_SETTINGS_REVERT;
        }
        return UI_NONE;
    }
    int text_tab = settings_tab == SETTINGS_TEXT;
    if (y == text_title_row && text_hit(x, text_close_x() + 1, " X ")) return UI_SETTINGS_BACK;
    if (y == text_tabs_row) {
        if (x > text_columns() - 10 && x < text_columns() - 1) return UI_SETTINGS_BACK;
        for (int tab = 0; tab < SETTINGS_TAB_COUNT; ++tab) {
            if (x > text_settings_edges[tab] && x < text_settings_edges[tab + 1]) {
                return settings_tab_actions[tab];
            }
        }
    }
    if (settings_tab == SETTINGS_GRAPHICS) {
        if (text_settings_button_hit(x, y, text_save_x(), text_save_label)) return UI_SETTINGS_SAVE;
        if (x >= 4 && x < 13 && y == 7) return UI_HOVER_OFF;
        if (x >= 4 && x < 13 && y == 8) return UI_HOVER_ON;
        if (x >= 2 && x < 22 && y == 10) return UI_DITHER;
        if (x >= 4 && x < 16 && y == 13) return UI_SKIN_1;
        if (x >= 4 && x < 16 && y == 14) return UI_SKIN_2;
        return UI_NONE;
    }
    if (settings_tab == SETTINGS_SLIDESHOW) {
        if (text_settings_button_hit(x, y, text_save_x(), text_save_label)) return UI_SETTINGS_SAVE;
        if (y == 9 && text_hit(x, 2, " - ")) return UI_SLIDE_SHORTER;
        if (y == 9 && text_hit(x, 17, " + ")) return UI_SLIDE_LONGER;
        return UI_NONE;
    }
    if (text_settings_button_hit(x, y, text_test_x(), text_test_label)) return UI_SETTINGS_TEST;
    if (text_settings_button_hit(x, y, text_save_x(), text_save_label)) return UI_SETTINGS_SAVE;
    int dither_row = text_dither_row();
    if (y == dither_row && x >= 2 && x < 20) return UI_DITHER;
    if (scanline_option_offered(*selected) && y == dither_row + 1 && x >= 2 &&
        x < 2 + (int)sizeof(scanline_label) - 1 + 6) return UI_SCANLINE_PALETTE;
    int list[settings_list_max];
    if (text_tab) {
        int count = settings_text_list(list);
        int row = y - text_mode_row;
        if (x >= 2 && x < 17 && row >= 0 && row < count) *selected = list[row];
        return UI_NONE;
    }
    if (y == text_aspect_row) {
        for (int a = 0; a < 3; ++a) {
            if (x >= text_aspect_x(a) && x < text_aspect_x(a) + (int)strlen(settings_aspects[a]) + 2)
                settings_choose_aspect(selected, *depth, a);
        }
        return UI_NONE;
    }
    if (y == text_depth_row) {
        for (int d = 0; d < settings_depth_count; ++d) {
            if (x >= text_depth_x(d) && x < text_depth_x(d) + 5) settings_choose_depth(selected, depth, settings_depths[d]);
        }
        return UI_NONE;
    }
    int count = settings_resolution_list(aspect_group(display_modes[*selected]), list);
    int columns = settings_list_columns(count);
    int width = text_list_column_width(columns);
    int row = y - text_resolution_row;
    int column = (x - 2) / width;
    int item = row * columns + column;
    if (x >= 2 && row >= 0 && y < dither_row - 1 && column < columns && (x - 2) % width < width - 1 && item < count)
        *selected = mode_with_depth(list[item], *depth);
    return UI_NONE;
}

// Draw a part of the text page in a graphics mode. The place must be black already.
static void draw_cells(int first_column, int first_row, int columns, int rows) {
    static const unsigned char colors[] = {
        BLACK, ACCENT, BLACK, BLACK, BLACK, BLACK, BLACK, LIGHT_GREY,
        DARK_GREY, BLACK, BLACK, BLACK, BLACK, BLACK, BLACK, WHITE
    };
    int end = first_column + columns;
    for (int row = first_row; row < first_row + rows; ++row) {
        int y = cell_top() + 16 * row;
        int offset = row * text_columns();
        for (int column = first_column; column < end; ) {
            unsigned short cell = text_cells[offset + column];
            int length = 1;
            while (column + length < end && text_cells[offset + column + length] == cell) ++length;
            int x = cell_left() + 8 * column;
            int background = cell >> 12, color = colors[(cell >> 8) & 15];
            unsigned char letter = (unsigned char)cell;
            if (background) fill_rectangle(x, y, 8 * length, 16, colors[background]);
            if (letter == 196) draw_hline(x, y + 7, 8 * length, color);
            else if (letter != ' ' && letter) {
                for (int i = 0; i < length; ++i) draw_skin_char(x + 8 * i, y, letter, color);
            }
            column += length;
        }
    }
}

static void present_text_view(int full_redraw, int settings = 0) {
    if (full_redraw) {
        (void)settings; // The text UI only uses black and light grey.
        unsigned bytes = SCREEN_WIDTH * SCREEN_HEIGHT;
        copy_to_vram(text_cells, bytes, 0xB8000UL);
    } else if (text_cursor_cell >= 0) {
        unsigned long address = 0xB8000UL + 2UL * text_cursor_cell;
        copy_to_vram(text_cells + text_cursor_cell, 2, address);
    }
    text_cursor_cell = -1;
    if (pointer_visible && mouse_x >= 0 && mouse_x < SCREEN_WIDTH && mouse_y >= 0 && mouse_y < SCREEN_HEIGHT) {
        text_cursor_cell = (mouse_y / 2) * SCREEN_WIDTH + mouse_x;
        text_cursor_saved = text_cells[text_cursor_cell];
        unsigned short attr = text_cells[text_cursor_cell] & 0xF000;
        unsigned short arrow = attr | (attr == 0x7000 || attr == 0xF000 ? 0 : 0x0F00) | text_cursor_char;
        copy_to_vram(&arrow, 2, 0xB8000UL + 2UL * text_cursor_cell);
    }
}

// --- Live cursor: the arrow keeps moving while a picture is loaded or drawn ---
// It is drawn straight on the visible screen, apart from the picture being made.
enum LiveOwner { LIVE_NONE, LIVE_MAIN, LIVE_OWN }; // who drew the arrow now on screen
static int live_active = 0, live_owner = LIVE_NONE, live_moved = 0;
static int live_x = -1, live_y = -1;
static void live_hide();
static void live_poll();

static const char loading_text[] = "Loading...";
static int image_view_left();
static int image_view_top();

static MenuBounds loading_notice_bounds() {
    MenuBounds bounds = {4, full_screen_view ? 3 : ui_header_bottom + 3,
                         ui_text_width(loading_text) + 8, 13};
    if (skin_on()) {
        bounds.x = image_view_left() + 3;
        bounds.y = image_view_top() + 3;
        bounds.width = 8 * (sizeof(loading_text) - 1) + 8;
        bounds.height = 18;
    }
    return bounds;
}

static void show_loading_notice(int first_frame = 0) {
    scanline_stop();
    live_hide();
    if (display_mode->layout == VGA_TEXT) {
        int row = full_screen_view ? 0 : 3;
        text_print(2, row, loading_text);
        if (first_frame) {
            present_text_view(1);
            if (live_active && text_cursor_cell >= 0) {
                live_owner = LIVE_MAIN;
                live_x = mouse_x; live_y = mouse_y;
            }
        } else {
            int cell = row * SCREEN_WIDTH + 2;
            copy_to_vram(text_cells + cell, 2 * (sizeof(loading_text) - 1), 0xB8000UL + 2UL * cell);
        }
        return;
    }

    MenuBounds bounds = loading_notice_bounds();
    int x = bounds.x, y = bounds.y, width = bounds.width, height = bounds.height;
    int driver_cursor = pointer_visible && uses_driver_cursor(display_mode);
    if (driver_cursor) hide_mouse();
    fill_ui_rectangle(x, y, width, height, BLACK);
    if (skin_on()) draw_skin_text(x + 4, y + 1, loading_text, LIGHT_GREY);
    else draw_ui_text(x + 4, y + 1, loading_text);
    int scale = ui_scale();
    if (is_banked_mode()) {
        filter_banked_stretch(x * scale, y * scale, width * scale, height * scale);
    } else if (first_frame) {
        update_screen();
    } else {
        // Update the visible page without replacing the previous picture.
        blit_screen_rows(y * scale, (y + height) * scale, mode_x_visible_page,
                         (x * scale) & ~7, ((x + width) * scale + 7) & ~7);
    }
    if (driver_cursor) show_mouse();
}

static MenuBounds banked_loading_notice;

static MenuBounds loading_pixel_bounds() {
    MenuBounds bounds = loading_notice_bounds();
    int scale = ui_scale();
    bounds.x *= scale;
    bounds.y *= scale;
    bounds.width *= scale;
    bounds.height *= scale;
    return bounds;
}

static void begin_dithered_redraw(float zoom, int dither_mode, int paused) {
    if (display_mode->layout == VGA_TEXT) {
        draw_text_view(zoom, paused, UI_MENU_NONE, dither_mode);
        show_loading_notice(1);
        return;
    }

    show_loading_notice(1);
    MenuBounds bounds = loading_notice_bounds();
    if (!is_banked_mode()) {
        // The notice is already visible. Remove it from the work buffer.
        fill_ui_rectangle(bounds.x, bounds.y, bounds.width, bounds.height, BLACK);
        return;
    }

    // Banked modes draw directly to VRAM. Hold only the pixels behind the
    // notice in the staging buffer, which banked modes never use for planes.
    bounds = loading_pixel_bounds();
    if ((unsigned long)bounds.width * banked_bytes_per_pixel() * bounds.height > sizeof(plane_buffer)) return;
    banked_loading_notice = bounds;
    clear_screen(plane_buffer, bounds.width * banked_bytes_per_pixel(), bounds.height);
}

static void write_banked_image_row(int x, int y, ScreenBuffer source, int width) {
    // Drawing on the visible page: lift the arrow off the row being replaced.
    if (live_owner && y >= live_y && y < live_y + 12 && vbe_frame_base == vbe_visible_base) live_hide();
    const MenuBounds &bounds = banked_loading_notice;
    int left = x > bounds.x ? x : bounds.x;
    int right = x + width < bounds.x + bounds.width ? x + width : bounds.x + bounds.width;
    int row = y - bounds.y;
    if (row < 0 || row >= bounds.height || left >= right) {
        write_banked_row(x, y, source, width);
        return;
    }

    int bytes = banked_bytes_per_pixel();
    if (left > x) write_banked_row(x, y, source, left - x);
    int offset = (row * bounds.width + left - bounds.x) * bytes;
    copy_screen((ScreenBuffer)plane_buffer + offset, source + (left - x) * bytes,
                (right - left) * bytes, 1);
    if (right < x + width) {
        write_banked_row(right, y, source + (right - x) * bytes, x + width - right);
    }
}

static void finish_dithered_redraw() {
    MenuBounds &bounds = banked_loading_notice;
    int stride = bounds.width * banked_bytes_per_pixel();
    for (int row = 0; row < bounds.height; ++row) {
        write_banked_row(bounds.x, bounds.y + row, plane_buffer + row * stride, bounds.width);
    }
    bounds.height = 0;
}

static int redraw_notice_pending;
static unsigned long redraw_started;

static void poll_redraw_notice() {
    live_poll();
    if (!redraw_notice_pending || elapsed_viewer_ticks(redraw_started) < 3) return;
    redraw_notice_pending = 0;
    live_hide(); // before the pixels under the notice are saved

    if (is_banked_mode()) {
        if (vbe_frame_base != vbe_visible_base) {
            unsigned long rendering_base = vbe_frame_base;
            vbe_frame_base = vbe_visible_base;
            show_loading_notice();
            vbe_frame_base = rendering_base;
            return;
        }
        MenuBounds bounds = loading_pixel_bounds();
        int bytes = banked_bytes_per_pixel();
        int stride = bounds.width * bytes;
        if ((unsigned long)stride * bounds.height > sizeof(plane_buffer)) return;
        for (int row = 0; row < bounds.height; ++row) {
            unsigned long offset = (unsigned long)banked_output_row(bounds.y + row) *
                                   vbe_display.pitch + bounds.x * bytes;
            banked_transfer(offset, plane_buffer + row * stride, stride, 1);
        }
        banked_loading_notice = bounds;
        show_loading_notice();
    } else if (display_mode->layout == VGA_TEXT) {
        show_loading_notice();
    } else {
        MenuBounds bounds = loading_pixel_bounds();
        int stride = framebuffer_stride();
        int left = bounds.x & ~7;
        int right = (bounds.x + bounds.width + 7) & ~7;
        if (uses_packed_framebuffer()) { left /= 2; right /= 2; }
        int count = right - left;
        // The small partial blit uses the front of plane_buffer for conversion.
        ScreenBuffer saved = (ScreenBuffer)plane_buffer + sizeof(plane_buffer) / 2;
        ScreenBuffer row = screen_buffer + (unsigned long)bounds.y * stride + left;
        for (int y = 0; y < bounds.height; ++y) {
            copy_screen(saved + y * count, row + (unsigned long)y * stride, count, 1);
        }
        show_loading_notice();
        for (int line = 0; line < bounds.height; ++line) {
            copy_screen(row + (unsigned long)line * stride, saved + line * count, count, 1);
        }
    }
}

// Classic 12x8 DOS Arrow Sprite!
// 0 = Transparent, 1 = Black Outline, 2 = Light Grey Fill
const unsigned char mouse_sprite[12][8] = {
    {1, 1, 0, 0, 0, 0, 0, 0},
    {1, 2, 1, 0, 0, 0, 0, 0},
    {1, 2, 2, 1, 0, 0, 0, 0},
    {1, 2, 2, 2, 1, 0, 0, 0},
    {1, 2, 2, 2, 2, 1, 0, 0},
    {1, 2, 2, 2, 2, 2, 1, 0},
    {1, 2, 2, 2, 2, 2, 2, 1},
    {1, 2, 2, 1, 1, 1, 1, 0},
    {1, 2, 1, 0, 0, 0, 0, 0},
    {1, 1, 0, 0, 0, 0, 0, 0},
    {0, 0, 0, 0, 0, 0, 0, 0},
    {0, 0, 0, 0, 0, 0, 0, 0}
};

static unsigned char packed_cursor_background[12][8];

static void save_packed_cursor(int x, int y) {
    for (int row = 0; row < 12 && y + row < SCREEN_HEIGHT; ++row) {
        for (int col = 0; col < 8 && x + col < SCREEN_WIDTH; ++col) {
            if (x + col >= 0 && y + row >= 0) {
                packed_cursor_background[row][col] = read_packed_pixel(x + col, y + row);
            }
        }
    }
}

static void restore_packed_cursor(int x, int y) {
    if (x < 0 || y < 0) return;
    for (int row = 0; row < 12; ++row) {
        for (int col = 0; col < 8; ++col) {
            if (mouse_sprite[row][col] && x + col < SCREEN_WIDTH && y + row < SCREEN_HEIGHT) {
                put_pixel(x + col, y + row, packed_cursor_background[row][col]);
            }
        }
    }
}


static void transfer_banked_cursor(int x, int y, int read) {
    if (x < 0 || x >= SCREEN_WIDTH || y < 0 || y >= SCREEN_HEIGHT) return;
    static unsigned char saved[24 * 16];
    int height = SCREEN_HEIGHT - y;
    if (height > 12) height = 12;
    int width = SCREEN_WIDTH - x;
    if (width > 8) width = 8;
    transfer_banked_rectangle(x, y, width, height, saved, read);
}

void draw_software_mouse(int mx, int my) {
    for(int row = 0; row < 12; row++) {
        for(int col = 0; col < 8; col++) {
            unsigned char pixel = mouse_sprite[row][col];
            
            if (pixel == 1) {
                put_pixel(mx + col, my + row, BLACK);
            } else if (pixel == 2) {
                put_pixel(mx + col, my + row, WHITE);
            }
        }
    }
}

#ifdef __TURBOC__
#pragma codeseg PVSET_TEXT
#endif
// One pixel of the visible VGA page; row is a physical scanline of the mode.
static unsigned long visible_address(int x, int row) {
    if (display_mode->layout == VGA_CHAINED_256) return 0xA0000UL + (unsigned long)row * SCREEN_WIDTH + x;
    if (display_mode->layout == VGA_PLANAR_16) return 0xA0000UL + (unsigned long)row * (SCREEN_WIDTH / 8) + x / 8;
    return 0xA0000UL + mode_x_visible_page + (unsigned long)row * (SCREEN_WIDTH / 4) + x / 4;
}

static unsigned char read_visible_pixel(int x, int row) {
    unsigned long address = visible_address(x, row);
    unsigned char value = 0;
    if (display_mode->layout == VGA_PLANAR_16) {
        unsigned char color = 0, bits;
        for (int plane = 0; plane < 4; ++plane) {
            outportw(0x3CE, 0x04 | (plane << 8));
            read_real_memory(&bits, 1, address);
            if (bits & (0x80 >> (x & 7))) color |= 1 << plane;
        }
        return color;
    }
    if (display_mode->layout != VGA_CHAINED_256) outportw(0x3CE, 0x04 | ((x & 3) << 8));
    read_real_memory(&value, 1, address);
    return value;
}

static void write_visible_pixel(int x, int row, unsigned char color) {
    unsigned long address = visible_address(x, row);
    if (display_mode->layout == VGA_PLANAR_16) {
        unsigned char latch;
        outportw(0x3CE, 0x0005);                          // write mode 0
        outportw(0x3CE, 0x0F01);                          // set/reset gives the colour
        outportw(0x3CE, (unsigned)color << 8);
        outportw(0x3CE, 0x08 | ((0x80 >> (x & 7)) << 8)); // this pixel only
        outportw(0x3C4, 0x0F02);
        read_real_memory(&latch, 1, address);
        copy_to_vram(&latch, 1, address);
        outportw(0x3CE, 0x0001);
        outportw(0x3CE, 0xFF08);
        return;
    }
    if (display_mode->layout != VGA_CHAINED_256) outportw(0x3C4, 0x02 | ((1 << (x & 3)) << 8));
    copy_to_vram(&color, 1, address);
}

static int first_visible_row(int y) {
    return (int)(((long)y * display_mode->height + SCREEN_HEIGHT - 1) / SCREEN_HEIGHT);
}

static unsigned char live_saved[32][8];

// Paint or remove the arrow at (live_x, live_y) on the visible VGA page.
static void blit_live_cursor(int show) {
    int line = 0;
    for (int row = 0; row < 12 && live_y + row < SCREEN_HEIGHT; ++row) {
        int y = live_y + row;
        for (int output = first_visible_row(y); output < first_visible_row(y + 1) && line < 32; ++output, ++line) {
            for (int col = 0; col < 8 && live_x + col < SCREEN_WIDTH; ++col) {
                unsigned char shape = mouse_sprite[row][col];
                if (!shape) continue;
                int x = live_x + col;
                unsigned char color;
                if (show) {
                    live_saved[line][col] = read_visible_pixel(x, output);
                    color = shape == 1 ? BLACK : WHITE;
                } else if (live_owner == LIVE_OWN) {
                    color = live_saved[line][col];
                } else if (background_buffer) {
                    color = background_buffer[(unsigned long)y * SCREEN_WIDTH + x];
                } else {
                    color = packed_cursor_background[row][col];
                }
                write_visible_pixel(x, output, color);
            }
        }
    }
}

static void live_hide() {
    if (!live_active || !live_owner) return;
    if (display_mode->layout == VGA_TEXT) {
        if (text_cursor_cell >= 0) copy_to_vram(&text_cursor_saved, 2, 0xB8000UL + 2UL * text_cursor_cell);
        text_cursor_cell = -1;
    } else if (is_banked_mode()) {
        unsigned long rendering_base = vbe_frame_base;
        vbe_frame_base = vbe_visible_base;
        transfer_banked_cursor(live_x, live_y, 0);
        vbe_frame_base = rendering_base;
    } else {
        blit_live_cursor(0);
    }
    live_owner = LIVE_NONE;
}

static void live_show() {
    if (display_mode->layout == VGA_TEXT) {
        text_cursor_cell = (live_y / 2) * SCREEN_WIDTH + live_x;
        unsigned long address = 0xB8000UL + 2UL * text_cursor_cell;
        read_real_memory(&text_cursor_saved, 2, address);
        unsigned short attr = text_cursor_saved & 0xF000;
        unsigned short arrow = attr | (attr == 0x7000 || attr == 0xF000 ? 0 : 0x0F00) | text_cursor_char;
        copy_to_vram(&arrow, 2, address);
    } else if (is_banked_mode()) {
        unsigned long rendering_base = vbe_frame_base;
        vbe_frame_base = vbe_visible_base;
        transfer_banked_cursor(live_x, live_y, 1);
        draw_software_mouse(live_x, live_y);
        vbe_frame_base = rendering_base;
    } else {
        blit_live_cursor(1);
    }
    live_owner = LIVE_OWN;
}

// Follow the mouse. Called for every row while a picture is loaded or drawn.
static void live_poll() {
    if (!live_active || !pointer_visible || !mouse_installed) return;
    int x, y, click;
    get_mouse_status(&x, &y, &click);
    if (x < 0 || y < 0 || x >= SCREEN_WIDTH || y >= SCREEN_HEIGHT) return;
    if (live_owner && x == live_x && y == live_y) return;
    live_hide();
    live_x = x;
    live_y = y;
    live_moved = 1;
    live_show();
}

// (x, y) is the arrow the main loop left on screen; x < 0 if there is none.
static void live_begin(int x, int y) {
    if (live_active || !uses_software_cursor()) return;
    live_active = 1;
    live_moved = 0;
    live_owner = x >= 0 ? LIVE_MAIN : LIVE_NONE;
    live_x = x;
    live_y = y;
}

// The main loop shows the finished frame, with the arrow where the mouse is now.
static void live_end() {
    if (!live_active) return;
    if (is_banked_mode() && vbe_frame_base == vbe_visible_base) live_hide();
    live_owner = LIVE_NONE; // elsewhere the whole screen is replaced
    live_active = 0;
    if (live_moved) {
        mouse_x = live_x;
        mouse_y = live_y;
    }
}
#ifdef __TURBOC__
#pragma codeseg PICVIEW_TEXT
#endif

static int redraw_menu_overlay(UiMenu previous, UiMenu next, int dither_mode,
                               int previous_mouse_x, int previous_mouse_y) {
    if ((!uses_packed_framebuffer() && !is_banked_mode()) ||
        (previous != UI_MENU_NONE && !menu_underlay)) return 0;

    if (is_banked_mode()) {
        transfer_banked_cursor(previous_mouse_x, previous_mouse_y, 0);
        if (menu_underlay) {
            copy_menu_underlay(1);
            release_menu_underlay();
        }
        if (skin_on()) {
            relight_skin_menus(next);
            filter_banked_stretch(0, 0, skin_wide() ? 116 : 96, header_bottom() + 1);
        }
        if (next != UI_MENU_NONE) {
            if (!save_menu_underlay(next)) return 0;
            draw_ui_menu(next, dither_mode);
            const MenuBounds &bounds = saved_menu_bounds;
            filter_banked_stretch(bounds.x, bounds.y, bounds.width, bounds.height);
        }
        transfer_banked_cursor(mouse_x, mouse_y, 1);
        draw_software_mouse(mouse_x, mouse_y);
        return 1;
    }

    int software_cursor = uses_software_cursor();
    int moved = mouse_x != previous_mouse_x || mouse_y != previous_mouse_y;
    if (software_cursor) restore_packed_cursor(previous_mouse_x, previous_mouse_y);

    MenuBounds dirty = menu_bounds(previous != UI_MENU_NONE ? previous : next);
    if (menu_underlay) {
        copy_menu_underlay(1);
        release_menu_underlay();
    }
    if (next != UI_MENU_NONE) {
        if (!save_menu_underlay(next)) return 0;
        int right = dirty.x + dirty.width;
        int bottom = dirty.y + dirty.height;
        if (saved_menu_bounds.x < dirty.x) dirty.x = saved_menu_bounds.x;
        if (saved_menu_bounds.x + saved_menu_bounds.width > right) {
            right = saved_menu_bounds.x + saved_menu_bounds.width;
        }
        if (saved_menu_bounds.y + saved_menu_bounds.height > bottom) {
            bottom = saved_menu_bounds.y + saved_menu_bounds.height;
        }
        dirty.width = right - dirty.x;
        dirty.height = bottom - dirty.y;
        draw_ui_menu(next, dither_mode);
    }
    if (skin_on()) {
        relight_skin_menus(next);
        dirty.width += dirty.x;
        dirty.height += dirty.y;
        dirty.x = dirty.y = 0;
        if (dirty.width < 120) dirty.width = 120;
    }

    if (software_cursor) {
        save_packed_cursor(mouse_x, mouse_y);
        draw_software_mouse(mouse_x, mouse_y);
    } else {
        hide_mouse();
    }
    blit_screen_rows(dirty.y, dirty.y + dirty.height, 0, dirty.x & ~7,
                     (dirty.x + dirty.width + 7) & ~7);
    if (software_cursor && moved) update_cursor_rows(previous_mouse_x, previous_mouse_y, mouse_x, mouse_y);
    if (!software_cursor) show_mouse();
    return 1;
}


const int bayer[4][4] = {
    { 0,  8,  2, 10}, {12,  4, 14,  6},
    { 3, 11,  1,  9}, {15,  7, 13,  5}
};

long global_img_width = 0;
long global_img_height = 0;
static int image_rotation = 0;

static long original_image_width() {
    return image_rotation & 1 ? global_img_height : global_img_width;
}

static long original_image_height() {
    return image_rotation & 1 ? global_img_width : global_img_height;
}

static int is_compressed_image_extension(const char *extension) {
    return !stricmp(extension, ".jpg") || !stricmp(extension, ".jpeg") ||
           !stricmp(extension, ".jpe") || !stricmp(extension, ".png");
}

#ifdef __TURBOC__
static char decoder_path[128];
static const char *image_load_error;

static void locate_image_decoder(const char *program) {
    if (!_fullpath(decoder_path, program, sizeof(decoder_path))) {
        decoder_path[0] = '\0';
        return;
    }
    char *name = strrchr(decoder_path, '\\');
    if (name && name - decoder_path + sizeof("\\PICDEC.EXE") <= sizeof(decoder_path)) {
        strcpy(name + 1, "PICDEC.EXE");
    } else {
        decoder_path[0] = '\0';
    }
}

static int create_decode_file(char *path, const char *directory) {
    if (!directory || !*directory || strlen(directory) > 95) return -1;
    strcpy(path, directory);
    char last = path[strlen(path) - 1];
    if (last != '\\' && last != '/') strcat(path, "\\");
    return creattemp(path, 0);
}

static int decode_to_bitmap(const char *source, char *path) {
    char *decoder = decoder_path;
    if (!*decoder || access(decoder, 0) != 0) decoder = searchpath("PICDEC.EXE");
    if (!decoder) {
        image_load_error = "PICDEC.EXE is needed to open JPEG and PNG files.";
        return 0;
    }

    int handle = create_decode_file(path, getenv("TEMP"));
    if (handle < 0) handle = create_decode_file(path, getenv("TMP"));
    if (handle < 0) handle = create_decode_file(path, ".");
    if (handle < 0) {
        path[0] = '\0';
        image_load_error = "Cannot create a temporary image. Check the DOS TEMP folder.";
        return 0;
    }

    FILE *request = fdopen(handle, "wb");
    int ready = 0;
    if (request) {
        ready = fputs(source, request) >= 0;
        if (fclose(request)) ready = 0;
    } else {
        close(handle);
    }

    // The full source path goes in the request so it does not fill the DOS command tail.
    char argument[131];
    sprintf(argument, "\"%s\"", path);
    if (ready && spawnl(P_WAIT, decoder, decoder, argument, (char *)NULL) == 0) return 1;

    image_load_error = "Cannot decode this JPEG or PNG. Check the image, DOS memory, and disk space.";
    return 0;
}

struct BmpImage {
    FILE *file;
    unsigned char *row;
    RGBColor palette[256];
    unsigned long offset, stride;
    unsigned bytes, palette_size;
    int top_down, cached_y;
    char temporary_path[128];
};

static BmpImage bmp;
static const unsigned char *image_row_pixels;
static int image_pixel_step;
static unsigned char *rotation_strip;
static int rotation_strip_first = -1;
static int rotation_strip_columns;

static void release_rotation_strip() {
    free(rotation_strip);
    rotation_strip = NULL;
    rotation_strip_first = -1;
}

static int prepare_rotation_strip() {
    if (rotation_strip) return 1;
    unsigned column_bytes = (unsigned)original_image_height() * bmp.bytes;
    int columns = (int)(49152U / column_bytes);
    if (columns > original_image_width()) columns = (int)original_image_width();
    for (; columns; columns /= 2) {
        rotation_strip = (unsigned char *)malloc(columns * column_bytes);
        if (rotation_strip) {
            rotation_strip_columns = columns;
            return 1;
        }
    }
    return 0;
}


static unsigned read_le16(const unsigned char *bytes) {
    return bytes[0] | ((unsigned)bytes[1] << 8);
}

static unsigned long read_le32(const unsigned char *bytes) {
    return read_le16(bytes) | ((unsigned long)read_le16(bytes + 2) << 16);
}

static void dispose_bmp(BmpImage &image) {
    if (image.file) fclose(image.file);
    free(image.row);
    if (*image.temporary_path) remove(image.temporary_path);
    image.temporary_path[0] = '\0';
}

static void close_bmp() {
    dispose_bmp(bmp);
    bmp.file = NULL;
    bmp.row = NULL;
    bmp.cached_y = -1;
    global_img_width = global_img_height = 0;
}

static int read_source_row(int y) {
    long height = original_image_height();
    if (y < 0 || y >= height) return 0;
    if (y == bmp.cached_y) return 1;
    unsigned long file_y = bmp.top_down ? y : height - 1 - y;
    bmp.cached_y = -1;
    if (fseek(bmp.file, bmp.offset + file_y * bmp.stride, SEEK_SET)) return 0;
    unsigned bytes_read = fread(bmp.row, 1, (unsigned)bmp.stride, bmp.file);
    if (bytes_read != bmp.stride) {
        if (!bytes_read || ferror(bmp.file) || file_y != height - 1) return 0;
        // Some BMPs end during the final stored row. Fill the missing bytes with zero.
        memset(bmp.row + bytes_read, 0, (unsigned)bmp.stride - bytes_read);
    }
    bmp.cached_y = y;
    return 1;
}

static int read_bmp_row(int y) {
    if (y < 0 || y >= global_img_height) return 0;
    image_pixel_step = bmp.bytes;
    if (!(image_rotation & 1)) {
        if (!read_source_row(image_rotation == 2 ? (int)global_img_height - 1 - y : y)) return 0;
        image_row_pixels = bmp.row;
        if (image_rotation == 2) {
            image_row_pixels += (unsigned)(global_img_width - 1) * bmp.bytes;
            image_pixel_step = -image_pixel_step;
        }
        return 1;
    }

    int source_x = image_rotation == 3 ? (int)global_img_height - 1 - y : y;
    unsigned column_bytes = (unsigned)global_img_width * bmp.bytes;
    int first = source_x - source_x % rotation_strip_columns;
    if (first != rotation_strip_first) {
        // Transpose a strip of columns together so each source row is read once per strip.
        rotation_strip_first = -1;
        int columns = rotation_strip_columns;
        if (columns > global_img_height - first) columns = (int)global_img_height - first;
        for (int row = 0; row < global_img_width; ++row) {
            poll_redraw_notice();
            if (!read_source_row(row)) return 0;
            for (int col = 0; col < columns; ++col) {
                unsigned dest = col * column_bytes + (unsigned)row * bmp.bytes;
                unsigned src = (unsigned)(first + col) * bmp.bytes;
                memcpy(rotation_strip + dest, bmp.row + src, bmp.bytes);
            }
        }
        rotation_strip_first = first;
    }
    image_row_pixels = rotation_strip + (source_x - first) * column_bytes;
    if (image_rotation == 1) {
        image_row_pixels += column_bytes - bmp.bytes;
        image_pixel_step = -image_pixel_step;
    }
    return 1;
}

static RGBColor bmp_pixel(int x) {
    RGBColor color = {0, 0, 0};
    const unsigned char *pixel = image_row_pixels + x * image_pixel_step;
    if (bmp.bytes == 1) {
        if (*pixel < bmp.palette_size) color = bmp.palette[*pixel];
    } else {
        color.r = pixel[2];
        color.g = pixel[1];
        color.b = pixel[0];
    }
    return color;
}

static int open_bmp(const char *filename) {
    unsigned char header[54];
    bmp.file = fopen(filename, "rb");
    if (!bmp.file || fread(header, 1, sizeof(header), bmp.file) != sizeof(header) ||
        header[0] != 'B' || header[1] != 'M') return 0;

    unsigned long dib_size = read_le32(header + 14);
    long width = (long)read_le32(header + 18);
    long height = (long)read_le32(header + 22);
    unsigned depth = read_le16(header + 28);
    bmp.offset = read_le32(header + 10);
    if (dib_size < 40 || bmp.offset < 14 || dib_size > bmp.offset - 14 ||
        width <= 0 || width > 8191 || !height || height < -8191 || height > 8191 ||
        read_le16(header + 26) != 1 || read_le32(header + 30) != 0 ||
        (depth != 8 && depth != 24 && depth != 32)) return 0;

    bmp.top_down = height < 0;
    if (bmp.top_down) height = -height;
    bmp.bytes = depth / 8;
    bmp.stride = ((unsigned long)width * bmp.bytes + 3) & ~3UL;
    if (fseek(bmp.file, 0, SEEK_END)) return 0;
    long file_size = ftell(bmp.file);
    if (file_size < 0 || bmp.offset > (unsigned long)file_size ||
        bmp.stride * (height - 1) >= (unsigned long)file_size - bmp.offset) return 0;

    if (depth == 8) {
        unsigned long colors = read_le32(header + 46);
        if (!colors) colors = 256;
        unsigned long palette_offset = 14 + dib_size;
        if (colors > 256 || 4 * colors > bmp.offset - palette_offset ||
            fseek(bmp.file, palette_offset, SEEK_SET)) return 0;
        bmp.palette_size = (unsigned)colors;
        for (unsigned entry = 0; entry < bmp.palette_size; ++entry) {
            unsigned char bgr[4];
            if (fread(bgr, 1, sizeof(bgr), bmp.file) != sizeof(bgr)) return 0;
            bmp.palette[entry].r = bgr[2];
            bmp.palette[entry].g = bgr[1];
            bmp.palette[entry].b = bgr[0];
        }
    }

    bmp.row = (unsigned char *)malloc((unsigned)bmp.stride);
    if (!bmp.row) return 0;
    global_img_width = width;
    global_img_height = height;
    return 1;
}

static int sample_bmp() {
    long width = original_image_width();
    unsigned long pixels = width * original_image_height();
    if (!pixels) return 0;
    unsigned long step = (pixels + bmp_sample_limit - 1) / bmp_sample_limit;
    int count = 0;
    image_row_pixels = bmp.row;
    image_pixel_step = bmp.bytes;
    for (unsigned long i = 0; i < pixels; i += step) {
        if (!(count & 15)) live_poll();
        if (!read_source_row((int)(i / width))) return 0;
        sample_buffer[count++] = bmp_pixel((int)(i % width));
    }
    return count;
}

static int load_image_to_ram(const char *filename) {
    BmpImage previous = bmp;
    long previous_width = global_img_width;
    long previous_height = global_img_height;
    int previous_rotation = image_rotation;
    memset(&bmp, 0, sizeof(bmp));
    bmp.cached_y = -1;
    image_rotation = 0;

    image_load_error = "Cannot open this image. Select another file or press Esc.";
    const char *extension = strrchr(filename, '.');
    int compressed = extension && is_compressed_image_extension(extension);
    int ready = !compressed || decode_to_bitmap(filename, bmp.temporary_path);
    if (ready && open_bmp(compressed ? bmp.temporary_path : filename)) {
        int count = sample_bmp();
        if (count) {
            dispose_bmp(previous);
            release_rotation_strip();
            image_palette_samples = count;
            refresh_image_palette();
            return 1;
        }

        // Rebuild samples for the previous image if reading the replacement failed.
        close_bmp();
        bmp = previous;
        global_img_width = previous_width;
        global_img_height = previous_height;
        image_rotation = previous_rotation;
        image_palette_samples = sample_bmp();
    } else {
        close_bmp();
        bmp = previous;
        global_img_width = previous_width;
        global_img_height = previous_height;
        image_rotation = previous_rotation;
    }
    return 0;
}
#else
static unsigned char *decoded_image = NULL;
static const unsigned char *decoded_row;
static long decoded_pixel_step;
static const char *image_load_error = "Cannot open this image. Select another file or press Esc.";

static void close_bmp() {
    stbi_image_free(decoded_image);
    decoded_image = NULL;
    decoded_row = NULL;
    global_img_width = global_img_height = 0;
}

static int read_bmp_row(int y) {
    if (y < 0 || y >= global_img_height) return 0;
    long stride = original_image_width() * 3;
    switch (image_rotation) {
        case 1:
            decoded_row = decoded_image + (global_img_width - 1) * stride + y * 3L;
            decoded_pixel_step = -stride;
            break;
        case 2:
            decoded_row = decoded_image + (global_img_height - y) * stride - 3;
            decoded_pixel_step = -3;
            break;
        case 3:
            decoded_row = decoded_image + (global_img_height - 1 - y) * 3L;
            decoded_pixel_step = stride;
            break;
        default:
            decoded_row = decoded_image + y * stride;
            decoded_pixel_step = 3;
            break;
    }
    return 1;
}

static inline RGBColor bmp_pixel(int x) {
    const unsigned char *pixel = decoded_row + x * decoded_pixel_step;
    RGBColor color = {pixel[0], pixel[1], pixel[2]};
    return color;
}

// File access for the decoder; the arrow follows the mouse while it reads.
static int read_image_file(void *file, char *data, int size) {
    live_poll();
    return (int)fread(data, 1, size, (FILE *)file);
}
static void skip_image_file(void *file, int count) { fseek((FILE *)file, count, SEEK_CUR); }
static int image_file_ended(void *file) { return feof((FILE *)file) || ferror((FILE *)file); }

static int load_image_to_ram(const char *filename) {
    int width, height;
    FILE *file = fopen(filename, "rb");
    if (!file) return 0;
    stbi_io_callbacks reader = {read_image_file, skip_image_file, image_file_ended};
    unsigned char *data = stbi_load_from_callbacks(&reader, file, &width, &height, NULL, 3);
    fclose(file);
    if (!data) return 0;

    close_bmp();
    image_rotation = 0;
    decoded_image = data;
    global_img_width = width;
    global_img_height = height;
    unsigned long pixels = (unsigned long)width * height;
    unsigned long step = (pixels + bmp_sample_limit - 1) / bmp_sample_limit;
    int count = 0;
    for (unsigned long i = 0; i < pixels; i += step) {
        const unsigned char *pixel = data + i * 3;
        RGBColor color = {pixel[0], pixel[1], pixel[2]};
        sample_buffer[count++] = color;
    }
    image_palette_samples = count;
    refresh_image_palette();
    return 1;
}
#endif

static int image_view_left() {
    return full_screen_view ? 0 : (skin_on() ? skin_left() + skin_line() : ui_scale());
}

static int image_view_width() {
    return SCREEN_WIDTH - 2 * image_view_left();
}

static int image_view_top() {
    if (full_screen_view) return 0;
    return display_mode->layout == VGA_TEXT ? 6 : (header_bottom() + 1) * ui_scale();
}

static int image_view_bottom() {
    if (full_screen_view) return SCREEN_HEIGHT;
    return display_mode->layout == VGA_TEXT ? SCREEN_HEIGHT - 6 : footer_top() * ui_scale();
}

static int logical_image_row(int physical_row) {
    return (2L * physical_row + 1) * display_mode->image_height / (2 * SCREEN_HEIGHT);
}

static int image_view_height() {
    return logical_image_row(image_view_bottom() - image_view_top() - 1) + 1;
}

static int scaled_image_extent(long source, float zoom) {
    int extent = (int)(source * zoom);
    return extent > 0 ? extent : 1;
}

static void clear_banked_zoom_margins(int pan_x, int pan_y, float zoom) {
    int x = image_view_left();
    int y = image_view_top();
    int width = image_view_width();
    int height = image_view_height();
    int left = pan_x < 0 ? -pan_x : 0;
    int top = pan_y < 0 ? -pan_y : 0;
    int right = scaled_image_extent(global_img_width, zoom) - pan_x;
    int bottom = scaled_image_extent(global_img_height, zoom) - pan_y;
    if (right > width) right = width;
    if (bottom > height) bottom = height;
    fill_rectangle(x, y, width, top, BLACK);
    fill_rectangle(x, y + bottom, width, height - bottom, BLACK);
    fill_rectangle(x, y + top, left, bottom - top, BLACK);
    fill_rectangle(x + right, y + top, width - right, bottom - top, BLACK);
}

static inline int clamp_channel(int value) {
    return value < 0 ? 0 : (value > 255 ? 255 : value);
}

#ifdef __TURBOC__
static const int bmp_canvas_max_width = 800;
#else
static const int bmp_canvas_max_width = 2048;
#endif
static const int bmp_tile_max_width = 480;
static ScreenBuffer bmp_canvas = NULL;
static unsigned long bmp_canvas_capacity = 0;
static int bmp_canvas_x, bmp_canvas_y, bmp_canvas_width, bmp_canvas_height;
static int bmp_canvas_first_row;
static float bmp_canvas_zoom;
static int bmp_canvas_dither;
enum ImageSampling { IMAGE_NEAREST, IMAGE_AREA, IMAGE_BILINEAR };
static ImageSampling bmp_canvas_sampling;

// sRGB channels decoded to 12-bit linear light.
static const unsigned fit_linear_max = 4095;
static const unsigned fit_linear[256] = {
    0, 1, 2, 4, 5, 6, 7, 9, 10, 11, 12, 14, 15, 16, 18, 20,
    21, 23, 25, 27, 29, 31, 33, 35, 37, 40, 42, 45, 48, 50, 53, 56,
    59, 62, 66, 69, 72, 76, 79, 83, 87, 91, 95, 99, 103, 107, 112, 116,
    121, 126, 131, 136, 141, 146, 151, 156, 162, 168, 173, 179, 185, 191, 197, 204,
    210, 216, 223, 230, 237, 244, 251, 258, 265, 273, 280, 288, 296, 304, 312, 320,
    329, 337, 346, 354, 363, 372, 381, 390, 400, 409, 419, 428, 438, 448, 458, 469,
    479, 490, 500, 511, 522, 533, 544, 555, 567, 578, 590, 602, 614, 626, 639, 651,
    664, 676, 689, 702, 715, 728, 742, 755, 769, 783, 797, 811, 825, 840, 854, 869,
    884, 899, 914, 929, 945, 960, 976, 992, 1008, 1024, 1041, 1057, 1074, 1091, 1108, 1125,
    1142, 1159, 1177, 1195, 1213, 1231, 1249, 1267, 1286, 1304, 1323, 1342, 1361, 1381, 1400, 1420,
    1440, 1459, 1480, 1500, 1520, 1541, 1562, 1582, 1603, 1625, 1646, 1668, 1689, 1711, 1733, 1755,
    1778, 1800, 1823, 1846, 1869, 1892, 1916, 1939, 1963, 1987, 2011, 2035, 2059, 2084, 2109, 2133,
    2159, 2184, 2209, 2235, 2260, 2286, 2312, 2339, 2365, 2392, 2419, 2446, 2473, 2500, 2527, 2555,
    2583, 2611, 2639, 2668, 2696, 2725, 2754, 2783, 2812, 2841, 2871, 2901, 2931, 2961, 2991, 3022,
    3052, 3083, 3114, 3146, 3177, 3209, 3240, 3272, 3304, 3337, 3369, 3402, 3435, 3468, 3501, 3535,
    3568, 3602, 3636, 3670, 3705, 3739, 3774, 3809, 3844, 3879, 3915, 3950, 3986, 4022, 4059, 4095,
};
#ifdef __TURBOC__
static unsigned char far fit_srgb[fit_linear_max + 1];
#else
static unsigned char fit_srgb[fit_linear_max + 1];
#endif

#ifdef __TURBOC__
// Leave room in the viewer's main code segment for the DOS runtime.
#pragma codeseg PVFILTER_TEXT
#endif

static void prepare_fit_srgb() {
    static int ready = 0;
    if (ready) return;
    unsigned code = 0;
    for (unsigned value = 0; value <= fit_linear_max; ++value) {
        while (code < 255 && 2 * value > fit_linear[code] + fit_linear[code + 1]) ++code;
        fit_srgb[value] = (unsigned char)code;
    }
    ready = 1;
}

struct FitColumn {
    int first, last;
    unsigned first_weight, last_weight;
};

struct FitSum {
    unsigned long r, g, b;
};

struct BilinearPoint {
    int first;
    unsigned weight;
};

struct LinearPixel {
    unsigned r, g, b;
};

static BilinearPoint bilinear_point(int pixel, long source, int scaled) {
    BilinearPoint point = {0, 0};
    // Map pixel centers and extend the edge pixel across the outer half-pixel.
    long position = (2L * pixel + 1) * source - scaled;
    if (position <= 0) return point;
    unsigned divisor = 2U * scaled;
    point.first = (int)(position / divisor);
    if (point.first >= source - 1) {
        point.first = (int)(source - 1);
    } else {
        point.weight = (unsigned)(((unsigned long)(position % divisor) * 256 + divisor / 2) / divisor);
    }
    return point;
}

static inline unsigned blend_linear(unsigned first, unsigned second, unsigned weight) {
#ifdef __TURBOC__
    // Sixteenth steps keep every product within one 16-bit multiply (4095 * 16).
    unsigned w = (weight + 8) >> 4;
    return second >= first ? first + (((second - first) * w + 8) >> 4)
                           : first - (((first - second) * w + 8) >> 4);
#else
    return (unsigned)(((unsigned long)first * (256 - weight) + (unsigned long)second * weight + 128) >> 8);
#endif
}

#ifdef __TURBOC__
// Area filter for real mode: each scaled pixel's source pixels get weights in
// sixteenths that add up to exactly 16, so sums stay within 16-bit registers.
struct AreaColumn {
    int first, count;
    unsigned offset;
};

struct AreaSum {
    unsigned r, g, b;
};

// Returns how many source pixels cover scaled pixel 'index'; fills 'weights' if given.
static int area_span(int index, long source, int scaled, int *first, unsigned char *weights) {
    unsigned long start = (unsigned long)index * source;
    unsigned long end = start + source;
    *first = (int)(start / scaled);
    int last = (int)((end - 1) / scaled);
    if (weights) {
        unsigned previous = 0;
        for (int pixel = *first; pixel <= last; ++pixel) {
            unsigned long edge = (unsigned long)(pixel + 1) * scaled;
            if (edge > end) edge = end;
            unsigned covered = (unsigned)(((edge - start) * 16 + source / 2) / source);
            weights[pixel - *first] = (unsigned char)(covered - previous);
            previous = covered;
        }
    }
    return last - *first + 1;
}
#endif

struct ImageFilter {
    void *storage;
    FitColumn *columns;
    FitSum *sums;
    BilinearPoint *points;
    LinearPixel *rows[2];
    int row_numbers[2];
    RGBColor *pixels;
    int width, image_width, image_height;
    unsigned long divisor;
    int average_horizontal;
    ImageSampling sampling;
#ifdef __TURBOC__
    AreaColumn *area_columns;
    AreaSum *area_sums;
    unsigned char *area_weights;
#endif

    ImageFilter() : storage(NULL) {}
    ~ImageFilter() { free(storage); }

    int prepare(int left, int visible_width, int scaled_width, int scaled_height, ImageSampling method) {
        width = visible_width;
        image_width = scaled_width;
        image_height = scaled_height;
        sampling = method;
        prepare_fit_srgb();
        if (sampling == IMAGE_BILINEAR) return prepare_bilinear(left);
#ifdef __TURBOC__
        unsigned long total = 0;
        int first;
        for (int x = 0; x < width; ++x) total += area_span(left + x, global_img_width, image_width, &first, NULL);
        unsigned long size = (unsigned long)width * (sizeof(AreaColumn) + sizeof(AreaSum) + sizeof(RGBColor)) + total;
        if (size > 60000UL) return 0;
        storage = malloc((unsigned)size);
        if (!storage) return 0;
        area_columns = (AreaColumn *)storage;
        area_sums = (AreaSum *)(area_columns + width);
        pixels = (RGBColor *)(area_sums + width);
        area_weights = (unsigned char *)(pixels + width);
        unsigned offset = 0;
        for (int column = 0; column < width; ++column) {
            AreaColumn &c = area_columns[column];
            c.offset = offset;
            c.count = area_span(left + column, global_img_width, image_width, &c.first, area_weights + offset);
            offset += c.count;
        }
        return 1;
#else
        storage = malloc((unsigned)width *
            (sizeof(FitColumn) + sizeof(FitSum) + sizeof(RGBColor)));
        if (!storage) return 0;
        columns = (FitColumn *)storage;
        sums = (FitSum *)(columns + width);
        pixels = (RGBColor *)(sums + width);

        unsigned long area = (unsigned long)global_img_width * global_img_height;
        // A horizontal average keeps the largest supported images within 32-bit sums.
        average_horizontal = area > 0xFFFFFFFFUL / (fit_linear_max + 1);
        divisor = average_horizontal ? (unsigned long)global_img_height : area;
        unsigned long start = (unsigned long)left * global_img_width;
        for (int x = 0; x < width; ++x) {
            unsigned long end = start + global_img_width;
            FitColumn &column = columns[x];
            column.first = (int)(start / image_width);
            column.last = (int)((end - 1) / image_width);
            column.first_weight = image_width - (unsigned)(start % image_width);
            column.last_weight = (unsigned)((end - 1) % image_width) + 1;
            start = end;
        }
        return 1;
#endif
    }

    int read_row(int y) {
        if (sampling == IMAGE_BILINEAR) return read_bilinear_row(y);
#ifdef __TURBOC__
        static unsigned char row_weights[256];
        int first;
        int count = area_span(y, global_img_height, image_height, &first, NULL);
        if (count > (int)sizeof(row_weights)) return 0;
        area_span(y, global_img_height, image_height, &first, row_weights);
        memset(area_sums, 0, (unsigned)width * sizeof(*area_sums));
        for (int i = 0; i < count; ++i) {
            unsigned row_weight = row_weights[i];
            if (!row_weight) continue;
            int row = first + i;
            poll_redraw_notice();
            if (!read_bmp_row(row)) return 0;
            for (int x = 0; x < width; ++x) {
                const AreaColumn &column = area_columns[x];
                const unsigned char *weight = area_weights + column.offset;
                unsigned r = 0, g = 0, b = 0;
                if (bmp.bytes == 3) {
                    // 24-bit rows: read B,G,R bytes directly (no call per pixel).
                    const unsigned char *pixel = image_row_pixels + column.first * image_pixel_step;
                    for (int j = 0; j < column.count; ++j, pixel += image_pixel_step) {
                        unsigned w = weight[j];
                        if (!w) continue;
                        r += fit_linear[pixel[2]] * w;
                        g += fit_linear[pixel[1]] * w;
                        b += fit_linear[pixel[0]] * w;
                    }
                } else {
                    for (int j = 0; j < column.count; ++j) {
                        unsigned w = weight[j];
                        if (!w) continue;
                        RGBColor color = bmp_pixel(column.first + j);
                        r += fit_linear[color.r] * w;
                        g += fit_linear[color.g] * w;
                        b += fit_linear[color.b] * w;
                    }
                }
                AreaSum &sum = area_sums[x];
                sum.r += ((r + 8) >> 4) * row_weight;
                sum.g += ((g + 8) >> 4) * row_weight;
                sum.b += ((b + 8) >> 4) * row_weight;
            }
        }
        for (int x = 0; x < width; ++x) {
            pixels[x].r = fit_srgb[(area_sums[x].r + 8) >> 4];
            pixels[x].g = fit_srgb[(area_sums[x].g + 8) >> 4];
            pixels[x].b = fit_srgb[(area_sums[x].b + 8) >> 4];
        }
        return 1;
#else
        unsigned long start = (unsigned long)y * global_img_height;
        unsigned long end = start + global_img_height;
        int first = (int)(start / image_height);
        int last = (int)((end - 1) / image_height);
        unsigned weight = image_height - (unsigned)(start % image_height);
        unsigned last_weight = (unsigned)((end - 1) % image_height) + 1;
        memset(sums, 0, (unsigned)width * sizeof(*sums));
        for (int row = first; row <= last; ++row) {
            poll_redraw_notice();
            if (!read_bmp_row(row)) return 0;
            if (row == last) weight = first == last ? (unsigned)global_img_height : last_weight;
            for (int x = 0; x < width; ++x) {
                const FitColumn &column = columns[x];
                RGBColor color = bmp_pixel(column.first);
                unsigned first_weight = column.first == column.last
                    ? (unsigned)global_img_width : column.first_weight;
                unsigned long r = (unsigned long)fit_linear[color.r] * first_weight;
                unsigned long g = (unsigned long)fit_linear[color.g] * first_weight;
                unsigned long b = (unsigned long)fit_linear[color.b] * first_weight;
                if (column.first != column.last) {
                    unsigned long inner_r = 0, inner_g = 0, inner_b = 0;
                    for (int pixel = column.first + 1; pixel < column.last; ++pixel) {
                        color = bmp_pixel(pixel);
                        inner_r += fit_linear[color.r];
                        inner_g += fit_linear[color.g];
                        inner_b += fit_linear[color.b];
                    }
                    color = bmp_pixel(column.last);
                    r += inner_r * image_width + (unsigned long)fit_linear[color.r] * column.last_weight;
                    g += inner_g * image_width + (unsigned long)fit_linear[color.g] * column.last_weight;
                    b += inner_b * image_width + (unsigned long)fit_linear[color.b] * column.last_weight;
                }
                if (average_horizontal) {
                    r = (r + global_img_width / 2) / global_img_width;
                    g = (g + global_img_width / 2) / global_img_width;
                    b = (b + global_img_width / 2) / global_img_width;
                }
                sums[x].r += r * weight;
                sums[x].g += g * weight;
                sums[x].b += b * weight;
            }
            weight = image_height;
        }
        for (int x = 0; x < width; ++x) {
            pixels[x].r = fit_srgb[(sums[x].r + divisor / 2) / divisor];
            pixels[x].g = fit_srgb[(sums[x].g + divisor / 2) / divisor];
            pixels[x].b = fit_srgb[(sums[x].b + divisor / 2) / divisor];
        }
        return 1;
#endif
    }

    int prepare_bilinear(int left);
    const LinearPixel *horizontal_row(int y);
    int read_bilinear_row(int y);
};

int ImageFilter::prepare_bilinear(int left) {
    storage = malloc((unsigned)width *
        (sizeof(BilinearPoint) + 2 * sizeof(LinearPixel) + sizeof(RGBColor)));
    if (!storage) return 0;
    points = (BilinearPoint *)storage;
    rows[0] = (LinearPixel *)(points + width);
    rows[1] = rows[0] + width;
    pixels = (RGBColor *)(rows[1] + width);
    row_numbers[0] = row_numbers[1] = -1;
    for (int x = 0; x < width; ++x) {
        points[x] = bilinear_point(left + x, global_img_width, image_width);
    }
    return 1;
}

const LinearPixel *ImageFilter::horizontal_row(int y) {
    int slot = y & 1;
    LinearPixel *row = rows[slot];
    if (row_numbers[slot] == y) return row;
    if (!read_bmp_row(y)) return NULL;
#ifdef __TURBOC__
    if (bmp.bytes == 3) {
        // 24-bit rows: read B,G,R bytes directly (no call per pixel).
        for (int x = 0; x < width; ++x) {
            const BilinearPoint &point = points[x];
            const unsigned char *pixel = image_row_pixels + point.first * image_pixel_step;
            row[x].r = fit_linear[pixel[2]];
            row[x].g = fit_linear[pixel[1]];
            row[x].b = fit_linear[pixel[0]];
            if (point.weight) {
                pixel += image_pixel_step;
                row[x].r = blend_linear(row[x].r, fit_linear[pixel[2]], point.weight);
                row[x].g = blend_linear(row[x].g, fit_linear[pixel[1]], point.weight);
                row[x].b = blend_linear(row[x].b, fit_linear[pixel[0]], point.weight);
            }
        }
        row_numbers[slot] = y;
        return row;
    }
#endif
    for (int x = 0; x < width; ++x) {
        const BilinearPoint &point = points[x];
        RGBColor first = bmp_pixel(point.first);
        row[x].r = fit_linear[first.r];
        row[x].g = fit_linear[first.g];
        row[x].b = fit_linear[first.b];
        if (point.weight) {
            RGBColor second = bmp_pixel(point.first + 1);
            row[x].r = blend_linear(row[x].r, fit_linear[second.r], point.weight);
            row[x].g = blend_linear(row[x].g, fit_linear[second.g], point.weight);
            row[x].b = blend_linear(row[x].b, fit_linear[second.b], point.weight);
        }
    }
    row_numbers[slot] = y;
    return row;
}

int ImageFilter::read_bilinear_row(int y) {
    BilinearPoint point = bilinear_point(y, global_img_height, image_height);
    const LinearPixel *top = horizontal_row(point.first);
    if (!top) return 0;
    if (point.weight) {
        const LinearPixel *bottom = horizontal_row(point.first + 1);
        if (!bottom) return 0;
        for (int x = 0; x < width; ++x) {
            pixels[x].r = fit_srgb[blend_linear(top[x].r, bottom[x].r, point.weight)];
            pixels[x].g = fit_srgb[blend_linear(top[x].g, bottom[x].g, point.weight)];
            pixels[x].b = fit_srgb[blend_linear(top[x].b, bottom[x].b, point.weight)];
        }
    } else {
        for (int x = 0; x < width; ++x) {
            pixels[x].r = fit_srgb[top[x].r];
            pixels[x].g = fit_srgb[top[x].g];
            pixels[x].b = fit_srgb[top[x].b];
        }
    }
    return 1;
}

#ifdef __TURBOC__
#pragma codeseg PICVIEW_TEXT
#endif

static unsigned char bmp_default_row[bmp_canvas_max_width];
static int bmp_default_columns[bmp_canvas_max_width];
static int bmp_default_error[2][bmp_canvas_max_width + 2][3];
static unsigned char *bmp_rendered_row = bmp_default_row;
static int *bmp_source_x = bmp_default_columns;
static int (*bmp_error[2])[3] = {bmp_default_error[0], bmp_default_error[1]};
static int *bmp_wide_rows = NULL;

static int allocate_wide_bmp_rows() {
    if (SCREEN_WIDTH <= bmp_canvas_max_width && (!is_high_color() || SCREEN_WIDTH <= 320)) return 1;

    int width = SCREEN_WIDTH;
    unsigned errors = (width + 2) * 3;
    // One aligned allocation holds two error rows, source columns and RGB pixels.
    bmp_wide_rows = (int *)malloc((2 * errors + 2 * width) * sizeof(int));
    if (!bmp_wide_rows) return 0;
    bmp_error[0] = (int (*)[3])bmp_wide_rows;
    bmp_error[1] = (int (*)[3])(bmp_wide_rows + errors);
    bmp_source_x = bmp_wide_rows + 2 * errors;
    bmp_rendered_row = (unsigned char *)(bmp_source_x + width);
    return 1;
}

static void free_wide_bmp_rows() {
    if (!bmp_wide_rows) return;
    free(bmp_wide_rows);
    bmp_wide_rows = NULL;
    bmp_error[0] = bmp_default_error[0];
    bmp_error[1] = bmp_default_error[1];
    bmp_source_x = bmp_default_columns;
    bmp_rendered_row = bmp_default_row;
}

static ScreenBuffer bmp_indexed_source = NULL;
static int bmp_indexed_stride = 0;
static int bmp_indexed_attempted = 0;

static void release_bmp_indexed_source() {
    free_screen(bmp_indexed_source);
    bmp_indexed_source = NULL;
    bmp_indexed_attempted = 0;
}

static void build_indexed_source_row(IndexedRow row, int packed, const unsigned char *indexed_palette) {
    if (image_rotation) {
        for (int x = 0; x < global_img_width; ++x) {
            RGBColor color = bmp_pixel(x);
            unsigned char index = find_bmp_index(color.r >> 3, color.g >> 3, color.b >> 3);
            if (!packed) row[x] = index;
            else if (x & 1) row[x / 2] |= index;
            else row[x / 2] = index << 4;
        }
        return;
    }
#ifdef __TURBOC__
    const unsigned char *pixel = bmp.row;
    int bytes = bmp.bytes;
    for (int x = 0; x < global_img_width; ++x, pixel += bytes) {
        unsigned char index;
        if (bytes == 1) index = indexed_palette[*pixel];
        else index = find_bmp_index(pixel[2] >> 3, pixel[1] >> 3, pixel[0] >> 3);
#else
    (void)indexed_palette;
    for (int x = 0; x < global_img_width; ++x) {
        const unsigned char *pixel = decoded_row + 3 * x;
        unsigned char index = find_bmp_index(pixel[0] >> 3, pixel[1] >> 3, pixel[2] >> 3);
#endif

        if (!packed) row[x] = index;
        else if (x & 1) row[x / 2] |= index;
        else row[x / 2] = index << 4;
    }
}


static int prepare_bmp_indexed_source() {
    if (bmp_indexed_attempted) return bmp_indexed_source != NULL;
    bmp_indexed_attempted = 1;

    int packed = image_palette_colors == 16;
    bmp_indexed_stride = (int)(packed ? (global_img_width + 1) / 2 : global_img_width);
    unsigned long size = (unsigned long)bmp_indexed_stride * global_img_height;
#ifdef __TURBOC__
    unsigned long reserve = (packed ? 20UL : 40UL) * 1024;
    if (size > 240UL * 1024 || size + reserve > farcoreleft()) return 0;
#else
    // Very large images can be sampled directly from the decoded RGB buffer.
    if (size > 4UL * 1024 * 1024) return 0;
#endif
    bmp_indexed_source = allocate_screen(size);
    if (!bmp_indexed_source) return 0;

    unsigned char indexed_palette[256];
#ifdef __TURBOC__
    if (bmp.bytes == 1) {
        memset(indexed_palette, 0, sizeof(indexed_palette));
        for (unsigned index = 0; index < bmp.palette_size; ++index) {
            const RGBColor &color = bmp.palette[index];
            indexed_palette[index] = find_bmp_index(color.r >> 3, color.g >> 3, color.b >> 3);
        }
    }
#endif
    for (int y = 0; y < global_img_height; ++y) {
        poll_redraw_notice();
        if (!read_bmp_row(y)) {
            free_screen(bmp_indexed_source);
            bmp_indexed_source = NULL;
            return 0;
        }

        IndexedRow row = (IndexedRow)(bmp_indexed_source + (unsigned long)y * bmp_indexed_stride);
        build_indexed_source_row(row, packed, indexed_palette);
    }
    return 1;
}


static void release_bmp_canvas() {
    free_screen(bmp_canvas);
    bmp_canvas = NULL;
    bmp_canvas_capacity = 0;
    bmp_canvas_height = 0;
}

static int rotate_image(int clockwise) {
    int next = (image_rotation + (clockwise ? 1 : 3)) & 3;
    release_bmp_canvas();
    release_bmp_indexed_source();
#ifdef __TURBOC__
    if (next & 1) {
        if (!prepare_rotation_strip()) return 0;
    } else {
        release_rotation_strip();
    }
#endif
    long width = global_img_width;
    global_img_width = global_img_height;
    global_img_height = width;
    image_rotation = next;
    return 1;
}

struct DiffusionWeights {
    signed char right, down_left, down, down_right;
};

static DiffusionWeights diffusion_weights[511];
static int diffusion_error_limit = 0;

static void prepare_diffusion_weights() {
    // Limit feedback in 16-color graphics so a broad gradient cannot build
    // enough error to pull in a distant palette color from another region.
    int limit = image_palette_colors == 16 && !image_palette_text ? 24 : 255;
    if (diffusion_error_limit == limit) return;
    for (int delta = -255; delta <= 255; ++delta) {
        DiffusionWeights &weights = diffusion_weights[delta + 255];
        int error = delta < -limit ? -limit : (delta > limit ? limit : delta);
        weights.right = error * 7 / 16;
        weights.down_left = error * 3 / 16;
        weights.down = error * 5 / 16;
        weights.down_right = error / 16;
    }
    diffusion_error_limit = limit;
}


static inline void spread_bmp_error(int delta, int channel, int (*current)[3], int (*next)[3]) {
    const DiffusionWeights &weights = diffusion_weights[delta + 255];
    current[1][channel] += weights.right;
    next[0][channel] += weights.down_left;
    next[1][channel] += weights.down;
    next[2][channel] += weights.down_right;
}

static void prepare_bmp_columns(int left, int width, float inverse_zoom, int dither_mode) {
    for (int x = 0; x < width; ++x) {
        bmp_source_x[x] = (int)((left + x) * inverse_zoom);
    }
    if (dither_mode == 2) {
        prepare_diffusion_weights();
        unsigned bytes = (width + 2) * sizeof(bmp_error[0][0]);
        memset(bmp_error[0], 0, bytes);
        memset(bmp_error[1], 0, bytes);
    }
}

static void render_indexed_bmp_row(int source_y, int first_x, int end_x) {
    BlitRow row = (BlitRow)(bmp_indexed_source +
                                                               (unsigned long)source_y * bmp_indexed_stride);
    if (image_palette_colors == 16) {
        for (int x = first_x; x < end_x; ++x) {
            int source_x = bmp_source_x[x];
            unsigned char pair = row[source_x / 2];
            bmp_rendered_row[x] = (source_x & 1) ? (pair & 15) : (pair >> 4);
        }
    } else {
        for (int col = first_x; col < end_x; ++col) bmp_rendered_row[col] = row[bmp_source_x[col]];
    }
}

static void render_diffusion_bmp_row(int first_x, int end_x, int current, const RGBColor *filtered) {
    int (*this_error)[3] = bmp_error[current];
    int (*next_error)[3] = bmp_error[1 - current];
    int backwards = current;
    // Error diffusion used to advance left-to-right on every scan line.  Its
    // repeated diagonal path was visible as a seam in wide, shallow gradients.
    // Alternate directions like standard serpentine Floyd-Steinberg instead.
    memset(next_error + first_x, 0, (end_x - first_x + 2) * sizeof(next_error[0]));

    for (int offset = 0; offset < end_x - first_x; ++offset) {
        int x = backwards ? end_x - 1 - offset : first_x + offset;
        RGBColor color = filtered ? filtered[x] : bmp_pixel(bmp_source_x[x]);
        int r = clamp_channel(color.r + this_error[x + 1][0]);
        int g = clamp_channel(color.g + this_error[x + 1][1]);
        int b = clamp_channel(color.b + this_error[x + 1][2]);
        unsigned char index = find_picture_index(r, g, b);
        const RGBColor &actual = current_palette[index];
        const DiffusionWeights &wr = diffusion_weights[r - actual.r + 255];
        const DiffusionWeights &wg = diffusion_weights[g - actual.g + 255];
        const DiffusionWeights &wb = diffusion_weights[b - actual.b + 255];
        bmp_rendered_row[x] = index;

        if (backwards) {
            this_error[x][0] += wr.right; this_error[x][1] += wg.right; this_error[x][2] += wb.right;
            next_error[x + 2][0] += wr.down_left; next_error[x + 2][1] += wg.down_left; next_error[x + 2][2] += wb.down_left;
            next_error[x + 1][0] += wr.down;      next_error[x + 1][1] += wg.down;      next_error[x + 1][2] += wb.down;
            next_error[x][0] += wr.down_right;    next_error[x][1] += wg.down_right;    next_error[x][2] += wb.down_right;
        } else {
            this_error[x + 2][0] += wr.right; this_error[x + 2][1] += wg.right; this_error[x + 2][2] += wb.right;
            next_error[x][0] += wr.down_left;     next_error[x][1] += wg.down_left;     next_error[x][2] += wb.down_left;
            next_error[x + 1][0] += wr.down;      next_error[x + 1][1] += wg.down;      next_error[x + 1][2] += wb.down;
            next_error[x + 2][0] += wr.down_right; next_error[x + 2][1] += wg.down_right; next_error[x + 2][2] += wb.down_right;
        }
    }
}

static int render_bmp_row(int left, int y, int first_x, int end_x, int source_y,
                          int dither_mode, int current, ImageFilter *filter) {
    if (!filter && !dither_mode && bmp_indexed_source && !scanline_rendering) {
        render_indexed_bmp_row(source_y, first_x, end_x);
        return 1;
    }
    if (filter ? !filter->read_row(y) : !read_bmp_row(source_y)) return 0;
    const RGBColor *filtered = filter ? filter->pixels : NULL;

    if (dither_mode == 2) {
        render_diffusion_bmp_row(first_x, end_x, current, filtered);
        return 1;
    }

    int small_palette = image_palette_colors == 16 && !image_palette_text;
    for (int x = first_x; x < end_x; ++x) {
        RGBColor color = filtered ? filtered[x] : bmp_pixel(bmp_source_x[x]);
        if (dither_mode == 0) {
            bmp_rendered_row[x] = filtered ? find_picture_index(color.r, color.g, color.b) :
                find_bmp_index(color.r >> 3, color.g >> 3, color.b >> 3);
            continue;
        }
        int r = color.r, g = color.g, b = color.b;
        int offset = 2 * bayer[y & 3][(left + x) & 3] - 15;
        if (small_palette) offset /= 2;
        r += offset;
        g += offset;
        b += 2 * offset;
        r = clamp_channel(r);
        g = clamp_channel(g);
        b = clamp_channel(b);
        bmp_rendered_row[x] = find_picture_index(r, g, b);
    }
    return 1;
}

static int position_bmp_canvas(int view_start, int view_size, int size, int image_size) {
    int start = view_start - (size - view_size) / 2;
    if (start < 0) return 0;
    if (start > image_size - size) return image_size - size;
    return start;
}

static int prepare_bmp_canvas(int left, int top, int width, int height, int image_width,
                              int image_height, float zoom, int dither_mode, ImageFilter *filter) {
    ImageSampling sampling = filter ? filter->sampling : IMAGE_NEAREST;
    if (bmp_canvas_height && bmp_canvas_zoom == zoom && bmp_canvas_dither == dither_mode &&
        bmp_canvas_sampling == sampling &&
        left >= bmp_canvas_x && top >= bmp_canvas_y &&
        left + width <= bmp_canvas_x + bmp_canvas_width &&
        top + height <= bmp_canvas_y + bmp_canvas_height) return 1;

#ifdef __TURBOC__
    // Prefer a whole indexed canvas for common zooms, leaving room for DOS I/O.
    unsigned long image_bytes = (unsigned long)image_width * image_height;
    int full_canvas = image_width <= bmp_canvas_max_width && image_height <= 600 &&
                      image_bytes <= 240UL * 1024;
    if (full_canvas && image_bytes > 128UL * 1024 && image_bytes > bmp_canvas_capacity &&
        image_bytes + 48UL * 1024 <= farcoreleft() + bmp_canvas_capacity) {
        if (bmp_canvas) release_bmp_canvas();
        bmp_canvas = allocate_screen(image_bytes);
        if (bmp_canvas) bmp_canvas_capacity = image_bytes;
    }
    if ((unsigned long)width * height > 128UL * 1024 && image_bytes > bmp_canvas_capacity) return 0;
    if (!bmp_canvas) {
        bmp_canvas = allocate_screen(128UL * 1024);
        bmp_canvas_capacity = bmp_canvas ? 128UL * 1024 : 0;
        if (!bmp_canvas) {
            bmp_canvas = allocate_screen(72UL * 1024);
            bmp_canvas_capacity = bmp_canvas ? 72UL * 1024 : 0;
        }
        if (!bmp_canvas) return 0;
    }

    full_canvas = full_canvas && image_bytes <= bmp_canvas_capacity;
    int canvas_width = image_width;
    int canvas_height = image_height;
    if (!full_canvas) {
        int tile_width = width > bmp_tile_max_width ? width : bmp_tile_max_width;
        if (canvas_width > tile_width) canvas_width = tile_width;
        if (bmp_canvas_capacity / canvas_width < (unsigned)height) canvas_width = width;
        unsigned long max_height = bmp_canvas_capacity / canvas_width;
        if (max_height > 400) max_height = 400;
        if ((unsigned long)canvas_height > max_height) canvas_height = (int)max_height;
    }
    if (canvas_height < height) return 0;
#else
    // Keep the current view and nearby pixels. A huge zoomed canvas would
    // spend time rendering pixels the user may never see.
    int canvas_width = width;
    int canvas_height = height;
    if (dither_mode != 2 && !filter) {
        canvas_width += 128;
        canvas_height += 96;
        if (canvas_width > bmp_canvas_max_width) canvas_width = bmp_canvas_max_width;
        if (canvas_width > image_width) canvas_width = image_width;
        if (canvas_height > image_height) canvas_height = image_height;
    }
    unsigned long needed = (unsigned long)canvas_width * canvas_height;
    if (needed > bmp_canvas_capacity) {
        release_bmp_canvas();
        bmp_canvas = allocate_screen(needed);
        if (!bmp_canvas) return 0;
        bmp_canvas_capacity = needed;
    }
#endif
    if (filter) {
        canvas_width = width;
        canvas_height = height;
    }

    int old_x = bmp_canvas_x;
    int old_y = bmp_canvas_y;
    int reuse = bmp_canvas_height == canvas_height && bmp_canvas_width == canvas_width &&
                bmp_canvas_zoom == zoom && bmp_canvas_dither == dither_mode && dither_mode != 2 &&
                !filter && bmp_canvas_sampling == IMAGE_NEAREST;
    bmp_canvas_height = 0;

    bmp_canvas_x = reuse && left >= old_x && left + width <= old_x + canvas_width
        ? old_x : position_bmp_canvas(left, width, canvas_width, image_width);
    bmp_canvas_y = reuse && top >= old_y && top + height <= old_y + canvas_height
        ? old_y : position_bmp_canvas(top, height, canvas_height, image_height);
    bmp_canvas_width = canvas_width;

    int shift_x = bmp_canvas_x - old_x;
    int shift_y = bmp_canvas_y - old_y;
    reuse = reuse && abs(shift_x) < canvas_width && abs(shift_y) < canvas_height;
    // Shift the row origin in the cache so overlapping image rows keep their slots.
    bmp_canvas_first_row = reuse
        ? (bmp_canvas_first_row + shift_y + canvas_height) % canvas_height : 0;

    float inverse_zoom = 1.0f / zoom;
    prepare_bmp_columns(bmp_canvas_x, canvas_width, inverse_zoom, dither_mode);
    for (int row = 0; row < canvas_height; ++row) {
        poll_redraw_notice();
        int y = bmp_canvas_y + row;
        int slot = (bmp_canvas_first_row + row) % canvas_height;
        ScreenBuffer dest = bmp_canvas + (unsigned long)slot * canvas_width;
        int first_x = 0;
        int end_x = canvas_width;
        if (reuse && y >= old_y && y - old_y < canvas_height) {
            if (!shift_x) continue;
            int old_offset = shift_x > 0 ? shift_x : 0;
            int new_offset = shift_x < 0 ? -shift_x : 0;
            int overlap = canvas_width - abs(shift_x);
            copy_screen(bmp_rendered_row, dest + old_offset, overlap, 1);
            copy_screen(dest + new_offset, bmp_rendered_row, overlap, 1);
            if (shift_x > 0) first_x = overlap;
            else end_x = new_offset;
        }

        if (!render_bmp_row(bmp_canvas_x, y, first_x, end_x, (int)(y * inverse_zoom),
                            dither_mode, row & 1, filter)) return 0;
        copy_screen(dest + first_x, bmp_rendered_row + first_x, end_x - first_x, 1);
    }

    bmp_canvas_zoom = zoom;
    bmp_canvas_dither = dither_mode;
    bmp_canvas_sampling = sampling;
    bmp_canvas_height = canvas_height;
    return 1;
}

static void render_high_color_dither_row(unsigned short *pixels, int left, int y, int width,
                                        int dither_mode, int current, const RGBColor *filtered) {
    int (*current_error)[3] = bmp_error[current] + 1;
    int (*next_error)[3] = bmp_error[1 - current];
    int diffusion = dither_mode == 2;
    if (diffusion) memset(next_error, 0, (width + 2) * sizeof(bmp_error[0][0]));

    unsigned max_level[3];
    for (int channel = 0; channel < 3; ++channel) {
        max_level[channel] = (1U << vbe_display.rgb_bits[channel]) - 1;
    }

    for (int x = 0; x < width; ++x) {
        RGBColor color = filtered ? filtered[x] : bmp_pixel(bmp_source_x[x]);
        int sample[3] = {color.r, color.g, color.b};
        // Bayer thresholds are centered within the 16 equally spaced steps.
        unsigned threshold = bayer[y & 3][(left + x) & 3] * 16 + 8;
        unsigned packed = 0;
        for (int component = 0; component < 3; ++component) {
            unsigned max_value = max_level[component];
            unsigned level;
            if (diffusion) {
                // Keep quarter-intensity units so small RGB565 errors survive
                // propagation and the six-bit quantization still fits in 16 bits.
                const unsigned range = 255U * 4;
                int value = sample[component] * 4 + current_error[x][component];
                if (value < 0) value = 0;
                else if (value > (int)range) value = range;
                level = (value * max_value + range / 2) / range;
                int actual = (level * range + max_value / 2) / max_value;
                spread_bmp_error(value - actual, component, current_error + x, next_error + x);
            } else {
                level = (sample[component] * max_value + threshold) / 255U;
            }
            packed |= level << vbe_display.rgb_shift[component];
        }
        pixels[x] = packed;
    }
}

static void draw_high_color_image(int dest_x, int left, int top, int width, int height,
                                  int pan_y, float zoom, int dither_mode, ImageFilter *filter) {
    if (is_true_color()) {
        // 16M colours show the picture's own 8-bit channels: no dithering needed.
        int bytes = banked_bytes_per_pixel();
        unsigned char *row = (unsigned char *)malloc((unsigned)width * bytes);
        if (!row) return;
        float inverse = 1.0f / zoom;
        prepare_bmp_columns(left, width, inverse, 0);
        int first_y = image_view_top(), last_y = image_view_bottom(), previous = -1;
        for (int screen_y = first_y; screen_y < last_y; ++screen_y) {
            poll_redraw_notice();
            int y = logical_image_row(screen_y - first_y) + pan_y;
            if (y < top || y - top >= height) continue;
            int source_y = (int)(y * inverse);
            if (source_y >= global_img_height) source_y = (int)global_img_height - 1;
            int key = filter ? y : source_y;
            if (key != previous) {
                if (filter ? !filter->read_row(y) : !read_bmp_row(source_y)) break;
                for (int x = 0; x < width; ++x) {
                    store_banked_rgb(row + x * bytes, filter ? filter->pixels[x] : bmp_pixel(bmp_source_x[x]));
                }
                previous = key;
            }
            write_banked_image_row(dest_x, screen_y, (ScreenBuffer)row, width);
        }
        free(row);
        return;
    }
    static unsigned short small_row[320];
    unsigned short *pixels = bmp_wide_rows ? (unsigned short *)bmp_rendered_row : small_row;
    float inverse_zoom = 1.0f / zoom;
    prepare_bmp_columns(left, width, inverse_zoom, dither_mode);
    int start_y = image_view_top();
    int end_y = image_view_bottom();
    int previous_y = -1;
    for (int screen_y = start_y; screen_y < end_y; ++screen_y) {
        poll_redraw_notice();
        int y = logical_image_row(screen_y - start_y) + pan_y;
        if (y < top || y - top >= height) continue;
        int source_y = (int)(y * inverse_zoom);
        if (source_y >= global_img_height) source_y = (int)global_img_height - 1;
        int row_key = filter ? y : source_y;
        if (!dither_mode && row_key == previous_y) {
            write_banked_image_row(dest_x, screen_y, (ScreenBuffer)pixels, width);
            continue;
        }

        if (filter ? !filter->read_row(y) : !read_bmp_row(source_y)) return;
        const RGBColor *filtered = filter ? filter->pixels : NULL;
        if (dither_mode) {
            render_high_color_dither_row(pixels, left, y, width, dither_mode, (y - top) & 1, filtered);
        } else if (filtered) {
            for (int x = 0; x < width; ++x) pixels[x] = pack_banked_rgb(filtered[x]);
        } else {
            for (int x = 0; x < width; ++x) pixels[x] = pack_banked_rgb(bmp_pixel(bmp_source_x[x]));
        }
        previous_y = row_key;
        write_banked_image_row(dest_x, screen_y, (ScreenBuffer)pixels, width);
    }
}

#ifdef __TURBOC__
#pragma codeseg PVRAST_TEXT
#endif
// Chooses the colour changes. A window of coming rows is kept as samples with
// their nearest and second nearest palette entries; each change replaces the
// entry that is missed least by the colour that helps the window most.
static const int plan_strips = 150, plan_width = 32, plan_window = 8;
static const int plan_samples = plan_width * plan_window;

struct ScanlinePlan {
    unsigned char colors[plan_strips][plan_width][3]; // six-bit samples of the view
    unsigned char window[plan_samples][3];
    unsigned char near1[plan_samples], near2[plan_samples];
    int distance1[plan_samples], distance2[plan_samples];
    unsigned char weight[plan_samples];               // 0 = below the picture
};
static ScanlinePlan *plan = NULL;
static int plan_strip_rows, plan_strip_count, plan_first_row;

static inline int plan_distance(const unsigned char *a, const unsigned char *b) {
    return square_red[63 + a[0] - b[0]] + square_green[63 + a[1] - b[1]] + square_blue[63 + a[2] - b[2]];
}

static void plan_match(int s) {
    const unsigned char *color = plan->window[s];
    int first = 32767, second = 32767, a = 0, b = 0;
    for (int n = 0; n < row_entry_count; ++n) {
        int i = row_entries[n];
        int d = plan_distance(color, row_palette[i]);
        if (d < first) { second = first; b = a; first = d; a = i; }
        else if (d < second) { second = d; b = i; }
    }
    plan->distance1[s] = first; plan->near1[s] = a;
    plan->distance2[s] = second; plan->near2[s] = b;
}

static void plan_load_strip(int strip) {
    int slot = (strip % plan_window) * plan_width;
    for (int i = 0; i < plan_width; ++i) {
        if (strip >= plan_strip_count) { plan->weight[slot + i] = 0; continue; }
        memcpy(plan->window[slot + i], plan->colors[strip][i], 3);
        plan_match(slot + i);
    }
}

static void plan_set_weights(int strip) {
    for (int ahead = 0; ahead < plan_window && strip + ahead < plan_strip_count; ++ahead)
        memset(plan->weight + ((strip + ahead) % plan_window) * plan_width, plan_window - ahead, plan_width);
}

// One colour change; 'allowed' is a mask of entries. Returns the entry or -1.
static int plan_change(unsigned allowed) {
    static unsigned phase = 0;
    int s;
    long total = 0;
    for (s = 0; s < plan_samples; ++s) if (plan->weight[s]) total += (long)plan->distance1[s] * plan->weight[s];
    if (total < 64) return -1;

    // Candidates: samples picked in proportion to their present error.
    const int tries = 5;
    long step = total / tries, next = step * (++phase & 7) / 8, sum = 0, best_gain = 0;
    unsigned char best[3];
    int tried = 0;
    for (s = 0; s < plan_samples && tried < tries; ++s) {
        if (!plan->weight[s]) continue;
        sum += (long)plan->distance1[s] * plan->weight[s];
        if (sum <= next) continue;
        while (next < sum) next += step ? step : 1;
        ++tried;
        const unsigned char *candidate = plan->window[s];
        long gain = 0, r = 0, g = 0, b = 0, n = 0;
        for (int t = 0; t < plan_samples; ++t) {
            int w = plan->weight[t];
            if (!w) continue;
            const unsigned char *color = plan->window[t];
            int d = plan->distance1[t] - plan_distance(color, candidate);
            if (d <= 0) continue;
            gain += (long)d * w;
            r += color[0] * w; g += color[1] * w; b += color[2] * w; n += w;
        }
        if (gain > best_gain) {
            best_gain = gain;
            // The middle of the colours it would serve.
            best[0] = (unsigned char)((r + n / 2) / n);
            best[1] = (unsigned char)((g + n / 2) / n);
            best[2] = (unsigned char)((b + n / 2) / n);
        }
    }
    if (!best_gain) return -1;

    long loss[16];
    memset(loss, 0, sizeof(loss));
    long gain = 0;
    for (s = 0; s < plan_samples; ++s) {
        int w = plan->weight[s];
        if (!w) continue;
        int d = plan_distance(plan->window[s], best);
        int first = plan->distance1[s], second = plan->distance2[s];
        if (d < first) { gain += (long)(first - d) * w; continue; }
        loss[plan->near1[s]] += (long)((d < second ? d : second) - first) * w;
    }
    int entry = -1;
    for (int i = 0; i < 16; ++i)
        if ((allowed & (1U << i)) && (entry < 0 || loss[i] < loss[entry])) entry = i;
    if (entry < 0 || gain - loss[entry] <= total / 256) return -1;

    memcpy(row_palette[entry], best, 3);
    for (s = 0; s < plan_samples; ++s) {
        if (!plan->weight[s]) continue;
        if (plan->near1[s] == entry || plan->near2[s] == entry) { plan_match(s); continue; }
        int d = plan_distance(plan->window[s], best);
        if (d < plan->distance1[s]) {
            plan->distance2[s] = plan->distance1[s]; plan->near2[s] = plan->near1[s];
            plan->distance1[s] = d; plan->near1[s] = entry;
        } else if (d < plan->distance2[s]) {
            plan->distance2[s] = d; plan->near2[s] = entry;
        }
    }
    RGBColor &shown = current_palette[entry];
    shown.r = (best[0] << 2) | (best[0] >> 4);
    shown.g = (best[1] << 2) | (best[1] >> 4);
    shown.b = (best[2] << 2) | (best[2] >> 4);
    return entry;
}

static void next_row_stamp() {
    if (++row_stamp > 15) {
        memset(bmp_indices, 0, sizeof(bmp_indices));
        row_stamp = 1;
    }
}

static void delete_plan() {
    free(plan);
    plan = NULL;
}

static RGBColor scanline_saved_palette[16];
static int scanline_cell, scanline_half_cell; // text: scanlines per character and per upper half

static int first_output_line(int row) {
    if (display_mode->layout == VGA_TEXT) return (row >> 1) * scanline_cell + (row & 1) * scanline_half_cell;
    return (int)(((long)row * display_mode->height + SCREEN_HEIGHT - 1) / SCREEN_HEIGHT);
}

static void end_scanline_picture(int complete) {
    delete_plan();
    scanline_rendering = 0;
    memset(bmp_indices_valid, 0, sizeof(bmp_indices_valid));
    memcpy(current_palette, scanline_saved_palette, sizeof(scanline_saved_palette));
    if (!complete) return;
    scanline_ready = 1;
    if (display_mode->layout == VGA_TEXT) {
        scanline_blank();
    } else {
        // The new picture arrives hidden; the first scanline_frame() shows it.
        for (int i = 0; i < 16; ++i) {
            pending_planar_palette[i] = current_palette[i];
            if (!is_ui_palette_entry(i)) memset(&pending_planar_palette[i], 0, sizeof(RGBColor));
        }
        planar_palette_pending = 1;
        scanline_dirty = 1;
    }
}

// Sample the view and plan the palette of its first row.
static int begin_scanline_picture(int left, int top, int width, int height, int first_row, float inverse_zoom) {
    if (!scanline_enabled() || scanline_preview) return 0;
    if (display_mode->layout == VGA_TEXT) {
        unsigned short cell = 0;
        read_real_memory(&cell, sizeof(cell), 0x485UL);
        unsigned crtc = 0;
        read_real_memory(&crtc, 2, 0x463UL);
        crtc &= 0xFFFF;
        outportb(crtc, 9);
        int repeat = inportb(crtc + 1) & 0x80 ? 2 : 1; // each line drawn twice
        scanline_half_cell = cell / 2 * repeat;
        scanline_cell = cell * repeat;
        if (cell < 2 || cell > 32 || (SCREEN_HEIGHT / 2) * (long)scanline_cell >= scanline_table_size) return 0;
    }
    plan = (ScanlinePlan *)malloc(sizeof(ScanlinePlan));
    if (!plan) {
        release_bmp_canvas();
        plan = (ScanlinePlan *)malloc(sizeof(ScanlinePlan));
        if (!plan) return 0;
    }
    for (int d = -63; d <= 63; ++d) {
        square_red[d + 63] = 2 * d * d;
        square_green[d + 63] = 3 * d * d;
        square_blue[d + 63] = d * d;
    }
    plan_strip_rows = (height + plan_strips - 1) / plan_strips;
    if (display_mode->layout != VGA_TEXT && plan_strip_rows < 4) plan_strip_rows = 4;
    plan_strip_count = (height + plan_strip_rows - 1) / plan_strip_rows;
    plan_first_row = first_row;
    for (int strip = 0; strip < plan_strip_count; ++strip) {
        poll_redraw_notice();
        int row = strip * plan_strip_rows + (strip * 3) % plan_strip_rows;
        if (row >= height) row = height - 1;
        int source_y = (int)((top + row) * inverse_zoom);
        if (source_y >= global_img_height) source_y = (int)global_img_height - 1;
        if (!read_bmp_row(source_y)) { delete_plan(); return 0; }
        for (int i = 0; i < plan_width; ++i) {
            int x = (int)(((long)i * 8 + (strip * 5 & 7)) * width / (plan_width * 8L));
            int source_x = (int)((left + x) * inverse_zoom);
            if (source_x >= global_img_width) source_x = (int)global_img_width - 1;
            RGBColor color = bmp_pixel(source_x);
            unsigned char *sample = plan->colors[strip][i];
            sample[0] = color.r >> 2; sample[1] = color.g >> 2; sample[2] = color.b >> 2;
        }
    }

    memcpy(scanline_saved_palette, current_palette, sizeof(scanline_saved_palette));
    unsigned allowed = 0;
    int i;
    row_entry_count = 0;
    for (i = 0; i < 16; ++i) {
        row_palette[i][0] = current_palette[i].r >> 2;
        row_palette[i][1] = current_palette[i].g >> 2;
        row_palette[i][2] = current_palette[i].b >> 2;
        if (!is_ui_palette_entry(i)) allowed |= 1U << i;
        if (!i || !is_ui_palette_entry(i)) row_entries[row_entry_count++] = i;
    }
    memset(scanline_changes, 0, sizeof(scanline_changes)); // entry 0 stays black
    memset(plan->weight, 0, sizeof(plan->weight));
    for (i = 0; i < plan_window; ++i) plan_load_strip(i);
    plan_set_weights(0);
    for (i = 0; i < 32 && plan_change(allowed) >= 0; ++i) {}
    memcpy(scanline_first, row_palette, sizeof(scanline_first));
    scanline_last = 0;
    memset(bmp_indices, 0, sizeof(bmp_indices));
    row_stamp = 1;
    scanline_rendering = 1;
    return 1;
}

static void store_scanline_change(int line, int entry) {
    ScanlineChange PV_FAR &change = scanline_changes[line];
    change.index = entry;
    change.r = row_palette[entry][0];
    change.g = row_palette[entry][1];
    change.b = row_palette[entry][2];
    if (line > scanline_last) scanline_last = line;
}

// Change the palette for the next row. 'used' masks the entries the row above shows.
static void plan_scanline_row(int row, unsigned used) {
    int index = row - plan_first_row;
    if (!index) return;
    if (index % plan_strip_rows == 0) {
        int strip = index / plan_strip_rows;
        plan_load_strip(strip + plan_window - 1);
        plan_set_weights(strip);
    }
    unsigned allowed = 0;
    for (int i = 0; i < 16; ++i) if (!is_ui_palette_entry(i)) allowed |= 1U << i;
    int line = first_output_line(row);
    if (display_mode->layout == VGA_TEXT) {
        // A text pixel is several scanlines high. Only entries the row above does
        // not show may change, inside that row, so a scanline of error is invisible.
        allowed &= ~used;
        for (int before = 1; before < scanline_half_cell && allowed; ++before) {
            int unused = plan_change(allowed);
            if (unused < 0) break;
            store_scanline_change(line - before, unused);
            allowed &= ~(1U << unused);
        }
    } else {
        int entry = plan_change(allowed);
        if (entry < 0) return;
        store_scanline_change(line, entry);
    }
    next_row_stamp();
}
#ifdef __TURBOC__
#pragma codeseg PICVIEW_TEXT
#endif

static int draw_clipped = 0;
static int draw_clip_left, draw_clip_right, draw_clip_top, draw_clip_bottom;

static void draw_image(int pan_x, int pan_y, float zoom, int dither_mode, ImageSampling sampling) {
    if (!global_img_width || !global_img_height) return;

    int image_width = scaled_image_extent(global_img_width, zoom);
    int image_height = scaled_image_extent(global_img_height, zoom);
    int left = pan_x < 0 ? 0 : pan_x;
    int top = pan_y < 0 ? 0 : pan_y;
    int dest_x = image_view_left() + left - pan_x;
    int width = SCREEN_WIDTH - image_view_left() - dest_x;
    int height = image_view_height() - (top - pan_y);
    if (width > image_width - left) width = image_width - left;
    if (height > image_height - top) height = image_height - top;
    if (draw_clipped) {
        // Only the screen rectangle uncovered by scroll_view is drawn. Screen rows
        // map one-to-one to picture rows here (scroll_view skips stretched modes).
        if (dest_x < draw_clip_left) {
            int cut = draw_clip_left - dest_x;
            dest_x += cut; left += cut; width -= cut;
        }
        if (dest_x + width > draw_clip_right) width = draw_clip_right - dest_x;
        int clip_top = draw_clip_top - image_view_top() + pan_y;
        int clip_bottom = draw_clip_bottom - image_view_top() + pan_y;
        if (top < clip_top) { height -= clip_top - top; top = clip_top; }
        if (top + height > clip_bottom) height = clip_bottom - top;
    }
    if (width <= 0 || height <= 0) return;

    ImageFilter rows;
    ImageFilter *filter = sampling != IMAGE_NEAREST &&
        rows.prepare(left, width, image_width, image_height, sampling) ? &rows : NULL;
    if (is_high_color()) {
        draw_high_color_image(dest_x, left, top, width, height, pan_y, zoom, dither_mode, filter);
        return;
    }

    if (begin_scanline_picture(left, top, width, height, image_view_top() + top - pan_y, 1.0f / zoom)) {
        float inverse = 1.0f / zoom;
        prepare_bmp_columns(left, width, inverse, dither_mode);
        unsigned used = 0;
        int row = 0;
        for (; row < height; ++row) {
            poll_redraw_notice();
            int y = top + row, screen_y = image_view_top() + y - pan_y;
            plan_scanline_row(screen_y, used);
            int source_y = (int)(y * inverse);
            if (source_y >= global_img_height) source_y = (int)global_img_height - 1;
            if (!render_bmp_row(left, y, 0, width, source_y, dither_mode, row & 1, filter)) break;
            if (display_mode->layout == VGA_TEXT) {
                used = 0;
                for (int x = 0; x < width; ++x) used |= 1U << bmp_rendered_row[x];
            }
            write_image_row(dest_x, screen_y, bmp_rendered_row, width);
        }
        end_scanline_picture(row == height);
        if (row == height) return;
    }
    if (scanline_dirty && image_palette_colors == 16) {
        scanline_dirty = 0;
        apply_hardware_palette(16);
    }

    if (dither_mode && image_palette_colors != 16 && bmp_indexed_source) release_bmp_indexed_source();
    if (!filter && !dither_mode && !bmp_indexed_attempted && bmp_canvas) release_bmp_canvas();
    if (!filter && !dither_mode) prepare_bmp_indexed_source();

    int cached = prepare_bmp_canvas(left, top, width, height, image_width, image_height,
                                    zoom, dither_mode, filter);
    float inverse_zoom = 1.0f / zoom;
    if (!cached) prepare_bmp_columns(left, width, inverse_zoom, dither_mode);

    int start_y = image_view_top();
    int end_y = image_view_bottom();
    int previous_y = -1;
    for (int screen_y = start_y; screen_y < end_y; ++screen_y) {
        poll_redraw_notice();
        int y = logical_image_row(screen_y - start_y) + pan_y;
        if (y < top || y - top >= height) continue;

        ScreenBuffer source = bmp_rendered_row;
        if (cached) {
            int slot = (bmp_canvas_first_row + y - bmp_canvas_y) % bmp_canvas_height;
            unsigned long offset = (unsigned long)slot * bmp_canvas_width;
            source = bmp_canvas + offset + (left - bmp_canvas_x);
        } else {
            int source_y = (int)(y * inverse_zoom);
            // Without dithering, adjacent enlarged rows may share the same source pixels.
            int row_key = filter || dither_mode ? y : source_y;
            if (row_key != previous_y) {
                if (!render_bmp_row(left, y, 0, width, source_y, dither_mode, (y - top) & 1, filter)) return;
                previous_y = row_key;
            }
        }
        write_image_row(dest_x, screen_y, source, width);
    }
}
#ifdef __TURBOC__
#pragma codeseg PVSET_TEXT
static unsigned char far scroll_row[4096];
#else
static unsigned char scroll_row[4096];
#endif

static int scroll_view_supported() {
    return display_mode->layout != VGA_TEXT && display_mode->height == display_mode->image_height;
}

static void read_view_row(int x, int y, int width) {
    if (is_banked_mode()) {
        int bytes = banked_bytes_per_pixel();
        banked_transfer((unsigned long)y * vbe_display.pitch + (unsigned long)x * bytes,
                        scroll_row, width * bytes, 1);
    } else if (uses_packed_framebuffer()) {
        ScreenBuffer row = screen_buffer + (unsigned long)y * (SCREEN_WIDTH / 2);
        for (int i = 0; i < width; ++i) {
            unsigned char pair = row[(x + i) / 2];
            scroll_row[i] = ((x + i) & 1) ? (pair & 15) : (pair >> 4);
        }
    } else {
        copy_screen((ScreenBuffer)scroll_row, screen_buffer + (unsigned long)y * SCREEN_WIDTH + x, width, 1);
    }
}

// What the last full or scrolled picture draw showed, so a pan can reuse it.
static int drawn_pan_x, drawn_pan_y, drawn_dither, drawn_full_screen;
static float drawn_zoom;
static ImageSampling drawn_sampling;
static const DisplayMode *drawn_display;

static void remember_drawn_view(int pan_x, int pan_y, float zoom, int dither, ImageSampling sampling) {
    drawn_view_valid = !scanline_ready;
    drawn_pan_x = pan_x; drawn_pan_y = pan_y; drawn_zoom = zoom;
    drawn_dither = dither; drawn_sampling = sampling;
    drawn_display = display_mode; drawn_full_screen = full_screen_view;
}

// True if the screen still shows the same picture view, only panned by a small step.
static int can_scroll_view(int pan_x, int pan_y, float zoom, int dither, ImageSampling sampling) {
    if (scanline_enabled() && !scanline_preview) return 0; // each row has its own palette
    return drawn_view_valid && drawn_display == display_mode && drawn_full_screen == full_screen_view &&
           drawn_zoom == zoom && drawn_dither == dither && drawn_sampling == sampling &&
           scroll_view_supported() &&
           abs(pan_x - drawn_pan_x) * 2 <= image_view_width() &&
           abs(pan_y - drawn_pan_y) * 2 <= image_view_bottom() - image_view_top();
}

// The main loop slides only on banked modes or with the whole picture in RAM.
static int can_slide_view(int pan_x, int pan_y, float zoom, int dither, ImageSampling sampling) {
    return (is_banked_mode() || background_buffer) && can_scroll_view(pan_x, pan_y, zoom, dither, sampling);
}

static const unsigned long arrow_settle_ticks = 14; // 0.8 s after the last arrow key

// Panning: move the picture already on screen by (dx, dy) picture pixels, then
// draw only the strips that came into view. Returns 0 if a full redraw is needed.
static int scroll_view(int dx, int dy, int pan_x, int pan_y, float zoom, int dither, ImageSampling sampling) {
    int x0 = image_view_left(), view_width = image_view_width();
    int y0 = image_view_top(), y1 = image_view_bottom();
    int bytes = is_banked_mode() ? banked_bytes_per_pixel() : 1;
    int keep = view_width - abs(dx);
    if (!scroll_view_supported() || abs(dx) * 2 > view_width || abs(dy) * 2 > y1 - y0 ||
        (unsigned long)keep * bytes > sizeof(scroll_row)) return 0;

    int from_x = x0 + (dx > 0 ? dx : 0);
    int to_x = x0 + (dx < 0 ? -dx : 0);
    if (dy >= 0) {
        for (int y = y0; y + dy < y1; ++y) {
            read_view_row(from_x, y + dy, keep);
            write_image_row(to_x, y, (ScreenBuffer)scroll_row, keep);
        }
    } else {
        for (int y = y1 - 1; y + dy >= y0; --y) {
            read_view_row(from_x, y + dy, keep);
            write_image_row(to_x, y, (ScreenBuffer)scroll_row, keep);
        }
    }

    draw_clipped = 1;
    if (dy) {
        draw_clip_left = x0;
        draw_clip_right = x0 + view_width;
        draw_clip_top = dy > 0 ? y1 - dy : y0;
        draw_clip_bottom = dy > 0 ? y1 : y0 - dy;
        draw_image(pan_x, pan_y, zoom, dither, sampling);
    }
    if (dx) {
        draw_clip_left = dx > 0 ? x0 + view_width - dx : x0;
        draw_clip_right = dx > 0 ? x0 + view_width : x0 - dx;
        draw_clip_top = y0;
        draw_clip_bottom = y1;
        draw_image(pan_x, pan_y, zoom, dither, sampling);
    }
    draw_clipped = 0;
    return 1;
}
#ifdef __TURBOC__
#pragma codeseg PICVIEW_TEXT
#endif

void clamp_panning(int *px, int *py, float zoom) {
    int scaled_w = scaled_image_extent(global_img_width, zoom);
    int scaled_h = scaled_image_extent(global_img_height, zoom);
    int max_px = scaled_w - image_view_width();
    int max_py = scaled_h - image_view_height();

    if (max_px < 0) *px = max_px / 2;
    else { if (*px < 0) *px = 0; if (*px > max_px) *px = max_px; }

    if (max_py < 0) *py = max_py / 2;
    else { if (*py < 0) *py = 0; if (*py > max_py) *py = max_py; }
}

void set_custom_16_palette() {
    // 1. Reprogram the Attribute Controller (ATC) to map 0-15 straight to DAC 0-15
    inportb(0x3DA); // Read status port to reset the ATC flip-flop
    for(int i = 0; i < 16; i++) {
        outportb(0x3C0, i);     // Point to ATC Palette Register 'i'
        outportb(0x3C0, i);     // Tell it to use DAC Index 'i'
    }
    outportb(0x3C0, 0x20);      // Turn the screen back on!

    // 2. Write to the standard VGA DAC just like 256-color mode!
    outportb(0x3C8, 0); 
    for(int level = 0; level < 16; level++) {
        // Let's generate a perfectly smooth 16-shade Grayscale palette!
        int shade = (level * 63) / 15; // 63 is the max brightness for VGA
        outportb(0x3C9, shade); // Red
        outportb(0x3C9, shade); // Green
        outportb(0x3C9, shade); // Blue
    }
}

static float image_fit_zoom() {
    if (global_img_width <= 0 || global_img_height <= 0) return 0.25f;

    float zoom_x = (float)image_view_width() / global_img_width;
    float zoom_y = (float)image_view_height() / global_img_height;
    float fit = zoom_x < zoom_y ? zoom_x : zoom_y;
    return fit < 1.0f ? fit : 1.0f;
}

static void zoom_at_pointer(float &zoom, float target, int &pan_x, int &pan_y) {
    int x = mouse_x - image_view_left();
    int y = mouse_y - image_view_top();
    if (x < 0 || x >= image_view_width() || y < 0 || mouse_y >= image_view_bottom()) {
        x = image_view_width() / 2;
        y = (image_view_bottom() - image_view_top()) / 2;
    }
    y = logical_image_row(y);
    float ratio = target / zoom;
    pan_x = (int)((pan_x + x) * ratio - x + 0.5f);
    pan_y = (int)((pan_y + y) * ratio - y + 0.5f);
    zoom = target;
}

static int switch_display_mode(int mode) {
    if (!display_mode_available(mode)) return 0;
    const DisplayMode *previous = display_mode;
    display_mode = &display_modes[mode];
    SCREEN_HEIGHT = framebuffer_height();
    if (display_mode->layout == previous->layout && display_mode->width == previous->width &&
        display_mode->height == previous->height) return 1;

    release_bmp_canvas();
    release_bmp_indexed_source();
    if (pointer_visible && uses_driver_cursor(previous)) hide_mouse();
    int success = set_custom_video_mode(1);
    if (!success) {
        display_mode = previous;
        set_custom_video_mode();
    }
    init_mouse();
    int colors = palette_color_count(*display_mode);
    if (image_palette_samples) {
        if (colors != image_palette_colors || image_palette_text != (display_mode->layout == VGA_TEXT)) {
            refresh_image_palette();
        }
        else apply_hardware_palette(colors);
    }
    if (pointer_visible && uses_driver_cursor(display_mode)) show_mouse();
    return success;
}

// View menu "A": the same width (or the nearest) in the next aspect that has one.
static int next_aspect_mode() {
    int current = (int)(display_mode - display_modes);
    int aspect = aspect_group(*display_mode);
    int depth = display_depth(*display_mode);
    for (int step = 1; step < 3; ++step) {
        int mode = settings_mode_for_aspect(current, (aspect + step) % 3, depth);
        if (mode != current && display_mode_available(mode)) return mode;
    }
    return current;
}

// View menu "W": the next wider picture in the same aspect, wrapping to the smallest.
static int next_width_mode() {
    int current = (int)(display_mode - display_modes);
    int list[settings_list_max];
    int aspect = display_mode->layout == VGA_TEXT ? 0 : aspect_group(*display_mode);
    int count = settings_resolution_list(aspect, list);
    int depth = display_mode->layout == VGA_TEXT ? 8 : display_depth(*display_mode);
    int first = 0;
    while (first < count && display_modes[list[first]].width <= display_mode->width) ++first;
    for (int step = 0; step < count; ++step) {
        int base = list[(first + step) % count];
        if (display_modes[base].width == display_mode->width) continue;
        int mode = mode_with_depth(base, depth);
        if (display_mode_available(mode)) return mode;
    }
    return current;
}

static int browsable_image(const char *name) {
    const char *extension = strrchr(name, '.');
    if (!extension) return 0;
    if (!stricmp(extension, ".bmp")) return 1;
    return is_compressed_image_extension(extension);
}

static const int browser_first_row = 9;
static const int browser_rows = 9;
static const int browser_limit = 512;

struct ImageBrowserEntry {
    char name[sizeof(((struct ffblk *)0)->ff_name)];
    unsigned char directory;
    unsigned long size;
};

enum BrowserField { BROWSER_LIST, BROWSER_NAME, BROWSER_SEARCH, BROWSER_ADDRESS };

struct ImageBrowserState {
    char name[sizeof(((struct ffblk *)0)->ff_name)];
    char search[40];
    char address[128];
    char history[20][128];
    int history_count, history_index;
    BrowserField field;
};

static int compare_browser_entries(const void *left, const void *right) {
    const ImageBrowserEntry *a = (const ImageBrowserEntry *)left;
    const ImageBrowserEntry *b = (const ImageBrowserEntry *)right;
    if (a->directory != b->directory) return b->directory - a->directory;
    return stricmp(a->name, b->name);
}

static int scan_image_directory(const char *directory, const char *search,
                                ImageBrowserEntry *entries, int *truncated) {
    char pattern[132];
    sprintf(pattern, "%s*.*", directory);
    int count = 0;
    int length = strlen(directory);
    *truncated = 0;

    struct ffblk entry;
    for (int done = findfirst(pattern, &entry, FA_DIREC); !done; done = findnext(&entry)) {
        int is_directory = (entry.ff_attrib & FA_DIREC) != 0;
        if (!strcmp(entry.ff_name, ".") || !strcmp(entry.ff_name, "..")) continue;
        if (!is_directory && !browsable_image(entry.ff_name)) continue;
        int matches = !*search;
        for (const char *name = entry.ff_name; *name && !matches; ++name) {
            matches = !strnicmp(name, search, strlen(search));
        }
        if (!matches) continue;
        if (length + strlen(entry.ff_name) + is_directory >= 128) continue;
        if (count == browser_limit) {
            *truncated = 1;
            continue;
        }
        strcpy(entries[count].name, entry.ff_name);
        entries[count].directory = is_directory;
        entries[count++].size = entry.ff_fsize;
    }
    qsort(entries, count, sizeof(*entries), compare_browser_entries);
    return count;
}

static const char *image_basename(const char *path) {
    const char *name = path;
    for (; *path; ++path) {
        if (*path == '\\' || *path == '/' || *path == ':') name = path + 1;
    }
    return name;
}

static void browser_text(unsigned char *frame, int row, int column, const char *text,
                         int color, int end = 80) {
    unsigned char *cell = frame + (row * 80 + column) * 2;
    for (; *text && column < end; ++text, ++column) {
        *cell++ = *text;
        *cell++ = color;
    }
}

static void draw_image_browser(unsigned char *frame, const char *directory,
                               const ImageBrowserEntry *entries,
                               const ImageBrowserState &state, int count, int selected, int top,
                               const char *status, int mouse, int mouse_col, int mouse_row) {
    if (!setting_hover_effects) mouse_col = mouse_row = -1;
    // Note16's 80-column Open File frame, using its default CP437 glyphs and colors.
    static const char *layout[25] = {
        "\332\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\302\304\304\304\277",
        "\263                                                                          \263 X \263",
        "\303\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\301\304\304\304\264",
        "\263 \332\304\304\277 \332\304\304\277 \332\304\277 \332\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\277 \332\304\304\304\304\304\304\304\304\304\304\304\304\304\304\277 \263",
        "\263 \263\021\304\263 \263\304\020\263 \263\036\263 \263                                           \263 \263              \263 \263",
        "\263 \300\304\304\331 \300\304\304\331 \300\304\331 \300\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\331 \300\304\304\304\304\304\304\304\304\304\304\304\304\304\304\331 \263",
        "\263 \332\304\304\304\304\304\304\304\304\304\304\304\277 \332\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\302\304\304\304\304\304\304\304\304\302\304\304\304\304\304\304\302\304\277 \263",
        "\263 \263  Jump to  \263 \263 Title                                    \263  Type  \263 Size \263\036\263 \263",
        "\263 \303\304\304\304\304\304\304\304\304\304\304\304\264 \303\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\305\304\304\304\304\304\304\304\304\305\304\304\304\304\304\304\305\304\264 \263",
        "\263 \263    C:     \263 \263                                          \263        \263      \263 \263 \263",
        "\263 \263    D:     \263 \263                                          \263        \263      \263 \263 \263",
        "\263 \263    E:     \263 \263                                          \263        \263      \263 \263 \263",
        "\263 \263    F:     \263 \263                                          \263        \263      \263 \263 \263",
        "\263 \263    G:     \263 \263                                          \263        \263      \263 \263 \263",
        "\263 \263    H:     \263 \263                                          \263        \263      \263 \263 \263",
        "\263 \263    I:     \263 \263                                          \263        \263      \263 \263 \263",
        "\263 \263    J:     \263 \263                                          \263        \263      \263 \263 \263",
        "\263 \263           \263 \263                                          \263        \263      \263\037\263 \263",
        "\263 \300\304\304\304\304\304\304\304\304\304\304\304\331 \300\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\301\304\304\304\304\304\304\304\304\301\304\304\304\304\304\304\301\304\331 \263",
        "\263               \332\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\277 \332\304\304\304\304\304\304\277 \332\304\304\304\304\304\304\277 \263",
        "\263   File Name:  \263                                          \263 \263  Ok  \263 \263Cancel\263 \263",
        "\263               \300\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\331 \300\304\304\304\304\304\304\331 \300\304\304\304\304\304\304\331 \263",
        "\303\304\304\304\304\304\304\304\304\304\304\304\302\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\264",
        "\263           \263                                                                  \263",
        "\300\304\304\304\304\304\304\304\304\304\304\304\301\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\304\331",
    };
    const unsigned size = 80 * 25 * 2;
    for (int row = 0; row < 25; ++row) {
        browser_text(frame, row, 0, layout[row], 0x07);
    }
    browser_text(frame, 1, 2, status == loading_text ? loading_text : window_title, 0x07, 75);
    const char *address = state.field == BROWSER_ADDRESS ? state.address : directory;
    if (state.field == BROWSER_ADDRESS && strlen(address) >= 42) address += strlen(address) - 41;
    if (strlen(address) > 42) {
        browser_text(frame, 4, 18, address, 0x07, 57);
        browser_text(frame, 4, 57, "...", 0x07);
    } else browser_text(frame, 4, 18, address, 0x07, 60);
    const char *search = state.search;
    if (strlen(search) >= 12) search += strlen(search) - (state.field == BROWSER_SEARCH ? 11 : 12);
    if (!*search && state.field != BROWSER_SEARCH) search = "Search here";
    browser_text(frame, 4, 64, search, 0x07, 76);
    int thumb = count > browser_rows ? (browser_rows - 1) * (browser_rows - 1) / count : browser_rows - 1;
    if (thumb < 1) thumb = 1;
    int thumb_top = count > browser_rows ? (long)top * (browser_rows - 1 - thumb) / (count - browser_rows) : 0;
    for (int track = 0; track < browser_rows - 1; ++track) {
        if (track >= thumb_top && track < thumb_top + thumb) {
            browser_text(frame, browser_first_row + track, 76, " ", 0x70);
        }
    }
    for (int i = 0; i < browser_rows && top + i < count; ++i) {
        int index = top + i;
        int row = browser_first_row + i;
        int color = index == selected ? 0x1F : 0x07;
        for (int x = 17; x < 75; ++x) frame[(row * 80 + x) * 2 + 1] = color;
        const ImageBrowserEntry &entry = entries[index];
        const char *extension = strrchr(entry.name, '.');
        const char *type = entry.directory ? "Folder" : !stricmp(extension, ".bmp") ? "BMP" :
                           !stricmp(extension, ".png") ? "PNG" : "JPEG";
        browser_text(frame, row, 18, entry.name, color, 58);
        browser_text(frame, row, 61, type, color, 68);
        if (!entry.directory) {
            char formatted[16];
            unsigned long kb = entry.size / 1024;
            if (!kb && entry.size) kb = 1;
            if (kb > 999) sprintf(formatted, "%luMB", kb < 1024 ? 1UL : kb / 1024);
            else sprintf(formatted, "%luKB", kb);
            browser_text(frame, row, 70, formatted, color, 75);
        }
    }
    browser_text(frame, 20, 17, state.name, 0x07, 59);
    browser_text(frame, 23, 2, "Open File", 0x07);
    if (status != loading_text) browser_text(frame, 23, 14, status, 0x07, 76);
    if (mouse_row == 1 && mouse_col >= 76 && mouse_col < 79) browser_text(frame, 1, 76, " X ", 0x4F);
    if (mouse_row == 20 && mouse_col >= 62 && mouse_col < 68) browser_text(frame, 20, 62, "  Ok  ", 0x1F);
    if (mouse_row == 20 && mouse_col >= 71 && mouse_col < 77) browser_text(frame, 20, 71, "Cancel", 0x1F);
    if (mouse_row == 4 && mouse_col >= 2 && mouse_col <= 5) browser_text(frame, 4, 3, "\021\304", 0x1F);
    if (mouse_row == 4 && mouse_col >= 7 && mouse_col <= 10) browser_text(frame, 4, 8, "\304\020", 0x1F);
    if (mouse_row == 4 && mouse_col >= 12 && mouse_col <= 14) browser_text(frame, 4, 13, "\036", 0x1F);
    if (mouse_col == 76 && (mouse_row == 7 || mouse_row == 17)) {
        browser_text(frame, mouse_row, 76, mouse_row == 7 ? "\036" : "\037", 0x1F);
    }
    if (state.field != BROWSER_LIST) {
        int row = state.field == BROWSER_NAME ? 20 : 4;
        int col = state.field == BROWSER_NAME ? 17 + strlen(state.name) :
                  state.field == BROWSER_SEARCH ? 64 + strlen(search) : 18 + strlen(address);
        frame[(row * 80 + col) * 2 + 1] = 0x70;
    }

    if (mouse) hide_mouse();
    copy_to_vram(frame, size, 0xB8000UL);
    if (mouse) show_mouse();
}

static void browser_parent_directory(char *directory) {
    int length = strlen(directory);
    if (length <= 3) return;
    directory[length - 1] = '\0';
    strrchr(directory, '\\')[1] = '\0';
}

static int browser_drive_available(int drive) {
    BiosRegs r;
    memset(&r, 0, sizeof(r));
    r.x.ax = 0x3600;
    r.x.dx = drive;
    bios_interrupt(0x21, &r);
    return r.x.ax != 0xFFFF;
}

static int browser_set_address(char *directory, char *address) {
    int length = strlen(address);
    if (length < 3 || address[1] != ':' || (address[2] != '\\' && address[2] != '/')) return 0;
    for (int i = 2; i < length; ++i) if (address[i] == '/') address[i] = '\\';
    while (length > 3 && address[length - 1] == '\\') address[--length] = '\0';
    if (length >= 127) return 0;
    if (length == 3) {
        int drive = toupper(address[0]) - 'A' + 1;
        if (drive < 1 || drive > 26 || !browser_drive_available(drive)) return 0;
    } else {
        struct ffblk found;
        if (strpbrk(address, "*?") || findfirst(address, &found, FA_DIREC) ||
            !(found.ff_attrib & FA_DIREC)) return 0;
    }
    strcpy(directory, address);
    if (length > 3) strcat(directory, "\\");
    return 1;
}

static int select_image_file(char *directory, const char *initial_name, char *result) {
    ImageBrowserEntry *entries = (ImageBrowserEntry *)malloc(browser_limit * sizeof(*entries));
    if (!entries) return 0;
    unsigned char *frame = (unsigned char *)malloc(80 * 25 * 2);
    ImageBrowserState *browser = (ImageBrowserState *)calloc(1, sizeof(ImageBrowserState));
    if (!frame || !browser) {
        free(entries);
        free(frame);
        free(browser);
        return 0;
    }
    ImageBrowserState &state = *browser;

    BiosRegs r;
    memset(&r, 0, sizeof(r));
    r.x.ax = 0x0100;
    r.x.cx = 0x2000;
    bios_interrupt(0x10, &r);
    memset(&r, 0, sizeof(r));
    bios_interrupt(0x33, &r);
    int mouse = r.x.ax == 0xFFFF;
    int was_down = 1;
    if (mouse) {
        install_text_arrow();
        memset(&r, 0, sizeof(r));
        r.x.ax = 0x000A;
        r.x.cx = 0xF000;
        r.x.dx = 0x0F00 | text_cursor_char;
        bios_interrupt(0x33, &r);
        show_mouse();
    }

    int loaded = 0, rescan = 1, dirty = 1, choose_drive = 0;
    int count = 0, selected = 0, top = 0, truncated = 0;
    int mouse_col = -1, mouse_row = -1;
    const char *status = "";
    for (;;) {
        if (rescan) {
            if (!state.history_count || stricmp(directory, state.history[state.history_index])) {
                state.history_count = state.history_index + 1;
                if (state.history_count == 20) {
                    memmove(state.history, state.history + 1, 19 * sizeof(state.history[0]));
                    --state.history_count;
                }
                state.history_index = state.history_count++;
                strcpy(state.history[state.history_index], directory);
            }
            count = scan_image_directory(directory, state.search, entries, &truncated);
            selected = top = 0;
            if (initial_name) {
                for (int i = 0; i < count; ++i) {
                    if (!stricmp(initial_name, entries[i].name)) { selected = i; break; }
                }
                initial_name = NULL;
            }
            if (selected >= browser_rows) top = selected - browser_rows + 1;
            if (state.field != BROWSER_NAME) {
                strcpy(state.name, count && !entries[selected].directory ? entries[selected].name : "");
            }
            status = truncated ? "Only the first 512 entries are shown." :
                     !count ? "No matching images or folders." :
                     state.field == BROWSER_SEARCH ? "Searching..." : "Ready to select file...";
            rescan = 0;
            dirty = 1;
        }
        if (dirty) {
            draw_image_browser(frame, directory, entries, state, count, selected, top,
                               status, mouse, mouse_col, mouse_row);
            dirty = 0;
        }

        int key = -1;
        if (kbhit()) {
            key = getch();
            if (key == 0 || key == 224) key = 256 + getch();
        }
        if (mouse) {
            memset(&r, 0, sizeof(r));
            r.x.ax = 3;
            bios_interrupt(0x33, &r);
            int down = r.x.bx & 1;
            int x = r.x.cx / 8;
            int y = r.x.dx / 8;
            if (x != mouse_col || y != mouse_row) {
                mouse_col = x;
                mouse_row = y;
                if (setting_hover_effects) dirty = 1;
            }
            if (down && !was_down) {
                if ((y == 1 && x >= 76 && x < 79) || (y == 20 && x >= 71 && x < 77)) {
                    key = KEY_ESC;
                    state.field = BROWSER_LIST;
                } else if (y == 20 && x >= 62 && x < 68) {
                    state.field = BROWSER_LIST;
                    key = 13;
                } else if (y == 20 && x >= 17 && x < 59) {
                    state.field = BROWSER_NAME;
                } else if (y == 4 && x >= 2 && x <= 10) {
                    int next = state.history_index + (x <= 5 ? -1 : 1);
                    if (next >= 0 && next < state.history_count) {
                        state.history_index = next;
                        strcpy(directory, state.history[next]);
                        state.search[0] = '\0';
                        state.field = BROWSER_LIST;
                        rescan = 1;
                    }
                } else if (y == 4 && x >= 12 && x <= 14) {
                    state.field = BROWSER_LIST;
                    key = 8;
                } else if (y == 4 && x >= 18 && x < 60) {
                    state.field = BROWSER_ADDRESS;
                    strcpy(state.address, directory);
                    status = "Editing address...";
                } else if (y == 4 && x >= 63 && x < 77) {
                    state.field = BROWSER_SEARCH;
                    status = "Searching...";
                } else if (x >= 2 && x <= 12 && y >= browser_first_row && y < browser_first_row + 8) {
                    int drive = y - browser_first_row + 3;
                    if (browser_drive_available(drive)) {
                        sprintf(directory, "%c:\\", 'A' + drive - 1);
                        state.search[0] = '\0';
                        state.field = BROWSER_LIST;
                        rescan = 1;
                    } else status = "Drive unavailable.";
                } else if (x == 76 && count > browser_rows) {
                    int last = count - browser_rows;
                    if (y == 7 && top > 0) --top;
                    else if (y == 17 && top < last) ++top;
                    else if (y >= browser_first_row && y < 17) {
                        top = (long)(y - browser_first_row) * last / (browser_rows - 2);
                    }
                } else if (!choose_drive && x >= 17 && x < 75 &&
                           y >= browser_first_row && y < browser_first_row + browser_rows) {
                    int index = top + y - browser_first_row;
                    if (index < count) {
                        selected = index;
                        if (entries[index].directory) {
                            state.name[0] = '\0';
                            state.field = BROWSER_LIST;
                            key = 13;
                        } else {
                            strcpy(state.name, entries[index].name);
                            state.field = BROWSER_NAME;
                        }
                    }
                }
                dirty = 1;
            }
            was_down = down;
        }

        if (key < 0) continue;
        if (choose_drive) {
            if (key >= 'a' && key <= 'z') key -= 'a' - 'A';
            if (key >= 'A' && key <= 'Z' && browser_drive_available(key - 'A' + 1)) {
                sprintf(directory, "%c:\\", key);
                state.search[0] = '\0';
                rescan = 1;
                status = "";
            } else {
                status = key == KEY_ESC ? "" : "Drive unavailable.";
            }
            choose_drive = 0;
            dirty = 1;
            continue;
        }

        if (key == KEY_ESC) {
            if (state.field == BROWSER_LIST) break;
            state.field = BROWSER_LIST;
            status = "Ready to select file...";
        } else if (key == 9) {
            state.field = (BrowserField)((state.field + 1) % 4);
            if (state.field == BROWSER_ADDRESS) strcpy(state.address, directory);
        } else if (key == 13 && state.field == BROWSER_ADDRESS) {
            if (browser_set_address(directory, state.address)) {
                state.field = BROWSER_LIST;
                state.search[0] = '\0';
                rescan = 1;
            } else status = "Folder unavailable.";
        } else if (key == 13 && state.field == BROWSER_SEARCH) {
            state.field = BROWSER_LIST;
            status = count ? "Ready to select file..." : "No matching images or folders.";
        } else if (state.field != BROWSER_LIST && (key == 8 || (key >= 32 && key < 127))) {
            char *field = state.field == BROWSER_NAME ? state.name :
                          state.field == BROWSER_SEARCH ? state.search : state.address;
            int capacity = state.field == BROWSER_NAME ? sizeof(state.name) :
                           state.field == BROWSER_SEARCH ? sizeof(state.search) : sizeof(state.address);
            int length = strlen(field);
            if (key == 8 && length > 0) field[length - 1] = '\0';
            else if (key != 8 && length + 1 < capacity) {
                field[length] = (char)key;
                field[length + 1] = '\0';
            }
            if (state.field == BROWSER_SEARCH) rescan = 1;
        } else if (key == 'd' || key == 'D') {
            choose_drive = 1;
            status = "Press a drive letter, or Esc to cancel.";
        } else if (key == 8 || key == 256 + KEY_LEFT) {
            browser_parent_directory(directory);
            state.search[0] = '\0';
            state.field = BROWSER_LIST;
            rescan = 1;
        } else if (key == 13) {
            if (!*state.name && count && entries[selected].directory) {
                strcat(directory, entries[selected].name);
                strcat(directory, "\\");
                state.search[0] = '\0';
                rescan = 1;
            } else if (*state.name && browsable_image(state.name) && !strpbrk(state.name, "\\/:*?") &&
                       strlen(directory) + strlen(state.name) < 128) {
                sprintf(result, "%s%s", directory, state.name);
                draw_image_browser(frame, directory, entries, state, count, selected, top,
                                   loading_text, mouse, mouse_col, mouse_row);
                if (load_image_to_ram(result)) {
                    loaded = 1;
                    break;
                }
                status = image_load_error;
            } else status = "Select a BMP, JPEG or PNG image.";
        } else if (count) {
            switch (key) {
                case 256 + KEY_UP: --selected; break;
                case 256 + KEY_DOWN: ++selected; break;
                case 256 + KEY_PAGE_UP: selected -= browser_rows; break;
                case 256 + KEY_PAGE_DOWN: selected += browser_rows; break;
                case 256 + 71: selected = 0; break;
                case 256 + 79: selected = count - 1; break;
            }
            if (selected < 0) selected = 0;
            if (selected >= count) selected = count - 1;
            if (selected < top) top = selected;
            if (selected >= top + browser_rows) top = selected - browser_rows + 1;
            state.field = BROWSER_LIST;
            strcpy(state.name, entries[selected].directory ? "" : entries[selected].name);
        }
        dirty = 1;
    }

    if (mouse) hide_mouse();
    free(frame);
    free(entries);
    free(browser);
    return loaded;
}

static void reset_folder_images();
static void scan_picture_folder(const char *current);

static int open_image_browser(char *current) {
    char directory[128];
#ifdef __TURBOC__
    if (!_fullpath(directory, current, sizeof(directory))) return 0;
#else
    char absolute[MAXPATH];
    _fixpath(current, absolute);
    if (strlen(absolute) >= sizeof(directory)) return 0;
    strcpy(directory, absolute);
#endif
    for (char *p = directory; *p; ++p) if (*p == '/') *p = '\\';
    char *name = strrchr(directory, '\\');
    if (!name) return 0;
    char initial_name[128];
    strcpy(initial_name, name + 1);
    name[1] = '\0';

    release_menu_underlay();
    if (pointer_visible && uses_driver_cursor(display_mode)) hide_mouse();
    set_text_mode();
    release_bmp_canvas();
    release_bmp_indexed_source();
    free_video_buffers();

    char candidate[128];
    int loaded = select_image_file(directory, initial_name, candidate);
    if (loaded) {
        strcpy(current, candidate);
        strcpy(window_title, image_basename(current));
        reset_folder_images();
        scan_picture_folder(current);
    }

    set_custom_video_mode();
    init_mouse();
    if (image_palette_samples) apply_hardware_palette(image_palette_colors);
    if (pointer_visible && uses_driver_cursor(display_mode)) show_mouse();
    return loaded;
}

struct FolderImage {
    char name[sizeof(((struct ffblk *)0)->ff_name)];
};

static FolderImage *folder_images = NULL;
static char folder_prefix[128];
static int folder_count = 0;
static int folder_scanned = 0;
static int folder_complete = 0;
static char browse_warning[80];

static int compare_folder_images(const void *a, const void *b) {
    return stricmp(((const FolderImage *)a)->name, ((const FolderImage *)b)->name);
}

static void reset_folder_images() {
    free(folder_images);
    folder_images = NULL;
    folder_count = 0;
    folder_scanned = 0;
    folder_complete = 0;
}

static void scan_picture_folder(const char *current) {
    unsigned prefix = image_basename(current) - current;
    if (folder_scanned && strlen(folder_prefix) == prefix && !strnicmp(folder_prefix, current, prefix)) return;
    reset_folder_images();
    memcpy(folder_prefix, current, prefix);
    folder_prefix[prefix] = '\0';
    folder_scanned = 1;
    folder_complete = 1;

    char pattern[132];
    sprintf(pattern, "%s*.*", folder_prefix);
    struct ffblk entry;
    unsigned capacity = 0;
    for (int done = findfirst(pattern, &entry, 0); !done; done = findnext(&entry)) {
        if (!browsable_image(entry.ff_name) || prefix + strlen(entry.ff_name) >= 128) continue;
        if ((unsigned)folder_count == capacity) {
            unsigned next = capacity ? capacity * 2U : 32U;
            if (next > 0xFFF0U / sizeof(FolderImage)) next = 0xFFF0U / sizeof(FolderImage);
            FolderImage *grown = next > capacity
                ? (FolderImage *)realloc(folder_images, next * sizeof(FolderImage)) : NULL;
            if (!grown) {
                free(folder_images);
                folder_images = NULL;
                folder_count = 0;
                folder_complete = 0;
                return;
            }
            folder_images = grown;
            capacity = next;
        }
        strcpy(folder_images[folder_count++].name, entry.ff_name);
    }
    if (folder_count > 1) qsort(folder_images, folder_count, sizeof(FolderImage), compare_folder_images);
}

static int folder_lower_bound(const char *name) {
    int left = 0, right = folder_count;
    while (left < right) {
        int middle = left + (right - left) / 2;
        if (stricmp(folder_images[middle].name, name) < 0) left = middle + 1;
        else right = middle;
    }
    return left;
}

static int find_adjacent_image(const char *current, int direction, char *result) {
    const char *name = current;
    for (const char *p = current; *p; ++p) {
        if (*p == '\\' || *p == '/' || *p == ':') name = p + 1;
    }
    unsigned prefix = name - current;
    char pattern[132];
    memcpy(pattern, current, prefix);
    strcpy(pattern + prefix, "*.*");

    char adjacent[128] = "";
    char wrap[128] = "";
    struct ffblk entry;
    for (int done = findfirst(pattern, &entry, 0); !done; done = findnext(&entry)) {
        const char *candidate = entry.ff_name;
        if (!browsable_image(candidate) || prefix + strlen(candidate) >= 128) continue;
        int order = stricmp(candidate, name);
        if (!order) continue;
        if (!*wrap || (direction > 0 ? stricmp(candidate, wrap) < 0 : stricmp(candidate, wrap) > 0)) {
            strcpy(wrap, candidate);
        }
        if (direction > 0 ? order > 0 : order < 0) {
            if (!*adjacent || (direction > 0 ? stricmp(candidate, adjacent) < 0
                                             : stricmp(candidate, adjacent) > 0)) {
                strcpy(adjacent, candidate);
            }
        }
    }
    if (!*wrap) return 0;
    memcpy(result, current, prefix);
    strcpy(result + prefix, *adjacent ? adjacent : wrap);
    return 1;
}

static int browse_image(char *current, int direction) {
    browse_warning[0] = '\0';
    scan_picture_folder(current);
    char candidate[128];
    int index = -1;
    if (folder_complete) {
        if (!folder_count) return 0;
        const char *name = image_basename(current);
        int position = folder_lower_bound(name);
        int found = position < folder_count && !stricmp(folder_images[position].name, name);
        if (found && folder_count == 1) return 0;
        index = (position + folder_count + (direction > 0 ? found : -1)) % folder_count;
        sprintf(candidate, "%s%s", folder_prefix, folder_images[index].name);
    } else if (!find_adjacent_image(current, direction, candidate)) {
        return 0;
    }

    if (!stricmp(candidate, current)) return 0;
    show_loading_notice();

    release_bmp_canvas();
    release_bmp_indexed_source();
#ifdef __TURBOC__
    // Free DOS memory for the decoder. The displayed picture stays in VRAM.
    free_video_buffers();
#endif
    char first[128];
    strcpy(first, candidate);
    int loaded = 0, skipped = 0;
    while (stricmp(candidate, current)) {
        if (load_image_to_ram(candidate)) {
            strcpy(current, candidate);
            strcpy(window_title, image_basename(current));
            loaded = 1;
            break;
        }
        ++skipped;
        if (skipped == 1) sprintf(browse_warning, "Skipped %.60s", image_basename(candidate));

        if (index >= 0) {
            index = (index + direction + folder_count) % folder_count;
            sprintf(candidate, "%s%s", folder_prefix, folder_images[index].name);
        } else {
            char next[128];
            if (!find_adjacent_image(candidate, direction, next)) break;
            strcpy(candidate, next);
        }
        if (!stricmp(candidate, first)) break;
    }
    if (skipped > 1) sprintf(browse_warning + strlen(browse_warning), " (+%d)", skipped - 1);
#ifdef __TURBOC__
    allocate_video_buffers();
#endif
    return loaded;
}

static const char *picture_format(const char *filename) {
    const char *extension = strrchr(image_basename(filename), '.');
    if (extension && !stricmp(extension, ".png")) return "PNG";
    if (extension && is_compressed_image_extension(extension)) return "JPEG";
    if (extension && !stricmp(extension, ".bmp")) return "BMP";
#ifdef __TURBOC__
    return "BMP";
#else
    return extension ? extension + 1 : "Image";
#endif
}

#ifdef __TURBOC__
// PICVIEW_TEXT is full: the pages, settings file and repaint code go here.
#pragma codeseg PVSKIN_TEXT
#endif
static void draw_picture_info(const char *filename) {
    char format[48], dimensions[48], position[48];
    sprintf(format, "Format  %.28s", picture_format(filename));
    sprintf(dimensions, "Original size  %ldx%ld", original_image_width(), original_image_height());
    int index = folder_lower_bound(image_basename(filename));
    if (folder_complete && index < folder_count && !stricmp(folder_images[index].name, image_basename(filename))) {
        sprintf(position, "Folder position  %d / %d", index + 1, folder_count);
    } else {
        strcpy(position, "Folder position unavailable");
    }

    if (display_mode->layout == VGA_TEXT || skin_on()) {
        int bottom = text_bottom_row();
        for (int row = 0; row <= bottom; ++row) text_fill(0, row, text_columns(), ' ');
        text_frame(0);
        text_print(2, text_title_row, "Image Info");
        text_print(2, 4, image_basename(filename), 7, text_columns() - 2);
        int step = bottom < 16 ? 1 : 2; // the 320-pixel screens have few rows
        text_print(2, 4 + step, format);
        text_print(2, 4 + 2 * step, dimensions);
        text_print(2, 4 + 3 * step, position);
        draw_text_settings_button(text_columns() - 10, " Back ", 1);
        text_print(text_columns() - 10, bottom - 2, " Back ", TEXT_HIGHLIGHT);
        if (skin_on()) draw_cells(0, 0, text_columns(), bottom + 1);
    } else {
        int width = ui_width();
        draw_ui_rectangle(0, 0, width, ui_height(), LIGHT_GREY);
        fill_ui_rectangle(0, 15, width, 1, LIGHT_GREY);
        draw_ui_text(8, 4, "Image Info");
        draw_ui_text(10, 26, image_basename(filename), width - 10);
        draw_ui_text(10, 44, format);
        draw_ui_text(10, 60, dimensions);
        draw_ui_text(10, 76, position);
        draw_settings_button(width - 58, ui_height() - 21, "Back");
    }
}

static int picture_info_back_at(int x, int y) {
    if (display_mode->layout == VGA_TEXT || skin_on()) {
        return text_settings_button_hit(cell_mouse_x(), cell_mouse_y(), text_columns() - 10, " Back ");
    }
    x /= ui_scale();
    y /= ui_scale();
    return x >= ui_width() - 58 && x < ui_width() - 8 &&
           y >= ui_height() - 21 && y < ui_height() - 21 + settings_button_height;
}

static void draw_browse_warning(int paused) {
    if (!*browse_warning) return;
    if (display_mode->layout == VGA_TEXT) {
        int row = image_view_bottom() / 2 - (paused ? 2 : 1);
        text_fill(1, row, SCREEN_WIDTH - 2, ' ');
        text_print(2, row, browse_warning, 7, SCREEN_WIDTH - 2);
    } else if (skin_on()) {
        int left = image_view_left(), y = image_view_bottom() - (paused ? 40 : 20);
        fill_rectangle(left, y, image_view_width(), 20, BLACK);
        draw_skin_text(left + 8, y + 2, browse_warning, LIGHT_GREY, SCREEN_WIDTH - left - 8);
    } else {
        int y = image_view_bottom() / ui_scale() - (paused ? 30 : 13);
        fill_ui_rectangle(1, y, ui_width() - 2, 13, BLACK);
        draw_ui_text(5, y + 2, browse_warning, ui_width() - 5);
    }
}

#ifdef __TURBOC__
static const char config_name[] = "PICVIEW.CFG";
static char config_path[128] = "PICVIEW.CFG";
#else
static const char config_name[] = "PICVW32.CFG";
static char config_path[128] = "PICVW32.CFG";
#endif

static void set_config_path(const char *program) {
#ifdef __TURBOC__
    char path[128];
    if (!_fullpath(path, program, sizeof(path))) return;
#else
    char path[MAXPATH];
    _fixpath(program, path);
#endif
    for (char *p = path; *p; ++p) if (*p == '/') *p = '\\';
    char *name = strrchr(path, '\\');
    if (!name) return;
    int prefix = name + 1 - path;
    if (prefix + sizeof(config_name) > sizeof(config_path)) return;
    memcpy(config_path, path, prefix);
    strcpy(config_path + prefix, config_name);
}

static void config_sibling(char *path, const char *extension) {
    strcpy(path, config_path);
    strcpy(path + strlen(path) - 3, extension);
}

static int read_display_defaults(int *dither_mode) {
    FILE *file = fopen(config_path, "rt");
    if (!file) {
        char backup[128];
        config_sibling(backup, "CBK");
        file = fopen(backup, "rt");
    }
    if (!file) return 0;

    char version[9], extra;
    long mode, dither, seconds = slide_seconds, hover = setting_hover_effects, scanline = 0, skin = 0;
    int valid = fscanf(file, "%8s %ld %ld", version, &mode, &dither) == 3;
    if (valid && (!strcmp(version, "PICVIEW4") || !strcmp(version, "PICVIEW5"))) {
        valid = fscanf(file, " %ld %ld %ld", &seconds, &hover, &scanline) == 3 &&
                (hover == 0 || hover == 1) && (scanline == 0 || scanline == 1);
        if (valid && version[7] == '5') valid = fscanf(file, " %ld", &skin) == 1 && (skin == 0 || skin == 1);
    } else if (valid && !strcmp(version, "PICVIEW3")) {
        valid = fscanf(file, " %ld %ld", &seconds, &hover) == 2 && (hover == 0 || hover == 1);
    } else if (valid && !strcmp(version, "PICVIEW2")) {
        valid = fscanf(file, " %ld", &seconds) == 1;
    } else if (valid) {
        valid = !strcmp(version, "PICVIEW1");
    }
    if (valid && fscanf(file, " %c", &extra) == 1) valid = 0;
    fclose(file);
    if (!valid || mode < 0 || mode >= mode_count || dither < 0 || dither > 2) return 0;
    if (seconds >= minimum_slide_seconds && seconds <= maximum_slide_seconds) slide_seconds = (int)seconds;
    setting_hover_effects = (int)hover;
    scanline_palette = (int)scanline;
    ui_skin = (int)skin;
    *dither_mode = (int)dither;
    return (int)mode;
}

// The settings are one fixed-size 40-byte record written over the existing
// file in place: no temporary file, no renames, no deletes, and the file
// never changes size. Only the first save creates the file. Every extra
// directory change was a chance for the 486's root-folder damage (#5, #6).
static const int config_record_size = 40;

static int save_display_defaults(int mode, int dither_mode) {
    char record[64];
    int length = sprintf(record, "PICVIEW5 %d %d %d %d %d %d", mode, dither_mode, slide_seconds,
                         setting_hover_effects, scanline_palette, ui_skin);
    if (length < 0 || length > config_record_size - 1) return 0;
    while (length < config_record_size - 1) record[length++] = ' ';
    record[length++] = '\n';

    FILE *file = fopen(config_path, "r+b");
    if (!file) file = fopen(config_path, "wb");
    if (!file) return 0;
    int ok = fwrite(record, 1, length, file) == (size_t)length;
    if (fclose(file)) ok = 0;
    return ok;
}

static const int display_test_seconds = 10;

static void restore_background_cursor_rows(int y) {
    if (!background_buffer || y < 0 || y >= SCREEN_HEIGHT) return;
    int rows = SCREEN_HEIGHT - y;
    if (rows > 12) rows = 12;
    unsigned long offset = (unsigned long)y * SCREEN_WIDTH;
    copy_screen(screen_buffer + offset, background_buffer + offset, SCREEN_WIDTH, rows);
}

static void present_graphics_region(const MenuBounds &box, int sync) {
    int scale = ui_scale();
    int x = box.x * scale;
    int y = box.y * scale;
    int width = box.width * scale;
    int height = box.height * scale;
    if (is_banked_mode()) {
        filter_banked_stretch(x, y, width, height);
        return;
    }
    if (background_buffer) {
        unsigned long row = (unsigned long)y * SCREEN_WIDTH;
        copy_screen(background_buffer + row, screen_buffer + row, SCREEN_WIDTH, height);
    }
    int left = x, right = x + width;
    if (display_mode->layout != VGA_CHAINED_256) {
        left &= ~7;
        right = (right + 7) & ~7;
        if (right > SCREEN_WIDTH) right = SCREEN_WIDTH;
    }
    blit_screen_rows(y, y + height, mode_x_visible_page, left, right, sync);
}

static void present_text_span(int x, int y, int width) {
    unsigned cell = (unsigned)y * SCREEN_WIDTH + x;
    copy_to_vram(text_cells + cell, width * 2, 0xB8000UL + 2UL * cell);
}

static void repaint_frame_button(int button, UiMenu menu, int sync) {
    if (button == FRAME_NONE) return;
    if (display_mode->layout == VGA_TEXT) {
        MenuBounds box = text_button_bounds(button);
        draw_text_button(button, menu);
        present_text_span(box.x, box.y, box.width);
    } else {
        draw_graphics_button(button);
        present_graphics_region(graphics_button_bounds(button), sync);
    }
}

static void repaint_menu_item(UiMenu menu, int row, int dither_mode, int sync) {
    if (row < 0) return;
    int count;
    const UiItem *items = menu_items(menu, &count);
    if (row >= count) return;
    if (display_mode->layout == VGA_TEXT) {
        draw_text_menu_item(menu, row, items[row], dither_mode);
        present_text_span(text_menu_left(menu) + 1, text_menu_top + row, text_menu_width(menu) - 2);
    } else {
        draw_graphics_menu_item(menu, row, items[row], dither_mode);
        present_graphics_region(graphics_menu_item_bounds(menu, row), sync);
    }
}

static int settings_control_at_mouse() {
    if (!setting_hover_effects) return -1;
    for (int i = 0; i < settings_control_count; ++i) {
        if (button_contains(settings_controls[i], settings_mouse_x, settings_mouse_y)) return i;
    }
    return -1;
}

static void repaint_settings_control(int control, int selected, int depth, int dither,
                                     const char *message, int seconds, int saving, int sync) {
    if (control < 0) return;
    MenuBounds box = settings_controls[control];
    if (display_mode->layout == VGA_TEXT) {
        draw_text_settings(selected, depth, dither, message, seconds, saving);
        for (int row = 0; row < box.height; ++row) present_text_span(box.x, box.y + row, box.width);
        return;
    }

    if (settings_in_cells()) {
        draw_text_settings(selected, depth, dither, message, seconds, saving);
        MenuBounds pixels = {cell_left() + 8 * box.x, cell_top() + 16 * box.y, 8 * box.width, 16 * box.height};
        fill_rectangle(pixels.x, pixels.y, pixels.width, pixels.height, BLACK);
        draw_cells(box.x, box.y, box.width, box.height);
        present_graphics_region(pixels, sync);
        return;
    }

    int scale = ui_scale();
    settings_clip_left = box.x * scale;
    settings_clip_top = box.y * scale;
    settings_clip_right = (box.x + box.width) * scale;
    settings_clip_bottom = (box.y + box.height) * scale;
    settings_clip_active = 1;
    fill_ui_rectangle(box.x, box.y, box.width, box.height, BLACK);
    if (seconds > 0) draw_display_confirmation(seconds, saving);
    else draw_display_settings(selected, depth, dither, message);
    settings_clip_active = 0;
    present_graphics_region(box, sync);
}

#ifdef __TURBOC__
// Keep the event loop in a separate 16-bit code segment.
#pragma codeseg PVMAIN_TEXT
#endif
// Move the view for an arrow key (scan code). Returns 0 for any other key.
static int pan_with_key(int key, int &pan_x, int &pan_y) {
    switch (key) {
        case KEY_UP:    pan_y -= 15; return 1;
        case KEY_DOWN:  pan_y += 15; return 1;
        case KEY_LEFT:  pan_x -= 15; return 1;
        case KEY_RIGHT: pan_x += 15; return 1;
    }
    return 0;
}

// Take every arrow key already waiting, so a held key never queues up redraws.
static void pan_with_waiting_keys(int &pan_x, int &pan_y) {
    while (kbhit()) {
        BiosRegs r;
        memset(&r, 0, sizeof(r));
        r.x.ax = 0x0100; // look at the next key without taking it
        bios_interrupt(0x16, &r);
        unsigned key = (unsigned)r.x.ax & 0xFFFF;
        if ((key & 0xFF) != 0 && (key & 0xFF) != 0xE0) return;
        if (!pan_with_key(key >> 8, pan_x, pan_y)) return;
        getch();
        getch();
    }
}

int main(int argc, char *argv[]) {
#ifdef __TURBOC__
    locate_image_decoder(argv[0]);
#endif
    int pan_x = 0, pan_y = 0;
    int running = 1, ch;
    int dither_mode = 0; 

    detect_display_modes();
    set_config_path(argv[0]);
    display_mode = &display_modes[read_display_defaults(&dither_mode)];

    // Usage: PICVIEW [image [mode]]
    if (argc > 2) {
        char *end;
        long mode = strtol(argv[2], &end, 10);
        if (end == argv[2] || *end || mode < 0 || mode >= mode_count) {
            fprintf(stderr, "Usage: PICVIEW [image [mode 0-%d]]\n", mode_count - 1);
            return 1;
        }
        display_mode = &display_modes[mode];
    }

    char current_filename[128];
    if (argc > 1) {
        // If the user typed "picview.exe photo.jpg", use "photo.jpg"
        strncpy(current_filename, argv[1], 127);
        current_filename[127] = '\0'; // Safety null-terminator
    } else {
        // Default fallback if they just type "picview.exe"
        strcpy(current_filename, "TEST.BMP"); 
    }
    
    // Create the dynamic string for the top UI bar
    strcpy(window_title, image_basename(current_filename));
    // ------------------------------------------
    
    if (!set_custom_video_mode(argc <= 2)) {
        int fallback = 0;
        while (fallback + 1 < mode_count && (!display_mode_available(fallback) ||
               display_modes[fallback].layout == VGA_TEXT)) ++fallback;
        display_mode = &display_modes[fallback];
        set_custom_video_mode();
    }
    init_mouse();

    if (pointer_visible && uses_driver_cursor(display_mode)) show_mouse();
    
    // ---> THESE WERE MISSING! Add them back right here: <---
    int mouse_click = 0, was_clicked = 0;
    // -------------------------------------------------------

    // ---> NEW DRAG TRACKING VARIABLES <---
    int is_dragging = 0;
    int drag_preview = 0;
    int arrow_preview = 0;          // the preview came from the arrow keys
    unsigned long arrow_ticks = 0;  // when that preview was last drawn
    int drag_start_x = 0, drag_start_y = 0;
    int pan_start_x = 0, pan_start_y = 0;
    // -------------------------------------

    int prev_mouse_x = -1, prev_mouse_y = -1;
    
    // We split the engine state into two flags!
    int image_needs_redraw = 1; 
    int mouse_needs_redraw = 1; 

    float zoom = 1.0f;

    UiMenu open_menu = UI_MENU_NONE;
    UiMenu drawn_menu = UI_MENU_NONE;
    int settings_open = 0, selected_mode = 0;
    int settings_hovered = -1;
    int info_open = 0;
    const char *settings_message = NULL;
    int mode_before_test = -1, confirmation_seconds = 0;
    int save_after_test = 0;
    unsigned long test_started = 0, slide_started = 0;
    unsigned long pointer_moved = viewer_ticks();
    int last_mouse_x = -1, last_mouse_y = -1;
    int slideshow = 0, slideshow_paused = 0;
    unsigned long slide_delay_ticks = (slide_seconds * 182UL + 9) / 10;
    int selected_depth = 8;

    if (display_mode->layout != VGA_TEXT) {
        init_graphics_ui_palette();
        apply_hardware_palette(palette_color_count(*display_mode));
    }
    clear_current_frame();
    if (display_mode->layout == VGA_TEXT) {
        draw_text_view(0, 0);
    } else {
        draw_ui_frame();
    }
    show_loading_notice(1);

    // --- PRE-LOAD DYNAMIC IMAGE TO RAM ONCE! ---
#ifdef __TURBOC__
    // Keep the long-lived BMP row and stdio buffer ahead of resizable video allocations.
    free_video_buffers();
#endif
    live_begin(-1, -1);
    if (!load_image_to_ram(current_filename)) {
        set_text_mode();
        fprintf(stderr, "Cannot open %s.\n%s\n", current_filename, image_load_error);
        return 1;
    }
    scan_picture_folder(current_filename);
#ifdef __TURBOC__
    allocate_video_buffers();
#endif
    float min_zoom = image_fit_zoom();
    zoom = min_zoom;

    clamp_panning(&pan_x, &pan_y, zoom);

    while(running) {
        UiAction action = UI_NONE;
        int browse_direction = 0;
        int requested_mode = -1, test_request = 0, restoring_mode = 0;
        int save_now = 0;
        int restart_slide_timer = 0;
        int view_redraw = 0;
        int zoom_redraw = 0;
        int arrow_moved = 0;
        if (mode_before_test >= 0) {
            int seconds = display_test_seconds - (int)(elapsed_viewer_ticks(test_started) * 10 / 182);
            if (seconds <= 0) action = UI_SETTINGS_REVERT;
            else if (seconds != confirmation_seconds) {
                confirmation_seconds = seconds;
                image_needs_redraw = 1;
            }
        }
        // 1. Check Keyboard (Changes the heavy image math)
        if (kbhit()) {
            ch = getch();
            if (mode_before_test >= 0) {
                if (ch == 0 || ch == 224) getch();
                else if (action == UI_NONE && ch == 13) action = UI_SETTINGS_KEEP;
                else if (ch == KEY_ESC) action = UI_SETTINGS_REVERT;
            } else if (info_open) {
                if (ch == 0 || ch == 224) getch();
                else if (ch == KEY_ESC || ch == 13 || ch == 'i' || ch == 'I') action = UI_IMAGE_INFO;
            } else if (settings_open) {
                if (ch == 0 || ch == 224) ch = 256 + getch();
                int previous = selected_mode, previous_depth = selected_depth;
                action = display_settings_key(ch, &selected_mode, &selected_depth);
                if (selected_mode != previous || selected_depth != previous_depth) {
                    settings_message = NULL;
                    image_needs_redraw = 1;
                }
            } else if (ch == 0 || ch == 224) {
                ch = getch(); 
                switch(ch) {
                    case KEY_F4: if (!full_screen_view) action = UI_SETTINGS; break;
                    case KEY_F11: action = UI_SLIDESHOW; break;
                    case KEY_UP:
                    case KEY_DOWN:
                    case KEY_LEFT:
                    case KEY_RIGHT: {
                        if (slideshow && (ch == KEY_LEFT || ch == KEY_RIGHT)) {
                            browse_direction = ch == KEY_LEFT ? -1 : 1;
                            break;
                        }
                        int old_x = pan_x, old_y = pan_y;
                        pan_with_key(ch, pan_x, pan_y);
                        if (!slideshow) pan_with_waiting_keys(pan_x, pan_y);
                        clamp_panning(&pan_x, &pan_y, zoom);
                        // Nothing to draw when the view is already at the edge.
                        if (pan_x != old_x || pan_y != old_y) arrow_moved = view_redraw = 1;
                        break;
                    }
                    case KEY_PAGE_UP: browse_direction = -1; break;
                    case KEY_PAGE_DOWN: browse_direction = 1; break;
                }
            } else if (ch == KEY_ESC) {
                if (full_screen_view) action = UI_FULLSCREEN;
                else if (open_menu == UI_MENU_NONE) running = 0;
                else open_menu = UI_MENU_NONE;
            } else if (ch == 'f' || ch == 'F') {
                action = UI_FULLSCREEN;
            } else if (ch == ' ' && slideshow) {
                action = UI_PAUSE_SLIDESHOW;
            } else if (ch == 'w' || ch == 'W' ||
                       ((ch == 'a' || ch == 'A') && display_mode->layout != VGA_TEXT)) {
                requested_mode = ch == 'w' || ch == 'W' ? next_width_mode() : next_aspect_mode();
            } else if (!full_screen_view && (ch == 'i' || ch == 'I')) {
                action = UI_IMAGE_INFO;
            } else if (ch == 15) {
                action = UI_OPEN;
            } else if (ch == 'd' || ch == 'D') {
                action = UI_DITHER;
            } else if (ch == '[' || ch == ']') {
                action = ch == ']' ? UI_ROTATE_RIGHT : UI_ROTATE_LEFT;
            } else if (ch == '+' || ch == '=') {
                action = UI_ZOOM_IN;
            } else if (ch == '-' || ch == '_') {
                action = UI_ZOOM_OUT;
            }

            // Let the new helper function handle ALL the boundary math!
            if (!settings_open) clamp_panning(&pan_x, &pan_y, zoom);
        }

        // 2. Check Mouse
        get_mouse_status(&mouse_x, &mouse_y, &mouse_click);
        
        if (mouse_click != was_clicked) { 
            was_clicked = mouse_click;
          
            if (mouse_click == 1) { // Mouse button PRESSED
                int start_drag = 0;
                if (info_open) {
                    if (picture_info_back_at(mouse_x, mouse_y)) action = UI_IMAGE_INFO;
                } else if (display_mode->layout == VGA_TEXT) {
                    if (settings_open) {
                        int previous = selected_mode, previous_depth = selected_depth;
                        if (action == UI_NONE) {
                            action = text_settings_click(mouse_x, mouse_y / 2, &selected_mode,
                                                         &selected_depth, mode_before_test >= 0);
                        }
                        if (selected_mode != previous || selected_depth != previous_depth) {
                            settings_message = NULL;
                            image_needs_redraw = 1;
                        }
                    } else if (action == UI_NONE) {
                        int menu_was_open = open_menu != UI_MENU_NONE;
                        if (!full_screen_view) action = text_view_click(mouse_x, mouse_y / 2, &open_menu);
                        start_drag = action == UI_NONE && !menu_was_open && !slideshow &&
                            mouse_x >= image_view_left() && mouse_x < SCREEN_WIDTH - image_view_left() &&
                            mouse_y >= image_view_top() && mouse_y < image_view_bottom();
                    }
                } else {
                    int ui_mouse_x = mouse_x / ui_scale();
                    int ui_mouse_y = mouse_y / ui_scale();
                    int button = graphics_button_at(ui_mouse_x, ui_mouse_y);
                    if (settings_in_cells() && (settings_open || mode_before_test >= 0)) {
                        int previous = selected_mode, previous_depth = selected_depth;
                        if (action == UI_NONE) {
                            action = text_settings_click(cell_mouse_x(), cell_mouse_y(), &selected_mode,
                                                         &selected_depth, mode_before_test >= 0);
                        }
                        if (selected_mode != previous || selected_depth != previous_depth) {
                            settings_message = NULL;
                            image_needs_redraw = 1;
                        }
                    } else if (mode_before_test >= 0) {
                        if (action == UI_NONE) action = display_confirmation_click(ui_mouse_x, ui_mouse_y);
                    } else if (settings_open) {
                        int previous = selected_mode, previous_depth = selected_depth;
                        UiAction clicked = display_settings_click(ui_mouse_x, ui_mouse_y, &selected_mode, &selected_depth);
                        if (clicked != UI_NONE) action = clicked;
                        if (selected_mode != previous || selected_depth != previous_depth) {
                            settings_message = NULL;
                            image_needs_redraw = 1;
                        }
                    } else if (!full_screen_view && ui_mouse_y <= header_bottom()) {
                        UiMenu selected = UI_MENU_NONE;
                        if (button == FRAME_CLOSE) action = UI_EXIT;
                        else if (button == FRAME_FILE) selected = UI_MENU_FILE;
                        else if (button == FRAME_VIEW) selected = UI_MENU_VIEW;
                        open_menu = selected == open_menu ? UI_MENU_NONE : selected;
                    } else if (open_menu != UI_MENU_NONE) {
                        action = menu_action_at(open_menu, ui_mouse_x, ui_mouse_y);
                        open_menu = UI_MENU_NONE;
                    } else if (!full_screen_view && ui_mouse_y >= footer_top()) {
                        if (button >= FRAME_ROTATE_LEFT) action = footer_items[button - FRAME_ROTATE_LEFT].action;
                    } else {
                        start_drag = !slideshow;
                    }
                }
                if (start_drag) {
                    is_dragging = 1;
                    drag_start_x = mouse_x;
                    drag_start_y = mouse_y;
                    pan_start_x = pan_x;
                    pan_start_y = pan_y;
                }
            } else { // Mouse button RELEASED
                is_dragging = 0;
            }
        }

        if (action == UI_IMAGE_INFO) {
            info_open = !info_open;
            if (info_open) scan_picture_folder(current_filename);
            is_dragging = drag_preview = 0;
            open_menu = UI_MENU_NONE;
            image_needs_redraw = 1;
            action = UI_NONE;
        } else if (action == UI_SETTINGS || action == UI_SETTINGS_BACK) {
            settings_open = action == UI_SETTINGS;
            selected_mode = (int)(display_mode - display_modes);
            settings_tab = display_mode->layout == VGA_TEXT ? SETTINGS_TEXT : SETTINGS_DISPLAY;
            selected_depth = display_depth(*display_mode);
            settings_message = NULL;
            is_dragging = drag_preview = 0;
            open_menu = UI_MENU_NONE;
            image_needs_redraw = 1;
            action = UI_NONE;
        } else if (action == UI_SETTINGS_TAB || (action >= UI_SETTINGS_DISPLAY && action <= UI_SETTINGS_SLIDESHOW)) {
            settings_tab = (SettingsTab)(action == UI_SETTINGS_TAB ? (settings_tab + 1) % SETTINGS_TAB_COUNT :
                                         action - UI_SETTINGS_DISPLAY);
            int text_tab = settings_tab == SETTINGS_TEXT;
            if ((settings_tab == SETTINGS_DISPLAY || text_tab) &&
                text_tab != (display_modes[selected_mode].layout == VGA_TEXT)) {
                int active = (int)(display_mode - display_modes);
                int active_text = display_mode->layout == VGA_TEXT;
                if (text_tab) selected_mode = active_text ? active : first_text_mode();
                else selected_mode = active_text ? first_graphics_mode() : active;
                selected_depth = display_depth(display_modes[selected_mode]);
            }
            settings_message = NULL;
            image_needs_redraw = 1;
            action = UI_NONE;
        } else if (action == UI_HOVER_OFF || action == UI_HOVER_ON) {
            setting_hover_effects = action == UI_HOVER_ON;
            settings_message = NULL;
            image_needs_redraw = 1;
            action = UI_NONE;
        } else if (action == UI_SKIN_1 || action == UI_SKIN_2) {
            int skin = action == UI_SKIN_2;
            if (skin != ui_skin) {
                ui_skin = skin;
                // The other skin leaves another space for the picture.
                min_zoom = zoom = image_fit_zoom();
                pan_x = pan_y = 0;
                clamp_panning(&pan_x, &pan_y, zoom);
            }
            settings_message = NULL;
            image_needs_redraw = 1;
            action = UI_NONE;
        } else if (action == UI_SCANLINE_PALETTE) {
            scanline_palette = !scanline_palette;
            settings_message = NULL;
            image_needs_redraw = 1;
            action = UI_NONE;
        } else if (action == UI_SLIDE_SHORTER || action == UI_SLIDE_LONGER) {
            if (action == UI_SLIDE_SHORTER && slide_seconds > minimum_slide_seconds) --slide_seconds;
            if (action == UI_SLIDE_LONGER && slide_seconds < maximum_slide_seconds) ++slide_seconds;
            slide_delay_ticks = (slide_seconds * 182UL + 9) / 10;
            settings_message = NULL;
            image_needs_redraw = 1;
            action = UI_NONE;
        } else if (action == UI_SETTINGS_COLORS) {
            int before = selected_mode;
            settings_choose_depth(&selected_mode, &selected_depth, next_settings_depth(selected_mode, selected_depth));
            if (selected_mode != before) {
                settings_message = NULL;
                image_needs_redraw = 1;
            }
            action = UI_NONE;
        } else if (action == UI_SETTINGS_TEST) {
            int selected = selected_mode;
            if (display_mode_available(selected)) {
                requested_mode = selected;
                test_request = 1;
            }
            action = UI_NONE;
        } else if (action == UI_SETTINGS_KEEP) {
            if (!same_resolution(*display_mode, display_modes[mode_before_test])) {
                min_zoom = zoom = image_fit_zoom();
                pan_x = pan_y = 0;
                clamp_panning(&pan_x, &pan_y, zoom);
            }
            mode_before_test = -1;
            save_now = save_after_test;
            save_after_test = 0;
            settings_message = "Mode kept.";
            image_needs_redraw = 1;
            action = UI_NONE;
        } else if (action == UI_SETTINGS_REVERT) {
            requested_mode = mode_before_test;
            mode_before_test = -1;
            save_after_test = 0;
            restoring_mode = 1;
            action = UI_NONE;
        } else if (action == UI_SETTINGS_SAVE) {
            int active_mode = (int)(display_mode - display_modes);
            int selected = selected_mode;
            if (settings_tab == SETTINGS_SLIDESHOW || settings_tab == SETTINGS_GRAPHICS || selected == active_mode) {
                save_now = 1;
            } else if (display_mode_available(selected)) {
                requested_mode = selected;
                test_request = 1;
                save_after_test = 1;
            } else {
                settings_message = "Unavailable on this BIOS.";
            }
            image_needs_redraw = 1;
            action = UI_NONE;
        } else if (action == UI_FULLSCREEN || action == UI_SLIDESHOW) {
            int was_full = full_screen_view;
            if (action == UI_FULLSCREEN) {
                full_screen_view = !full_screen_view;
                slideshow = 0;
            } else {
                slideshow = !slideshow;
                full_screen_view = slideshow;
            }
            slideshow_paused = 0;
            restart_slide_timer = slideshow;
            if (full_screen_view != was_full) {
                pointer_moved = viewer_ticks();
                min_zoom = zoom = image_fit_zoom();
                pan_x = pan_y = 0;
                clamp_panning(&pan_x, &pan_y, zoom);
            }
            open_menu = UI_MENU_NONE;
            is_dragging = drag_preview = 0;
            image_needs_redraw = 1;
            action = UI_NONE;
        } else if (action == UI_PAUSE_SLIDESHOW) {
            slideshow_paused = !slideshow_paused;
            restart_slide_timer = 1;
            image_needs_redraw = 1;
            action = UI_NONE;
        }

        if (requested_mode >= 0) {
            release_menu_underlay();
            int previous = (int)(display_mode - display_modes);
            int changed = !same_resolution(*display_mode, display_modes[requested_mode]);
            int success = switch_display_mode(requested_mode);
            int refit = success && changed && !test_request && !restoring_mode;
            if (restoring_mode) {
                settings_message = "Previous mode restored.";
                if (!success) {
                    switch_display_mode(0);
                    settings_message = "Restored VGA default.";
                    refit = 1;
                }
            } else if (!success) {
                save_after_test = 0;
                settings_message = "Mode unavailable on this card.";
            } else if (test_request && previous != requested_mode) {
                mode_before_test = previous;
                test_started = viewer_ticks();
                confirmation_seconds = display_test_seconds;
            } else {
                settings_message = test_request ? "This mode is already active." : NULL;
            }
            if (refit) {
                min_zoom = zoom = image_fit_zoom();
                pan_x = pan_y = 0;
                clamp_panning(&pan_x, &pan_y, zoom);
            }
            is_dragging = drag_preview = 0;
            open_menu = drawn_menu = UI_MENU_NONE;
            prev_mouse_x = prev_mouse_y = -1;
            get_mouse_status(&mouse_x, &mouse_y, &was_clicked);
            image_needs_redraw = 1;
        }

        if (save_now) {
            settings_message = save_display_defaults((int)(display_mode - display_modes), dither_mode)
                ? "Startup defaults saved." : "Cannot save PICVIEW.CFG.";
        }

        if (action == UI_OPEN) {
            int loaded = open_image_browser(current_filename);
            open_menu = drawn_menu = UI_MENU_NONE;
            is_dragging = drag_preview = 0;
            prev_mouse_x = prev_mouse_y = -1;
            get_mouse_status(&mouse_x, &mouse_y, &was_clicked);
            if (loaded) {
                browse_warning[0] = '\0';
                min_zoom = image_fit_zoom();
                zoom = min_zoom;
                pan_x = pan_y = 0;
                clamp_panning(&pan_x, &pan_y, zoom);
            }
            image_needs_redraw = 1;
            action = UI_NONE;
        }

        if (action != UI_NONE) {
            switch (action) {
                case UI_PREVIOUS: browse_direction = -1; break;
                case UI_NEXT: browse_direction = 1; break;
                case UI_ROTATE_LEFT:
                case UI_ROTATE_RIGHT:
                    open_menu = UI_MENU_NONE;
                    drawn_view_valid = 0;
                    if (rotate_image(action == UI_ROTATE_RIGHT)) {
                        zoom = min_zoom = image_fit_zoom();
                        pan_x = pan_y = 0;
                        is_dragging = drag_preview = 0;
                        browse_warning[0] = '\0';
                        view_redraw = zoom_redraw = 1;
                    } else {
                        strcpy(browse_warning, "Not enough memory to rotate.");
                    }
                    break;
                case UI_FIT:
                    view_redraw = zoom_redraw = 1;
                    zoom = min_zoom;
                    pan_x = (scaled_image_extent(global_img_width, zoom) - image_view_width()) / 2;
                    pan_y = (scaled_image_extent(global_img_height, zoom) - image_view_height()) / 2;
                    break;
                case UI_ZOOM_IN: {
                    view_redraw = zoom_redraw = 1;
                    float target = zoom + 0.25f;
                    zoom_at_pointer(zoom, target < 4.0f ? target : 4.0f, pan_x, pan_y);
                    break;
                }
                case UI_ZOOM_OUT: {
                    view_redraw = zoom_redraw = 1;
                    float target = zoom - 0.25f;
                    zoom_at_pointer(zoom, target > min_zoom ? target : min_zoom, pan_x, pan_y);
                    break;
                }
                case UI_DITHER:
                    dither_mode = (dither_mode + 1) % 3;
                    if (settings_open) settings_message = NULL;
                    else view_redraw = 1;
                    break;
                case UI_EXIT: running = 0; break;
                default: break;
            }
            if (zoom < min_zoom) zoom = min_zoom;
            clamp_panning(&pan_x, &pan_y, zoom);
            image_needs_redraw = 1;
        }


        if (slideshow && !slideshow_paused && !restart_slide_timer && !browse_direction &&
            elapsed_viewer_ticks(slide_started) >= slide_delay_ticks) browse_direction = 1;
        if (browse_direction) {
            view_redraw = 0;
            restart_slide_timer = slideshow;
            release_menu_underlay();
            drawn_view_valid = 0;
            live_begin(prev_mouse_x, prev_mouse_y);
            if (browse_image(current_filename, browse_direction)) {
                min_zoom = image_fit_zoom();
                zoom = min_zoom;
                pan_x = pan_y = 0;
                clamp_panning(&pan_x, &pan_y, zoom);
                is_dragging = drag_preview = 0;
            }
            image_needs_redraw = 1;
        }


        int drag_redraw = !image_needs_redraw;
        ImageSampling settled_sampling = IMAGE_NEAREST;
        if (zoom < 1.0f) settled_sampling = IMAGE_AREA;
        else if (zoom != (int)zoom) settled_sampling = IMAGE_BILINEAR;

        // Small moves slide the finished picture; the others need the quick preview when a
        // full redraw is slow.
        int slow_redraw = settled_sampling != IMAGE_NEAREST || scanline_enabled() ||
                          (dither_mode == 2 && (uses_packed_framebuffer() || is_banked_mode()));

        if (is_dragging && mouse_click == 1) {
            // The arrow may already have moved during the last redraw, so always check.
            {
                int old_x = pan_x;
                int old_y = pan_y;
                pan_x = pan_start_x - (mouse_x - drag_start_x);
                pan_y = pan_start_y - (int)((long)(mouse_y - drag_start_y) *
                                            display_mode->image_height / SCREEN_HEIGHT);
                clamp_panning(&pan_x, &pan_y, zoom);

                if (pan_x != old_x || pan_y != old_y) {
                    if (slow_redraw && !can_slide_view(pan_x, pan_y, zoom, dither_mode, settled_sampling)) {
                        drag_preview = 1;
                        arrow_preview = 0;
                    }
                    if (drag_redraw) view_redraw = 1;
                    image_needs_redraw = 1;
                }
            }
        }

        if (arrow_moved && slow_redraw && !is_dragging &&
            (drag_preview || !can_slide_view(pan_x, pan_y, zoom, dither_mode, settled_sampling))) {
            drag_preview = arrow_preview = 1;
        }

        // The full picture returns when the button is released, or shortly after the last arrow key.
        int preview_held = is_dragging || arrow_moved ||
                           (arrow_preview && elapsed_viewer_ticks(arrow_ticks) < arrow_settle_ticks);
        if (drag_preview && (!preview_held || (settled_sampling == IMAGE_NEAREST && dither_mode != 2 && !scanline_enabled()))) {
            drag_preview = arrow_preview = 0;
            if (drag_redraw) view_redraw = 1;
            image_needs_redraw = 1;
        }


        // Handle the lightweight software cursor movement
        int mouse_moved = mouse_x != last_mouse_x || mouse_y != last_mouse_y;
        last_mouse_x = mouse_x;
        last_mouse_y = mouse_y;
        if (mouse_moved || is_dragging) pointer_moved = viewer_ticks();
        int visible = !full_screen_view || elapsed_viewer_ticks(pointer_moved) < 36;
        if (visible != pointer_visible) {
            if (uses_driver_cursor(display_mode) && mouse_installed) {
                if (visible) show_mouse();
                else hide_mouse();
            }
            pointer_visible = visible;
            if (uses_software_cursor()) mouse_needs_redraw = 1;
        }
        if (pointer_visible && uses_software_cursor() && mouse_moved) mouse_needs_redraw = 1;

        settings_mouse_x = settings_mouse_y = -1;
        if (settings_open && pointer_visible && mouse_installed) {
            settings_mouse_x = settings_in_cells() ? cell_mouse_x() : mouse_x / ui_scale();
            settings_mouse_y = settings_in_cells() ? cell_mouse_y() : mouse_y / ui_scale();
        }
        int next_settings_hover = settings_open ? settings_control_at_mouse() : -1;
        int settings_hover_changed = settings_open && settings_hovered != next_settings_hover;

        int previous_hover = hovered_frame_button;
        int previous_menu_hover = hovered_menu_row;
        int viewer_controls = !full_screen_view && !settings_open && !info_open && mode_before_test < 0;
        hovered_frame_button = FRAME_NONE;
        hovered_menu_row = -1;
        if (setting_hover_effects && viewer_controls && pointer_visible && mouse_installed && !is_dragging) {
            if (display_mode->layout == VGA_TEXT) {
                hovered_frame_button = text_button_at(mouse_x, mouse_y / 2);
                if (open_menu != UI_MENU_NONE) hovered_menu_row = text_menu_row_at(open_menu, mouse_x, mouse_y / 2);
            } else {
                int x = mouse_x / ui_scale(), y = mouse_y / ui_scale();
                hovered_frame_button = graphics_button_at(x, y);
                if (open_menu != UI_MENU_NONE) hovered_menu_row = graphics_menu_row_at(open_menu, x, y);
            }
        }
        int hover_changed = viewer_controls && hovered_frame_button != previous_hover;
        int menu_hover_changed = viewer_controls && open_menu != UI_MENU_NONE && open_menu == drawn_menu &&
                                 hovered_menu_row != previous_menu_hover;

        if (view_redraw) {
            clamp_panning(&pan_x, &pan_y, zoom);
            image_needs_redraw = 1;
        }
        int keep_picture = view_redraw && !settings_open && !info_open && mode_before_test < 0 &&
                           requested_mode < 0 && (!is_banked_mode() || drawn_menu == UI_MENU_NONE || menu_underlay);
        int redraw_in_place = keep_picture &&
            (is_banked_mode() || (!zoom_redraw && background_buffer && display_mode->layout != VGA_TEXT &&
                                 drawn_menu == UI_MENU_NONE));

        // --- THE RENDER ENGINE ---
        skin_open_menu = open_menu;

        if (!image_needs_redraw && open_menu != drawn_menu) {
            if (redraw_menu_overlay(drawn_menu, open_menu, dither_mode, prev_mouse_x, prev_mouse_y)) {
                drawn_menu = open_menu;
                prev_mouse_x = mouse_x;
                prev_mouse_y = mouse_y;
                mouse_needs_redraw = 0;
            } else {
                image_needs_redraw = 1;
            }
        }


        int full_redraw_happened = 0; // NEW: Track if the background actually changed
        int page_redraw = 0;
        int controls_redrawn = 0;

        // PHASE 1: Heavy Math (Only runs if we pan or zoom)
        if (image_needs_redraw) {
            full_redraw_happened = 1;
            scanline_stop();
            scanline_preview = drag_preview;
            settings_control_count = 0;
            settings_record_controls = settings_open;
            int render_dither = drag_preview ? 0 : dither_mode;
            ImageSampling sampling = drag_preview ? IMAGE_NEAREST : settled_sampling;
            int scroll_now = redraw_in_place && !zoom_redraw && !info_open && !settings_open &&
                             mode_before_test < 0 && drawn_menu == UI_MENU_NONE && open_menu == UI_MENU_NONE &&
                             !menu_underlay && !slideshow_paused && !browse_warning[0] &&
                             can_scroll_view(pan_x, pan_y, zoom, render_dither, sampling);
            live_begin(prev_mouse_x, prev_mouse_y);
            if (!scroll_now) page_redraw = is_banked_mode() && begin_banked_frame();
            if (page_redraw) redraw_in_place = 0;
            if (redraw_in_place) {
                if (is_banked_mode()) {
                    live_hide();
                    if (menu_underlay) copy_menu_underlay(1);
                }
                else restore_background_cursor_rows(prev_mouse_y);
            } else {
                clear_current_frame();
                if (is_banked_mode() && !page_redraw) live_owner = LIVE_NONE; // wiped with the screen
            }
            release_menu_underlay();

            if (info_open || settings_open || mode_before_test >= 0) drawn_view_valid = 0;
            if (info_open) {
                draw_picture_info(current_filename);
            } else if (settings_in_cells() && (settings_open || mode_before_test >= 0)) {
                draw_text_settings(selected_mode, selected_depth, dither_mode, settings_message,
                                   mode_before_test >= 0 ? confirmation_seconds : 0, save_after_test);
                if (skin_on()) draw_cells(0, 0, text_columns(), text_row_count());
            } else if (mode_before_test >= 0) {
                draw_display_confirmation(confirmation_seconds, save_after_test);
            } else if (settings_open) {
                draw_display_settings(selected_mode, selected_depth, dither_mode, settings_message);
            } else {
                int show_progress = (render_dither || sampling != IMAGE_NEAREST || (scanline_enabled() && !drag_preview)) && !keep_picture && !page_redraw;
                if ((!redraw_in_place || zoom_redraw) && display_mode->layout != VGA_TEXT && !full_screen_view) {
                    if (redraw_in_place && !skin_on()) {
                        fill_ui_rectangle(ui_title_divider + 1, 1, ui_width() - 16 - ui_title_divider,
                                          ui_header_bottom - 1, BLACK);
                    }
                    draw_ui_frame(UI_MENU_NONE, zoom, dither_mode);
                    controls_redrawn = 1;
                }
                if (show_progress) begin_dithered_redraw(zoom, dither_mode, slideshow_paused);
                if (!scroll_now || !scroll_view(pan_x - drawn_pan_x, pan_y - drawn_pan_y, pan_x, pan_y,
                                                zoom, render_dither, sampling)) {
                    if (keep_picture || page_redraw) {
                        redraw_started = viewer_ticks();
                        redraw_notice_pending = 1;
                    }
                    draw_image(pan_x, pan_y, zoom, render_dither, sampling);
                }
                remember_drawn_view(pan_x, pan_y, zoom, render_dither, sampling);
                redraw_notice_pending = 0;
                live_end();
                if (banked_loading_notice.height) finish_dithered_redraw();
                if (redraw_in_place && zoom_redraw && is_banked_mode()) clear_banked_zoom_margins(pan_x, pan_y, zoom);

                if (display_mode->layout == VGA_TEXT) {
                    draw_text_view(zoom, slideshow_paused, open_menu, dither_mode);
                    controls_redrawn = 1;
                }
                draw_browse_warning(slideshow_paused);
                if (slideshow_paused && display_mode->layout != VGA_TEXT) {
                    if (skin_on()) {
                        fill_rectangle(4, SCREEN_HEIGHT - 22, 56, 18, BLACK);
                        draw_skin_text(8, SCREEN_HEIGHT - 21, "Paused", LIGHT_GREY);
                    } else {
                        fill_ui_rectangle(4, ui_height() - 16, 50, 13, BLACK);
                        draw_ui_text(8, ui_height() - 14, "Paused");
                    }
                }
            }
            live_end();
            settings_record_controls = 0;
            settings_hovered = settings_open ? settings_control_at_mouse() : -1;
            if (is_banked_mode()) filter_banked_stretch(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT);
            if (!settings_open && open_menu != UI_MENU_NONE && display_mode->layout != VGA_TEXT) {
                if (uses_packed_framebuffer() || is_banked_mode()) save_menu_underlay(open_menu);
                draw_ui_menu(open_menu, dither_mode);
                if (is_banked_mode()) {
                    MenuBounds bounds = menu_bounds(open_menu);
                    filter_banked_stretch(bounds.x, bounds.y, bounds.width, bounds.height);
                }
            }
            drawn_menu = open_menu;
            if (arrow_preview) arrow_ticks = viewer_ticks();

            if (background_buffer) copy_screen(background_buffer, screen_buffer, SCREEN_WIDTH, SCREEN_HEIGHT);
            image_needs_redraw = 0;
            mouse_needs_redraw = 1; 
        }

        // PHASE 2: Lightweight Mouse Blitting
        if (mouse_needs_redraw || hover_changed || menu_hover_changed || settings_hover_changed) {
            int repaint_buttons = hover_changed && !controls_redrawn;
            int repaint_menu = menu_hover_changed && !full_redraw_happened;
            int repaint_settings = settings_hover_changed && !full_redraw_happened;
            int repaint_controls = repaint_buttons || repaint_menu || repaint_settings;
            if (!full_redraw_happened) restore_background_cursor_rows(prev_mouse_y);

            if (repaint_controls) {
                int driver_cursor = pointer_visible && uses_driver_cursor(display_mode);
                if (driver_cursor) hide_mouse();
                if (!full_redraw_happened) {
                    if (is_banked_mode()) transfer_banked_cursor(prev_mouse_x, prev_mouse_y, 0);
                    else if (uses_packed_framebuffer() && !driver_cursor) restore_packed_cursor(prev_mouse_x, prev_mouse_y);
                }
                if (repaint_buttons) {
                    repaint_frame_button(previous_hover, open_menu, 1);
                    repaint_frame_button(hovered_frame_button, open_menu, previous_hover == FRAME_NONE);
                }
                if (repaint_menu) {
                    repaint_menu_item(open_menu, previous_menu_hover, dither_mode, !repaint_buttons);
                    repaint_menu_item(open_menu, hovered_menu_row, dither_mode, !repaint_buttons && previous_menu_hover < 0);
                }
                if (repaint_settings) {
                    int seconds = mode_before_test >= 0 ? confirmation_seconds : 0;
                    repaint_settings_control(settings_hovered, selected_mode, selected_depth, dither_mode,
                                             settings_message, seconds, save_after_test, 1);
                    repaint_settings_control(next_settings_hover, selected_mode, selected_depth, dither_mode,
                                             settings_message, seconds, save_after_test, settings_hovered < 0);
                    settings_hovered = next_settings_hover;
                }
                if (driver_cursor) show_mouse();
            }

            if (display_mode->layout == VGA_TEXT) {
                present_text_view(full_redraw_happened, settings_open);
            } else if (is_banked_mode()) {
                if (!full_redraw_happened && !repaint_controls) transfer_banked_cursor(prev_mouse_x, prev_mouse_y, 0);
                if (pointer_visible) {
                    transfer_banked_cursor(mouse_x, mouse_y, 1);
                    draw_software_mouse(mouse_x, mouse_y);
                }
                if (page_redraw) present_banked_frame();
            } else if (uses_software_cursor()) {
                if (uses_packed_framebuffer()) {
                    if (!full_redraw_happened && !repaint_controls) restore_packed_cursor(prev_mouse_x, prev_mouse_y);
                    if (pointer_visible) save_packed_cursor(mouse_x, mouse_y);
                }
                if (pointer_visible) draw_software_mouse(mouse_x, mouse_y);
                if (full_redraw_happened) update_screen();
                else update_cursor_rows(prev_mouse_x, prev_mouse_y, mouse_x, pointer_visible ? mouse_y : -1);
            } else if (full_redraw_happened) {
                if (pointer_visible) hide_mouse();
                update_screen();
                if (pointer_visible) show_mouse();
            }

            prev_mouse_x = pointer_visible ? mouse_x : -1;
            prev_mouse_y = pointer_visible ? mouse_y : -1;
            mouse_needs_redraw = 0;
        }
        if (restart_slide_timer) slide_started = viewer_ticks();
        if (scanline_ready && !scanline_frame()) {
            // No usable status bits on this card: go back to one palette.
            scanline_palette = 0;
            image_needs_redraw = 1;
        }
    }
    scanline_release();

    hide_mouse();
    release_menu_underlay();
    reset_folder_images();
    set_text_mode();
    release_bmp_canvas();
    release_bmp_indexed_source();
    close_bmp();
#ifdef __TURBOC__
    release_rotation_strip();
#endif
    free_video_buffers();
    return 0;
}

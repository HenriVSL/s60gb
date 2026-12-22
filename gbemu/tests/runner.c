/* Headless test runner: gbrun rom.gb [frames] [out.ppm]
 * Prints serial output (Blargg tests report there) and optionally a
 * screenshot. Exit code 0 when the serial log says "Passed". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../core/gb.h"

static char serial_log[65536];
static size_t serial_len;

static void on_serial(void *u, gb_u8 b)
{
    (void)u;
    if (serial_len < sizeof(serial_log) - 1) serial_log[serial_len++] = (char)b;
}

int main(int argc, char **argv)
{
    static gb_t gb;
    static gb_u16 fb[GB_LCD_W * GB_LCD_H];
    static gb_s16 abuf[4096 * 2];
    FILE *f;
    long size;
    gb_u8 *rom, *cram;
    int frames = argc > 2 ? atoi(argv[2]) : 3000, i;
    const gb_u32 pal[4] = { 0xFFFFFF, 0xAAAAAA, 0x555555, 0x000000 };

    if (argc < 2) { fprintf(stderr, "usage: %s rom [frames] [out.ppm]\n", argv[0]); return 2; }
    f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 2; }
    fseek(f, 0, SEEK_END); size = ftell(f); fseek(f, 0, SEEK_SET);
    rom = malloc(size);
    if (fread(rom, 1, size, f) != (size_t)size) return 2;
    fclose(f);

    cram = calloc(1, gb_cram_alloc_size(rom, size));
    gb.rom = rom; gb.rom_size = size; gb.cram = cram; gb.fb = fb;
    gb.abuf = abuf; gb.abuf_frames = 4096; gb.audio_rate = 22050;
    gb.serial_cb = on_serial;
    gb_set_dmg_palette(&gb, pal);
    if (gb_load_rom(&gb, 1) != GB_OK) { fprintf(stderr, "load failed\n"); return 2; }

    {
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (i = 0; i < frames; i++) {
        gb_run_frame(&gb);
        gb.abuf_pos = 0;
        serial_log[serial_len] = 0;
        if (strstr(serial_log, "Passed") || strstr(serial_log, "Failed")) break;
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    if (getenv("GBRUN_BENCH")) {
        double s = (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9;
        fprintf(stderr, "%d frames in %.3f s = %.0f fps (%.1f us/frame)\n", i, s, i / s, s * 1e6 / i);
    }
    }
    serial_log[serial_len] = 0;
    printf("%s", serial_log);

    if (argc > 3) {
        FILE *o = fopen(argv[3], "wb");
        fprintf(o, "P6\n160 144\n255\n");
        for (i = 0; i < GB_LCD_W * GB_LCD_H; i++) {
            gb_u16 p = fb[i];
            unsigned char rgb[3];
            rgb[0] = (unsigned char)(((p >> 11) & 31) * 255 / 31);
            rgb[1] = (unsigned char)(((p >> 5) & 63) * 255 / 63);
            rgb[2] = (unsigned char)((p & 31) * 255 / 31);
            fwrite(rgb, 1, 3, o);
        }
        fclose(o);
    }
    return strstr(serial_log, "Passed") ? 0 : 1;
}

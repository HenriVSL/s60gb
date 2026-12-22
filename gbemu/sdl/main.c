/*
 * SDL2 desktop frontend: a stand-in for the Nokia E72 during development.
 * Renders into a 320x240 surface exactly like the phone (same scaler),
 * and uses the same key layout as the E72 build.
 *
 *   arrows            D-pad          B / Right Ctrl  A
 *   N                 B              Enter / Space   Start
 *   M                 Select         F1  cycle scaling
 *   F2 save state     F4 load state  Tab (hold) fast forward
 *   P pause           Esc quit
 */
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../core/gb.h"
#include "../frontend/scaler.h"
#include "../frontend/unzip.h"

#define SCREEN_W 320
#define SCREEN_H 240
#define AUDIO_RATE 22050

static gb_t gb;
static gb_u16 fb[GB_LCD_W * GB_LCD_H];
static gb_s16 abuf[2048 * 2];
static scaler_t scaler;

static gb_u32 now_seconds(void *u) { (void)u; return (gb_u32)time(NULL); }

static char *replace_ext(const char *path, const char *ext)
{
    size_t n = strlen(path);
    char *out = malloc(n + strlen(ext) + 1);
    char *dot;
    strcpy(out, path);
    dot = strrchr(out, '.');
    if (dot && !strchr(dot, '/')) *dot = 0;
    strcat(out, ext);
    return out;
}

static void load_battery(const char *path)
{
    FILE *f = fopen(path, "rb");
    gb_u32 n = gb_save_size(&gb);
    if (!f || !n) { if (f) fclose(f); return; }
    if (fread(gb.cram, 1, n, f) == n && gb.has_rtc) {
        gb_u8 rtc[48];
        if (fread(rtc, 1, 48, f) == 48) gb_rtc_load(&gb, rtc);
    }
    fclose(f);
}

static void save_battery(const char *path)
{
    FILE *f;
    gb_u32 n = gb_save_size(&gb);
    if (!n) return;
    f = fopen(path, "wb");
    if (!f) return;
    fwrite(gb.cram, 1, n, f);
    if (gb.has_rtc) { gb_u8 rtc[48]; gb_rtc_save(&gb, rtc); fwrite(rtc, 1, 48, f); }
    fclose(f);
    gb.cram_dirty = 0;
}

static int key_to_button(SDL_Keycode k)
{
    switch (k) {
    case SDLK_UP: return GB_BTN_UP;
    case SDLK_DOWN: return GB_BTN_DOWN;
    case SDLK_LEFT: return GB_BTN_LEFT;
    case SDLK_RIGHT: return GB_BTN_RIGHT;
    case SDLK_b: case SDLK_RCTRL: return GB_BTN_A;   /* RCtrl stands in for the navi centre */
    case SDLK_n: return GB_BTN_B;
    case SDLK_RETURN: case SDLK_SPACE: return GB_BTN_START;
    case SDLK_m: return GB_BTN_SELECT;
    }
    return 0;
}

int main(int argc, char **argv)
{
    SDL_Window *win;
    SDL_Renderer *ren;
    SDL_Texture *tex;
    SDL_AudioDeviceID dev = 0;
    SDL_AudioSpec want, have;
    FILE *f;
    long size;
    gb_u8 *rom;
    char *sav_path, *state_path;
    int running = 1, paused = 0, ff = 0, mode = SCALE_FIT, zoom = 2, frames = 0, max_frames = 0;
    const char *shot = NULL;
    double next_frame;
    const double frame_ms = 1000.0 * 70224.0 / 4194304.0;
    const gb_u32 pal[4] = { 0xE0F8D0, 0x88C070, 0x346856, 0x081820 };
    int i;

    if (argc < 2) {
        fprintf(stderr, "usage: %s rom.gb [--zoom N] [--frames N --shot out.bmp]\n", argv[0]);
        return 1;
    }
    for (i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--zoom") && i + 1 < argc) zoom = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) max_frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--mode") && i + 1 < argc) mode = atoi(argv[++i]) % SCALE_COUNT;
    }

    f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 1; }
    fseek(f, 0, SEEK_END); size = ftell(f); fseek(f, 0, SEEK_SET);
    rom = malloc(size);
    if (fread(rom, 1, size, f) != (size_t)size) { fclose(f); return 1; }
    fclose(f);
    if (size > 4 && rom[0] == 'P' && rom[1] == 'K') {
        gb_u32 entry, rsize;
        gb_u8 *raw;
        if (unzip_find_rom(rom, (gb_u32)size, &entry, &rsize)) { fprintf(stderr, "no ROM in zip\n"); return 1; }
        raw = malloc(rsize);
        if (unzip_extract(rom, (gb_u32)size, entry, raw, rsize)) { fprintf(stderr, "bad zip\n"); return 1; }
        free(rom);
        rom = raw;
        size = (long)rsize;
    }

    gb.rom = rom;
    gb.rom_size = (gb_u32)size;
    gb.cram = calloc(1, gb_cram_alloc_size(rom, size));
    gb.fb = fb;
    gb.abuf = abuf;
    gb.abuf_frames = 2048;
    gb.time_cb = now_seconds;
    gb_set_dmg_palette(&gb, pal);
    if (gb_load_rom(&gb, 1) != GB_OK) { fprintf(stderr, "unsupported ROM\n"); return 1; }
    sav_path = replace_ext(argv[1], ".sav");
    state_path = replace_ext(argv[1], ".ss0");
    load_battery(sav_path);

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) { fprintf(stderr, "%s\n", SDL_GetError()); return 1; }
    {
        char title[17], wt[64];
        gb_title(&gb, title);
        snprintf(wt, sizeof wt, "S60GB (E72 sim) - %s", title);
        win = SDL_CreateWindow(wt, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                               SCREEN_W * zoom, SCREEN_H * zoom, 0);
    }
    ren = SDL_CreateRenderer(win, -1, 0);
    SDL_RenderSetLogicalSize(ren, SCREEN_W, SCREEN_H);
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H);
    scaler_init(&scaler, SCREEN_W, SCREEN_H, PIX_RGB565, mode);

    SDL_zero(want);
    want.freq = AUDIO_RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 512;
    dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (dev) {
        gb.audio_rate = (gb_u32)have.freq;
        SDL_PauseAudioDevice(dev, 0);
    }

    next_frame = (double)SDL_GetTicks64();
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) running = 0;
            else if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) {
                int down = ev.type == SDL_KEYDOWN;
                SDL_Keycode k = ev.key.keysym.sym;
                int b = key_to_button(k);
                if (b) {
                    if (down) {
                        if (!(gb.joy & b)) gb.io[0x0F] |= GB_INT_JOYPAD;
                        gb.joy |= (gb_u8)b;
                    } else gb.joy &= (gb_u8)~b;
                } else if (k == SDLK_TAB) ff = down;
                else if (down && !ev.key.repeat) {
                    if (k == SDLK_ESCAPE) running = 0;
                    else if (k == SDLK_p) paused = !paused;
                    else if (k == SDLK_F1) {
                        mode = (mode + 1) % SCALE_COUNT;
                        scaler_init(&scaler, SCREEN_W, SCREEN_H, PIX_RGB565, mode);
                        printf("scaling: %s\n", scaler_mode_name(mode));
                    } else if (k == SDLK_F2) {
                        gb_u32 n = gb_state_size(&gb);
                        gb_u8 *buf = malloc(n);
                        FILE *o = fopen(state_path, "wb");
                        gb_state_save(&gb, buf);
                        if (o) { fwrite(buf, 1, n, o); fclose(o); printf("state saved\n"); }
                        free(buf);
                    } else if (k == SDLK_F4) {
                        FILE *in = fopen(state_path, "rb");
                        if (in) {
                            gb_u32 n = gb_state_size(&gb);
                            gb_u8 *buf = malloc(n);
                            if (fread(buf, 1, n, in) == n && gb_state_load(&gb, buf, n) == 0) printf("state loaded\n");
                            else printf("bad state file\n");
                            free(buf);
                            fclose(in);
                        }
                    }
                }
            }
        }

        if (!paused) {
            int runs = ff ? 4 : 1, r;
            for (r = 0; r < runs; r++) {
                gb.skip_render = (gb_u8)(r != runs - 1);
                gb_run_frame(&gb);
                if (dev && !ff && SDL_GetQueuedAudioSize(dev) < (Uint32)(have.freq / 4) * 4)
                    SDL_QueueAudio(dev, abuf, gb.abuf_pos * 4);
                gb.abuf_pos = 0;
            }
            frames++;
        }

        {
            void *pixels;
            int pitch;
            SDL_LockTexture(tex, NULL, &pixels, &pitch);
            scaler_blit(&scaler, fb, pixels, pitch, 1);
            SDL_UnlockTexture(tex);
            SDL_RenderClear(ren);
            SDL_RenderCopy(ren, tex, NULL, NULL);
            SDL_RenderPresent(ren);
        }

        if (max_frames && frames >= max_frames) {
            if (shot) {
                SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, SCREEN_W, SCREEN_H, 16, SDL_PIXELFORMAT_RGB565);
                scaler_blit(&scaler, fb, s->pixels, s->pitch, 1);
                SDL_SaveBMP(s, shot);
                SDL_FreeSurface(s);
            }
            running = 0;
        }

        /* frame pacing: 59.73 Hz */
        next_frame += frame_ms;
        {
            double now = (double)SDL_GetTicks64();
            if (ff) next_frame = now;
            else if (next_frame > now) SDL_Delay((Uint32)(next_frame - now));
            else if (now - next_frame > 100) next_frame = now;
        }
    }

    save_battery(sav_path);
    if (dev) SDL_CloseAudioDevice(dev);
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}

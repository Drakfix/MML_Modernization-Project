/* [debug] capture=1: F8 records one frame, for rendering bugs in scenes that can't be reached again
 * from a save. Each press writes <game folder>\capture\NNN\:
 *   screen.bmp   what was on the screen
 *   frame.txt    every clear and polygon of the next frame, with its render state and texture
 *   tex_N.bmp    the textures that frame used, as uploaded (32-bit, with alpha)
 *   memory.bin   the game's memory 0x400000..0x800000 (offset = address - 0x400000)
 * A file capture.go in the game folder does the same as F8. Windows only. */
#include "capture.h"

#ifdef _WIN32
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "guest.h"
#include "lockon.h"
#include "log.h"
#include "toast.h"

#define MAX_TEX 4096
#define MEM_LO  0x400000u
#define MEM_HI  0x800000u

typedef struct {
    const gfx_tex *t;
    int w, h, used;
    uint32_t *px;
} tex_copy;

static int g_on, g_armed, g_key_was, g_ndraw;
static int g_burst_len = 1, g_burst_left;   /* frames per request, and those still to record after this one */
static int g_auto_count;                    /* requests made by capture_request (capped) */
static char g_why[160];
static char g_root[MAX_PATH], g_dir[MAX_PATH];
static FILE *g_f;
static tex_copy g_tex[MAX_TEX];
static const gfx_tex *g_cur_tex;
static gfx_state g_cur_state;

void capture_install(const char *game_dir, int on)
{
    g_on = on;
    if (!on)
        return;
    _snprintf_s(g_root, sizeof g_root, _TRUNCATE, "%s", game_dir);
    log_printf("capture: F8 records a frame to %s\\capture", g_root);
}

/* [debug] capture_on_hit: the game asks for a capture (an enemy was hit) without the key. frames =
 * how many consecutive frames to record per request (the flash lasts a few). Each frame is about 15 MB,
 * so a game run takes at most MAX_AUTO requests. Returns 1 when it was taken up. */
#define MAX_AUTO 20

void capture_set_burst(int frames)
{
    g_burst_len = frames < 1 ? 1 : frames > 8 ? 8 : frames;
}

int capture_request(const char *why)
{
    if (!g_on || g_f || g_armed || g_burst_left > 0)
        return 0;
    if (g_auto_count >= MAX_AUTO) {
        if (g_auto_count++ == MAX_AUTO)
            log_printf("capture: %d automatic captures taken, no more this run", MAX_AUTO);
        return 0;
    }
    g_auto_count++;
    g_armed = 1;
    g_burst_left = g_burst_len - 1;
    _snprintf_s(g_why, sizeof g_why, _TRUNCATE, "%s", why ? why : "");
    return 1;
}

static int find_tex(const gfx_tex *t)
{
    int i;
    for (i = 0; i < MAX_TEX; i++)
        if (g_tex[i].t == t)
            return i;
    return -1;
}

void capture_upload(const gfx_tex *t, const uint32_t *rgba, int w, int h)
{
    int i;
    size_t bytes;
    if (!g_on || !t || !rgba || w <= 0 || h <= 0)
        return;
    i = find_tex(t);
    if (i < 0)
        i = find_tex(NULL);
    if (i < 0)
        return;
    bytes = (size_t)w * h * 4;
    free(g_tex[i].px);
    g_tex[i].px = (uint32_t *)malloc(bytes);
    if (g_tex[i].px)
        memcpy(g_tex[i].px, rgba, bytes);
    g_tex[i].t = t;
    g_tex[i].w = w;
    g_tex[i].h = h;
}

void capture_forget(const gfx_tex *t)
{
    int i;
    if (!g_on || !t || (i = find_tex(t)) < 0)
        return;
    free(g_tex[i].px);
    memset(&g_tex[i], 0, sizeof g_tex[i]);
}

void capture_state(const gfx_state *s)
{
    if (g_on)
        g_cur_state = *s;
}

void capture_texture(const gfx_tex *t)
{
    if (g_on)
        g_cur_tex = t;
}

void capture_clear(const gfx_rect *r, int color_too, uint32_t color, int depth_too, float depth)
{
    if (!g_f)
        return;
    fprintf(g_f, "clear rect %d %d %d %d color %d %06X depth %d %g\n", r ? r->left : -1, r ? r->top : -1,
            r ? r->right : -1, r ? r->bottom : -1, color_too, color, depth_too, depth);
}

void capture_draw(int prim, const gfx_vertex *v, int count)
{
    const gfx_state *s = &g_cur_state;
    int i, t;
    if (!g_f || count <= 0)
        return;
    t = g_cur_tex ? find_tex(g_cur_tex) : -1;
    if (t >= 0)
        g_tex[t].used = 1;
    fprintf(g_f, "draw %d prim %d n %d tex %d blend %d %d %d z %d %d %d alpha %d %d %d fog %d %06X %g %g spec %d\n",
            g_ndraw++, prim, count, g_cur_tex ? t : -2, s->blend, s->src_blend, s->dst_blend, s->z_enable,
            s->z_write, s->z_func, s->alpha_test, s->alpha_func, s->alpha_ref, s->fog, s->fog_color,
            s->fog_start, s->fog_end, s->specular);
    for (i = 0; i < count; i++)
        fprintf(g_f, "  %.2f %.2f %.7f %.7f %08X %08X %.5f %.5f\n", v[i].x, v[i].y, v[i].z, v[i].rhw,
                v[i].diffuse, v[i].specular, v[i].u, v[i].v);
}

/* bgra: rows top down, 4 bytes a pixel */
static void write_bmp(const char *name, const uint32_t *bgra, int w, int h)
{
    BITMAPFILEHEADER fh;
    BITMAPINFOHEADER ih;
    char path[MAX_PATH];
    FILE *f = NULL;
    _snprintf_s(path, sizeof path, _TRUNCATE, "%s\\%s", g_dir, name);
    if (fopen_s(&f, path, "wb") || !f)
        return;
    memset(&fh, 0, sizeof fh);
    memset(&ih, 0, sizeof ih);
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof fh + sizeof ih;
    fh.bfSize = fh.bfOffBits + (DWORD)w * h * 4;
    ih.biSize = sizeof ih;
    ih.biWidth = w;
    ih.biHeight = -h;
    ih.biPlanes = 1;
    ih.biBitCount = 32;
    fwrite(&fh, sizeof fh, 1, f);
    fwrite(&ih, sizeof ih, 1, f);
    fwrite(bgra, 4, (size_t)w * h, f);
    fclose(f);
}

static void write_screen(void)
{
    HWND wnd = GetForegroundWindow();
    HDC screen, mem;
    HBITMAP bmp;
    BITMAPINFO bi;
    void *bits = NULL;
    RECT r;
    POINT p = { 0, 0 };
    if (!wnd || !GetClientRect(wnd, &r) || r.right <= 0 || r.bottom <= 0)
        return;
    ClientToScreen(wnd, &p);
    screen = GetDC(NULL);
    mem = CreateCompatibleDC(screen);
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = r.right;
    bi.bmiHeader.biHeight = -r.bottom;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (bmp) {
        HGDIOBJ old = SelectObject(mem, bmp);
        BitBlt(mem, 0, 0, r.right, r.bottom, screen, p.x, p.y, SRCCOPY);
        GdiFlush();
        write_bmp("screen.bmp", (const uint32_t *)bits, r.right, r.bottom);
        SelectObject(mem, old);
        DeleteObject(bmp);
    }
    DeleteDC(mem);
    ReleaseDC(NULL, screen);
}

static void write_memory(void)
{
    static const uint8_t zero[0x1000] = { 0 };
    char path[MAX_PATH];
    FILE *f = NULL;
    uint32_t a;
    _snprintf_s(path, sizeof path, _TRUNCATE, "%s\\memory.bin", g_dir);
    if (fopen_s(&f, path, "wb") || !f)
        return;
    for (a = MEM_LO; a < MEM_HI; a += 0x1000) {
        MEMORY_BASIC_INFORMATION mi;
        int ok = VirtualQuery(GUEST(a), &mi, sizeof mi) && mi.State == MEM_COMMIT
                 && !(mi.Protect & (PAGE_NOACCESS | PAGE_GUARD));
        fwrite(ok ? (const void *)GUEST(a) : (const void *)zero, 1, 0x1000, f);
    }
    fclose(f);
}

static void write_textures(void)
{
    int i;
    for (i = 0; i < MAX_TEX; i++) {
        char name[32];
        uint32_t *out;
        size_t k, n;
        if (!g_tex[i].used || !g_tex[i].px)
            continue;
        n = (size_t)g_tex[i].w * g_tex[i].h;
        out = (uint32_t *)malloc(n * 4);
        if (!out)
            continue;
        for (k = 0; k < n; k++) {   /* RGBA -> BGRA */
            uint32_t c = g_tex[i].px[k];
            out[k] = (c & 0xFF00FF00u) | ((c & 0xFF) << 16) | ((c >> 16) & 0xFF);
        }
        _snprintf_s(name, sizeof name, _TRUNCATE, "tex_%d.bmp", i);
        write_bmp(name, out, g_tex[i].w, g_tex[i].h);
        free(out);
    }
}

static void begin(void)
{
    char path[MAX_PATH];
    int i;
    _snprintf_s(path, sizeof path, _TRUNCATE, "%s\\capture", g_root);
    CreateDirectoryA(path, NULL);
    for (i = 1; i < 1000; i++) {   /* the next free number */
        _snprintf_s(g_dir, sizeof g_dir, _TRUNCATE, "%s\\capture\\%03d", g_root, i);
        if (CreateDirectoryA(g_dir, NULL))
            break;
    }
    if (i == 1000)
        return;
    write_screen();   /* (before anything of ours changes it) */
    write_memory();
    for (i = 0; i < MAX_TEX; i++)
        g_tex[i].used = 0;
    _snprintf_s(path, sizeof path, _TRUNCATE, "%s\\frame.txt", g_dir);
    if (fopen_s(&g_f, path, "w"))
        g_f = NULL;
    g_ndraw = 0;
    if (g_why[0]) {   /* what asked for it */
        FILE *w = NULL;
        _snprintf_s(path, sizeof path, _TRUNCATE, "%s\\why.txt", g_dir);
        if (!fopen_s(&w, path, "w") && w) {
            fprintf(w, "%s\n", g_why);
            fclose(w);
        }
    }
}

void capture_frame_end(void)
{
    DWORD pid = 0;
    char go[MAX_PATH];
    int key;
    if (!g_on)
        return;
    if (g_f) {   /* the recorded frame is complete */
        char text[64];
        fclose(g_f);
        g_f = NULL;
        write_textures();
        log_printf("capture: %d draws saved to %s%s%s", g_ndraw, g_dir, g_why[0] ? " : " : "", g_why);
        if (g_burst_left > 0) {   /* a burst: the next frame follows at once */
            g_burst_left--;
            begin();
            return;
        }
        if (g_why[0]) {   /* asked for by the game: no toast or beep over the picture, a sound would stall it */
            g_why[0] = 0;
            return;
        }
        _snprintf_s(text, sizeof text, _TRUNCATE, "%s", strrchr(g_dir, '\\') + 1);
        toast_post(TOAST_ICON_SAVE, TOAST_GOOD, "FRAME CAPTURED", text, NULL);
        MessageBeep(MB_OK);
        return;
    }
    lockon_hit_poll();   /* [debug] capture_on_hit: an enemy took a hit during this frame */
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    key = pid == GetCurrentProcessId() && (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
    if (key && !g_key_was)
        g_armed = 1;
    g_key_was = key;
    _snprintf_s(go, sizeof go, _TRUNCATE, "%s\\capture.go", g_root);
    if (GetFileAttributesA(go) != INVALID_FILE_ATTRIBUTES && DeleteFileA(go))
        g_armed = 1;
    if (g_armed) {
        g_armed = 0;
        begin();
    }
}

#else

void capture_install(const char *game_dir, int on) { (void)game_dir; (void)on; }
void capture_upload(const gfx_tex *t, const uint32_t *rgba, int w, int h) { (void)t; (void)rgba; (void)w; (void)h; }
void capture_forget(const gfx_tex *t) { (void)t; }
void capture_state(const gfx_state *s) { (void)s; }
void capture_texture(const gfx_tex *t) { (void)t; }
void capture_clear(const gfx_rect *r, int color_too, uint32_t color, int depth_too, float depth)
{
    (void)r; (void)color_too; (void)color; (void)depth_too; (void)depth;
}
void capture_draw(int prim, const gfx_vertex *v, int count) { (void)prim; (void)v; (void)count; }
void capture_frame_end(void) {}
void capture_set_burst(int frames) { (void)frames; }
int capture_request(const char *why) { (void)why; return 0; }

#endif

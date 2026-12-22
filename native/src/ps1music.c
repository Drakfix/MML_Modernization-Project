/* The PlayStation version's music from the player's own disc (see ps1music.h).
 *
 * The disc has no recordings of the songs the PC version plays from BGM\MUSICxx.WAV (22 kHz, 8 bits):
 * it has their notes and instruments, which the console played live. They sit in the stage files
 * (CDDATA\DAT\*.BIN), at 2048-byte boundaries:
 *   - songs: a SEP ("pQES", u16 version, then per song, big endian: u16 number, u16 ticks per quarter
 *     note, u24 tempo, u16 rhythm, u32 size, the events: MIDI-like, controller 99 = 20 / 30 marks the
 *     loop's start / end);
 *   - instruments: a VAB ("pBAV", programs, tones, sample sizes), its ADPCM samples from the next
 *     2048-byte boundary on. A SEP's songs use the last VAB before it.
 *
 * What is modelled, as in Sony's library (libsnd) and the sound chip (SPU): the driver counts tenths of a
 * tick per 60 Hz frame, rounded (which is why some songs run up to 2.5% off their written tempo; the PC
 * recordings have the same speeds), 24 voices, squared volumes, ADPCM, the 4-point interpolation, the
 * envelopes, and the reverb with its "Room" preset, which is the game's.
 *
 * Each song is kept from its first sound to a little past its loop's end, at 44.1 kHz and 16 bits, with
 * the loop in a "smpl" chunk (music_loops.c reads it). The loop starts up to 2 s after the mark, so that
 * the echo of what came before the mark is in it. */
#include <windows.h>   /* (native/compat elsewhere) */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "guest.h"
#include "isofs.h"
#include "log.h"
#include "ps1music.h"

#define FOLDER  "Modernization\\PSMUSIC"
#define MARKER  "built.txt"            /* written last: the songs are complete */
#define RATE    44100
#define FRAME   735                    /* samples in a 60 Hz frame */
#define GAIN    0.94f                  /* as loud as the PC version's files */
#define WET     0.5f
#define NMUSIC  0x3E                   /* MUSIC00..MUSIC3D */

/* the disc file and song of each PC track, in the disc's order; jingle: a song without a loop, kept as
   long as the PC version's file (samples at 44.1 kHz) */
typedef struct { const char *file; uint8_t song; uint8_t track; uint32_t jingle; } song_def;
static const song_def SONGS[] = {
    { "ST00", 0, 0x00, 0 }, { "ST00", 1, 0x01, 0 }, { "ST04B", 0, 0x02, 0 }, { "ST05_01", 0, 0x03, 0 },
    { "ST05_01", 1, 0x04, 0 }, { "ST05_01", 2, 0x05, 126543 }, { "ST05_01", 3, 0x06, 0 }, { "ST04", 0, 0x07, 0 },
    { "ST04", 1, 0x0B, 0 }, { "ST09", 0, 0x08, 0 }, { "ST06_02", 0, 0x09, 0 }, { "ST06_02", 1, 0x0A, 0 },
    { "ST0A_00", 0, 0x29, 0 }, { "ST0A_00", 1, 0x0C, 0 }, { "ST0E", 0, 0x0D, 0 }, { "ST0B", 0, 0x0E, 0 },
    { "ST0B", 1, 0x10, 0 }, { "ST0B", 2, 0x2A, 0 }, { "ST06_01", 0, 0x0F, 0 }, { "ST08_00", 0, 0x11, 0 },
    { "ST17", 0, 0x12, 0 }, { "ST17", 1, 0x13, 0 }, { "ST17", 2, 0x14, 0 }, { "ST03B", 0, 0x15, 437804 },
    { "ST0CB", 0, 0x16, 0 }, { "ST19_03", 0, 0x18, 0 }, { "ST05_00C", 0, 0x19, 0 }, { "ST05_00C", 1, 0x1A, 93346 },
    { "ST05_00C", 2, 0x1B, 178934 }, { "ST05_00C", 3, 0x1C, 198048 }, { "ST03_05", 0, 0x25, 0 },
    { "ST03_05", 1, 0x30, 0 }, { "ST19_00", 0, 0x26, 0 }, { "ST14", 0, 0x27, 0 }, { "ST14", 1, 0x28, 0 },
    { "INIT_DAT", 0, 0x2B, 0 }, { "ST1A_00", 0, 0x2C, 0 }, { "ST1A_01", 0, 0x2D, 0 }, { "ST1A_01", 1, 0x2E, 0 },
    { "ST1A_01", 2, 0x2F, 0 }, { "ST13_00", 0, 0x31, 0 }, { "ST13_00", 1, 0x32, 0 }, { "ST0F_00", 0, 0x33, 0 },
    { "ST1C", 0, 0x34, 0 }, { "ST08_01", 0, 0x35, 0 }, { "ST05_02", 0, 0x36, 0 }, { "ST05_00E", 0, 0x39, 0 },
    { "ST1D_00", 0, 0x3A, 0 }, { "ST1D_01", 0, 0x3B, 0 }, { "ST1D_02", 0, 0x3C, 0 }, { "GAMEOVER", 0, 0x3D, 371862 },
};
#define NSONGS ((int)(sizeof SONGS / sizeof SONGS[0]))
/* PC tracks that are another one's song */
static const uint8_t SAME[][2] = { { 0x17, 0x16 }, { 0x1D, 0x19 }, { 0x21, 0x19 }, { 0x1E, 0x1A }, { 0x22, 0x1A }, { 0x1F, 0x1B },
                                   { 0x23, 0x1B }, { 0x20, 0x1C }, { 0x24, 0x1C }, { 0x37, 0x35 }, { 0x38, 0x35 } };
/* INIT_DAT's song has its instruments in another file */
#define FAR_SONG "INIT_DAT"
#define FAR_BANK "SUPPORT"
#define FAR_BANK_AT 0x26000u

/* the SPU's reverb registers for the "Room" preset, and its work area in bytes */
static const uint16_t ROOM[32] = { 0x007D, 0x005B, 0x6D80, 0x54B8, 0xBED0, 0x0000, 0x0000, 0xBA80, 0x5800, 0x5300, 0x04D6,
                                   0x0333, 0x03F0, 0x0227, 0x0374, 0x01EF, 0x0334, 0x01B5, 0x0000, 0x0000, 0x0000, 0x0000,
                                   0x0000, 0x0000, 0x0000, 0x0000, 0x01B4, 0x0136, 0x00B8, 0x005C, 0x8000, 0x8000 };
#define ROOM_BYTES 0x26C0
enum { dAPF1, dAPF2, vIIR, vCOMB1, vCOMB2, vCOMB3, vCOMB4, vWALL, vAPF1, vAPF2, mLSAME, mRSAME, mLCOMB1, mRCOMB1, mLCOMB2,
       mRCOMB2, dLSAME, dRSAME, mLDIFF, mRDIFF, mLCOMB3, mRCOMB3, mLCOMB4, mRCOMB4, dLDIFF, dRDIFF, mLAPF1, mRAPF1, mLAPF2,
       mRAPF2, vLIN, vRIN };
/* its half-rate filter (the odd coefficients but the middle one are 0): the even ones of the first half */
static const float HALF[10] = { -1, 2, -10, 35, -103, 266, -616, 1332, -2960, 10246 };

/* ---- the instruments ---- */
typedef struct { uint8_t mode, vol, pan, center, shift, lo, hi, pbmin, pbmax; uint16_t ad1, ad2; int vag; } tone;
typedef struct { int n, mvol, mpan; tone t[16]; } program;
typedef struct {
    program p[128];
    int mvol;
    const uint8_t *body;
    uint32_t body_len, at[256], len[256];
} bank;

typedef struct {
    int on, ch, note, stage, level, count, reverb, ended, pitch, vl, vr;
    uint32_t age, pos, loop, frac;   /* pos / loop: bytes in the bank's body; frac: 12-bit fraction */
    const tone *t;
    int16_t s[31];                   /* the last 3 samples of the block before, then this block */
    int h1, h2;
} voice;

typedef struct {
    bank b;
    voice v[24];
    int prog[16], vol[16], expr[16], pan[16], bend[16];
    uint32_t age;
    float gauss[512];
    float room[ROOM_BYTES / 2], r[32];
    int a[32], rpos;
    float in[2][128], up[2][64];     /* the filters' last samples (rings) */
    int in_at, up_at;
} player;

static unsigned le16(const uint8_t *p)
{
    return p[0] | (unsigned)p[1] << 8;
}

static uint32_t be(const uint8_t *p, int n)
{
    uint32_t v = 0;
    while (n--)
        v = v << 8 | *p++;
    return v;
}

static int load_bank(bank *b, const uint8_t *d, uint32_t size, uint32_t at)
{
    const uint8_t *h = d + at;
    uint32_t left = size - at, head, body, off = 0;
    int i, k = 0, t, ps;
    memset(b, 0, sizeof *b);
    if (left < 32 + 2048 + 512)
        return 0;
    ps = (int)le16(h + 18);
    if (ps < 1 || ps > 128)
        return 0;
    head = 32 + 2048 + (uint32_t)ps * 512 + 512;
    body = (head + 2047) / 2048 * 2048;
    if (body >= left)
        return 0;
    b->mvol = h[24];
    for (i = 0; i < 128 && k < ps; i++) {
        const uint8_t *g = h + 32 + 16 * i;
        program *p = &b->p[i];
        if (!g[0])
            continue;
        p->n = g[0] > 16 ? 16 : g[0];
        p->mvol = g[1];
        p->mpan = g[4];
        for (t = 0; t < p->n; t++) {
            const uint8_t *q = h + 32 + 2048 + k * 512 + t * 32;
            tone *o = &p->t[t];
            o->mode = q[1], o->vol = q[2], o->pan = q[3], o->center = q[4], o->shift = q[5], o->lo = q[6], o->hi = q[7];
            o->pbmin = q[12], o->pbmax = q[13];
            o->ad1 = (uint16_t)le16(q + 16), o->ad2 = (uint16_t)le16(q + 18);
            o->vag = (int)le16(q + 22);
        }
        k++;
    }
    b->body = h + body;
    b->body_len = left - body;
    for (i = 0; i < 256; i++) {
        uint32_t n = le16(h + 32 + 2048 + ps * 512 + 2 * i) * 8u;
        b->at[i] = off;
        b->len[i] = off + n <= b->body_len ? n : 0;
        off += n;
    }
    return 1;
}

/* ---- a voice ---- */
static void next_block(const bank *b, voice *v)
{
    static const int K0[5] = { 0, 60, 115, 98, 122 }, K1[5] = { 0, 0, -52, -55, -60 };
    const uint8_t *p;
    int sh, f, i;
    v->s[0] = v->s[28], v->s[1] = v->s[29], v->s[2] = v->s[30];
    if (v->pos + 16 > b->body_len) {
        memset(v->s + 3, 0, 28 * sizeof v->s[0]);
        v->ended = 1;
        return;
    }
    p = b->body + v->pos;
    sh = p[0] & 15;
    f = p[0] >> 4 & 7;
    if (f > 4)
        f = 4;
    if (sh > 12)
        sh = 9;
    for (i = 0; i < 28; i++) {
        int n = p[2 + i / 2] >> (i & 1 ? 4 : 0) & 15;
        int x = (n >= 8 ? n - 16 : n) * 4096 / (1 << sh) + ((v->h1 * K0[f] + v->h2 * K1[f] + 32) >> 6);
        x = x > 32767 ? 32767 : x < -32768 ? -32768 : x;
        v->s[3 + i] = (int16_t)x;
        v->h2 = v->h1;
        v->h1 = x;
    }
    if (p[1] & 4)
        v->loop = v->pos;
    if (p[1] & 1) {
        v->ended = !(p[1] & 2);
        v->pos = v->loop;
    } else
        v->pos += 16;
}

static int pitch_of(const tone *t, int note, int bend)
{
    double semi = note - t->center + t->shift / 128.0;
    int p;
    if (bend > 64)
        semi += (bend - 64) * t->pbmax / 63.0;
    else if (bend < 64)
        semi -= (64 - bend) * t->pbmin / 64.0;
    p = (int)(4096.0 * pow(2.0, semi / 12.0));
    return p > 0x3FFF ? 0x3FFF : p;
}

static void pan(int *l, int *r, int p)
{
    if (p < 64)
        *r = *r * p / 63;
    else
        *l = *l * (127 - (p > 127 ? 127 : p)) / 63;
}

static void key_off(player *s, int ch, int note)
{
    int i;
    for (i = 0; i < 24; i++)
        if (s->v[i].on && s->v[i].ch == ch && s->v[i].note == note && s->v[i].stage < 3) {
            s->v[i].stage = 3;
            s->v[i].count = 0;
        }
}

static void key_on(player *s, int ch, int note, int vel)
{
    const program *p = &s->b.p[s->prog[ch]];
    int k, i;
    for (k = 0; k < p->n; k++) {
        const tone *t = &p->t[k];
        voice *v = NULL;
        int x, l, r;
        if (note < t->lo || note > t->hi || t->vag < 1 || t->vag > 255 || !s->b.len[t->vag])
            continue;
        for (i = 0; i < 24 && !v; i++)
            if (!s->v[i].on)
                v = &s->v[i];
        if (!v)   /* none free: the oldest, a released one first */
            for (v = &s->v[0], i = 1; i < 24; i++) {
                int a = s->v[i].stage == 3, b = v->stage == 3;
                if (a > b || (a == b && s->v[i].age < v->age))
                    v = &s->v[i];
            }
        memset(v, 0, sizeof *v);
        v->on = 1;
        v->ch = ch;
        v->note = note;
        v->t = t;
        v->age = s->age++;
        v->pos = v->loop = s->b.at[t->vag];
        v->reverb = (t->mode & 4) != 0;
        v->pitch = pitch_of(t, note, s->bend[ch]);
        x = vel * s->vol[ch] / 127 * s->expr[ch] / 127;
        x = x * s->b.mvol * 0x3FFF / 16129;
        l = r = (int)((int64_t)x * p->mvol * t->vol / 16129);
        pan(&l, &r, t->pan);
        pan(&l, &r, p->mpan);
        pan(&l, &r, s->pan[ch]);
        v->vl = (int)((int64_t)l * l / 0x3FFF);
        v->vr = (int)((int64_t)r * r / 0x3FFF);
        next_block(&s->b, v);
    }
}

/* the envelope: attack, decay, sustain, release */
static void envelope(voice *v)
{
    int a = v->t->ad1, d = v->t->ad2, ex, down, sh, st, wait, step, sustain = ((a & 15) + 1) * 0x800;
    if (v->count > 0) {
        v->count--;
        return;
    }
    if (v->stage == 0)
        ex = a >> 15 & 1, down = 0, sh = a >> 10 & 31, st = 7 - (a >> 8 & 3);
    else if (v->stage == 1)
        ex = 1, down = 1, sh = a >> 4 & 15, st = -8;
    else if (v->stage == 2)
        ex = d >> 15 & 1, down = d >> 14 & 1, sh = d >> 8 & 31, st = down ? -8 + (d >> 6 & 3) : 7 - (d >> 6 & 3);
    else
        ex = d >> 5 & 1, down = 1, sh = d & 31, st = -8;
    wait = 1 << (sh > 11 ? sh - 11 : 0);
    step = st * (1 << (sh < 11 ? 11 - sh : 0));
    if (ex && !down && v->level > 0x6000)
        wait *= 4;
    if (ex && down)
        step = (step * v->level) >> 15;
    v->level += step;
    v->count = wait - 1;
    if (v->level > 0x7FFF)
        v->level = 0x7FFF;
    if (v->level < 0)
        v->level = 0;
    if (v->stage == 0 && v->level >= 0x7FFF)
        v->stage = 1, v->count = 0;
    else if (v->stage == 1 && v->level <= sustain)
        v->stage = 2, v->count = 0;
    else if (v->stage == 3 && v->level == 0)
        v->on = 0;
}

/* ---- the reverb (22.05 kHz) ---- */
#define RSIZE (ROOM_BYTES / 2)
static float *cell(player *s, int at)
{
    int i = (s->rpos + at) % RSIZE;
    return &s->room[i < 0 ? i + RSIZE : i];
}

static void reverb(player *s, const float in[2], float out[2])
{
    const float *r = s->r;
    const int *a = s->a;
    int c;
    for (c = 0; c < 2; c++) {
        float x = in[c] * r[vLIN + c];
        float q = *cell(s, a[mLSAME + c] - 1), p = *cell(s, a[mLDIFF + c] - 1);
        float w = (x + *cell(s, a[dLSAME + c]) * r[vWALL] - q) * r[vIIR] + q;
        float z = (x + *cell(s, a[c ? dLDIFF : dRDIFF]) * r[vWALL] - p) * r[vIIR] + p;
        *cell(s, a[mLSAME + c]) = w;
        *cell(s, a[mLDIFF + c]) = z;
    }
    for (c = 0; c < 2; c++) {
        float o = r[vCOMB1] * *cell(s, a[mLCOMB1 + c]) + r[vCOMB2] * *cell(s, a[mLCOMB2 + c]) +
                  r[vCOMB3] * *cell(s, a[mLCOMB3 + c]) + r[vCOMB4] * *cell(s, a[mLCOMB4 + c]);
        o -= r[vAPF1] * *cell(s, a[mLAPF1 + c] - a[dAPF1]);
        *cell(s, a[mLAPF1 + c]) = o;
        o = o * r[vAPF1] + *cell(s, a[mLAPF1 + c] - a[dAPF1]);
        o -= r[vAPF2] * *cell(s, a[mLAPF2 + c] - a[dAPF2]);
        *cell(s, a[mLAPF2 + c]) = o;
        out[c] = o * r[vAPF2] + *cell(s, a[mLAPF2 + c] - a[dAPF2]);
    }
    s->rpos = (s->rpos + 1) % RSIZE;
}

/* the 39-tap half-band filter on a ring of the last samples (at: the newest one), size a power of two */
static float half_band(const float *ring, int at, int mask)
{
    float x = 16384.0f * ring[(at - 19) & mask];
    int k;
    for (k = 0; k < 10; k++)
        x += HALF[k] * (ring[(at - 2 * k) & mask] + ring[(at - 38 + 2 * k) & mask]);
    return x;
}

static void player_reset(player *s)
{
    int i;
    memset(s->v, 0, sizeof s->v);
    memset(s->room, 0, sizeof s->room);
    memset(s->in, 0, sizeof s->in);
    memset(s->up, 0, sizeof s->up);
    s->age = 0;
    s->rpos = s->in_at = s->up_at = 0;
    for (i = 0; i < 16; i++) {
        s->prog[i] = 0;
        s->vol[i] = s->expr[i] = 127;
        s->pan[i] = s->bend[i] = 64;
    }
    for (i = 0; i < 32; i++) {
        s->r[i] = (float)(int16_t)ROOM[i] / 32768.0f;
        s->a[i] = ROOM[i] * 4;
    }
    /* the interpolation table, in closed form (each 4 weights add up to 1) */
    for (i = 0; i < 512; i++) {
        double x = 0.5 + i, pi = 3.14159265358979;
        s->gauss[511 - i] = (float)(sin(pi * x * 2.048 / 1024) * ((cos(pi * x * 2 / 1023) - 1) * 0.5 +
                                    (cos(pi * x * 4 / 1023) - 1) * 0.08 + 1) / x);
    }
    for (i = 0; i < 128; i++) {
        float t = s->gauss[i] + s->gauss[i + 256] + s->gauss[511 - i] + s->gauss[255 - i];
        s->gauss[i] /= t, s->gauss[i + 256] /= t, s->gauss[511 - i] /= t, s->gauss[255 - i] /= t;
    }
}

/* one stereo sample */
static void mix(player *s, uint32_t i, float out[2])
{
    float d[2] = { 0, 0 }, w[2] = { 0, 0 };
    int k, c;
    for (k = 0; k < 24; k++) {
        voice *v = &s->v[k];
        float x, l, r;
        int j, g;
        if (!v->on)
            continue;
        j = (int)(v->frac >> 12);
        g = (int)(v->frac >> 4 & 255);
        x = s->gauss[255 - g] * v->s[j] + s->gauss[511 - g] * v->s[j + 1] + s->gauss[256 + g] * v->s[j + 2] +
            s->gauss[g] * v->s[j + 3];
        x *= (float)v->level / 32768.0f;
        l = x * (float)v->vl / 16384.0f;
        r = x * (float)v->vr / 16384.0f;
        d[0] += l, d[1] += r;
        if (v->reverb)
            w[0] += l, w[1] += r;
        envelope(v);
        v->frac += (uint32_t)v->pitch;
        while (v->frac >> 12 >= 28) {
            v->frac -= 28u << 12;
            if (v->ended) {
                v->on = 0;
                break;
            }
            next_block(&s->b, v);
        }
    }
    s->in_at = (s->in_at + 1) & 127;
    s->up_at = (s->up_at + 1) & 63;
    for (c = 0; c < 2; c++) {
        s->in[c][s->in_at] = w[c];
        s->up[c][s->up_at] = 0;
    }
    if (!(i & 1)) {
        float in[2], o[2];
        for (c = 0; c < 2; c++)
            in[c] = half_band(s->in[c], s->in_at, 127) / 32768.0f;
        reverb(s, in, o);
        for (c = 0; c < 2; c++)
            s->up[c][s->up_at] = o[c];
    }
    for (c = 0; c < 2; c++)
        out[c] = (d[c] + WET * half_band(s->up[c], s->up_at, 63) / 16384.0f) * GAIN;
}

/* ---- a song ---- */
typedef struct { const uint8_t *p, *end; int bad; } reader;
static int get(reader *r)
{
    if (r->p < r->end)
        return *r->p++;
    r->bad = 1;
    return 0;
}

static uint32_t delta(reader *r)
{
    uint32_t v = 0;
    int b, k = 0;
    do {
        b = get(r);
        v = v << 7 | (uint32_t)(b & 127);
    } while (b & 128 && ++k < 4);
    return v;
}

static int speed(int res, uint32_t us)   /* tenths of a tick per frame */
{
    int bpm = (int)((60000000u + us / 2) / us), x = res * bpm * 10;
    return x / 3600 + (x % 3600 > 1800);
}

typedef struct { float *x; uint32_t n, cap; } track;   /* stereo */

static int track_room(track *t, uint32_t n)
{
    float *q;
    uint32_t cap = t->cap ? t->cap : RATE * 60;
    if (n <= t->cap)
        return 1;
    while (cap < n)
        cap += cap / 2;
    q = (float *)realloc(t->x, (size_t)cap * 2 * sizeof *q);
    if (!q)
        return 0;
    t->x = q;
    t->cap = cap;
    return 1;
}

/* song number want of the SEP at d + at, played into t. Loop marks as sample positions in *start / *stop
   (0, 0: none). It ends 0.1 s after the loop's kept part does, or tail samples past a jingle's end. */
static int play(player *s, const uint8_t *d, uint32_t size, uint32_t at, int want, uint32_t jingle, track *t,
                uint32_t *start, uint32_t *stop)
{
    uint32_t q = at + 6, n = 0, us, i, end = RATE * 330u, first = 0;
    int k, res, step, st = 0, loop_st = 0, done = 0, heard = 0;
    int64_t wait, acc = 0;
    const uint8_t *loop = NULL;
    reader r;
    for (k = 0;; k++) {
        if (q + 13 > size || (int)be(d + q, 2) != k)
            return 0;
        n = be(d + q + 9, 4);
        if (n > size - q - 13)
            return 0;
        if (k == want)
            break;
        q += 13 + n;
    }
    res = (int)be(d + q + 2, 2);
    us = be(d + q + 4, 3);
    if (res < 1 || res > 960 || us < 50000)
        return 0;
    step = speed(res, us);
    if (step < 1)
        return 0;
    r.p = d + q + 13, r.end = r.p + n, r.bad = 0;
    player_reset(s);
    *start = *stop = 0;
    t->n = 0;
    wait = (int64_t)delta(&r) * 10;
    for (i = 0; i < end; i++) {
        if (i % FRAME == 0) {
            int guard = 0;
            if (i)
                acc += step;
            while (!done && wait <= acc) {
                int hi, c, a, b;
                acc -= wait;
                if (r.p < r.end && *r.p & 128)
                    st = get(&r);
                hi = st >> 4;
                c = st & 15;
                if (st == 0xFF) {
                    a = get(&r);
                    if (a == 0x51) {
                        us = (uint32_t)get(&r) << 16;
                        us |= (uint32_t)get(&r) << 8;
                        us |= (uint32_t)get(&r);
                        if (us >= 50000 && speed(res, us) > 0)
                            step = speed(res, us);
                    } else
                        done = 1;
                } else if (hi == 9 || hi == 8) {
                    a = get(&r) & 127, b = get(&r) & 127;
                    if (hi == 9 && b)
                        key_on(s, c, a, b);
                    else
                        key_off(s, c, a);
                } else if (hi == 0xB) {
                    a = get(&r), b = get(&r) & 127;
                    if (a == 7)
                        s->vol[c] = b;
                    else if (a == 10)
                        s->pan[c] = b;
                    else if (a == 11)
                        s->expr[c] = b;
                    else if (a == 99 && b == 20) {
                        loop = r.p, loop_st = st;
                        if (!*start && !*stop)
                            *start = i;
                    } else if (a == 99 && b == 30 && loop) {
                        if (!*stop && i > *start) {   /* the loop's length: how much is kept is known now */
                            uint32_t len = i - *start, in = len < 2 * RATE ? len : 2 * RATE;
                            *stop = i;
                            end = *start + in + len + RATE / 10 + FRAME;
                            if (*start + in < first)
                                end += first;
                        }
                        r.p = loop, st = loop_st;
                        if (++guard > 8)
                            return 0;
                    }
                } else if (hi == 0xC) {
                    s->prog[c] = get(&r) & 127;
                } else if (hi == 0xE) {
                    get(&r);
                    s->bend[c] = get(&r) & 127;
                    for (k = 0; k < 24; k++)
                        if (s->v[k].on && s->v[k].ch == c)
                            s->v[k].pitch = pitch_of(s->v[k].t, s->v[k].note, s->bend[c]);
                } else if (hi == 0xD)
                    get(&r);
                else if (hi == 0xA)
                    get(&r), get(&r);
                else
                    return 0;
                if (r.bad)
                    return 0;
                wait = (int64_t)delta(&r) * 10;
            }
        }
        if (!track_room(t, i + 1))
            return 0;
        mix(s, i, t->x + 2 * (size_t)i);
        t->n = i + 1;
        if (!heard && (fabsf(t->x[2 * (size_t)i]) > 30 || fabsf(t->x[2 * (size_t)i + 1]) > 30)) {
            heard = 1;
            first = i;
            if (jingle)
                end = i + jingle;
        }
    }
    return heard && (jingle || *stop);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24);
}

/* the kept part of a played song as a WAV */
static int save(const char *path, track *t, uint32_t start, uint32_t stop, uint32_t jingle)
{
    uint8_t head[44] = "RIFF\0\0\0\0WAVEfmt \x10\0\0\0\1\0\2\0", smpl[68] = "smpl\x3C", buf[4096];
    uint32_t first = 0, from, n, i, k, ls = 0, le = 0, o = 0;
    float *x = t->x;
    FILE *f;
    int ok;
    while (first < t->n && fabsf(x[2 * (size_t)first]) <= 30 && fabsf(x[2 * (size_t)first + 1]) <= 30)
        first++;
    from = first > 200 ? first - 200 : 0;
    if (jingle) {
        n = jingle < t->n - from ? jingle : t->n - from;
        for (k = n < 2205 ? n : 2205, i = 0; i < k; i++) {   /* (its end faded) */
            float g = 1.0f - (float)i / (float)k;
            x[2 * (size_t)(from + n - k + i)] *= g;
            x[2 * (size_t)(from + n - k + i) + 1] *= g;
        }
    } else {
        uint32_t len = stop - start, in = len < 2 * RATE ? len : 2 * RATE, s0 = start + in > from ? start + in : from, e = s0 + len;
        float worst = 0, loud = 1;
        const uint32_t fade = RATE / 10;
        if (e + fade > t->n)
            return 0;
        for (i = 0; i < 2 * fade; i++) {
            float a = fabsf(x[2 * (size_t)e + i] - x[2 * (size_t)s0 + i]), b = fabsf(x[2 * (size_t)s0 + i]);
            worst = a > worst ? a : worst;
            loud = b > loud ? b : loud;
        }
        k = s0 - from < fade ? s0 - from : fade;
        if (worst > 0.002f * loud)   /* a pass falls a tick differently: lead the end into what precedes the start */
            for (i = 0; i < k; i++) {
                float u = (float)i / (float)k;
                float *a = x + 2 * (size_t)(e - k + i), *b = x + 2 * (size_t)(s0 - k + i);
                a[0] += (b[0] - a[0]) * u;
                a[1] += (b[1] - a[1]) * u;
            }
        n = e + fade - from;
        ls = s0 - from;
        le = e - from - 1;
    }
    if (fopen_s(&f, path, "wb") != 0 || !f)
        return 0;
    put32(head + 4, 36 + n * 4 + (jingle ? 0 : 68));
    put32(head + 24, RATE);
    put32(head + 28, RATE * 4);
    head[32] = 4, head[34] = 16;
    memcpy(head + 36, "data", 4);
    put32(head + 40, n * 4);
    ok = fwrite(head, 1, 44, f) == 44;
    for (i = 0; i < n * 2 && ok; i++) {
        float y = x[2 * (size_t)from + i];
        int v = (int)floorf(y + 0.5f);
        v = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
        buf[o++] = (uint8_t)v;
        buf[o++] = (uint8_t)(v >> 8);
        if (o == sizeof buf || i + 1 == n * 2) {
            ok = fwrite(buf, 1, o, f) == o;
            o = 0;
        }
    }
    if (!jingle) {
        put32(smpl + 8 + 8, 1000000000u / RATE);
        put32(smpl + 8 + 12, 60);
        put32(smpl + 8 + 28, 1);
        put32(smpl + 8 + 36 + 8, ls);
        put32(smpl + 8 + 36 + 12, le);
        ok = ok && fwrite(smpl, 1, 68, f) == 68;
    }
    return fclose(f) == 0 && ok;
}

/* ---- the disc ---- */
typedef struct { const char *name; iso_ent e; int found; } lookup;
static void look(void *user, const iso_ent *e)
{
    lookup *l = (lookup *)user;
    if (!l->found && _stricmp(e->name, l->name) == 0) {
        l->e = *e;
        l->found = 1;
    }
}

static int enter(iso *d, iso_ent *dir, const char *name)
{
    lookup l;
    memset(&l, 0, sizeof l);
    l.name = name;
    if (!iso_each(d, dir, look, &l) || !l.found)
        return 0;
    *dir = l.e;
    return 1;
}

static uint8_t *disc_file(iso *d, const iso_ent *dat, const char *name, uint32_t *size)
{
    char n[32];
    iso_ent e = *dat;
    uint8_t *p;
    snprintf(n, sizeof n, "%s.BIN", name);
    if (!enter(d, &e, n) || e.is_dir || e.size < 4096 || e.size > 32u << 20)
        return NULL;
    p = (uint8_t *)malloc(e.size);
    if (p && !iso_read(d, &e, p)) {
        free(p);
        p = NULL;
    }
    *size = e.size;
    return p;
}

static int song_path(char *out, size_t n, const char *home, const char *name)
{
    return snprintf(out, n, "%s\\" FOLDER "\\%s", home, name) < (int)n;
}

static void track_name(char *out, size_t n, int track)
{
    snprintf(out, n, "MUSIC%02X.WAV", (unsigned)track & 0xFF);
}

int ps1music_built(const char *home)
{
    char p[MAX_PATH];
    return song_path(p, sizeof p, home, MARKER) && GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES;
}

static void remove_songs(const char *home)
{
    char p[MAX_PATH], name[32];
    int i;
    song_path(p, sizeof p, home, MARKER);
    DeleteFileA(p);
    for (i = 0; i < NSONGS; i++) {
        track_name(name, sizeof name, SONGS[i].track);
        song_path(p, sizeof p, home, name);
        DeleteFileA(p);
    }
}

int ps1music_build(const char *home, const char *image, FILE *img, char *msg, size_t n, volatile float *progress)
{
    static const char NOT_IT[] = "That disc image isn't Mega Man Legends for the PlayStation";
    char err[200] = "", p[MAX_PATH], name[32];
    iso *d = img ? iso_open_file(img, err, sizeof err) : iso_open(image, err, sizeof err);
    iso_ent dat;
    uint8_t *file = NULL, *far_file = NULL;
    uint32_t size = 0, far_size = 0;
    const char *loaded = "";
    player *s = NULL;
    track t = { NULL, 0, 0 };
    FILE *f;
    int i, ok = 0;
    *progress = 0;
    snprintf(msg, n, "%s", "");
    if (!d) {
        snprintf(msg, n, "%s", err[0] ? err : "That disc image can't be read");
        return 0;
    }
    iso_root(d, &dat);
    if (!enter(d, &dat, "CDDATA") || !enter(d, &dat, "DAT")) {
        snprintf(msg, n, "%s", NOT_IT);
        goto end;
    }
    s = (player *)calloc(1, sizeof *s);
    if (!s)
        goto end;
    snprintf(p, sizeof p, "%s\\Modernization", home);
    CreateDirectoryA(p, NULL);
    snprintf(p, sizeof p, "%s\\" FOLDER, home);
    CreateDirectoryA(p, NULL);
    remove_songs(home);
    for (i = 0; i < NSONGS; i++) {
        const song_def *g = &SONGS[i];
        const uint8_t *bf;
        uint32_t at, sep = 0, vab = 0, bs, start, stop;
        int have = 0;
        if (strcmp(loaded, g->file) != 0) {
            free(file);
            file = disc_file(d, &dat, g->file, &size);
            loaded = g->file;
        }
        if (!file) {
            snprintf(msg, n, "%s", i ? "That disc image isn't complete" : NOT_IT);
            goto end;
        }
        for (at = 0; at + 64 <= size; at += 2048) {
            if (memcmp(file + at, "pQES", 4) == 0) {
                sep = at;
                break;
            }
            if (memcmp(file + at, "pBAV", 4) == 0)
                vab = at, have = 1;
        }
        bf = file, bs = size;
        if (strcmp(g->file, FAR_SONG) == 0) {
            far_file = disc_file(d, &dat, FAR_BANK, &far_size);
            bf = far_file, bs = far_size, vab = FAR_BANK_AT;
            have = bf && vab + 4 <= bs && memcmp(bf + vab, "pBAV", 4) == 0;
        }
        if (!sep || !have || !load_bank(&s->b, bf, bs, vab)) {
            snprintf(msg, n, "%s", NOT_IT);
            goto end;
        }
        if (!play(s, file, size, sep, g->song, g->jingle, &t, &start, &stop)) {
            snprintf(msg, n, "A song couldn't be read from the disc image (%s, %d)", g->file, g->song + 1);
            goto end;
        }
        track_name(name, sizeof name, g->track);
        song_path(p, sizeof p, home, name);
        if (!save(p, &t, start, stop, g->jingle)) {
            snprintf(msg, n, "%s", "The music couldn't be written: is there enough free space? (about 400 MB)");
            goto end;
        }
        *progress = (float)(i + 1) / NSONGS;
    }
    song_path(p, sizeof p, home, MARKER);
    if (fopen_s(&f, p, "w") == 0 && f) {
        ok = fputs("The PlayStation version's music, made from your own disc. The start menu makes it again if you delete this folder.\n", f) >= 0;
        ok = fclose(f) == 0 && ok;
    }
end:
    if (!ok) {
        if (!msg[0])
            snprintf(msg, n, "%s", "The music couldn't be made (not enough memory or free space)");
        if (s)
            remove_songs(home);
    }
    free(file);
    free(far_file);
    free(t.x);
    free(s);
    iso_close(d);
    log_printf("ps1music: %s", ok ? "built" : msg);
    return ok;
}

/* ---- playing it ---- */
#define G_FILE_TABLE GA(0x511520u)   /* char *[]: BGM\MUSIC00.WAV .. MUSIC3D.WAV first (music_keep.c) */

static int wanted(const char *ini, const char *home)
{
    char v[32];
    GetPrivateProfileStringA("general", "music", "original", v, sizeof v, ini);
    return _stricmp(v, "playstation") == 0 && ps1music_built(home);
}

static int song_of(int track)
{
    int i;
    for (i = 0; i < (int)(sizeof SAME / sizeof SAME[0]); i++)
        if (SAME[i][0] == track)
            return SAME[i][1];
    return track;
}

int ps1music_file(const char *ini, const char *home, const char *bgm_name, char *path, size_t n)
{
    char name[32];
    long track;
    if (_strnicmp(bgm_name, "MUSIC", 5) != 0 || !wanted(ini, home))
        return 0;
    track = strtol(bgm_name + 5, NULL, 16);
    if (track < 0 || track >= NMUSIC)
        return 0;
    track_name(name, sizeof name, song_of((int)track));
    return song_path(path, n, home, name);
}

void ps1music_install(const char *ini, const char *home)
{
#ifdef MML_RUNNER
    int i, k = 0;
    if (!wanted(ini, home))
        return;
    for (i = 0; i < NMUSIC; i++) {
        uint32_t old = GVAR(uint32_t, G_FILE_TABLE + 4u * (uint32_t)i), to;
        char p[MAX_PATH], name[32];
        if (old < 0x400000u || strncmp((const char *)GUEST(old), "BGM\\MUSIC", 9) != 0)
            continue;
        track_name(name, sizeof name, song_of(i));
        if (!song_path(p, sizeof p, home, name) || GetFileAttributesA(p) == INVALID_FILE_ATTRIBUTES ||
            !(to = guest_alloc(strlen(p) + 1)))
            continue;
        memcpy(GUEST(to), p, strlen(p) + 1);
        GVAR(uint32_t, G_FILE_TABLE + 4u * (uint32_t)i) = to;
        k++;
    }
    log_printf("ps1music: the PlayStation version's music (%d of %d tracks)", k, NMUSIC);
#else
    /* the original engine plays through Windows' DirectSound, which has no loop points */
    if (wanted(ini, home))
        log_printf("ps1music: the original engine keeps the PC version's music");
#endif
}

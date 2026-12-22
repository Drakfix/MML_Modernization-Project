/* See wavfile.h. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wavfile.h"

static uint32_t rd32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static unsigned rd16(const uint8_t *p)
{
    return p[0] | (unsigned)p[1] << 8;
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24);
}

typedef struct {
    unsigned tag, channels, bits, align;
    uint32_t rate;
    const uint8_t *data;
    size_t size;
    int has_loop;
    uint32_t loop_start, loop_last;
} layout;

static int is_riff(const uint8_t *d, size_t n)
{
    return n >= 12 && (memcmp(d, "RIFF", 4) == 0 || memcmp(d, "RF64", 4) == 0) && memcmp(d + 8, "WAVE", 4) == 0;
}

static int parse(const uint8_t *d, size_t n, layout *l)
{
    size_t p = 12;
    memset(l, 0, sizeof *l);
    if (!is_riff(d, n))
        return 0;
    while (p + 8 <= n) {
        const uint8_t *c = d + p + 8;
        size_t left = n - p - 8, size = rd32(d + p + 4), next;
        if (size > left)   /* cut short, or a size the program never filled in */
            size = left;
        if (memcmp(d + p, "fmt ", 4) == 0 && size >= 16) {
            l->tag = rd16(c);
            l->channels = rd16(c + 2);
            l->rate = rd32(c + 4);
            l->align = rd16(c + 12);
            l->bits = rd16(c + 14);
            if (l->tag == 0xFFFE && size >= 26)   /* WAVE_FORMAT_EXTENSIBLE: the real one is further on */
                l->tag = rd16(c + 24);
        } else if (memcmp(d + p, "data", 4) == 0 && !l->data) {
            l->data = c;
            l->size = size;
        } else if (memcmp(d + p, "smpl", 4) == 0 && size >= 60 && rd32(c + 28) > 0 && !l->has_loop) {
            l->loop_start = rd32(c + 44);
            l->loop_last = rd32(c + 48);
            l->has_loop = l->loop_start < l->loop_last;
        }
        next = p + 8 + size + (size & 1);
        p = next;
    }
    return l->data && l->channels && l->rate && l->align;
}

int wav_plain(const uint8_t *d, size_t n)
{
    layout l;
    size_t p;
    int k;
    /* what the game does: the format from byte 20 on, then from chunk to chunk without pad bytes */
    if (!parse(d, n, &l) || memcmp(d + 12, "fmt ", 4) != 0 || rd16(d + 20) != 1 || l.channels > 2 ||
        (l.bits != 8 && l.bits != 16) || l.align != l.channels * l.bits / 8)
        return 0;
    p = (size_t)rd32(d + 16) + 20;
    for (k = 0; k < 64 && p + 8 <= n; k++) {
        if (memcmp(d + p, "data", 4) == 0)
            return d + p + 8 == l.data && rd32(d + p + 4) == l.size;
        p += (size_t)rd32(d + p + 4) + 8;
    }
    return 0;
}

int wav_decode(const uint8_t *d, size_t n, wav_pcm *out, char *why, size_t whyn)
{
    layout l;
    unsigned bytes, c, ch;
    size_t frames, i;
    memset(out, 0, sizeof *out);
    if (!parse(d, n, &l)) {
        snprintf(why, whyn, "%s", is_riff(d, n) ? "it has no samples" : "it isn't a WAV file");
        return 0;
    }
    bytes = l.align / l.channels;
    if (!((l.tag == 1 && bytes >= 1 && bytes <= 4) || (l.tag == 3 && (bytes == 4 || bytes == 8))) || l.rate < 1000 ||
        l.rate > 768000 || l.channels > 16) {
        snprintf(why, whyn, "format %u, %u bits, isn't supported: save it as PCM or float", l.tag, l.bits);
        return 0;
    }
    frames = l.size / l.align;
    if (!frames || frames > 0x10000000u) {
        snprintf(why, whyn, "%s", frames ? "it is too long" : "it has no samples");
        return 0;
    }
    ch = l.channels > 2 ? 2 : l.channels;
    out->pcm = (int16_t *)malloc(frames * ch * 2);
    if (!out->pcm) {
        snprintf(why, whyn, "%s", "out of memory");
        return 0;
    }
    for (i = 0; i < frames; i++)
        for (c = 0; c < ch; c++) {
            const uint8_t *s = l.data + i * l.align + c * bytes;
            int v;
            if (l.tag == 3) {
                double x;
                if (bytes == 4) {
                    float f;
                    memcpy(&f, s, 4);
                    x = f;
                } else
                    memcpy(&x, s, 8);
                x = x * 32767.0;
                v = x >= 32767.0 ? 32767 : x <= -32768.0 ? -32768 : x == x ? (int)floor(x + 0.5) : 0;
            } else if (bytes == 1)
                v = ((int)s[0] - 128) * 256;
            else   /* the two high bytes, rounded with the next one */
                v = (int16_t)rd16(s + bytes - 2) + (bytes > 2 ? s[bytes - 3] >> 7 : 0);
            out->pcm[i * ch + c] = (int16_t)(v > 32767 ? 32767 : v);
        }
    out->channels = (int)ch;
    out->rate = (int)l.rate;
    out->frames = (uint32_t)frames;
    out->has_loop = l.has_loop && l.loop_last < frames;
    out->loop_start = l.loop_start;
    out->loop_last = l.loop_last;
    return 1;
}

uint8_t *wav_tidy(const uint8_t *d, size_t n, size_t *out_n, char *why, size_t whyn)
{
    wav_pcm w;
    uint32_t size, total;
    uint8_t *o;
    if (!wav_decode(d, n, &w, why, whyn))
        return NULL;
    size = w.frames * (uint32_t)w.channels * 2;
    total = 44 + size + (w.has_loop ? 68 : 0);
    o = (uint8_t *)calloc(1, total);
    if (!o) {
        free(w.pcm);
        snprintf(why, whyn, "%s", "out of memory");
        return NULL;
    }
    memcpy(o, "RIFF\0\0\0\0WAVEfmt \x10\0\0\0\1\0", 22);
    wr32(o + 4, total - 8);
    o[22] = (uint8_t)w.channels;
    wr32(o + 24, (uint32_t)w.rate);
    wr32(o + 28, (uint32_t)(w.rate * w.channels * 2));
    o[32] = (uint8_t)(w.channels * 2);
    o[34] = 16;
    memcpy(o + 36, "data", 4);
    wr32(o + 40, size);
    memcpy(o + 44, w.pcm, size);
    if (w.has_loop) {
        uint8_t *s = o + 44 + size;
        memcpy(s, "smpl", 4);
        wr32(s + 4, 60);
        wr32(s + 8 + 28, 1);
        wr32(s + 8 + 44, w.loop_start);
        wr32(s + 8 + 48, w.loop_last);
    }
    free(w.pcm);
    *out_n = total;
    return o;
}

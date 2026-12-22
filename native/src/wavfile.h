#pragma once
/* WAV files as audio programs write them: 8 to 32-bit PCM and float, with any other chunks around the
 * samples (wavfile.c). The game itself only reads plain 8 and 16-bit PCM. */
#include <stddef.h>
#include <stdint.h>

typedef struct {
    int channels, rate;          /* 1 or 2 channels (more: the first two) */
    uint32_t frames;
    int16_t *pcm;                /* free() it */
    int has_loop;
    uint32_t loop_start, loop_last;   /* the first loop of a "smpl" chunk, frames (the last one included) */
} wav_pcm;

/* 0: not usable, why says so */
int wav_decode(const uint8_t *d, size_t n, wav_pcm *out, char *why, size_t whyn);
/* the game's own reader copes with this file */
int wav_plain(const uint8_t *d, size_t n);
/* the file as the game can read it (format, samples, loop), 16 bits: a new allocation, or NULL (why) */
uint8_t *wav_tidy(const uint8_t *d, size_t n, size_t *out_n, char *why, size_t whyn);

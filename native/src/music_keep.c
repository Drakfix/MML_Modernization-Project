/* Music that carries on into the next area (GitHub issue #45: walking from the Support Car to
 * Downtown, the Apple Market and a shop restarted the town theme each time).
 *
 * The PC version starts the area's music over on every load: a stage change fades it out (0x49FCA0,
 * FUN_004D9040(0x10)), stops it (0x49FCCE, FUN_004D8E21) and FUN_004D89E4 loads the file again and
 * plays it from the start. A room change within a stage already skips the fade when the next room has
 * the same music (FUN_004D87EE), but still ends in FUN_004D89E4. With the same track on both sides:
 * no fade, no stop, and a request for the music that is already playing does nothing (which is all
 * a door needs: FUN_004D87EE already leaves the music alone). A different
 * track, or one that has stopped, starts as before. [general] music_continue=0 keeps the original
 * behaviour.
 *
 * Also [debug] bgm_log=1: logs each music the game starts (FUN_004D89E4 with bit 31 set in EAX:
 * the music ID, whose low word indexes the file name table at 0x511520) as
 * "bgm: id 8000003D BGM\MUSIC3D.WAV" (GitHub issue #40: the Game Over music). */
#include <windows.h>
#include <stdint.h>
#include <string.h>

#include "guest.h"
#include "hook.h"
#include "log.h"
#include "music_keep.h"
#include "recomp.h"
#include "soundpack.h"
#include "volume.h"

#define G_FN_PLAY_MUSIC     GA(0x4D89E4u)   /* EAX = ID (bit 31: music), EDX = flags */
#define G_FN_PLAY_AT        GA(0x4D8BC3u)   /* EAX = sound ID, EDX = -> {x, z} of the source: a sound placed in the world */
#define G_CHANNELS          0x55D440u       /* per channel (stride 16): the bank entry that holds it */
#define G_PLAYER_POS        0x5F8364u       /* the player: +0x12 / +0x16 hold x / z in the high words */
#define G_SITE_LOAD_FADE    GA(0x49FCA0u)   /* stage change: call FUN_004D9040, EAX = 0x10 */
#define G_SITE_LOAD_STOP    GA(0x49FCCEu)   /* stage change: call FUN_004D8E21 (stop the music) */
#define G_FN_SOUND_STOP     GA(0x4FA36Bu)   /* EAX = entry */
#define G_FN_SOUND_PLAYING  GA(0x4FA4D2u)   /* EAX = entry; returns 0 when neither buffer plays */
#define G_FILE_TABLE        GA(0x511520u)   /* char *[]: every file the game loads, by index */
#define G_SOUND_INFO        GA(0x539914u)   /* per bank ID - 0x80: {bank, slot, ?, channel} */
#define G_ROOM_MUSIC        GA(0x53A180u)   /* per stage: int32 sound per room */
#define G_STAGE_SOUND_FN    GA(0x53A200u)   /* per stage: 0, or a function that sets its table (story) */
#define G_MUSIC_ENTRY       0x55D430u       /* .bss: the same in the Japanese program */
#define G_MUSIC_ID          0x55D5D0u       /* the music last started */
#define G_STAGE             0x77E7D4u   /* the area now */
#define G_ROOM              0x77E7D5u
#define G_NEXT_STAGE        0x77EA5Eu
#define G_NEXT_ROOM         0x77EA5Fu

static int g_log, g_keep, g_fix_text_music, g_loud;
static uint32_t g_no_entry;   /* a sound entry with nothing in it: stopping it does nothing */
static uint32_t g_no_sound;   /* a sound-bank ID of no bank: FUN_004D89E4 then does nothing */
static int g_crossing;        /* the stage being loaded has the music that is playing */
static int g_skip_stop;       /* the next stop of the music is the stage change's */

#ifndef MML_RUNNER
#pragma warning(push)
#pragma warning(disable: 4100)   /* (the arguments are read from the stack) */
static __declspec(naked) uint32_t __cdecl x86_watcall(uint32_t fn, uint32_t eax)
{
    __asm {
        push ebx
        push esi
        push edi
        push ebp
        mov ecx, [esp + 20]
        mov eax, [esp + 24]
        xor ebx, ebx
        xor edx, edx
        call ecx
        pop ebp
        pop edi
        pop esi
        pop ebx
        ret
    }
}
#pragma warning(pop)
#endif

static uint32_t call_game(uint32_t fn, uint32_t eax)
{
#ifndef MML_RUNNER
    if (!recomp_in_shim())
        return x86_watcall(fn, eax);
#endif
    {
        uint32_t regs[4];
        regs[0] = eax, regs[1] = regs[2] = regs[3] = 0;
        return recomp_call_watcall(fn, regs, 0, NULL);
    }
}

static const char *track_name(uint32_t id)
{
    uint32_t p = GVAR(uint32_t, G_FILE_TABLE + 4u * (id & 0xFFFFu));
    return p >= 0x509000u ? (const char *)GUEST(p) : "?";   /* (ps1music.c's names lie past the program) */
}

/* that track is the one playing now */
static int playing(uint32_t id)
{
    return (id & 0x80000000u) && id != 0xFFFFFFFFu && id == GVAR(uint32_t, G_MUSIC_ID) &&
           (call_game(G_FN_SOUND_PLAYING, G_MUSIC_ENTRY) & 0xFFu) != 0;
}

static void on_load_fade(regs_t *r)
{
    uint32_t stage = GVAR(uint8_t, G_NEXT_STAGE), room = GVAR(uint8_t, G_NEXT_ROOM);
    uint32_t fn, table, id = 0xFFFFFFFFu;
    g_crossing = g_skip_stop = 0;
    if (stage >= 0x20)
        return;
    fn = GVAR(uint32_t, G_STAGE_SOUND_FN + 4u * stage);
    if (fn)
        call_game(fn, 1);   /* (as the game does before comparing, FUN_004D87EE) */
    table = GVAR(uint32_t, G_ROOM_MUSIC + 4u * stage);
    if (table)
        id = GVAR(uint32_t, table + 4u * room);
    if (g_log)
        log_printf("bgm: loading stage %02X room %u, music %08X, playing %08X", stage, room, id,
                   GVAR(uint32_t, G_MUSIC_ID));
    if (!playing(id))
        return;
    r->eax = 0;   /* no fade */
    g_crossing = 1;
}

static void on_load_stop(regs_t *r)
{
    (void)r;
    g_skip_stop = g_crossing;
    g_crossing = 0;
}

static void on_sound_stop(regs_t *r)
{
    if (!g_skip_stop || r->eax != G_MUSIC_ENTRY)
        return;
    g_skip_stop = 0;
    r->eax = g_no_entry;
}

/* [general] louder_explosions: the explosions (the sounds of channel 23) are as loud as the other effects and
 * overlap. The PC release's sound bank has the PlayStation's tone volumes in its samples (the boss's
 * explosion, 0x91, is a 3000-sample blip 20 dB below full scale), and the game lets one sound of a channel
 * play at a time: each explosion cuts the one before.
 * The Jet Skates share the channel: their engine (0x8C, a start and a part that loops) runs until the sound
 * of stopping (0x8E) takes the channel from it. Neither is an explosion, and a sound that loops is always
 * left for the game to stop. */
#define LOUD_CHANNEL 23u
#define SND_SKATES      0x8Cu
#define SND_SKATES_STOP 0x8Eu
#define LOUD_PEAK    0.75f   /* the loudest effects peak at 0.6 to 0.8 */
#define LOUD_MAX     8.0f

/* a sound part (a RIFF WAVE in the game's memory), scaled up to the peak the loud effects have */
static void louden_part(uint32_t part)
{
    uint8_t *w;
    uint32_t end, p, bits = 0, n = 0, i;
    uint8_t *pcm = NULL;
    float gain, top = 0.0f;
    if (!part)
        return;
    w = (uint8_t *)GUEST(part);
    if (memcmp(w, "RIFF", 4) != 0 || memcmp(w + 8, "WAVE", 4) != 0)
        return;
    memcpy(&end, w + 4, 4);
    if (end > 0x400000u)
        return;
    end += 8;
    for (p = 12; p + 8 <= end;) {
        uint32_t sz;
        memcpy(&sz, w + p + 4, 4);
        if (!memcmp(w + p, "fmt ", 4) && p + 8 + 16 <= end) {
            uint16_t b;
            memcpy(&b, w + p + 8 + 14, 2);
            bits = b;
        } else if (!memcmp(w + p, "data", 4)) {
            pcm = w + p + 8;
            n = sz;
            if (p + 8 + n > end)
                n = end - p - 8;
            break;
        }
        p += 8 + sz + (sz & 1u);
    }
    if (!pcm || !n || (bits != 8 && bits != 16) || soundpack_has(pcm, n))   /* (a sound pack has its own version) */
        return;
    if (bits == 8) {
        for (i = 0; i < n; i++) {
            float v = pcm[i] < 128 ? 128.0f - (float)pcm[i] : (float)pcm[i] - 128.0f;
            if (v > top)
                top = v;
        }
        top /= 128.0f;
    } else {
        const int16_t *s = (const int16_t *)pcm;
        for (i = 0; i < n / 2; i++) {
            float v = s[i] < 0 ? -(float)s[i] : (float)s[i];
            if (v > top)
                top = v;
        }
        top /= 32768.0f;
    }
    if (top <= 0.0f)
        return;
    gain = LOUD_PEAK / top;
    if (gain < 1.05f)   /* (already loud: or done before) */
        return;
    if (gain > LOUD_MAX)
        gain = LOUD_MAX;
    if (bits == 8) {
        for (i = 0; i < n; i++) {
            float v = ((float)pcm[i] - 128.0f) * gain + 128.0f;
            pcm[i] = (uint8_t)(v < 0.0f ? 0.0f : v > 255.0f ? 255.0f : v + 0.5f);
        }
    } else {
        int16_t *s = (int16_t *)pcm;
        for (i = 0; i < n / 2; i++) {
            float v = (float)s[i] * gain;
            s[i] = (int16_t)(v < -32768.0f ? -32768.0f : v > 32767.0f ? 32767.0f : v);
        }
    }
    if (g_log)
        log_printf("sound: an explosion sample made %.1fx louder (peak %.2f)", gain, top);
}

static int loops(uint32_t entry)   /* a bank entry with a part that loops (the second one) */
{
    return GVAR(uint32_t, entry + 4) != 0;
}

/* Before the game plays a sound (FUN_004D89E4, FUN_004D8BC3): an explosion gets louder samples while its
 * bank entry has no buffer yet (the game copies the samples into the buffer when it makes it), is not cut
 * by what its channel holds (the game stops the holder first: there is none), and its buffers may be started
 * again while they play (our mixer lets the earlier start play on: dsound_overlap). */
static void loud_sound(uint32_t id)
{
    uint32_t entry = 0, holder;
    const uint8_t *info;
    int b;
    if (!g_loud || id < 0x80u || id >= 0x280u || id == SND_SKATES || id == SND_SKATES_STOP)
        return;
    info = (const uint8_t *)GUEST(G_SOUND_INFO + (id - 0x80u) * 4u);
    if (info[3] != LOUD_CHANNEL)
        return;
    for (b = 0; b < 5; b++)
        if (GVAR(uint32_t, 0x562204u + 0x808u * (uint32_t)b) == info[0]) {
            entry = 0x56220Cu + 0x10u * info[1] + 0x808u * (uint32_t)b;
            break;
        }
    if (!entry || loops(entry))
        return;
    if (!GVAR(uint32_t, entry + 8))
        louden_part(GVAR(uint32_t, entry));
#ifdef MML_RUNNER
    if (GVAR(uint32_t, entry + 8))
        dsound_overlap(GVAR(uint32_t, entry + 8));
#endif
    holder = GVAR(uint32_t, G_CHANNELS + 0x10u * LOUD_CHANNEL);
    if (holder && !loops(holder))
        GVAR(uint32_t, G_CHANNELS + 0x10u * LOUD_CHANNEL) = 0;
}

/* Issue #48: the elevator's sound dropped out. The game places a sound in the world (FUN_004D8BC3) by
 * stopping whatever holds the sound's channel, taking the channel and, from 3000 units away, setting
 * the volume to nothing. Three far-off sources do so every frame, so the one that shares the elevator's
 * channel stopped the elevator the moment it started. A sound too far to hear no longer touches a
 * channel held by another: the call is turned into one for a sound of no bank, which does nothing. */
static void on_play_at(regs_t *r)
{
    uint32_t id = r->eax, src = r->edx, entry = 0, cur;
    const uint8_t *info;
    int b;
    int32_t dx, dz;
    loud_sound(id);
    if (id < 0x80u || id >= 0x280u || !src)
        return;
    info = (const uint8_t *)GUEST(G_SOUND_INFO + (id - 0x80u) * 4u);
    for (b = 0; b < 5; b++)
        if (GVAR(uint32_t, 0x562204u + 0x808u * (uint32_t)b) == info[0]) {
            entry = 0x56220Cu + 0x10u * info[1] + 0x808u * (uint32_t)b;
            break;
        }
    if (!entry)
        return;
    cur = GVAR(uint32_t, G_CHANNELS + 0x10u * info[3]);
    if (!cur || cur == entry)
        return;
    dx = (GVAR(int32_t, G_PLAYER_POS + 0x12u) >> 16) - (int32_t)GVAR(int16_t, src);
    dz = (GVAR(int32_t, G_PLAYER_POS + 0x16u) >> 16) - (GVAR(int32_t, src + 2u) >> 16);
    if ((int64_t)dx * dx + (int64_t)dz * dz < 3000 * 3000)
        return;
    r->eax = g_no_sound;
}

/* The songs that play once: the game's own code starts them with bit 16 set (a part that doesn't loop), and
 * 1E to 20, which only the scripts name, are copies of 1A to 1C (a minigame lost, won, won with a record). */
static int plays_once(uint32_t track)
{
    return track == 0x05u || track == 0x15u || (track >= 0x1Au && track <= 0x1Cu) ||
           (track >= 0x1Eu && track <= 0x20u) || (track >= 0x22u && track <= 0x24u) || track == 0x3Du;
}

static void on_play_music(regs_t *r)
{
    uint32_t id = r->eax;
    if (g_log > 1)
        log_printf("bgm: call id %08X edx %08X (stage %02X room %u, music playing %08X)", id, r->edx,
                   GVAR(uint8_t, G_STAGE), GVAR(uint8_t, G_ROOM), GVAR(uint32_t, G_MUSIC_ID));
    /* Issues #58 and #28: the "play music" command of the game's message scripts (FUN_004A1552) calls
     * FUN_004D89E4 with the bare track number, and the music bit (31) never gets set, so the call is
     * taken for the sound bank entry (id - 0x80, below the table) and plays nothing: the boss theme
     * of the three Blumebears (MUSIC04) never started, the cutscene's carried on through the fight.
     * No sound has an ID below 0x80, so such a call is a track number. A jingle has to play once: the
     * script then waits for the music to end, and one that loops leaves the race minigame stuck (#63). */
    if (id < 0x3Eu && g_fix_text_music) {   /* (MUSIC00..MUSIC3D) */
        id |= plays_once(id) ? 0x80010000u : 0x80000000u;
        r->eax = id;
        if (g_log)
            log_printf("bgm: message script asks for track %u, %s", id & 0xFFFFu, track_name(id));
    }
    if (!(id & 0x80000000u)) {
        loud_sound(id);
        return;
    }
    if (g_keep && playing(id)) {
        r->eax = g_no_sound;
        if (g_log)
            log_printf("bgm: id %08X %s carries on (stage %02X room %u)", id, track_name(id),
                       GVAR(uint8_t, G_STAGE), GVAR(uint8_t, G_ROOM));
    } else if (g_log) {
        log_printf("bgm: id %08X %s (stage %02X room %u)", id, track_name(id), GVAR(uint8_t, G_STAGE),
                   GVAR(uint8_t, G_ROOM));
    }
}

void music_keep_install(const char *ini)
{
    static const uint8_t play[] = { 0x51, 0x56, 0x57, 0x55, 0x83, 0xEC, 0x0C };
    static const uint8_t fade[] = { 0xE8, 0x9B, 0x93, 0x03, 0x00 };
    static const uint8_t stop[] = { 0xE8, 0x4E, 0x91, 0x03, 0x00 };
    static const uint8_t entry_stop[] = { 0x53, 0x51, 0x52, 0x57, 0x89, 0xC3 };
    static const uint8_t play_at[] = { 0x53, 0x51, 0x56, 0x57, 0x55, 0x89, 0xE5 };
    uint32_t dummy;
    g_log = (int)GetPrivateProfileIntA("debug", "bgm_log", 0, ini);
    g_keep = (int)GetPrivateProfileIntA("general", "music_continue", 1, ini);
    g_fix_text_music = (int)GetPrivateProfileIntA("general", "script_music", 1, ini);
    g_loud = (int)GetPrivateProfileIntA("general", "louder_explosions", 0, ini);
    dummy = guest_alloc(32);
    if (!dummy)
        return;
    g_no_entry = dummy;
    GVAR(uint32_t, g_no_entry) = 0xFFFFFFFFu;
    /* a "sound info" whose bank number (0xFE) no loaded bank has, and the ID that reads it */
    GVAR(uint32_t, dummy + 16) = 0xFEu;
    g_no_sound = ((dummy + 16 - G_SOUND_INFO) >> 2) + 0x80u;
    if (!hook_mid(G_FN_PLAY_AT, sizeof play_at, play_at, on_play_at))
        log_printf("sound: the function that places sounds isn't where expected");
    if (!hook_mid(G_FN_PLAY_MUSIC, sizeof play, play, on_play_music)) {
        log_printf("bgm: the music function isn't where expected");
        g_keep = 0;
        return;
    }
    if (!g_keep)
        return;
    if (!hook_mid(G_SITE_LOAD_FADE, sizeof fade, fade, on_load_fade) ||
        !hook_mid(G_SITE_LOAD_STOP, sizeof stop, stop, on_load_stop) ||
        !hook_mid(G_FN_SOUND_STOP, sizeof entry_stop, entry_stop, on_sound_stop))
        log_printf("bgm: stage change hooks failed, the music starts over between stages");
}

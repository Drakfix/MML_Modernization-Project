/* [debug] bgm_log=1: logs each music the game starts (FUN_004D89E4 with bit 31 set in EAX: the
 * music ID, whose low word indexes the file name table at 0x511520) as "bgm: id 8000003D BGM\MUSIC3D.WAV".
 * For finding out which BGM file plays where (GitHub issue #40: the Game Over music). */
#include <windows.h>
#include <stdint.h>

#include "bgmlog.h"
#include "guest.h"
#include "hook.h"
#include "log.h"
#include "recomp.h"

#ifndef MML_RUNNER

#define G_FN_PLAY_MUSIC  GA(0x4D89E4u)   /* EAX = ID (bit 31: music), EDX = flags */
#define G_FILE_TABLE     GA(0x511520u)   /* char *[]: every file the game loads, by index */

static void on_music(regs_t *r)
{
    uint32_t id = r->eax, p;
    const char *s;
    if (!(id & 0x80000000u))
        return;
    p = GVAR(uint32_t, G_FILE_TABLE + 4u * (id & 0xFFFFu));
    s = p >= 0x509000u && p < 0x559000u ? (const char *)GUEST(p) : "?";
    log_printf("bgm: id %08X %s", id, s);
}

void bgmlog_install(const char *ini)
{
    static const uint8_t prologue[] = { 0x51, 0x56, 0x57, 0x55, 0x83, 0xEC, 0x0C };
    if (!GetPrivateProfileIntA("debug", "bgm_log", 0, ini))
        return;
    if (!hook_mid(G_FN_PLAY_MUSIC, sizeof prologue, prologue, on_music))
        log_printf("bgm: the music function isn't where expected, nothing logged");
    else
        log_printf("bgm: logging every music the game starts");
}

#else

void bgmlog_install(const char *ini)
{
    (void)ini;
}

#endif

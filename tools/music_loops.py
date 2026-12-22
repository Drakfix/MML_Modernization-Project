"""Find where the game's music tracks repeat and write BGM\\loops.ini.

The game plays each BGM\\MUSICxx.WAV as one looping buffer, so a track that has an intro starts over
with its intro. Some soundtrack packs (the music mod in particular) are rendered as the intro followed
by the repeating part, repeated up to a fixed length. This tool finds that repeat: the length P of the
loop, and the point from which the track sounds the same one P later. [start, start + k * P) is then
a loop that the mixer can jump back in, and the intro plays once.

The loop is one loop length long and sits as late in the file as the repeat goes, so what plays before
the first jump is the file as it is. music_periods.txt (next to this script) holds loop lengths taken from
the PlayStation version's sequences; "known length" in the table marks the tracks it was used for.

Two kinds of repeat are found:
  exact   the later copy is the same samples. No crossfade.
  sound   the later copy sounds the same (the spectrum over time matches) but its samples differ:
          instrument phase, effects, small variations. The mixer fades the end of the loop into the
          audio that came before its start over "fade" milliseconds, so the jump is smooth.

    python tools/music_loops.py <game folder>                 writes <game folder>\\BGM\\loops.ini
    python tools/music_loops.py <game folder> --dry-run       only prints the table
    python tools/music_loops.py <game folder> MUSIC07 MUSIC0F   only those tracks
    python tools/music_loops.py <game folder> --preview DIR   also writes DIR\\MUSICxx_seam.wav: the last
          8 s before the jump and the first 8 s after it, as the game will play them (the jump is at 0:08)

loops.ini:  [loops]
            MUSIC07 = <start seconds> <end seconds> <frames of the file> <fade ms>
The frames are only a guard: a different file under the same name is not looped with these points.
Frames and fade are optional. Tracks with no repeat inside the file are not listed and play as before.
With track names, the other tracks' lines in loops.ini are kept. Needs numpy.
"""
import argparse
import glob
import os
import sys
import wave

import numpy as np

DS = 4                  # the search runs at 1/4 of the rate
EXACT_BLOCK = 0.1       # seconds
EXACT_ERR = 0.02        # an exact copy: its difference is under this fraction of the track's level
WIN, HOP = 1024, 256    # spectrum frames, at the search rate
BANDS = 40
SOUND_MEDIAN = 0.84     # median similarity of spectrum frames one loop apart (unrelated audio: about 0)
SOUND_FRAME = 0.6       # the repeating part: similarity over this (smoothed)
TAIL = 20.0             # the repeat has to reach to within this many seconds of the end of the file
MIN_LOOP = 3.0
MAX_LOOP = 150.0
MIN_TRACK = 20.0
FADE_MS = 100


def read_wav(path):
    d = open(path, "rb").read()
    if d[:4] != b"RIFF" or d[8:12] != b"WAVE":
        return None
    p, fmt = 12, None
    while p + 8 <= len(d):
        cid, sz = d[p:p + 4], int.from_bytes(d[p + 4:p + 8], "little")
        if cid == b"fmt ":
            tag, ch, rate, _, _, bits = (int.from_bytes(d[p + 8 + o:p + 8 + o + n], "little")
                                        for o, n in ((0, 2), (2, 2), (4, 4), (8, 4), (12, 2), (14, 2)))
            fmt = (tag, ch, rate, bits)
        elif cid == b"data":
            if not fmt or fmt[0] != 1 or fmt[3] != 16:
                return None
            raw = d[p + 8:p + 8 + sz]
            raw = raw[:len(raw) // (2 * fmt[1]) * (2 * fmt[1])]
            return np.frombuffer(raw, dtype="<i2").reshape(-1, fmt[1]), fmt[2]
        p += 8 + sz + (sz & 1)
    return None


def longest_run(good):
    best = (0, 0, 0)    # length, first, end
    i = 0
    while i < len(good):
        if good[i]:
            j = i
            while j < len(good) and good[j]:
                j += 1
            if j - i > best[0]:
                best = (j - i, i, j)
            i = j
        else:
            i += 1
    return best


def features(m):
    """one unit vector per frame: the log spectrum in bands, the track's average taken out"""
    nf = (len(m) - WIN) // HOP + 1
    win = np.hanning(WIN).astype(np.float32)
    S = np.empty((nf, WIN // 2 + 1), np.float32)
    for i in range(0, nf, 1024):
        idx = np.arange(WIN)[None, :] + HOP * np.arange(i, min(i + 1024, nf))[:, None]
        S[i:i + len(idx)] = np.abs(np.fft.rfft(m[idx] * win, axis=1))
    f = np.linspace(0, 1, S.shape[1])
    edges = np.concatenate([[0.005], np.geomspace(0.015, 1.0, BANDS + 1)])
    B = np.stack([S[:, (f >= lo) & (f < hi)].sum(axis=1) for lo, hi in zip(edges[:-1], edges[1:])
                  if ((f >= lo) & (f < hi)).any()], axis=1)
    F = np.log1p(B / (B.mean() + 1e-9) * 10)
    F -= F.mean(axis=0)
    F /= np.linalg.norm(F, axis=1)[:, None] + 1e-9
    return F.astype(np.float32)


def lags(F, fps):
    """the frame offsets at which the whole track is most like itself"""
    n = len(F)
    N = 1 << int(np.ceil(np.log2(2 * n)))
    X = np.fft.rfft(F, N, axis=0)
    ac = np.fft.irfft((X * np.conj(X)).sum(axis=1), N)[:n]
    score = ac / np.maximum(n - np.arange(n), 1)
    score[:int(MIN_LOOP * fps)] = -9
    score[int(MAX_LOOP * fps):] = -9
    out = []
    for _ in range(12):
        i = int(np.argmax(score))
        if score[i] <= -9:
            break
        out.append(i)
        score[max(0, i - int(fps)):i + int(fps)] = -9
    return out


def refine_lag(x, sr, lag, first, last):
    """the lag (in samples of x) to the sample: waveforms a lag apart, compared around the estimate at
    three places of [first, last]; where their shapes differ too much, their loudness envelopes"""
    def search(a, b_of, L, reach):
        b = b_of(L - reach, len(a) + 2 * reach)
        if b is None:
            return None
        N = 1 << int(np.ceil(np.log2(len(b) + len(a))))
        c = np.fft.irfft(np.fft.rfft(b, N) * np.conj(np.fft.rfft(a, N)), N)[:2 * reach + 1]
        cs = np.concatenate([[0.0], np.cumsum(b.astype(np.float64) ** 2)])
        e = np.sqrt(np.maximum(cs[len(a):len(a) + len(c)] - cs[:len(c)], 1e-9))
        c = c / (e * np.linalg.norm(a) + 1e-9)
        i = int(np.argmax(c))
        return float(c[i]), L - reach + i

    win, reach = int(4 * sr), int(0.08 * sr)
    places = [w for w in np.linspace(first, max(first, last - win), 5).astype(int) if w + win + lag + reach < len(x)]
    got = []
    for w in places:
        r = search(x[w:w + win], lambda s, n: x[w + s:w + s + n] if w + s + n <= len(x) else None, lag, reach)
        if r and r[0] > 0.5:
            got.append(r)
    if got:
        return max(got)[1]
    step = sr // 200    # 5 ms envelope
    env = np.sqrt((x[:len(x) // step * step].astype(np.float64) ** 2).reshape(-1, step).mean(axis=1))
    on = np.maximum(np.diff(np.log1p(env)), 0)
    L, R, W = lag // step, reach // step, win // step * 2
    w = first // step
    if w + W + L + R < len(on):
        r = search(on[w:w + W], lambda s, n: on[w + s:w + s + n] if w + s + n <= len(on) else None, L, R)
        if r:
            return r[1] * step
    return lag


def fade_out(m, sr, P):
    """where the track starts to fade out: from there to the end it is quieter than one loop earlier"""
    bl = sr // 2
    t = len(m) - bl
    lowest = max(P, len(m) - int(40 * sr))
    quiet = t + bl
    while t >= lowest:
        now = float(np.sqrt((m[t:t + bl].astype(np.float64) ** 2).mean()))
        then = float(np.sqrt((m[t - P:t - P + bl].astype(np.float64) ** 2).mean()))
        if now >= 0.9 * then:
            break
        quiet = t
        t -= bl
    return quiet


def analyse(a, rate, hint=None):
    n_full = len(a)
    mono = a.astype(np.float32).mean(axis=1)
    m = mono[:n_full // DS * DS].reshape(-1, DS).mean(axis=1)
    sr = rate // DS
    n = len(m)
    if n < MIN_TRACK * sr or float(np.abs(m).max()) < 50:
        return None, "short or silent"
    m = m - m.mean()
    level = float(np.sqrt((m.astype(np.float64) ** 2).mean()))
    F = features(m)
    fps = sr / HOP
    found = []
    for L in lags(F, fps):
        sim = (F[:-L] * F[L:]).sum(axis=1)
        bl = int(2 * fps)
        blocks = sim[:len(sim) // bl * bl].reshape(-1, bl).mean(axis=1)
        if len(blocks) >= 5:
            found.append((float(np.median(blocks)), L, sim))
    if not found:
        return None, "nothing repeats in the file"
    if hint:   # a known loop length (music_periods.txt), taken where the audio repeats at it too
        L, known = int(round(hint * fps)), []
        if 0 < L < len(F) - int(10 * fps):
            sim = (F[:-L] * F[L:]).sum(axis=1)
            bl = int(2 * fps)
            med = float(np.median(sim[:len(sim) // bl * bl].reshape(-1, bl).mean(axis=1)))
            if med >= SOUND_MEDIAN:
                known = [(med, L, sim)]
        found, hint = (known, hint) if known else (found, None)

    best = None
    # exact: the same samples a loop apart; the longest stretch of it, then the shorter loop
    for med, L, _ in sorted(found, key=lambda t: t[1]):
        if med < SOUND_MEDIAN:
            continue
        P = refine_lag(m, sr, L * HOP, int(n * 0.4), n - L * HOP)
        bl = int(EXACT_BLOCK * sr)
        nb = (n - P) // bl
        if P < MIN_LOOP * sr or nb < 1:
            continue
        d = (m[:nb * bl] - m[P:P + nb * bl]).reshape(nb, bl)
        err = np.sqrt((d.astype(np.float64) ** 2).mean(axis=1)) / level
        length, first, end = longest_run(err < EXACT_ERR)
        if length * EXACT_BLOCK < max(2.0, 0.98 * P / sr) or end * bl + P < n - TAIL * sr:
            continue
        if best is None or length * EXACT_BLOCK > best["run"] + 1.0:
            best = {"kind": "exact", "P": P, "run": length * EXACT_BLOCK, "first": first * bl, "end": end * bl,
                    "median": med}
    if not best:    # sound: the spectrum repeats
        passing = []
        for med, L, sim in found:
            if med < SOUND_MEDIAN:
                continue
            sm = np.convolve(sim, np.ones(int(2 * fps)) / int(2 * fps), "same")
            length, first, end = longest_run(sm >= SOUND_FRAME)
            P = L * HOP
            if length / fps < min(max(20.0, 0.3 * P / sr), 0.8 * len(sim) / fps) or end * HOP + P < n - TAIL * sr:
                continue
            passing.append((med, L, first * HOP, end * HOP + P))
        if passing:
            # the best match; a shorter loop only where it is as good (a section of the song matches nearly
            # as well as the whole, but a loop of that length would skip the others)
            top = max(t[0] for t in passing)
            med, L, first, zone = min((t for t in passing if t[0] >= top - 0.005), key=lambda t: t[1])
            P = refine_lag(m, sr, L * HOP, first, zone)
            best = {"kind": "sound", "P": P, "first": first, "end": min(zone, fade_out(m, sr, P)) - P,
                    "median": med}
    if not best:
        return None, "no repeat found (best match %.2f)" % max(t[0] for t in found)

    # in samples of the file. One loop length, as late as the track repeats: everything before the jump
    # plays as in the file (the intro once), and the intro can't come round again
    P = best["P"] * DS
    fade = 0 if best["kind"] == "exact" else int(FADE_MS * rate / 1000)
    zone = min(n_full, best["end"] * DS + P)    # repeats up to here
    e = (zone - int(0.3 * rate)) // DS * DS
    s = e - P
    lowest = (best["first"] * DS + fade + int(0.1 * rate)) // DS * DS
    if s < lowest:
        s, e = lowest, lowest + P
    if e > zone or s < fade:
        return None, "the repeating part is too short"
    return {"start": s, "end": e, "period": P, "fade": fade, "kind": best["kind"], "known": bool(hint),
            "median": best["median"], "frames": n_full, "rate": rate}, "ok"


def write_preview(path, a, r, secs=8):
    """the audio around the jump, mixed as shim_dsound.c does it"""
    s, e, fade, rate = r["start"], r["end"], r["fade"], r["rate"]
    before = a[max(s, e - secs * rate):e].astype(np.float32)
    if fade:
        u = (np.arange(fade) / fade)[:, None]
        before[-fade:] = before[-fade:] * (1 - u) + a[s - fade:s] * u
    out = np.concatenate([before, a[s:min(e, s + secs * rate)].astype(np.float32)])
    with wave.open(path, "wb") as w:
        w.setnchannels(a.shape[1])
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(np.clip(out, -32768, 32767).astype("<i2").tobytes())


def read_ini(path):
    rows = {}
    if os.path.exists(path):
        for line in open(path):
            k, eq, v = line.partition("=")
            if eq and not line.lstrip().startswith((";", "#")):
                rows[k.strip().upper()] = v.strip()
    return rows


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("game", help="the game folder (it holds BGM)")
    ap.add_argument("tracks", nargs="*", help="only these (MUSIC07 ...); all by default")
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--preview", metavar="DIR", help="write each loop's seam as a short WAV here")
    args = ap.parse_args()
    files = sorted(glob.glob(os.path.join(args.game, "BGM", "MUSIC*.WAV")))
    want = {t.upper() for t in args.tracks}
    out = os.path.join(args.game, "BGM", "loops.ini")
    rows = {k: v for k, v in read_ini(out).items() if want and k not in want}
    hints = {k: float(v) for k, v in read_ini(os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                                           "music_periods.txt")).items()}
    if args.preview:
        os.makedirs(args.preview, exist_ok=True)
    for f in files:
        name = os.path.splitext(os.path.basename(f))[0].upper()
        if want and name not in want:
            continue
        w = read_wav(f)
        if not w:
            print("%-8s  not a 16-bit PCM WAV" % name, flush=True)
            continue
        a, rate = w
        r, why = analyse(a, rate, hints.get(name))
        if not r:
            print("%-8s  %6.1f s   no loop: %s" % (name, len(a) / rate, why), flush=True)
            continue
        print("%-8s  %6.1f s   loop %7.3f .. %7.3f s  (%7.3f s)  %-5s match %.2f%s" % (
            name, len(a) / rate, r["start"] / rate, r["end"] / rate, r["period"] / rate, r["kind"], r["median"],
            "  known length" if r["known"] else ""), flush=True)
        rows[name] = "%.6f %.6f %d %d" % (r["start"] / rate, r["end"] / rate, r["frames"], r["fade"] * 1000 // rate)
        if args.preview:
            write_preview(os.path.join(args.preview, name + "_seam.wav"), a, r)
    if args.dry_run or not rows:
        return
    with open(out, "w", newline="\r\n") as f:
        f.write("; Where the game's music jumps back to when it reaches the end: start end (seconds), the file's\n"
                "; length in sample frames (a different file of that name is left alone) and, where the two\n"
                "; copies are not identical, how many milliseconds the end fades into the audio before the start.\n"
                "; Written by tools/music_loops.py; edit or add your own tracks. A line removed = no loop point.\n"
                "[loops]\n")
        for name in sorted(rows):
            f.write("%s = %s\n" % (name, rows[name]))
    print("wrote", out)


if __name__ == "__main__":
    sys.exit(main())

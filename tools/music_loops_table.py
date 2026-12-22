"""Write native/src/music_loops_table.h, the loop points built into the game (music_loops.c), from
loops.ini files and the music they belong to.

    python tools/music_loops_table.py <BGM folder> <loops.ini> [<BGM folder> <loops.ini> ...]

A file is known by its length and a fingerprint of its samples, so soundtracks with the same file
names can be in the table together. Only numbers are written, no music.
"""
import os
import sys


def data_chunk(path):
    d = open(path, "rb").read()
    p, rate, align = 12, 0, 0
    while p + 8 <= len(d):
        cid, sz = d[p:p + 4], int.from_bytes(d[p + 4:p + 8], "little")
        if cid == b"fmt ":
            rate, align = int.from_bytes(d[p + 12:p + 16], "little"), int.from_bytes(d[p + 20:p + 22], "little")
        elif cid == b"data":
            return d[p + 8:p + 8 + sz], rate, align
        p += 8 + sz + (sz & 1)
    raise ValueError(path + ": no data")


def fingerprint(x):    # as in music_loops.c
    n = min(len(x), 16384)
    at = (len(x) - n) // 2 & ~3
    h = 2166136261
    for b in x[at:at + n]:
        h = (h ^ b) * 16777619 & 0xFFFFFFFF
    return h


def main():
    args = sys.argv[1:]
    if not args or len(args) % 2:
        sys.exit(__doc__)
    out, seen = [], set()
    for bgm, ini in zip(args[::2], args[1::2]):
        for line in open(ini):
            name, eq, v = line.partition("=")
            if not eq or line.lstrip().startswith(";"):
                continue
            x, rate, align = data_chunk(os.path.join(bgm, name.strip() + ".WAV"))
            v = [float(t) for t in v.split()] + [0, 0]
            s, e, fade = int(v[0] * rate + 0.5), int(v[1] * rate + 0.5), int(v[3] * rate / 1000 + 0.5)
            frames, h = len(x) // align, fingerprint(x)
            if (frames, h) in seen:
                continue
            assert s < e <= frames, line
            seen.add((frames, h))
            out.append("    { %8du, 0x%08Xu, %8du, %8du, %5du },   /* %s, %d Hz: %.3f .. %.3f s */\n"
                       % (frames, h, s, e, fade, name.strip(), rate, s / rate, e / rate))
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "native", "src", "music_loops_table.h")
    with open(path, "w", newline="\n") as f:
        f.write("/* Written by tools/music_loops_table.py: file length (frames), fingerprint, loop start and end,\n"
                "   fade (frames). music_loops.c */\n" + "".join(out))
    print(len(out), "files in the table")


if __name__ == "__main__":
    main()

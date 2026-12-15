package org.mml.legends;

import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/* A reader for the player's own disc image of the PC game (ISO9660, with Joliet names where the disc has
 * them): an .iso, or the raw .bin of a .bin/.cue (2352-byte sectors). The same as native/src/isofs.c,
 * for the Android importer: the picker hands the app a file descriptor, not a path. The PC discs hold
 * the game's files loose next to their installer, so MmlActivity reads them from the image by the same
 * rules as from a folder. */
final class IsoImage {
    static final class Ent {
        String name;
        boolean dir;
        long lba, size;
    }

    private final FileChannel ch;
    private int ss, doff;                 /* bytes a sector holds on disk, where its 2048 bytes start */
    private long rootLba, rootSize;
    private boolean joliet;

    private IsoImage(FileChannel ch) {
        this.ch = ch;
    }

    private static int u8(byte[] b, int i) {
        return b[i] & 0xFF;
    }

    private static long le32(byte[] b, int i) {
        return (u8(b, i) | u8(b, i + 1) << 8 | u8(b, i + 2) << 16 | (long) u8(b, i + 3) << 24) & 0xFFFFFFFFL;
    }

    private int readAt(long pos, byte[] buf, int off, int len) throws IOException {
        ByteBuffer bb = ByteBuffer.wrap(buf, off, len);
        int total = 0;
        while (bb.hasRemaining()) {
            int n = ch.read(bb, pos + total);
            if (n <= 0)
                break;
            total += n;
        }
        return total;
    }

    private boolean sector(long lba, byte[] buf) throws IOException {
        return readAt(lba * ss + doff, buf, 0, 2048) == 2048;
    }

    /* null if it isn't a disc image of this kind */
    static IsoImage open(FileChannel ch) throws IOException {
        final int[][] geo = { { 2048, 0 }, { 2352, 16 }, { 2352, 24 }, { 2336, 8 } };
        IsoImage d = new IsoImage(ch);
        byte[] sec = new byte[2048];
        boolean found = false;
        for (int[] g : geo) {
            d.ss = g[0];
            d.doff = g[1];
            if (d.sector(16, sec) && sec[0] == 1 && sec[1] == 'C' && sec[2] == 'D' && sec[3] == '0' && sec[4] == '0' &&
                sec[5] == '1') {
                found = true;
                break;
            }
        }
        if (!found)
            return null;
        d.rootLba = le32(sec, 156 + 2);
        d.rootSize = le32(sec, 156 + 10);
        for (long lba = 17; lba < 40; lba++) {   /* the Joliet volume descriptor (long names), if there is one */
            if (!d.sector(lba, sec) || sec[1] != 'C' || sec[2] != 'D' || u8(sec, 0) == 255)
                break;
            if (sec[0] == 2 && sec[88] == '%' && sec[89] == '/' && (sec[90] == '@' || sec[90] == 'C' || sec[90] == 'E')) {
                d.rootLba = le32(sec, 156 + 2);
                d.rootSize = le32(sec, 156 + 10);
                d.joliet = true;
                break;
            }
        }
        return d;
    }

    Ent root() {
        Ent e = new Ent();
        e.name = "";
        e.dir = true;
        e.lba = rootLba;
        e.size = rootSize;
        return e;
    }

    /* the entries of a directory (not . and ..) */
    List<Ent> list(Ent dir) throws IOException {
        List<Ent> out = new ArrayList<>();
        int nsec = (int) ((dir.size + 2047) / 2048);
        if (!dir.dir || nsec == 0 || nsec > 4096)
            return out;
        byte[] buf = new byte[nsec * 2048], sec = new byte[2048];
        for (int i = 0; i < nsec; i++) {
            if (!sector(dir.lba + i, sec))
                return out;
            System.arraycopy(sec, 0, buf, i * 2048, 2048);
        }
        int pos = 0;
        while (pos < dir.size) {
            int len = u8(buf, pos);
            if (len == 0) {   /* (records don't cross a sector: the rest of it is padding) */
                pos = (pos / 2048 + 1) * 2048;
                continue;
            }
            if (len < 34 || pos + len > dir.size)
                break;
            int nl = u8(buf, pos + 32);
            int at = pos;
            pos += len;
            if (33 + nl > len || (nl == 1 && (buf[at + 33] == 0 || buf[at + 33] == 1)))
                continue;
            if ((buf[at + 25] & 0x80) != 0)   /* (a file in several extents: not on these discs) */
                continue;
            StringBuilder sb = new StringBuilder();
            if (joliet) {   /* UCS-2, big endian: ours are ASCII */
                for (int k = 0; k + 1 < nl; k += 2) {
                    int c = u8(buf, at + 33 + k) << 8 | u8(buf, at + 33 + k + 1);
                    sb.append(c >= 32 && c < 127 ? (char) c : '_');
                }
            } else {
                for (int k = 0; k < nl; k++)
                    sb.append((char) u8(buf, at + 33 + k));
            }
            String name = sb.toString();
            int semi = name.indexOf(';');
            if (semi >= 0)
                name = name.substring(0, semi);
            if (name.length() > 1 && name.endsWith("."))
                name = name.substring(0, name.length() - 1);
            Ent e = new Ent();
            e.name = name;
            e.dir = (buf[at + 25] & 2) != 0;
            e.lba = le32(buf, at + 2);
            e.size = le32(buf, at + 10);
            out.add(e);
        }
        return out;
    }

    /* a file's bytes */
    InputStream open(final long lba, final long size) {
        return new InputStream() {
            long pos;

            @Override
            public int read() throws IOException {
                byte[] one = new byte[1];
                return read(one, 0, 1) < 0 ? -1 : one[0] & 0xFF;
            }

            @Override
            public int read(byte[] b, int off, int len) throws IOException {
                if (pos >= size)
                    return -1;
                long left = size - pos;
                if (len > left)
                    len = (int) left;
                long sec = lba + pos / 2048;
                int inSec = (int) (pos % 2048), n;
                if (ss != 2048 || doff != 0) {   /* (raw sectors: up to the end of this one) */
                    if (len > 2048 - inSec)
                        len = 2048 - inSec;
                    n = readAt(sec * ss + doff + inSec, b, off, len);
                } else {
                    n = readAt(lba * 2048L + pos, b, off, len);
                }
                if (n <= 0)
                    throw new IOException("the disc image ends too soon");
                pos += n;
                return n;
            }
        };
    }

    /* The import's rules (the ones for a folder): the DAT, BGM and SPH folders with everything in them,
       the version's program and CAPCOM.AVI. rel is "/"-joined and in capitals as the game calls them.
       flags[0..2]: the image holds MEGAMAN.EXE, ROCKMAN.EXE, a DAT folder. */
    void gather(boolean japanese, List<MmlActivity.Entry> out, boolean[] flags) throws IOException {
        final String[] dirs = { "DAT", "BGM", "SPH" };
        for (Ent e : list(root())) {
            String up = e.name.toUpperCase(Locale.ROOT);
            if (e.dir) {
                for (String d : dirs)
                    if (d.equals(up)) {
                        flags[2] |= d.equals("DAT");
                        walk(e, d, out);
                    }
            } else if (up.equals("MEGAMAN.EXE")) {
                flags[0] = true;
                if (!japanese)
                    out.add(MmlActivity.Entry.image("MEGAMAN.EXE", e.lba, e.size));
            } else if (up.equals("ROCKMAN.EXE")) {
                flags[1] = true;
                if (japanese)
                    out.add(MmlActivity.Entry.image("ROCKMAN.EXE", e.lba, e.size));
            } else if (up.equals("CAPCOM.AVI")) {
                out.add(MmlActivity.Entry.image("CAPCOM.AVI", e.lba, e.size));
            }
        }
    }

    private void walk(Ent dir, String rel, List<MmlActivity.Entry> out) throws IOException {
        for (Ent e : list(dir)) {
            String r = rel + "/" + e.name;
            if (e.dir)
                walk(e, r, out);
            else
                out.add(MmlActivity.Entry.image(r, e.lba, e.size));
        }
    }
}

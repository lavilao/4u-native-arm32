package com.mh4u.port;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;

/**
 * The player's dump, read in place: a decrypted .3ds/.cci (NCSD), .cxi (NCCH) or .cia. The same rules as the
 * runtime's dump_source.cpp (mh4n native/src/services/fs), which serves the RomFS straight from these files: here
 * the small files the loader reads are written (exheader.bin, the decompressed code.bin, icon.bin) with source.txt.
 * Errors are messages a player can act on, in Spanish or English.
 */
final class Dump {
    static final long USA = 0x00126300L, EUR = 0x00126100L;
    // Monster Hunter 4G (Japan, mh4n config/versions.json's jpn_mh4g): recognized, to say why it can't be used yet (its
    // code has no address map: the tools can't make its library)
    static final long MH4G = 0x0011D700L;

    static final class Ncch {
        long base, programId, exefsOffset, exefsSize, romfsOffset, romfsSize, ciaTitleId;
        long contentSize;  // (the whole NCCH, its header's: a file shorter than base + this was cut short)
        int exheaderSize, ciaVersion;
        boolean noCrypto, cia;
    }

    static final class Problem extends Exception {
        Problem(String m) { super(m); }
    }

    private final boolean es;

    Dump(boolean es) { this.es = es; }

    private String t(String spanish, String english) { return es ? spanish : english; }

    private static long le32(byte[] b, int o) {
        return (b[o] & 0xFFL) | (b[o + 1] & 0xFFL) << 8 | (b[o + 2] & 0xFFL) << 16 | (b[o + 3] & 0xFFL) << 24;
    }
    private static long le64(byte[] b, int o) { return le32(b, o) | le32(b, o + 4) << 32; }
    private static long be32(byte[] b, int o) {
        return (b[o] & 0xFFL) << 24 | (b[o + 1] & 0xFFL) << 16 | (b[o + 2] & 0xFFL) << 8 | (b[o + 3] & 0xFFL);
    }
    private static int be16(byte[] b, int o) { return (b[o] & 0xFF) << 8 | (b[o + 1] & 0xFF); }
    private static long be64(byte[] b, int o) { return be32(b, o) << 32 | be32(b, o + 4); }
    private static long align(long x, long a) { return (x + a - 1) / a * a; }
    private static boolean magic(byte[] b, int o, String m) {
        for (int i = 0; i < 4; i++) if (b[o + i] != m.charAt(i)) return false;
        return true;
    }

    private byte[] read(RandomAccessFile f, long at, int size) throws Problem {
        try {
            if (at < 0 || at + size > f.length()) throw new Problem(t("El archivo termina antes de tiempo (¿una copia cortada?).",
                                                                      "The file ends too early (a copy cut short?)."));
            byte[] b = new byte[size];
            f.seek(at);
            f.readFully(b);
            return b;
        } catch (IOException e) {
            throw new Problem(t("No se pudo leer el archivo.", "The file could not be read."));
        }
    }

    private Ncch ncchAt(RandomAccessFile f, long base) throws Problem {
        byte[] h = read(f, base, 0x200);
        if (!magic(h, 0x100, "NCCH")) throw new Problem(t("No es un juego de 3DS.", "This is not a 3DS game."));
        Ncch n = new Ncch();
        n.base = base;
        n.programId = le64(h, 0x118);
        n.exheaderSize = (int) le32(h, 0x180);
        long unit = 0x200L << (h[0x188 + 6] & 0xFF);
        n.exefsOffset = le32(h, 0x1A0) * unit;
        n.exefsSize = le32(h, 0x1A4) * unit;
        n.romfsOffset = le32(h, 0x1B0) * unit;
        n.romfsSize = le32(h, 0x1B4) * unit;
        n.noCrypto = (h[0x188 + 7] & 0x04) != 0;
        n.contentSize = le32(h, 0x104) * unit;
        if (!n.noCrypto) n.noCrypto = romfsPlain(f, n);
        return n;
    }

    /**
     * Whether the content is in the clear, for a dump that left the NoCrypto bit clear (some dumpers don't set
     * it, and a dump with a zero key has it clear): the flag is not the file. The RomFS section always opens
     * with its IVFC hash tree, and ciphertext does not say "IVFC". The runtime asks the content the same way
     * (dump_source.cpp).
     */
    private boolean romfsPlain(RandomAccessFile f, Ncch n) {
        if (n.romfsOffset <= 0 || n.romfsSize < 0x1000) return false;
        try {
            byte[] m = read(f, n.base + n.romfsOffset, 4);
            return m[0] == 'I' && m[1] == 'V' && m[2] == 'F' && m[3] == 'C';
        } catch (Problem e) {
            return false;
        }
    }

    /** The game's NCCH: an NCSD's partition 0, a CIA's content 0, or an NCCH at 0. */
    Ncch find(RandomAccessFile f) throws Problem {
        byte[] head = read(f, 0, 0x200);
        if (magic(head, 0x100, "NCSD")) {
            if (le32(head, 0x124) == 0) throw new Problem(t("La partición del juego está vacía.", "The game's partition is empty."));
            return ncchAt(f, le32(head, 0x120) * 0x200L);
        }
        if (magic(head, 0x100, "NCCH")) return ncchAt(f, 0);
        if (le32(head, 0) == 0x2020) {
            long certOff = align(le32(head, 0), 64), tikOff = align(certOff + le32(head, 8), 64);
            long tmdOff = align(tikOff + le32(head, 12), 64);
            int tmdSize = (int) le32(head, 16);
            long contentOff = align(tmdOff + tmdSize, 64);
            byte[] tmd = read(f, tmdOff, tmdSize);
            int sig = (int) be32(tmd, 0), sigLen;
            switch (sig) {
                case 0x10000: case 0x10003: sigLen = 0x200 + 0x3C; break;
                case 0x10001: case 0x10004: sigLen = 0x100 + 0x3C; break;
                case 0x10002: case 0x10005: sigLen = 0x3C + 0x40; break;
                default: throw new Problem(t("Este .cia no es uno que la app conozca.", "This .cia is not one the app knows."));
            }
            int th = 4 + sigLen, chunks = th + 0xC4 + 0x24 * 64;
            long titleId = be64(tmd, th + 0x4C);
            int version = be16(tmd, th + 0x9C), count = be16(tmd, th + 0x9E);
            long pos = contentOff;
            for (int i = 0; i < count && chunks + i * 0x30 + 0x10 <= tmd.length; i++) {
                int c = chunks + i * 0x30;
                int index = be16(tmd, c + 4);
                long size = be64(tmd, c + 8);
                if (index == 0) {
                    // (the TMD's encrypted bit is no more the last word than the NCCH's flag: a zero-key dump is
                    // plain with the bit set. ncchAt asks the content, and prepare says it is encrypted.)
                    Ncch n = ncchAt(f, pos);
                    n.cia = true;
                    n.ciaTitleId = titleId;
                    n.ciaVersion = version;
                    return n;
                }
                pos += size;
            }
            throw new Problem(t("El .cia no tiene contenido del juego.", "The .cia has no game content."));
        }
        throw new Problem(t("No es un juego de 3DS (.3ds, .cci, .cxi o .cia).", "This is not a 3DS game (.3ds, .cci, .cxi or .cia)."));
    }

    byte[] exefsFile(RandomAccessFile f, Ncch n, String name) throws Problem {
        if (n.exefsSize < 0x200) throw new Problem(t("El juego no tiene ExeFS.", "The game has no ExeFS."));
        byte[] h = read(f, n.base + n.exefsOffset, 0x200);
        for (int i = 0; i < 10; i++) {
            int o = i * 16;
            int len = 0;
            while (len < 8 && h[o + len] != 0) len++;
            String entry = new String(h, o, len, StandardCharsets.US_ASCII);
            long off = le32(h, o + 8), size = le32(h, o + 12);
            if (size != 0 && entry.equals(name)) {
                if (0x200 + off + size > n.exefsSize) throw new Problem(t("El ExeFS está dañado.", "The ExeFS is damaged."));
                return read(f, n.base + n.exefsOffset + 0x200 + off, (int) size);
            }
        }
        return null;
    }

    /** Backward LZ77, as the 3DS compresses its ExeFS .code (tools/blz.py). */
    static byte[] blz(byte[] data) throws IOException {
        int size = data.length;
        if (size < 8) throw new IOException("blz");
        long topBottom = le32(data, size - 8), originalBottom = le32(data, size - 4);
        int top = (int) (topBottom & 0xFFFFFF), bottom = (int) (topBottom >>> 24);
        if (bottom < 8 || bottom > 11 || top < bottom || top > size) throw new IOException("blz footer");
        int outSize = (int) (size + originalBottom);
        byte[] out = new byte[outSize];
        System.arraycopy(data, 0, out, 0, size);
        int src = size - bottom, dst = outSize, end = size - top;
        while (src > end) {
            int flags = data[--src] & 0xFF;
            for (int i = 0; i < 8; i++) {
                if ((flags & 0x80) == 0) {
                    if (src - end < 1 || dst - end < 1) throw new IOException("blz literal");
                    out[--dst] = data[--src];
                } else {
                    if (src - end < 2) throw new IOException("blz reference");
                    src -= 2;
                    int hi = data[src + 1] & 0xFF, lo = data[src] & 0xFF;
                    int length = (hi >> 4) + 3, disp = (((hi & 0x0F) << 8) | lo) + 3;
                    if (dst - end < length || dst + disp > outSize) throw new IOException("blz reference");
                    for (int k = 0; k < length; k++) {
                        --dst;
                        out[dst] = out[dst + disp];
                    }
                }
                flags = (flags << 1) & 0xFF;
                if (src <= end) break;
            }
        }
        return out;
    }

    /** What a file is, for the folder's list: the game, its update, or nothing of ours (null). */
    String describe(File file) {
        try (RandomAccessFile f = new RandomAccessFile(file, "r")) {
            Ncch n = find(f);
            long id = n.programId;
            long unique = id & 0xFFFFFFFFL;
            boolean ours = unique == USA || unique == EUR || unique == MH4G;
            if ((id >>> 32) == 0x00040000L && ours) return "game";
            if ((id >>> 32) == 0x0004000EL && ours) return "update";
        } catch (Exception ignored) {
        }
        return null;
    }

    /** Writes the game folder from the game and its update; a Problem says what to fix. */
    void prepare(File base, File update, File folder) throws Problem {
        try (RandomAccessFile g = new RandomAccessFile(base, "r"); RandomAccessFile u = new RandomAccessFile(update, "r")) {
            Ncch game = find(g), patch = find(u);
            if (!game.noCrypto || !patch.noCrypto)
                throw new Problem(t("El juego o su actualización están cifrados: tienen que ser copias descifradas, las tuyas.",
                                    "The game or its update is encrypted: they have to be decrypted copies of your own."));
            long gid = game.programId, uid = patch.programId;
            if ((gid & 0xFFFFFFFFL) == MH4G || (uid & 0xFFFFFFFFL) == MH4G)
                throw new Problem(t("Esto es Monster Hunter 4G (Japón). El port todavía no lo corre: su código es distinto del de "
                                    + "MH4U y las herramientas aún no tienen sus direcciones, así que no pueden hacer su librería. "
                                    + "Usa MH4U (América o Europa) con su actualización.",
                                    "This is Monster Hunter 4G (Japan). The port doesn't run it yet: its code differs from MH4U's "
                                    + "and the tools don't have its addresses yet, so they can't make its library. Use MH4U "
                                    + "(America or Europe) with its update."));
            if ((gid >>> 32) != 0x00040000L || ((gid & 0xFFFFFFFFL) != USA && (gid & 0xFFFFFFFFL) != EUR))
                throw new Problem(t("El juego no es Monster Hunter 4 Ultimate.", "The game is not Monster Hunter 4 Ultimate."));
            if ((uid >>> 32) != 0x0004000EL)
                throw new Problem(t("El segundo archivo no es una actualización: tiene que ser el .cia de la actualización 1.3.0.",
                                    "The second file is not an update: it has to be the 1.3.0 update's .cia."));
            if ((uid & 0xFFFFFFFFL) != (gid & 0xFFFFFFFFL))
                throw new Problem(t("La actualización no es de este juego: tienen que ser de la misma región.",
                                    "The update is not this game's: they have to be of the same region."));
            if (patch.exheaderSize == 0) throw new Problem(t("La actualización no tiene exheader.", "The update has no exheader."));
            byte[] exheader = read(u, patch.base + 0x200, 0x800);
            byte[] code = exefsFile(u, patch, ".code");
            if (code == null) throw new Problem(t("La actualización no tiene código.", "The update has no code."));
            if ((exheader[0x0D] & 1) != 0) {
                try {
                    code = blz(code);
                } catch (IOException e) {
                    throw new Problem(t("El código de la actualización está dañado.", "The update's code is damaged."));
                }
            }
            byte[] icon = exefsFile(u, patch, "icon");
            folder.mkdirs();
            write(new File(folder, "exheader.bin"), exheader);
            write(new File(folder, "code.bin"), code);
            if (icon != null) write(new File(folder, "icon.bin"), icon);
            else new File(folder, "icon.bin").delete();
            new File(folder, "romfs.bin").delete();
            new File(folder, "update_romfs.bin").delete();
            write(new File(folder, "source.txt"),
                  ("base=" + base.getAbsolutePath() + "\nupdate=" + update.getAbsolutePath() + "\n").getBytes(StandardCharsets.UTF_8));
            write(new File(folder, "info.txt"), String.format("base game     : program %016X\nupdate        : title %016X, version %d\n"
                    + "input base  : %s, %d bytes\ninput update: %s, %d bytes\n", gid, uid, patch.ciaVersion,
                    base.getAbsolutePath(), base.length(), update.getAbsolutePath(), update.length()).getBytes(StandardCharsets.UTF_8));
        } catch (IOException e) {
            throw new Problem(t("No se pudieron leer los archivos del juego: ", "The game's files could not be read: ") + e.getMessage());
        }
    }

    /**
     * Why a game or update file can't be built or played from, said before anything is made (fix1208): encrypted (the
     * build stopped at "Read your game files" with a message the screen didn't say) or cut short (a copy that didn't
     * finish: the build went on for up to three hours and the game then stopped on its error screen, ERR:F 0x001031C8).
     * The game's own NCCH counts, its header's size against the file's (a trimmed .3ds, whose padding and other
     * partitions are gone, is whole). Null when it looks whole and decrypted, or isn't a game file at all (the folder's
     * checks say that).
     */
    String unusable(File file) {
        try (RandomAccessFile f = new RandomAccessFile(file, "r")) {
            Ncch n = find(f);
            String name = file.getName();
            if (!n.noCrypto)
                return t(name + " está cifrado. El port solo lee una copia descifrada, la tuya; la app no descifra nada.",
                         name + " is encrypted. The port only reads a decrypted copy of your own; the app decrypts nothing.");
            long end = n.base + n.contentSize, have = f.length();
            if (n.contentSize > 0 && end > have)
                return t(name + " está cortado: tiene " + (have >> 20) + " MB de " + (end >> 20) + " MB. La copia no terminó (o se "
                         + "cortó al pasarla al teléfono): vuelve a copiarlo entero a la carpeta y elígela de nuevo. Con el "
                         + "archivo cortado, el código se crearía igual y el juego se cerraría al empezar.",
                         name + " is cut short: " + (have >> 20) + " MB of " + (end >> 20) + " MB. The copy didn't finish (or was cut "
                         + "when it was moved to the phone): copy it whole to the folder again and choose the folder again. With "
                         + "the file cut short, the code would be built anyway and the game would close as it starts.");
        } catch (Problem p) {
            return p.getMessage().contains(t("cortada", "cut short")) ? file.getName() + ": " + p.getMessage() : null;  // (cut in its headers)
        } catch (IOException e) {
            return null;
        }
        return null;
    }

    /** The cut-short and encrypted checks, worded for a notice's title. */
    String unusableTitle(String why) {
        return why.contains(t("cifrado", "encrypted")) ? t("TU COPIA ESTÁ CIFRADA", "YOUR COPY IS ENCRYPTED")
                                                     : t("TU COPIA ESTÁ CORTADA", "YOUR COPY IS CUT SHORT");
    }

    private static void write(File to, byte[] bytes) throws IOException {
        File tmp = new File(to.getParentFile(), to.getName() + ".tmp");
        try (FileOutputStream out = new FileOutputStream(tmp)) {
            out.write(bytes);
        }
        to.delete();
        if (!tmp.renameTo(to)) throw new IOException(to.getName());
    }
}

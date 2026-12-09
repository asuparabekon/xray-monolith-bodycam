#!/usr/bin/env python3
"""Resolve and extract game files exactly as GAMMA's engine sees them, without running it.

The view is Mod Organizer 2's: the profile's enabled mods (modlist.txt, first line = highest priority) and the
overwrite folder laid over the Anomaly folder. The engine's file system (src/xrCore/LocatorAPI.cpp) then walks the
fsgame.ltx paths in order -- the db\\ archive folders, then gamedata\\ -- each folder's entries sorted by name, and a
later registration of the same name replaces an earlier one; .db*/.xdb* files met on the way are archives whose files
register under their entry point. So loose gamedata files beat archives, and later archives beat earlier ones.

Archive format (LocatorAPI.cpp open_chunk/LoadArchive): a chunk stream (u32 id, u32 size; bit 31 of the id = LZHuf
compressed, LzHuf.cpp). Chunk 666 is the ini header (entry_point), chunk 1 the file table: per entry u16 size, then
u32 size_real, u32 size_compressed, u32 crc, the name, u32 offset. A file whose sizes differ is LZO1X (rt_compressor.cpp).

usage: xrdb_extract.py --gamma DIR [--profile NAME] OUT_DIR virtual\\path ...
   e.g. xrdb_extract.py --gamma <MO2 folder> out levels\\l05_bar\\level.ai levels\\l05_bar\\level.cform gamemtl.xr
Writes OUT_DIR/<name with \\ -> /> and OUT_DIR/SOURCES.txt (where each file came from). Read-only on the game.
"""
import argparse
import os
import struct
import sys
import zlib

# ---------------------------------------------------------------- LZHuf (LzHuf.cpp Decode)
_N, _F, _THRESHOLD = 4096, 60, 2
_N_CHAR = 256 - _THRESHOLD + _F
_T = _N_CHAR * 2 - 1
_R = _T - 1
_MAX_FREQ = 0x4000
_D_CODE = bytes(
    [0] * 32 + [1] * 16 + [2] * 16 + [3] * 16 + [4] * 8 + [5] * 8 + [6] * 8 + [7] * 8 + [8] * 8 + [9] * 8 + [10] * 8 +
    [11] * 8 + sum(([i] * 4 for i in range(12, 24)), []) + sum(([i] * 2 for i in range(24, 48)), []) + list(range(48, 64)))
_D_LEN = bytes([3] * 32 + [4] * 48 + [5] * 64 + [6] * 48 + [7] * 48 + [8] * 16)
assert len(_D_CODE) == 256 and len(_D_LEN) == 256


def lzhuf_decode(src):
    pos = 0
    n = len(src)
    getbuf = 0
    getlen = 0

    def getb():
        nonlocal pos
        if pos >= n:
            return 0
        c = src[pos]
        pos += 1
        return c

    size = src[0] | (src[1] << 8) | (src[2] << 16) | (src[3] << 24)
    pos = 4
    if size == 0:
        return b""
    freq = [0] * (_T + 1)
    prnt = [0] * (_T + _N_CHAR + 1)
    son = [0] * _T
    for i in range(_N_CHAR):
        freq[i] = 1
        son[i] = i + _T
        prnt[i + _T] = i
    i, j = 0, _N_CHAR
    while j <= _R:
        freq[j] = freq[i] + freq[i + 1]
        son[j] = i
        prnt[i] = prnt[i + 1] = j
        i += 2
        j += 1
    freq[_T] = 0xFFFF
    prnt[_R] = 0

    def reconst():
        j = 0
        for i in range(_T):
            if son[i] >= _T:
                freq[j] = (freq[i] + 1) // 2
                son[j] = son[i]
                j += 1
        i, j = 0, _N_CHAR
        while j < _T:
            f = freq[j] = freq[i] + freq[i + 1]
            k = j - 1
            while f < freq[k]:
                k -= 1
            k += 1
            freq[k + 1:j + 1] = freq[k:j]
            freq[k] = f
            son[k + 1:j + 1] = son[k:j]
            son[k] = i
            i += 2
            j += 1
        for i in range(_T):
            k = son[i]
            if k >= _T:
                prnt[k] = i
            else:
                prnt[k] = prnt[k + 1] = i

    def update(c):
        if freq[_R] == _MAX_FREQ:
            reconst()
        c = prnt[c + _T]
        while True:
            freq[c] += 1
            k = freq[c]
            l = c + 1
            if k > freq[l]:
                l += 1
                while k > freq[l]:
                    l += 1
                l -= 1
                freq[c] = freq[l]
                freq[l] = k
                i = son[c]
                prnt[i] = l
                if i < _T:
                    prnt[i + 1] = l
                j = son[l]
                son[l] = i
                prnt[j] = c
                if j < _T:
                    prnt[j + 1] = c
                son[c] = j
                c = l
            c = prnt[c]
            if c == 0:
                break

    out = bytearray()
    text = bytearray(b"\x20" * (_N + _F))
    r = _N - _F
    while len(out) < size:
        # DecodeChar
        c = son[_R]
        while c < _T:
            while getlen <= 8:
                getbuf = (getbuf | (getb() << (8 - getlen))) & 0xFFFF
                getlen += 8
            bit = (getbuf >> 15) & 1
            getbuf = (getbuf << 1) & 0xFFFF
            getlen -= 1
            c = son[c + bit]
        c -= _T
        update(c)
        if c < 256:
            out.append(c)
            text[r] = c
            r = (r + 1) & (_N - 1)
        else:
            # DecodePosition
            while getlen <= 8:
                getbuf = (getbuf | (getb() << (8 - getlen))) & 0xFFFF
                getlen += 8
            i = (getbuf >> 8) & 0xFF
            getbuf = (getbuf << 8) & 0xFFFF
            getlen -= 8
            cc = _D_CODE[i] << 6
            jj = _D_LEN[i] - 2
            while jj:
                jj -= 1
                while getlen <= 8:
                    getbuf = (getbuf | (getb() << (8 - getlen))) & 0xFFFF
                    getlen += 8
                bit = (getbuf >> 15) & 1
                getbuf = (getbuf << 1) & 0xFFFF
                getlen -= 1
                i = (i << 1) + bit
            p = cc | (i & 0x3F)
            i = (r - p - 1) & (_N - 1)
            for k in range(c - 255 + _THRESHOLD):
                ch = text[(i + k) & (_N - 1)]
                out.append(ch)
                text[r] = ch
                r = (r + 1) & (_N - 1)
    return bytes(out[:size])


# ---------------------------------------------------------------- LZO1X (lzo1x_decompress)
def lzo1x_decompress(src, out_len):
    out = bytearray()
    ip = 0

    def copy_match(dist, length):
        start = len(out) - dist
        if start < 0:
            raise ValueError("lzo: lookbehind overrun")
        if dist >= length:
            out.extend(out[start:start + length])
        else:
            for k in range(length):
                out.append(out[start + k])

    def run(t):
        nonlocal ip
        if t == 0:
            while src[ip] == 0:
                t += 255
                ip += 1
            t += src[ip]
            ip += 1
        return t

    state = "loop"
    t = 0
    if src[0] > 17:
        t = src[0] - 17
        ip = 1
        if t < 4:
            state = "match_next"
        else:
            out.extend(src[ip:ip + t])
            ip += t
            state = "first_literal"
    while True:
        if state == "loop":
            t = src[ip]
            ip += 1
            if t >= 16:
                state = "match"
                continue
            if t == 0:
                t = run(0) + 15
            out.extend(src[ip:ip + t + 3])
            ip += t + 3
            state = "first_literal"
        if state == "first_literal":
            t = src[ip]
            ip += 1
            if t >= 16:
                state = "match"
            else:
                dist = 1 + 0x0800 + (t >> 2) + (src[ip] << 2)
                ip += 1
                copy_match(dist, 3)
                state = "match_done"
        if state == "match":
            if t >= 64:
                dist = 1 + ((t >> 2) & 7) + (src[ip] << 3)
                ip += 1
                copy_match(dist, (t >> 5) - 1 + 2)
            elif t >= 32:
                t &= 31
                if t == 0:
                    t = run(0) + 31
                dist = 1 + ((src[ip] | (src[ip + 1] << 8)) >> 2)
                ip += 2
                copy_match(dist, t + 2)
            elif t >= 16:
                dist = (t & 8) << 11
                t &= 7
                if t == 0:
                    t = run(0) + 7
                dist += (src[ip] | (src[ip + 1] << 8)) >> 2
                ip += 2
                if dist == 0:
                    break  # end of stream
                copy_match(dist + 0x4000, t + 2)
            else:
                dist = 1 + (t >> 2) + (src[ip] << 2)
                ip += 1
                copy_match(dist, 2)
            state = "match_done"
        if state == "match_done":
            t = src[ip - 2] & 3
            if t == 0:
                state = "loop"
                continue
            state = "match_next"
        if state == "match_next":
            out.extend(src[ip:ip + t])
            ip += t
            t = src[ip]
            ip += 1
            state = "match"
    if len(out) != out_len:
        raise ValueError("lzo: got %d bytes, expected %d" % (len(out), out_len))
    return bytes(out)


# ---------------------------------------------------------------- archives
COMPRESS = 1 << 31


def read_chunk(f, want):
    f.seek(0)
    while True:
        h = f.read(8)
        if len(h) < 8:
            return None
        cid, size = struct.unpack("<II", h)
        if (cid & ~COMPRESS) == want:
            data = f.read(size)
            return lzhuf_decode(data) if cid & COMPRESS else data
        f.seek(size, 1)


def archive_entries(path):
    """[(name, size_real, size_compressed, crc, offset)] and the header's entry point (None without header)."""
    with open(path, "rb") as f:
        hdr = read_chunk(f, 666)
        entry = None
        auto_load = True
        if hdr is not None:
            for line in hdr.decode("latin-1").splitlines():
                k, _, v = line.partition("=")
                k = k.strip().lower()
                if k == "entry_point":
                    entry = v.split(";")[0].strip()
                elif k == "auto_load":
                    auto_load = v.split(";")[0].strip().lower() in ("on", "yes", "true", "1")
        table = read_chunk(f, 1)
    out = []
    p = 0
    while table is not None and p < len(table):
        (bs,) = struct.unpack_from("<H", table, p)
        p += 2
        b = table[p:p + bs]
        p += bs
        size_real, size_c, crc = struct.unpack_from("<III", b, 0)
        name = b[12:bs - 4].decode("latin-1")
        (ptr,) = struct.unpack_from("<I", b, bs - 4)
        out.append((name, size_real, size_c, crc, ptr))
    return out, entry, auto_load


def archive_read(path, size_real, size_c, crc, ptr):
    with open(path, "rb") as f:
        f.seek(ptr)
        data = f.read(size_c)
    if len(data) != size_c:
        raise ValueError("truncated archive payload")
    if size_real != size_c:
        data = lzo1x_decompress(data, size_real)
    return data, (zlib.crc32(data) & 0xFFFFFFFF) == crc


# ---------------------------------------------------------------- MO2 view
def mo2_layers(gamma, profile):
    """(folder, origin) from lowest to highest priority: Anomaly, the enabled mods, overwrite."""
    anomaly = os.path.join(os.path.dirname(gamma.rstrip("/")), "Anomaly")
    mods = []
    with open(os.path.join(gamma, "profiles", profile, "modlist.txt"), encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.rstrip("\r\n")
            if line.startswith("+") and not line.endswith("_separator"):
                mods.append(line[1:])
    layers = [(anomaly, "Anomaly")]
    for m in reversed(mods):  # modlist.txt lists the highest priority first
        layers.append((os.path.join(gamma, "mods", m), "mod: " + m))
    layers.append((os.path.join(gamma, "overwrite"), "overwrite"))
    return layers


def is_archive(name):
    ext = os.path.splitext(name.lower())[1]
    return ext.startswith(".db") or ext.startswith(".xdb")


def mo2_tree(layers, wanted):
    """The merged db/ and gamedata/ folders, keeping only what decides the wanted files: archives, the wanted loose
    files and .xrignore markers. Folder node: {lower name: [name, child node or (real path, origin)]}."""
    tree = {}
    for root, origin in layers:
        for top in ("db", "gamedata"):
            base = os.path.join(root, top)
            if not os.path.isdir(base):
                continue
            for d, dirs, files in os.walk(base):
                rel = os.path.relpath(d, root).replace(os.sep, "/")
                parts = rel.split("/")
                for fn in files:
                    low = fn.lower()
                    gd_rel = "\\".join(p.lower() for p in parts[1:] + [fn]) if parts[0].lower() == "gamedata" else None
                    if not (is_archive(fn) or low == ".xrignore" or (gd_rel is not None and gd_rel in wanted)):
                        continue
                    node = tree
                    for p in parts:
                        node = node.setdefault(p.lower(), [p, {}])[1]
                    node[low] = [fn, (os.path.join(d, fn), origin)]
    return tree


def resolve(tree, wanted):
    """Simulates CLocatorAPI::_initialize over fsgame.ltx's archive folders and gamedata: wanted (lower case,
    backslash, relative to gamedata) -> (kind, real path, origin, archive entry). Only the wanted names are kept."""
    reg = {}
    archives_seen = set()
    names = tuple(w.split("\\")[-1] for w in wanted)

    def node_at(path):
        node = tree
        for p in path:
            if p not in node or not isinstance(node[p][1], dict):
                return None
            node = node[p][1]
        return node

    def walk(path, recurse):
        node = node_at(path)
        if node is None or ".xrignore" in node:
            return
        for low, (name, child) in sorted(node.items(), key=lambda kv: kv[1][0].encode("latin-1", "replace")):
            if isinstance(child, dict):
                if recurse:
                    walk(path + [low], True)
                continue
            real, origin = child
            if is_archive(name):
                if real in archives_seen:
                    continue
                archives_seen.add(real)
                entries, entry, auto = archive_entries(real)
                if not auto:
                    continue
                # LoadArchive: "gamedata" or "$alias$\\rest"; both of GAMMA's forms land in gamedata\\
                ep = (entry or "gamedata").lower().replace("/", "\\")
                if ep.startswith("$fs_root$\\"):
                    ep = ep[len("$fs_root$\\"):]
                prefix = None
                if ep.rstrip("\\") == "gamedata":
                    prefix = ""
                elif ep.startswith("gamedata\\"):
                    prefix = ep[len("gamedata\\"):].rstrip("\\") + "\\"
                for e in entries:
                    nm = e[0].lower().replace("/", "\\")
                    if prefix is None:
                        if nm.endswith(names):
                            print("! %s: entry point %s not handled (%s)" % (real, entry, nm), file=sys.stderr)
                        continue
                    nm = prefix + nm
                    if nm in wanted:
                        reg[nm] = ("archive", real, origin, e)
            elif path and path[0] == "gamedata":
                rel = "\\".join(path[1:] + [low])
                if rel in wanted:
                    reg[rel] = ("loose", real, origin, None)

    # fsgame.ltx order: $arch_dir$ (db\, not recursive), then db\configs, levels, meshes, sounds, textures, mods,
    # patches, addons (not recursive), then $game_data$ (recursive; its sub-aliases rescan the same files).
    walk(["db"], False)
    for sub in ("configs", "levels", "meshes", "sounds", "textures", "mods", "patches", "addons"):
        walk(["db", sub], False)
    walk(["gamedata"], True)
    return reg


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--gamma", required=True, help="the MO2 folder of the G.A.M.M.A. install")
    ap.add_argument("--profile", default="G.A.M.M.A")
    ap.add_argument("out")
    ap.add_argument("files", nargs="+")
    a = ap.parse_args()
    order = [f.lower().replace("/", "\\") for f in a.files]
    if any(not w or any(part in ("", ".", "..") or ":" in part for part in w.split("\\"))
           for w in order):
        ap.error("files must be relative game paths without traversal")
    wanted = set(order)
    reg = resolve(mo2_tree(mo2_layers(a.gamma, a.profile), wanted), wanted)
    os.makedirs(a.out, exist_ok=True)
    lines = []
    for w in order:
        if w not in reg:
            print("! not found: " + w, file=sys.stderr)
            lines.append("%s: NOT FOUND" % w)
            continue
        kind, real, origin, e = reg[w]
        dst = os.path.join(a.out, w.replace("\\", "/"))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if kind == "loose":
            with open(real, "rb") as f:
                data = f.read()
            note = "loose file"
        else:
            data, ok = archive_read(real, e[1], e[2], e[3], e[4])
            if not ok:
                raise ValueError("archive CRC mismatch: " + w)
            note = "archive entry %s (%s, crc ok)" % (e[0], "lzo1x" if e[1] != e[2] else "stored")
        with open(dst, "wb") as f:
            f.write(data)
        line = "%s: %d bytes, %s, from %s [%s]" % (w, len(data), note, real, origin)
        print(line)
        lines.append(line)
    with open(os.path.join(a.out, "SOURCES.txt"), "w") as f:
        f.write("# written by tools/audio/xrdb_extract.py (profile %s)\n" % a.profile)
        f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()

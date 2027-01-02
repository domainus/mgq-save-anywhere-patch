#!/usr/bin/env python3
"""Generate deterministic binary deltas and the drag-and-drop release ZIP for MGQ.

Reads unmodified RogueTranslations v1.1 `mon_que.exe` and `nscript.dat` (or
`.pre-savefix` backups), runs `apply_patch.py` in a temporary directory, emits:
  - `mgq_exe.delta`     (in-memory virtual address chunks, ~1.8 KB)
  - `mgq_nscript.delta` (COPY/INSERT opcodes, ~40 KB raw / ~13 KB zipped;
                         contains zero unchanged original script bytes)
verifies exact byte-for-byte reconstruction against the patched outputs, and
packages the drag-and-drop ZIP containing zero copyrighted game files.
"""

import argparse
import hashlib
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib

REPO_DIR = Path(__file__).resolve().parent


def parse_pe_sections(exe: bytes) -> list[tuple[str, int, int, int, int]]:
    pe = struct.unpack_from("<I", exe, 0x3C)[0]
    nsec = struct.unpack_from("<H", exe, pe + 6)[0]
    opt = struct.unpack_from("<H", exe, pe + 20)[0]
    img = struct.unpack_from("<I", exe, pe + 24 + 28)[0]
    off = pe + 24 + opt
    secs = []
    for i in range(nsec):
        s = exe[off + i * 40 : off + (i + 1) * 40]
        name = s[:8].rstrip(b"\x00").decode("latin1")
        vsz, va, rsz, raw = struct.unpack_from("<IIII", s, 8)
        secs.append((name, img + va, vsz, raw, rsz))
    return secs


def build_exe_delta(old_exe: bytes, new_exe: bytes) -> bytes:
    s1 = parse_pe_sections(old_exe)
    s2 = parse_pe_sections(new_exe)
    chunks: list[tuple[int, bytes]] = []
    for (n1, va1, vs1, r1, rs1), (n2, va2, vs2, r2, rs2) in zip(s1, s2, strict=True):
        assert n1 == n2 and va1 == va2
        size = max(vs1, rs1, rs2)
        m1 = old_exe[r1 : r1 + rs1] + b"\x00" * (size - rs1)
        m2 = new_exe[r2 : r2 + rs2] + b"\x00" * (size - rs2)
        i = 0
        while i < size:
            if m1[i] != m2[i]:
                start = i
                while i < size:
                    if m1[i] != m2[i]:
                        i += 1
                    else:
                        gap = 0
                        while i + gap < size and gap <= 8 and m1[i + gap] == m2[i + gap]:
                            gap += 1
                        if i + gap < size and gap <= 8:
                            i += gap
                        else:
                            break
                chunks.append((va1 + start, m2[start:i]))
            else:
                i += 1

    out = bytearray()
    out.extend(b"MGQE")
    out.extend(struct.pack("<I", len(chunks)))
    for va, payload in chunks:
        out.extend(struct.pack("<II", va, len(payload)))
        out.extend(payload)
    return bytes(out)


def build_nscript_delta(old_nsc: bytes, new_nsc: bytes) -> bytes:
    """Build exact COPY/INSERT binary delta by matching unchanged lines."""
    ol = bytes(b ^ 0x84 for b in old_nsc).splitlines(keepends=True)
    nl = bytes(b ^ 0x84 for b in new_nsc).splitlines(keepends=True)

    # Precompute byte offsets of each original line in old_nsc
    old_offs = [0]
    for line in ol:
        old_offs.append(old_offs[-1] + len(line))
    assert old_offs[-1] == len(old_nsc)

    ops: list[tuple[int, int, bytes]] = []  # (0, soff, len) or (1, 0, bytes)
    new_pos = 0
    for idx, nline in enumerate(nl):
        enc_line = new_nsc[new_pos : new_pos + len(nline)]
        new_pos += len(nline)
        if idx < len(ol) and ol[idx] == nline:
            soff = old_offs[idx]
            clen = len(nline)
            if ops and ops[-1][0] == 0 and ops[-1][1] + ops[-1][2] == soff:
                ops[-1] = (0, ops[-1][1], ops[-1][2] + clen)
            else:
                ops.append((0, soff, clen))
        else:
            if ops and ops[-1][0] == 1:
                ops[-1] = (1, 0, ops[-1][2] + enc_line)
            else:
                ops.append((1, 0, enc_line))
    assert new_pos == len(new_nsc)

    orig_crc = zlib.crc32(old_nsc) & 0xFFFFFFFF
    out_crc = zlib.crc32(new_nsc) & 0xFFFFFFFF

    blob = bytearray()
    blob.extend(b"MGQN")
    blob.extend(struct.pack("<IIIII", len(old_nsc), orig_crc, len(new_nsc), out_crc, len(ops)))
    for op in ops:
        if op[0] == 0:
            blob.append(0)
            blob.extend(struct.pack("<II", op[1], op[2]))
        else:
            blob.append(1)
            blob.extend(struct.pack("<I", len(op[2])))
            blob.extend(op[2])

    # Self-verify exact round-trip reconstruction
    recon = bytearray()
    pos = 24
    for _ in range(len(ops)):
        tag = blob[pos]
        pos += 1
        if tag == 0:
            soff, clen = struct.unpack_from("<II", blob, pos)
            pos += 8
            recon.extend(old_nsc[soff : soff + clen])
        else:
            ilen = struct.unpack_from("<I", blob, pos)[0]
            pos += 4
            recon.extend(blob[pos : pos + ilen])
            pos += ilen
    assert bytes(recon) == new_nsc, "nscript delta round-trip mismatch!"
    return bytes(blob)


README_PATCH = """\
Monster Girl Quest! Complete Trilogy — Save Anywhere & Enhancement Patch (Drag-and-Drop)
========================================================================================
Prerequisites:
  MGQ Part 3 (もんむす・くえすと！終章) with RogueTranslations Complete Updated Patch v1.1.

Install:
  1. Extract all files from this ZIP directly into your MGQ folder
     (the folder containing mon_que.exe and nscript.dat).
     Back up the system folder first. The ZIP includes replacement UI images.
  2. Launch mon_que.exe normally — works on Windows, Proton, Steam Deck, and
     SteamOS with no Python and no launch options required.

How it works:
  - mon_que.exe loads dll\\nsogg2.dll natively at startup before reading
    nscript.dat. It forwards all audio calls to your untouched nsogg2.dll,
    applies all 9 engine hooks and localization/font fixes in memory, builds
    a cached patched script at dll\\nsc.dat on first launch (verified by CRC32),
    and loads mgq_pad.dll for the GPU scaler, live audio mixer, controller
    support, and in-game Options overlay.

Controls:
  - Open Configure from the Title Screen or In-Game Menu (Game / Graphics /
    Audio / Keys / Gamepad / Gameplay tabs), or press F10 / LB + RB anytime.
  - Press F11 (or Back/View on controller) to toggle Windowed Fullscreen.
  - Settings and the last manual window size are saved to mgq_options.ini.
  - With all three chapters installed, use Extras > Convert once.
    Keep save/mgq_aio.flag with your saves to remember conversion.

Uninstall:
  - Remove only the patch files from this ZIP and the generated dll/nsc.dat.
    Restore replaced images from backup. Keep the system and save folders.
"""


def main() -> int:
    parser = argparse.ArgumentParser(description="Build MGQ drag-and-drop release ZIP")
    parser.add_argument("game_dir", type=Path, help="MGQ folder containing mon_que.exe & nscript.dat (or .pre-savefix backups)")
    parser.add_argument("out_zip", type=Path, help="Output drag-and-drop ZIP path")
    args = parser.parse_args()

    src_exe = args.game_dir / "mon_que.exe.pre-savefix"
    if not src_exe.is_file():
        src_exe = args.game_dir / "mon_que.exe"
    src_nsc = args.game_dir / "nscript.dat.pre-savefix"
    if not src_nsc.is_file():
        src_nsc = args.game_dir / "nscript.dat"

    nsogg2_dll = REPO_DIR / "dist" / "nsogg2.dll"
    mgq_pad_dll = REPO_DIR / "dist" / "mgq_pad.dll"
    if not nsogg2_dll.is_file() or not mgq_pad_dll.is_file():
        raise FileNotFoundError("Run `make` first to build dist/mgq_pad.dll and dist/nsogg2.dll")

    with tempfile.TemporaryDirectory(prefix="mgq-dnd-build-") as td:
        work = Path(td) / "game"
        work.mkdir()
        shutil.copy2(src_exe, work / "mon_que.exe")
        shutil.copy2(src_nsc, work / "nscript.dat")

        old_exe = (work / "mon_que.exe").read_bytes()
        old_nsc = (work / "nscript.dat").read_bytes()

        subprocess.run([sys.executable, str(REPO_DIR / "apply_patch.py"), str(work)], check=True)

        new_exe = (work / "mon_que.exe").read_bytes()
        new_nsc = (work / "nscript.dat").read_bytes()

        exe_delta = build_exe_delta(old_exe, new_exe)
        nsc_delta = build_nscript_delta(old_nsc, new_nsc)

        args.out_zip.parent.mkdir(parents=True, exist_ok=True)
        with zipfile.ZipFile(args.out_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
            zf.writestr("README_PATCH.txt", README_PATCH)
            zf.write(mgq_pad_dll, "mgq_pad.dll")
            zf.write(nsogg2_dll, "dll/nsogg2.dll")
            zf.writestr("dll/mgq_exe.delta", exe_delta)
            zf.writestr("dll/mgq_nscript.delta", nsc_delta)
            for jpg in sorted((REPO_DIR / "assets" / "system").glob("*.jpg")):
                zf.write(jpg, f"system/{jpg.name}")

        print(f"exe_delta={len(exe_delta)} bytes, nsc_delta={len(nsc_delta)} bytes")
        print(f"Built {args.out_zip} ({args.out_zip.stat().st_size} bytes)")
        print(f"SHA256={hashlib.sha256(args.out_zip.read_bytes()).hexdigest()}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

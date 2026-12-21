#!/usr/bin/env python3
"""
Monster Girl Quest! Complete Trilogy (RogueTranslations v1.1, Jan 2, 2014)
Save-Anywhere, Bugfix, Full English Polish & Native XInput Controller Patcher (v5.1)

Usage:
  python3 apply_patch.py "/path/to/もんむす・くえすと！終章"
  python3 apply_patch.py "/path/to/もんむす・くえすと！終章" --restore
"""
import argparse
import hashlib
import os
import re
import shutil
import stat
import struct
import sys

EXPECTED_EXE_SHA256 = "ea5fef0c7c31bc77c879ad3798a64d618dfcad324d8c7d1a38a00022e041c397"
EXPECTED_NSC_SHA256 = "db7f0bcf782a66ee85e53b57ca5cb1d4c291b2b12e2cf75eba940464f0ffb806"
EXPECTED_EXE_SIZE = 1098104
EXPECTED_NSC_SIZE = 11255467


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise RuntimeError(msg)


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def compute_town_map_offsets(src_nsc: str) -> list[int]:
    """Compute exact 0-based byte offsets of the first command in all 84 *city*_main / *map*_2 menus."""
    raw = open(src_nsc, "rb").read()
    require(len(raw) == EXPECTED_NSC_SIZE, f"Unexpected nscript.dat size: {len(raw)} != {EXPECTED_NSC_SIZE}")
    nsc_sha = hashlib.sha256(raw).hexdigest()
    require(nsc_sha == EXPECTED_NSC_SHA256, f"Unexpected nscript.dat SHA256: {nsc_sha} != {EXPECTED_NSC_SHA256}")
    dec = bytes(b ^ 0x84 for b in raw)
    raw_lines = dec.splitlines(keepends=True)
    require(len(raw_lines) == 376820, f"Unexpected line count: {len(raw_lines)}")

    line_offs = [0]
    for rl in raw_lines:
        line_offs.append(line_offs[-1] + len(rl))

    cur = ("", 0)
    city_map_labels = {}
    for i in range(343191, len(raw_lines) + 1):
        s = raw_lines[i - 1].decode("cp932", "replace").strip()
        if s.startswith("*"):
            cur = (s.split()[0].split(";")[0], i)
        if "gosub *menu" in s.lower() or "gosub *saveload" in s.lower():
            city_map_labels[cur] = True
    require(len(city_map_labels) == 84, f"Expected 84 city/map labels, got {len(city_map_labels)}")

    offsets = []
    for lbl, lno in sorted(city_map_labels.keys(), key=lambda x: x[1]):
        k = lno + 1
        found = None
        while k <= len(raw_lines):
            st = raw_lines[k - 1].strip()
            if st and not st.startswith(b";"):
                ws = len(raw_lines[k - 1]) - len(raw_lines[k - 1].lstrip(b" \t"))
                found = line_offs[k - 1] + ws
                break
            k += 1
        require(found is not None, f"No first command found for {lbl} at L{lno}")
        offsets.append(found)
    require(offsets == sorted(set(offsets)), "Town/map offsets not strictly sorted & unique")
    return offsets


def assemble(base_va: int, build_fn) -> bytes:
    code = bytearray()
    labels: dict[str, int] = {}
    fixups: list[tuple[int, int | str, str]] = []

    def cur_va() -> int:
        return base_va + len(code)

    def emit(b: bytes) -> None:
        code.extend(b)

    def label(name: str) -> None:
        require(name not in labels, f"Duplicate label: {name}")
        labels[name] = cur_va()

    def jmp32(t) -> None:
        emit(b"\xE9")
        fixups.append((len(code), t, "rel32"))
        emit(b"\x00\x00\x00\x00")

    def call32(t) -> None:
        emit(b"\xE8")
        fixups.append((len(code), t, "rel32"))
        emit(b"\x00\x00\x00\x00")

    def jcc32(op2: int, t) -> None:
        emit(bytes([0x0F, op2]))
        fixups.append((len(code), t, "rel32"))
        emit(b"\x00\x00\x00\x00")

    def jcc8(op1: int, t) -> None:
        emit(bytes([op1]))
        fixups.append((len(code), t, "rel8"))
        emit(b"\x00")

    def jmp8(t) -> None:
        emit(b"\xEB")
        fixups.append((len(code), t, "rel8"))
        emit(b"\x00")

    build_fn(emit, label, jmp32, call32, jcc32, jcc8, jmp8)
    for off, target, kind in fixups:
        tgt_va = target if isinstance(target, int) else labels[target]
        if kind == "rel32":
            struct.pack_into("<i", code, off, tgt_va - (base_va + off + 4))
        else:
            rel = tgt_va - (base_va + off + 1)
            require(-128 <= rel <= 127, f"rel8 out of range for {target}: {rel}")
            struct.pack_into("<b", code, off, rel)
    return bytes(code)


def patch_exe(src_exe: str, out_exe: str, town_map_offsets: list[int]) -> None:
    exe = bytearray(open(src_exe, "rb").read())
    require(len(exe) == EXPECTED_EXE_SIZE, f"Unexpected mon_que.exe size: {len(exe)} != {EXPECTED_EXE_SIZE}")
    exe_sha = hashlib.sha256(exe).hexdigest()
    require(exe_sha == EXPECTED_EXE_SHA256, f"Unexpected mon_que.exe SHA256: {exe_sha} != {EXPECTED_EXE_SHA256}")

    pe_off = struct.unpack_from("<I", exe, 0x3C)[0]
    require(exe[pe_off:pe_off+4] == b"PE\x00\x00", "Invalid PE signature")
    num_sec = struct.unpack_from("<H", exe, pe_off + 6)[0]
    opt_sz = struct.unpack_from("<H", exe, pe_off + 20)[0]
    sec_off = pe_off + 24 + opt_sz
    patch_hdr = None
    for i in range(num_sec):
        o = sec_off + i * 40
        if exe[o:o+8].rstrip(b"\x00") == b".patch":
            patch_hdr = o
            break
    require(patch_hdr is not None, ".patch section not found (ensure RogueTranslations word-wrap mon_que.exe is used)")
    vsize, vaddr, rsize, raddr = struct.unpack_from("<IIII", exe, patch_hdr + 8)
    require((vsize, vaddr, rsize, raddr) == (0x1000, 0x381000, 0x378, 0x10BE00),
            f"Unexpected .patch geometry: {(hex(vsize), hex(vaddr), hex(rsize), hex(raddr))}")
    require(len(exe) == raddr + rsize, "Unexpected trailing bytes after .patch")

    NEW_RSIZE = 0xA00
    exe.extend(b"\x00" * (NEW_RSIZE - rsize))
    struct.pack_into("<I", exe, patch_hdr + 16, NEW_RSIZE)
    PATCH_VA = 0x400000 + vaddr  # 0x781000

    def place(rel_off: int, data: bytes, max_len: int, name: str) -> None:
        require(len(data) <= max_len, f"{name} too large: {len(data)} > {max_len}")
        require(rel_off + len(data) <= NEW_RSIZE, f"{name} exceeds .patch SizeOfRawData")
        exe[raddr + rel_off : raddr + rel_off + len(data)] = data

    def patch_code(va: int, expected: bytes, replacement: bytes, name: str) -> None:
        raw_off = va - 0x401000 + 0x400
        require(len(expected) == len(replacement), f"{name} length mismatch")
        require(exe[raw_off:raw_off+len(expected)] == expected,
                f"{name} bytes mismatch at 0x{va:X}: {exe[raw_off:raw_off+len(expected)].hex()}")
        exe[raw_off:raw_off+len(replacement)] = replacement

    # Data region in .patch
    PAD_DLL_VA = PATCH_VA + 0x7B0
    PAD_INIT_VA = PATCH_VA + 0x7C0
    K32_STR_VA = PATCH_VA + 0x7D0
    MFE_STR_VA = PATCH_VA + 0x7E0
    MFE_PTR_VA = PATCH_VA + 0x7F0
    TOWN_TBL_VA = PATCH_VA + 0x800
    place(0x7B0, b"mgq_pad.dll\x00", 16, "pad_dll_str")
    place(0x7C0, b"mgq_pad_init\x00", 16, "pad_init_str")
    place(0x7D0, b"kernel32.dll\x00", 16, "k32_str")
    place(0x7E0, b"MoveFileExA\x00", 16, "mfe_str")
    place(0x7F0, b"\x00\x00\x00\x00", 4, "mfe_ptr")
    place(0x800, b"".join(struct.pack("<I", off) for off in town_map_offsets), 0x200, "town_map_table")
    TOWN_COUNT = len(town_map_offsets)
    TOWN_MIN = town_map_offsets[0]
    TOWN_MAX = town_map_offsets[-1]

    # Hook 1 (0x45FFE1 -> 0x781380): savepoint on '>' English dialogue lines
    TRAMP1_VA = PATCH_VA + 0x380
    def build_tramp1(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        emit(b"\x83\x3D" + struct.pack("<I", 0x677184) + b"\x00")
        jcc32(0x84, 0x460062)
        emit(b"\x60")
        emit(b"\x33\xF6")
        emit(b"\x39\x35" + struct.pack("<I", 0x633DF0))
        jcc8(0x74, "check_cursor")
        emit(b"\x68" + struct.pack("<I", 0x678BF8))
        emit(b"\x89\x35" + struct.pack("<I", 0x633DF0))
        emit(b"\x89\x35" + struct.pack("<I", 0x62C17C))
        emit(b"\x89\x35" + struct.pack("<I", 0x62C39C))
        call32(0x403210)
        emit(b"\xFF\x35" + struct.pack("<I", 0x50CE6C))
        call32(0x443F30)
        label("check_cursor")
        emit(b"\x80\x3D" + struct.pack("<I", 0x6772A7) + b"\x00")
        jcc8(0x75, "done")
        emit(b"\x39\x35" + struct.pack("<I", 0x62C17C))
        jcc8(0x75, "done")
        emit(b"\x39\x35" + struct.pack("<I", 0x62C39C))
        jcc8(0x75, "done")
        emit(b"\x39\x35" + struct.pack("<I", 0x677188))
        jcc8(0x75, "do_savepoint")
        emit(b"\x39\x35" + struct.pack("<I", 0x5D517C))
        jcc8(0x74, "done")
        label("do_savepoint")
        call32(0x442E80)
        label("done")
        emit(b"\x61")
        jmp32(0x45FFEA)

    tramp1 = assemble(TRAMP1_VA, build_tramp1)
    place(0x380, tramp1, 0x80, "tramp1")
    patch_code(0x45FFE1, bytes.fromhex("833d84716700007478"),
               b"\xE9" + struct.pack("<i", TRAMP1_VA - (0x45FFE1 + 5)) + b"\x90\x90\x90\x90", "hook1")

    # Hook 2 (0x42E70B -> 0x781400): Clamp negative mid() length + CP932 lead-byte trim
    TRAMP2_VA = PATCH_VA + 0x400
    def build_tramp2(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        emit(b"\x85\xC0")
        jcc8(0x79, "nonneg")
        emit(b"\x33\xC0")
        label("nonneg")
        emit(b"\xC6\x04\x07\x00")
        emit(b"\x50\x51\x52")
        emit(b"\x33\xC9")
        label("loop")
        emit(b"\x8A\x14\x0F")
        emit(b"\x84\xD2")
        jcc8(0x74, "end")
        emit(b"\x80\xFA\x81")
        jcc8(0x72, "single")
        emit(b"\x80\xFA\x9F")
        jcc8(0x76, "lead")
        emit(b"\x80\xFA\xE0")
        jcc8(0x72, "single")
        emit(b"\x80\xFA\xFC")
        jcc8(0x77, "single")
        label("lead")
        emit(b"\x80\x7C\x0F\x01\x00")
        jcc8(0x75, "pair")
        emit(b"\xC6\x04\x0F\x00")
        jmp8("end")
        label("pair")
        emit(b"\x83\xC1\x02")
        jmp8("loop")
        label("single")
        emit(b"\x41")
        jmp8("loop")
        label("end")
        emit(b"\x5A\x59\x58")
        jmp32(0x42E713)

    tramp2 = assemble(TRAMP2_VA, build_tramp2)
    place(0x400, tramp2, 0x80, "tramp2")
    patch_code(0x42E70B, bytes.fromhex("c684047c63000000"),
               b"\xE9" + struct.pack("<i", TRAMP2_VA - (0x42E70B + 5)) + b"\x90\x90\x90", "hook2")

    # Hook 3 (0x4608B0 -> 0x781480): Zero-shift 84 town & world-map savepoint table
    TRAMP3_VA = PATCH_VA + 0x480
    def build_tramp3(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        emit(b"\x8B\x0D" + struct.pack("<I", 0x55E3A0))
        emit(b"\x81\xF9" + struct.pack("<I", TOWN_MIN))
        jcc8(0x72, "done")
        emit(b"\x81\xF9" + struct.pack("<I", TOWN_MAX))
        jcc8(0x77, "done")
        emit(b"\x50\x52\x53\x56")
        emit(b"\x33\xC0")
        emit(b"\xBA" + struct.pack("<I", TOWN_COUNT - 1))
        emit(b"\xBE" + struct.pack("<I", TOWN_TBL_VA))
        label("bsearch")
        emit(b"\x3B\xC2")
        jcc8(0x7F, "not_found")
        emit(b"\x8D\x1C\x10")
        emit(b"\xD1\xEB")
        emit(b"\x3B\x0C\x9E")
        jcc8(0x74, "found")
        jcc8(0x72, "go_left")
        emit(b"\x8D\x43\x01")
        jmp8("bsearch")
        label("go_left")
        emit(b"\x8D\x53\xFF")
        jmp8("bsearch")
        label("found")
        emit(b"\x60")
        call32(0x442E80)
        emit(b"\x61")
        label("not_found")
        emit(b"\x5E\x5B\x5A\x58")
        label("done")
        jmp32(0x4608B6)

    tramp3 = assemble(TRAMP3_VA, build_tramp3)
    place(0x480, tramp3, 0x80, "tramp3")
    patch_code(0x4608B0, bytes.fromhex("8b0da0e35500"),
               b"\xE9" + struct.pack("<i", TRAMP3_VA - (0x4608B0 + 5)) + b"\x90", "hook3")

    # Hook 4 (0x4355D7 -> 0x781500): `csel` choice-menu savepoint hook (all 117 choices)
    TRAMP4_VA = PATCH_VA + 0x500
    def build_tramp4(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        jcc32(0x85, 0x4356C4)
        emit(b"\x60")
        emit(b"\x8B\x35" + struct.pack("<I", 0x55E3A0))
        emit(b"\xA1" + struct.pack("<I", 0x62F54C))
        emit(b"\xA3" + struct.pack("<I", 0x55E3A0))
        call32(0x442E80)
        emit(b"\x89\x35" + struct.pack("<I", 0x55E3A0))
        emit(b"\x61")
        jmp32(0x4355DD)

    tramp4 = assemble(TRAMP4_VA, build_tramp4)
    place(0x500, tramp4, 0x80, "tramp4")
    patch_code(0x4355D7, bytes.fromhex("0f85e7000000"),
               b"\xE9" + struct.pack("<i", TRAMP4_VA - (0x4355D7 + 5)) + b"\x90", "hook4")

    # Hook 5: Atomic temp-file + MoveFileExA writer for saveN.dat & gloval.sav
    HELPER_VA = PATCH_VA + 0x640
    def build_atomic_helper(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        emit(b"\x55\x89\xE5\x81\xEC\x10\x01\x00\x00\x53\x56\x57")
        emit(b"\x8B\x75\x08")
        emit(b"\x8D\xBD\xF0\xFE\xFF\xFF")
        emit(b"\x33\xC9")
        label("copy_loop")
        emit(b"\x8A\x04\x0E")
        emit(b"\x84\xC0")
        jcc8(0x74, "copy_done")
        emit(b"\x81\xF9\xFA\x00\x00\x00")
        jcc32(0x83, "fail_ret")
        emit(b"\x88\x04\x0F")
        emit(b"\x41")
        jmp8("copy_loop")
        label("copy_done")
        emit(b"\xC7\x04\x0F" + b".tmp")
        emit(b"\xC6\x44\x0F\x04\x00")
        emit(b"\x68" + struct.pack("<I", 0x482B60))
        emit(b"\x57")
        call32(0x408B57)
        emit(b"\x83\xC4\x08")
        emit(b"\x85\xC0")
        jcc32(0x84, "fail_ret")
        emit(b"\x8B\xD8")
        emit(b"\x53")
        emit(b"\xFF\x75\x10")
        emit(b"\x6A\x01")
        emit(b"\xFF\x75\x0C")
        call32(0x40A0E1)
        emit(b"\x83\xC4\x10")
        emit(b"\x8B\xF0")
        emit(b"\x53")
        call32(0x408F94)
        emit(b"\x83\xC4\x04")
        emit(b"\x85\xC0")
        jcc8(0x75, "fail_del")
        emit(b"\x3B\x75\x10")
        jcc8(0x75, "fail_del")
        emit(b"\xA1" + struct.pack("<I", MFE_PTR_VA))
        emit(b"\x85\xC0")
        jcc8(0x75, "have_mfe")
        emit(b"\x68" + struct.pack("<I", K32_STR_VA))
        emit(b"\xFF\x15" + struct.pack("<I", 0x4780DC))
        emit(b"\x85\xC0")
        jcc8(0x74, "fail_del")
        emit(b"\x68" + struct.pack("<I", MFE_STR_VA))
        emit(b"\x50")
        emit(b"\xFF\x15" + struct.pack("<I", 0x478224))
        emit(b"\x85\xC0")
        jcc8(0x74, "fail_del")
        emit(b"\xA3" + struct.pack("<I", MFE_PTR_VA))
        label("have_mfe")
        emit(b"\x6A\x01")
        emit(b"\xFF\x75\x08")
        emit(b"\x57")
        emit(b"\xFF\xD0")
        emit(b"\x85\xC0")
        jcc8(0x74, "fail_del")
        emit(b"\x33\xC0")
        jmp8("epilogue")
        label("fail_del")
        emit(b"\x57")
        emit(b"\xFF\x15" + struct.pack("<I", 0x478240))
        label("fail_ret")
        emit(b"\xB8\x01\x00\x00\x00")
        label("epilogue")
        emit(b"\x5F\x5E\x5B\x89\xEC\x5D\xC3")

    helper = assemble(HELPER_VA, build_atomic_helper)
    place(0x640, helper, 0xE0, "atomic_write_helper")

    TRAMP5A_VA = PATCH_VA + 0x580
    def build_tramp5a(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        emit(b"\x8B\x35" + struct.pack("<I", 0x726070))
        emit(b"\x2B\x35" + struct.pack("<I", 0x726074))
        emit(b"\xA1" + struct.pack("<I", 0x6770FC))
        emit(b"\x8B\x15" + struct.pack("<I", 0x50C61C))
        emit(b"\x56\x50\x52")
        call32(HELPER_VA)
        emit(b"\x83\xC4\x0C")
        emit(b"\xA3" + struct.pack("<I", 0x632314))
        emit(b"\x85\xC0")
        jcc32(0x85, 0x442CBA)
        jmp32(0x442CF1)

    tramp5a = assemble(TRAMP5A_VA, build_tramp5a)
    place(0x580, tramp5a, 0x80, "tramp5a")
    patch_code(0x442C96, bytes.fromhex("8b151cc65000"),
               b"\xE9" + struct.pack("<i", TRAMP5A_VA - (0x442C96 + 5)) + b"\x90", "hook5a")

    TRAMP5B_VA = PATCH_VA + 0x600
    def build_tramp5b(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        emit(b"\x2B\x74\x24\x14")
        emit(b"\x8B\x15" + struct.pack("<I", 0x677100))
        emit(b"\x56\x52\x50")
        call32(HELPER_VA)
        emit(b"\x83\xC4\x0C")
        jmp32(0x42546D)

    tramp5b = assemble(TRAMP5B_VA, build_tramp5b)
    place(0x600, tramp5b, 0x40, "tramp5b")
    patch_code(0x42543C, bytes.fromhex("6874c9470050"),
               b"\xE9" + struct.pack("<i", TRAMP5B_VA - (0x42543C + 5)) + b"\x90", "hook5b")

    # Hook 6 (0x461E82 -> 0x781720): Optional native XInput controller DLL loader
    TRAMP6_VA = PATCH_VA + 0x720
    def build_tramp6(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        emit(b"\xFF\x15" + struct.pack("<I", 0x478384))
        emit(b"\x60")
        emit(b"\x68" + struct.pack("<I", PAD_DLL_VA))
        emit(b"\xFF\x15" + struct.pack("<I", 0x4781F0))
        emit(b"\x85\xC0")
        jcc8(0x74, "skip")
        emit(b"\x68" + struct.pack("<I", PAD_INIT_VA))
        emit(b"\x50")
        emit(b"\xFF\x15" + struct.pack("<I", 0x478224))
        emit(b"\x85\xC0")
        jcc8(0x74, "skip")
        emit(b"\xFF\x76\x10")
        emit(b"\xFF\xD0")
        label("skip")
        emit(b"\x61")
        jmp32(0x461E88)

    tramp6 = assemble(TRAMP6_VA, build_tramp6)
    place(0x720, tramp6, 0x40, "tramp6")
    patch_code(0x461E82, bytes.fromhex("ff1584834700"),
               b"\xE9" + struct.pack("<i", TRAMP6_VA - (0x461E82 + 5)) + b"\x90", "hook6")

    # Hook 7 (0x43EC1D + 0x433B57 -> 0x781760): Propagate Input dialog Cancel via getret
    patch_code(0x43EC1D, b"\x6A\x00", b"\x6A\x01", "input_ok_ret1")
    TRAMP7_VA = PATCH_VA + 0x760
    def build_tramp7(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        emit(b"\xFF\x15" + struct.pack("<I", 0x4782D4))
        emit(b"\x83\xF8\x01")
        emit(b"\x0F\x95\xC0")
        emit(b"\x0F\xB6\xC0")
        emit(b"\xA3" + struct.pack("<I", 0x632314))
        jmp32(0x433B5D)

    tramp7 = assemble(TRAMP7_VA, build_tramp7)
    place(0x760, tramp7, 0x50, "tramp7")
    patch_code(0x433B57, bytes.fromhex("ff15d4824700"),
               b"\xE9" + struct.pack("<i", TRAMP7_VA - (0x433B57 + 5)) + b"\x90", "hook7")

    # Translate Input dialog strings (.rdata & .rsrc) + pure ASCII "MS Gothic" font name
    jp_title = "文字列入力".encode("cp932") + b"\x00"
    en_title = b"Comment\x00\x00\x00\x00"
    rdata_start, rdata_end = 0x76A00, 0x76A00 + 0x1A000
    pos = rdata_start
    replaced_titles = 0
    while True:
        pos = exe.find(jp_title, pos, rdata_end)
        if pos == -1:
            break
        if pos == rdata_start or exe[pos-1] == 0:
            exe[pos:pos+len(jp_title)] = en_title
            replaced_titles += 1
        pos += len(jp_title)
    require(replaced_titles == 4, f"Expected 4 input dialog titles in .rdata, got {replaced_titles}")

    for va, old_b, new_str in [
        (0x482DDC, "文字列を入力してください。".encode("cp932") + b"\x00", b"Please enter a comment."),
        (0x482E04, "文字列が長すぎます。".encode("cp932") + b"\x00", b"Comment is too long."),
        (0x482E28, "全て全角文字で入力してください。".encode("cp932") + b"\x00", b"Fullwidth characters only."),
    ]:
        raw_off = va - 0x478000 + 0x76A00
        require(exe[raw_off:raw_off+len(old_b)] == old_b, f"Validation string mismatch at 0x{va:X}")
        require(len(new_str) + 1 <= len(old_b), f"Validation replacement too long at 0x{va:X}")
        exe[raw_off:raw_off+len(old_b)] = new_str + b"\x00" * (len(old_b) - len(new_str))

    for off, old_b, new_b in [
        (0x10A99E, "文字列入力".encode("utf-16le"), "Input".encode("utf-16le")),
        (0x10A9D6, "決定".encode("utf-16le"), "OK".encode("utf-16le")),
    ]:
        require(len(old_b) == len(new_b) and exe[off:off+len(old_b)] == old_b, f"RSRC mismatch at 0x{off:X}")
        exe[off:off+len(new_b)] = new_b

    jp_font = "ＭＳ ゴシック".encode("cp932") + b"\x00"
    en_font = b"MS Gothic\x00\x00\x00\x00\x00"
    for foff in (0x7E24C, 0x7E7D0, 0x81968, 0x92208):
        require(exe[foff:foff+len(jp_font)] == jp_font, f"Font bytes mismatch at 0x{foff:X}")
        exe[foff:foff+len(en_font)] = en_font

    open(out_exe, "wb").write(exe)
    os.chmod(out_exe, os.stat(out_exe).st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    print(f"[EXE] Patched {out_exe} (SHA-256: {sha256_file(out_exe)})")


def patch_nscript(src_nsc: str, out_nsc: str) -> None:
    raw = open(src_nsc, "rb").read()
    require(len(raw) == EXPECTED_NSC_SIZE, f"Unexpected nscript.dat size: {len(raw)} != {EXPECTED_NSC_SIZE}")
    nsc_sha = hashlib.sha256(raw).hexdigest()
    require(nsc_sha == EXPECTED_NSC_SHA256, f"Unexpected nscript.dat SHA256: {nsc_sha} != {EXPECTED_NSC_SHA256}")
    dec = bytes(b ^ 0x84 for b in raw)
    orig_raw_lines = dec.splitlines(keepends=True)
    raw_lines = list(orig_raw_lines)
    orig_line_count = len(raw_lines)
    require(orig_line_count == 376820, f"Unexpected line count: {orig_line_count}")

    def replace_exact(start_ln: int, end_ln: int, new_lines_str: list[str]) -> None:
        """Replace 1-based inclusive [start_ln..end_ln] preserving exact line count AND exact byte count."""
        orig_bytes = b"".join(raw_lines[start_ln-1:end_ln])
        require(len(new_lines_str) == (end_ln - start_ln + 1), f"Line count mismatch at {start_ln}..{end_ln}")
        encoded = [s.encode("cp932") + b"\n" for s in new_lines_str]
        new_bytes = b"".join(encoded)
        diff = len(orig_bytes) - len(new_bytes)
        require(diff >= 0, f"Block {start_ln}..{end_ln} grew by {-diff} bytes ({len(new_bytes)} > {len(orig_bytes)})")
        if diff > 0:
            rem = diff
            comment_idxs = [idx for idx, ln in enumerate(encoded) if ln.startswith(b";")]
            if comment_idxs:
                per, extra = divmod(rem, len(comment_idxs))
                for k, idx in enumerate(comment_idxs):
                    encoded[idx] = encoded[idx][:-1] + (b" " * (per + (1 if k < extra else 0))) + b"\n"
                rem = 0
            if rem > 0:
                last = encoded[-1][:-1]
                if b";" in last:
                    encoded[-1] = last + (b" " * rem) + b"\n"
                elif rem == 1:
                    encoded[-1] = last + b" \n"
                else:
                    encoded[-1] = last + b";" + (b" " * (rem - 1)) + b"\n"
        final_bytes = b"".join(encoded)
        require(len(final_bytes) == len(orig_bytes), f"Exact-size invariant failed at {start_ln}..{end_ln}")
        raw_lines[start_ln-1:end_ln] = encoded

    def replace_line_keep_count(ln: int, new_str: str) -> None:
        raw_lines[ln-1] = new_str.encode("cp932") + b"\n"

    # 0. Fix stray period typos (0-byte shift)
    require(raw_lines[77-1].strip() == b'csel "Watch.",*sean0000x,"Skip",*sean0000x', "Unexpected L77")
    replace_exact(77, 77, ['csel "Watch ",*sean0000x,"Skip",*sean0000x'])

    # 1. Update intro translator notice (L105..116, exact byte count -> 0 shift)
    require(b"MESSAGE FROM TRANSLATOR:" in raw_lines[105-1], "Unexpected line 105")
    replace_exact(105, 116, [
        ">MESSAGE FROM TRANSLATOR / SAVE-ANYWHERE PATCH: @",
        ">This build includes the Save-Anywhere & Bugfix Patch! \\",
        ">You can now safely save on any dialogue screen, during choices, @",
        ">in towns, on the world map, and on any battle turn. \\",
        ">English save comments (with commas and parentheses) are fully supported. @",
        ">The original 'Save Location' checkpoints still appear throughout the game. \\",
        ";",
        ";",
        ">Here is an example of an original checkpoint line: \\",
        "Ｓａｖｅ　Ｌｏｃａｔｉｏｎ　\\",
        ">Have fun playing the complete Monster Girl Quest trilogy! \\",
        ";",
    ])

    # 2. Story map menus (5 locations, exact byte count -> 0 shift)
    for map_lbl_ln in [7399, 10273, 14949, 19795, 25620]:
        s_ln = map_lbl_ln - 8
        require(raw_lines[s_ln-1].strip() == b"saveoff", f"Expected saveoff at L{s_ln}")
        bg_line = raw_lines[s_ln + 3].decode("cp932").rstrip("\n")
        require(bg_line.startswith('bg "bg\\map'), f"Expected map bg at L{s_ln+4}: {bg_line}")
        replace_exact(s_ln, s_ln + 7, [
            ";",
            "textoff",
            "csp -1",
            "mov %sinkoumode,0:skipoff:autoclick 0",
            bg_line,
            "savepoint",
            "",
            "",
        ])

    # 2b. Fix stray double-quote syntax bug on L17000 + stray period typos (exact byte count -> 0 shift)
    require(raw_lines[17000-1].strip() == b'name "Sara ""', "Unexpected line 17000")
    replace_exact(17000, 17000, ['name "Sara "'])
    require(b"again..,!" in raw_lines[75709-1], "Unexpected L75709")
    replace_exact(75709, 75709, ['>Coming... again...! \\'])
    require(b"deprivation . @" in raw_lines[79708-1], "Unexpected L79708")
    replace_exact(79708, 79708, [">If you won't retreat, then I shall force you into deprivation.  @"])
    require(b"of her . @" in raw_lines[99404-1], "Unexpected L99404")
    replace_exact(99404, 99404, ['>The semen falls back onto her tentacles, covering more of her.  @'])
    require(b"way!. @" in raw_lines[352090-1], "Unexpected L352090")
    replace_exact(352090, 352090, [raw_lines[352090-1].decode("cp932").rstrip("\n").replace("way!. @", "way!  @", 1)])

    # 3. Battle menus (all 7 entries including *cmd_onedarib page 2, exact byte count -> 0 shift)
    battle_entries = [
        (293833, 293837),  # *cmd_main
        (293886, 293890),  # *cmd_hanyo
        (293939, 293944),  # *cmd_onedari
        (293980, 293985),  # *cmd_onedarib (M1!)
        (295820, 295825),  # *cmd_skill
        (295894, 295899),  # *cmd_skill2
        (297832, 297837),  # *cmd_skill_alice
    ]
    for s_ln, e_ln in battle_entries:
        require(raw_lines[s_ln-1].strip() == b"saveoff", f"Expected saveoff at L{s_ln}")
        require(raw_lines[e_ln-1].strip() == b"mov %sinkoumode,0 : skipoff : autoclick 0", f"Expected sinkoumode at L{e_ln}")
        mid_lines = [raw_lines[k-1].decode("cp932").rstrip("\n") for k in range(s_ln+1, e_ln)]
        replace_exact(s_ln, e_ln, ["savepoint"] + mid_lines + ["mov %sinkoumode,0:skipoff:autoclick 0"])

    # 3b. M1: Preserve %onedari_page when returning from Save/Load/Hide in *cmd_onedari2 (L294024..294032, 0 shift)
    require(b"if %cmd1=3 mov %saveorload,0:gosub *saveload:goto *cmd_onedari" in raw_lines[294024-1], "Unexpected L294024")
    replace_exact(294024, 294032, [
        "if %cmd1=3 mov %saveorload,0:gosub *saveload:mov %cmd1,99",
        "if %cmd1=4 mov %saveorload,1:gosub *saveload:mov %cmd1,99",
        "if %cmd1=7 gosub *window_delete2:mov %cmd1,99",
        "if %cmd1=99 && %onedari_page=2 goto *cmd_onedarib",
        "if %cmd1=99 goto *cmd_onedari",
        "if %cmd1=0 goto *cmd_onedari2",
        "if %cmd1<=-2 goto *cmd_onedari2",
        "if %cmd1>=27 && %cmd1<=28 && %onedari_page=1 goto *cmd_onedarib",
        "if %cmd1>=27 && %cmd1<=28 goto *cmd_onedari",
    ])

    # 3c. Set pure ASCII defaultfont "MS Gothic" (L304030, exact byte count -> 0 shift)
    require(b"defaultfont" in raw_lines[304030-1], "Unexpected line 304030")
    replace_exact(304030, 304030, ['\tdefaultfont "MS Gothic"'])

    # 3d. Vertically center text inside dialogue box (window1.bmp 437..593 -> y=460) and
    #     battle box (window2.bmp 436..534 -> y=441, keeping 3rd-line cursor <=532 inside border) with 0-byte shift!
    for ln in (305516, 305530):
        s = raw_lines[ln-1].decode("cp932").rstrip("\n")
        require("50,445,35,4" in s and ",50,445,799,599" in s, f"Unexpected setwindow_01 at L{ln}")
        replace_exact(ln, ln, [s.replace("50,445", "50,460")])
    for ln in (305545, 305595):
        s = raw_lines[ln-1].decode("cp932").rstrip("\n")
        require("50,435,35,3" in s and ",50,435,799,599" in s, f"Unexpected setwindow_02 at L{ln}")
        replace_exact(ln, ln, [s.replace("50,435", "50,441")])

    # 3e. Replace Win32 yesnobox popups in *reset (L306021) and *game_end (L306035) with
    #     Gamescope-native in-game *mgq_confirm overlays (0-byte shift!)
    require(b'yesnobox %sub1,"Return to Title?' in raw_lines[306021-1], "Unexpected L306021")
    replace_exact(306021, 306021, ["\tmov %192,3:gosub *mgq_confirm"])
    require(b'yesnobox %sub1,"Quit Game?' in raw_lines[306035-1], "Unexpected L306035")
    replace_exact(306035, 306035, ["\tmov %192,4:gosub *mgq_confirm"])

    # 4a. M2: Live screenshot capture on direct *saveload entry using unused local flags %190/%191 (0 shift)
    require(b"mov %savetotal,100" in raw_lines[307577-1], "Unexpected line 307577")
    replace_exact(307577, 307581, [
        "\tmov %savetotal,100",
        "\tif %saveorload=0 && %190=0 && %191=0 getscreenshot 120,90",
        "\tmov %191,1:btndef clear:barclear:cspl 0,500:print 1",
        ";",
        '\tlsp 501,":a;system\\system_bg.jpg",0,0:print 1',
    ])
    require(b"if %bwait=202 wait 100 : screen_clear : return" in raw_lines[307622-1], "Unexpected line 307622")
    replace_exact(307622, 307625, [
        "\tif %bwait=202 mov %191,0:wait 100:screen_clear:return",
        "\tif %bwait= -1 mov %191,0:wait 100:screen_clear:return",
        "\tif %bwait=-10 mov %191,0:wait 100:screen_clear:return",
        "\tif %bwait=-11 mov %191,0:wait 100:screen_clear:return",
    ])

    # 4b. Pure ASCII slot numbers in *data_none (L307662..307668, 0 shift)
    require(b"itoa2 $sub1,%savedatanow" in raw_lines[307664-1], "Unexpected line 307664")
    replace_exact(307662, 307668, [
        '\tmov $sub2,""',
        '\tmov $savenum,":s/20,20,0,0,0;#FF0000"',
        "\titoa $sub1,%savedatanow",
        "\tlen %sub1,$sub1",
        '\tif %sub1<=2 mov $sub2,"0"',
        '\tif %sub1==1 add $sub2,"0"',
        '\tadd $savenum,$sub2:add $savenum,$sub1:add $savenum," "',
    ])

    # 4c. Bulletproof *data_make (L307691..307706, 0 shift)
    require(b"split $%sub1" in raw_lines[307700-1], "Unexpected line 307700")
    replace_exact(307691, 307706, [
        '\tmov $sub2,""',
        '\tmov $savenum,":s/20,20,0,0,0;#FF0000"',
        "\titoa $sub1,%savedatanow",
        "\tlen %sub1,$sub1",
        '\tif %sub1<=2 mov $sub2,"0"',
        '\tif %sub1==1 add $sub2,"0"',
        '\tadd $savenum,$sub2:add $savenum,$sub1:add $savenum," "',
        "",
        '\tmov %sub1,%savedatanow+2000:mov $savemonth,"":mov $saveday,"":mov $savehour,"":mov $saveminute,"":mov $savetext,""',
        '\tsplit $%sub1,",",$savemonth,$saveday,$savehour,$saveminute',
        '\tmov $sub2,$savemonth+","+$saveday+","+$savehour+","+$saveminute+","',
        '\tlen %sub2,$sub2:len %sub3,$%sub1:if %sub2<%sub3 mid $savetext,$%sub1,%sub2,88',
        '\tlen %sub1,$savetext:if %sub1=0 mov $savetext,"Saved Game"',
        '\tlen %sub1,$savetext:mov %sub2,%sub1+1:if %sub1/2<%sub2/2 add $savetext," "',
        '\tmov $savetime,":s/20,20,0,0,0;#FF0000"+$savemonth+"/"+$saveday+" "+$savehour+":"+$saveminute',
        '\tlen %sub1,$savetime:mov %sub2,%sub1+1:if %sub1/2<%sub2/2 add $savetime," "',
    ])

    # 5. *save_yesno (L307753..307797, 0 shift) — Gamescope-native in-game Save Confirmation!
    #    - Uses *mgq_confirm (%192=1) rendered inside the 800x600 framebuffer:
    #        [ Save ] -> immediate save with auto-captured English dialogue comment (zero Win32 popups!)
    #        [ Edit Comment ] -> opens optional Win32 Input dialog (with Hook 7 Cancel abort)
    #        [ Cancel ] -> returns without touching slot
    require(b'yesnobox %sub1,"Save Game?' in raw_lines[307753-1], "Unexpected line 307753")
    require(b'mov $sub1,""' in raw_lines[307758-1], "Unexpected line 307758")
    require(b"input $savetextget" in raw_lines[307781-1], "Unexpected line 307781")
    require(b"savegame %savedatanow" in raw_lines[307790-1], "Unexpected line 307790")
    require(b"itoa2 $saveminute" in raw_lines[307796-1], "Unexpected line 307796")
    save_yesno_lines = [
        "\tmov %192,1:gosub *mgq_confirm",
        "\tif %sub1==0 return",
        "",
        "\tmid $savetextget,$savetextget,0,88",
        "",
    ] + [";"] * (307780 - 307758) + [
        '\tlen %sub10,$savetextget:if %sub10=0 mov $savetextget,"Save"',
        '\tif %sub1==2 input $savetextget,"Enter save comment:",$savetextget,88,0,300,85,200,20',
        "\tif %sub1==2 getret %sub10:if %sub10<>0 return",
        "\tsavegame %savedatanow",
        "\tgetret %sub1",
        "\tif %sub1<>0 return",
        '\tmov $savescreen,"save\\save"',
        "\titoa $sub1,%savedatanow",
        "\tadd $savescreen,$sub1",
        '\tadd $savescreen,".bmp"',
        "\tsavescreenshot2 $savescreen",
        "\tsavetime %savedatanow,%savemonth,%saveday,%savehour,%saveminute",
        "",
        '\titoa $savemonth,%savemonth:len %sub1,$savemonth:if %sub1==1 mov $sub1,"0":add $sub1,$savemonth:mov $savemonth,$sub1',
        '\titoa $saveday,%saveday:len %sub1,$saveday:if %sub1==1 mov $sub1,"0":add $sub1,$saveday:mov $saveday,$sub1',
        '\titoa $savehour,%savehour:len %sub1,$savehour:if %sub1==1 mov $sub1,"0":add $sub1,$savehour:mov $savehour,$sub1',
        '\titoa $saveminute,%saveminute:len %sub1,$saveminute:if %sub1==1 mov $sub1,"0":add $sub1,$saveminute:mov $saveminute,$sub1',
        "",
    ]
    replace_exact(307753, 307797, save_yesno_lines)

    # 5b. *load_yesno (L307822, 0 shift) — Gamescope-native in-game Load Confirmation!
    require(b'yesnobox %sub1,"Load Game?' in raw_lines[307822-1], "Unexpected line 307822")
    replace_exact(307822, 307822, ["\tmov %192,2:gosub *mgq_confirm"])

    # 6. M2: Live screenshot capture on *menu entry using %190 (L308110..308117 & L308249..308252, 0 shift)
    require(raw_lines[308110-1].strip() == b"saveoff", "Unexpected line 308110")
    replace_exact(308110, 308117, [
        "if %190=0 getscreenshot 120,90:mov %190,1",
        "dwavestop 5",
        "vsp 700,0",
        "screen_clear",
        "screen_vanish",
        'lsp 502,":a;system\\system_bg.jpg",0,0',
        'lsp 142,":c;system\\system_barx_u.jpg",0,0',
        'lsp 143,":c;system\\system_barx_d.jpg",0,560',
    ])
    require(b"if %bwait=111 csp 502" in raw_lines[308249-1], "Unexpected line 308249")
    replace_exact(308249, 308252, [
        "if %bwait=111 mov %190,0:csp 502:screen_clear:screen_appear:print 1:hseanwave:return",
        "if %bwait= -1 mov %190,0:csp 502:screen_clear:screen_appear:print 1:hseanwave:return",
        "if %bwait=-10 mov %190,0:csp 502:screen_clear:screen_appear:print 1:hseanwave:return",
        "if %bwait=-11 mov %190,0:csp 502:screen_clear:screen_appear:print 1:hseanwave:return",
    ])

    # 7. Translate remaining 7 Monsterpedia names + fix 2 stray quote bugs (exact byte count -> 0 shift)
    for ln in [311432, 311433, 311434, 311435]:
        s = raw_lines[ln-1].decode("cp932").rstrip("\n")
        require('"アリス"' in s, f"Expected アリス at L{ln}")
        replace_exact(ln, ln, [s.replace('"アリス"', '"Alice"', 1)])
    for ln in [312923, 313031]:
        require(b'"\x83_\x81[\x83N\x83G\x83\x8b\x83t"' in raw_lines[ln-1], f"Expected ダークエルフ at L{ln}")
        replace_exact(ln, ln, ['mov $name,"Dark Elf"'])
    require(b'Black and White Concerto ""' in raw_lines[325507-1], "Unexpected L325507")
    replace_exact(325507, 325507, ['mov $zukan_skill6,"Black and White Concerto "'])
    require(b'Sonata ""' in raw_lines[325509-1], "Unexpected L325509")
    replace_exact(325509, 325509, ['mov $zukan_skill7,"Dissolving Sonata "'])
    require("アリスフィーズ".encode("cp932") in raw_lines[338638-1], "Expected アリスフィーズ at L338638")
    replace_exact(338638, 338638, ['mov $name,"Alipheese"'])

    # 8. Translate all remaining 48 Japanese lines in Mod Library (*monster_labo, >= L371051, where %saveloadoff=1)
    #    & fix the missing `mov $sel1,"` bug on L372755. Exact line count preserved.
    mod_translations = {
        371051: 'if %ransu=1 mov $sel1,"Hyah! "',
        371052: 'if %ransu=2 mov $sel1,"Yah! "',
        371053: 'if %ransu=3 mov $sel1,"Haaah! "',
        371059: 'name "":eng $ori_name+" attacked himself!"',
        371060: '$sel6',
        371074: 'if %ransu=1 mov $sel1,"I\'ll become a true Hero! "',
        371075: 'if %ransu=2 mov $sel1,"Squish squish, I\'m a good slime! "',
        371076: 'if %ransu=3 mov $sel1,"Ehehe, I\'m so full... "',
        371077: 'if %ransu=4 mov $sel1,"Whoa, a field of flowers... "',
        371078: 'if %ransu=5 mov $sel1,"Where am I...!? "',
        371079: 'if %ransu=6 mov $sel1,"My mom was an angel, you know. "',
        371085: 'name "":eng $ori_name+" is babbling incoherently...!"',
        371086: '$sel6\\',
        371415: 'if %sub1=1 && %status=1 eng $ori_name+" is lost in ecstasy...":mov $sel1,$sel6',
        371416: 'if %sub1=2 && %status=2 eng $ori_name+"\'s body is paralyzed...":mov $sel1,$sel6',
        371417: 'if %sub1=4 && %status=4 eng $ori_name+" cannot disobey orders...":mov $sel1,$sel6',
        371418: 'if %sub1=5 && %status=5 eng $ori_name+" is seduced...":mov $sel1,$sel6',
        371419: 'if %sub1=7 && %status=7 eng $ori_name+" is confused...":mov $sel1,$sel6',
        371427: 'if %sub1=1 && %status=0 mov %status,1:eng $ori_name+" fell into ecstasy!":mov $sel1,$sel6:mov $sel2,"Fwaaaah... ":gosub *status_print',
        371428: 'if %sub1=2 && %status=0 mov %status,2:eng $ori_name+"\'s body became paralyzed!":mov $sel1,$sel6:mov $sel2,"Uuuugh... ":gosub *status_print',
        371429: 'if %sub1=4 && %status=0 mov %status,4:eng $ori_name+" can no longer disobey!":mov $sel1,$sel6:mov $sel2,"Agh, uuuugh... ":gosub *status_print',
        371430: 'if %sub1=5 && %status=0 mov %status,5:eng $ori_name+" was seduced!":mov $sel1,$sel6:mov $sel2,"Fwaaaah... ":gosub *status_print',
        371431: 'if %sub1=7 && %status=0 mov %status,7:eng $ori_name+" became confused!":mov $sel1,$sel6:mov $sel2,".........!? ":gosub *status_print',
        371929: 'gosub *kousan_syori:eng $ori_name+" gave in to temptation and stopped resisting."',
        371930: '$sel6\\',
        372522: '>There is an error in the bind skill configuration. \\',
        372676: 'if %ikigoe<>4 mov $sel1,"brought to climax by "',
        372677: 'if %ikigoe=4 mov $sel1,"forced to submit to "',
        372678: 'eng $ori_name+" was "+$sel1+$name+"..."',
        372679: '$sel6/',
        372705: 'mov $sel1,"Auuuugh... "',
        372709: '>All strength leaves my body, and I can no longer stand. @',
        372710: '>It seems all of my power was drained away by her tail. \\',
        372728: 'eng $ori_name+" has submitted to "+$name+"..."',
        372729: '$sel6/',
        372755: 'mov $sel1,"Agh, uuuugh... "',
        372759: '>The self-inflicted wound is too deep; I can no longer stay standing. @',
        372760: '>Collapsing to the ground, I lose the will to fight... \\',
        372773: 'eng $ori_name+" has submitted to "+$name+"..."',
        372774: '$sel6/',
        372802: 'if %ikigoe<>4 mov $sel1,"brought to climax by "',
        372803: 'if %ikigoe=4 mov $sel1,"forced to submit to "',
        372804: 'eng $ori_name+" was "+$sel1+$name+"..."',
        372805: '$sel6/',
        373913: '\titoa $sel1,%damage:eng "Luka takes "+$sel1+" damage!"',
        373914: '\t$sel6/',
        373941: '\titoa $sel1,%damage:eng "Luka recovers "+$sel1+" HP!"',
        373942: '\t$sel6/',
    }
    for ln, txt in mod_translations.items():
        replace_line_keep_count(ln, txt)

    require(len(raw_lines) == orig_line_count, f"Line count changed before append: {len(raw_lines)} != {orig_line_count}")

    # H1 STRICT LEGACY COMPATIBILITY INVARIANT (lines 1..371050):
    orig_off = 0
    new_off = 0
    shifted_gosubs = []
    for idx in range(371050):
        ol = orig_raw_lines[idx]
        nl = raw_lines[idx]
        lno = idx + 1
        if orig_off != new_off and b"gosub" in ol.lower():
            if not (294024 <= lno <= 294026 or 307575 <= lno <= 307811 or 308108 <= lno <= 308255):
                shifted_gosubs.append((lno, orig_off, new_off))
        orig_off += len(ol)
        new_off += len(nl)
    require(orig_off == new_off, f"Playable script (L1..371050) byte size shifted: {new_off} vs {orig_off}")
    require(len(shifted_gosubs) == 0, f"Shifted gosub call sites detected: {shifted_gosubs[:10]}")

    # 9. Append Gamescope-native in-game confirmation overlay (*mgq_confirm) AFTER L376820!
    #    Appending at EOF causes ZERO byte-offset or line-number shifts anywhere in L1..376820!
    #    Uses sprites 20..29 (drawn strictly above *title_menu 102..107, *menu 101..143, *saveload 201..501).
    #    Input:  %192 = 1 (Save), 2 (Load), 3 (Return to Title), 4 (Quit Game)
    #    Output: %sub1 = 0 (Cancel), 1 (Confirm/Save/Load/Yes), 2 (Edit Comment [Save only])
    confirm_sub = [
        "",
        "*mgq_confirm",
        "\tbtndef clear",
        '\tlsp 29,":a;system\\window9.bmp",80,130',
        '\tmov $sub2,"":itoa $sub1,%savedatanow:len %sub1,$sub1:if %sub1<=2 mov $sub2,"0"',
        '\tif %sub1==1 add $sub2,"0"',
        "\tadd $sub2,$sub1",
        '\tif %192=1 mov $sub1,"Save? (Slot "+$sub2+")"',
        '\tif %192=2 mov $sub1,"Load? (Slot "+$sub2+")"',
        '\tif %192=3 mov $sub1,"Return: Title?"',
        '\tif %192=4 mov $sub1,"Close Game? "',
        '\tlsp 20,":s/24,24,1;#FFFFFF"+$sub1,172,158',
        '\tif %192=1 exbtn_d "P21,0P23,0P25,0"',
        '\tif %192>=2 exbtn_d "P21,0P25,0"',
        '\tif %192=1 lsp 21,":s/24,24,1;#FFFFFF#FF4444Save  ",172,218',
        '\tif %192=2 lsp 21,":s/24,24,1;#FFFFFF#FF4444Load  ",172,218',
        '\tif %192>=3 lsp 21,":s/24,24,1;#FFFFFF#FF4444Yes ",172,218',
        '\tlsp 22,":a/2,0,3;system\\select_window2.jpg",150,205:exbtn 22,901,"P21,1"',
        '\tif %192=1 lsp 23,":s/24,24,1;#FFFFFF#FF4444Set Comment ",172,278',
        '\tif %192=1 lsp 24,":a/2,0,3;system\\select_window2.jpg",150,265:exbtn 24,902,"P23,1"',
        '\tif %192=1 lsp 25,":s/24,24,1;#FFFFFF#FF4444Cancel",172,338',
        '\tif %192=1 lsp 26,":a/2,0,3;system\\select_window2.jpg",150,325:exbtn 26,903,"P25,1"',
        '\tif %192=2 lsp 25,":s/24,24,1;#FFFFFF#FF4444Cancel",172,278',
        '\tif %192>=3 lsp 25,":s/24,24,1;#FFFFFF#FF4444No  ",172,278',
        '\tif %192>=2 lsp 26,":a/2,0,3;system\\select_window2.jpg",150,265:exbtn 26,903,"P25,1"',
        "\tprint 1",
        "*mgq_confirm_wait",
        "\tbtnwait %sub2",
        "\tif %sub2=0 || %sub2=-2 || %sub2=-3 || %sub2=-12 || %sub2=-13 goto *mgq_confirm_wait",
        "\tbtndef clear:cspl 20,29:print 1",
        "\tmov %sub1,0",
        "\tif %sub2=901 mov %sub1,1",
        "\tif %sub2=902 mov %sub1,2",
        "\treturn",
    ]
    raw_lines.extend(s.encode("cp932") + b"\n" for s in confirm_sub)

    # Verify ZERO remaining Japanese hiragana/katakana/kanji in executable code across ALL 376,820 lines!
    jp_re = re.compile(r"[\u3040-\u309f\u30a0-\u30ff\u4e00-\u9fff]")
    leftover = []
    for idx, b in enumerate(raw_lines, 1):
        s = b.decode("cp932", "replace")
        if s.lstrip().startswith(";"):
            continue
        in_q = False
        chars = []
        for ch in s:
            if ch == '"':
                in_q = not in_q
            if ch == ";" and not in_q:
                break
            chars.append(ch)
        code = "".join(chars)
        if jp_re.search(code) and "NSFont.dll/gaiji" not in code:
            leftover.append((idx, code.strip()))
    require(len(leftover) == 0, f"Remaining Japanese code lines: {leftover[:10]}")

    new_dec = b"".join(raw_lines)
    new_enc = bytes(b ^ 0x84 for b in new_dec)
    open(out_nsc, "wb").write(new_enc)
    print(f"[NSC] Patched {out_nsc} ({len(new_enc)}B; {len(raw_lines)} lines; L1..371050 cumulative 0-shift verified [excl. documented Request/menu blocks]; 0 JP lines remaining!)")



def patch_envdata(game_dir: str) -> None:
    p = os.path.join(game_dir, "envdata")
    if not os.path.exists(p):
        return
    b = bytearray(open(p, "rb").read())
    jp = "ＭＳ ゴシック".encode("cp932") + b"\x00"
    en = b"MS Gothic\x00\x00\x00\x00\x00"
    if len(b) >= 0x1E and b[0x10:0x1E] == jp:
        b[0x10:0x1E] = en
        open(p, "wb").write(b)
        print("[ENV] Updated envdata font from Shift-JIS to pure ASCII 'MS Gothic'")


def restore_backups(game_dir: str) -> None:
    for rel in ("mon_que.exe", "nscript.dat", os.path.join("system", "saveload_dummy.jpg")):
        dst = os.path.join(game_dir, rel)
        bak = dst + ".pre-savefix"
        if os.path.exists(bak):
            shutil.copy2(bak, dst)
            print(f"[RESTORE] Restored {rel} from backup")
    pad_dll = os.path.join(game_dir, "mgq_pad.dll")
    if os.path.exists(pad_dll):
        os.remove(pad_dll)
        print("[RESTORE] Removed mgq_pad.dll")


def main() -> None:
    ap = argparse.ArgumentParser(description="Apply MGQ Complete Trilogy Save-Anywhere + Bugfix + Controller Patch (v5.1)")
    ap.add_argument("game_dir", help="Path to the MGQ Part 3 folder containing mon_que.exe and nscript.dat")
    ap.add_argument("--restore", action="store_true", help="Restore pre-patch backups and remove mgq_pad.dll")
    ap.add_argument("--no-controller", action="store_true", help="Skip installing mgq_pad.dll")
    ap.add_argument("--no-dummy-art", action="store_true", help="Skip replacing system/saveload_dummy.jpg")
    args = ap.parse_args()

    game_dir = os.path.abspath(args.game_dir)
    require(os.path.isdir(game_dir), f"Game directory not found: {game_dir}")

    if args.restore:
        restore_backups(game_dir)
        return

    repo_root = os.path.dirname(os.path.abspath(__file__))
    exe_path = os.path.join(game_dir, "mon_que.exe")
    nsc_path = os.path.join(game_dir, "nscript.dat")
    exe_bak = exe_path + ".pre-savefix"
    nsc_bak = nsc_path + ".pre-savefix"

    # Idempotent: use .pre-savefix backup as clean RogueTranslations v1.1 source if it exists
    if not os.path.exists(exe_bak):
        require(os.path.exists(exe_path), f"Missing {exe_path}")
        shutil.copy2(exe_path, exe_bak)
    if not os.path.exists(nsc_bak):
        require(os.path.exists(nsc_path), f"Missing {nsc_path}")
        shutil.copy2(nsc_path, nsc_bak)

    town_offsets = compute_town_map_offsets(nsc_bak)
    patch_exe(exe_bak, exe_path, town_offsets)
    patch_nscript(nsc_bak, nsc_path)
    patch_envdata(game_dir)

    if not args.no_controller:
        src_dll = os.path.join(repo_root, "dist", "mgq_pad.dll")
        require(os.path.exists(src_dll), f"Missing {src_dll} (run `make` first)")
        shutil.copy2(src_dll, os.path.join(game_dir, "mgq_pad.dll"))
        print(f"[PAD] Installed mgq_pad.dll (SHA-256: {sha256_file(src_dll)})")

    if not args.no_dummy_art:
        src_art = os.path.join(repo_root, "assets", "system", "saveload_dummy.jpg")
        dst_art = os.path.join(game_dir, "system", "saveload_dummy.jpg")
        if os.path.exists(src_art) and os.path.isdir(os.path.dirname(dst_art)):
            art_bak = dst_art + ".pre-savefix"
            if os.path.exists(dst_art) and not os.path.exists(art_bak):
                shutil.copy2(dst_art, art_bak)
            shutil.copy2(src_art, dst_art)
            print(f"[ART] Installed English 'No Data' system/saveload_dummy.jpg")

    print("\nDone! Your save/ directory was not modified.")


if __name__ == "__main__":
    main()

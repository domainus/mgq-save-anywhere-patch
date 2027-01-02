#!/usr/bin/env python3
"""
Monster Girl Quest! Complete Trilogy (RogueTranslations v1.1, Jan 2, 2014)
Save-Anywhere, Bugfix, Controller & Options Patcher (v6.4)

Engine patches (mon_que.exe — .patch section extended 0x378 -> 0xC00 inside VirtualSize 0x1000):
  1. Hook 1 (0x45FFE1 -> 0x781380): Calls native savepoint() (0x442E80) on '>' English
     dialogue pages after clearing pending newpage_flag, matching Japanese text behavior.
  2. Hook 2 (0x42E70B -> 0x781400): Clamps negative mid() lengths to 0 and strips any
     dangling trailing CP932 lead byte before NUL termination.
  3. Hook 3 (0x4608B0 -> 0x781480): Binary-searches a sorted 89-entry table of exact script
     byte offsets for all story map, town (*city*_main), and world-map (*map*_2) entries and calls
     savepoint() on entry with ZERO byte-offset shift in nscript.dat (100% legacy save compat).
  4. Hook 4 (0x4355D7 -> 0x781500): Calls savepoint() at the start of every `csel` command
     (with script cursor pointing at `csel` via [0x62F54C]) covering all 117 choice menus.
  5. Hook 5 (0x442C96 -> 0x781580, 0x42543C -> 0x781600, helper 0x781640): Atomic temp-file
     writes (<dst>.tmp -> fwrite -> check count & fclose == 0 -> MoveFileExA replace, or
     DeleteFileA on error) for BOTH saveN.dat and gloval.sav so failed writes never corrupt
     existing saves.
  6. Localization & Font fixes:
     - Translates CP932 "文字列入力" -> "Comment" (.rdata), UTF-16LE "文字列入力" -> "Input"
       and "決定" -> "OK" (.rsrc DLGTEMPLATE), plus all 3 input validation error messages
       (0x482DDC, 0x482E04, 0x482E28).
     - Replaces CP932 "ＭＳ ゴシック" with pure ASCII "MS Gothic" (4 offsets) to eliminate
       proportional font fallback / broken kerning on non-JP Wine/Proton/SteamOS locales.

Script patches (nscript.dat — exact 376,820 lines; 0-byte shift across lines 1..371050):
  1. Updates intro translator notice (L105..116).
  2. Adds explicit `savepoint` checkpoints at all 5 story map menus and all 7 battle menus
     (including *cmd_onedarib page 2), and preserves %onedari_page when returning from Save/Load.
  3. Sets pure ASCII `defaultfont "MS Gothic"` (L304030).
  4. Uses dedicated unused local flags (%190 in_menu, %191 in_saveload) for live screenshot
     capture so thumbnails never collide with Request menu sprites 501..508 or submenu returns.
  5. Pure ASCII zero-padded slot numbers (001..100) and timestamps (MM/DD HH:MM), dynamic
     header-length comment parsing (preserves unlimited commas, empty fields & legacy saves),
     non-empty fallback, and even-byte padding before `strsp` / `:s/`.
  6. *save_yesno removes Japanese ruby-stripper (preserves '(' / ')'), adds "Save" empty
     fallback before `input`, allows 1-byte ASCII input, and checks `getret` after `savegame`
     before updating saveN.bmp, global comment metadata, or %savenew.
  7. Fixes 3 stray double-quote syntax bugs (L17000, L325507, L325509), translates 7 remaining
     Monsterpedia names (L311432..338638) and 48 Mod Library lines (L371051..373942) including
     the missing `mov $sel1,"` bug on L372755 (0 Japanese executable lines remaining).
"""
import argparse
import hashlib
import os
import re
import shutil
import struct
import sys

EXPECTED_EXE_SHA256 = "ea5fef0c7c31bc77c879ad3798a64d618dfcad324d8c7d1a38a00022e041c397"
EXPECTED_NSC_SHA256 = "db7f0bcf782a66ee85e53b57ca5cb1d4c291b2b12e2cf75eba940464f0ffb806"
EXPECTED_EXE_SIZE = 1098104
EXPECTED_NSC_SIZE = 11255467


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise RuntimeError(msg)


def compute_town_map_offsets(src_nsc: str) -> list[tuple[int, int]]:
    """Compute sorted [(offset, mode), ...] for all 5 story maps + 84 *city*_main / *map*_2 menus.
    mode: 1 = Town (*city*_main), 3 = World Map (*map*_2 and Part-1 story maps)."""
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
    city_map_labels: dict[tuple[str, int], int] = {}
    for ml in (7399, 10273, 14949, 19795, 25620):
        lbl = raw_lines[ml - 1].decode("cp932", "replace").strip().split()[0].split(";")[0]
        require(lbl.startswith("*"), f"Expected story map label at L{ml}, got {lbl!r}")
        city_map_labels[(lbl, ml)] = 3
    for i in range(343191, len(raw_lines) + 1):
        s = raw_lines[i - 1].decode("cp932", "replace").strip()
        if s.startswith("*"):
            cur = (s.split()[0].split(";")[0], i)
        if "gosub *menu" in s.lower() or "gosub *saveload" in s.lower():
            city_map_labels[cur] = 3 if cur[0].lower().startswith("*map") else 1
    require(len(city_map_labels) == 89, f"Expected 89 story/city/map labels, got {len(city_map_labels)}")

    entries = []
    for (lbl, lno), mode in sorted(city_map_labels.items(), key=lambda x: x[0][1]):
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
        entries.append((found, mode))
    offs = [e[0] for e in entries]
    require(offs == sorted(set(offs)), "Town/map offsets not strictly sorted & unique")
    return entries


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


def patch_exe(src_exe: str, out_exe: str, town_map_entries: list[tuple[int, int]]) -> None:
    exe = bytearray(open(src_exe, "rb").read())
    require(len(exe) == EXPECTED_EXE_SIZE, f"Unexpected mon_que.exe size: {len(exe)} != {EXPECTED_EXE_SIZE}")
    exe_sha = hashlib.sha256(exe).hexdigest()
    require(exe_sha == EXPECTED_EXE_SHA256, f"Unexpected mon_que.exe SHA256: {exe_sha} != {EXPECTED_EXE_SHA256}")

    # Verify PE & .patch section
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
    require(patch_hdr is not None, ".patch section not found (ensure word-wrap mon_que.exe is used)")
    vsize, vaddr, rsize, raddr = struct.unpack_from("<IIII", exe, patch_hdr + 8)
    require((vsize, vaddr, rsize, raddr) == (0x1000, 0x381000, 0x378, 0x10BE00),
            f"Unexpected .patch geometry: {(hex(vsize), hex(vaddr), hex(rsize), hex(raddr))}")
    require(len(exe) == raddr + rsize, "Unexpected trailing bytes after .patch")

    # Extend .patch SizeOfRawData from 0x378 -> 0xC00 (exact multiple of FileAlignment 0x200, inside VirtualSize 0x1000)
    NEW_RSIZE = 0xC00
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

    # --------------------------------------------------------------------------
    # Data region in .patch:
    #   0x7817B0: "mgq_pad.dll\0"
    #   0x7817C0: "mgq_pad_init\0"
    #   0x7817D0: "kernel32.dll\0"
    #   0x7817E0: "MoveFileExA\0"
    #   0x7817F0: dword cache for MoveFileExA function pointer
    #   0x781800: sorted 84-entry uint32 table of town/map first-command offsets (336 bytes)
    # --------------------------------------------------------------------------
    PAD_DLL_VA = PATCH_VA + 0x7B0
    PAD_INIT_VA = PATCH_VA + 0x7C0
    K32_STR_VA = PATCH_VA + 0x7D0
    MFE_STR_VA = PATCH_VA + 0x7E0
    MFE_PTR_VA = PATCH_VA + 0x7F0
    TOWN_TBL_VA = PATCH_VA + 0x800
    SET_CTX_VA = PATCH_VA + 0x968
    TOWN_MODE_VA = PATCH_VA + 0x980
    town_map_offsets = [e[0] for e in town_map_entries]
    town_map_modes = bytes(e[1] for e in town_map_entries)
    place(0x7B0, b"mgq_pad.dll\x00", 16, "pad_dll_str")
    place(0x7C0, b"mgq_pad_init\x00", 16, "pad_init_str")
    place(0x7D0, b"kernel32.dll\x00", 16, "k32_str")
    place(0x7E0, b"MoveFileExA\x00", 16, "mfe_str")
    place(0x7F0, b"\x00\x00\x00\x00", 4, "mfe_ptr")
    tbl_bytes = b"".join(struct.pack("<I", off) for off in town_map_offsets)
    place(0x800, tbl_bytes, 0x168, "town_map_table")
    place(0x980, town_map_modes, 0x80, "town_map_modes")

    # Tiny helper at 0x781968: void __fastcall set_save_ctx(ecx = mode)
    # Writes %193 = ecx (0=dialogue, 1=town, 2=choice, 3=world map) into NScripter's %int table [0x55F848]
    def build_set_ctx(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        emit(b"\x50")                                               # push eax
        emit(b"\xA1" + struct.pack("<I", 0x55F848))                 # mov eax, [0x55f848]
        emit(b"\x85\xC0")                                           # test eax, eax
        jcc8(0x74, "ret_done")                                      # jz ret_done
        emit(b"\x89\x88" + struct.pack("<I", 193 * 4))              # mov [eax + 0x304], ecx
        label("ret_done")
        emit(b"\x58")                                               # pop eax
        emit(b"\xC3")                                               # ret
    set_ctx = assemble(SET_CTX_VA, build_set_ctx)
    place(0x968, set_ctx, 0x18, "set_ctx_helper")
    TOWN_COUNT = len(town_map_offsets)
    TOWN_MIN = town_map_offsets[0]
    TOWN_MAX = town_map_offsets[-1]

    # --------------------------------------------------------------------------
    # Hook 1 (0x45FFE1 -> 0x781380): savepoint on '>' English dialogue lines
    # --------------------------------------------------------------------------
    TRAMP1_VA = PATCH_VA + 0x380
    def build_tramp1(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        emit(b"\x83\x3D" + struct.pack("<I", 0x677184) + b"\x00")  # cmp dword [0x677184], 0
        jcc32(0x84, 0x460062)                                       # je 0x460062
        emit(b"\x60")                                               # pushad
        emit(b"\x33\xF6")                                           # xor esi, esi
        emit(b"\x39\x35" + struct.pack("<I", 0x633DF0))             # cmp [0x633df0], esi
        jcc8(0x74, "check_cursor")
        emit(b"\x68" + struct.pack("<I", 0x678BF8))                 # push 0x678bf8
        emit(b"\x89\x35" + struct.pack("<I", 0x633DF0))             # mov [0x633df0], esi
        emit(b"\x89\x35" + struct.pack("<I", 0x62C17C))             # mov [0x62c17c], esi
        emit(b"\x89\x35" + struct.pack("<I", 0x62C39C))             # mov [0x62c39c], esi
        call32(0x403210)                                            # ret 4
        emit(b"\xFF\x35" + struct.pack("<I", 0x50CE6C))             # push dword [0x50ce6c]
        call32(0x443F30)                                            # ret 4
        label("check_cursor")
        emit(b"\x80\x3D" + struct.pack("<I", 0x6772A7) + b"\x00")   # cmp byte [0x6772a7], 0
        jcc8(0x75, "done")
        emit(b"\x39\x35" + struct.pack("<I", 0x62C17C))             # cmp [0x62c17c], esi
        jcc8(0x75, "done")
        emit(b"\x39\x35" + struct.pack("<I", 0x62C39C))             # cmp [0x62c39c], esi
        jcc8(0x75, "done")
        emit(b"\x39\x35" + struct.pack("<I", 0x677188))             # cmp [0x677188], esi (autosaveoff)
        jcc8(0x75, "do_savepoint")
        emit(b"\x39\x35" + struct.pack("<I", 0x5D517C))             # cmp [0x5d517c], esi (saveon_flag)
        jcc8(0x74, "done")
        label("do_savepoint")
        emit(b"\x33\xC9")                                           # xor ecx, ecx (0=dialogue)
        call32(SET_CTX_VA)
        call32(0x442E80)                                            # savepoint()
        label("done")
        emit(b"\x61")                                               # popad
        jmp32(0x45FFEA)

    tramp1 = assemble(TRAMP1_VA, build_tramp1)
    place(0x380, tramp1, 0x80, "tramp1")
    patch_code(0x45FFE1, bytes.fromhex("833d84716700007478"),
               b"\xE9" + struct.pack("<i", TRAMP1_VA - (0x45FFE1 + 5)) + b"\x90\x90\x90\x90", "hook1")

    # --------------------------------------------------------------------------
    # Hook 2 (0x42E70B -> 0x781400): Clamp negative mid() length + CP932 lead-byte trim
    # --------------------------------------------------------------------------
    TRAMP2_VA = PATCH_VA + 0x400
    def build_tramp2(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        # Clamp negative eax to 0 so [edi+eax] never writes before buffer
        emit(b"\x85\xC0")               # test eax, eax
        jcc8(0x79, "nonneg")            # jns nonneg
        emit(b"\x33\xC0")               # xor eax, eax
        label("nonneg")
        emit(b"\xC6\x04\x07\x00")       # mov byte [edi+eax], 0
        emit(b"\x50\x51\x52")           # push eax; push ecx; push edx
        emit(b"\x33\xC9")               # xor ecx, ecx
        label("loop")
        emit(b"\x8A\x14\x0F")           # mov dl, byte [edi+ecx]
        emit(b"\x84\xD2")               # test dl, dl
        jcc8(0x74, "end")
        emit(b"\x80\xFA\x81")           # cmp dl, 0x81
        jcc8(0x72, "single")
        emit(b"\x80\xFA\x9F")           # cmp dl, 0x9F
        jcc8(0x76, "lead")
        emit(b"\x80\xFA\xE0")           # cmp dl, 0xE0
        jcc8(0x72, "single")
        emit(b"\x80\xFA\xFC")           # cmp dl, 0xFC
        jcc8(0x77, "single")
        label("lead")
        emit(b"\x80\x7C\x0F\x01\x00")   # cmp byte [edi+ecx+1], 0
        jcc8(0x75, "pair")
        emit(b"\xC6\x04\x0F\x00")       # mov byte [edi+ecx], 0
        jmp8("end")
        label("pair")
        emit(b"\x83\xC1\x02")           # add ecx, 2
        jmp8("loop")
        label("single")
        emit(b"\x41")                   # inc ecx
        jmp8("loop")
        label("end")
        emit(b"\x5A\x59\x58")           # pop edx; pop ecx; pop eax
        jmp32(0x42E713)

    tramp2 = assemble(TRAMP2_VA, build_tramp2)
    place(0x400, tramp2, 0x80, "tramp2")
    patch_code(0x42E70B, bytes.fromhex("c684047c63000000"),
               b"\xE9" + struct.pack("<i", TRAMP2_VA - (0x42E70B + 5)) + b"\x90\x90\x90", "hook2")

    # --------------------------------------------------------------------------
    # Hook 3 (0x4608B0 -> 0x781480): H1 zero-shift town & world-map savepoint table
    # Original at 0x4608B0 (6 bytes): 8b 0d a0 e3 55 00  mov ecx, [0x55e3a0]
    # --------------------------------------------------------------------------
    TRAMP3_VA = PATCH_VA + 0x480
    def build_tramp3(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        emit(b"\x8B\x0D" + struct.pack("<I", 0x55E3A0))             # mov ecx, [0x55e3a0]
        # Fast-path range check (skips 99.9% of commands in 2 cycles)
        emit(b"\x81\xF9" + struct.pack("<I", TOWN_MIN))             # cmp ecx, TOWN_MIN
        jcc8(0x72, "done")                                          # jb done
        emit(b"\x81\xF9" + struct.pack("<I", TOWN_MAX))             # cmp ecx, TOWN_MAX
        jcc8(0x77, "done")                                          # ja done
        # Binary search sorted uint32 table at TOWN_TBL_VA (0..TOWN_COUNT-1)
        emit(b"\x50\x52\x53\x56")                                   # push eax; push edx; push ebx; push esi
        emit(b"\x33\xC0")                                           # xor eax, eax (lo = 0)
        emit(b"\xBA" + struct.pack("<I", TOWN_COUNT - 1))           # mov edx, hi
        emit(b"\xBE" + struct.pack("<I", TOWN_TBL_VA))              # mov esi, TOWN_TBL_VA
        label("bsearch")
        emit(b"\x3B\xC2")                                           # cmp eax, edx
        jcc8(0x7F, "not_found")                                     # jg not_found
        emit(b"\x8D\x1C\x10")                                       # lea ebx, [eax+edx]
        emit(b"\xD1\xEB")                                           # shr ebx, 1 (mid)
        emit(b"\x3B\x0C\x9E")                                       # cmp ecx, [esi+ebx*4]
        jcc8(0x74, "found")                                         # je found
        jcc8(0x72, "go_left")                                       # jb go_left
        emit(b"\x8D\x43\x01")                                       # lea eax, [ebx+1]
        jmp8("bsearch")
        label("go_left")
        emit(b"\x8D\x53\xFF")                                       # lea edx, [ebx-1]
        jmp8("bsearch")
        label("found")
        emit(b"\x60")                                               # pushad
        emit(b"\x0F\xB6\x8B" + struct.pack("<I", TOWN_MODE_VA))     # movzx ecx, byte [TOWN_MODE_VA + ebx]
        call32(SET_CTX_VA)                                          # %193 = 1 (town) or 3 (world map)
        call32(0x442E80)                                            # savepoint()
        emit(b"\x61")                                               # popad
        label("not_found")
        emit(b"\x5E\x5B\x5A\x58")                                   # pop esi; pop ebx; pop edx; pop eax
        label("done")
        jmp32(0x4608B6)

    tramp3 = assemble(TRAMP3_VA, build_tramp3)
    place(0x480, tramp3, 0x80, "tramp3")
    patch_code(0x4608B0, bytes.fromhex("8b0da0e35500"),
               b"\xE9" + struct.pack("<i", TRAMP3_VA - (0x4608B0 + 5)) + b"\x90", "hook3")

    # --------------------------------------------------------------------------
    # Hook 4 (0x4355D7 -> 0x781500): H2 `csel` choice-menu savepoint hook
    # Original at 0x4355D7 (6 bytes): 0f 85 e7 00 00 00  jne 0x4356c4
    # Runs once on `csel` command match (NOT inside the choice loop at 0x4355DF).
    # --------------------------------------------------------------------------
    TRAMP4_VA = PATCH_VA + 0x500
    def build_tramp4(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        jcc32(0x85, 0x4356C4)                                       # jne 0x4356c4
        emit(b"\x60")                                               # pushad
        emit(b"\x8B\x35" + struct.pack("<I", 0x55E3A0))             # mov esi, [0x55e3a0]
        emit(b"\xA1" + struct.pack("<I", 0x62F54C))                 # mov eax, [0x62f54c] (start of csel)
        emit(b"\xA3" + struct.pack("<I", 0x55E3A0))                 # mov [0x55e3a0], eax
        emit(b"\xB9\x02\x00\x00\x00")                               # mov ecx, 2 (choice)
        call32(SET_CTX_VA)
        call32(0x442E80)                                            # savepoint()
        emit(b"\x89\x35" + struct.pack("<I", 0x55E3A0))             # mov [0x55e3a0], esi
        emit(b"\x61")                                               # popad
        jmp32(0x4355DD)

    tramp4 = assemble(TRAMP4_VA, build_tramp4)
    place(0x500, tramp4, 0x80, "tramp4")
    patch_code(0x4355D7, bytes.fromhex("0f85e7000000"),
               b"\xE9" + struct.pack("<i", TRAMP4_VA - (0x4355D7 + 5)) + b"\x90", "hook4")

    # --------------------------------------------------------------------------
    # Hook 5 (H3): Atomic temp-file + MoveFileExA writer for saveN.dat & gloval.sav
    #   Helper at 0x781640: int __cdecl atomic_write_file(const char *path, const void *buf, size_t len)
    #     Returns 0 on full write + fclose==0 + MoveFileExA success; 1 on any error (cleans up .tmp).
    #   Trampoline 5a (0x442C96 -> 0x781580): saveN.dat
    #   Trampoline 5b (0x42543C -> 0x781600): gloval.sav
    # --------------------------------------------------------------------------
    HELPER_VA = PATCH_VA + 0x640
    def build_atomic_helper(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        # Prologue: push ebp; mov ebp, esp; sub esp, 0x110; push ebx; push esi; push edi
        # Args: [ebp+8]=path, [ebp+12]=buf, [ebp+16]=len; local tmp[272] at [ebp-0x110]
        emit(b"\x55\x89\xE5\x81\xEC\x10\x01\x00\x00\x53\x56\x57")
        # Copy path into tmp ([ebp-0x110]), enforce len <= 250
        emit(b"\x8B\x75\x08")                                       # mov esi, [ebp+8] (path)
        emit(b"\x8D\xBD\xF0\xFE\xFF\xFF")                           # lea edi, [ebp-0x110] (tmp)
        emit(b"\x33\xC9")                                           # xor ecx, ecx
        label("copy_loop")
        emit(b"\x8A\x04\x0E")                                       # mov al, [esi+ecx]
        emit(b"\x84\xC0")                                           # test al, al
        jcc8(0x74, "copy_done")
        emit(b"\x81\xF9\xFA\x00\x00\x00")                           # cmp ecx, 250
        jcc32(0x83, "fail_ret")                                     # jae fail_ret
        emit(b"\x88\x04\x0F")                                       # mov [edi+ecx], al
        emit(b"\x41")                                               # inc ecx
        jmp8("copy_loop")
        label("copy_done")
        # Append ".tmp\0"
        emit(b"\xC7\x04\x0F" + b".tmp")                             # mov dword [edi+ecx], ".tmp"
        emit(b"\xC6\x44\x0F\x04\x00")                               # mov byte [edi+ecx+4], 0
        # FILE *fp = fopen(tmp, "wb") (0x482b60 == "wb")
        emit(b"\x68" + struct.pack("<I", 0x482B60))                 # push "wb"
        emit(b"\x57")                                               # push edi (tmp)
        call32(0x408B57)                                            # fopen
        emit(b"\x83\xC4\x08")                                       # add esp, 8
        emit(b"\x85\xC0")                                           # test eax, eax
        jcc32(0x84, "fail_ret")                                     # je fail_ret
        emit(b"\x8B\xD8")                                           # mov ebx, eax (fp)
        # size_t n = fwrite(buf, 1, len, fp)
        emit(b"\x53")                                               # push fp
        emit(b"\xFF\x75\x10")                                       # push len
        emit(b"\x6A\x01")                                           # push 1
        emit(b"\xFF\x75\x0C")                                       # push buf
        call32(0x40A0E1)                                            # fwrite
        emit(b"\x83\xC4\x10")                                       # add esp, 16
        emit(b"\x8B\xF0")                                           # mov esi, eax (written count)
        # int rc = fclose(fp)
        emit(b"\x53")                                               # push fp
        call32(0x408F94)                                            # fclose
        emit(b"\x83\xC4\x04")                                       # add esp, 4
        # Check written == len && fclose == 0
        emit(b"\x85\xC0")                                           # test eax, eax
        jcc8(0x75, "fail_del")                                      # jne fail_del
        emit(b"\x3B\x75\x10")                                       # cmp esi, [ebp+16]
        jcc8(0x75, "fail_del")                                      # jne fail_del
        # Resolve MoveFileExA if not cached
        emit(b"\xA1" + struct.pack("<I", MFE_PTR_VA))               # mov eax, [MFE_PTR_VA]
        emit(b"\x85\xC0")                                           # test eax, eax
        jcc8(0x75, "have_mfe")
        emit(b"\x68" + struct.pack("<I", K32_STR_VA))               # push "kernel32.dll"
        emit(b"\xFF\x15" + struct.pack("<I", 0x4780DC))             # call [GetModuleHandleA]
        emit(b"\x85\xC0")                                           # test eax, eax
        jcc8(0x74, "fail_del")
        emit(b"\x68" + struct.pack("<I", MFE_STR_VA))               # push "MoveFileExA"
        emit(b"\x50")                                               # push hKernel32
        emit(b"\xFF\x15" + struct.pack("<I", 0x478224))             # call [GetProcAddress]
        emit(b"\x85\xC0")                                           # test eax, eax
        jcc8(0x74, "fail_del")
        emit(b"\xA3" + struct.pack("<I", MFE_PTR_VA))               # mov [MFE_PTR_VA], eax
        label("have_mfe")
        # MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING=1) (stdcall!)
        emit(b"\x6A\x01")                                           # push 1
        emit(b"\xFF\x75\x08")                                       # push path
        emit(b"\x57")                                               # push edi (tmp)
        emit(b"\xFF\xD0")                                           # call eax
        emit(b"\x85\xC0")                                           # test eax, eax
        jcc8(0x74, "fail_del")
        # Success -> return 0
        emit(b"\x33\xC0")                                           # xor eax, eax
        jmp8("epilogue")
        label("fail_del")
        emit(b"\x57")                                               # push edi (tmp)
        emit(b"\xFF\x15" + struct.pack("<I", 0x478240))             # call [DeleteFileA] (stdcall)
        label("fail_ret")
        emit(b"\xB8\x01\x00\x00\x00")                               # mov eax, 1
        label("epilogue")
        emit(b"\x5F\x5E\x5B\x89\xEC\x5D\xC3")                       # pop edi; pop esi; pop ebx; mov esp, ebp; pop ebp; ret

    helper = assemble(HELPER_VA, build_atomic_helper)
    place(0x640, helper, 0xE0, "atomic_write_helper")

    # Trampoline 5a: saveN.dat (0x442C96..0x442C9C -> 0x781580)
    # Original at 0x442C96 (6 bytes): 8b 15 1c c6 50 00  mov edx, [0x50c61c]
    TRAMP5A_VA = PATCH_VA + 0x580
    def build_tramp5a(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        emit(b"\x8B\x35" + struct.pack("<I", 0x726070))             # mov esi, [0x726070]
        emit(b"\x2B\x35" + struct.pack("<I", 0x726074))             # sub esi, [0x726074] (len)
        emit(b"\xA1" + struct.pack("<I", 0x6770FC))                 # mov eax, [0x6770fc] (buf)
        emit(b"\x8B\x15" + struct.pack("<I", 0x50C61C))             # mov edx, [0x50c61c] (path)
        emit(b"\x56\x50\x52")                                       # push len; push buf; push path
        call32(HELPER_VA)
        emit(b"\x83\xC4\x0C")                                       # add esp, 12
        emit(b"\xA3" + struct.pack("<I", 0x632314))                 # mov [0x632314], eax (getret)
        emit(b"\x85\xC0")                                           # test eax, eax
        jcc32(0x85, 0x442CBA)                                       # jne 0x442cba (early error return)
        jmp32(0x442CF1)                                             # success -> resume post-write

    tramp5a = assemble(TRAMP5A_VA, build_tramp5a)
    place(0x580, tramp5a, 0x80, "tramp5a")
    patch_code(0x442C96, bytes.fromhex("8b151cc65000"),
               b"\xE9" + struct.pack("<i", TRAMP5A_VA - (0x442C96 + 5)) + b"\x90", "hook5a")

    # Trampoline 5b: gloval.sav (0x42543C..0x425442 -> 0x781600)
    # Original at 0x42543C (6 bytes): 68 74 c9 47 00 50  push 0x47c974; push eax
    TRAMP5B_VA = PATCH_VA + 0x600
    def build_tramp5b(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        # eax = path, esi - [esp+0x14] = len, [0x677100] = buf
        emit(b"\x2B\x74\x24\x14")                                   # sub esi, [esp+0x14] (len)
        emit(b"\x8B\x15" + struct.pack("<I", 0x677100))             # mov edx, [0x677100] (buf)
        emit(b"\x56\x52\x50")                                       # push len; push buf; push path
        call32(HELPER_VA)
        emit(b"\x83\xC4\x0C")                                       # add esp, 12
        jmp32(0x42546D)

    tramp5b = assemble(TRAMP5B_VA, build_tramp5b)
    place(0x600, tramp5b, 0x40, "tramp5b")
    patch_code(0x42543C, bytes.fromhex("6874c9470050"),
               b"\xE9" + struct.pack("<i", TRAMP5B_VA - (0x42543C + 5)) + b"\x90", "hook5b")

    # --------------------------------------------------------------------------
    # Hook 6 (0x461E82 -> 0x781720): Optional native XInput controller DLL loader
    # Original at 0x461E82 (6 bytes): ff 15 84 83 47 00  call dword ptr [ShowWindow]
    # Loads mgq_pad.dll after ShowWindow(hMainWnd, nCmdShow) and calls mgq_pad_init([esi+0x10]).
    # If mgq_pad.dll is absent, game runs normally with zero error.
    # --------------------------------------------------------------------------
    TRAMP6_VA = PATCH_VA + 0x720
    def build_tramp6(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        emit(b"\xFF\x15" + struct.pack("<I", 0x478384))             # call [ShowWindow] (consumes 2 pushed args)
        emit(b"\x60")                                               # pushad
        emit(b"\x68" + struct.pack("<I", PAD_DLL_VA))               # push "mgq_pad.dll"
        emit(b"\xFF\x15" + struct.pack("<I", 0x4781F0))             # call [LoadLibraryA]
        emit(b"\x85\xC0")                                           # test eax, eax
        jcc8(0x74, "skip")
        emit(b"\x68" + struct.pack("<I", PAD_INIT_VA))              # push "mgq_pad_init"
        emit(b"\x50")                                               # push hMod
        emit(b"\xFF\x15" + struct.pack("<I", 0x478224))             # call [GetProcAddress]
        emit(b"\x85\xC0")                                           # test eax, eax
        jcc8(0x74, "skip")
        emit(b"\xFF\x76\x10")                                       # push dword ptr [esi+0x10] (hMainWnd)
        emit(b"\xFF\xD0")                                           # call eax (mgq_pad_init, stdcall!)
        label("skip")
        emit(b"\x61")                                               # popad
        jmp32(0x461E88)

    tramp6 = assemble(TRAMP6_VA, build_tramp6)
    place(0x720, tramp6, 0x40, "tramp6")
    patch_code(0x461E82, bytes.fromhex("ff1584834700"),
               b"\xE9" + struct.pack("<i", TRAMP6_VA - (0x461E82 + 5)) + b"\x90", "hook6")

    # --------------------------------------------------------------------------
    # Hook 7 (0x43EC1D + 0x433B57 -> 0x781760): Propagate Input dialog Cancel via getret
    # - 0x43EC1D: EndDialog(hwnd, 0) -> EndDialog(hwnd, 1) on OK path (Cancel stays 0)
    # - 0x433B57: After DialogBoxParamA(), set [0x632314] = (eax != 1) so `getret` returns
    #   0 on OK and 1 on Cancel/Escape/Close!
    # --------------------------------------------------------------------------
    patch_code(0x43EC1D, b"\x6A\x00", b"\x6A\x01", "input_ok_ret1")
    TRAMP7_VA = PATCH_VA + 0x760
    def build_tramp7(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        emit(b"\xFF\x15" + struct.pack("<I", 0x4782D4))             # call [DialogBoxParamA]
        emit(b"\x83\xF8\x01")                                       # cmp eax, 1
        emit(b"\x0F\x95\xC0")                                       # setne al (0 on OK, 1 on Cancel)
        emit(b"\x0F\xB6\xC0")                                       # movzx eax, al
        emit(b"\xA3" + struct.pack("<I", 0x632314))                 # mov [0x632314], eax (getret)
        jmp32(0x433B5D)

    tramp7 = assemble(TRAMP7_VA, build_tramp7)
    place(0x760, tramp7, 0x50, "tramp7")
    patch_code(0x433B57, bytes.fromhex("ff15d4824700"),
               b"\xE9" + struct.pack("<i", TRAMP7_VA - (0x433B57 + 5)) + b"\x90", "hook7")

    # --------------------------------------------------------------------------
    # Hook 8 (0x78106D -> 0x781A00): Clean cursor advance for trailing odd-length padding
    #   Original at 0x78106D (5 bytes): 50 8b 44 24 2c  (push eax; mov eax, [esp+0x2c])
    #   - Trailing padding "  @" / "  \" / "  \0" wrapped to X==left_margin -> advance 0 (flush-left cursor!)
    #   - Trailing padding "  @" / "  \" / "  \0" mid-line -> advance ebp>>1 (single space before cursor!)
    #   - Wrapped word leading space (' ') at X==left_margin -> advance ebp>>1 (original RogueTranslations)
    #   - Normal pair -> advance ebp
    # --------------------------------------------------------------------------
    TRAMP8_VA = PATCH_VA + 0xA00
    def build_tramp8(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        emit(b"\x50")                                               # push eax
        emit(b"\x53")                                               # push ebx
        emit(b"\x8B\x44\x24\x38")                                   # mov eax, [esp+0x38] (idx)
        emit(b"\x8B\x5C\x24\x28")                                   # mov ebx, [esp+0x28] (buf)
        emit(b"\x66\x81\x3C\x03\x20\x20")                           # cmp word [ebx+eax], 0x2020 ("  ")
        jcc8(0x75, "check_margin")                                  # jne check_margin
        emit(b"\x8A\x44\x03\x02")                                   # mov al, byte [ebx+eax+2]
        emit(b"\x3C\x40")                                           # cmp al, '@'
        jcc8(0x74, "is_trail_pad")
        emit(b"\x3C\x5C")                                           # cmp al, '\'
        jcc8(0x74, "is_trail_pad")
        emit(b"\x84\xC0")                                           # test al, al
        jcc8(0x75, "check_margin")
        label("is_trail_pad")
        emit(b"\x8B\x44\x24\x30")                                   # mov eax, [esp+0x30] (current X)
        emit(b"\x3B\x05" + struct.pack("<I", 0x55E2C8))             # cmp eax, [0x55e2c8] (left_margin)
        jcc8(0x74, "zero_adv")                                      # je zero_adv (wrapped "  @" -> flush left!)
        jmp8("half_adv")
        label("check_margin")
        emit(b"\x8B\x44\x24\x30")                                   # mov eax, [esp+0x30] (current X)
        emit(b"\x3B\x05" + struct.pack("<I", 0x55E2C8))             # cmp eax, [0x55e2c8] (left_margin)
        jcc8(0x75, "full_adv")                                      # jne full_adv
        emit(b"\x8B\x44\x24\x38")                                   # mov eax, [esp+0x38] (idx)
        emit(b"\x80\x3C\x03\x20")                                   # cmp byte [ebx+eax], 0x20
        jcc8(0x74, "half_adv")                                      # je half_adv
        label("full_adv")
        emit(b"\x5B")                                               # pop ebx
        emit(b"\x01\x6C\x24\x2C")                                   # add [esp+0x2c], ebp
        emit(b"\x58\xC3")                                           # pop eax; ret
        label("half_adv")
        emit(b"\x5B")                                               # pop ebx
        emit(b"\x89\xE8")                                           # mov eax, ebp
        emit(b"\xD1\xE8")                                           # shr eax, 1
        emit(b"\x01\x44\x24\x2C")                                   # add [esp+0x2c], eax
        emit(b"\x58\xC3")                                           # pop eax; ret
        label("zero_adv")
        emit(b"\x5B\x58\xC3")                                       # pop ebx; pop eax; ret

    tramp8 = assemble(TRAMP8_VA, build_tramp8)
    place(0xA00, tramp8, 0x60, "tramp8")
    orig_78106d = bytes.fromhex("508b44242c")
    raw_78106d = raddr + 0x6D
    require(exe[raw_78106d:raw_78106d+5] == orig_78106d, "Unexpected bytes at 0x78106D")
    exe[raw_78106d:raw_78106d+5] = b"\xE9" + struct.pack("<i", TRAMP8_VA - (PATCH_VA + 0x6D + 5))

    # --------------------------------------------------------------------------
    # Hook 9 (0x781289 -> 0x781A60): Fix RogueTranslations TextOutA->TextOutW wrapper
    #   Original at 0x781289 (6 bytes): 81 ec f0 00 00 00  (sub esp, 0xf0)
    #   Fixes TWO GDI rendering bugs across ALL 4 text renderers (dialogue, strsp, :s/, backlog):
    #   1) Line-start space stripping (0x78105D / 0x7811AA) sets buf[1] = 0x00 (NUL) while passing
    #      cchString = 2; original 0x7812C7 blindly passed 2 to MultiByteToWideChar & TextOutW,
    #      rendering U+0000 as a literal floating dot '·' (e.g. after L626 "abuse you freely.")!
    #   2) CP932 branch (0x781322) passed byte count 2 instead of MultiByteToWideChar's returned
    #      WCHAR count (1 for 2-byte glyphs like ♪/♥/☆), rendering uninitialized stack wbuf[1]!
    #   Now stops at first NUL (bounded by cchString <= 16), passes actual byte count to
    #   MultiByteToWideChar, and passes exact returned WCHAR count to TextOutW (skipping if 0).
    # --------------------------------------------------------------------------
    TRAMP9_VA = PATCH_VA + 0xA60
    def build_tramp9(emit, label, jmp32, call32, jcc32, jcc8, jmp8):
        # __stdcall BOOL hook_TextOutA(HDC hdc, int x, int y, LPCSTR lpString, int cchString)
        # [ebp+0x08]=hdc, [ebp+0x0C]=x, [ebp+0x10]=y, [ebp+0x14]=lpString, [ebp+0x18]=cchString
        # [ebp-0x20..-0x01]=WCHAR wbuf[16], [ebp-0x40..-0x21]=char ansi[32]
        emit(b"\x55\x89\xE5\x83\xEC\x40")                           # push ebp; mov ebp,esp; sub esp,0x40
        emit(b"\x53\x51\x52\x56\x57")                               # push ebx,ecx,edx,esi,edi
        emit(b"\x8B\x75\x14")                                       # mov esi, [ebp+0x14] (lpString)
        emit(b"\x8B\x4D\x18")                                       # mov ecx, [ebp+0x18] (cchString)
        emit(b"\x85\xF6")                                           # test esi, esi
        jcc32(0x84, "ret_true")
        emit(b"\x85\xC9")                                           # test ecx, ecx
        jcc32(0x8E, "ret_true")                                     # jle ret_true
        emit(b"\x83\xF9\x10")                                       # cmp ecx, 16
        jcc8(0x7E, "len_ok")
        emit(b"\xB9\x10\x00\x00\x00")                               # mov ecx, 16
        label("len_ok")
        emit(b"\x8A\x1E")                                           # mov bl, [esi]
        emit(b"\x84\xDB")                                           # test bl, bl
        jcc32(0x84, "ret_true")
        # CP932 lead byte check matching original 0x78129C..0x7812A9: [0x80..0x9F] or [0xE0..0xFF]
        emit(b"\x80\xFB\x80")                                       # cmp bl, 0x80
        jcc8(0x72, "cp1252")                                        # jb cp1252
        emit(b"\x80\xFB\xA0")                                       # cmp bl, 0xA0
        jcc8(0x72, "cp932")                                         # jb cp932
        emit(b"\x80\xFB\xE0")                                       # cmp bl, 0xE0
        jcc8(0x73, "cp932")                                         # jae cp932
        label("cp1252")
        emit(b"\x8D\x7D\xC0")                                       # lea edi, [ebp-0x40] (ansi)
        emit(b"\x31\xD2")                                           # xor edx, edx (actual_len)
        label("copy_loop")
        emit(b"\x39\xCA")                                           # cmp edx, ecx
        jcc8(0x7D, "copy_done")                                     # jge copy_done
        emit(b"\x8A\x04\x16")                                       # mov al, [esi+edx]
        emit(b"\x84\xC0")                                           # test al, al
        jcc8(0x74, "copy_done")                                     # jz copy_done (stop before NUL!)
        emit(b"\x3C\x80")                                           # cmp al, 0x80
        jcc8(0x72, "store_byte")
        emit(b"\x04\x20")                                           # add al, 0x20 (RogueTranslations accent map)
        label("store_byte")
        emit(b"\x88\x04\x17")                                       # mov [edi+edx], al
        emit(b"\x42")                                               # inc edx
        jmp8("copy_loop")
        label("copy_done")
        emit(b"\x85\xD2")                                           # test edx, edx
        jcc8(0x74, "ret_true")
        emit(b"\x8D\x45\xE0")                                       # lea eax, [ebp-0x20] (wbuf)
        emit(b"\x6A\x10")                                           # push 16
        emit(b"\x50")                                               # push wbuf
        emit(b"\x52")                                               # push actual_len
        emit(b"\x57")                                               # push ansi
        emit(b"\x6A\x00")                                           # push 0
        emit(b"\x68\xE4\x04\x00\x00")                               # push 1252 (CP1252)
        emit(b"\xFF\x15" + struct.pack("<I", 0x47822C))             # call [MultiByteToWideChar]
        jmp8("draw_wide")
        label("cp932")
        emit(b"\x31\xD2")                                           # xor edx, edx
        label("scan932")
        emit(b"\x39\xCA")                                           # cmp edx, ecx
        jcc8(0x7D, "scan932_done")
        emit(b"\x80\x3C\x16\x00")                                   # cmp byte [esi+edx], 0
        jcc8(0x74, "scan932_done")
        emit(b"\x42")                                               # inc edx
        jmp8("scan932")
        label("scan932_done")
        emit(b"\x85\xD2")                                           # test edx, edx
        jcc8(0x74, "ret_true")
        emit(b"\x8D\x45\xE0")                                       # lea eax, [ebp-0x20] (wbuf)
        emit(b"\x6A\x10")                                           # push 16
        emit(b"\x50")                                               # push wbuf
        emit(b"\x52")                                               # push actual_len
        emit(b"\x56")                                               # push lpString
        emit(b"\x6A\x00")                                           # push 0
        emit(b"\x68\xA4\x03\x00\x00")                               # push 932 (CP932)
        emit(b"\xFF\x15" + struct.pack("<I", 0x47822C))             # call [MultiByteToWideChar]
        label("draw_wide")
        emit(b"\x85\xC0")                                           # test eax, eax
        jcc8(0x7E, "ret_true")                                      # jle ret_true
        emit(b"\x8D\x5D\xE0")                                       # lea ebx, [ebp-0x20] (wbuf)
        emit(b"\x50")                                               # push eax (exact WCHAR count!)
        emit(b"\x53")                                               # push wbuf
        emit(b"\xFF\x75\x10")                                       # push y
        emit(b"\xFF\x75\x0C")                                       # push x
        emit(b"\xFF\x75\x08")                                       # push hdc
        emit(b"\xFF\x15" + struct.pack("<I", 0x478510))             # call [TextOutW]
        jmp8("done")
        label("ret_true")
        emit(b"\xB8\x01\x00\x00\x00")                               # mov eax, 1
        label("done")
        emit(b"\x5F\x5E\x5A\x59\x5B")                               # pop edi,esi,edx,ecx,ebx
        emit(b"\x89\xEC\x5D\xC2\x14\x00")                           # mov esp,ebp; pop ebp; ret 0x14

    tramp9 = assemble(TRAMP9_VA, build_tramp9)
    place(0xA60, tramp9, 0x160, "tramp9")
    orig_781289 = bytes.fromhex("81ecf0000000")
    raw_781289 = raddr + 0x289
    require(exe[raw_781289:raw_781289+6] == orig_781289, "Unexpected bytes at 0x781289")
    exe[raw_781289:raw_781289+6] = b"\xE9" + struct.pack("<i", TRAMP9_VA - (PATCH_VA + 0x289 + 5)) + b"\x90"

    # --------------------------------------------------------------------------
    # Translate Japanese Input dialog strings in .rdata (CP932) & .rsrc (UTF-16LE)
    # --------------------------------------------------------------------------
    jp_title = "文字列入力".encode("cp932") + b"\x00"
    en_title = b"Comment\x00\x00\x00\x00"
    require(len(jp_title) == len(en_title), "Title length mismatch")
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

    # M3: Translate all 3 native Input validation error message bodies in .rdata
    validation_patches = [
        (0x482DDC, "文字列を入力してください。".encode("cp932") + b"\x00", b"Please enter a comment."),
        (0x482E04, "文字列が長すぎます。".encode("cp932") + b"\x00", b"Comment is too long."),
        (0x482E28, "全て全角文字で入力してください。".encode("cp932") + b"\x00", b"Fullwidth characters only."),
    ]
    for va, old_b, new_str in validation_patches:
        raw_off = va - 0x478000 + 0x76A00
        require(exe[raw_off:raw_off+len(old_b)] == old_b, f"Validation string mismatch at 0x{va:X}")
        require(len(new_str) + 1 <= len(old_b), f"Validation replacement too long at 0x{va:X}")
        padded = new_str + b"\x00" * (len(old_b) - len(new_str))
        exe[raw_off:raw_off+len(old_b)] = padded

    # Native window controls bypass the in-game confirmation overlay.
    for offset, source, english in (
        (0x7B378, "セーブメニュー", "Save Menu"),
        (0x7B388, "セーブ", "Save"),
        (0x7B390, "ロードメニュー", "Load Menu"),
        (0x7B3A0, "ロード", "Load"),
        (0x7B4D4, "%sにセーブします。よろしいですか？", "Save to %s?"),
        (0x7B4F8, "%sをロードします。よろしいですか？", "Load %s?"),
        (0x7B51C, "リセットします。よろしいですか？", "Reset the game?"),
        (0x7B540, "終了します。よろしいですか？", "Quit the game?"),
        (0x83908, "セーブデータが壊れています。", "Save data is corrupt."),
        (0x83930, "セーブデータが壊れています。", "Save data is corrupt."),
        (0x86C28, "セーブデータが大きすぎます", "Save data is too large"),
        (0x91DE8, "終了しますか？", "Quit the game?"),
        (0x91E68, "終了確認", "Quit"),
        (0x91EE8, "リセットしますか？", "Reset the game?"),
        (0x91F68, "リセット確認", "Reset"),
        (0x920F0, "プログラム制作 高橋直樹", "Naoki Takahashi"),
    ):
        old = source.encode("cp932") + b"\0"
        new = english.encode("ascii") + b"\0"
        require(exe[offset:offset+len(old)] == old, f"Unexpected native text at {offset:#x}")
        require(len(new) <= len(old), f"Native text too long at {offset:#x}")
        exe[offset:offset+len(old)] = new.ljust(len(old), b"\0")

    # Win32 DLGTEMPLATE in .rsrc (exact same UTF-16LE length preserves struct alignment)
    rsrc_patches = [
        (0x10A99E, "文字列入力".encode("utf-16le"), "Input".encode("utf-16le")),
        (0x10A9D6, "決定".encode("utf-16le"), "OK".encode("utf-16le")),
    ]
    for off, old_b, new_b in rsrc_patches:
        require(len(old_b) == len(new_b), f"RSRC length mismatch at 0x{off:X}")
        require(exe[off:off+len(old_b)] == old_b, f"RSRC bytes mismatch at 0x{off:X}")
        exe[off:off+len(new_b)] = new_b

    # Replace CP932 "ＭＳ ゴシック" with pure ASCII "MS Gothic" (fixes broken kerning on Wine/Proton)
    jp_font = "ＭＳ ゴシック".encode("cp932") + b"\x00"
    en_font = b"MS Gothic\x00\x00\x00\x00\x00"
    require(len(jp_font) == len(en_font) == 14, "Font length mismatch")
    for foff in (0x7E24C, 0x7E7D0, 0x81968, 0x92208):
        require(exe[foff:foff+len(jp_font)] == jp_font, f"Font bytes mismatch at 0x{foff:X}")
        exe[foff:foff+len(en_font)] = en_font

    open(out_exe, "wb").write(exe)
    print(f"[EXE] Patched {out_exe} ({len(exe)}B; t1={len(tramp1)}B, t2={len(tramp2)}B, t3={len(tramp3)}B, t4={len(tramp4)}B, t5a={len(tramp5a)}B, t5b={len(tramp5b)}B, atomic={len(helper)}B, towns={TOWN_COUNT})")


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
    require(b"disintegrate ... \\" in raw_lines[286159-1], "Unexpected L286159")
    replace_exact(286159, 286159, [">Running out of energy, Black Alice's body starts to disintegrate... \\ "])

    # 2c. Fix all 90 two-dot '..' ellipsis typos across '>' dialogue lines (exact 0-byte shift on every line!)
    require(b">Ahh.. inside... mov..ing... @" in raw_lines[69023-1], "Unexpected L69023")
    replace_exact(69023, 69023, [">Ahh... inside... mov-ing... @"])
    require(b">Auu.. St..op... \\" in raw_lines[160392-1], "Unexpected L160392")
    replace_exact(160392, 160392, [">Auu... St-op... \\"])
    dot2_re = re.compile(r"(?<!\.)\.\.(?!\.)")
    fixed_dots = 2
    for idx in range(orig_line_count):
        if idx + 1 in (69023, 160392):
            continue
        bline = raw_lines[idx]
        if not bline.startswith(b">"):
            continue
        s = bline.decode("cp932").rstrip("\n")
        matches = list(dot2_re.finditer(s))
        if not matches:
            continue
        cnt = len(matches)
        ns = dot2_re.sub("...", s)
        # Reclaim exact `cnt` bytes by tightening ' \' or ' @' on the same line -> 0-byte shift!
        reclaimed = 0
        while reclaimed < cnt:
            ns2, nsub = re.subn(r" ([\\@])", r"\1", ns, count=1)
            require(nsub == 1, f"Cannot reclaim space on L{idx+1}: {s!r}")
            ns = ns2
            reclaimed += 1
        replace_exact(idx + 1, idx + 1, [ns])
        fixed_dots += 1
    require(fixed_dots == 90, f"Expected 90 '..' dialogue lines fixed, got {fixed_dots}")
    require(b"organ,...@" in raw_lines[150227-1], "Unexpected L150227 after 2c")
    replace_exact(150227, 150227, [">My semen is inside of her horrifying organ... @"])

    # 2d. Clean trailing extra periods (4/5-dot ellipses '....'/'.....' -> '...'), mid/end double
    #     spaces ('  ' -> ' '), stray spaces before punctuation (' !', ' ?', ' ,word', ' .'), and
    #     fullwidth spaces in '>' dialogue lines — exact 0-byte shift by placing reclaimed spaces
    #     AFTER the line's final '\' or '@' terminator (skipped as whitespace by NScripter)!
    dot45_re = re.compile(r"(?<!\.)\.{4,5}(?!\.)")
    end_term_re = re.compile(r"^(.*?)([\\@])([ \u3000]*)$")
    cleaned_dlg = 0
    for idx in range(orig_line_count):
        bline = raw_lines[idx]
        if not bline.startswith(b">"):
            continue
        s = bline.decode("cp932").rstrip("\n")
        m = end_term_re.match(s)
        if not m:
            continue
        body, term, trail = m.group(1), m.group(2), m.group(3)
        nb = body
        nb = nb.replace("\u3000", " ")
        nb = dot45_re.sub("...", nb)
        nb = re.sub(r" {2,}", " ", nb)
        nb = re.sub(r" ([!?])", r"\1", nb)
        nb = re.sub(r" , ", ", ", nb)
        nb = re.sub(r" ,(\S)", r", \1", nb)
        nb = re.sub(r" \.(?!\.)", ".", nb)
        nb = re.sub(r" {2,}", " ", nb)
        ntrail = trail.replace("\u3000", "  ")
        if nb != body or ntrail != trail:
            orig_len = len(s.encode("cp932"))
            new_core = nb + term + ntrail
            diff = orig_len - len(new_core.encode("cp932"))
            require(diff >= 0, f"Dialogue cleanup grew L{idx+1}: {s!r} -> {new_core!r}")
            final_s = new_core + (" " * diff)
            require(len(final_s.encode("cp932")) == orig_len, f"Length mismatch at L{idx+1}")
            raw_lines[idx] = final_s.encode("cp932") + b"\n"
            cleaned_dlg += 1
    require(cleaned_dlg >= 580, f"Expected >=580 dialogue cleanup lines, got {cleaned_dlg}")

    # 2e. Upgrade *eng (L292851..292856, exact 0-byte shift) to call *mgq_eng_clean (fixes
    #     "Luka  takes 29 damage!", "Luka 's body...", "Cupid  appears!", "Alma　Elma  takes..."
    #     across all 190 dynamic battle/status/damage eng calls!)
    require(b"*eng" in raw_lines[292851-1] and b"getparam $sub9" in raw_lines[292852-1], "Unexpected *eng at L292851")
    replace_exact(292851, 292856, [
        "*eng",
        "getparam $sub9",
        "gosub *mgq_eng_clean",
        ";",
        ";",
        "return",
    ])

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
        '\tgosub *mgq_date:mov $savetime,":s/20,20,0,0,0;#FF0000"+$savemonth+"/"+$saveday+" "+$savehour+":"+$saveminute',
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
        "\tgosub *mgq_smart_comment",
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

    # Save conversion immediately, even if the process exits before gloval.sav
    # is flushed. Keep both call sites the same size for old script positions.
    require(raw_lines[305435].startswith(b";==="), "Unexpected startup block")
    require(raw_lines[307421] == b"mov %tougou,2\n", "Unexpected conversion event")
    replace_exact(305436, 305436, ["gosub *mgq_restore_aio"])
    replace_exact(307422, 307422, ["gosub *mgqaio"])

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
        "",
        "; Smart auto-comment generator for Battle / Town / World Map / Choice saves (preserves %sub1!)",
        "*mgq_smart_comment",
        '\tmov $sub2,""',
        "\tif %player=0 && %mylv>0 itoa $sub2,%mylv",
        '\tif %player=1 mov $sub2,"145"',
        '\tif %player=2 mov $sub2,"125"',
        '\tif %player=3 mov $sub2,"125"',
        '\tif %player=4 mov $sub2,"128"',
        '\tif %player=5 mov $sub2,"126"',
        "\tif %battle=1 goto *mgq_sc_battle",
        "\tif %193=3 goto *mgq_sc_map",
        "\tif %193=1 goto *mgq_sc_loc",
        "\tif %193=2 goto *mgq_sc_choice",
        "\tlen %sub2,$savetextget:if %sub2>0 return",
        "*mgq_sc_map",
        '\tlen %sub3,$sub2:if %sub3>0 mov $savetextget,"World Map (Lv "+$sub2+")":return',
        '\tmov $savetextget,"World Map":return',
        "*mgq_sc_loc",
        '\tmov $sub1,"World Map"',
        '\tif %genzaiti=1 mov $sub1,"Iliasburg"',
        '\tif %genzaiti=3 mov $sub1,"Happiness Village"',
        '\tif %genzaiti=4 mov $sub1,"Enrika"',
        '\tif %genzaiti=5 mov $sub1,"San Ilia"',
        '\tif %genzaiti=6 mov $sub1,"Natalia Port"',
        '\tif %genzaiti=7 mov $sub1,"Sabasa Castle"',
        '\tif %genzaiti=8 mov $sub1,"Witch Hunt Village"',
        '\tif %genzaiti=9 mov $sub1,"Grand Noah Castle"',
        '\tif %genzaiti=10 mov $sub1,"Yamatai Village"',
        '\tif %genzaiti=11 mov $sub1,"Plansect Village"',
        '\tif %genzaiti=12 mov $sub1,"Grangold Castle"',
        '\tif %genzaiti=13 mov $sub1,"Succubus Village"',
        '\tif %genzaiti=14 mov $sub1,"Lady\'s Village"',
        '\tif %genzaiti=15 mov $sub1,"Bandit Hideout"',
        '\tif %genzaiti=16 mov $sub1,"Hellgondo"',
        '\tif %genzaiti=17 mov $sub1,"Remina"',
        '\tif %genzaiti=18 mov $sub1,"Sealed Sinner\'s Prison"',
        '\tif %genzaiti=19 mov $sub1,"Gold Port"',
        '\tlen %sub3,$sub2:if %sub3>0 mov $savetextget,$sub1+" (Lv "+$sub2+")":return',
        "\tmov $savetextget,$sub1:return",
        "*mgq_sc_battle",
        "\tmov $sub1,$name:len %sub3,$sub1",
        '\tif %sub3>1 mid $195,$sub1,%sub3-1,1:if $195=" " mid $sub1,$sub1,0,%sub3-1',
        "\tlen %sub3,$sub1:len %sub2,$sub2",
        '\tif %sub3>0 && %sub2>0 mov $savetextget,"Battle: "+$sub1+" (Lv "+$sub2+")":return',
        '\tif %sub3>0 mov $savetextget,"Battle: "+$sub1:return',
        '\tif %sub2>0 mov $savetextget,"Battle (Lv "+$sub2+")":return',
        '\tmov $savetextget,"Battle":return',
        "*mgq_sc_choice",
        "\tlen %sub3,$savetextget:len %sub2,$sub2",
        '\tif %sub3=0 && %sub2>0 mov $savetextget,"Choice (Lv "+$sub2+")":return',
        '\tif %sub3=0 mov $savetextget,"Choice":return',
        '\tmid $sub1,$savetextget,0,8:if $sub1<>"Choice: " mov $savetextget,"Choice: "+$savetextget',
        "\treturn",
        "",
        "; Clean dynamic battle text in *eng: collapse double spaces, fix \" 's\", replace fullwidth space",
        "; Uses unused %194..%196 and $194..$195 so no caller scratch vars are clobbered",
        "*mgq_eng_clean",
        '\tmov $sel6,""',
        "\tlen %194,$sub9",
        "\tmov %195,0",
        "*mgq_ec_loop",
        "\tif %195>=%194 goto *mgq_ec_done",
        "\tmid $194,$sub9,%195,1",
        "\tlen %196,$194",
        "\tif %196=0 goto *mgq_ec_wide",
        '\tif $194=" " goto *mgq_ec_chksp',
        "\tgoto *mgq_ec_emit",
        "*mgq_ec_wide",
        "\tmid $194,$sub9,%195,2",
        '\tif $194="\u3000" mov $194," "',
        "\tadd %195,1",
        '\tif $194=" " goto *mgq_ec_chksp',
        "*mgq_ec_emit",
        "\tadd $sel6,$194",
        "*mgq_ec_next",
        "\tadd %195,1",
        "\tgoto *mgq_ec_loop",
        "*mgq_ec_chksp",
        "\tif %195+1>=%194 goto *mgq_ec_next",
        "\tmid $195,$sub9,%195+1,1",
        '\tif $195=" " goto *mgq_ec_next',
        "\tmid $195,$sub9,%195+1,2",
        '\tif $195="\'s" || $195="\u3000" goto *mgq_ec_next',
        "\tgoto *mgq_ec_emit",
        "*mgq_ec_done",
        "\tlen %sub1,$sel6:mov %sub2,%sub1+1",
        '\tif %sub1/2<%sub2/2 add $sel6," "',
        "\treturn",
    ]
    raw_lines.extend(s.encode("cp932") + b"\n" for s in confirm_sub)

    # The native conversion checks both chapters by loading their sprites
    # before calling *mgqaio. Never infer a successful conversion from files alone.
    aio_sub = [
        "*mgq_restore_aio",
        r'fileexist %sub1,"save\mgq_aio.flag"',
        "if %sub1=0 && %tougou=2 gosub *mgqaio",
        'fileexist %sub4,"arc.nsa"',
        'fileexist %sub2,"arc1.nsa"',
        'fileexist %sub3,"arc2.nsa"',
        "if %sub4=0 goto *mgq_missing_parts",
        "if %sub2=0 goto *mgq_missing_parts",
        "if %sub3=0 goto *mgq_missing_parts",
        "if %sub1=1 mov %tougou,2",
        "return",
        "*mgq_missing_parts",
        "if %tougou=2 mov %tougou,0",
        "return",
        "*mgqaio",
        "mov %tougou,2",
        r'filecreate "save\mgq_aio.flag"',
        "return",
    ]
    raw_lines.extend((line + "\n").encode("ascii") for line in aio_sub)

    # Legacy releases used full-width numerals in slot metadata. Format
    # only the display copy, after extracting the comment at its byte offset.
    date_sub = ["*mgq_date"]
    for field in ("savemonth", "saveday", "savehour", "saveminute"):
        date_sub.extend([
            f"len %sub1,${field}",
            f"if %sub1=4 mov $sub1,${field}:gosub *mgq_digits:mov ${field},$sub1",
        ])
    date_sub.extend([
        "return",
        "*mgq_digits",
        "mid $sub2,$sub1,0,2:mid $sub3,$sub1,2,2",
        "for %sub2=0 to 9",
        "itoa2 $sub1,%sub2",
        "if $sub2=$sub1 itoa $sub2,%sub2",
        "if $sub3=$sub1 itoa $sub3,%sub2",
        "next",
        "mov $sub1,$sub2+$sub3",
        "return",
    ])
    raw_lines.extend((line + "\n").encode("ascii") for line in date_sub)

    # Keep dialogue offsets stable for existing saves. Put spare bytes before
    # the final wait/page command, never after it or inside a control sequence.
    dialogue_edits = {
        2539: ("Of couse... that's right.", "Of course... right."),
        7172: ("all the passerbys", "all passersby"),
        8971: ("the the sea", "the sea"),
        9277: ("effecting you", "affecting you"),
        11823: ("sorceror", "sorcerer"),
        16527: ("the the King", "the King"),
        26074: ("be be able", "be able"),
        30859: ("Its been 500 years since we last", "It's been 500 years since we"),
        33196: ("Besides, its been", "Anyway, it's been"),
        34356: ("its been a while since I've seen", "it's been a while since I saw"),
        42706: ("a child of a human and a angel", "part human and part angel"),
        68824: ("membrance", "membrane"),
        68852: ("membrance", "membrane"),
        68879: ("membrance", "membrane"),
        89669: ("out out all", "out all"),
        96709: ("Not only is the Jellyfish Girl's tentacles massaging my penis, but the the rest",
                "Not only are the Jellyfish Girl's tentacles massaging my penis, but the rest"),
        97614: ("outisde", "outside"),
        113949: ("the the digestion", "digestion"),
        118066: ("allow me to give you a final kiss goobye", "let me give you a final kiss goodbye"),
        150165: ("pregnate", "pregnant"),
        186163: ("into into", "into"),
        189600: ("My soul itself feels like its been", "My very soul feels like it's been"),
        220107: ("milleniums", "millennia"),
        227822: ("I had reached a orgasm", "I'd reached an orgasm"),
        233134: ("you're feeling so good from beind", "you feel so good from being"),
        345216: ("the the sea", "the sea"),
        346086: ("sorceror", "sorcerer"),
        361925: ("Oh, I'm so embarassed", "Oh, I'm embarrassed"),
        375901: ("reverbates around my body, causing my body to ache all over",
                 "reverberates through my body, making me ache all over"),
    }
    for ln, (before, after) in dialogue_edits.items():
        line = raw_lines[ln - 1].decode("cp932").rstrip("\n")
        require(line.startswith(">") and line.count(before) == 1, f"Unexpected dialogue at L{ln}")
        edited = line.replace(before, after).rstrip(" ")
        require(edited[-1] in ("@", "\\"), f"Missing dialogue terminator at L{ln}")
        padding = len(line.encode("cp932")) - len(edited.encode("cp932"))
        require(padding >= 0, f"Dialogue grew at L{ln}")
        replace_exact(ln, ln, [edited[:-1] + " " * padding + edited[-1]])

    # Verify ZERO remaining '..' two-dot ellipsis typos in '>' dialogue lines!
    rem_dot2 = [i+1 for i, b in enumerate(raw_lines) if b.startswith(b">") and dot2_re.search(b.decode("cp932", "replace"))]
    require(len(rem_dot2) == 0, f"Remaining '..' dialogue lines: {rem_dot2[:10]}")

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



def sha256_file(path: str) -> str:
    return hashlib.sha256(open(path, 'rb').read()).hexdigest()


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
    for rel in ("mon_que.exe", "nscript.dat"):
        dst = os.path.join(game_dir, rel)
        bak = dst + ".pre-savefix"
        if os.path.exists(bak):
            shutil.copy2(bak, dst)
            print(f"[RESTORE] Restored {rel} from backup")
    sys_dir = os.path.join(game_dir, "system")
    if os.path.isdir(sys_dir):
        for fn in sorted(os.listdir(sys_dir)):
            if fn.endswith(".pre-savefix"):
                bak = os.path.join(sys_dir, fn)
                dst = os.path.join(sys_dir, fn[:-len(".pre-savefix")])
                shutil.copy2(bak, dst)
                print(f"[RESTORE] Restored system/{os.path.basename(dst)} from backup")
    pad_dll = os.path.join(game_dir, "mgq_pad.dll")
    if os.path.exists(pad_dll):
        os.remove(pad_dll)
        print("[RESTORE] Removed mgq_pad.dll")


def main() -> None:
    ap = argparse.ArgumentParser(description="Apply MGQ Complete Trilogy Save-Anywhere + Bugfix + Options/Controller Patch (v6.4)")
    ap.add_argument("game_dir", help="Path to the MGQ Part 3 folder containing mon_que.exe and nscript.dat")
    ap.add_argument("--restore", action="store_true", help="Restore pre-patch backups and remove mgq_pad.dll")
    ap.add_argument("--no-controller", action="store_true", help="Skip installing mgq_pad.dll")
    ap.add_argument("--no-dummy-art", action="store_true", help="Skip replacing custom system/ UI bitmaps")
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
    os.makedirs(os.path.join(game_dir, "save"), exist_ok=True)

    if not args.no_controller:
        src_dll = os.path.join(repo_root, "dist", "mgq_pad.dll")
        require(os.path.exists(src_dll), f"Missing {src_dll} (run `make` first)")
        shutil.copy2(src_dll, os.path.join(game_dir, "mgq_pad.dll"))
        print(f"[PAD] Installed mgq_pad.dll (SHA-256: {sha256_file(src_dll)})")

    if not args.no_dummy_art:
        src_art_dir = os.path.join(repo_root, "assets", "system")
        dst_sys_dir = os.path.join(game_dir, "system")
        if os.path.isdir(src_art_dir) and os.path.isdir(dst_sys_dir):
            art_count = 0
            for fn in sorted(os.listdir(src_art_dir)):
                if not fn.lower().endswith((".jpg", ".bmp", ".png")):
                    continue
                src_art = os.path.join(src_art_dir, fn)
                dst_art = os.path.join(dst_sys_dir, fn)
                art_bak = dst_art + ".pre-savefix"
                if os.path.exists(dst_art) and not os.path.exists(art_bak):
                    shutil.copy2(dst_art, art_bak)
                shutil.copy2(src_art, dst_art)
                art_count += 1
            print(f"[ART] Installed {art_count} English UI bitmap assets in system/")

    print("\nDone! Existing save files were preserved.")


if __name__ == "__main__":
    main()

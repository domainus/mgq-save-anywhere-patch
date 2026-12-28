/*
 * mgq_loader.c — Zero-CRT drag-and-drop runtime loader (`dll\nsogg2.dll`) for
 * Monster Girl Quest! Complete Trilogy (RogueTranslations v1.1).
 *
 * NScripter (`mon_que.exe`) checks `dll\nsogg2.dll` before falling back to
 * `.\nsogg2.dll` at 0x460F01 — well before loading `nscript.dat` (0x461673)
 * and before `ShowWindow` (0x461E82). Because `dll\nsogg2.dll` is a non-system
 * game DLL, Windows, Wine, Proton, and SteamOS load it with ZERO launch options
 * and ZERO WINEDLLOVERRIDES, without overwriting any original game file.
 *
 * On `Initialize` (0x460FF0):
 *   1. Loads the untouched `.\nsogg2.dll` and forwards all 11 exports.
 *   2. If `mon_que.exe` is unmodified RogueTranslations v1.1 (checked at
 *      0x45FFE1 / 0x461E82), applies `dll\mgq_exe.delta` in RAM via
 *      VirtualProtect (all 9 hooks, font fixes, localization, .rsrc dialog).
 *   3. Builds (or reuses cached, CRC32-verified) `dll\nsc.dat` from the
 *      untouched `nscript.dat` + `dll\mgq_nscript.delta` and redirects the
 *      3 `nscript.dat` string slots in RAM to `dll\nsc.dat` (exact 11 bytes).
 *   4. Updates `envdata` Shift-JIS font entry to ASCII "MS Gothic" if needed.
 *   5. Hook 6 (0x461E82) then loads `mgq_pad.dll` cleanly after ShowWindow.
 *
 * Imports ONLY KERNEL32.dll (zero CRT).
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>

static HINSTANCE g_hinst = NULL;
static HMODULE   g_real  = NULL;
static BOOL      g_inited = FALSE;

typedef int (__cdecl *PFN_Initialize)(uintptr_t);
static PFN_Initialize p_Initialize    = NULL;
static FARPROC        p_Finalize      = NULL;
static FARPROC        p_Open          = NULL;
static FARPROC        p_Close         = NULL;
static FARPROC        p_Play          = NULL;
static FARPROC        p_Play2         = NULL;
static FARPROC        p_IsPlaying     = NULL;
static FARPROC        p_Volume        = NULL;
static FARPROC        p_Fade          = NULL;
static FARPROC        p_OggInitialize = NULL;
static FARPROC        p_OggFinalize   = NULL;

static char g_game_dir[MAX_PATH];
static char g_dll_dir[MAX_PATH];

/* =========================================================================
 * Zero-CRT helpers
 * ========================================================================= */
static void copy_mem(void *dst, const void *src, DWORD n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (n--) *d++ = *s++;
}

static BOOL eq_mem(const void *a, const void *b, DWORD n) {
    const unsigned char *x = (const unsigned char *)a;
    const unsigned char *y = (const unsigned char *)b;
    while (n--) {
        if (*x++ != *y++) return FALSE;
    }
    return TRUE;
}

static void join_path(char *out, DWORD cap, const char *dir, const char *rel) {
    DWORD i = 0;
    if (dir) {
        while (dir[i] && i + 2 < cap) {
            out[i] = dir[i];
            i++;
        }
        if (i > 0 && out[i - 1] != '\\' && out[i - 1] != '/' && i + 2 < cap) {
            out[i++] = '\\';
        }
    }
    DWORD j = 0;
    while (rel && rel[j] && i + 1 < cap) {
        out[i++] = rel[j++];
    }
    out[i] = '\0';
}

static uint32_t read_u32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t crc32_buf(const unsigned char *buf, DWORD len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (DWORD i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

static unsigned char *read_whole_file(const char *path, DWORD *out_len) {
    *out_len = 0;
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD sz = GetFileSize(h, NULL);
    if (sz == INVALID_FILE_SIZE || sz == 0 || sz > 64u * 1024u * 1024u) {
        CloseHandle(h);
        return NULL;
    }
    unsigned char *buf = (unsigned char *)VirtualAlloc(NULL, sz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!buf) {
        CloseHandle(h);
        return NULL;
    }
    DWORD total = 0;
    while (total < sz) {
        DWORD rd = 0;
        if (!ReadFile(h, buf + total, sz - total, &rd, NULL) || rd == 0) {
            VirtualFree(buf, 0, MEM_RELEASE);
            CloseHandle(h);
            return NULL;
        }
        total += rd;
    }
    CloseHandle(h);
    *out_len = total;
    return buf;
}

static BOOL write_file_atomic(const char *path, const unsigned char *buf, DWORD len) {
    char tmp[MAX_PATH + 8];
    DWORD i = 0;
    while (path[i] && i + 5 < sizeof(tmp)) {
        tmp[i] = path[i];
        i++;
    }
    tmp[i++] = '.'; tmp[i++] = 't'; tmp[i++] = 'm'; tmp[i++] = 'p'; tmp[i] = '\0';

    HANDLE h = CreateFileA(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    DWORD total = 0;
    while (total < len) {
        DWORD wr = 0;
        if (!WriteFile(h, buf + total, len - total, &wr, NULL) || wr == 0) {
            CloseHandle(h);
            DeleteFileA(tmp);
            return FALSE;
        }
        total += wr;
    }
    CloseHandle(h);
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileA(tmp);
        return FALSE;
    }
    return TRUE;
}

/* =========================================================================
 * Locate directories & load real .\nsogg2.dll
 * ========================================================================= */
static void init_paths(void) {
    g_dll_dir[0] = '\0';
    g_game_dir[0] = '\0';
    if (!g_hinst) return;
    char full[MAX_PATH];
    DWORD n = GetModuleFileNameA(g_hinst, full, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;

    int last = -1, prev = -1;
    for (DWORD i = 0; i < n; i++) {
        if (full[i] == '\\' || full[i] == '/') {
            prev = last;
            last = (int)i;
        }
    }
    if (last > 0) {
        copy_mem(g_dll_dir, full, (DWORD)last);
        g_dll_dir[last] = '\0';
    }
    if (prev > 0) {
        copy_mem(g_game_dir, full, (DWORD)prev);
        g_game_dir[prev] = '\0';
    } else if (last > 0) {
        copy_mem(g_game_dir, full, (DWORD)last);
        g_game_dir[last] = '\0';
    }
}

static BOOL ensure_real_nsogg2(void) {
    if (g_real) return TRUE;
    init_paths();

    char path[MAX_PATH + 32];
    if (g_game_dir[0]) {
        join_path(path, sizeof(path), g_game_dir, "nsogg2.dll");
        HMODULE h = LoadLibraryA(path);
        if (h == g_hinst) { FreeLibrary(h); h = NULL; }
        g_real = h;
    }
    if (!g_real) {
        HMODULE h = LoadLibraryA(".\\nsogg2.dll");
        if (h == g_hinst) { FreeLibrary(h); h = NULL; }
        g_real = h;
    }
    if (!g_real) return FALSE;

    p_Initialize    = (PFN_Initialize)(void *)GetProcAddress(g_real, "Initialize");
    p_Finalize      = GetProcAddress(g_real, "Finalize");
    p_Open          = GetProcAddress(g_real, "Open");
    p_Close         = GetProcAddress(g_real, "Close");
    p_Play          = GetProcAddress(g_real, "Play");
    p_Play2         = GetProcAddress(g_real, "Play2");
    p_IsPlaying     = GetProcAddress(g_real, "IsPlaying");
    p_Volume        = GetProcAddress(g_real, "Volume");
    p_Fade          = GetProcAddress(g_real, "Fade");
    p_OggInitialize = GetProcAddress(g_real, "OggInitialize");
    p_OggFinalize   = GetProcAddress(g_real, "OggFinalize");
    return TRUE;
}

/* =========================================================================
 * Runtime patch application (mon_que.exe in RAM + cached dll\nsc.dat)
 * ========================================================================= */
static BOOL patch_mem(uintptr_t va, const void *data, DWORD len) {
    DWORD old_prot = 0;
    if (!VirtualProtect((void *)va, len, PAGE_EXECUTE_READWRITE, &old_prot)) {
        return FALSE;
    }
    copy_mem((void *)va, data, len);
    DWORD dummy = 0;
    VirtualProtect((void *)va, len, old_prot, &dummy);
    FlushInstructionCache(GetCurrentProcess(), (void *)va, len);
    return TRUE;
}

static BOOL apply_exe_delta(void) {
    char delta_path[MAX_PATH + 32];
    join_path(delta_path, sizeof(delta_path), g_dll_dir[0] ? g_dll_dir : "dll", "mgq_exe.delta");

    DWORD dlen = 0;
    unsigned char *dbuf = read_whole_file(delta_path, &dlen);
    if (!dbuf || dlen < 8) {
        if (dbuf) VirtualFree(dbuf, 0, MEM_RELEASE);
        return FALSE;
    }
    if (!eq_mem(dbuf, "MGQE", 4)) {
        VirtualFree(dbuf, 0, MEM_RELEASE);
        return FALSE;
    }
    uint32_t count = read_u32(dbuf + 4);
    /* Pass 1: validate every chunk before touching mon_que.exe memory (atomic all-or-nothing) */
    DWORD pos = 8;
    BOOL ok = TRUE;
    for (uint32_t i = 0; i < count; i++) {
        if (8u > dlen - pos) { ok = FALSE; break; }
        uint32_t va  = read_u32(dbuf + pos);
        uint32_t len = read_u32(dbuf + pos + 4);
        pos += 8;
        if (len > dlen - pos || va < 0x400000u || va > 0x782000u || len > 0x782000u - va) {
            ok = FALSE;
            break;
        }
        pos += len;
    }
    /* Pass 2: apply validated chunks */
    if (ok) {
        pos = 8;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t va  = read_u32(dbuf + pos);
            uint32_t len = read_u32(dbuf + pos + 4);
            pos += 8;
            if (!patch_mem((uintptr_t)va, dbuf + pos, len)) {
                ok = FALSE;
                break;
            }
            pos += len;
        }
    }
    VirtualFree(dbuf, 0, MEM_RELEASE);
    return ok;
}

static BOOL ensure_patched_nscript(void) {
    char delta_path[MAX_PATH + 32];
    char out_path[MAX_PATH + 32];
    char orig_path[MAX_PATH + 32];
    join_path(delta_path, sizeof(delta_path), g_dll_dir[0] ? g_dll_dir : "dll", "mgq_nscript.delta");
    join_path(out_path,   sizeof(out_path),   g_dll_dir[0] ? g_dll_dir : "dll", "nsc.dat");
    join_path(orig_path,  sizeof(orig_path),  g_game_dir[0] ? g_game_dir : ".", "nscript.dat");

    DWORD dlen = 0;
    unsigned char *dbuf = read_whole_file(delta_path, &dlen);
    if (!dbuf || dlen < 24 || !eq_mem(dbuf, "MGQN", 4)) {
        if (dbuf) VirtualFree(dbuf, 0, MEM_RELEASE);
        return FALSE;
    }

    uint32_t orig_size = read_u32(dbuf + 4);
    uint32_t orig_crc  = read_u32(dbuf + 8);
    uint32_t out_size  = read_u32(dbuf + 12);
    uint32_t out_crc   = read_u32(dbuf + 16);
    uint32_t op_count  = read_u32(dbuf + 20);

    /* Fast path: reuse cached dll\nsc.dat if size and CRC32 already match */
    DWORD cached_len = 0;
    unsigned char *cached = read_whole_file(out_path, &cached_len);
    if (cached) {
        BOOL match = (cached_len == out_size && crc32_buf(cached, cached_len) == out_crc);
        VirtualFree(cached, 0, MEM_RELEASE);
        if (match) {
            VirtualFree(dbuf, 0, MEM_RELEASE);
            return TRUE;
        }
    }

    DWORD slen = 0;
    unsigned char *sbuf = read_whole_file(orig_path, &slen);
    if (!sbuf || slen != orig_size || crc32_buf(sbuf, slen) != orig_crc) {
        if (sbuf) VirtualFree(sbuf, 0, MEM_RELEASE);
        VirtualFree(dbuf, 0, MEM_RELEASE);
        return FALSE;
    }

    if (out_size == 0 || out_size > (64u * 1024u * 1024u)) {
        VirtualFree(sbuf, 0, MEM_RELEASE);
        VirtualFree(dbuf, 0, MEM_RELEASE);
        return FALSE;
    }

    unsigned char *obuf = (unsigned char *)VirtualAlloc(NULL, out_size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!obuf) {
        VirtualFree(sbuf, 0, MEM_RELEASE);
        VirtualFree(dbuf, 0, MEM_RELEASE);
        return FALSE;
    }

    DWORD dpos = 24;
    DWORD opos = 0;
    BOOL ok = TRUE;
    for (uint32_t i = 0; i < op_count; i++) {
        if (dpos >= dlen) { ok = FALSE; break; }
        unsigned char tag = dbuf[dpos++];
        if (tag == 0) {
            /* COPY from original nscript.dat */
            if (8u > dlen - dpos) { ok = FALSE; break; }
            uint32_t soff = read_u32(dbuf + dpos);
            uint32_t clen = read_u32(dbuf + dpos + 4);
            dpos += 8;
            if (soff > slen || clen > slen - soff || clen > out_size - opos) { ok = FALSE; break; }
            copy_mem(obuf + opos, sbuf + soff, clen);
            opos += clen;
        } else if (tag == 1) {
            /* INSERT literal bytes */
            if (4u > dlen - dpos) { ok = FALSE; break; }
            uint32_t ilen = read_u32(dbuf + dpos);
            dpos += 4;
            if (ilen > dlen - dpos || ilen > out_size - opos) { ok = FALSE; break; }
            copy_mem(obuf + opos, dbuf + dpos, ilen);
            dpos += ilen;
            opos += ilen;
        } else {
            ok = FALSE;
            break;
        }
    }

    if (ok && opos == out_size && crc32_buf(obuf, out_size) == out_crc) {
        ok = write_file_atomic(out_path, obuf, out_size);
    } else {
        ok = FALSE;
    }

    VirtualFree(obuf, 0, MEM_RELEASE);
    VirtualFree(sbuf, 0, MEM_RELEASE);
    VirtualFree(dbuf, 0, MEM_RELEASE);
    return ok;
}

static void patch_envdata_font(void) {
    char env_path[MAX_PATH + 32];
    join_path(env_path, sizeof(env_path), g_game_dir[0] ? g_game_dir : ".", "envdata");
    DWORD len = 0;
    unsigned char *buf = read_whole_file(env_path, &len);
    if (!buf) return;
    static const unsigned char jp_font[14] = {
        0x82, 0x6C, 0x82, 0x72, 0x81, 0x40, 0x83, 0x53, 0x83, 0x56, 0x83, 0x62, 0x83, 0x4E
    };
    static const unsigned char en_font[14] = {
        'M', 'S', ' ', 'G', 'o', 't', 'h', 'i', 'c', 0, 0, 0, 0, 0
    };
    if (len >= 0x1E && eq_mem(buf + 0x10, jp_font, 14)) {
        copy_mem(buf + 0x10, en_font, 14);
        write_file_atomic(env_path, buf, len);
    }
    VirtualFree(buf, 0, MEM_RELEASE);
}

static void apply_mgq_runtime_patch(void) {
    if (g_inited) return;
    g_inited = TRUE;

    /* Check if mon_que.exe is already patched on disk by apply_patch.py */
    const unsigned char *p_hook1 = (const unsigned char *)0x45FFE1u;
    const unsigned char *p_hook6 = (const unsigned char *)0x461E82u;
    if (p_hook1[0] == 0xE9) return;

    /* Verify unmodified RogueTranslations v1.1 signature bytes */
    static const unsigned char orig_hook1[9] = { 0x83, 0x3D, 0x84, 0x71, 0x67, 0x00, 0x00, 0x74, 0x78 };
    static const unsigned char orig_hook6[6] = { 0xFF, 0x15, 0x84, 0x83, 0x47, 0x00 };
    if (!eq_mem(p_hook1, orig_hook1, 9) || !eq_mem(p_hook6, orig_hook6, 6)) {
        return;
    }

    /* Build or verify cached dll\nsc.dat FIRST before patching EXE */
    if (!ensure_patched_nscript()) return;
    if (!apply_exe_delta()) return;

    /* Redirect the 3 "nscript.dat" literal slots (11 chars) to "dll\nsc.dat" (11 chars) */
    static const char redirected[12] = "dll\\nsc.dat";
    static const uintptr_t nsc_slots[3] = { 0x48432Cu, 0x484340u, 0x484350u };
    for (int i = 0; i < 3; i++) {
        if (eq_mem((const void *)nsc_slots[i], "nscript.dat", 12)) {
            patch_mem(nsc_slots[i], redirected, 12);
        }
    }

    patch_envdata_font();
}

/* =========================================================================
 * Exported nsogg2.dll interface (11 functions)
 * ========================================================================= */
__declspec(dllexport) int __cdecl Initialize(uintptr_t arg) {
    if (!ensure_real_nsogg2() || !p_Initialize) return 0;
    apply_mgq_runtime_patch();
    return p_Initialize(arg);
}

#define DEFINE_OGG_FWD(name) \
    __declspec(dllexport) __attribute__((naked)) void __cdecl name(void) { \
        __asm__ __volatile__( \
            "movl %0, %%eax\n\t" \
            "testl %%eax, %%eax\n\t" \
            "jz 1f\n\t" \
            "jmp *%%eax\n\t" \
            "1:\n\t" \
            "xorl %%eax, %%eax\n\t" \
            "ret\n\t" \
            : : "m"(p_##name) \
        ); \
    }

DEFINE_OGG_FWD(Finalize)
DEFINE_OGG_FWD(Open)
DEFINE_OGG_FWD(Close)
DEFINE_OGG_FWD(Play)
DEFINE_OGG_FWD(Play2)
DEFINE_OGG_FWD(IsPlaying)
DEFINE_OGG_FWD(Volume)
DEFINE_OGG_FWD(Fade)
DEFINE_OGG_FWD(OggInitialize)
DEFINE_OGG_FWD(OggFinalize)

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        g_hinst = hinst;
    }
    return TRUE;
}

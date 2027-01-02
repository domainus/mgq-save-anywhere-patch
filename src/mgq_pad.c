/*
 * mgq_pad.c (v4) — Graphics Scaler, Audio Controls, Rebindable Keys,
 *                  In-Game Tabbed Options Overlay & Console-Native XInput Controller
 *                  for Monster Girl Quest! Complete Trilogy (NScripter 800x600).
 *
 * Loaded automatically by patched mon_que.exe (Hook 6) after ShowWindow(hMainWnd).
 * Zero CRT dependencies (imports KERNEL32, USER32, GDI32, WINMM only; loads XInput & DSound dynamically).
 *
 * Features:
 *   - Graphics: Windowed, Borderless, Windowed Fullscreen, Native Fullscreen,
 *     Resolutions (800x600 through 2560x1440 + Fit Screen), Keep 4:3 / Stretch aspect,
 *     Smooth (HALFTONE) / Sharp (nearest) scaling, Resizable Window (WS_THICKFRAME),
 *     Always on Top, Screen Brightness (-40%..+40%), and FPS Counter.
 *     Zero-flicker GDI IAT hook (BitBlt / StretchBlt) + pixel-accurate mouse remapping.
 *   - Audio: Live Master, Music (BGM), and Sound Effects (SE) volume sliders, Mute All,
 *     and Mute When Unfocused via DirectSound COM vtable hooks + waveOutSetVolume scaling.
 *   - Controls: Rebindable keyboard bindings (Advance, Cancel/Menu, Fast Skip, Backlog Up/Down,
 *     Auto-Read, Hide Text Box, Quick-Save, Quick-Load, Fullscreen Toggle, Options Menu)
 *     plus Controller Layout (Xbox / Nintendo), Auto-Hide Cursor, Stick Speed, and Quick-Save Chord.
 *   - In-game canvas-rendered Tabbed Options Overlay (zero Win32 popups — Gamescope safe!),
 *     navigable by Mouse, Keyboard, and XInput Gamepad; open via F10, LB+RB, or Options button on Config.
 *   - Persistent configuration stored in mgq_options.ini beside mon_que.exe.
 */

#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <mmsystem.h>
#include <d3d9.h>
#include <GL/gl.h>
#include <stdint.h>

#ifndef GL_BGRA_EXT
#define GL_BGRA_EXT 0x80E1
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#ifndef D3DCREATE_NOWINDOWCHANGES
#define D3DCREATE_NOWINDOWCHANGES 0x00000800L
#endif

/* =========================================================================
 * Zero-CRT memory & string helpers
 * ========================================================================= */
static void zero_mem(void *p, size_t n) {
    unsigned char *b = (unsigned char *)p;
    while (n--) *b++ = 0;
}

static void copy_u32(uint32_t *dst, const uint32_t *src, int n) {
    for (int i = 0; i < n; i++) dst[i] = src[i];
}

static int next_pow2(int v) {
    int p = 1;
    while (p < v && p < 16384) p <<= 1;
    return p;
}

static BOOL str_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return FALSE;
    for (int i = 0; hay[i]; i++) {
        int j = 0;
        while (needle[j]) {
            char a = hay[i + j];
            char b = needle[j];
            if (!a) return FALSE;
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != b) break;
            j++;
        }
        if (!needle[j]) return TRUE;
    }
    return FALSE;
}

static int str_len(const char *s) {
    int n = 0;
    while (s && s[n]) n++;
    return n;
}

static char to_upper_ch(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

static BOOL str_eq_ci(const char *a, const char *b) {
    while (*a && *b) {
        if (to_upper_ch(*a) != to_upper_ch(*b)) return FALSE;
        a++; b++;
    }
    return (*a == 0 && *b == 0);
}

static void str_copy(char *dst, int cap, const char *src) {
    if (!dst || cap <= 0) return;
    int i = 0;
    if (src) {
        while (src[i] && i < cap - 1) { dst[i] = src[i]; i++; }
    }
    dst[i] = 0;
}

static void str_cat(char *dst, int cap, const char *src) {
    if (!dst || !src || cap <= 0) return;
    int len = str_len(dst);
    int i = 0;
    while (src[i] && len + i < cap - 1) { dst[len + i] = src[i]; i++; }
    dst[len + i] = 0;
}

static void int_to_str(int val, char *buf, int cap) {
    char tmp[16];
    int n = 0, neg = 0;
    unsigned int u;
    if (val < 0) { neg = 1; u = (unsigned int)(-val); }
    else { u = (unsigned int)val; }
    if (u == 0) tmp[n++] = '0';
    else { while (u > 0 && n < 14) { tmp[n++] = (char)('0' + (u % 10)); u /= 10; } }
    int pos = 0;
    if (neg && pos < cap - 1) buf[pos++] = '-';
    while (n > 0 && pos < cap - 1) buf[pos++] = tmp[--n];
    buf[pos] = 0;
}

static int str_to_int(const char *s) {
    if (!s) return 0;
    while (*s == ' ' || *s == '\t') s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') s++;
    int v = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s - '0');
        s++;
    }
    return neg ? -v : v;
}

static int clamp_i(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float fsqrt32(float x) {
    if (x <= 0.0f) return 0.0f;
    float r = x;
    __asm__("fsqrt" : "+t"(r));
    return r;
}

static int iabs32(int v) { return v < 0 ? -v : v; }

/* =========================================================================
 * NScripter (mon_que.exe, base 0x400000) memory & IAT addresses
 * ========================================================================= */
#define GAME_W 800
#define GAME_H 600

#define NS_BTN_COUNT_PTR  ((const volatile int *)0x0055F638)
#define NS_BTN_ID_ARR     ((const volatile int *)0x0062C538)
#define NS_BTN_X1_ARR     ((const volatile int *)0x0055E638)
#define NS_BTN_Y1_ARR     ((const volatile int *)0x0062B230)
#define NS_BTN_X2_ARR     ((const volatile int *)0x0062CD38)
#define NS_BTN_Y2_ARR     ((const volatile int *)0x00615E60)
#define NS_BTN_W_ARR      ((const volatile int *)0x005D5338)
#define NS_BTN_H_ARR      ((const volatile int *)0x0055EE38)
#define NS_IN_TEXTWAIT    ((const volatile int *)0x00631ED0)
#define NS_CTX_PTR        ((void *const *)0x0050CE6C)

#define IAT_BITBLT        ((void **)0x00478060)
#define IAT_STRETCHBLT    ((void **)0x00478074)
#define IAT_GETCURSORPOS  ((void **)0x00478380)
#define IAT_GETASYNCKEY   ((void **)0x004782C8)
#define IAT_WAVEOUTWRITE  ((void **)0x004783C4)

#define MAX_NAV_BTNS 128
#define SAFE_DIALOGUE_X 320
#define SAFE_DIALOGUE_Y 515

/* Custom GUI-thread messages posted by worker thread */
#define WM_MGQ_APPLY_DISPLAY (WM_APP + 41)
#define WM_MGQ_TOGGLE_MENU   (WM_APP + 42)
#define WM_MGQ_TOGGLE_FS     (WM_APP + 43)
#define WM_MGQ_PAD_MENU      (WM_APP + 44)
#define WM_MGQ_REDRAW        (WM_APP + 45)
#define WM_MGQ_APPLY_AUDIO   (WM_APP + 46)
#define WM_MGQ_RAW_MOUSE     (WM_APP + 47)
#define WM_MGQ_PAD_CAPTURED  (WM_APP + 48)
#define WM_MGQ_CONFIG_TAB    (WM_APP + 49)
#define MGQ_RESIZE_TIMER_ID 0x4D47512u
#define MGQ_CAPTURE_TIMER_ID 0x4D47511u

/* Unified XInput + Trigger button bitmask constants */
#define MGQ_PAD_START        0x00000010u
#define MGQ_PAD_BACK         0x00000020u
#define MGQ_PAD_L3           0x00000040u
#define MGQ_PAD_R3           0x00000080u
#define MGQ_PAD_LB           0x00000100u
#define MGQ_PAD_RB           0x00000200u
#define MGQ_PAD_A            0x00001000u
#define MGQ_PAD_B            0x00002000u
#define MGQ_PAD_X            0x00004000u
#define MGQ_PAD_Y            0x00008000u
#define MGQ_PAD_LT           0x00010000u
#define MGQ_PAD_RT           0x00020000u
#define MGQ_PAD_BINDABLE_MASK ( \
    MGQ_PAD_A | MGQ_PAD_B | MGQ_PAD_X | MGQ_PAD_Y | \
    MGQ_PAD_LB | MGQ_PAD_RB | MGQ_PAD_LT | MGQ_PAD_RT | \
    MGQ_PAD_START | MGQ_PAD_BACK | MGQ_PAD_L3 | MGQ_PAD_R3)

/* Pad menu action codes for WM_MGQ_PAD_MENU */
#define PM_UP      1
#define PM_DOWN    2
#define PM_LEFT    3
#define PM_RIGHT   4
#define PM_OK      5
#define PM_CANCEL  6
#define PM_PREVTAB 7
#define PM_NEXTTAB 8

/* =========================================================================
 * Options & Keybinding Definitions
 * ========================================================================= */
enum {
    ACT_ADVANCE = 0,
    ACT_CANCEL,
    ACT_SKIP,
    ACT_BACKLOG_UP,
    ACT_SCROLL_DN,
    ACT_AUTO,
    ACT_HIDE_BOX,
    ACT_QSAVE,
    ACT_QLOAD,
    ACT_FULLSCREEN,
    ACT_OPTIONS,
    ACT_COUNT
};

static const char *const ACTION_NAMES[ACT_COUNT] = {
    "Advance / Confirm",
    "Cancel / Menu",
    "Fast Skip (Hold)",
    "Backlog / Scroll Up",
    "Scroll Down",
    "Auto-Read Toggle",
    "Hide Text Window",
    "Quick-Save",
    "Quick-Load",
    "Toggle Fullscreen",
    "Configure Menu"
};

static const char *const ACTION_INI_KEYS[ACT_COUNT] = {
    "ADVANCE", "CANCEL", "SKIP", "BACKLOG_UP", "SCROLL_DN",
    "AUTO", "HIDE_BOX", "QSAVE", "QLOAD", "FULLSCREEN", "OPTIONS"
};

static const WORD DEFAULT_KEYS[ACT_COUNT] = {
    VK_RETURN,  /* Advance / Confirm */
    VK_ESCAPE,  /* Cancel / Menu */
    VK_CONTROL, /* Fast Skip (Hold) */
    VK_PRIOR,   /* Backlog / Scroll Up */
    VK_NEXT,    /* Scroll Down */
    'A',        /* Auto-Read Toggle */
    'H',        /* Hide Text Window */
    VK_F5,      /* Quick-Save */
    VK_F9,      /* Quick-Load */
    VK_F11,     /* Toggle Fullscreen */
    VK_F10      /* Options Menu */
};

/* Rebindable XInput controller actions */
enum {
    PACT_CONFIRM = 0,
    PACT_CANCEL,
    PACT_CONFIRM2,
    PACT_BACKLOG,
    PACT_HIDE_PGUP,
    PACT_AUTO_PGDN,
    PACT_SKIP,
    PACT_MOD_PREC,
    PACT_MENU,
    PACT_FULLSCREEN,
    PACT_COUNT
};

static const char *const PAD_ACT_NAMES[PACT_COUNT] = {
    "Confirm / Advance",
    "Cancel / Back",
    "Secondary Confirm",
    "Backlog",
    "Hide Box / Page Up",
    "Auto-Read / Page Down",
    "Fast Skip (Hold)",
    "Quick-Save Mod / Slow Stick",
    "System Menu",
    "Toggle Fullscreen"
};

static const char *const PAD_ACT_INI_KEYS[PACT_COUNT] = {
    "CONFIRM", "CANCEL", "CONFIRM2", "BACKLOG", "HIDE_PGUP",
    "AUTO_PGDN", "SKIP", "MOD_PREC", "MENU", "FULLSCREEN"
};

static const DWORD PAD_DEFAULT_XBOX[PACT_COUNT] = {
    MGQ_PAD_A,     /* Confirm / Advance */
    MGQ_PAD_B,     /* Cancel / Back */
    MGQ_PAD_X,     /* Secondary Confirm */
    MGQ_PAD_Y,     /* Backlog */
    MGQ_PAD_LB,    /* Hide Box / Page Up */
    MGQ_PAD_RB,    /* Auto-Read / Page Down */
    MGQ_PAD_RT,    /* Fast Skip (Hold) */
    MGQ_PAD_LT,    /* Quick-Save Mod / Slow Stick */
    MGQ_PAD_START, /* System Menu */
    MGQ_PAD_BACK   /* Toggle Fullscreen */
};

static const DWORD PAD_DEFAULT_NINTENDO[PACT_COUNT] = {
    MGQ_PAD_B,     /* Confirm / Advance */
    MGQ_PAD_A,     /* Cancel / Back */
    MGQ_PAD_X,     /* Secondary Confirm */
    MGQ_PAD_Y,     /* Backlog */
    MGQ_PAD_LB,    /* Hide Box / Page Up */
    MGQ_PAD_RB,    /* Auto-Read / Page Down */
    MGQ_PAD_RT,    /* Fast Skip (Hold) */
    MGQ_PAD_LT,    /* Quick-Save Mod / Slow Stick */
    MGQ_PAD_START, /* System Menu */
    MGQ_PAD_BACK   /* Toggle Fullscreen */
};

typedef struct { DWORD bit; const char *name; } PadBtnNameEntry;
static const PadBtnNameEntry PAD_BTN_NAMES[] = {
    { MGQ_PAD_A,     "A"     },
    { MGQ_PAD_B,     "B"     },
    { MGQ_PAD_X,     "X"     },
    { MGQ_PAD_Y,     "Y"     },
    { MGQ_PAD_LB,    "LB"    },
    { MGQ_PAD_RB,    "RB"    },
    { MGQ_PAD_LT,    "LT"    },
    { MGQ_PAD_RT,    "RT"    },
    { MGQ_PAD_START, "Start" },
    { MGQ_PAD_BACK,  "Back"  },
    { MGQ_PAD_L3,    "L3"    },
    { MGQ_PAD_R3,    "R3"    }
};
#define NUM_PAD_BTN_NAMES ((int)(sizeof(PAD_BTN_NAMES) / sizeof(PAD_BTN_NAMES[0])))

typedef struct {
    const char *label;
    int w, h;
} ResEntry;

static const ResEntry RESOLUTIONS[] = {
    { "800x600 (1x)",      800,  600 },
    { "1024x768 (4:3)",   1024,  768 },
    { "1200x900 (1.5x)",  1200,  900 },
    { "1280x720 (16:9)",  1280,  720 },
    { "1280x960 (4:3)",   1280,  960 },
    { "1440x1080 (4:3)",  1440, 1080 },
    { "1600x900 (16:9)",  1600,  900 },
    { "1600x1200 (2x)",   1600, 1200 },
    { "1920x1080 (16:9)", 1920, 1080 },
    { "1920x1440 (4:3)",  1920, 1440 },
    { "2560x1440 (16:9)", 2560, 1440 },
    { "Fit Screen",          0,    0 }
};
#define NUM_RESOLUTIONS ((int)(sizeof(RESOLUTIONS) / sizeof(RESOLUTIONS[0])))

static const char *const DISPLAY_MODES[] = {
    "Windowed", "Borderless", "Windowed Fullscreen", "Fullscreen"
};
#define NUM_DISPLAY_MODES 4

static const char *const ASPECT_MODES[] = { "Keep 4:3", "Stretch" };
static const char *const SCALE_FILTERS[] = { "Smooth", "Sharp" };
static const char *const PAD_PRESETS[] = { "Xbox (A=OK)", "Nintendo (B=OK)", "Custom" };
static const char *const STICK_SPEEDS[] = { "Slow (0.6x)", "Normal (1.0x)", "Fast (1.5x)", "Very Fast (2.0x)" };
static const float STICK_SPEED_MULT[] = { 0.6f, 1.0f, 1.5f, 2.0f };

typedef struct {
    /* Graphics */
    int display_mode;     /* 0=Windowed, 1=Borderless, 2=Windowed Fullscreen, 3=Fullscreen */
    int window_w, window_h; /* last manually resized client, zero for a preset */
    int resolution;       /* index in RESOLUTIONS */
    int aspect_mode;      /* 0=Keep 4:3, 1=Stretch */
    int scale_filter;     /* 0=Smooth, 1=Sharp */
    int resizable_window; /* 0/1 */
    int always_on_top;    /* 0/1 */
    int brightness;       /* -40..+40 step 10 */
    int oled_mode;        /* 0/1: map near-black scene pixels to black */
    int show_fps;         /* 0/1 */
    /* Audio */
    int master_vol;       /* 0..100 step 5 */
    int bgm_vol;          /* 0..100 step 5 */
    int se_vol;           /* 0..100 step 5 */
    int mute_all;         /* 0/1 */
    int mute_unfocused;   /* 0/1 */
    /* Controls */
    WORD  keys[ACT_COUNT];
    DWORD pad_btns[PACT_COUNT];
    /* Gameplay / Controller */
    int pad_layout;       /* 0=Xbox, 1=Nintendo (legacy sync + preset) */
    int auto_hide_cursor; /* 0/1 */
    int stick_speed;      /* 0..3 */
    int qsave_chord;      /* 0/1 */
} MgqOptions;

static MgqOptions g_opt;
static char g_ini_path[MAX_PATH];

/* Key name lookup for display & INI serialization */
typedef struct { WORD vk; const char *name; } KeyNameEntry;
static const KeyNameEntry SPECIAL_KEYS[] = {
    { VK_BACK, "Backspace" }, { VK_TAB, "Tab" }, { VK_RETURN, "Enter" },
    { VK_SHIFT, "Shift" }, { VK_CONTROL, "Ctrl" }, { VK_ESCAPE, "Esc" },
    { VK_SPACE, "Space" }, { VK_PRIOR, "PgUp" }, { VK_NEXT, "PgDn" },
    { VK_END, "End" }, { VK_HOME, "Home" }, { VK_LEFT, "Left" },
    { VK_UP, "Up" }, { VK_RIGHT, "Right" }, { VK_DOWN, "Down" },
    { VK_INSERT, "Ins" }, { VK_DELETE, "Del" },
    { VK_NUMPAD0, "Num0" }, { VK_NUMPAD1, "Num1" }, { VK_NUMPAD2, "Num2" },
    { VK_NUMPAD3, "Num3" }, { VK_NUMPAD4, "Num4" }, { VK_NUMPAD5, "Num5" },
    { VK_NUMPAD6, "Num6" }, { VK_NUMPAD7, "Num7" }, { VK_NUMPAD8, "Num8" },
    { VK_NUMPAD9, "Num9" }, { VK_MULTIPLY, "Num*" }, { VK_ADD, "Num+" },
    { VK_SUBTRACT, "Num-" }, { VK_DECIMAL, "Num." }, { VK_DIVIDE, "Num/" },
    { VK_F1, "F1" }, { VK_F2, "F2" }, { VK_F3, "F3" }, { VK_F4, "F4" },
    { VK_F5, "F5" }, { VK_F6, "F6" }, { VK_F7, "F7" }, { VK_F8, "F8" },
    { VK_F9, "F9" }, { VK_F10, "F10" }, { VK_F11, "F11" },
    { 0xBA, ";" }, { 0xBB, "=" }, { 0xBC, "," }, { 0xBD, "-" },
    { 0xBE, "." }, { 0xBF, "/" }, { 0xC0, "`" },
    { 0xDB, "[" }, { 0xDC, "\\" }, { 0xDD, "]" }, { 0xDE, "'" }
};
#define NUM_SPECIAL_KEYS ((int)(sizeof(SPECIAL_KEYS) / sizeof(SPECIAL_KEYS[0])))

static BOOL is_bindable_vk(WORD vk) {
    if (vk >= '0' && vk <= '9') return TRUE;
    if (vk >= 'A' && vk <= 'Z') return TRUE;
    for (int i = 0; i < NUM_SPECIAL_KEYS; i++) {
        if (SPECIAL_KEYS[i].vk == vk) return TRUE;
    }
    return FALSE;
}

static void vk_to_name(WORD vk, char *buf, int cap) {
    if (vk >= '0' && vk <= '9') { buf[0] = (char)vk; buf[1] = 0; return; }
    if (vk >= 'A' && vk <= 'Z') { buf[0] = (char)vk; buf[1] = 0; return; }
    for (int i = 0; i < NUM_SPECIAL_KEYS; i++) {
        if (SPECIAL_KEYS[i].vk == vk) { str_copy(buf, cap, SPECIAL_KEYS[i].name); return; }
    }
    str_copy(buf, cap, "None");
}

static WORD name_to_vk(const char *s) {
    if (!s || !s[0]) return 0;
    if (!s[1]) {
        char c = to_upper_ch(s[0]);
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z')) return (WORD)c;
    }
    for (int i = 0; i < NUM_SPECIAL_KEYS; i++) {
        if (str_eq_ci(s, SPECIAL_KEYS[i].name)) return SPECIAL_KEYS[i].vk;
    }
    return 0;
}

static BOOL is_bindable_pad_bit(DWORD bit) {
    if (bit == 0 || (bit & (bit - 1u)) != 0) return FALSE;
    return (bit & MGQ_PAD_BINDABLE_MASK) != 0;
}

static void pad_bit_to_name(DWORD bit, char *buf, int cap) {
    for (int i = 0; i < NUM_PAD_BTN_NAMES; i++) {
        if (PAD_BTN_NAMES[i].bit == bit) { str_copy(buf, cap, PAD_BTN_NAMES[i].name); return; }
    }
    str_copy(buf, cap, "None");
}

static DWORD name_to_pad_bit(const char *s) {
    if (!s || !s[0]) return 0;
    for (int i = 0; i < NUM_PAD_BTN_NAMES; i++) {
        if (str_eq_ci(s, PAD_BTN_NAMES[i].name)) return PAD_BTN_NAMES[i].bit;
    }
    return 0;
}

static void options_apply_pad_preset(int preset) {
    const DWORD *src = (preset == 1) ? PAD_DEFAULT_NINTENDO : PAD_DEFAULT_XBOX;
    for (int i = 0; i < PACT_COUNT; i++) g_opt.pad_btns[i] = src[i];
    g_opt.pad_layout = (preset == 1) ? 1 : 0;
}

static int current_pad_preset(void) {
    BOOL xbox = TRUE, nint = TRUE;
    for (int i = 0; i < PACT_COUNT; i++) {
        if (g_opt.pad_btns[i] != PAD_DEFAULT_XBOX[i]) xbox = FALSE;
        if (g_opt.pad_btns[i] != PAD_DEFAULT_NINTENDO[i]) nint = FALSE;
    }
    if (xbox) return 0;
    if (nint) return 1;
    return 2;
}

static void options_reset_controls(void) {
    for (int i = 0; i < ACT_COUNT; i++) g_opt.keys[i] = DEFAULT_KEYS[i];
}

static void options_reset_defaults(void) {
    g_opt.display_mode     = 0;
    g_opt.resolution       = 0;
    g_opt.window_w = g_opt.window_h = 0;
    g_opt.aspect_mode      = 0;
    g_opt.scale_filter     = 0;
    g_opt.resizable_window = 1;
    g_opt.always_on_top    = 0;
    g_opt.brightness       = 0;
    g_opt.oled_mode        = 0;
    g_opt.show_fps         = 0;
    g_opt.master_vol       = 100;
    g_opt.bgm_vol          = 100;
    g_opt.se_vol           = 100;
    g_opt.mute_all         = 0;
    g_opt.mute_unfocused   = 0;
    g_opt.pad_layout       = 0;
    g_opt.auto_hide_cursor = 1;
    g_opt.stick_speed      = 1;
    g_opt.qsave_chord      = 1;
    options_reset_controls();
    options_apply_pad_preset(0);
}

static void build_ini_path(void) {
    DWORD n = GetModuleFileNameA(NULL, g_ini_path, MAX_PATH - 20);
    if (n == 0) { str_copy(g_ini_path, MAX_PATH, "mgq_options.ini"); return; }
    int last_sep = -1;
    for (int i = 0; g_ini_path[i]; i++) {
        if (g_ini_path[i] == '\\' || g_ini_path[i] == '/') last_sep = i;
    }
    if (last_sep >= 0) g_ini_path[last_sep + 1] = 0;
    else g_ini_path[0] = 0;
    str_cat(g_ini_path, MAX_PATH, "mgq_options.ini");
}

static void options_save(void) {
    if (!g_ini_path[0]) build_ini_path();
    static char out[6144];
    out[0] = 0;
    char nb[32];

    str_cat(out, sizeof(out), "# Monster Girl Quest! Patch Options\r\n\r\n[Graphics]\r\n");
    #define EMIT_INT(k, v) do { str_cat(out, sizeof(out), k "="); int_to_str((v), nb, sizeof(nb)); str_cat(out, sizeof(out), nb); str_cat(out, sizeof(out), "\r\n"); } while (0)
    EMIT_INT("display_mode",     g_opt.display_mode);
    EMIT_INT("resolution",       g_opt.resolution);
    EMIT_INT("window_width",     g_opt.window_w);
    EMIT_INT("window_height",    g_opt.window_h);
    EMIT_INT("aspect_mode",      g_opt.aspect_mode);
    EMIT_INT("scale_filter",     g_opt.scale_filter);
    EMIT_INT("resizable_window", g_opt.resizable_window);
    EMIT_INT("always_on_top",    g_opt.always_on_top);
    EMIT_INT("brightness",       g_opt.brightness);
    EMIT_INT("oled_mode",        g_opt.oled_mode);
    EMIT_INT("show_fps",         g_opt.show_fps);

    str_cat(out, sizeof(out), "\r\n[Audio]\r\n");
    EMIT_INT("master_vol",       g_opt.master_vol);
    EMIT_INT("bgm_vol",          g_opt.bgm_vol);
    EMIT_INT("se_vol",           g_opt.se_vol);
    EMIT_INT("mute_all",         g_opt.mute_all);
    EMIT_INT("mute_unfocused",   g_opt.mute_unfocused);

    str_cat(out, sizeof(out), "\r\n[Gameplay]\r\n");
    EMIT_INT("pad_layout",       current_pad_preset() == 1 ? 1 : 0);
    EMIT_INT("auto_hide_cursor", g_opt.auto_hide_cursor);
    EMIT_INT("stick_speed",      g_opt.stick_speed);
    EMIT_INT("qsave_chord",      g_opt.qsave_chord);
    #undef EMIT_INT

    str_cat(out, sizeof(out), "\r\n[Controls]\r\n");
    for (int i = 0; i < ACT_COUNT; i++) {
        str_cat(out, sizeof(out), ACTION_INI_KEYS[i]);
        str_cat(out, sizeof(out), "=");
        vk_to_name(g_opt.keys[i], nb, sizeof(nb));
        str_cat(out, sizeof(out), nb);
        str_cat(out, sizeof(out), "\r\n");
    }

    str_cat(out, sizeof(out), "\r\n[Gamepad]\r\n");
    for (int i = 0; i < PACT_COUNT; i++) {
        str_cat(out, sizeof(out), PAD_ACT_INI_KEYS[i]);
        str_cat(out, sizeof(out), "=");
        pad_bit_to_name(g_opt.pad_btns[i], nb, sizeof(nb));
        str_cat(out, sizeof(out), nb);
        str_cat(out, sizeof(out), "\r\n");
    }

    char tmp_path[MAX_PATH + 8];
    str_copy(tmp_path, sizeof(tmp_path), g_ini_path);
    str_cat(tmp_path, sizeof(tmp_path), ".tmp");
    HANDLE hf = CreateFileA(tmp_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf != INVALID_HANDLE_VALUE) {
        DWORD len = (DWORD)str_len(out);
        DWORD wr = 0;
        BOOL ok = WriteFile(hf, out, len, &wr, NULL) && (wr == len);
        CloseHandle(hf);
        if (ok) {
            if (!MoveFileExA(tmp_path, g_ini_path, MOVEFILE_REPLACE_EXISTING)) {
                DeleteFileA(tmp_path);
            }
        } else {
            DeleteFileA(tmp_path);
        }
    }
}

static void options_load(void) {
    options_reset_defaults();
    if (!g_ini_path[0]) build_ini_path();
    HANDLE hf = CreateFileA(g_ini_path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) return;
    static char buf[6144];
    DWORD rd = 0;
    BOOL ok = ReadFile(hf, buf, sizeof(buf) - 1, &rd, NULL);
    CloseHandle(hf);
    if (!ok || rd == 0) return;
    buf[rd] = 0;

    BOOL has_gamepad = FALSE;
    unsigned int loaded_keys_mask = 0;
    unsigned int loaded_pad_mask = 0;
    char section[32];
    section[0] = 0;
    char *p = buf;
    while (*p) {
        char *line = p;
        while (*p && *p != '\r' && *p != '\n') p++;
        if (*p) { *p = 0; p++; while (*p == '\r' || *p == '\n') p++; }
        while (*line == ' ' || *line == '\t') line++;
        if (!*line || *line == '#' || *line == ';') continue;
        if (*line == '[') {
            char *end = line + 1;
            while (*end && *end != ']') end++;
            *end = 0;
            str_copy(section, sizeof(section), line + 1);
            continue;
        }
        char *eq = line;
        while (*eq && *eq != '=') eq++;
        if (!*eq) continue;
        *eq = 0;
        char *k = line;
        char *v = eq + 1;
        /* trim trailing spaces on k and leading/trailing spaces on v */
        int kl = str_len(k);
        while (kl > 0 && (k[kl - 1] == ' ' || k[kl - 1] == '\t')) k[--kl] = 0;
        while (*v == ' ' || *v == '\t') v++;
        int vl = str_len(v);
        while (vl > 0 && (v[vl - 1] == ' ' || v[vl - 1] == '\t')) v[--vl] = 0;

        if (str_eq_ci(section, "Controls")) {
            for (int i = 0; i < ACT_COUNT; i++) {
                if (str_eq_ci(k, ACTION_INI_KEYS[i])) {
                    WORD vk = name_to_vk(v);
                    if (vk && is_bindable_vk(vk)) {
                        int dup = -1;
                        for (int j = 0; j < ACT_COUNT; j++) {
                            if (j != i && g_opt.keys[j] == vk) { dup = j; break; }
                        }
                        if (dup < 0 || (loaded_keys_mask & (1u << dup)) == 0) {
                            if (dup >= 0) g_opt.keys[dup] = g_opt.keys[i];
                            g_opt.keys[i] = vk;
                            loaded_keys_mask |= (1u << i);
                        }
                    }
                    break;
                }
            }
        } else if (str_eq_ci(section, "Gamepad")) {
            for (int i = 0; i < PACT_COUNT; i++) {
                if (str_eq_ci(k, PAD_ACT_INI_KEYS[i])) {
                    DWORD bit = name_to_pad_bit(v);
                    if (is_bindable_pad_bit(bit)) {
                        int dup = -1;
                        for (int j = 0; j < PACT_COUNT; j++) {
                            if (j != i && g_opt.pad_btns[j] == bit) { dup = j; break; }
                        }
                        if (dup < 0 || (loaded_pad_mask & (1u << dup)) == 0) {
                            if (dup >= 0) g_opt.pad_btns[dup] = g_opt.pad_btns[i];
                            g_opt.pad_btns[i] = bit;
                            loaded_pad_mask |= (1u << i);
                            has_gamepad = TRUE;
                        }
                    }
                    break;
                }
            }
        } else {
            int iv = str_to_int(v);
            if      (str_eq_ci(k, "display_mode"))     g_opt.display_mode     = clamp_i(iv, 0, NUM_DISPLAY_MODES - 1);
            else if (str_eq_ci(k, "resolution"))       g_opt.resolution       = clamp_i(iv, 0, NUM_RESOLUTIONS - 1);
            else if (str_eq_ci(k, "window_width"))     g_opt.window_w = (iv >= 400 && iv <= 16384) ? iv : 0;
            else if (str_eq_ci(k, "window_height"))    g_opt.window_h = (iv >= 300 && iv <= 16384) ? iv : 0;
            else if (str_eq_ci(k, "aspect_mode"))      g_opt.aspect_mode      = clamp_i(iv, 0, 1);
            else if (str_eq_ci(k, "scale_filter"))     g_opt.scale_filter     = clamp_i(iv, 0, 1);
            else if (str_eq_ci(k, "resizable_window")) g_opt.resizable_window = iv ? 1 : 0;
            else if (str_eq_ci(k, "always_on_top"))    g_opt.always_on_top    = iv ? 1 : 0;
            else if (str_eq_ci(k, "brightness"))       g_opt.brightness       = clamp_i((iv / 10) * 10, -40, 40);
            else if (str_eq_ci(k, "oled_mode"))        g_opt.oled_mode        = iv ? 1 : 0;
            else if (str_eq_ci(k, "show_fps"))         g_opt.show_fps         = iv ? 1 : 0;
            else if (str_eq_ci(k, "master_vol"))       g_opt.master_vol       = clamp_i((iv / 5) * 5, 0, 100);
            else if (str_eq_ci(k, "bgm_vol"))          g_opt.bgm_vol          = clamp_i((iv / 5) * 5, 0, 100);
            else if (str_eq_ci(k, "se_vol"))           g_opt.se_vol           = clamp_i((iv / 5) * 5, 0, 100);
            else if (str_eq_ci(k, "mute_all"))         g_opt.mute_all         = iv ? 1 : 0;
            else if (str_eq_ci(k, "mute_unfocused"))   g_opt.mute_unfocused   = iv ? 1 : 0;
            else if (str_eq_ci(k, "pad_layout"))       g_opt.pad_layout       = clamp_i(iv, 0, 1);
            else if (str_eq_ci(k, "auto_hide_cursor")) g_opt.auto_hide_cursor = iv ? 1 : 0;
            else if (str_eq_ci(k, "stick_speed"))      g_opt.stick_speed      = clamp_i(iv, 0, 3);
            else if (str_eq_ci(k, "qsave_chord"))      g_opt.qsave_chord      = iv ? 1 : 0;
        }
    }
    if (!has_gamepad && g_opt.pad_layout == 1) {
        options_apply_pad_preset(1);
    }
}

/* =========================================================================
 * Audio Scaling (DirectSound COM vtable hooks + waveOut PCM scaling)
 * ========================================================================= */
/* Perceptual millibel table: round(2000 * log10(pct / 100.0)) for pct 0..100 */
static const short PCT_TO_MB[101] = {
    -10000, -4000, -3398, -3046, -2796, -2602, -2444, -2310, -2194, -2092,
     -2000, -1917, -1842, -1772, -1708, -1648, -1592, -1539, -1489, -1442,
     -1398, -1356, -1315, -1277, -1240, -1204, -1170, -1137, -1106, -1075,
     -1046, -1017,  -990,  -963,  -937,  -912,  -887,  -864,  -840,  -818,
      -796,  -774,  -754,  -733,  -713,  -694,  -674,  -656,  -638,  -620,
      -602,  -585,  -568,  -551,  -535,  -519,  -504,  -488,  -473,  -458,
      -444,  -429,  -415,  -401,  -388,  -374,  -361,  -348,  -335,  -322,
      -310,  -297,  -285,  -273,  -262,  -250,  -238,  -227,  -216,  -205,
      -194,  -183,  -172,  -162,  -151,  -141,  -131,  -121,  -111,  -101,
       -92,   -82,   -72,   -63,   -54,   -45,   -35,   -26,   -17,    -9,
         0
};

#define MAX_DS_BUFS 128
#define MAX_WO_HANDLES 8
typedef struct {
    void *buf;
    int   is_bgm;
    LONG  raw_vol;
} DsBufEntry;

typedef struct {
    HWAVEOUT hwo;
    DWORD    last_vol;
    BOOL     has_vol;
} WoEntry;

static CRITICAL_SECTION g_audio_cs;
static DsBufEntry g_ds_bufs[MAX_DS_BUFS];
static WoEntry g_wo_handles[MAX_WO_HANDLES];
static volatile LONG g_unfocused_muted = 0;

typedef HRESULT (WINAPI *PFN_DSCreate)(const void *guid, void **ppDS, void *outer);
typedef HRESULT (WINAPI *PFN_DSSetCoop)(void *self, HWND hwnd, DWORD level);
typedef HRESULT (WINAPI *PFN_DSCreateBuf)(void *self, const void *desc, void **ppBuf, void *outer);
typedef ULONG   (WINAPI *PFN_COMAddRef)(void *self);
typedef ULONG   (WINAPI *PFN_COMRelease)(void *self);
typedef HRESULT (WINAPI *PFN_DSBufGetCaps)(void *self, void *caps);
typedef HRESULT (WINAPI *PFN_DSBufPlay)(void *self, DWORD r1, DWORD prio, DWORD flags);
typedef HRESULT (WINAPI *PFN_DSBufSetVol)(void *self, LONG vol);

static PFN_DSCreateBuf g_orig_ds_create_buf = NULL;
static PFN_COMRelease  g_orig_dsb_release   = NULL;
static PFN_DSBufPlay   g_orig_dsb_play      = NULL;
static PFN_DSBufSetVol g_orig_dsb_setvol    = NULL;

static ULONG WINAPI hook_dsb_release(void *self);

static BOOL addr_in_module(void *addr, const char *mod_name) {
    /* Resolve exact owning module from code address so dll\nsogg2.dll proxy never masks .\nsogg2.dll */
    HMODULE hm = NULL;
    if (!GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            (LPCSTR)addr, &hm) || !hm) {
        return FALSE;
    }
    char path[MAX_PATH];
    DWORD n = GetModuleFileNameA(hm, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return FALSE;
    const char *base = path;
    for (DWORD i = 0; i < n; i++) {
        if (path[i] == '\\' || path[i] == '/') base = path + i + 1;
    }
    return str_eq_ci(base, mod_name);
}

static int effective_audio_pct(int is_bgm) {
    if (g_opt.mute_all || InterlockedCompareExchange(&g_unfocused_muted, 0, 0) != 0) return 0;
    int ch = is_bgm ? g_opt.bgm_vol : g_opt.se_vol;
    return clamp_i((g_opt.master_vol * ch + 50) / 100, 0, 100);
}

static LONG compute_ds_vol(LONG raw_vol, int is_bgm) {
    int pct = effective_audio_pct(is_bgm);
    if (pct <= 0) return -10000;
    LONG v = raw_vol + (LONG)PCT_TO_MB[pct];
    if (v < -10000) v = -10000;
    if (v > 0) v = 0;
    return v;
}

static BOOL is_primary_ds_buf(void *buf) {
    if (!buf) return TRUE;
    void **vt = *(void ***)buf;
    PFN_DSBufGetCaps pGetCaps = (PFN_DSBufGetCaps)vt[3];
    if (!pGetCaps) return FALSE;
    DWORD caps[5]; /* DSBCAPS (20 bytes): dwSize, dwFlags, ... */
    zero_mem(caps, sizeof(caps));
    caps[0] = 20;
    if (pGetCaps(buf, caps) != S_OK) return FALSE;
    return (caps[1] & 1u) != 0; /* DSBCAPS_PRIMARYBUFFER */
}

static DWORD compute_waveout_vol(void) {
    /* mon_que.exe only uses waveOutWrite for custom MP3 BGM playback */
    int pct = effective_audio_pct(1);
    DWORD v = (DWORD)((pct * 65535 + 50) / 100);
    if (v > 0xFFFFu) v = 0xFFFFu;
    return v | (v << 16);
}

static BOOL wo_track_and_need_vol(HWAVEOUT hwo, DWORD want_vol) {
    if (!hwo) return FALSE;
    BOOL need = TRUE;
    EnterCriticalSection(&g_audio_cs);
    int free_i = -1;
    for (int i = 0; i < MAX_WO_HANDLES; i++) {
        if (g_wo_handles[i].hwo == hwo) {
            need = (!g_wo_handles[i].has_vol || g_wo_handles[i].last_vol != want_vol);
            LeaveCriticalSection(&g_audio_cs);
            return need;
        }
        if (!g_wo_handles[i].hwo && free_i < 0) free_i = i;
    }
    if (free_i < 0) {
        /* Evict oldest entry (slot 0) so long sessions never drop tracking */
        for (int i = 1; i < MAX_WO_HANDLES; i++) g_wo_handles[i - 1] = g_wo_handles[i];
        free_i = MAX_WO_HANDLES - 1;
    }
    g_wo_handles[free_i].hwo = hwo;
    g_wo_handles[free_i].last_vol = 0;
    g_wo_handles[free_i].has_vol = FALSE;
    LeaveCriticalSection(&g_audio_cs);
    return TRUE;
}

static void wo_set_cached_vol(HWAVEOUT hwo, DWORD vol) {
    EnterCriticalSection(&g_audio_cs);
    for (int i = 0; i < MAX_WO_HANDLES; i++) {
        if (g_wo_handles[i].hwo == hwo) {
            g_wo_handles[i].last_vol = vol;
            g_wo_handles[i].has_vol = TRUE;
            break;
        }
    }
    LeaveCriticalSection(&g_audio_cs);
}

static void ds_track_buf(void *buf, int is_bgm) {
    if (!buf) return;
    EnterCriticalSection(&g_audio_cs);
    int free_i = -1;
    for (int i = 0; i < MAX_DS_BUFS; i++) {
        if (g_ds_bufs[i].buf == buf) {
            if (is_bgm) g_ds_bufs[i].is_bgm = 1;
            LeaveCriticalSection(&g_audio_cs);
            return;
        }
        if (!g_ds_bufs[i].buf && free_i < 0) free_i = i;
    }
    if (free_i >= 0) {
        g_ds_bufs[free_i].buf = buf;
        g_ds_bufs[free_i].is_bgm = is_bgm;
        g_ds_bufs[free_i].raw_vol = 0;
    }
    LeaveCriticalSection(&g_audio_cs);
}

static void audio_apply_live(void) {
    /* Apply live volume to tracked DirectSound buffers with AddRef protection against concurrent Release */
    if (g_orig_dsb_setvol && g_orig_dsb_release) {
        void *ptrs[MAX_DS_BUFS];
        LONG vols[MAX_DS_BUFS];
        int count = 0;
        EnterCriticalSection(&g_audio_cs);
        for (int i = 0; i < MAX_DS_BUFS; i++) {
            if (g_ds_bufs[i].buf) {
                void *b = g_ds_bufs[i].buf;
                void **vt = *(void ***)b;
                PFN_COMAddRef pAddRef = (PFN_COMAddRef)vt[1];
                pAddRef(b);
                ptrs[count] = b;
                vols[count] = compute_ds_vol(g_ds_bufs[i].raw_vol, g_ds_bufs[i].is_bgm);
                count++;
            }
        }
        LeaveCriticalSection(&g_audio_cs);
        for (int i = 0; i < count; i++) {
            g_orig_dsb_setvol(ptrs[i], vols[i]);
            hook_dsb_release(ptrs[i]);
        }
    }
    /* Apply live volume to any tracked waveOut handles non-destructively */
    HWAVEOUT wos[MAX_WO_HANDLES];
    int wcount = 0;
    EnterCriticalSection(&g_audio_cs);
    for (int i = 0; i < MAX_WO_HANDLES; i++) {
        if (g_wo_handles[i].hwo) wos[wcount++] = g_wo_handles[i].hwo;
    }
    LeaveCriticalSection(&g_audio_cs);
    DWORD wv = compute_waveout_vol();
    for (int i = 0; i < wcount; i++) {
        if (waveOutSetVolume(wos[i], wv) == MMSYSERR_NOERROR) {
            wo_set_cached_vol(wos[i], wv);
        } else {
            EnterCriticalSection(&g_audio_cs);
            for (int j = 0; j < MAX_WO_HANDLES; j++) {
                if (g_wo_handles[j].hwo == wos[i]) {
                    g_wo_handles[j].hwo = NULL;
                    g_wo_handles[j].has_vol = FALSE;
                    break;
                }
            }
            LeaveCriticalSection(&g_audio_cs);
        }
    }
}

static HRESULT WINAPI hook_ds_create_buf(void *self, const void *desc, void **ppBuf, void *outer) {
    void *ret_addr = __builtin_return_address(0);
    DWORD flags = desc ? ((const DWORD *)desc)[1] : 0;
    BOOL is_primary = ((flags & 1u) != 0);
    HRESULT hr;
    /* Ensure secondary buffers have DSBCAPS_CTRLVOLUME (0x80) so SetVolume works */
    if (desc && !is_primary && (flags & 0x00000080u) == 0) {
        DWORD sz = ((const DWORD *)desc)[0];
        if (sz >= 20 && sz <= 36) {
            DWORD mod_desc[9];
            zero_mem(mod_desc, sizeof(mod_desc));
            for (DWORD i = 0; i < sz; i++) {
                ((unsigned char *)mod_desc)[i] = ((const unsigned char *)desc)[i];
            }
            mod_desc[1] |= 0x00000080u;
            hr = g_orig_ds_create_buf(self, mod_desc, ppBuf, outer);
            if (hr != S_OK) {
                hr = g_orig_ds_create_buf(self, desc, ppBuf, outer);
            }
        } else {
            hr = g_orig_ds_create_buf(self, desc, ppBuf, outer);
        }
    } else {
        hr = g_orig_ds_create_buf(self, desc, ppBuf, outer);
    }
    if (hr == S_OK && ppBuf && *ppBuf && !is_primary) {
        int is_bgm = addr_in_module(ret_addr, "nsogg2.dll") ? 1 : 0;
        ds_track_buf(*ppBuf, is_bgm);
        if (g_orig_dsb_setvol) {
            g_orig_dsb_setvol(*ppBuf, compute_ds_vol(0, is_bgm));
        }
    }
    return hr;
}

static ULONG WINAPI hook_dsb_release(void *self) {
    if (!self) return 0;
    EnterCriticalSection(&g_audio_cs);
    /* Probe refcount via AddRef so final 1->0 DirectSound destruction runs outside g_audio_cs */
    void **vt = *(void ***)self;
    PFN_COMAddRef pAddRef = (PFN_COMAddRef)vt[1];
    ULONG probe = pAddRef(self);
    g_orig_dsb_release(self);
    if (probe <= 2) {
        for (int i = 0; i < MAX_DS_BUFS; i++) {
            if (g_ds_bufs[i].buf == self) { g_ds_bufs[i].buf = NULL; break; }
        }
        LeaveCriticalSection(&g_audio_cs);
        return g_orig_dsb_release(self);
    }
    ULONG rc = g_orig_dsb_release(self);
    if (rc == 0) {
        for (int i = 0; i < MAX_DS_BUFS; i++) {
            if (g_ds_bufs[i].buf == self) { g_ds_bufs[i].buf = NULL; break; }
        }
    }
    LeaveCriticalSection(&g_audio_cs);
    return rc;
}

static HRESULT WINAPI hook_dsb_play(void *self, DWORD r1, DWORD prio, DWORD flags) {
    /* Only OGG BGM streams from nsogg2.dll belong on the BGM channel; looping SE from mon_que.exe stays on SE */
    void *ret_addr = __builtin_return_address(0);
    int is_bgm = addr_in_module(ret_addr, "nsogg2.dll") ? 1 : 0;
    LONG raw_v = 0;
    BOOL found = FALSE;
    EnterCriticalSection(&g_audio_cs);
    for (int i = 0; i < MAX_DS_BUFS; i++) {
        if (g_ds_bufs[i].buf == self) {
            if (is_bgm) g_ds_bufs[i].is_bgm = 1;
            else is_bgm = g_ds_bufs[i].is_bgm;
            raw_v = g_ds_bufs[i].raw_vol;
            found = TRUE;
            break;
        }
    }
    LeaveCriticalSection(&g_audio_cs);
    if (!found) {
        if (is_primary_ds_buf(self)) {
            return g_orig_dsb_play(self, r1, prio, flags);
        }
        ds_track_buf(self, is_bgm);
    }
    if (g_orig_dsb_setvol) {
        g_orig_dsb_setvol(self, compute_ds_vol(raw_v, is_bgm));
    }
    return g_orig_dsb_play(self, r1, prio, flags);
}

static HRESULT WINAPI hook_dsb_setvol(void *self, LONG vol) {
    void *ret_addr = __builtin_return_address(0);
    int caller_bgm = addr_in_module(ret_addr, "nsogg2.dll") ? 1 : 0;
    int is_bgm = caller_bgm;
    BOOL found = FALSE;
    EnterCriticalSection(&g_audio_cs);
    for (int i = 0; i < MAX_DS_BUFS; i++) {
        if (g_ds_bufs[i].buf == self) {
            g_ds_bufs[i].raw_vol = vol;
            if (caller_bgm) g_ds_bufs[i].is_bgm = 1;
            is_bgm = g_ds_bufs[i].is_bgm;
            found = TRUE;
            break;
        }
    }
    LeaveCriticalSection(&g_audio_cs);
    if (!found) {
        if (is_primary_ds_buf(self)) {
            return g_orig_dsb_setvol(self, vol);
        }
        ds_track_buf(self, is_bgm);
        EnterCriticalSection(&g_audio_cs);
        for (int i = 0; i < MAX_DS_BUFS; i++) {
            if (g_ds_bufs[i].buf == self) { g_ds_bufs[i].raw_vol = vol; break; }
        }
        LeaveCriticalSection(&g_audio_cs);
    }
    return g_orig_dsb_setvol(self, compute_ds_vol(vol, is_bgm));
}

static BOOL patch_ptr(void **slot, void *new_fn, void **orig_out) {
    if (!slot || !new_fn) return FALSE;
    DWORD old_prot = 0;
    if (!VirtualProtect(slot, sizeof(void *), PAGE_EXECUTE_READWRITE, &old_prot)) return FALSE;
    if (orig_out && !*orig_out) *orig_out = *slot;
    *slot = new_fn;
    VirtualProtect(slot, sizeof(void *), old_prot, &old_prot);
    return TRUE;
}

static void install_dsound_hooks(HWND hwnd) {
    HMODULE hds = GetModuleHandleA("dsound.dll");
    if (!hds) hds = LoadLibraryA("dsound.dll");
    if (!hds) return;
    PFN_DSCreate pCreate = (PFN_DSCreate)(void *)GetProcAddress(hds, "DirectSoundCreate");
    if (!pCreate) return;

    void *pDS = NULL;
    if (pCreate(NULL, &pDS, NULL) != S_OK || !pDS) return;
    void **ds_vt = *(void ***)pDS;
    PFN_DSSetCoop pSetCoop = (PFN_DSSetCoop)ds_vt[6];
    PFN_DSCreateBuf pCreateBuf = (PFN_DSCreateBuf)ds_vt[3];
    PFN_COMRelease pDSRel = (PFN_COMRelease)ds_vt[2];
    pSetCoop(pDS, hwnd, 1 /* DSSCL_NORMAL */);

    WAVEFORMATEX wfx;
    zero_mem(&wfx, sizeof(wfx));
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 1;
    wfx.nSamplesPerSec = 22050;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 2;
    wfx.nAvgBytesPerSec = 44100;

    DWORD desc[5]; /* DSBUFFERDESC (20 bytes) */
    desc[0] = 20;
    desc[1] = 0x00000080u; /* DSBCAPS_CTRLVOLUME */
    desc[2] = 1024;
    desc[3] = 0;
    desc[4] = (DWORD)(uintptr_t)&wfx;

    void *pBuf = NULL;
    if (pCreateBuf(pDS, desc, &pBuf, NULL) == S_OK && pBuf) {
        void **buf_vt = *(void ***)pBuf;
        PFN_COMRelease pBufRel = (PFN_COMRelease)buf_vt[2];
        patch_ptr(&ds_vt[3],  (void *)hook_ds_create_buf, (void **)&g_orig_ds_create_buf);
        patch_ptr(&buf_vt[2], (void *)hook_dsb_release,   (void **)&g_orig_dsb_release);
        patch_ptr(&buf_vt[12],(void *)hook_dsb_play,      (void **)&g_orig_dsb_play);
        patch_ptr(&buf_vt[15],(void *)hook_dsb_setvol,    (void **)&g_orig_dsb_setvol);
        if (g_orig_dsb_release) g_orig_dsb_release(pBuf);
        else if (pBufRel) pBufRel(pBuf);
    }
    pDSRel(pDS);
}

typedef MMRESULT (WINAPI *PFN_WaveOutWrite)(HWAVEOUT, LPWAVEHDR, UINT);
static PFN_WaveOutWrite g_orig_wave_out_write = NULL;

static MMRESULT WINAPI hook_waveOutWrite(HWAVEOUT hwo, LPWAVEHDR pwh, UINT cbwh) {
    if (hwo) {
        DWORD wv = compute_waveout_vol();
        if (wo_track_and_need_vol(hwo, wv)) {
            if (waveOutSetVolume(hwo, wv) == MMSYSERR_NOERROR) {
                wo_set_cached_vol(hwo, wv);
            }
        }
    }
    return g_orig_wave_out_write(hwo, pwh, cbwh);
}

/* =========================================================================
 * Global State, Scaling, Display Mode & Overlay UI
 * ========================================================================= */
static volatile LONG g_initialized = 0;
static volatile LONG g_stop = 0;
static volatile LONG g_hide_cursor = 0;
static volatile LONG g_synth_cx = -10000;
static volatile LONG g_synth_cy = -10000;
static volatile LONG g_synth_tick = 0;
static WNDPROC g_orig_wndproc = NULL;
static HWND g_main_hwnd = NULL;
static HANDLE g_thread = NULL;

static LONG g_orig_style = 0;
static LONG g_orig_exstyle = 0;
static BOOL g_native_fs = FALSE;
static int g_last_win_mode = 0;
static BOOL g_bars_dirty = TRUE;
static BOOL g_resize_pending, g_applying_display, g_save_size, g_sizing;

/* Offscreen 800x600 top-down DIBSection mirror + compose buffer (GUI thread only) */
static HDC g_frame_dc = NULL;
static HBITMAP g_frame_bmp = NULL;
static uint32_t *g_frame_bits = NULL;
static HDC g_comp_dc = NULL;
static HBITMAP g_comp_bmp = NULL;
static uint32_t *g_comp_bits = NULL;
static HFONT g_font_header = NULL;
static HFONT g_font_tab = NULL;
static HFONT g_font_ui = NULL;
static HFONT g_font_ui_sm = NULL;
static HFONT g_font_small = NULL;

/* FPS counter tracking */
static DWORD g_fps_last_tick = 0;
static int g_fps_frames = 0;
static int g_fps_value = 60;

/* Native MGQ Configure UI state (GUI thread only, read via atomics from pad thread) */
static volatile LONG g_menu_open = 0;
static volatile LONG g_on_config_atomic = 0;
static volatile LONG g_capturing_key = 0;
static volatile LONG g_capturing_pad = 0;
static volatile LONG g_capture_pad_gen = 0;
static int g_menu_tab = 0;     /* 0=Graphics, 1=Audio, 2=Keys, 3=Gamepad, 4=Gameplay */
static int g_menu_row = 0;
static BOOL g_menu_from_config = FALSE;
static int g_capture_act = 0;
static int g_capture_pad_act = 0;
static DWORD g_capture_deadline = 0;
static int g_capture_last_secs = 0;
static volatile LONG g_suppress_repeat_vk = 0;
static BOOL g_eat_next_char = FALSE;
static BOOL g_eat_lbuttonup = FALSE;
static BOOL g_eat_rbuttonup = FALSE;
static BOOL g_dragging_slider = FALSE;
static int g_last_hover_sx = -10000;
static int g_last_hover_sy = -10000;
static BOOL g_on_config_screen = FALSE;
static int g_hover_tab = -1;
static BOOL g_hover_return = FALSE;

/* Native MGQ Configure geometry in 800x600 canvas space (pixel-locked to system/configback.jpg) */
#define MGQ_RED           RGB(237, 27, 36)
#define MGQ_RED_HOVER     RGB(255, 82, 82)
#define MGQ_RED_DIM       RGB(128, 22, 28)
#define MGQ_RED_MUTED     RGB(72, 16, 20)
#define MGQ_RED_ROW_SEP   RGB(46, 10, 14)
#define MGQ_RED_TINT      RGB(30, 5, 8)
#define MGQ_TAB_HOVER_BG  RGB(18, 4, 6)

#define CFG_TAB_Y1        15
#define CFG_TAB_Y2        43
#define CFG_ROW_X1        28
#define CFG_ROW_X2        772
#define CFG_SLIDER_X1     420
#define CFG_SLIDER_X2     676
#define CFG_CHOICE_X1     468
#define CFG_CHOICE_X2     756
#define CFG_RET_X1        16
#define CFG_RET_Y1        552
#define CFG_RET_X2        124
#define CFG_RET_Y2        590
#define OPT_TAB_COUNT     5

static BOOL get_tab_rect(BOOL include_game_tab, int idx, int *x1, int *y1, int *x2, int *y2) {
    int count = include_game_tab ? (OPT_TAB_COUNT + 1) : OPT_TAB_COUNT;
    if (idx < 0 || idx >= count) return FALSE;
    int start_x = include_game_tab ? 166 : 186;
    int tab_w   = include_game_tab ? 98  : 114;
    int gap     = include_game_tab ? 5   : 6;
    int tx1 = start_x + idx * (tab_w + gap);
    if (x1) *x1 = tx1;
    if (y1) *y1 = CFG_TAB_Y1;
    if (x2) *x2 = tx1 + tab_w;
    if (y2) *y2 = CFG_TAB_Y2;
    return TRUE;
}

static int hit_test_tab(BOOL include_game_tab, int gx, int gy) {
    if (gy < CFG_TAB_Y1 - 2 || gy > CFG_TAB_Y2 + 2) return -1;
    int count = include_game_tab ? (OPT_TAB_COUNT + 1) : OPT_TAB_COUNT;
    for (int i = 0; i < count; i++) {
        int x1, y1, x2, y2;
        get_tab_rect(include_game_tab, i, &x1, &y1, &x2, &y2);
        if (gx >= x1 && gx <= x2) return i;
    }
    return -1;
}

static BOOL is_in_return_btn(int gx, int gy) {
    return (gx >= CFG_RET_X1 && gx <= CFG_RET_X2 && gy >= CFG_RET_Y1 && gy <= CFG_RET_Y2);
}

static void get_list_geom(int tab, int *out_y1, int *out_row_h) {
    switch (tab) {
        case 0: *out_y1 = 64; *out_row_h = 44; break; /* 9 rows */
        case 1: *out_y1 = 72; *out_row_h = 54; break; /* 5 rows */
        case 2: *out_y1 = 60; *out_row_h = 34; break; /* 12 rows */
        case 3: *out_y1 = 60; *out_row_h = 34; break; /* 12 rows */
        case 4: *out_y1 = 72; *out_row_h = 54; break; /* 4 rows */
        default: *out_y1 = 64; *out_row_h = 40; break;
    }
}

static int tab_row_count(int tab) {
    switch (tab) {
        case 0: return 9;              /* Graphics */
        case 1: return 5;              /* Audio */
        case 2: return ACT_COUNT + 1;  /* 11 keys + Reset Keys */
        case 3: return PACT_COUNT + 2; /* Preset + 10 pad buttons + Reset Gamepad */
        case 4: return 4;              /* 3 Gameplay + Reset All */
        default: return 0;
    }
}

/* Forward declarations */
typedef BOOL  (WINAPI *PFN_BitBlt)(HDC, int, int, int, int, HDC, int, int, DWORD);
typedef BOOL  (WINAPI *PFN_StretchBlt)(HDC, int, int, int, int, HDC, int, int, int, int, DWORD);
typedef BOOL  (WINAPI *PFN_GetCursorPos)(LPPOINT);
typedef SHORT (WINAPI *PFN_GetAsyncKeyState)(int);

static PFN_BitBlt           g_orig_bitblt       = NULL;
static PFN_StretchBlt       g_orig_stretchblt   = NULL;
static PFN_GetCursorPos     g_orig_getcursorpos = NULL;
static PFN_GetAsyncKeyState g_orig_getasynckey  = NULL;

static void send_key(WORD vk, BOOL down);
static void tap_key(WORD vk);
static BOOL ns_is_native_fs(void);
static BOOL set_native_fullscreen(HWND hwnd, BOOL enable);
static void send_mouse_btn(DWORD flag);
static void send_mouse_wheel(int delta);
static void click_game_xy(HWND main_hwnd, DWORD my_pid, int gx, int gy);
static void advance_dialogue(HWND main_hwnd, DWORD my_pid);
static void present_to_window(HWND hwnd, HDC target_dc);
static void apply_display_mode(HWND hwnd, BOOL force);
static BOOL mgq_gpu_present(HWND parent, const uint32_t *bits, int cw, int ch, int ox, int oy, int ow, int oh, int smooth);
static void mgq_gpu_hide(void);
static void mgq_gpu_shutdown(void);

/* Compute active 800x600 viewport rectangle inside hwnd's current client rect */
static BOOL get_present_rect(HWND hwnd, int *ox, int *oy, int *ow, int *oh, int *out_cw, int *out_ch) {
    RECT rc;
    if (!hwnd || !GetClientRect(hwnd, &rc)) return FALSE;
    int cw = rc.right - rc.left;
    int ch = rc.bottom - rc.top;
    if (cw <= 0 || ch <= 0) return FALSE;
    if (out_cw) *out_cw = cw;
    if (out_ch) *out_ch = ch;
    if (g_opt.aspect_mode == 0) {
        /* Keep 4:3 */
        int dw, dh;
        if (cw * GAME_H <= ch * GAME_W) {
            dw = cw;
            dh = (cw * GAME_H) / GAME_W;
        } else {
            dh = ch;
            dw = (ch * GAME_W) / GAME_H;
        }
        *ox = (cw - dw) / 2;
        *oy = (ch - dh) / 2;
        *ow = dw;
        *oh = dh;
    } else {
        *ox = 0; *oy = 0; *ow = cw; *oh = ch;
    }
    return TRUE;
}

static BOOL client_to_game_xy(HWND hwnd, int cx, int cy, int *gx, int *gy) {
    int ox, oy, ow, oh, cw, ch;
    if (!get_present_rect(hwnd, &ox, &oy, &ow, &oh, &cw, &ch) || ow <= 0 || oh <= 0) {
        *gx = cx; *gy = cy; return FALSE;
    }
    int x = ((cx - ox) * GAME_W) / ow;
    int y = ((cy - oy) * GAME_H) / oh;
    *gx = clamp_i(x, 0, GAME_W - 1);
    *gy = clamp_i(y, 0, GAME_H - 1);
    return cx >= ox && cx < ox + ow && cy >= oy && cy < oy + oh;
}

static void game_to_client_xy(HWND hwnd, int gx, int gy, int *cx, int *cy) {
    int ox, oy, ow, oh, cw, ch;
    if (!get_present_rect(hwnd, &ox, &oy, &ow, &oh, &cw, &ch) || ow <= 0 || oh <= 0) {
        *cx = gx; *cy = gy; return;
    }
    *cx = ox + (clamp_i(gx, 0, GAME_W - 1) * ow) / GAME_W;
    *cy = oy + (clamp_i(gy, 0, GAME_H - 1) * oh) / GAME_H;
}

static BOOL check_on_config_screen(void) {
    int raw = *NS_BTN_COUNT_PTR;
    if (raw < 20 || raw > 256) return FALSE;
    BOOL has101 = FALSE, has141 = FALSE, has188 = FALSE, has202 = FALSE;
    for (int i = 0; i < raw; i++) {
        int id = NS_BTN_ID_ARR[i];
        if (id == 101) has101 = TRUE;
        else if (id == 141) has141 = TRUE;
        else if (id == 188) has188 = TRUE;
        else if (id == 202) has202 = TRUE;
    }
    return (has101 && has141 && has188 && has202);
}

/* =========================================================================
 * Display Mode & Window Sizing (GUI thread)
 * ========================================================================= */
static void get_work_area(HWND hwnd, int *wx, int *wy, int *ww, int *wh) {
    HMONITOR hmon = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) : NULL;
    MONITORINFO mi;
    zero_mem(&mi, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (hmon && GetMonitorInfoA(hmon, &mi) &&
        mi.rcWork.right > mi.rcWork.left && mi.rcWork.bottom > mi.rcWork.top) {
        *wx = mi.rcWork.left; *wy = mi.rcWork.top;
        *ww = mi.rcWork.right - mi.rcWork.left; *wh = mi.rcWork.bottom - mi.rcWork.top;
        return;
    }
    RECT rc;
    if (SystemParametersInfoA(SPI_GETWORKAREA, 0, &rc, 0) && rc.right > rc.left && rc.bottom > rc.top) {
        *wx = rc.left; *wy = rc.top; *ww = rc.right - rc.left; *wh = rc.bottom - rc.top;
        return;
    }
    *wx = 0; *wy = 0;
    *ww = GetSystemMetrics(SM_CXSCREEN);
    *wh = GetSystemMetrics(SM_CYSCREEN);
    if (*ww < GAME_W) *ww = GAME_W;
    if (*wh < GAME_H) *wh = GAME_H;
}

static void get_monitor_rect(HWND hwnd, int *mx, int *my, int *mw, int *mh) {
    HMONITOR hmon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    zero_mem(&mi, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (hmon && GetMonitorInfoA(hmon, &mi)) {
        *mx = mi.rcMonitor.left;
        *my = mi.rcMonitor.top;
        *mw = mi.rcMonitor.right - mi.rcMonitor.left;
        *mh = mi.rcMonitor.bottom - mi.rcMonitor.top;
        if (*mw > 0 && *mh > 0) return;
    }
    *mx = 0; *my = 0;
    *mw = GetSystemMetrics(SM_CXSCREEN);
    *mh = GetSystemMetrics(SM_CYSCREEN);
}

static void compute_res_client(int res_idx, int ww, int wh, int margin_w, int margin_h, int *out_w, int *out_h) {
    int idx = clamp_i(res_idx, 0, NUM_RESOLUTIONS - 1);
    int cw = RESOLUTIONS[idx].w;
    int ch = RESOLUTIONS[idx].h;
    int max_w = ww - margin_w; if (max_w < GAME_W) max_w = GAME_W;
    int max_h = wh - margin_h; if (max_h < GAME_H) max_h = GAME_H;
    if (cw == 0 || ch == 0) {
        if (max_w * 3 <= max_h * 4) { cw = max_w; ch = (cw * 3) / 4; }
        else { ch = max_h; cw = (ch * 4) / 3; }
    } else if (cw > max_w || ch > max_h) {
        if (cw * max_h >= ch * max_w) {
            ch = (ch * max_w) / cw;
            cw = max_w;
        } else {
            cw = (cw * max_h) / ch;
            ch = max_h;
        }
        if (cw < GAME_W) cw = GAME_W;
        if (ch < GAME_H) ch = GAME_H;
    }
    *out_w = cw;
    *out_h = ch;
}

static BOOL ns_is_native_fs(void) {
    void *ctx = *NS_CTX_PTR;
    if (!ctx) return FALSE;
    return (*(const volatile DWORD *)((const unsigned char *)ctx + 0x514) != 0);
}

static BOOL set_native_fullscreen(HWND hwnd, BOOL enable) {
    WNDPROC orig = g_orig_wndproc;
    if (!orig || !hwnd) return ns_is_native_fs();
    /* NScripter routes Alt+Enter through TranslateAcceleratorA -> WM_COMMAND 0x9C42 (enter) / 0x9C43 (exit) */
    CallWindowProcA(orig, hwnd, WM_COMMAND, enable ? 0x9C42u : 0x9C43u, 0);
    g_native_fs = ns_is_native_fs();
    return g_native_fs;
}

static HWND g_gpu_child;

static void apply_display_mode(HWND hwnd, BOOL force) {
    if (!hwnd || !IsWindow(hwnd)) return;
    if (!g_orig_style) {
        g_orig_style   = GetWindowLongA(hwnd, GWL_STYLE);
        g_orig_exstyle = GetWindowLongA(hwnd, GWL_EXSTYLE);
        /* Black window background eliminates white flash during resize */
        SetClassLongA(hwnd, GCL_HBRBACKGROUND, (LONG)(intptr_t)GetStockObject(BLACK_BRUSH));
    }
    if (!force && g_opt.display_mode == 0 && g_opt.resolution == 0 &&
        !g_opt.window_w && !g_opt.resizable_window && !g_opt.always_on_top) {
        return;
    }

    g_applying_display = TRUE;
    g_save_size = FALSE;
    g_native_fs = ns_is_native_fs();
    if (g_native_fs && g_opt.display_mode != 3) {
        set_native_fullscreen(hwnd, FALSE);
    }
    if (g_opt.display_mode != 3 && IsZoomed(hwnd)) {
        ShowWindow(hwnd, SW_RESTORE);
    }

    HWND z_order = g_opt.always_on_top ? HWND_TOPMOST : HWND_NOTOPMOST;
    LONG clip_flag = (g_gpu_child && IsWindow(g_gpu_child)) ? WS_CLIPCHILDREN : 0;
    if (g_opt.display_mode == 0) {
        g_last_win_mode = 0;
        LONG style = g_orig_style | clip_flag;
        if (g_opt.resizable_window) style |= (WS_THICKFRAME | WS_MAXIMIZEBOX);
        else style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
        SetWindowLongA(hwnd, GWL_STYLE, style);
        SetWindowLongA(hwnd, GWL_EXSTYLE, g_orig_exstyle);
        int wx, wy, ww, wh, cw, ch;
        get_work_area(hwnd, &wx, &wy, &ww, &wh);
        RECT frame = {0};
        AdjustWindowRectEx(&frame, (DWORD)style, GetMenu(hwnd) != NULL, (DWORD)g_orig_exstyle);
        int fw = frame.right - frame.left, fh = frame.bottom - frame.top;
        compute_res_client(g_opt.resolution, ww, wh, fw, fh, &cw, &ch);
        if (g_opt.window_w && g_opt.window_h) {
            cw = g_opt.window_w;
            ch = g_opt.window_h;
        }
        if (ww - fw >= 400 && cw > ww - fw) cw = ww - fw;
        if (wh - fh >= 300 && ch > wh - fh) ch = wh - fh;
        int ow = cw + fw, oh = ch + fh;
        int px = wx + ((ww > ow) ? (ww - ow) / 2 : 0);
        int py = wy + ((wh > oh) ? (wh - oh) / 2 : 0);
        SetWindowPos(hwnd, z_order, px, py, ow, oh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    } else if (g_opt.display_mode == 1) {
        g_last_win_mode = 1;
        SetWindowLongA(hwnd, GWL_STYLE, (LONG)(WS_POPUP | WS_VISIBLE) | clip_flag);
        SetWindowLongA(hwnd, GWL_EXSTYLE, 0);
        int wx, wy, ww, wh, cw, ch;
        get_work_area(hwnd, &wx, &wy, &ww, &wh);
        compute_res_client(g_opt.resolution, ww, wh, 0, 0, &cw, &ch);
        int px = wx + ((ww > cw) ? (ww - cw) / 2 : 0);
        int py = wy + ((wh > ch) ? (wh - ch) / 2 : 0);
        SetWindowPos(hwnd, z_order, px, py, cw, ch, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    } else if (g_opt.display_mode == 2) {
        int mx, my, mw, mh;
        get_monitor_rect(hwnd, &mx, &my, &mw, &mh);
        SetWindowLongA(hwnd, GWL_STYLE, (LONG)(WS_POPUP | WS_VISIBLE) | clip_flag);
        SetWindowLongA(hwnd, GWL_EXSTYLE, 0);
        SetWindowPos(hwnd, z_order, mx, my, mw, mh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    } else if (g_opt.display_mode == 3) {
        if (!g_native_fs) {
            mgq_gpu_hide();
            SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            SetWindowLongA(hwnd, GWL_STYLE, g_orig_style);
            SetWindowLongA(hwnd, GWL_EXSTYLE, g_orig_exstyle);
            set_native_fullscreen(hwnd, TRUE);
        }
        /* If exclusive 800x600 mode was rejected (e.g. Gamescope/Wayland), fill monitor cleanly */
        if (!g_native_fs) {
            int mx, my, mw, mh;
            get_monitor_rect(hwnd, &mx, &my, &mw, &mh);
            SetWindowLongA(hwnd, GWL_STYLE, (LONG)(WS_POPUP | WS_VISIBLE) | clip_flag);
            SetWindowLongA(hwnd, GWL_EXSTYLE, 0);
            SetWindowPos(hwnd, z_order, mx, my, mw, mh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        }
    }
    g_applying_display = FALSE;
    g_bars_dirty = TRUE;
    {
        POINT sp;
        PFN_GetCursorPos pGetCP = g_orig_getcursorpos ? g_orig_getcursorpos : GetCursorPos;
        if (pGetCP(&sp)) { g_last_hover_sx = sp.x; g_last_hover_sy = sp.y; }
    }
    InvalidateRect(hwnd, NULL, FALSE);
}

/* =========================================================================
 * GPU-Accelerated Scaler (Direct3D 9 / DXVK primary, OpenGL 1.2+ fallback)
 * ========================================================================= */
static const char MGQ_SCALER_CLASS[] = "MGQScalerWnd";
static BOOL g_gpu_class_reg = FALSE;
static HWND g_gpu_parent = NULL;
static HWND g_gpu_child = NULL;
static BOOL g_gpu_child_vis = FALSE;
static int  g_gpu_child_w = 0;
static int  g_gpu_child_h = 0;
static int  g_gpu_backend = 0; /* 0=none, 1=D3D9, 2=OpenGL */

static LRESULT CALLBACK mgq_scaler_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_NCHITTEST)  return HTTRANSPARENT;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void mgq_gpu_shutdown_backends(void);

static HWND mgq_gpu_ensure_child(HWND parent, int cw, int ch) {
    if (!parent || !IsWindow(parent)) return NULL;
    if (g_gpu_child && (g_gpu_parent != parent || !IsWindow(g_gpu_child))) {
        mgq_gpu_shutdown_backends();
        if (IsWindow(g_gpu_child)) DestroyWindow(g_gpu_child);
        g_gpu_child = NULL;
        g_gpu_parent = NULL;
        g_gpu_child_vis = FALSE;
        g_gpu_child_w = g_gpu_child_h = 0;
    }
    if (!g_gpu_class_reg) {
        WNDCLASSA wc;
        zero_mem(&wc, sizeof(wc));
        wc.style = CS_OWNDC | CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = mgq_scaler_wndproc;
        wc.hInstance = GetModuleHandleA(NULL);
        wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        wc.lpszClassName = MGQ_SCALER_CLASS;
        if (RegisterClassA(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            g_gpu_class_reg = TRUE;
        } else {
            return NULL;
        }
    }
    {
        LONG st = GetWindowLongA(parent, GWL_STYLE);
        if ((st & WS_CLIPCHILDREN) == 0) {
            SetWindowLongA(parent, GWL_STYLE, st | WS_CLIPCHILDREN);
        }
    }
    if (!g_gpu_child) {
        g_gpu_child = CreateWindowExA(
            0, MGQ_SCALER_CLASS, "",
            WS_CHILD | WS_DISABLED,
            0, 0, cw, ch,
            parent, NULL, GetModuleHandleA(NULL), NULL);
        if (!g_gpu_child) return NULL;
        g_gpu_parent = parent;
        g_gpu_child_vis = FALSE;
        g_gpu_child_w = cw;
        g_gpu_child_h = ch;
    }
    if (g_gpu_child_w != cw || g_gpu_child_h != ch) {
        MoveWindow(g_gpu_child, 0, 0, cw, ch, FALSE);
        g_gpu_child_w = cw;
        g_gpu_child_h = ch;
    }
    if (!g_gpu_child_vis) {
        ShowWindow(g_gpu_child, SW_SHOWNOACTIVATE);
        g_gpu_child_vis = TRUE;
    }
    return g_gpu_child;
}

typedef IDirect3D9 *(WINAPI *PFN_Direct3DCreate9)(UINT sdk_ver);
typedef struct { float x, y, z, rhw, u, v; } MgqQuadVertex;

static HMODULE            g_d3d_mod = NULL;
static IDirect3D9        *g_d3d = NULL;
static IDirect3DDevice9  *g_d3d_dev = NULL;
static IDirect3DTexture9 *g_d3d_tex = NULL;
static BOOL               g_d3d_unavail = FALSE;
static BOOL               g_d3d_lost = FALSE;
static BOOL               g_d3d_npot = FALSE;
static int                g_d3d_w = 0, g_d3d_h = 0;
static int                g_d3d_tw = 0, g_d3d_th = 0;

static void mgq_d3d_shutdown(void) {
    if (g_d3d_tex) { IDirect3DTexture9_Release(g_d3d_tex); g_d3d_tex = NULL; }
    if (g_d3d_dev) { IDirect3DDevice9_Release(g_d3d_dev); g_d3d_dev = NULL; }
    if (g_d3d)     { IDirect3D9_Release(g_d3d); g_d3d = NULL; }
    g_d3d_w = g_d3d_h = g_d3d_tw = g_d3d_th = 0;
    g_d3d_lost = FALSE;
}

static void mgq_d3d_fill_pp(D3DPRESENT_PARAMETERS *pp, HWND hwnd, int cw, int ch) {
    zero_mem(pp, sizeof(*pp));
    pp->BackBufferWidth = (UINT)cw;
    pp->BackBufferHeight = (UINT)ch;
    pp->BackBufferFormat = D3DFMT_UNKNOWN;
    pp->BackBufferCount = 1;
    pp->SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp->hDeviceWindow = hwnd;
    pp->Windowed = TRUE;
    pp->PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
}

static BOOL mgq_d3d_init(HWND hwnd, int cw, int ch) {
    if (g_d3d_unavail) return FALSE;
    if (!g_d3d_mod) {
        g_d3d_mod = LoadLibraryA("d3d9.dll");
        if (!g_d3d_mod) { g_d3d_unavail = TRUE; return FALSE; }
    }
    PFN_Direct3DCreate9 pCreate = (PFN_Direct3DCreate9)(void *)GetProcAddress(g_d3d_mod, "Direct3DCreate9");
    if (!pCreate) { g_d3d_unavail = TRUE; return FALSE; }
    g_d3d = pCreate(D3D_SDK_VERSION);
    if (!g_d3d) { g_d3d_unavail = TRUE; return FALSE; }

    D3DCAPS9 caps;
    zero_mem(&caps, sizeof(caps));
    if (SUCCEEDED(IDirect3D9_GetDeviceCaps(g_d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, &caps))) {
        g_d3d_npot = ((caps.TextureCaps & D3DPTEXTURECAPS_POW2) == 0);
    } else {
        g_d3d_npot = FALSE;
    }

    D3DPRESENT_PARAMETERS pp;
    mgq_d3d_fill_pp(&pp, hwnd, cw, ch);
    DWORD flags = D3DCREATE_FPU_PRESERVE | D3DCREATE_NOWINDOWCHANGES;
    HRESULT hr = IDirect3D9_CreateDevice(
        g_d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd,
        D3DCREATE_HARDWARE_VERTEXPROCESSING | flags, &pp, &g_d3d_dev);
    if (FAILED(hr) || !g_d3d_dev) {
        hr = IDirect3D9_CreateDevice(
            g_d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd,
            D3DCREATE_SOFTWARE_VERTEXPROCESSING | flags, &pp, &g_d3d_dev);
    }
    if (FAILED(hr) || !g_d3d_dev) {
        mgq_d3d_shutdown();
        g_d3d_unavail = TRUE;
        return FALSE;
    }
    g_d3d_w = cw; g_d3d_h = ch;
    g_d3d_lost = FALSE;
    return TRUE;
}

static BOOL mgq_d3d_present(HWND hwnd, const uint32_t *bits, int cw, int ch,
                            int ox, int oy, int ow, int oh, int smooth) {
    if (!g_d3d_dev && !mgq_d3d_init(hwnd, cw, ch)) return FALSE;
    if (g_d3d_lost || g_d3d_w != cw || g_d3d_h != ch) {
        if (g_d3d_lost) {
            if (IDirect3DDevice9_TestCooperativeLevel(g_d3d_dev) == D3DERR_DEVICELOST) return TRUE;
        }
        if (g_d3d_tex) { IDirect3DTexture9_Release(g_d3d_tex); g_d3d_tex = NULL; }
        g_d3d_tw = g_d3d_th = 0;
        D3DPRESENT_PARAMETERS pp;
        mgq_d3d_fill_pp(&pp, hwnd, cw, ch);
        HRESULT hr = IDirect3DDevice9_Reset(g_d3d_dev, &pp);
        if (FAILED(hr)) {
            if (hr == D3DERR_DEVICELOST) { g_d3d_lost = TRUE; return TRUE; }
            mgq_d3d_shutdown();
            g_d3d_unavail = TRUE;
            return FALSE;
        }
        g_d3d_w = cw; g_d3d_h = ch;
        g_d3d_lost = FALSE;
    }
    if (!g_d3d_tex) {
        int tw = g_d3d_npot ? GAME_W : next_pow2(GAME_W);
        int th = g_d3d_npot ? GAME_H : next_pow2(GAME_H);
        HRESULT hr = IDirect3DDevice9_CreateTexture(
            g_d3d_dev, (UINT)tw, (UINT)th, 1,
            D3DUSAGE_DYNAMIC, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &g_d3d_tex, NULL);
        if (FAILED(hr) || !g_d3d_tex) {
            mgq_d3d_shutdown();
            g_d3d_unavail = TRUE;
            return FALSE;
        }
        g_d3d_tw = tw; g_d3d_th = th;
    }

    D3DLOCKED_RECT lr;
    if (SUCCEEDED(IDirect3DTexture9_LockRect(g_d3d_tex, 0, &lr, NULL, D3DLOCK_DISCARD))) {
        unsigned char *dst_bytes = (unsigned char *)lr.pBits;
        for (int y = 0; y < GAME_H; y++) {
            uint32_t *row = (uint32_t *)(dst_bytes + (size_t)y * (size_t)lr.Pitch);
            const uint32_t *srow = bits + (size_t)y * (size_t)GAME_W;
            copy_u32(row, srow, GAME_W);
            if (g_d3d_tw > GAME_W) row[GAME_W] = srow[GAME_W - 1];
        }
        if (g_d3d_th > GAME_H) {
            uint32_t *pad_row = (uint32_t *)(dst_bytes + (size_t)GAME_H * (size_t)lr.Pitch);
            const uint32_t *last_srow = bits + (size_t)(GAME_H - 1) * (size_t)GAME_W;
            copy_u32(pad_row, last_srow, GAME_W);
            if (g_d3d_tw > GAME_W) pad_row[GAME_W] = last_srow[GAME_W - 1];
        }
        IDirect3DTexture9_UnlockRect(g_d3d_tex, 0);
    }

    IDirect3DDevice9_Clear(g_d3d_dev, 0, NULL, D3DCLEAR_TARGET, 0xFF000000u, 1.0f, 0);
    if (SUCCEEDED(IDirect3DDevice9_BeginScene(g_d3d_dev))) {
        /* Top-down DIBSection (row 0 = top): v_top = 0.0, v_bot = GAME_H / tex_h */
        float u1 = (float)GAME_W / (float)g_d3d_tw;
        float v1 = (float)GAME_H / (float)g_d3d_th;
        float x0 = (float)ox - 0.5f;
        float y0 = (float)oy - 0.5f;
        float x1 = (float)(ox + ow) - 0.5f;
        float y1 = (float)(oy + oh) - 0.5f;
        MgqQuadVertex verts[4] = {
            { x0, y0, 0.0f, 1.0f, 0.0f, 0.0f },
            { x1, y0, 0.0f, 1.0f, u1,   0.0f },
            { x0, y1, 0.0f, 1.0f, 0.0f, v1   },
            { x1, y1, 0.0f, 1.0f, u1,   v1   }
        };
        DWORD flt = smooth ? D3DTEXF_LINEAR : D3DTEXF_POINT;
        IDirect3DDevice9_SetRenderState(g_d3d_dev, D3DRS_ZENABLE, FALSE);
        IDirect3DDevice9_SetRenderState(g_d3d_dev, D3DRS_LIGHTING, FALSE);
        IDirect3DDevice9_SetRenderState(g_d3d_dev, D3DRS_CULLMODE, D3DCULL_NONE);
        IDirect3DDevice9_SetRenderState(g_d3d_dev, D3DRS_ALPHABLENDENABLE, FALSE);
        IDirect3DDevice9_SetTexture(g_d3d_dev, 0, (IDirect3DBaseTexture9 *)g_d3d_tex);
        IDirect3DDevice9_SetSamplerState(g_d3d_dev, 0, D3DSAMP_MAGFILTER, flt);
        IDirect3DDevice9_SetSamplerState(g_d3d_dev, 0, D3DSAMP_MINFILTER, flt);
        IDirect3DDevice9_SetSamplerState(g_d3d_dev, 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        IDirect3DDevice9_SetSamplerState(g_d3d_dev, 0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        IDirect3DDevice9_SetFVF(g_d3d_dev, D3DFVF_XYZRHW | D3DFVF_TEX1);
        IDirect3DDevice9_DrawPrimitiveUP(g_d3d_dev, D3DPT_TRIANGLESTRIP, 2, verts, sizeof(MgqQuadVertex));
        IDirect3DDevice9_EndScene(g_d3d_dev);
    }
    if (IDirect3DDevice9_Present(g_d3d_dev, NULL, NULL, NULL, NULL) == D3DERR_DEVICELOST) {
        g_d3d_lost = TRUE;
    }
    return TRUE;
}

typedef HGLRC (WINAPI *PFN_wglCreateContext)(HDC);
typedef BOOL  (WINAPI *PFN_wglMakeCurrent)(HDC, HGLRC);
typedef BOOL  (WINAPI *PFN_wglDeleteContext)(HGLRC);
typedef PROC  (WINAPI *PFN_wglGetProcAddress)(LPCSTR);
typedef BOOL  (WINAPI *PFN_wglSwapIntervalEXT)(int);
typedef const GLubyte *(WINAPI *PFN_glGetString)(GLenum);
typedef void (WINAPI *PFN_glViewport)(GLint, GLint, GLsizei, GLsizei);
typedef void (WINAPI *PFN_glClearColor)(GLclampf, GLclampf, GLclampf, GLclampf);
typedef void (WINAPI *PFN_glClear)(GLbitfield);
typedef void (WINAPI *PFN_glEnable)(GLenum);
typedef void (WINAPI *PFN_glDisable)(GLenum);
typedef void (WINAPI *PFN_glGenTextures)(GLsizei, GLuint *);
typedef void (WINAPI *PFN_glBindTexture)(GLenum, GLuint);
typedef void (WINAPI *PFN_glDeleteTextures)(GLsizei, const GLuint *);
typedef void (WINAPI *PFN_glTexParameteri)(GLenum, GLenum, GLint);
typedef void (WINAPI *PFN_glTexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const GLvoid *);
typedef void (WINAPI *PFN_glTexSubImage2D)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const GLvoid *);
typedef void (WINAPI *PFN_glPixelStorei)(GLenum, GLint);
typedef void (WINAPI *PFN_glMatrixMode)(GLenum);
typedef void (WINAPI *PFN_glLoadIdentity)(void);
typedef void (WINAPI *PFN_glOrtho)(GLdouble, GLdouble, GLdouble, GLdouble, GLdouble, GLdouble);
typedef void (WINAPI *PFN_glBegin)(GLenum);
typedef void (WINAPI *PFN_glEnd)(void);
typedef void (WINAPI *PFN_glTexCoord2f)(GLfloat, GLfloat);
typedef void (WINAPI *PFN_glVertex2f)(GLfloat, GLfloat);

static HMODULE g_gl_mod = NULL;
static HDC     g_gl_dc = NULL;
static HGLRC   g_gl_rc = NULL;
static GLuint  g_gl_tex = 0;
static BOOL    g_gl_unavail = FALSE;
static BOOL    g_gl_npot = FALSE;
static int     g_gl_tw = 0, g_gl_th = 0;

static PFN_wglCreateContext  p_wglCreateContext;
static PFN_wglMakeCurrent    p_wglMakeCurrent;
static PFN_wglDeleteContext  p_wglDeleteContext;
static PFN_wglGetProcAddress p_wglGetProcAddress;
static PFN_glGetString       p_glGetString;
static PFN_glViewport        p_glViewport;
static PFN_glClearColor      p_glClearColor;
static PFN_glClear           p_glClear;
static PFN_glEnable          p_glEnable;
static PFN_glDisable         p_glDisable;
static PFN_glGenTextures     p_glGenTextures;
static PFN_glBindTexture     p_glBindTexture;
static PFN_glDeleteTextures  p_glDeleteTextures;
static PFN_glTexParameteri   p_glTexParameteri;
static PFN_glTexImage2D      p_glTexImage2D;
static PFN_glTexSubImage2D   p_glTexSubImage2D;
static PFN_glPixelStorei     p_glPixelStorei;
static PFN_glMatrixMode      p_glMatrixMode;
static PFN_glLoadIdentity    p_glLoadIdentity;
static PFN_glOrtho           p_glOrtho;
static PFN_glBegin           p_glBegin;
static PFN_glEnd             p_glEnd;
static PFN_glTexCoord2f      p_glTexCoord2f;
static PFN_glVertex2f        p_glVertex2f;

static void mgq_gl_shutdown(void) {
    if (g_gl_rc) {
        if (g_gl_dc && p_wglMakeCurrent) p_wglMakeCurrent(g_gl_dc, g_gl_rc);
        if (g_gl_tex && p_glDeleteTextures) { p_glDeleteTextures(1, &g_gl_tex); g_gl_tex = 0; }
        if (p_wglMakeCurrent) p_wglMakeCurrent(NULL, NULL);
        if (p_wglDeleteContext) p_wglDeleteContext(g_gl_rc);
        g_gl_rc = NULL;
    }
    if (g_gl_dc) {
        if (g_gpu_child) ReleaseDC(g_gpu_child, g_gl_dc);
        g_gl_dc = NULL;
    }
    g_gl_tw = g_gl_th = 0;
}

static BOOL mgq_gl_load_procs(void) {
    if (p_wglCreateContext) return TRUE;
    g_gl_mod = LoadLibraryA("opengl32.dll");
    if (!g_gl_mod) return FALSE;
    #define LOAD_GL(fn) do { p_##fn = (PFN_##fn)(void *)GetProcAddress(g_gl_mod, #fn); if (!p_##fn) return FALSE; } while (0)
    LOAD_GL(wglCreateContext); LOAD_GL(wglMakeCurrent); LOAD_GL(wglDeleteContext);
    LOAD_GL(wglGetProcAddress); LOAD_GL(glGetString); LOAD_GL(glViewport);
    LOAD_GL(glClearColor); LOAD_GL(glClear); LOAD_GL(glEnable); LOAD_GL(glDisable);
    LOAD_GL(glGenTextures); LOAD_GL(glBindTexture); LOAD_GL(glDeleteTextures);
    LOAD_GL(glTexParameteri); LOAD_GL(glTexImage2D); LOAD_GL(glTexSubImage2D);
    LOAD_GL(glPixelStorei); LOAD_GL(glMatrixMode); LOAD_GL(glLoadIdentity);
    LOAD_GL(glOrtho); LOAD_GL(glBegin); LOAD_GL(glEnd);
    LOAD_GL(glTexCoord2f); LOAD_GL(glVertex2f);
    #undef LOAD_GL
    return TRUE;
}

static BOOL mgq_gl_init(HWND hwnd) {
    if (g_gl_unavail) return FALSE;
    if (!mgq_gl_load_procs()) { g_gl_unavail = TRUE; return FALSE; }
    g_gl_dc = GetDC(hwnd);
    if (!g_gl_dc) { g_gl_unavail = TRUE; return FALSE; }
    PIXELFORMATDESCRIPTOR pfd;
    zero_mem(&pfd, sizeof(pfd));
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.iLayerType = PFD_MAIN_PLANE;
    int pf = ChoosePixelFormat(g_gl_dc, &pfd);
    if (!pf || !SetPixelFormat(g_gl_dc, pf, &pfd)) {
        mgq_gl_shutdown(); g_gl_unavail = TRUE; return FALSE;
    }
    g_gl_rc = p_wglCreateContext(g_gl_dc);
    if (!g_gl_rc || !p_wglMakeCurrent(g_gl_dc, g_gl_rc)) {
        mgq_gl_shutdown(); g_gl_unavail = TRUE; return FALSE;
    }
    const char *renderer = (const char *)p_glGetString(GL_RENDERER);
    if (renderer && str_contains_ci(renderer, "GDI Generic")) {
        mgq_gl_shutdown(); g_gl_unavail = TRUE; return FALSE;
    }
    const char *ver = (const char *)p_glGetString(GL_VERSION);
    g_gl_npot = (ver && ver[0] >= '2');
    PFN_wglSwapIntervalEXT pSwapInt = (PFN_wglSwapIntervalEXT)(void *)p_wglGetProcAddress("wglSwapIntervalEXT");
    if (pSwapInt) pSwapInt(0);
    p_glDisable(GL_DEPTH_TEST);
    p_glDisable(GL_BLEND);
    p_glEnable(GL_TEXTURE_2D);
    p_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    p_glGenTextures(1, &g_gl_tex);
    p_glBindTexture(GL_TEXTURE_2D, g_gl_tex);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return TRUE;
}

static BOOL mgq_gl_present(HWND hwnd, const uint32_t *bits, int cw, int ch,
                           int ox, int oy, int ow, int oh, int smooth) {
    if (!g_gl_rc && !mgq_gl_init(hwnd)) return FALSE;
    if (!p_wglMakeCurrent(g_gl_dc, g_gl_rc)) return FALSE;
    p_glViewport(0, 0, cw, ch);
    p_glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    p_glClear(GL_COLOR_BUFFER_BIT);

    int tw = g_gl_npot ? GAME_W : next_pow2(GAME_W);
    int th = g_gl_npot ? GAME_H : next_pow2(GAME_H);
    p_glBindTexture(GL_TEXTURE_2D, g_gl_tex);
    if (g_gl_tw != tw || g_gl_th != th) {
        p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, tw, th, 0, GL_BGRA_EXT, GL_UNSIGNED_BYTE, NULL);
        g_gl_tw = tw; g_gl_th = th;
    }
    p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GAME_W, GAME_H, GL_BGRA_EXT, GL_UNSIGNED_BYTE, bits);
    GLint flt = smooth ? GL_LINEAR : GL_NEAREST;
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, flt);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, flt);

    p_glViewport(ox, ch - oy - oh, ow, oh);
    p_glMatrixMode(GL_PROJECTION); p_glLoadIdentity(); p_glOrtho(0.0, 1.0, 0.0, 1.0, -1.0, 1.0);
    p_glMatrixMode(GL_MODELVIEW);  p_glLoadIdentity();
    float u1 = (float)GAME_W / (float)g_gl_tw;
    float v1 = (float)GAME_H / (float)g_gl_th;
    if (!g_gl_npot && smooth) {
        u1 = ((float)GAME_W - 0.5f) / (float)g_gl_tw;
        v1 = ((float)GAME_H - 0.5f) / (float)g_gl_th;
    }
    /* Top-down DIBSection: row 0 (v=0) is top of screen (y=1), row GAME_H-1 (v=v1) is bottom (y=0) */
    p_glBegin(GL_QUADS);
    p_glTexCoord2f(0.0f, v1);   p_glVertex2f(0.0f, 0.0f);
    p_glTexCoord2f(u1,   v1);   p_glVertex2f(1.0f, 0.0f);
    p_glTexCoord2f(u1,   0.0f); p_glVertex2f(1.0f, 1.0f);
    p_glTexCoord2f(0.0f, 0.0f); p_glVertex2f(0.0f, 1.0f);
    p_glEnd();
    SwapBuffers(g_gl_dc);
    return TRUE;
}

static void mgq_gpu_shutdown_backends(void) {
    mgq_d3d_shutdown();
    mgq_gl_shutdown();
    g_gpu_backend = 0;
}

static BOOL mgq_gpu_present(HWND parent, const uint32_t *bits, int cw, int ch,
                            int ox, int oy, int ow, int oh, int smooth) {
    if (!parent || !bits || cw <= 0 || ch <= 0 || ow <= 0 || oh <= 0) return FALSE;
    HWND child = mgq_gpu_ensure_child(parent, cw, ch);
    if (!child) return FALSE;
    if (!g_d3d_unavail && (g_gpu_backend == 0 || g_gpu_backend == 1)) {
        if (mgq_d3d_present(child, bits, cw, ch, ox, oy, ow, oh, smooth)) {
            g_gpu_backend = 1;
            return TRUE;
        }
        mgq_d3d_shutdown();
        if (g_gpu_child && IsWindow(g_gpu_child)) DestroyWindow(g_gpu_child);
        g_gpu_child = NULL; g_gpu_child_vis = FALSE; g_gpu_child_w = g_gpu_child_h = 0;
        child = mgq_gpu_ensure_child(parent, cw, ch);
        if (!child) return FALSE;
    }
    if (!g_gl_unavail && (g_gpu_backend == 0 || g_gpu_backend == 2)) {
        if (mgq_gl_present(child, bits, cw, ch, ox, oy, ow, oh, smooth)) {
            g_gpu_backend = 2;
            return TRUE;
        }
    }
    mgq_gpu_hide();
    g_gpu_backend = 0;
    return FALSE;
}

static void mgq_gpu_hide(void) {
    if (g_gpu_child && g_gpu_child_vis && IsWindow(g_gpu_child)) {
        ShowWindow(g_gpu_child, SW_HIDE);
        g_gpu_child_vis = FALSE;
    }
}

static void mgq_gpu_shutdown(void) {
    mgq_gpu_shutdown_backends();
    if (g_gpu_child && IsWindow(g_gpu_child)) DestroyWindow(g_gpu_child);
    g_gpu_child = NULL;
    g_gpu_parent = NULL;
    g_gpu_child_vis = FALSE;
    g_gpu_child_w = g_gpu_child_h = 0;
}

/* =========================================================================
 * GDI Compose Buffer & Options Overlay Renderer (GUI thread)
 * ========================================================================= */
static void ensure_gdi_buffers(HDC ref_dc) {
    if (!g_frame_dc) {
        BITMAPINFO bmi;
        zero_mem(&bmi, sizeof(bmi));
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = GAME_W;
        bmi.bmiHeader.biHeight = -GAME_H; /* top-down 32-bit BGRA for direct GPU upload */
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        g_frame_dc = CreateCompatibleDC(ref_dc);
        g_frame_bmp = CreateDIBSection(ref_dc, &bmi, DIB_RGB_COLORS, (void **)&g_frame_bits, NULL, 0);
        SelectObject(g_frame_dc, g_frame_bmp);
        PatBlt(g_frame_dc, 0, 0, GAME_W, GAME_H, BLACKNESS);
    }
    if (!g_comp_dc) {
        BITMAPINFO bmi;
        zero_mem(&bmi, sizeof(bmi));
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = GAME_W;
        bmi.bmiHeader.biHeight = -GAME_H; /* top-down 32-bit BGRA */
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        g_comp_dc = CreateCompatibleDC(ref_dc);
        g_comp_bmp = CreateDIBSection(ref_dc, &bmi, DIB_RGB_COLORS, (void **)&g_comp_bits, NULL, 0);
        SelectObject(g_comp_dc, g_comp_bmp);
    }
    if (!g_font_header) {
        g_font_header = CreateFontA(-20, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                                    OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                    DEFAULT_PITCH | FF_SWISS, "Arial");
        g_font_tab    = CreateFontA(-15, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET,
                                    OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                    DEFAULT_PITCH | FF_SWISS, "Arial");
        g_font_ui     = CreateFontA(-16, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                                    OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                    DEFAULT_PITCH | FF_SWISS, "Arial");
        g_font_ui_sm  = CreateFontA(-15, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                                    OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                    DEFAULT_PITCH | FF_SWISS, "Arial");
        g_font_small  = CreateFontA(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                                    OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                    DEFAULT_PITCH | FF_SWISS, "Arial");
    }
}

static void fill_solid_rect(HDC dc, int x1, int y1, int x2, int y2, COLORREF col) {
    RECT r = { x1, y1, x2, y2 };
    HBRUSH br = CreateSolidBrush(col);
    FillRect(dc, &r, br);
    DeleteObject(br);
}

static void draw_box_border(HDC dc, int x1, int y1, int x2, int y2, COLORREF col) {
    RECT r = { x1, y1, x2, y2 };
    HBRUSH br = CreateSolidBrush(col);
    FrameRect(dc, &r, br);
    DeleteObject(br);
}

static void draw_text_rect(HDC dc, HFONT font, COLORREF col, int x1, int y1, int x2, int y2, const char *txt, UINT fmt) {
    RECT r = { x1, y1, x2, y2 };
    HFONT old = (HFONT)SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, col);
    DrawTextA(dc, txt, -1, &r, fmt | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    SelectObject(dc, old);
}

static void fill_diamond(HDC dc, int cx, int cy, int r, COLORREF col) {
    HBRUSH br = CreateSolidBrush(col);
    for (int dy = -r; dy <= r; dy++) {
        int span = r - (dy < 0 ? -dy : dy);
        RECT rc = { cx - span, cy + dy, cx + span + 1, cy + dy + 1 };
        FillRect(dc, &rc, br);
    }
    DeleteObject(br);
}

/* Native MGQ glowing crimson diamond cursor (matches system/config_cursor1.jpg) */
static void draw_mgq_diamond(HDC dc, int cx, int cy, int r) {
    fill_diamond(dc, cx, cy, r + 1, RGB(150, 14, 20));
    fill_diamond(dc, cx, cy, r,     MGQ_RED);
    if (r >= 3) fill_diamond(dc, cx, cy, r - 2, RGB(255, 118, 96));
    if (r >= 4) fill_diamond(dc, cx, cy, 1,     RGB(255, 228, 214));
}

/* Native MGQ tick-marked slider bar (matches system/configback.jpg & config_bar.jpg) */
static void draw_mgq_slider(HDC dc, int x1, int x2, int cy, int pct, int ticks) {
    int base_y = cy + 6;
    fill_solid_rect(dc, x1, base_y, x2 + 2, base_y + 2, RGB(236, 236, 236));
    if (ticks < 2) ticks = 2;
    for (int i = 0; i < ticks; i++) {
        int tx = x1 + ((x2 - x1) * i) / (ticks - 1);
        int th = (i == 0 || i == ticks - 1 || i == ticks / 2) ? 10 : 8;
        fill_solid_rect(dc, tx, base_y - th, tx + 2, base_y, RGB(236, 236, 236));
    }
    int kx = x1 + ((x2 - x1) * clamp_i(pct, 0, 100)) / 100;
    draw_mgq_diamond(dc, kx, cy - 1, 5);
}

/* Unified native MGQ header tab strip (shared identically by *config and all patch tabs) */
static void draw_mgq_tab_bar(HDC dc, BOOL include_game_tab, int active_idx, int hover_idx) {
    static const char *const TABS_6[OPT_TAB_COUNT + 1] = { "Game", "Graphics", "Audio", "Keys", "Gamepad", "Gameplay" };
    static const char *const TABS_5[OPT_TAB_COUNT]     = { "Graphics", "Audio", "Keys", "Gamepad", "Gameplay" };
    int count = include_game_tab ? (OPT_TAB_COUNT + 1) : OPT_TAB_COUNT;
    int first_x1 = 0, last_x2 = 0;
    get_tab_rect(include_game_tab, 0, &first_x1, NULL, NULL, NULL);
    get_tab_rect(include_game_tab, count - 1, NULL, NULL, &last_x2, NULL);

    /* Cleanly mask the y=29 red header rule (and configback.jpg center lines) behind the tab strip */
    fill_solid_rect(dc, first_x1 - 6, 12, last_x2 + 6, 46, RGB(0, 0, 0));

    for (int t = 0; t < count; t++) {
        int tx1, ty1, tx2, ty2;
        get_tab_rect(include_game_tab, t, &tx1, &ty1, &tx2, &ty2);
        BOOL active = (t == active_idx);
        BOOL hovered = (!active && t == hover_idx);
        const char *name = include_game_tab ? TABS_6[t] : TABS_5[t];

        fill_solid_rect(dc, tx1, ty1, tx2, ty2,
                        active ? MGQ_RED_TINT : (hovered ? MGQ_TAB_HOVER_BG : RGB(0, 0, 0)));
        draw_box_border(dc, tx1, ty1, tx2, ty2,
                        active ? MGQ_RED : (hovered ? RGB(190, 26, 34) : MGQ_RED_MUTED));
        if (active) {
            fill_solid_rect(dc, tx1, ty2 - 2, tx2, ty2, MGQ_RED);
        }
        draw_text_rect(dc, active ? g_font_tab : g_font_ui_sm,
                       active ? RGB(255, 255, 255) : (hovered ? MGQ_RED_HOVER : RGB(196, 196, 196)),
                       tx1, ty1, tx2, ty2 - (active ? 1 : 0), name, DT_CENTER);
    }
}

static void get_row_info(int tab, int row, char *label, int lcap, char *val, int vcap, int *is_slider, int *slider_pct, char *help, int hcap) {
    *is_slider = 0;
    *slider_pct = 0;
    label[0] = val[0] = help[0] = 0;
    char nb[32];

    if (tab == 0) {
        switch (row) {
            case 0:
                str_copy(label, lcap, "Display Mode");
                str_copy(val, vcap, DISPLAY_MODES[clamp_i(g_opt.display_mode, 0, NUM_DISPLAY_MODES - 1)]);
                str_copy(help, hcap, "Windowed, Borderless, Windowed Fullscreen, or Exclusive Fullscreen.");
                break;
            case 1:
                str_copy(label, lcap, "Resolution");
                if (g_opt.display_mode == 0 && g_opt.window_w && g_opt.window_h) {
                    char h[12];
                    int_to_str(g_opt.window_w, val, vcap);
                    int_to_str(g_opt.window_h, h, sizeof(h));
                    str_cat(val, vcap, " x ");
                    str_cat(val, vcap, h);
                } else str_copy(val, vcap, RESOLUTIONS[clamp_i(g_opt.resolution, 0, NUM_RESOLUTIONS - 1)].label);
                str_copy(help, hcap, "Window resolution for Windowed & Borderless modes (auto-clamped).");
                break;
            case 2:
                str_copy(label, lcap, "Aspect Ratio");
                str_copy(val, vcap, ASPECT_MODES[g_opt.aspect_mode ? 1 : 0]);
                str_copy(help, hcap, "Keep 4:3 with centered black bars, or Stretch to fill the window.");
                break;
            case 3:
                str_copy(label, lcap, "Scaling Filter");
                str_copy(val, vcap, SCALE_FILTERS[g_opt.scale_filter ? 1 : 0]);
                str_copy(help, hcap, "Smooth (bilinear HALFTONE) or Sharp (nearest-neighbor) scaling.");
                break;
            case 4:
                str_copy(label, lcap, "Resizable Window");
                str_copy(val, vcap, g_opt.resizable_window ? "On" : "Off");
                str_copy(help, hcap, "Drag edges to resize. The last window size is saved automatically.");
                break;
            case 5:
                str_copy(label, lcap, "Always on Top");
                str_copy(val, vcap, g_opt.always_on_top ? "On" : "Off");
                str_copy(help, hcap, "Keep the game window above other desktop windows.");
                break;
            case 6:
                str_copy(label, lcap, "Screen Brightness");
                *is_slider = 1;
                *slider_pct = ((g_opt.brightness + 40) * 100) / 80;
                if (g_opt.brightness > 0) { str_copy(val, vcap, "+"); int_to_str(g_opt.brightness, nb, sizeof(nb)); str_cat(val, vcap, nb); }
                else int_to_str(g_opt.brightness, val, vcap);
                str_cat(val, vcap, "%");
                str_copy(help, hcap, "Adjust overall screen brightness (-40% to +40%).");
                break;
            case 7:
                str_copy(label, lcap, "OLED Mode");
                str_copy(val, vcap, g_opt.oled_mode ? "On" : "Off");
                str_copy(help, hcap, "Deepen dark scene backgrounds. Keep dialogue and menu colors.");
                break;
            case 8:
                str_copy(label, lcap, "FPS Counter");
                str_copy(val, vcap, g_opt.show_fps ? "On" : "Off");
                str_copy(help, hcap, "Show a live frame-rate badge in the top-right corner.");
                break;
        }
    } else if (tab == 1) {
        switch (row) {
            case 0:
                str_copy(label, lcap, "Master Volume");
                *is_slider = 1; *slider_pct = g_opt.master_vol;
                int_to_str(g_opt.master_vol, val, vcap); str_cat(val, vcap, "%");
                str_copy(help, hcap, "Master volume multiplier for all music and sound effects.");
                break;
            case 1:
                str_copy(label, lcap, "Music (BGM) Volume");
                *is_slider = 1; *slider_pct = g_opt.bgm_vol;
                int_to_str(g_opt.bgm_vol, val, vcap); str_cat(val, vcap, "%");
                str_copy(help, hcap, "Live volume scale for background music (OGG / DirectSound).");
                break;
            case 2:
                str_copy(label, lcap, "Sound Effects (SE) Volume");
                *is_slider = 1; *slider_pct = g_opt.se_vol;
                int_to_str(g_opt.se_vol, val, vcap); str_cat(val, vcap, "%");
                str_copy(help, hcap, "Live volume scale for sound effects and battle audio.");
                break;
            case 3:
                str_copy(label, lcap, "Mute All Audio");
                str_copy(val, vcap, g_opt.mute_all ? "On" : "Off");
                str_copy(help, hcap, "Instantly mute or unmute all audio without losing slider levels.");
                break;
            case 4:
                str_copy(label, lcap, "Mute When Unfocused");
                str_copy(val, vcap, g_opt.mute_unfocused ? "On" : "Off");
                str_copy(help, hcap, "Automatically mute audio while the game window is unfocused.");
                break;
        }
    } else if (tab == 2) {
        if (row < ACT_COUNT) {
            str_copy(label, lcap, ACTION_NAMES[row]);
            vk_to_name(g_opt.keys[row], val, vcap);
            str_copy(help, hcap, "Press Enter / Click to rebind this key. Gamepad stays active.");
        } else {
            str_copy(label, lcap, "Reset Keys to Default");
            str_copy(help, hcap, "Restore all keyboard bindings to their default keys.");
        }
    } else if (tab == 3) {
        if (row == 0) {
            str_copy(label, lcap, "Controller Preset");
            str_copy(val, vcap, PAD_PRESETS[current_pad_preset()]);
            str_copy(help, hcap, "Switch between Xbox (A=OK) and Nintendo (B=OK) presets.");
        } else if (row <= PACT_COUNT) {
            int pact = row - 1;
            str_copy(label, lcap, PAD_ACT_NAMES[pact]);
            pad_bit_to_name(g_opt.pad_btns[pact], val, vcap);
            str_copy(help, hcap, "Press Enter/Click/Confirm to rebind. LB+RB opens Options.");
        } else {
            str_copy(label, lcap, "Reset Gamepad to Default");
            str_copy(help, hcap, "Restore all controller button bindings to the Xbox default layout.");
        }
    } else if (tab == 4) {
        switch (row) {
            case 0:
                str_copy(label, lcap, "Auto-Hide Mouse Cursor");
                str_copy(val, vcap, g_opt.auto_hide_cursor ? "On" : "Off");
                str_copy(help, hcap, "Hide the mouse pointer during gamepad navigation.");
                break;
            case 1:
                str_copy(label, lcap, "Right-Stick Cursor Speed");
                str_copy(val, vcap, STICK_SPEEDS[clamp_i(g_opt.stick_speed, 0, 3)]);
                str_copy(help, hcap, "Adjust Right-Stick analog mouse pointer speed.");
                break;
            case 2:
                str_copy(label, lcap, "Quick-Save Chord (Mod+OK/Back)");
                str_copy(val, vcap, g_opt.qsave_chord ? "On" : "Off");
                str_copy(help, hcap, "Mod+Confirm quick-saves; Mod+Cancel/Confirm2 quick-loads.");
                break;
            case 3:
                str_copy(label, lcap, "Reset All Options to Default");
                str_copy(help, hcap, "Restore all Graphics, Audio, Keys, Gamepad & Gameplay defaults.");
                break;
        }
    }
}

static BOOL row_applicable(int tab, int row) {
    if (tab != 0) return TRUE;
    if (row == 1) return g_opt.display_mode < 2;
    if (row == 4) return g_opt.display_mode == 0;
    if (row == 5) return g_opt.display_mode != 3;
    return TRUE;
}

static void render_options_overlay(HDC dc) {
    /* Native MGQ Configure canvas: solid pure black when integrated with *config
     * (pixel-identical to configback.jpg), or dimmed translucent veil when summoned
     * mid-game via F10 / LB+RB (matching MGQ's system_bg.jpg + system_barx_u/d.jpg). */
    if (g_menu_from_config) {
        fill_solid_rect(dc, 0, 0, GAME_W, GAME_H, RGB(0, 0, 0));
    } else {
        if (g_comp_bits) {
            int total = GAME_W * GAME_H;
            for (int i = 0; i < total; i++) {
                uint32_t px = g_comp_bits[i];
                uint32_t r = ((px >> 16) & 0xFFu) * 12u / 100u;
                uint32_t g = ((px >>  8) & 0xFFu) * 12u / 100u;
                uint32_t b = ( px        & 0xFFu) * 12u / 100u;
                g_comp_bits[i] = (r << 16) | (g << 8) | b;
            }
        }
        fill_solid_rect(dc, 0, 0, GAME_W, 49, RGB(0, 0, 0));
        fill_solid_rect(dc, 0, 549, GAME_W, GAME_H, RGB(0, 0, 0));
        fill_solid_rect(dc, 0, 0, 10, GAME_H, RGB(0, 0, 0));
        fill_solid_rect(dc, 790, 0, GAME_W, GAME_H, RGB(0, 0, 0));
        fill_solid_rect(dc, 11, 493, 789, 549, RGB(0, 0, 0));
    }

    /* Exact MGQ crimson structural gridlines (pixel-locked to system/configback.jpg) */
    fill_solid_rect(dc, 10, 0, 11, GAME_H, MGQ_RED);
    fill_solid_rect(dc, 789, 0, 790, GAME_H, MGQ_RED);
    fill_solid_rect(dc, 0, 29, GAME_W, 30, MGQ_RED);
    fill_solid_rect(dc, 0, 49, GAME_W, 50, MGQ_RED);
    fill_solid_rect(dc, 10, 492, 790, 493, MGQ_RED);
    fill_solid_rect(dc, 0, 549, GAME_W, 550, MGQ_RED);
    fill_solid_rect(dc, 0, 569, GAME_W, 570, MGQ_RED);

    /* Top-left "Configure" title (pixel-aligned with system/m_title_config.jpg at 20,20, width 140) */
    fill_solid_rect(dc, 18, 16, 160, 42, RGB(0, 0, 0));
    draw_text_rect(dc, g_font_header, RGB(255, 255, 255), 22, 19, 158, 41, "Configure", DT_LEFT);

    /* Native header tab strip */
    draw_mgq_tab_bar(dc, g_menu_from_config,
                     g_menu_from_config ? (g_menu_tab + 1) : g_menu_tab,
                     g_hover_tab);

    /* Rows */
    int list_y1 = 64, row_h = 44;
    get_list_geom(g_menu_tab, &list_y1, &row_h);
    HFONT row_font = (row_h <= 36) ? g_font_ui_sm : g_font_ui;
    int n = tab_row_count(g_menu_tab);
    char label[64], val[64], help[128], cur_help[128];
    cur_help[0] = 0;

    for (int r = 0; r < n; r++) {
        int ry1 = list_y1 + r * row_h;
        int ry2 = ry1 + row_h - 4;
        int rcy = (ry1 + ry2) / 2;
        int is_slider = 0, slider_pct = 0;
        get_row_info(g_menu_tab, r, label, sizeof(label), val, sizeof(val), &is_slider, &slider_pct, help, sizeof(help));
        BOOL sel = (r == g_menu_row);
        if (sel) str_copy(cur_help, sizeof(cur_help), help);

        if (sel) {
            fill_solid_rect(dc, CFG_ROW_X1, ry1, CFG_ROW_X2, ry2, MGQ_RED_TINT);
            draw_box_border(dc, CFG_ROW_X1, ry1, CFG_ROW_X2, ry2, MGQ_RED);
            draw_mgq_diamond(dc, CFG_ROW_X1 + 16, rcy, 4);
        } else if (r < n - 1) {
            fill_solid_rect(dc, CFG_ROW_X1 + 8, ry2 + 1, CFG_ROW_X2 - 8, ry2 + 2, MGQ_RED_ROW_SEP);
        }

        BOOL is_action = (g_menu_tab == 2 && r == ACT_COUNT) ||
                         (g_menu_tab == 3 && r == PACT_COUNT + 1) ||
                         (g_menu_tab == 4 && r == 3);
        if (is_action) {
            draw_text_rect(dc, sel ? g_font_tab : row_font,
                           sel ? MGQ_RED_HOVER : RGB(214, 176, 176),
                           CFG_ROW_X1 + 16, ry1, CFG_ROW_X2 - 16, ry2, label, DT_CENTER);
            continue;
        }

        BOOL app = row_applicable(g_menu_tab, r);
        COLORREF lbl_col = app ? (sel ? RGB(255, 255, 255) : RGB(228, 228, 228))
                               : (sel ? RGB(144, 144, 144) : RGB(104, 104, 104));
        COLORREF val_col = app ? (sel ? RGB(255, 255, 255) : RGB(224, 224, 224))
                               : (sel ? RGB(144, 144, 144) : RGB(104, 104, 104));

        draw_text_rect(dc, row_font, lbl_col,
                       CFG_ROW_X1 + 32, ry1, 396, ry2, label, DT_LEFT);

        if (is_slider) {
            int ticks = (g_menu_tab == 0) ? 9 : 11;
            draw_mgq_slider(dc, CFG_SLIDER_X1, CFG_SLIDER_X2, rcy, slider_pct, ticks);
            draw_text_rect(dc, row_font, val_col, CFG_SLIDER_X2 + 12, ry1, CFG_CHOICE_X2, ry2, val, DT_RIGHT);
        } else if (g_menu_tab == 2 || (g_menu_tab == 3 && r >= 1 && r <= PACT_COUNT)) {
            int kx1 = 584, kx2 = CFG_CHOICE_X2;
            int ky1 = ry1 + 3, ky2 = ry2 - 3;
            fill_solid_rect(dc, kx1, ky1, kx2, ky2, RGB(0, 0, 0));
            draw_box_border(dc, kx1, ky1, kx2, ky2, sel ? MGQ_RED : MGQ_RED_DIM);
            draw_text_rect(dc, g_font_ui_sm, sel ? RGB(255, 255, 255) : RGB(224, 224, 224),
                           kx1 + 4, ky1, kx2 - 4, ky2, val, DT_CENTER);
        } else {
            COLORREF arr_col = app ? (sel ? MGQ_RED : RGB(156, 42, 48)) : RGB(78, 26, 28);
            draw_text_rect(dc, row_font, arr_col, CFG_CHOICE_X1, ry1, CFG_CHOICE_X1 + 26, ry2, "<", DT_CENTER);
            draw_text_rect(dc, row_font, val_col, CFG_CHOICE_X1 + 26, ry1, CFG_CHOICE_X2 - 26, ry2, val, DT_CENTER);
            draw_text_rect(dc, row_font, arr_col, CFG_CHOICE_X2 - 26, ry1, CFG_CHOICE_X2, ry2, ">", DT_CENTER);
        }
    }

    /* Native MGQ footnote cell (y=493..548, echoes * Wait / Full note in configback.jpg) */
    {
        char note[144];
        str_copy(note, sizeof(note), "* ");
        str_cat(note, sizeof(note), cur_help);
        draw_text_rect(dc, g_font_small, RGB(232, 232, 232),
                       26, 498, 684, 524, note, DT_LEFT | DT_END_ELLIPSIS);
        char opt_key[16], hint[144];
        vk_to_name(g_opt.keys[ACT_OPTIONS], opt_key, sizeof(opt_key));
        BOOL rebind_tab = (g_menu_tab == 2) || (g_menu_tab == 3 && g_menu_row >= 1 && g_menu_row <= PACT_COUNT);
        str_copy(hint, sizeof(hint),
                 rebind_tab ? "Enter / Click : Rebind    |    Q / W or LB / RB : Switch Tab    |    Esc / Right-Click : Return"
                            : "Left / Right : Adjust    |    Q / W or LB / RB : Switch Tab    |    Esc / Right-Click : Return");
        draw_text_rect(dc, g_font_small, RGB(144, 144, 144),
                       26, 522, 774, 544, hint, DT_LEFT | DT_END_ELLIPSIS);
    }

    /* Bottom-left "Return" button (pixel-aligned with system/return.bmp at 20,560, width 140) */
    fill_solid_rect(dc, 18, 558, 160, 582, RGB(0, 0, 0));
    draw_text_rect(dc, g_font_header, g_hover_return ? RGB(255, 255, 255) : RGB(240, 240, 240),
                   22, 559, 158, 581, "Return", DT_LEFT);
    if (g_hover_return) {
        fill_solid_rect(dc, 20, 579, 158, 581, MGQ_RED);
    }

    /* Key-capture or Controller-capture modal overlay (native black + crimson border) */
    BOOL cap_key = (InterlockedCompareExchange(&g_capturing_key, 0, 0) != 0);
    BOOL cap_pad = (InterlockedCompareExchange(&g_capturing_pad, 0, 0) != 0);
    if (cap_key || cap_pad) {
        int mx1 = 165, my1 = 225, mx2 = 635, my2 = 365;
        fill_solid_rect(dc, mx1, my1, mx2, my2, RGB(0, 0, 0));
        draw_box_border(dc, mx1, my1, mx2, my2, MGQ_RED);
        draw_box_border(dc, mx1 + 3, my1 + 3, mx2 - 3, my2 - 3, MGQ_RED_DIM);
        char hdr[96], hint[64], sb[12];
        if (cap_pad) {
            str_copy(hdr, sizeof(hdr), "Rebind Gamepad : ");
            str_cat(hdr, sizeof(hdr), PAD_ACT_NAMES[clamp_i(g_capture_pad_act, 0, PACT_COUNT - 1)]);
        } else {
            str_copy(hdr, sizeof(hdr), "Rebind Key : ");
            str_cat(hdr, sizeof(hdr), ACTION_NAMES[clamp_i(g_capture_act, 0, ACT_COUNT - 1)]);
        }
        draw_text_rect(dc, g_font_tab, MGQ_RED_HOVER,
                       mx1 + 16, my1 + 18, mx2 - 16, my1 + 48, hdr, DT_CENTER);
        draw_text_rect(dc, g_font_ui, RGB(255, 255, 255), mx1 + 16, my1 + 58, mx2 - 16, my1 + 88,
                       cap_pad ? "Press any controller button..." : "Press any new key...", DT_CENTER);
        LONG rem = (LONG)(g_capture_deadline - GetTickCount());
        int secs = (rem > 0) ? (int)((rem + 999) / 1000) : 1;
        if (secs > 4) secs = 4;
        int_to_str(secs, sb, sizeof(sb));
        str_copy(hint, sizeof(hint), (!cap_pad && g_capture_act == ACT_CANCEL) ? "Wait " : "Press Esc or wait ");
        str_cat(hint, sizeof(hint), sb);
        str_cat(hint, sizeof(hint), "s to cancel");
        draw_text_rect(dc, g_font_small, RGB(156, 156, 156), mx1 + 16, my1 + 98, mx2 - 16, my1 + 124, hint, DT_CENTER);
    }
}

/* NScripter gives us a composited image, not separate scenery and UI
 * layers. Limit OLED to neutral, near-black spans touching the frame edge.
 * Never cross the native dialogue panel, even while its buttons fade in. */
static BOOL oled_background(uint32_t pixel) {
    unsigned r = (pixel >> 16) & 255u, g = (pixel >> 8) & 255u, b = pixel & 255u;
    if (r > 12 || g > 12 || b > 12) return FALSE;
    unsigned hi = r > g ? r : g, lo = r < g ? r : g;
    if (b > hi) hi = b;
    if (b < lo) lo = b;
    return hi - lo <= 2;
}

static void oled_row(uint32_t *row, const uint32_t *scene, int y, BOOL text_wait) {
    int margin = GAME_W;
    if (y >= 370) margin = 25; /* window1/2/3 sprites */
    else if (text_wait && y >= 50) margin = 25; /* large text and game over */
    int left = 0, right = GAME_W;
    while (left < margin && oled_background(scene[left])) ++left;
    while (right > GAME_W - margin && right > left && oled_background(scene[right-1])) --right;
    if (left >= 8) for (int x = 0; x < left; ++x) row[x] = 0;
    if (GAME_W - right >= 8) for (int x = right; x < GAME_W; ++x) row[x] = 0;
}

static void apply_brightness_to_comp(void) {
    if (!g_comp_bits) return;
    int b = g_opt.brightness;
    BOOL text_wait = *NS_IN_TEXTWAIT != 0;
    BOOL oled = g_opt.oled_mode && !g_on_config_screen;
    /* Dialogue mini-buttons occupy the bottom strip. Other buttons signal
     * native menus, choices and confirmation windows. */
    int count = *NS_BTN_COUNT_PTR;
    if (count < 0 || count > 256) oled = FALSE;
    BOOL mini_buttons = FALSE;
    for (int k = 0; oled && k < count; ++k) {
        int id = NS_BTN_ID_ARR[k];
        if (NS_BTN_Y1_ARR[k] < 370 || id >= 100) oled = FALSE;
        if (id >= 2 && id <= 7) mini_buttons = TRUE;
    }
    if (!oled && !b) return;
    int add = b * 180 / 100;
    for (int i = 0; b && i < GAME_W * GAME_H; ++i) {
        uint32_t px = g_comp_bits[i];
        int r = (px >> 16) & 255, g = (px >> 8) & 255, blue = px & 255;
        if (b < 0) {
            r = r * (100 + b) / 100;
            g = g * (100 + b) / 100;
            blue = blue * (100 + b) / 100;
        } else {
            r = clamp_i(r + add, 0, 255);
            g = clamp_i(g + add, 0, 255);
            blue = clamp_i(blue + add, 0, 255);
        }
        g_comp_bits[i] = (r << 16) | (g << 8) | blue;
    }
    if (oled && g_frame_bits) {
        for (int y = 0; y < GAME_H; ++y)
            oled_row(g_comp_bits + y * GAME_W, g_frame_bits + y * GAME_W, y, text_wait && !mini_buttons);
    }
}

static void tick_game_fps(void) {
    if (!g_opt.show_fps) return;
    g_fps_frames++;
    DWORD now = GetTickCount();
    if (g_fps_last_tick == 0) g_fps_last_tick = now;
    else if (now - g_fps_last_tick >= 500) {
        g_fps_value = (int)((g_fps_frames * 1000u) / (now - g_fps_last_tick));
        if (g_fps_value > 999) g_fps_value = 999;
        g_fps_frames = 0;
        g_fps_last_tick = now;
    }
}

static void present_to_window(HWND hwnd, HDC target_dc) {
    if (!hwnd || !g_frame_dc) return;
    HDC hdc = target_dc ? target_dc : GetDC(hwnd);
    if (!hdc) return;

    int ox, oy, ow, oh, cw, ch;
    if (!get_present_rect(hwnd, &ox, &oy, &ow, &oh, &cw, &ch)) {
        if (!target_dc) ReleaseDC(hwnd, hdc);
        return;
    }

    g_on_config_screen = check_on_config_screen();
    InterlockedExchange(&g_on_config_atomic, g_on_config_screen ? 1 : 0);
    BOOL menu_open = (InterlockedCompareExchange(&g_menu_open, 0, 0) != 0);
    BOOL need_compose = menu_open || g_opt.brightness != 0 || g_opt.oled_mode || g_opt.show_fps || g_on_config_screen;

    HDC src_dc = g_frame_dc;
    if (need_compose && g_comp_dc) {
        g_orig_bitblt(g_comp_dc, 0, 0, GAME_W, GAME_H, g_frame_dc, 0, 0, SRCCOPY);
        GdiFlush();
        if (g_opt.brightness != 0 || g_opt.oled_mode) apply_brightness_to_comp();
        if (g_on_config_screen && !menu_open) {
            draw_mgq_tab_bar(g_comp_dc, TRUE, 0, g_hover_tab);
            draw_text_rect(g_comp_dc, g_font_small, RGB(136, 136, 136),
                           420, 573, 778, 595, "Q / W or LB / RB : Switch Tab", DT_RIGHT);
        }
        if (menu_open) render_options_overlay(g_comp_dc);
        if (g_opt.show_fps) {
            char fb[24], nb[12];
            str_copy(fb, sizeof(fb), "FPS: ");
            int_to_str(g_fps_value, nb, sizeof(nb));
            str_cat(fb, sizeof(fb), nb);
            int fx1 = (menu_open || g_on_config_screen) ? (GAME_W - 96) : (GAME_W - 84);
            int fy1 = (menu_open || g_on_config_screen) ? 500 : 6;
            int fx2 = (menu_open || g_on_config_screen) ? (GAME_W - 22) : (GAME_W - 6);
            int fy2 = fy1 + 20;
            fill_solid_rect(g_comp_dc, fx1, fy1, fx2, fy2, RGB(0, 0, 0));
            draw_box_border(g_comp_dc, fx1, fy1, fx2, fy2, MGQ_RED);
            draw_text_rect(g_comp_dc, g_font_small, RGB(240, 240, 240),
                           fx1, fy1, fx2, fy2, fb, DT_CENTER);
        }
        src_dc = g_comp_dc;
    }

    if ((cw == GAME_W && ch == GAME_H && ox == 0 && oy == 0) || g_native_fs) {
        mgq_gpu_hide();
        g_orig_bitblt(hdc, 0, 0, GAME_W, GAME_H, src_dc, 0, 0, SRCCOPY);
    } else {
        const uint32_t *src_bits = (src_dc == g_comp_dc) ? g_comp_bits : g_frame_bits;
        GdiFlush();
        if (g_resize_pending || !src_bits || !mgq_gpu_present(hwnd, src_bits, cw, ch, ox, oy, ow, oh, g_opt.scale_filter == 0)) {
            if (g_bars_dirty || g_resize_pending) {
                if (ox > 0) PatBlt(hdc, 0, 0, ox, ch, BLACKNESS);
                if (ox + ow < cw) PatBlt(hdc, ox + ow, 0, cw - (ox + ow), ch, BLACKNESS);
                if (oy > 0) PatBlt(hdc, ox, 0, ow, oy, BLACKNESS);
                if (oy + oh < ch) PatBlt(hdc, ox, oy + oh, ow, ch - (oy + oh), BLACKNESS);
                g_bars_dirty = FALSE;
            }
            SetStretchBltMode(hdc, g_opt.scale_filter == 0 ? HALFTONE : COLORONCOLOR);
            if (g_opt.scale_filter == 0) SetBrushOrgEx(hdc, 0, 0, NULL);
            g_orig_stretchblt(hdc, ox, oy, ow, oh, src_dc, 0, 0, GAME_W, GAME_H, SRCCOPY);
        }
    }

    if (!target_dc) ReleaseDC(hwnd, hdc);
}

/* =========================================================================
 * IAT Hooks: GDI BitBlt / StretchBlt, GetCursorPos, GetAsyncKeyState
 * ========================================================================= */
static BOOL WINAPI hook_BitBlt(HDC hdcDest, int x, int y, int cx, int cy, HDC hdcSrc, int x1, int y1, DWORD rop) {
    if (g_main_hwnd && WindowFromDC(hdcDest) == g_main_hwnd) {
        ensure_gdi_buffers(hdcDest);
        tick_game_fps();
        g_orig_bitblt(g_frame_dc, x, y, cx, cy, hdcSrc, x1, y1, rop);
        present_to_window(g_main_hwnd, hdcDest);
        return TRUE;
    }
    return g_orig_bitblt(hdcDest, x, y, cx, cy, hdcSrc, x1, y1, rop);
}

static BOOL WINAPI hook_StretchBlt(HDC hdcDest, int xd, int yd, int wd, int hd,
                                   HDC hdcSrc, int xs, int ys, int ws, int hs, DWORD rop) {
    if (g_main_hwnd && WindowFromDC(hdcDest) == g_main_hwnd) {
        ensure_gdi_buffers(hdcDest);
        tick_game_fps();
        g_orig_stretchblt(g_frame_dc, 0, 0, GAME_W, GAME_H, hdcSrc, xs, ys, ws, hs, rop);
        present_to_window(g_main_hwnd, hdcDest);
        return TRUE;
    }
    return g_orig_stretchblt(hdcDest, xd, yd, wd, hd, hdcSrc, xs, ys, ws, hs, rop);
}

static BOOL WINAPI hook_GetCursorPos(LPPOINT lpPoint) {
    BOOL ok = g_orig_getcursorpos(lpPoint);
    if (!ok || !lpPoint || !g_main_hwnd) return ok;
    /* NScripter calls GetCursorPos -> ScreenToClient -> PostMessage(WM_MOUSEMOVE) at these 3 sites;
     * skip remapping here so mgq_wndproc doesn't remap a second time. */
    uintptr_t ret = (uintptr_t)__builtin_return_address(0);
    if (ret == 0x00446A50u || ret == 0x0044941Cu || ret == 0x0044F9E1u) return TRUE;
    int ox, oy, ow, oh, cw, ch;
    if (!get_present_rect(g_main_hwnd, &ox, &oy, &ow, &oh, &cw, &ch)) return ok;
    if (cw == GAME_W && ch == GAME_H && ox == 0 && oy == 0) return ok;
    POINT pt = *lpPoint;
    ScreenToClient(g_main_hwnd, &pt);
    if (pt.x < 0 || pt.x >= cw || pt.y < 0 || pt.y >= ch) return TRUE;
    int gx, gy;
    client_to_game_xy(g_main_hwnd, pt.x, pt.y, &gx, &gy);
    POINT mapped = { gx, gy };
    ClientToScreen(g_main_hwnd, &mapped);
    *lpPoint = mapped;
    return TRUE;
}

static SHORT WINAPI hook_GetAsyncKeyState(int vKey) {
    if (InterlockedCompareExchange(&g_menu_open, 0, 0) != 0) return 0;
    int eff_vk = vKey;
    if      (vKey == VK_CONTROL) eff_vk = (int)g_opt.keys[ACT_SKIP];
    else if (vKey == VK_RETURN)  eff_vk = (int)g_opt.keys[ACT_ADVANCE];
    else if (vKey == VK_ESCAPE)  eff_vk = (int)g_opt.keys[ACT_CANCEL];
    else if (vKey == VK_PRIOR)   eff_vk = (int)g_opt.keys[ACT_BACKLOG_UP];
    else if (vKey == VK_NEXT)    eff_vk = (int)g_opt.keys[ACT_SCROLL_DN];
    else {
        if (vKey == (int)g_opt.keys[ACT_OPTIONS] ||
            vKey == (int)g_opt.keys[ACT_FULLSCREEN]) {
            return 0;
        }
        if (vKey == VK_SPACE) {
            for (int i = 0; i < ACT_COUNT; i++) {
                if (i != ACT_ADVANCE && g_opt.keys[i] == VK_SPACE) return 0;
            }
        }
        if (*NS_IN_TEXTWAIT != 0 &&
            (vKey == (int)g_opt.keys[ACT_AUTO] ||
             vKey == (int)g_opt.keys[ACT_HIDE_BOX] ||
             vKey == (int)g_opt.keys[ACT_QSAVE] ||
             vKey == (int)g_opt.keys[ACT_QLOAD])) {
            return 0;
        }
    }
    LONG sup = InterlockedCompareExchange(&g_suppress_repeat_vk, 0, 0);
    if (sup != 0 && eff_vk == (int)sup) return 0;
    return g_orig_getasynckey(eff_vk);
}

/* =========================================================================
 * Options Menu Logic (GUI thread)
 * ========================================================================= */
static void rebind_action_key(int act, WORD new_vk) {
    if (act < 0 || act >= ACT_COUNT || !is_bindable_vk(new_vk)) return;
    WORD old_vk = g_opt.keys[act];
    for (int i = 0; i < ACT_COUNT; i++) {
        if (i != act && g_opt.keys[i] == new_vk) {
            g_opt.keys[i] = old_vk;
            break;
        }
    }
    g_opt.keys[act] = new_vk;
    options_save();
}

static void rebind_pad_action(int pact, DWORD new_bit) {
    if (pact < 0 || pact >= PACT_COUNT || !is_bindable_pad_bit(new_bit)) return;
    DWORD old_bit = g_opt.pad_btns[pact];
    for (int i = 0; i < PACT_COUNT; i++) {
        if (i != pact && g_opt.pad_btns[i] == new_bit) {
            g_opt.pad_btns[i] = old_bit;
            break;
        }
    }
    g_opt.pad_btns[pact] = new_bit;
    g_opt.pad_layout = (current_pad_preset() == 1) ? 1 : 0;
    options_save();
}

static void adjust_option(HWND hwnd, int delta) {
    BOOL display_dirty = FALSE;
    BOOL audio_dirty = FALSE;
    if (g_menu_tab == 0) {
        switch (g_menu_row) {
            case 0: g_opt.display_mode = (g_opt.display_mode + delta + NUM_DISPLAY_MODES) % NUM_DISPLAY_MODES; display_dirty = TRUE; break;
            case 1: g_opt.window_w = g_opt.window_h = 0;
                    g_opt.resolution   = (g_opt.resolution   + delta + NUM_RESOLUTIONS)   % NUM_RESOLUTIONS;   display_dirty = TRUE; break;
            case 2: g_opt.aspect_mode  = g_opt.aspect_mode ? 0 : 1; g_bars_dirty = TRUE; break;
            case 3: g_opt.scale_filter = g_opt.scale_filter ? 0 : 1; break;
            case 4: g_opt.resizable_window = g_opt.resizable_window ? 0 : 1; display_dirty = TRUE; break;
            case 5:
                g_opt.always_on_top = !g_opt.always_on_top;
                SetWindowPos(hwnd, g_opt.always_on_top ? HWND_TOPMOST : HWND_NOTOPMOST,
                             0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                break;
            case 6: g_opt.brightness   = clamp_i(g_opt.brightness + delta * 10, -40, 40); break;
            case 7: g_opt.oled_mode    = g_opt.oled_mode ? 0 : 1; break;
            case 8: g_opt.show_fps     = g_opt.show_fps ? 0 : 1; break;
        }
    } else if (g_menu_tab == 1) {
        switch (g_menu_row) {
            case 0: g_opt.master_vol = clamp_i(g_opt.master_vol + delta * 5, 0, 100); audio_dirty = TRUE; break;
            case 1: g_opt.bgm_vol    = clamp_i(g_opt.bgm_vol    + delta * 5, 0, 100); audio_dirty = TRUE; break;
            case 2: g_opt.se_vol     = clamp_i(g_opt.se_vol     + delta * 5, 0, 100); audio_dirty = TRUE; break;
            case 3: g_opt.mute_all   = g_opt.mute_all ? 0 : 1; audio_dirty = TRUE; break;
            case 4: g_opt.mute_unfocused = g_opt.mute_unfocused ? 0 : 1; audio_dirty = TRUE; break;
        }
    } else if (g_menu_tab == 3) {
        if (g_menu_row == 0) {
            int cur = current_pad_preset();
            int next_p = (cur == 0) ? 1 : 0;
            options_apply_pad_preset(next_p);
        }
    } else if (g_menu_tab == 4) {
        switch (g_menu_row) {
            case 0: g_opt.auto_hide_cursor = g_opt.auto_hide_cursor ? 0 : 1; break;
            case 1: g_opt.stick_speed      = (g_opt.stick_speed + delta + 4) % 4; break;
            case 2: g_opt.qsave_chord      = g_opt.qsave_chord ? 0 : 1; break;
        }
    }
    if (display_dirty) apply_display_mode(hwnd, TRUE);
    if (audio_dirty) audio_apply_live();
    options_save();
    present_to_window(hwnd, NULL);
}

static BOOL is_capturing_any(void) {
    return (InterlockedCompareExchange(&g_capturing_key, 0, 0) != 0) ||
           (InterlockedCompareExchange(&g_capturing_pad, 0, 0) != 0);
}

static void stop_all_capture(HWND hwnd) {
    LONG k = InterlockedExchange(&g_capturing_key, 0);
    LONG p = InterlockedExchange(&g_capturing_pad, 0);
    if (p != 0) InterlockedIncrement(&g_capture_pad_gen);
    if (k != 0 || p != 0) {
        KillTimer(hwnd, MGQ_CAPTURE_TIMER_ID);
    }
}

static void activate_option(HWND hwnd) {
    if (g_menu_tab == 2) {
        if (g_menu_row < ACT_COUNT) {
            g_capture_act = g_menu_row;
            g_capture_deadline = GetTickCount() + 4000u;
            g_capture_last_secs = 4;
            InterlockedExchange(&g_capturing_pad, 0);
            InterlockedExchange(&g_capturing_key, 1);
            SetTimer(hwnd, MGQ_CAPTURE_TIMER_ID, 200, NULL);
            present_to_window(hwnd, NULL);
        } else {
            options_reset_controls();
            options_save();
            present_to_window(hwnd, NULL);
        }
        return;
    }
    if (g_menu_tab == 3) {
        if (g_menu_row == 0) {
            adjust_option(hwnd, 1);
        } else if (g_menu_row <= PACT_COUNT) {
            g_capture_pad_act = g_menu_row - 1;
            g_capture_deadline = GetTickCount() + 4000u;
            g_capture_last_secs = 4;
            InterlockedExchange(&g_capturing_key, 0);
            InterlockedIncrement(&g_capture_pad_gen);
            InterlockedExchange(&g_capturing_pad, 1);
            SetTimer(hwnd, MGQ_CAPTURE_TIMER_ID, 200, NULL);
            present_to_window(hwnd, NULL);
        } else {
            options_apply_pad_preset(0);
            options_save();
            present_to_window(hwnd, NULL);
        }
        return;
    }
    if (g_menu_tab == 4 && g_menu_row == 3) {
        options_reset_defaults();
        apply_display_mode(hwnd, TRUE);
        audio_apply_live();
        options_save();
        present_to_window(hwnd, NULL);
        return;
    }
    adjust_option(hwnd, 1);
}

static void end_slider_drag(HWND hwnd) {
    if (g_dragging_slider) {
        g_dragging_slider = FALSE;
        if (GetCapture() == hwnd) ReleaseCapture();
    }
}

static void close_options_menu(HWND hwnd, BOOL exit_config) {
    BOOL was_from_config = g_menu_from_config;
    stop_all_capture(hwnd);
    end_slider_drag(hwnd);
    g_menu_from_config = FALSE;
    g_hover_tab = -1;
    g_hover_return = FALSE;
    InterlockedExchange(&g_menu_open, 0);
    options_save();
    g_bars_dirty = TRUE;
    present_to_window(hwnd, NULL);
    /* When returning from a unified Configure tab, exit NScripter's *config screen
     * cleanly back to the Title Screen / In-Game Menu / Music Room. */
    if (exit_config && was_from_config && check_on_config_screen()) {
        LPARAM lpt = MAKELPARAM(400, 300);
        PostMessageA(hwnd, WM_MGQ_RAW_MOUSE, WM_RBUTTONDOWN, lpt);
        PostMessageA(hwnd, WM_MGQ_RAW_MOUSE, WM_RBUTTONUP,   lpt);
    }
}

static void open_options_menu_tab(HWND hwnd, int tab, BOOL from_config) {
    stop_all_capture(hwnd);
    end_slider_drag(hwnd);
    POINT sp;
    PFN_GetCursorPos pGetCP = g_orig_getcursorpos ? g_orig_getcursorpos : GetCursorPos;
    if (pGetCP(&sp)) { g_last_hover_sx = sp.x; g_last_hover_sy = sp.y; }
    g_menu_from_config = from_config;
    g_hover_tab = -1;
    g_hover_return = FALSE;
    if (tab >= 0 && tab < OPT_TAB_COUNT) {
        g_menu_tab = tab;
        g_menu_row = 0;
    }
    InterlockedExchange(&g_menu_open, 1);
    int n = tab_row_count(g_menu_tab);
    if (g_menu_row >= n) g_menu_row = 0;
    present_to_window(hwnd, NULL);
}

static void open_options_menu(HWND hwnd) {
    BOOL on_cfg = check_on_config_screen();
    open_options_menu_tab(hwnd, on_cfg ? 0 : g_menu_tab, on_cfg);
}

static void handle_menu_nav(HWND hwnd, int action) {
    if (is_capturing_any()) {
        if (action == PM_CANCEL) {
            stop_all_capture(hwnd);
            present_to_window(hwnd, NULL);
        }
        return;
    }
    int n = tab_row_count(g_menu_tab);
    switch (action) {
        case PM_UP:
            g_menu_row = (g_menu_row - 1 + n) % n;
            present_to_window(hwnd, NULL);
            break;
        case PM_DOWN:
            g_menu_row = (g_menu_row + 1) % n;
            present_to_window(hwnd, NULL);
            break;
        case PM_LEFT:
            adjust_option(hwnd, -1);
            break;
        case PM_RIGHT:
            adjust_option(hwnd, 1);
            break;
        case PM_OK:
            activate_option(hwnd);
            break;
        case PM_CANCEL:
            close_options_menu(hwnd, TRUE);
            break;
        case PM_PREVTAB:
            if (g_menu_from_config && g_menu_tab == 0) {
                close_options_menu(hwnd, FALSE);
                break;
            }
            g_menu_tab = (g_menu_tab + OPT_TAB_COUNT - 1) % OPT_TAB_COUNT;
            g_menu_row = 0;
            present_to_window(hwnd, NULL);
            break;
        case PM_NEXTTAB:
            if (g_menu_from_config && g_menu_tab == OPT_TAB_COUNT - 1) {
                close_options_menu(hwnd, FALSE);
                break;
            }
            g_menu_tab = (g_menu_tab + 1) % OPT_TAB_COUNT;
            g_menu_row = 0;
            present_to_window(hwnd, NULL);
            break;
    }
}

/* Trigger an in-game NScripter dialogue mini-button by ID (e.g. 2=WINDOW, 3=SAVE, 4=LOAD, 6=AUTO).
 * Guards with *NS_IN_TEXTWAIT and optional ID-3 co-presence so battle/town/Monsterpedia buttons
 * are never clicked, and dispatches directly to NScripter in 800x600 space without double-remapping. */
static BOOL trigger_mini_button_by_id(HWND hwnd, int target_id, BOOL require_save_id) {
    if (*NS_IN_TEXTWAIT == 0) return FALSE;
    WNDPROC orig = g_orig_wndproc;
    if (!orig) return FALSE;
    int raw = *NS_BTN_COUNT_PTR;
    if (raw <= 0 || raw > 512) return FALSE;
    int target_cx = -1, target_cy = -1;
    BOOL has_save_id = !require_save_id;
    for (int i = 0; i < raw; i++) {
        int id = NS_BTN_ID_ARR[i];
        int x1 = NS_BTN_X1_ARR[i], y1 = NS_BTN_Y1_ARR[i];
        int x2 = NS_BTN_X2_ARR[i], y2 = NS_BTN_Y2_ARR[i];
        if (x2 <= x1 || y2 <= y1) continue;
        if (id == 3) has_save_id = TRUE;
        if (id == target_id && target_cx < 0) {
            target_cx = (x1 + x2) / 2;
            target_cy = (y1 + y2) / 2;
        }
    }
    if (!has_save_id || target_cx < 0 || target_cx >= GAME_W || target_cy < 0 || target_cy >= GAME_H) {
        return FALSE;
    }
    /* Queue 3 raw 800x600 mouse messages so NScripter's textbtnwait processes WM_MOUSEMOVE
     * (updating hovered button ebp) on one DispatchMessageA turn before WM_LBUTTONUP clicks it. */
    LPARAM lpt = MAKELPARAM(target_cx, target_cy);
    PostMessageA(hwnd, WM_MGQ_RAW_MOUSE, WM_MOUSEMOVE,   lpt);
    PostMessageA(hwnd, WM_MGQ_RAW_MOUSE, WM_LBUTTONDOWN, lpt);
    PostMessageA(hwnd, WM_MGQ_RAW_MOUSE, WM_LBUTTONUP,   lpt);
    return TRUE;
}

static BOOL apply_slider_at_x(HWND hwnd, int gx) {
    if (!((g_menu_tab == 0 && g_menu_row == 6) || (g_menu_tab == 1 && g_menu_row <= 2))) return FALSE;
    int gx1 = CFG_SLIDER_X1, gx2 = CFG_SLIDER_X2;
    int pct = clamp_i(((gx - gx1) * 100) / (gx2 - gx1), 0, 100);
    if (g_menu_tab == 0 && g_menu_row == 6) {
        int br = ((pct * 80) / 100) - 40;
        int nb = clamp_i(((br + (br >= 0 ? 5 : -5)) / 10) * 10, -40, 40);
        if (nb == g_opt.brightness) return TRUE;
        g_opt.brightness = nb;
    } else {
        int v = ((pct + 2) / 5) * 5;
        int *dst = (g_menu_row == 0) ? &g_opt.master_vol : ((g_menu_row == 1) ? &g_opt.bgm_vol : &g_opt.se_vol);
        if (*dst == v) return TRUE;
        *dst = v;
        audio_apply_live();
    }
    options_save();
    present_to_window(hwnd, NULL);
    return TRUE;
}

/* =========================================================================
 * Main Window Subclass (Cursor Auto-Hide, Scaling, Mouse Remap, Keys, Overlay)
 * ========================================================================= */
static LRESULT CALLBACK mgq_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WNDPROC orig = g_orig_wndproc;

    if (msg == WM_MGQ_APPLY_DISPLAY) {
        apply_display_mode(hwnd, (BOOL)wp);
        return 0;
    }
    if (msg == WM_MGQ_APPLY_AUDIO) {
        audio_apply_live();
        return 0;
    }
    if (msg == WM_MGQ_TOGGLE_MENU) {
        if (InterlockedCompareExchange(&g_menu_open, 0, 0) != 0) close_options_menu(hwnd, TRUE);
        else open_options_menu(hwnd);
        return 0;
    }
    if (msg == WM_MGQ_CONFIG_TAB) {
        if (InterlockedCompareExchange(&g_menu_open, 0, 0) == 0 && check_on_config_screen()) {
            int tab = ((int)wp < 0) ? (OPT_TAB_COUNT - 1) : 0;
            open_options_menu_tab(hwnd, tab, TRUE);
        }
        return 0;
    }
    if (msg == WM_MGQ_TOGGLE_FS) {
        if (g_opt.display_mode == 2 || g_opt.display_mode == 3) {
            g_opt.display_mode = (g_last_win_mode == 1) ? 1 : 0;
        } else {
            g_last_win_mode = (g_opt.display_mode == 1) ? 1 : 0;
            g_opt.display_mode = 2;
        }
        apply_display_mode(hwnd, TRUE);
        options_save();
        return 0;
    }
    if (msg == WM_TIMER && wp == MGQ_CAPTURE_TIMER_ID) {
        if (is_capturing_any()) {
            LONG rem = (LONG)(g_capture_deadline - GetTickCount());
            if (rem <= 0) {
                stop_all_capture(hwnd);
                present_to_window(hwnd, NULL);
            } else {
                int secs = (int)((rem + 999) / 1000);
                if (secs > 4) secs = 4;
                if (secs != g_capture_last_secs) {
                    g_capture_last_secs = secs;
                    present_to_window(hwnd, NULL);
                }
            }
        } else {
            KillTimer(hwnd, MGQ_CAPTURE_TIMER_ID);
        }
        return 0;
    }
    if (msg == WM_MGQ_PAD_CAPTURED) {
        if (InterlockedCompareExchange(&g_capturing_pad, 0, 0) != 0 &&
            (LONG)lp == InterlockedCompareExchange(&g_capture_pad_gen, 0, 0)) {
            DWORD bit = (DWORD)wp;
            if (is_bindable_pad_bit(bit)) {
                rebind_pad_action(g_capture_pad_act, bit);
            }
            stop_all_capture(hwnd);
            present_to_window(hwnd, NULL);
        }
        return 0;
    }
    if (msg == WM_MGQ_RAW_MOUSE) {
        UINT raw_msg = (UINT)wp;
        WPARAM raw_wp = (raw_msg == WM_LBUTTONDOWN) ? MK_LBUTTON
                      : (raw_msg == WM_RBUTTONDOWN) ? MK_RBUTTON : 0;
        return orig ? CallWindowProcA(orig, hwnd, raw_msg, raw_wp, lp) : 0;
    }
    if (msg == WM_MGQ_PAD_MENU) {
        if (InterlockedCompareExchange(&g_menu_open, 0, 0) != 0) {
            handle_menu_nav(hwnd, (int)wp);
        }
        return 0;
    }
    if (msg == WM_MGQ_REDRAW) {
        present_to_window(hwnd, NULL);
        return 0;
    }
    if (msg == WM_CAPTURECHANGED) {
        g_dragging_slider = FALSE;
        return orig ? CallWindowProcA(orig, hwnd, msg, wp, lp) : DefWindowProcA(hwnd, msg, wp, lp);
    }
    if (msg == WM_KILLFOCUS) {
        BOOL was_cap = is_capturing_any();
        stop_all_capture(hwnd);
        end_slider_drag(hwnd);
        g_eat_lbuttonup = FALSE;
        g_eat_rbuttonup = FALSE;
        g_eat_next_char = FALSE;
        InterlockedExchange(&g_suppress_repeat_vk, 0);
        if (was_cap) present_to_window(hwnd, NULL);
        return orig ? CallWindowProcA(orig, hwnd, msg, wp, lp) : DefWindowProcA(hwnd, msg, wp, lp);
    }
    if (msg == WM_COMMAND) {
        WORD cmd = LOWORD(wp);
        if (cmd == 0x9C5Du || cmd == 0x9C42u || cmd == 0x9C43u) {
            mgq_gpu_hide();
            LRESULT res = orig ? CallWindowProcA(orig, hwnd, msg, wp, lp) : 0;
            g_native_fs = ns_is_native_fs();
            g_opt.display_mode = g_native_fs ? 3 : ((g_last_win_mode == 1) ? 1 : 0);
            if (!g_native_fs) {
                apply_display_mode(hwnd, TRUE);
            }
            options_save();
            g_bars_dirty = TRUE;
            return res;
        }
    }

    if (msg == WM_ERASEBKGND && g_frame_dc) {
        g_bars_dirty = TRUE;
        return 1;
    }
    if (msg == WM_GETMINMAXINFO && g_opt.display_mode == 0 && g_opt.resizable_window) {
        RECT r = {0, 0, 400, 300};
        AdjustWindowRectEx(&r, GetWindowLongA(hwnd, GWL_STYLE), GetMenu(hwnd) != NULL,
                           GetWindowLongA(hwnd, GWL_EXSTYLE));
        MINMAXINFO *info = (MINMAXINFO *)lp;
        info->ptMinTrackSize.x = r.right - r.left;
        info->ptMinTrackSize.y = r.bottom - r.top;
        return 0;
    }
    if (msg == WM_WINDOWPOSCHANGING && g_opt.display_mode == 0 && g_opt.resizable_window) {
        WINDOWPOS *pos = (WINDOWPOS *)lp;
        if (!(pos->flags & SWP_NOSIZE)) pos->flags |= SWP_NOCOPYBITS;
    }
    if (msg == WM_ENTERSIZEMOVE) g_sizing = TRUE;
    if (msg == WM_EXITSIZEMOVE) g_sizing = FALSE;
    if (msg == WM_SIZE) {
        g_bars_dirty = TRUE;
        if (wp == SIZE_MINIMIZED) g_save_size = FALSE;
        if (wp != SIZE_MINIMIZED && g_frame_dc && !g_native_fs) {
            /* During a drag, paint the cached frame directly. Reset the GPU
             * backbuffer only once sizing settles, including WM-driven snaps. */
            g_save_size = !g_applying_display && g_opt.display_mode == 0 &&
                          g_opt.resizable_window && wp == SIZE_RESTORED;
            g_resize_pending = SetTimer(hwnd, MGQ_RESIZE_TIMER_ID, 140, NULL) != 0;
            mgq_gpu_hide();
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
    }
    if ((msg == WM_TIMER && wp == MGQ_RESIZE_TIMER_ID) ||
        (msg == WM_EXITSIZEMOVE && g_resize_pending)) {
        if (g_sizing) return 0;
        KillTimer(hwnd, MGQ_RESIZE_TIMER_ID);
        g_resize_pending = FALSE;
        RECT rc;
        if (g_save_size && !IsIconic(hwnd) && !IsZoomed(hwnd) &&
            GetClientRect(hwnd, &rc) && rc.right >= 400 && rc.bottom >= 300 &&
            (rc.right != g_opt.window_w || rc.bottom != g_opt.window_h)) {
            g_opt.window_w = rc.right;
            g_opt.window_h = rc.bottom;
            options_save();
        }
        g_save_size = FALSE;
        if (!IsIconic(hwnd)) present_to_window(hwnd, NULL);
        if (msg == WM_TIMER) return 0;
    }

    if (msg == WM_PAINT) {
        /* The engine updates its frame during WM_PAINT. Only use the cache
         * during resize or while our overlay owns the window. */
        if (g_frame_dc && (g_resize_pending || InterlockedCompareExchange(&g_menu_open, 0, 0))) {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            g_bars_dirty = TRUE;
            present_to_window(hwnd, hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        g_bars_dirty = TRUE;
    }

    if (msg == WM_MOUSEWHEEL && InterlockedCompareExchange(&g_menu_open, 0, 0) != 0) {
        return 0;
    }
    if (msg == WM_CHAR) {
        if (InterlockedCompareExchange(&g_menu_open, 0, 0) != 0) return 0;
        if (g_eat_next_char) { g_eat_next_char = FALSE; return 0; }
    }

    if (msg == WM_SETCURSOR) {
        if (LOWORD(lp) == HTCLIENT &&
            InterlockedCompareExchange(&g_menu_open, 0, 0) == 0 &&
            g_opt.auto_hide_cursor &&
            InterlockedCompareExchange(&g_hide_cursor, 0, 0) != 0) {
            SetCursor(NULL);
            return TRUE;
        }
    }

    /* Mouse handling: Options overlay, Config pill button, and scaled-window coordinate remap */
    if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP ||
        msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP ||
        msg == WM_RBUTTONDBLCLK) {
        int raw_x = (int)(short)LOWORD(lp);
        int raw_y = (int)(short)HIWORD(lp);
        int gx, gy;
        BOOL inside = client_to_game_xy(hwnd, raw_x, raw_y, &gx, &gy);
        /* Letterbox bars should not advance dialogue or click edge buttons. */
        if (!inside && !g_dragging_slider && msg != WM_MOUSEMOVE) {
            if (msg == WM_LBUTTONUP) g_eat_lbuttonup = FALSE;
            if (msg == WM_RBUTTONUP) g_eat_rbuttonup = FALSE;
            return 0;
        }

        if (msg == WM_MOUSEMOVE && InterlockedCompareExchange(&g_hide_cursor, 0, 0) != 0) {
            DWORD age = GetTickCount() - (DWORD)InterlockedCompareExchange(&g_synth_tick, 0, 0);
            int sx = (int)InterlockedCompareExchange(&g_synth_cx, 0, 0);
            int sy = (int)InterlockedCompareExchange(&g_synth_cy, 0, 0);
            if (age > 60u && (iabs32(raw_x - sx) > 6 || iabs32(raw_y - sy) > 6)) {
                InterlockedExchange(&g_hide_cursor, 0);
                PostMessageA(hwnd, WM_SETCURSOR, (WPARAM)hwnd, MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
            }
        }

        if (msg == WM_LBUTTONUP && g_eat_lbuttonup) { g_eat_lbuttonup = FALSE; return 0; }
        if (msg == WM_RBUTTONUP && g_eat_rbuttonup) { g_eat_rbuttonup = FALSE; return 0; }

        if (InterlockedCompareExchange(&g_menu_open, 0, 0) != 0) {
            if (msg == WM_LBUTTONUP) {
                end_slider_drag(hwnd);
                return 0;
            }
            if (msg == WM_RBUTTONDOWN) {
                end_slider_drag(hwnd);
                g_eat_rbuttonup = TRUE;
                handle_menu_nav(hwnd, PM_CANCEL);
            } else if (msg == WM_MOUSEMOVE && !is_capturing_any()) {
                if (g_dragging_slider && (wp & MK_LBUTTON)) {
                    apply_slider_at_x(hwnd, gx);
                    return 0;
                }
                end_slider_drag(hwnd);
                int ht = hit_test_tab(g_menu_from_config, gx, gy);
                BOOL hr = is_in_return_btn(gx, gy);
                BOOL dirty = FALSE;
                if (ht != g_hover_tab) { g_hover_tab = ht; dirty = TRUE; }
                if (hr != g_hover_return) { g_hover_return = hr; dirty = TRUE; }
                /* Only hover-select rows when the physical screen cursor actually moves,
                 * so resizing/re-centering the window under a stationary mouse doesn't steal keyboard focus. */
                POINT sp;
                PFN_GetCursorPos pGetCP = g_orig_getcursorpos ? g_orig_getcursorpos : GetCursorPos;
                if (pGetCP(&sp) && (sp.x != g_last_hover_sx || sp.y != g_last_hover_sy)) {
                    g_last_hover_sx = sp.x;
                    g_last_hover_sy = sp.y;
                    int list_y1 = 64, row_h = 44;
                    get_list_geom(g_menu_tab, &list_y1, &row_h);
                    int n = tab_row_count(g_menu_tab);
                    if (gx >= CFG_ROW_X1 && gx <= CFG_ROW_X2 && gy >= list_y1 && gy < list_y1 + n * row_h) {
                        int nr = (gy - list_y1) / row_h;
                        if (nr != g_menu_row) { g_menu_row = nr; dirty = TRUE; }
                    }
                }
                if (dirty) present_to_window(hwnd, NULL);
            } else if ((msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) &&
                       !is_capturing_any()) {
                /* Header tab clicks */
                int ht = hit_test_tab(g_menu_from_config, gx, gy);
                if (ht >= 0) {
                    if (g_menu_from_config) {
                        if (ht == 0) {
                            g_eat_lbuttonup = TRUE;
                            close_options_menu(hwnd, FALSE);
                        } else {
                            g_menu_tab = ht - 1;
                            g_menu_row = 0;
                            present_to_window(hwnd, NULL);
                        }
                    } else {
                        g_menu_tab = ht;
                        g_menu_row = 0;
                        present_to_window(hwnd, NULL);
                    }
                    return 0;
                }
                /* Bottom-left Return button click */
                if (is_in_return_btn(gx, gy)) {
                    g_eat_lbuttonup = TRUE;
                    close_options_menu(hwnd, TRUE);
                    return 0;
                }
                /* Row click */
                int list_y1 = 64, row_h = 44;
                get_list_geom(g_menu_tab, &list_y1, &row_h);
                int n = tab_row_count(g_menu_tab);
                if (gx >= CFG_ROW_X1 && gx <= CFG_ROW_X2 && gy >= list_y1 && gy < list_y1 + n * row_h) {
                    g_menu_row = (gy - list_y1) / row_h;
                    /* Slider direct click / drag */
                    if ((g_menu_tab == 0 && g_menu_row == 6) || (g_menu_tab == 1 && g_menu_row <= 2)) {
                        if (gx >= CFG_SLIDER_X1 - 8 && gx <= CFG_SLIDER_X2 + 8) {
                            g_dragging_slider = TRUE;
                            SetCapture(hwnd);
                            apply_slider_at_x(hwnd, gx);
                            return 0;
                        }
                    }
                    /* Choice row left arrow (<) decrements; value or right arrow increments */
                    BOOL is_rebind = (g_menu_tab == 2) || (g_menu_tab == 3 && g_menu_row >= 1 && g_menu_row <= PACT_COUNT);
                    BOOL is_action = (g_menu_tab == 2 && g_menu_row == ACT_COUNT) ||
                                     (g_menu_tab == 3 && g_menu_row == PACT_COUNT + 1) ||
                                     (g_menu_tab == 4 && g_menu_row == 3);
                    if (!is_rebind && !is_action && gx >= CFG_CHOICE_X1 - 4 && gx <= CFG_CHOICE_X1 + 36) {
                        adjust_option(hwnd, -1);
                        return 0;
                    }
                    activate_option(hwnd);
                }
            }
            return 0;
        }

        if (msg == WM_LBUTTONDOWN) g_eat_lbuttonup = FALSE;
        if (msg == WM_RBUTTONDOWN) g_eat_rbuttonup = FALSE;

        /* Unified native Configure header tab strip on MGQ's *config screen (Game tab) */
        if (g_on_config_screen) {
            int ht = hit_test_tab(TRUE, gx, gy);
            if (msg == WM_MOUSEMOVE && ht != g_hover_tab) {
                g_hover_tab = ht;
                present_to_window(hwnd, NULL);
            }
            if ((msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) && ht >= 0) {
                g_eat_lbuttonup = TRUE;
                if (ht > 0) open_options_menu_tab(hwnd, ht - 1, TRUE);
                return 0;
            }
        }

        /* Forward remapped 800x600 coordinates to NScripter */
        lp = MAKELPARAM(gx, gy);
        return orig ? CallWindowProcA(orig, hwnd, msg, wp, lp) : DefWindowProcA(hwnd, msg, wp, lp);
    }

    /* Keyboard handling: Options overlay, Key capture, and Rebindable Keys */
    if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
        WORD vk = (WORD)wp;
        BOOL first_press = ((lp & 0x40000000L) == 0);
        BOOL alt_down = (msg == WM_SYSKEYDOWN && (lp & 0x20000000L) != 0);
        /* Never intercept Alt+F4, Alt+Tab, or Alt+Enter (WM_COMMAND syncs native fullscreen state) */
        if (alt_down) {
            return orig ? CallWindowProcA(orig, hwnd, msg, wp, lp) : DefWindowProcA(hwnd, msg, wp, lp);
        }
        g_eat_next_char = FALSE;
        {
            LONG sup = InterlockedCompareExchange(&g_suppress_repeat_vk, 0, 0);
            if (sup) {
                if ((LONG)vk == sup && !first_press) { g_eat_next_char = TRUE; return 0; }
                if (first_press) InterlockedExchange(&g_suppress_repeat_vk, 0);
            }
        }
        if (InterlockedCompareExchange(&g_menu_open, 0, 0) != 0) {
            if (InterlockedCompareExchange(&g_capturing_pad, 0, 0) != 0) {
                if (first_press && vk == VK_ESCAPE) {
                    InterlockedExchange(&g_suppress_repeat_vk, (LONG)vk);
                    stop_all_capture(hwnd);
                    present_to_window(hwnd, NULL);
                }
                return 0;
            }
            if (InterlockedCompareExchange(&g_capturing_key, 0, 0) != 0) {
                if (!first_press) return 0;
                if (vk == VK_ESCAPE && g_capture_act != ACT_CANCEL) {
                    InterlockedExchange(&g_suppress_repeat_vk, (LONG)vk);
                    stop_all_capture(hwnd);
                    present_to_window(hwnd, NULL);
                    return 0;
                }
                if (is_bindable_vk(vk)) {
                    InterlockedExchange(&g_suppress_repeat_vk, (LONG)vk);
                    rebind_action_key(g_capture_act, vk);
                    stop_all_capture(hwnd);
                    present_to_window(hwnd, NULL);
                }
                return 0;
            }
            if (vk == VK_UP) handle_menu_nav(hwnd, PM_UP);
            else if (vk == VK_DOWN) handle_menu_nav(hwnd, PM_DOWN);
            else if (vk == VK_LEFT) handle_menu_nav(hwnd, PM_LEFT);
            else if (vk == VK_RIGHT) handle_menu_nav(hwnd, PM_RIGHT);
            else if (vk == VK_RETURN || vk == VK_SPACE) {
                if (first_press) handle_menu_nav(hwnd, PM_OK);
            } else if (vk == VK_ESCAPE || vk == g_opt.keys[ACT_OPTIONS]) {
                if (first_press) {
                    InterlockedExchange(&g_suppress_repeat_vk, (LONG)vk);
                    g_eat_next_char = TRUE;
                    handle_menu_nav(hwnd, PM_CANCEL);
                }
            } else if (vk == 'Q' || vk == VK_PRIOR) {
                if (first_press) handle_menu_nav(hwnd, PM_PREVTAB);
            } else if (vk == 'W' || vk == VK_NEXT || vk == VK_TAB) {
                if (first_press) handle_menu_nav(hwnd, PM_NEXTTAB);
            }
            return 0;
        }

        /* Unified Configure tab switching directly from MGQ's native *config screen (Game tab) */
        if (g_on_config_screen) {
            if (vk == 'Q' || vk == VK_PRIOR) {
                g_eat_next_char = TRUE;
                if (first_press) open_options_menu_tab(hwnd, OPT_TAB_COUNT - 1, TRUE);
                return 0;
            }
            if (vk == 'W' || vk == VK_NEXT || vk == VK_TAB) {
                g_eat_next_char = TRUE;
                if (first_press) open_options_menu_tab(hwnd, 0, TRUE);
                return 0;
            }
        }

        /* Open Configure hotkey (one-shot, ignore OS key-repeat) */
        if (vk == g_opt.keys[ACT_OPTIONS]) {
            g_eat_next_char = TRUE;
            if (first_press) open_options_menu(hwnd);
            return 0;
        }
        /* Toggle Windowed Fullscreen hotkey (one-shot, ignore OS key-repeat) */
        if (vk == g_opt.keys[ACT_FULLSCREEN]) {
            g_eat_next_char = TRUE;
            if (first_press) PostMessageA(hwnd, WM_MGQ_TOGGLE_FS, 0, 0);
            return 0;
        }
        /* Rebound actions (eat paired WM_CHAR so printable keys don't leak into NScripter's WM_CHAR handler) */
        if (vk == g_opt.keys[ACT_ADVANCE] && vk != VK_RETURN && vk != VK_SPACE) {
            g_eat_next_char = TRUE;
            if (orig) {
                CallWindowProcA(orig, hwnd, msg, VK_RETURN, lp);
                CallWindowProcA(orig, hwnd, WM_CHAR, VK_RETURN, lp);
            }
            return 0;
        }
        if (vk == g_opt.keys[ACT_CANCEL] && vk != VK_ESCAPE) {
            g_eat_next_char = TRUE;
            return orig ? CallWindowProcA(orig, hwnd, msg, VK_ESCAPE, lp) : 0;
        }
        if (vk == g_opt.keys[ACT_SKIP] && vk != VK_CONTROL) {
            g_eat_next_char = TRUE;
            return orig ? CallWindowProcA(orig, hwnd, msg, VK_CONTROL, lp) : 0;
        }
        if (vk == g_opt.keys[ACT_BACKLOG_UP] && vk != VK_PRIOR && vk != VK_UP) {
            g_eat_next_char = TRUE;
            PostMessageA(hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
            return 0;
        }
        if (vk == g_opt.keys[ACT_SCROLL_DN] && vk != VK_NEXT && vk != VK_DOWN) {
            g_eat_next_char = TRUE;
            PostMessageA(hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0);
            return 0;
        }
        if (vk == g_opt.keys[ACT_AUTO] && *NS_IN_TEXTWAIT != 0) {
            if (!first_press || trigger_mini_button_by_id(hwnd, 6, FALSE)) { g_eat_next_char = TRUE; return 0; }
        }
        if (vk == g_opt.keys[ACT_HIDE_BOX] && *NS_IN_TEXTWAIT != 0) {
            if (!first_press || trigger_mini_button_by_id(hwnd, 2, FALSE)) { g_eat_next_char = TRUE; return 0; }
        }
        if (vk == g_opt.keys[ACT_QSAVE] && *NS_IN_TEXTWAIT != 0) {
            if (!first_press || trigger_mini_button_by_id(hwnd, 3, FALSE)) { g_eat_next_char = TRUE; return 0; }
        }
        if (vk == g_opt.keys[ACT_QLOAD] && *NS_IN_TEXTWAIT != 0) {
            if (!first_press || trigger_mini_button_by_id(hwnd, 4, TRUE)) { g_eat_next_char = TRUE; return 0; }
        }
    }

    if (msg == WM_KEYUP || msg == WM_SYSKEYUP) {
        if (msg == WM_SYSKEYUP && (lp & 0x20000000L) != 0) {
            return orig ? CallWindowProcA(orig, hwnd, msg, wp, lp) : DefWindowProcA(hwnd, msg, wp, lp);
        }
        WORD vk = (WORD)wp;
        if (InterlockedCompareExchange(&g_suppress_repeat_vk, 0, 0) == (LONG)vk) {
            InterlockedExchange(&g_suppress_repeat_vk, 0);
            return 0;
        }
        if (InterlockedCompareExchange(&g_menu_open, 0, 0) != 0) return 0;
        if (vk == g_opt.keys[ACT_ADVANCE] && vk != VK_RETURN && vk != VK_SPACE) {
            return orig ? CallWindowProcA(orig, hwnd, msg, VK_RETURN, lp) : 0;
        }
        if (vk == g_opt.keys[ACT_CANCEL] && vk != VK_ESCAPE) {
            return orig ? CallWindowProcA(orig, hwnd, msg, VK_ESCAPE, lp) : 0;
        }
        if (vk == g_opt.keys[ACT_SKIP] && vk != VK_CONTROL) {
            return orig ? CallWindowProcA(orig, hwnd, msg, VK_CONTROL, lp) : 0;
        }
    }

    if (msg == WM_NCDESTROY) {
        mgq_gpu_shutdown();
        if (orig) {
            SetWindowLongA(hwnd, GWL_WNDPROC, (LONG)(intptr_t)orig);
            g_orig_wndproc = NULL;
        }
    }

    return orig ? CallWindowProcA(orig, hwnd, msg, wp, lp) : DefWindowProcA(hwnd, msg, wp, lp);
}

/* =========================================================================
 * XInput Controller Support & Focus/Capture Watcher Thread
 * ========================================================================= */
typedef struct {
    int id;
    int x1, y1, x2, y2;
    int cx, cy;
    int raw_idx;
} NavBtn;

#define XINPUT_GAMEPAD_DPAD_UP        0x0001
#define XINPUT_GAMEPAD_DPAD_DOWN      0x0002
#define XINPUT_GAMEPAD_DPAD_LEFT      0x0004
#define XINPUT_GAMEPAD_DPAD_RIGHT     0x0008
#define XINPUT_GAMEPAD_START          0x0010
#define XINPUT_GAMEPAD_BACK           0x0020
#define XINPUT_GAMEPAD_LEFT_SHOULDER  0x0100
#define XINPUT_GAMEPAD_RIGHT_SHOULDER 0x0200
#define XINPUT_GAMEPAD_A              0x1000
#define XINPUT_GAMEPAD_B              0x2000
#define XINPUT_GAMEPAD_X              0x4000
#define XINPUT_GAMEPAD_Y              0x8000

#define STICK_NAV_DEADZONE            14000
#define STICK_MOUSE_DEADZONE          7849
#define XINPUT_TRIGGER_THRESHOLD      60

typedef struct {
    WORD  wButtons;
    BYTE  bLeftTrigger;
    BYTE  bRightTrigger;
    SHORT sThumbLX;
    SHORT sThumbLY;
    SHORT sThumbRX;
    SHORT sThumbRY;
} MGQ_XINPUT_GAMEPAD;

typedef struct {
    DWORD              dwPacketNumber;
    MGQ_XINPUT_GAMEPAD Gamepad;
} MGQ_XINPUT_STATE;

typedef DWORD (WINAPI *PFN_XInputGetState)(DWORD dwUserIndex, MGQ_XINPUT_STATE *pState);

static void set_cursor_hidden(HWND main_hwnd, BOOL hide) {
    if (!g_opt.auto_hide_cursor) hide = FALSE;
    LONG want = hide ? 1 : 0;
    if (InterlockedExchange(&g_hide_cursor, want) != want) {
        PostMessageA(main_hwnd, WM_SETCURSOR, (WPARAM)main_hwnd, MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
    }
}

static PFN_XInputGetState load_xinput(void) {
    static const char *dlls[] = { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" };
    for (int i = 0; i < 3; i++) {
        HMODULE h = LoadLibraryA(dlls[i]);
        if (h) {
            PFN_XInputGetState fn = (PFN_XInputGetState)(void *)GetProcAddress(h, "XInputGetState");
            if (fn) return fn;
        }
    }
    return NULL;
}

static void send_key(WORD vk, BOOL down) {
    INPUT in;
    zero_mem(&in, sizeof(in));
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = (WORD)MapVirtualKeyA(vk, MAPVK_VK_TO_VSC);
    in.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    if (vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT ||
        vk == VK_PRIOR || vk == VK_NEXT) {
        in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    }
    SendInput(1, &in, sizeof(INPUT));
}

static void tap_key(WORD vk) {
    send_key(vk, TRUE);
    Sleep(32);
    send_key(vk, FALSE);
}

static void send_mouse_btn(DWORD flag) {
    INPUT in;
    zero_mem(&in, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = flag;
    SendInput(1, &in, sizeof(INPUT));
}

static void send_mouse_wheel(int delta) {
    INPUT in;
    zero_mem(&in, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_WHEEL;
    in.mi.mouseData = (DWORD)delta;
    SendInput(1, &in, sizeof(INPUT));
}

static BOOL cursor_targets_game(HWND main_hwnd, DWORD my_pid) {
    POINT pt;
    RECT rc;
    PFN_GetCursorPos pGetCP = g_orig_getcursorpos ? g_orig_getcursorpos : GetCursorPos;
    if (!pGetCP(&pt) || !GetClientRect(main_hwnd, &rc)) return FALSE;
    POINT tl = { rc.left, rc.top };
    POINT br = { rc.right, rc.bottom };
    ClientToScreen(main_hwnd, &tl);
    ClientToScreen(main_hwnd, &br);
    if (pt.x < tl.x || pt.x >= br.x || pt.y < tl.y || pt.y >= br.y) return FALSE;
    HWND under = WindowFromPoint(pt);
    if (!under) return FALSE;
    DWORD under_pid = 0;
    GetWindowThreadProcessId(under, &under_pid);
    return (under_pid == my_pid);
}

static void move_cursor_game_xy(HWND main_hwnd, int gx, int gy, BOOL hide_cursor) {
    int cx = 0, cy = 0;
    game_to_client_xy(main_hwnd, gx, gy, &cx, &cy);
    InterlockedExchange(&g_synth_cx, (LONG)cx);
    InterlockedExchange(&g_synth_cy, (LONG)cy);
    InterlockedExchange(&g_synth_tick, (LONG)GetTickCount());
    set_cursor_hidden(main_hwnd, hide_cursor);
    POINT pt = { cx, cy };
    ClientToScreen(main_hwnd, &pt);
    SetCursorPos(pt.x, pt.y);
    PostMessageA(main_hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(cx, cy));
}

static BOOL get_cursor_game_xy(HWND main_hwnd, int *out_gx, int *out_gy) {
    POINT pt;
    PFN_GetCursorPos pGetCP = g_orig_getcursorpos ? g_orig_getcursorpos : GetCursorPos;
    if (!pGetCP(&pt)) return FALSE;
    ScreenToClient(main_hwnd, &pt);
    client_to_game_xy(main_hwnd, pt.x, pt.y, out_gx, out_gy);
    return TRUE;
}

static void click_game_xy(HWND main_hwnd, DWORD my_pid, int gx, int gy) {
    move_cursor_game_xy(main_hwnd, gx, gy, TRUE);
    Sleep(18);
    if (cursor_targets_game(main_hwnd, my_pid)) {
        send_mouse_btn(MOUSEEVENTF_LEFTDOWN);
        Sleep(28);
        send_mouse_btn(MOUSEEVENTF_LEFTUP);
    }
}

static void advance_dialogue(HWND main_hwnd, DWORD my_pid) {
    click_game_xy(main_hwnd, my_pid, SAFE_DIALOGUE_X, SAFE_DIALOGUE_Y);
}

static int collect_buttons(NavBtn *out, int max_out, DWORD *out_sig, BOOL *out_is_saveload) {
    int raw_count = *NS_BTN_COUNT_PTR;
    if (raw_count < 0 || raw_count > 512) return -1;

    int n = 0;
    DWORD sig = 2166136261u;
    BOOL has_slot = FALSE, has_scroll = FALSE;

    for (int i = 0; i < raw_count && n < max_out; i++) {
        int id = NS_BTN_ID_ARR[i];
        int x1 = NS_BTN_X1_ARR[i];
        int y1 = NS_BTN_Y1_ARR[i];
        int x2 = NS_BTN_X2_ARR[i];
        int y2 = NS_BTN_Y2_ARR[i];
        int w  = NS_BTN_W_ARR[i];
        int h  = NS_BTN_H_ARR[i];

        if (w <= 0 || h <= 0 || x2 <= x1 || y2 <= y1) continue;
        if (x1 < -50 || y1 < -50 || x2 > 850 || y2 > 650) continue;
        if (x2 < 0 || y2 < 0 || x1 >= 800 || y1 >= 600) continue;

        if (id >= 301 && id <= 400) has_slot = TRUE;
        if (id == 203 || id == 204) has_scroll = TRUE;
        if (x1 >= 735 && w <= 70 && id >= 0 && id <= 100) continue;

        int slot = n;
        for (int j = 0; j < n; j++) {
            if (out[j].id == id) { slot = j; break; }
        }
        out[slot].id = id;
        out[slot].x1 = x1; out[slot].y1 = y1;
        out[slot].x2 = x2; out[slot].y2 = y2;
        out[slot].cx = (x1 + x2) / 2;
        out[slot].cy = (y1 + y2) / 2;
        out[slot].raw_idx = i;
        if (slot == n) n++;

        sig = (sig ^ (DWORD)id) * 16777619u;
        sig = (sig ^ ((((DWORD)x1) << 16) | ((DWORD)y1 & 0xFFFFu))) * 16777619u;
        sig = (sig ^ ((((DWORD)x2) << 16) | ((DWORD)y2 & 0xFFFFu))) * 16777619u;
    }

    if (*NS_BTN_COUNT_PTR != raw_count) return -1;
    for (int j = 0; j < n; j++) {
        int i = out[j].raw_idx;
        if (NS_BTN_ID_ARR[i] != out[j].id ||
            NS_BTN_X1_ARR[i] != out[j].x1 || NS_BTN_Y1_ARR[i] != out[j].y1 ||
            NS_BTN_X2_ARR[i] != out[j].x2 || NS_BTN_Y2_ARR[i] != out[j].y2) {
            return -1;
        }
    }

    *out_sig = sig ^ (DWORD)n;
    *out_is_saveload = (has_slot && has_scroll);
    return n;
}

static int find_btn_by_id(const NavBtn *btns, int n, int id) {
    for (int i = 0; i < n; i++) if (btns[i].id == id) return i;
    return -1;
}

static int find_btn_at_xy(const NavBtn *btns, int n, int gx, int gy) {
    for (int i = 0; i < n; i++) {
        if (gx >= btns[i].x1 && gx <= btns[i].x2 && gy >= btns[i].y1 && gy <= btns[i].y2) return i;
    }
    return -1;
}

static int pick_default_btn(const NavBtn *btns, int n, BOOL is_saveload) {
    if (n <= 0) return -1;
    int best = -1;
    for (int i = 0; i < n; i++) {
        if (is_saveload && !(btns[i].id >= 301 && btns[i].id <= 400)) continue;
        if (best < 0 || btns[i].y1 < btns[best].y1 ||
            (btns[i].y1 == btns[best].y1 && btns[i].x1 < btns[best].x1)) {
            best = i;
        }
    }
    return (best >= 0) ? best : 0;
}

static int navigate_dir(const NavBtn *btns, int n, int cur, int dx, int dy, BOOL is_saveload, int *out_scroll) {
    *out_scroll = 0;
    if (n <= 0) return -1;
    if (cur < 0 || cur >= n) return pick_default_btn(btns, n, is_saveload);

    int cx = btns[cur].cx;
    int cy = btns[cur].cy;
    BOOL cur_is_slot = is_saveload && (btns[cur].id >= 301 && btns[cur].id <= 400);

    int best = -1;
    int best_score = 0x7FFFFFFF;
    for (int i = 0; i < n; i++) {
        if (i == cur) continue;
        if (cur_is_slot && dy != 0 && !(btns[i].id >= 301 && btns[i].id <= 400)) continue;
        int p = (btns[i].cx - cx) * dx + (btns[i].cy - cy) * dy;
        int c = iabs32((btns[i].cx - cx) * dy - (btns[i].cy - cy) * dx);
        if (p <= 6) continue;
        int score = p + c * 3;
        if (dx != 0 && c > 60) score += 200;
        if (dy != 0 && c > 120) score += 200;
        if (score < best_score) { best_score = score; best = i; }
    }
    if (best >= 0) return best;

    if (cur_is_slot && dy != 0) {
        *out_scroll = (dy < 0) ? WHEEL_DELTA : -WHEEL_DELTA;
        return cur;
    }

    int wrap = -1;
    int wrap_score = 0x7FFFFFFF;
    for (int i = 0; i < n; i++) {
        if (i == cur) continue;
        int p = (btns[i].cx - cx) * dx + (btns[i].cy - cy) * dy;
        int c = iabs32((btns[i].cx - cx) * dy - (btns[i].cy - cy) * dx);
        if (p >= -6) continue;
        int score = p + c * 4;
        if (dx != 0 && c > 80) continue;
        if (score < wrap_score) { wrap_score = score; wrap = i; }
    }
    return (wrap >= 0) ? wrap : cur;
}

typedef struct { BOOL held; DWORD next_tick; } RepeatState;

static BOOL poll_repeat(RepeatState *rs, BOOL pressed, DWORD now, DWORD delay_ms, DWORD repeat_ms) {
    if (pressed) {
        if (!rs->held) { rs->held = TRUE; rs->next_tick = now + delay_ms; return TRUE; }
        if ((LONG)(now - rs->next_tick) >= 0) { rs->next_tick = now + repeat_ms; return TRUE; }
    } else {
        rs->held = FALSE;
    }
    return FALSE;
}

static BOOL pad_action_edge(DWORD bit, DWORD newly_all, BOOL lb_fire, BOOL rb_fire) {
    if (bit == MGQ_PAD_LB) return lb_fire;
    if (bit == MGQ_PAD_RB) return rb_fire;
    return (newly_all & bit) != 0;
}

static BOOL pad_action_held(DWORD bit, DWORD all_btns, BOOL lb_pending, BOOL rb_pending) {
    if (bit == MGQ_PAD_LB) return !lb_pending && (all_btns & MGQ_PAD_LB) != 0;
    if (bit == MGQ_PAD_RB) return !rb_pending && (all_btns & MGQ_PAD_RB) != 0;
    return (all_btns & bit) != 0;
}

static BOOL xinput_state_active(const MGQ_XINPUT_STATE *st) {
    if (!st) return FALSE;
    if (st->Gamepad.wButtons != 0) return TRUE;
    if (st->Gamepad.bLeftTrigger > XINPUT_TRIGGER_THRESHOLD) return TRUE;
    if (st->Gamepad.bRightTrigger > XINPUT_TRIGGER_THRESHOLD) return TRUE;
    if (iabs32((int)st->Gamepad.sThumbLX) > STICK_NAV_DEADZONE ||
        iabs32((int)st->Gamepad.sThumbLY) > STICK_NAV_DEADZONE) return TRUE;
    if (iabs32((int)st->Gamepad.sThumbRX) > STICK_MOUSE_DEADZONE ||
        iabs32((int)st->Gamepad.sThumbRY) > STICK_MOUSE_DEADZONE) return TRUE;
    return FALSE;
}

static DWORD WINAPI pad_thread_proc(LPVOID param) {
    (void)param;
    PFN_XInputGetState pGetState = load_xinput();
    DWORD my_pid = GetCurrentProcessId();
    int active_slot = -1;
    WORD prev_btns = 0;
    DWORD prev_all = 0;
    DWORD prev_raw_all = 0;
    WORD suppress_btns = 0;
    BYTE suppress_ls = 0;
    BOOL suppress_lt = FALSE;
    BOOL suppress_rt = FALSE;
    BOOL was_focused = FALSE;
    BOOL was_in_dialog = FALSE;
    BOOL was_in_textwait = FALSE;
    WORD skip_held_vk = 0;
    BOOL lb_pending = FALSE;
    BOOL rb_pending = FALSE;
    DWORD lb_down_tick = 0;
    DWORD rb_down_tick = 0;
    BOOL pad_cap_active = FALSE;
    BOOL pad_cap_wait_rel = FALSE;
    BOOL pad_cap_sent = FALSE;
    LONG last_cap_gen = 0;

    DWORD last_sig = 0;
    BOOL last_was_saveload = FALSE;
    int stable_ticks = 0;
    BOOL autofocus_pending = FALSE;
    BOOL keep_row_on_focus = FALSE;
    int focused_id = -1;
    BOOL using_free_cursor = FALSE;
    BOOL dialogue_mini_active = FALSE;

    float accum_x = 0.0f, accum_y = 0.0f;
    RepeatState rs_up = {0}, rs_dn = {0}, rs_lt = {0}, rs_rt = {0};
    RepeatState rs_pgup = {0}, rs_pgdn = {0};
    static NavBtn nav[MAX_NAV_BTNS];

    while (!g_stop && IsWindow(g_main_hwnd)) {
        DWORD now = GetTickCount();

        /* Focus check for Mute When Unfocused */
        HWND fg = GetForegroundWindow();
        DWORD fg_pid = 0;
        if (fg) GetWindowThreadProcessId(fg, &fg_pid);
        BOOL app_focused = (fg && fg_pid == my_pid);
        LONG want_unfocus_mute = (g_opt.mute_unfocused && !app_focused) ? 1 : 0;
        if (InterlockedExchange(&g_unfocused_muted, want_unfocus_mute) != want_unfocus_mute) {
            PostMessageA(g_main_hwnd, WM_MGQ_APPLY_AUDIO, 0, 0);
        }

        if (!pGetState) {
            Sleep(50);
            continue;
        }

        MGQ_XINPUT_STATE st;
        BOOL connected = FALSE;
        if (active_slot >= 0) {
            if (pGetState((DWORD)active_slot, &st) == ERROR_SUCCESS) {
                connected = TRUE;
                /* If active controller is idle, seamlessly hand off to any other active slot (e.g. docked Steam Deck + external pad) */
                if (!xinput_state_active(&st)) {
                    for (int i = 0; i < 4; i++) {
                        if (i == active_slot) continue;
                        MGQ_XINPUT_STATE alt;
                        if (pGetState((DWORD)i, &alt) == ERROR_SUCCESS && xinput_state_active(&alt)) {
                            active_slot = i;
                            st = alt;
                            prev_btns = 0; prev_all = 0; prev_raw_all = 0;
                            suppress_btns = 0; suppress_ls = 0;
                            suppress_lt = FALSE; suppress_rt = FALSE;
                            lb_pending = FALSE; rb_pending = FALSE;
                            rs_up.held = rs_dn.held = rs_lt.held = rs_rt.held = FALSE;
                            rs_pgup.held = rs_pgdn.held = FALSE;
                            break;
                        }
                    }
                }
            } else {
                active_slot = -1;
            }
        }
        if (!connected) {
            int fallback = -1;
            MGQ_XINPUT_STATE fallback_st;
            for (int i = 0; i < 4; i++) {
                MGQ_XINPUT_STATE tmp;
                if (pGetState((DWORD)i, &tmp) == ERROR_SUCCESS) {
                    if (xinput_state_active(&tmp)) {
                        active_slot = i; st = tmp; connected = TRUE; break;
                    }
                    if (fallback < 0) { fallback = i; fallback_st = tmp; }
                }
            }
            if (!connected && fallback >= 0) {
                active_slot = fallback; st = fallback_st; connected = TRUE;
            }
        }

        if (!connected) {
            if (skip_held_vk) { send_key(skip_held_vk, FALSE); skip_held_vk = 0; }
            set_cursor_hidden(g_main_hwnd, FALSE);
            prev_btns = 0; prev_all = 0; prev_raw_all = 0;
            suppress_btns = 0; suppress_ls = 0;
            suppress_lt = FALSE; suppress_rt = FALSE;
            lb_pending = FALSE; rb_pending = FALSE;
            pad_cap_active = FALSE; pad_cap_wait_rel = FALSE; pad_cap_sent = FALSE;
            was_focused = FALSE; was_in_dialog = FALSE; was_in_textwait = FALSE;
            Sleep(120);
            continue;
        }

        WORD raw_btns = st.Gamepad.wButtons;
        BOOL raw_lt = (st.Gamepad.bLeftTrigger > XINPUT_TRIGGER_THRESHOLD);
        BOOL raw_rt = (st.Gamepad.bRightTrigger > XINPUT_TRIGGER_THRESHOLD);
        DWORD raw_all = (DWORD)raw_btns | (raw_lt ? MGQ_PAD_LT : 0u) | (raw_rt ? MGQ_PAD_RT : 0u);
        BYTE raw_ls = 0;
        {
            int lx = (int)st.Gamepad.sThumbLX;
            int ly = (int)st.Gamepad.sThumbLY;
            if (iabs32(lx) > STICK_NAV_DEADZONE || iabs32(ly) > STICK_NAV_DEADZONE) {
                if (iabs32(lx) >= iabs32(ly)) raw_ls = (lx > 0) ? 0x08 : 0x04;
                else raw_ls = (ly > 0) ? 0x01 : 0x02;
            }
        }

        if (!app_focused) {
            if (skip_held_vk) { send_key(skip_held_vk, FALSE); skip_held_vk = 0; }
            set_cursor_hidden(g_main_hwnd, FALSE);
            lb_pending = FALSE; rb_pending = FALSE;
            pad_cap_active = FALSE; pad_cap_wait_rel = FALSE; pad_cap_sent = FALSE;
            was_focused = FALSE;
            prev_btns = raw_btns;
            prev_all = raw_all;
            prev_raw_all = raw_all;
            Sleep(50);
            continue;
        }

        BOOL in_dialog = (fg != g_main_hwnd);
        if (!was_focused || in_dialog != was_in_dialog) {
            if (skip_held_vk) { send_key(skip_held_vk, FALSE); skip_held_vk = 0; }
            if (in_dialog) set_cursor_hidden(g_main_hwnd, FALSE);
            suppress_btns = raw_btns; suppress_ls = raw_ls;
            suppress_lt = raw_lt; suppress_rt = raw_rt;
            lb_pending = FALSE; rb_pending = FALSE;
            pad_cap_active = FALSE; pad_cap_wait_rel = FALSE; pad_cap_sent = FALSE;
            rs_up.held = rs_dn.held = rs_lt.held = rs_rt.held = FALSE;
            rs_pgup.held = rs_pgdn.held = FALSE;
            was_focused = TRUE; was_in_dialog = in_dialog;
            prev_btns = raw_btns;
            prev_all = 0;
            prev_raw_all = raw_all;
            Sleep(16);
            continue;
        }

        suppress_btns &= raw_btns;
        suppress_ls &= raw_ls;
        if (!raw_lt) suppress_lt = FALSE;
        if (!raw_rt) suppress_rt = FALSE;

        WORD btns = (WORD)(raw_btns & ~suppress_btns);
        BYTE ls_dirs = (BYTE)(raw_ls & ~suppress_ls);
        WORD newly_pressed = (WORD)(btns & ~prev_btns);
        BOOL lt_held = raw_lt && !suppress_lt;
        BOOL rt_now = raw_rt && !suppress_rt;
        DWORD all_btns = (DWORD)btns | (lt_held ? MGQ_PAD_LT : 0u) | (rt_now ? MGQ_PAD_RT : 0u);
        DWORD newly_all = all_btns & ~prev_all;

        /* Live controller button capture for the Gamepad rebinding tab */
        if (!in_dialog && InterlockedCompareExchange(&g_capturing_pad, 0, 0) != 0) {
            LONG cur_gen = InterlockedCompareExchange(&g_capture_pad_gen, 0, 0);
            if (skip_held_vk) { send_key(skip_held_vk, FALSE); skip_held_vk = 0; }
            lb_pending = FALSE; rb_pending = FALSE;
            rs_up.held = rs_dn.held = rs_lt.held = rs_rt.held = FALSE;
            rs_pgup.held = rs_pgdn.held = FALSE;
            if (!pad_cap_active || cur_gen != last_cap_gen) {
                last_cap_gen = cur_gen;
                pad_cap_active = TRUE;
                pad_cap_sent = FALSE;
                pad_cap_wait_rel = ((raw_all & MGQ_PAD_BINDABLE_MASK) != 0);
            } else if (pad_cap_wait_rel) {
                if ((raw_all & MGQ_PAD_BINDABLE_MASK) == 0) pad_cap_wait_rel = FALSE;
            }
            if (!pad_cap_wait_rel && !pad_cap_sent) {
                DWORD edge = (raw_all & ~prev_raw_all) & MGQ_PAD_BINDABLE_MASK;
                if (edge != 0) {
                    DWORD picked = 0;
                    for (int i = 0; i < NUM_PAD_BTN_NAMES; i++) {
                        if (edge & PAD_BTN_NAMES[i].bit) { picked = PAD_BTN_NAMES[i].bit; break; }
                    }
                    if (picked) {
                        if (picked & 0xFFFFu) suppress_btns |= (WORD)picked;
                        if (picked == MGQ_PAD_LT) suppress_lt = TRUE;
                        if (picked == MGQ_PAD_RT) suppress_rt = TRUE;
                        pad_cap_sent = TRUE;
                        PostMessageA(g_main_hwnd, WM_MGQ_PAD_CAPTURED, (WPARAM)picked, (LPARAM)cur_gen);
                    }
                }
            }
            prev_raw_all = raw_all;
            prev_all = all_btns;
            prev_btns = btns;
            Sleep(16);
            continue;
        }
        pad_cap_active = FALSE;
        pad_cap_wait_rel = FALSE;
        pad_cap_sent = FALSE;

        /* Snapshot current rebindable controller button assignments for this tick */
        DWORD p_confirm    = g_opt.pad_btns[PACT_CONFIRM];
        DWORD p_cancel     = g_opt.pad_btns[PACT_CANCEL];
        DWORD p_confirm2   = g_opt.pad_btns[PACT_CONFIRM2];
        DWORD p_backlog    = g_opt.pad_btns[PACT_BACKLOG];
        DWORD p_hide_pgup  = g_opt.pad_btns[PACT_HIDE_PGUP];
        DWORD p_auto_pgdn  = g_opt.pad_btns[PACT_AUTO_PGDN];
        DWORD p_skip       = g_opt.pad_btns[PACT_SKIP];
        DWORD p_mod_prec   = g_opt.pad_btns[PACT_MOD_PREC];
        DWORD p_menu       = g_opt.pad_btns[PACT_MENU];
        DWORD p_fullscreen = g_opt.pad_btns[PACT_FULLSCREEN];

        BOOL dir_up = poll_repeat(&rs_up, ((btns & XINPUT_GAMEPAD_DPAD_UP) != 0)    || ((ls_dirs & 0x01) != 0), now, 240, 90);
        BOOL dir_dn = poll_repeat(&rs_dn, ((btns & XINPUT_GAMEPAD_DPAD_DOWN) != 0)  || ((ls_dirs & 0x02) != 0), now, 240, 90);
        BOOL dir_lt = poll_repeat(&rs_lt, ((btns & XINPUT_GAMEPAD_DPAD_LEFT) != 0)  || ((ls_dirs & 0x04) != 0), now, 240, 90);
        BOOL dir_rt = poll_repeat(&rs_rt, ((btns & XINPUT_GAMEPAD_DPAD_RIGHT) != 0) || ((ls_dirs & 0x08) != 0), now, 240, 90);

        /* Hardware LB + RB chord always toggles in-game Options Overlay anytime on main window;
         * give single LB/RB a 64ms chord grace window so hitting LB+RB doesn't misfire LB/RB first. */
        BOOL lb_fire = FALSE, rb_fire = FALSE;
        if (!in_dialog) {
            if ((btns & XINPUT_GAMEPAD_LEFT_SHOULDER) && (btns & XINPUT_GAMEPAD_RIGHT_SHOULDER) &&
                (newly_pressed & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER))) {
                lb_pending = FALSE;
                rb_pending = FALSE;
                rs_pgup.held = rs_pgdn.held = FALSE;
                suppress_btns |= (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER);
                PostMessageA(g_main_hwnd, WM_MGQ_TOGGLE_MENU, 0, 0);
                prev_raw_all = raw_all;
                prev_all = all_btns;
                prev_btns = btns;
                Sleep(16);
                continue;
            }
            if (newly_pressed & XINPUT_GAMEPAD_LEFT_SHOULDER) { lb_pending = TRUE; lb_down_tick = now; }
            if (newly_pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) { rb_pending = TRUE; rb_down_tick = now; }
            if (lb_pending && (!(btns & XINPUT_GAMEPAD_LEFT_SHOULDER) || (now - lb_down_tick) >= 64u)) {
                lb_pending = FALSE;
                lb_fire = TRUE;
            }
            if (rb_pending && (!(btns & XINPUT_GAMEPAD_RIGHT_SHOULDER) || (now - rb_down_tick) >= 64u)) {
                rb_pending = FALSE;
                rb_fire = TRUE;
            }
        } else {
            lb_fire = (newly_pressed & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0;
            rb_fire = (newly_pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) != 0;
        }

        BOOL act_confirm    = pad_action_edge(p_confirm,    newly_all, lb_fire, rb_fire);
        BOOL act_cancel     = pad_action_edge(p_cancel,     newly_all, lb_fire, rb_fire);
        BOOL act_confirm2   = pad_action_edge(p_confirm2,   newly_all, lb_fire, rb_fire);
        BOOL act_backlog    = pad_action_edge(p_backlog,    newly_all, lb_fire, rb_fire);
        BOOL act_hide_pgup  = pad_action_edge(p_hide_pgup,  newly_all, lb_fire, rb_fire);
        BOOL act_auto_pgdn  = pad_action_edge(p_auto_pgdn,  newly_all, lb_fire, rb_fire);
        BOOL act_menu       = pad_action_edge(p_menu,       newly_all, lb_fire, rb_fire);
        BOOL act_fullscreen = pad_action_edge(p_fullscreen, newly_all, lb_fire, rb_fire);
        BOOL hide_pgup_held = pad_action_held(p_hide_pgup,  all_btns,  lb_pending, rb_pending);
        BOOL auto_pgdn_held = pad_action_held(p_auto_pgdn,  all_btns,  lb_pending, rb_pending);
        BOOL mod_held       = pad_action_held(p_mod_prec,   all_btns,  lb_pending, rb_pending);
        BOOL skip_now       = pad_action_held(p_skip,       all_btns,  lb_pending, rb_pending);

        /* When Options Overlay is open, route gamepad cleanly to overlay */
        if (!in_dialog && InterlockedCompareExchange(&g_menu_open, 0, 0) != 0) {
            if (skip_held_vk) { send_key(skip_held_vk, FALSE); skip_held_vk = 0; }
            rs_pgup.held = rs_pgdn.held = FALSE;
            if (dir_up) PostMessageA(g_main_hwnd, WM_MGQ_PAD_MENU, PM_UP, 0);
            if (dir_dn) PostMessageA(g_main_hwnd, WM_MGQ_PAD_MENU, PM_DOWN, 0);
            if (dir_lt) PostMessageA(g_main_hwnd, WM_MGQ_PAD_MENU, PM_LEFT, 0);
            if (dir_rt) PostMessageA(g_main_hwnd, WM_MGQ_PAD_MENU, PM_RIGHT, 0);
            if (act_confirm) PostMessageA(g_main_hwnd, WM_MGQ_PAD_MENU, PM_OK, 0);
            if (act_cancel || act_menu) PostMessageA(g_main_hwnd, WM_MGQ_PAD_MENU, PM_CANCEL, 0);
            if (act_hide_pgup) PostMessageA(g_main_hwnd, WM_MGQ_PAD_MENU, PM_PREVTAB, 0);
            if (act_auto_pgdn) PostMessageA(g_main_hwnd, WM_MGQ_PAD_MENU, PM_NEXTTAB, 0);
            prev_raw_all = raw_all;
            prev_all = all_btns;
            prev_btns = btns;
            Sleep(16);
            continue;
        }

        if (in_dialog) {
            if (dir_up) tap_key(VK_UP);
            if (dir_dn) tap_key(VK_DOWN);
            if (dir_lt) tap_key(VK_LEFT);
            if (dir_rt) tap_key(VK_RIGHT);

            HWND hNo = GetDlgItem(fg, IDNO);
            HWND hInputOk = GetDlgItem(fg, 1000);
            if (act_confirm || act_confirm2) {
                if (hInputOk) PostMessageA(fg, WM_COMMAND, MAKEWPARAM(1000, BN_CLICKED), (LPARAM)hInputOk);
                else tap_key(VK_RETURN);
            }
            if (act_cancel || act_menu) {
                if (hNo) PostMessageA(fg, WM_COMMAND, MAKEWPARAM(IDNO, BN_CLICKED), (LPARAM)hNo);
                else if (hInputOk) PostMessageA(fg, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
                else tap_key(VK_ESCAPE);
            }
            prev_raw_all = raw_all;
            prev_all = all_btns;
            prev_btns = btns;
            Sleep(16);
            continue;
        }

        BOOL in_textwait = (*NS_IN_TEXTWAIT != 0);
        DWORD sig = 0;
        BOOL is_saveload = FALSE;
        int nav_count = collect_buttons(nav, MAX_NAV_BTNS, &sig, &is_saveload);
        if (nav_count < 0) {
            stable_ticks = 0;
            prev_raw_all = raw_all;
            prev_all = all_btns;
            prev_btns = btns;
            Sleep(16);
            continue;
        }

        if (in_textwait && !was_in_textwait) {
            dialogue_mini_active = FALSE;
            if (!using_free_cursor) move_cursor_game_xy(g_main_hwnd, SAFE_DIALOGUE_X, SAFE_DIALOGUE_Y, TRUE);
        }
        was_in_textwait = in_textwait;

        if (sig != last_sig) {
            keep_row_on_focus = (is_saveload && last_was_saveload);
            last_sig = sig;
            last_was_saveload = is_saveload;
            stable_ticks = 0;
            autofocus_pending = (!in_textwait && nav_count > 0);
            dialogue_mini_active = FALSE;
            if (!in_textwait && nav_count > 0) using_free_cursor = FALSE;
        } else if (stable_ticks < 10) {
            stable_ticks++;
        }

        if (autofocus_pending && stable_ticks >= 2 && !in_textwait && nav_count > 0 && !using_free_cursor) {
            autofocus_pending = FALSE;
            int gx = 0, gy = 0;
            int cur_at = (keep_row_on_focus && get_cursor_game_xy(g_main_hwnd, &gx, &gy))
                ? find_btn_at_xy(nav, nav_count, gx, gy) : -1;
            if (cur_at >= 0) {
                focused_id = nav[cur_at].id;
                set_cursor_hidden(g_main_hwnd, TRUE);
            } else {
                int def_i = pick_default_btn(nav, nav_count, is_saveload);
                if (def_i >= 0) {
                    focused_id = nav[def_i].id;
                    move_cursor_game_xy(g_main_hwnd, nav[def_i].cx, nav[def_i].cy, TRUE);
                }
            }
        }

        /* Right Stick -> Free analog mouse cursor anytime */
        {
            float rx = (float)st.Gamepad.sThumbRX;
            float ry = (float)st.Gamepad.sThumbRY;
            float mag = fsqrt32(rx * rx + ry * ry);
            if (mag > (float)STICK_MOUSE_DEADZONE) {
                using_free_cursor = TRUE;
                set_cursor_hidden(g_main_hwnd, FALSE);
                float norm = (mag - (float)STICK_MOUSE_DEADZONE) / (32767.0f - (float)STICK_MOUSE_DEADZONE);
                if (norm > 1.0f) norm = 1.0f;
                float mult = STICK_SPEED_MULT[clamp_i(g_opt.stick_speed, 0, 3)];
                int pox = 0, poy = 0, pow = GAME_W, poh = GAME_H;
                BOOL has_pr = get_present_rect(g_main_hwnd, &pox, &poy, &pow, &poh, NULL, NULL);
                float scale = (has_pr && pow > GAME_W) ? ((float)pow / (float)GAME_W) : 1.0f;
                float speed = (mod_held ? 4.5f : 13.0f) * mult * scale;
                float curve = norm * norm * speed;
                accum_x += (rx / mag) * curve;
                accum_y -= (ry / mag) * curve;
                int dx = (int)accum_x;
                int dy = (int)accum_y;
                if (dx != 0 || dy != 0) {
                    accum_x -= (float)dx;
                    accum_y -= (float)dy;
                    POINT pt;
                    PFN_GetCursorPos pGetCP = g_orig_getcursorpos ? g_orig_getcursorpos : GetCursorPos;
                    if (pGetCP(&pt)) {
                        pt.x += dx; pt.y += dy;
                        if (has_pr) {
                            POINT tl = { pox, poy };
                            POINT br = { pox + pow - 1, poy + poh - 1 };
                            ClientToScreen(g_main_hwnd, &tl);
                            ClientToScreen(g_main_hwnd, &br);
                            if (pt.x < tl.x) pt.x = tl.x;
                            if (pt.x > br.x) pt.x = br.x;
                            if (pt.y < tl.y) pt.y = tl.y;
                            if (pt.y > br.y) pt.y = br.y;
                        }
                        SetCursorPos(pt.x, pt.y);
                    }
                }
            } else {
                accum_x = 0.0f; accum_y = 0.0f;
            }
        }

        if (in_textwait) {
            rs_pgup.held = rs_pgdn.held = FALSE;
            if (g_opt.qsave_chord && mod_held && act_confirm) {
                dialogue_mini_active = FALSE; using_free_cursor = FALSE;
                int s_idx = find_btn_by_id(nav, nav_count, 3);
                if (s_idx >= 0) click_game_xy(g_main_hwnd, my_pid, nav[s_idx].cx, nav[s_idx].cy);
                else tap_key(g_opt.keys[ACT_CANCEL]);
                prev_raw_all = raw_all; prev_all = all_btns; prev_btns = btns; Sleep(16); continue;
            }
            if (g_opt.qsave_chord && mod_held && (act_cancel || act_confirm2)) {
                int s_idx = find_btn_by_id(nav, nav_count, 3);
                int l_idx = find_btn_by_id(nav, nav_count, 4);
                if (s_idx >= 0 && l_idx >= 0) {
                    dialogue_mini_active = FALSE; using_free_cursor = FALSE;
                    click_game_xy(g_main_hwnd, my_pid, nav[l_idx].cx, nav[l_idx].cy);
                    prev_raw_all = raw_all; prev_all = all_btns; prev_btns = btns; Sleep(16); continue;
                }
            }
            if (dir_lt || dir_rt) {
                using_free_cursor = FALSE;
                if (nav_count > 0) {
                    int cur = dialogue_mini_active ? find_btn_by_id(nav, nav_count, focused_id) : -1;
                    int scroll = 0;
                    int nxt = (cur < 0)
                        ? pick_default_btn(nav, nav_count, FALSE)
                        : navigate_dir(nav, nav_count, cur, dir_rt ? 1 : -1, 0, FALSE, &scroll);
                    if (nxt >= 0) {
                        focused_id = nav[nxt].id;
                        dialogue_mini_active = TRUE;
                        move_cursor_game_xy(g_main_hwnd, nav[nxt].cx, nav[nxt].cy, TRUE);
                    }
                }
            }
            if (dir_up) {
                dialogue_mini_active = FALSE;
                set_cursor_hidden(g_main_hwnd, TRUE);
                send_mouse_wheel(WHEEL_DELTA);
            }
            if (dir_dn) {
                dialogue_mini_active = FALSE; using_free_cursor = FALSE;
                advance_dialogue(g_main_hwnd, my_pid);
            }
            if (act_confirm) {
                if (using_free_cursor && cursor_targets_game(g_main_hwnd, my_pid)) {
                    send_mouse_btn(MOUSEEVENTF_LEFTDOWN); Sleep(28); send_mouse_btn(MOUSEEVENTF_LEFTUP);
                } else if (dialogue_mini_active) {
                    int idx = find_btn_by_id(nav, nav_count, focused_id);
                    if (idx >= 0) click_game_xy(g_main_hwnd, my_pid, nav[idx].cx, nav[idx].cy);
                    else advance_dialogue(g_main_hwnd, my_pid);
                    dialogue_mini_active = FALSE;
                } else {
                    advance_dialogue(g_main_hwnd, my_pid);
                }
            }
            if (act_confirm2) {
                dialogue_mini_active = FALSE; using_free_cursor = FALSE;
                advance_dialogue(g_main_hwnd, my_pid);
            }
            if (act_cancel || act_menu) {
                dialogue_mini_active = FALSE;
                set_cursor_hidden(g_main_hwnd, TRUE);
                tap_key(g_opt.keys[ACT_CANCEL]);
            }
            if (act_backlog) {
                dialogue_mini_active = FALSE;
                set_cursor_hidden(g_main_hwnd, TRUE);
                send_mouse_wheel(WHEEL_DELTA);
            }
            if (act_hide_pgup) {
                int w_idx = find_btn_by_id(nav, nav_count, 2);
                if (w_idx >= 0) click_game_xy(g_main_hwnd, my_pid, nav[w_idx].cx, nav[w_idx].cy);
                else tap_key(g_opt.keys[ACT_BACKLOG_UP]);
            }
            if (act_auto_pgdn) {
                int a_idx = find_btn_by_id(nav, nav_count, 6);
                if (a_idx >= 0) click_game_xy(g_main_hwnd, my_pid, nav[a_idx].cx, nav[a_idx].cy);
                else tap_key(g_opt.keys[ACT_SCROLL_DN]);
            }
        } else if (nav_count > 0) {
            if (dir_up || dir_dn || dir_lt || dir_rt) {
                using_free_cursor = FALSE;
                int dx = dir_rt ? 1 : (dir_lt ? -1 : 0);
                int dy = dir_dn ? 1 : (dir_up ? -1 : 0);
                int cur = find_btn_by_id(nav, nav_count, focused_id);
                if (cur < 0) {
                    int gx = 0, gy = 0;
                    if (get_cursor_game_xy(g_main_hwnd, &gx, &gy)) cur = find_btn_at_xy(nav, nav_count, gx, gy);
                }
                int scroll = 0;
                int nxt = navigate_dir(nav, nav_count, cur, dx, dy, is_saveload, &scroll);
                if (scroll != 0) {
                    set_cursor_hidden(g_main_hwnd, TRUE);
                    send_mouse_wheel(scroll);
                } else if (nxt >= 0) {
                    focused_id = nav[nxt].id;
                    move_cursor_game_xy(g_main_hwnd, nav[nxt].cx, nav[nxt].cy, TRUE);
                }
            }
            if (act_confirm && stable_ticks >= 2) {
                if (using_free_cursor) {
                    if (cursor_targets_game(g_main_hwnd, my_pid)) {
                        send_mouse_btn(MOUSEEVENTF_LEFTDOWN); Sleep(28); send_mouse_btn(MOUSEEVENTF_LEFTUP);
                    }
                } else {
                    int cur = find_btn_by_id(nav, nav_count, focused_id);
                    if (cur < 0) cur = pick_default_btn(nav, nav_count, is_saveload);
                    if (cur >= 0) {
                        focused_id = nav[cur].id;
                        click_game_xy(g_main_hwnd, my_pid, nav[cur].cx, nav[cur].cy);
                    }
                }
            }
            if (act_confirm2) tap_key(g_opt.keys[ACT_ADVANCE]);
            if (act_cancel) {
                set_cursor_hidden(g_main_hwnd, TRUE);
                if (cursor_targets_game(g_main_hwnd, my_pid)) {
                    send_mouse_btn(MOUSEEVENTF_RIGHTDOWN); Sleep(28); send_mouse_btn(MOUSEEVENTF_RIGHTUP);
                } else {
                    tap_key(g_opt.keys[ACT_CANCEL]);
                }
            }
            if (act_menu) {
                set_cursor_hidden(g_main_hwnd, TRUE);
                tap_key(g_opt.keys[ACT_CANCEL]);
            }
            if (act_backlog) send_mouse_wheel(WHEEL_DELTA);
            if (InterlockedCompareExchange(&g_on_config_atomic, 0, 0) != 0) {
                if (act_hide_pgup) PostMessageA(g_main_hwnd, WM_MGQ_CONFIG_TAB, (WPARAM)-1, 0);
                if (act_auto_pgdn) PostMessageA(g_main_hwnd, WM_MGQ_CONFIG_TAB, (WPARAM)1, 0);
            } else {
                if (poll_repeat(&rs_pgup, hide_pgup_held, now, 260, 90) || act_hide_pgup) tap_key(g_opt.keys[ACT_BACKLOG_UP]);
                if (poll_repeat(&rs_pgdn, auto_pgdn_held, now, 260, 90) || act_auto_pgdn) tap_key(g_opt.keys[ACT_SCROLL_DN]);
            }
        } else {
            if (dir_up) send_mouse_wheel(WHEEL_DELTA);
            if (dir_dn) send_mouse_wheel(-WHEEL_DELTA);
            if (act_confirm || act_confirm2) {
                if (using_free_cursor && cursor_targets_game(g_main_hwnd, my_pid)) {
                    send_mouse_btn(MOUSEEVENTF_LEFTDOWN); Sleep(28); send_mouse_btn(MOUSEEVENTF_LEFTUP);
                } else {
                    advance_dialogue(g_main_hwnd, my_pid);
                }
            }
            if (act_cancel || act_menu) {
                set_cursor_hidden(g_main_hwnd, TRUE);
                if (cursor_targets_game(g_main_hwnd, my_pid)) {
                    send_mouse_btn(MOUSEEVENTF_RIGHTDOWN); Sleep(28); send_mouse_btn(MOUSEEVENTF_RIGHTUP);
                } else {
                    tap_key(g_opt.keys[ACT_CANCEL]);
                }
            }
            if (poll_repeat(&rs_pgup, hide_pgup_held, now, 260, 90) || act_hide_pgup) tap_key(g_opt.keys[ACT_BACKLOG_UP]);
            if (poll_repeat(&rs_pgdn, auto_pgdn_held, now, 260, 90) || act_auto_pgdn) tap_key(g_opt.keys[ACT_SCROLL_DN]);
        }

        /* Global controls: Fast Skip (default RT); Fullscreen Toggle (default Back) */
        WORD skip_vk = g_opt.keys[ACT_SKIP];
        if (skip_now) {
            if (!skip_held_vk) {
                send_key(skip_vk, TRUE);
                skip_held_vk = skip_vk;
            } else if (skip_held_vk != skip_vk) {
                send_key(skip_held_vk, FALSE);
                send_key(skip_vk, TRUE);
                skip_held_vk = skip_vk;
            }
        } else if (skip_held_vk) {
            send_key(skip_held_vk, FALSE);
            skip_held_vk = 0;
        }

        if (act_fullscreen) {
            PostMessageA(g_main_hwnd, WM_MGQ_TOGGLE_FS, 0, 0);
        }

        prev_raw_all = raw_all;
        prev_all = all_btns;
        prev_btns = btns;
        Sleep(16);
    }

    if (skip_held_vk) send_key(skip_held_vk, FALSE);
    return 0;
}

/* =========================================================================
 * DLL Entrypoint & Hook Initialization
 * ========================================================================= */
__declspec(dllexport) void WINAPI mgq_pad_init(HWND main_hwnd) {
    if (!main_hwnd || !IsWindow(main_hwnd)) return;
    if (InterlockedCompareExchange(&g_initialized, 1, 0) != 0) return;

    HMODULE hSelf = NULL;
    GetModuleHandleExA(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
        (LPCSTR)(void *)mgq_pad_init,
        &hSelf);

    InitializeCriticalSection(&g_audio_cs);
    zero_mem(g_ds_bufs, sizeof(g_ds_bufs));
    zero_mem(g_wo_handles, sizeof(g_wo_handles));

    g_main_hwnd = main_hwnd;
    g_stop = 0;

    /* NScripter does not create its configured save directory on startup. */
    CreateDirectoryW(L"save", NULL);
    options_load();

    /* Install IAT hooks for zero-flicker GDI scaling, mouse remapping, key rebinding & waveOut audio */
    patch_ptr(IAT_BITBLT,       (void *)hook_BitBlt,          (void **)&g_orig_bitblt);
    patch_ptr(IAT_STRETCHBLT,   (void *)hook_StretchBlt,      (void **)&g_orig_stretchblt);
    patch_ptr(IAT_GETCURSORPOS, (void *)hook_GetCursorPos,    (void **)&g_orig_getcursorpos);
    patch_ptr(IAT_GETASYNCKEY,  (void *)hook_GetAsyncKeyState,(void **)&g_orig_getasynckey);
    patch_ptr(IAT_WAVEOUTWRITE, (void *)hook_waveOutWrite,    (void **)&g_orig_wave_out_write);

    /* Install DirectSound COM vtable hooks for live Master / BGM / SE volume control */
    install_dsound_hooks(main_hwnd);

    /* Subclass main game window */
    WNDPROC prev = (WNDPROC)(intptr_t)SetWindowLongA(main_hwnd, GWL_WNDPROC, (LONG)(intptr_t)mgq_wndproc);
    if (prev) g_orig_wndproc = prev;

    /* Apply initial display settings (resizable frame, saved resolution / borderless / fullscreen) */
    apply_display_mode(main_hwnd, FALSE);

    HANDLE th = CreateThread(NULL, 0, pad_thread_proc, NULL, 0, NULL);
    if (th) g_thread = th;
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    (void)hinst;
    if (reason == DLL_PROCESS_DETACH) {
        g_stop = 1;
        if (!reserved) {
            mgq_gpu_shutdown_backends();
        }
    }
    return TRUE;
}

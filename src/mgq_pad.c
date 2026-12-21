/*
 * mgq_pad.c (v3) — True Console-Native XInput Controller Support for Monster Girl Quest!
 *
 * Loaded automatically by patched mon_que.exe after ShowWindow(hMainWnd) on the GUI thread.
 * Reads NScripter's live active button table (spbtn / btn / exbtn) and text-wait mode directly
 * from process memory so D-Pad AND Left Stick perform instant 2D directional focus-snapping
 * across EVERY menu, choice, battle command, skill list, town, world map, and save/load screen.
 *
 * v3 upgrades:
 *   - Reliable dialogue advance: clicks safe dialogue-box center (320, 515) on A / X / D-Pad Down
 *     (works during textbtnwait, mid-typing fast-forward, click waits, and unhiding text box) and
 *     holds keyboard taps for 32ms so Proton/Gamescope never drops 0ms presses.
 *   - Auto-hides the Windows mouse cursor during D-Pad / Left Stick / button navigation via a
 *     lightweight WM_SETCURSOR window subclass; restores cursor instantly on Right Stick or real
 *     physical mouse movement.
 *   - 1-chord Quick-Save / Quick-Load from dialogue: LT + A opens Save, LT + B / LT + X opens Load.
 *
 * Zero CRT dependencies (imports KERNEL32.dll and USER32.dll only).
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>

static void zero_mem(void *p, size_t n) {
    unsigned char *b = (unsigned char *)p;
    while (n--) *b++ = 0;
}

static float fsqrt32(float x) {
    if (x <= 0.0f) return 0.0f;
    float r = x;
    __asm__("fsqrt" : "+t"(r));
    return r;
}

static int iabs32(int v) { return v < 0 ? -v : v; }

/* NScripter (mon_que.exe, fixed image base 0x400000) live button table addresses */
#define NS_BTN_COUNT_PTR  ((const volatile int *)0x0055F638)
#define NS_BTN_ID_ARR     ((const volatile int *)0x0062C538)
#define NS_BTN_X1_ARR     ((const volatile int *)0x0055E638)
#define NS_BTN_Y1_ARR     ((const volatile int *)0x0062B230)
#define NS_BTN_X2_ARR     ((const volatile int *)0x0062CD38)
#define NS_BTN_Y2_ARR     ((const volatile int *)0x00615E60)
#define NS_BTN_W_ARR      ((const volatile int *)0x005D5338)
#define NS_BTN_H_ARR      ((const volatile int *)0x0055EE38)
#define NS_IN_TEXTWAIT    ((const volatile int *)0x00631ED0)

#define MAX_NAV_BTNS 128

/* Safe point inside main dialogue text box, far away from mini-buttons (x=544..769, y=419..437) */
#define SAFE_DIALOGUE_X 320
#define SAFE_DIALOGUE_Y 515

typedef struct {
    int id;
    int x1, y1, x2, y2;
    int cx, cy;
    int raw_idx;
} NavBtn;

/* Minimal XInput definitions */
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

static volatile LONG g_initialized = 0;
static volatile LONG g_stop = 0;
static volatile LONG g_hide_cursor = 0;
static volatile LONG g_synth_cx = -10000;
static volatile LONG g_synth_cy = -10000;
static volatile LONG g_synth_tick = 0;
static WNDPROC g_orig_wndproc = NULL;
static HWND g_main_hwnd = NULL;
static HANDLE g_thread = NULL;

/* Lightweight subclass on the game's main window to auto-hide cursor during gamepad navigation */
static LRESULT CALLBACK mgq_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WNDPROC orig = g_orig_wndproc;
    if (msg == WM_SETCURSOR) {
        if (LOWORD(lp) == HTCLIENT && InterlockedCompareExchange(&g_hide_cursor, 0, 0) != 0) {
            SetCursor(NULL);
            return TRUE;
        }
    } else if (msg == WM_MOUSEMOVE) {
        if (InterlockedCompareExchange(&g_hide_cursor, 0, 0) != 0) {
            DWORD age = GetTickCount() - (DWORD)InterlockedCompareExchange(&g_synth_tick, 0, 0);
            int mx = (int)(short)LOWORD(lp);
            int my = (int)(short)HIWORD(lp);
            int sx = (int)InterlockedCompareExchange(&g_synth_cx, 0, 0);
            int sy = (int)InterlockedCompareExchange(&g_synth_cy, 0, 0);
            if (age > 60u && (iabs32(mx - sx) > 6 || iabs32(my - sy) > 6)) {
                /* Real physical mouse movement detected — restore visible cursor immediately */
                InterlockedExchange(&g_hide_cursor, 0);
                PostMessageA(hwnd, WM_SETCURSOR, (WPARAM)hwnd, MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
            }
        }
    } else if (msg == WM_NCDESTROY) {
        if (orig) {
            SetWindowLongA(hwnd, GWL_WNDPROC, (LONG)(intptr_t)orig);
            g_orig_wndproc = NULL;
        }
    }
    return orig ? CallWindowProcA(orig, hwnd, msg, wp, lp) : DefWindowProcA(hwnd, msg, wp, lp);
}

static void set_cursor_hidden(HWND main_hwnd, BOOL hide) {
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

static void tap_alt_enter(void) {
    send_key(VK_MENU, TRUE);
    Sleep(15);
    send_key(VK_RETURN, TRUE);
    Sleep(32);
    send_key(VK_RETURN, FALSE);
    Sleep(15);
    send_key(VK_MENU, FALSE);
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
    if (!GetCursorPos(&pt) || !GetClientRect(main_hwnd, &rc)) return FALSE;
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

/* Convert 800x600 NScripter coordinates -> screen coordinates and highlight hovered sprite */
static void move_cursor_game_xy(HWND main_hwnd, int gx, int gy, BOOL hide_cursor) {
    RECT rc;
    if (!GetClientRect(main_hwnd, &rc)) return;
    int cw = rc.right - rc.left;
    int ch = rc.bottom - rc.top;
    if (cw <= 0 || ch <= 0) return;
    if (gx < 0) gx = 0;
    if (gx > 799) gx = 799;
    if (gy < 0) gy = 0;
    if (gy > 599) gy = 599;
    int cx = rc.left + (gx * cw) / 800;
    int cy = rc.top  + (gy * ch) / 600;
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
    RECT rc;
    if (!GetCursorPos(&pt) || !GetClientRect(main_hwnd, &rc)) return FALSE;
    int cw = rc.right - rc.left;
    int ch = rc.bottom - rc.top;
    if (cw <= 0 || ch <= 0) return FALSE;
    ScreenToClient(main_hwnd, &pt);
    *out_gx = (pt.x * 800) / cw;
    *out_gy = (pt.y * 600) / ch;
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

/* Advance dialogue reliably in textbtnwait, mid-typing fast-forward, click waits, or hidden-window mode */
static void advance_dialogue(HWND main_hwnd, DWORD my_pid) {
    click_game_xy(main_hwnd, my_pid, SAFE_DIALOGUE_X, SAFE_DIALOGUE_Y);
}

/* Snapshot active navigable buttons from NScripter's BSS button arrays.
 * Returns -1 if the main thread mutated the button table concurrently (caller retries next tick). */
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

        /* Skip invisible right-edge scrollbar hit strips (btn 0..100 at x >= 735, any height) */
        if (x1 >= 735 && w <= 70 && id >= 0 && id <= 100) continue;

        /* Deduplicate identical button IDs (keep latest) */
        int slot = n;
        for (int j = 0; j < n; j++) {
            if (out[j].id == id) { slot = j; break; }
        }
        out[slot].id = id;
        out[slot].x1 = x1;
        out[slot].y1 = y1;
        out[slot].x2 = x2;
        out[slot].y2 = y2;
        out[slot].cx = (x1 + x2) / 2;
        out[slot].cy = (y1 + y2) / 2;
        out[slot].raw_idx = i;
        if (slot == n) n++;

        sig = (sig ^ (DWORD)id) * 16777619u;
        sig = (sig ^ ((((DWORD)x1) << 16) | ((DWORD)y1 & 0xFFFFu))) * 16777619u;
        sig = (sig ^ ((((DWORD)x2) << 16) | ((DWORD)y2 & 0xFFFFu))) * 16777619u;
    }

    /* Re-verify count AND every captured entry to catch in-place mutations */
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
    for (int i = 0; i < n; i++) {
        if (btns[i].id == id) return i;
    }
    return -1;
}

static int find_btn_at_xy(const NavBtn *btns, int n, int gx, int gy) {
    for (int i = 0; i < n; i++) {
        if (gx >= btns[i].x1 && gx <= btns[i].x2 && gy >= btns[i].y1 && gy <= btns[i].y2) {
            return i;
        }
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

/* 2D directional focus navigation with alignment preference and clean wrap-around */
static int navigate_dir(const NavBtn *btns, int n, int cur, int dx, int dy, BOOL is_saveload, int *out_scroll) {
    *out_scroll = 0;
    if (n <= 0) return -1;
    if (cur < 0 || cur >= n) return pick_default_btn(btns, n, is_saveload);

    int cx = btns[cur].cx;
    int cy = btns[cur].cy;

    /* On Save/Load screen, prefer staying within slot column (301..400) for Up/Down */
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
        if (score < best_score) {
            best_score = score;
            best = i;
        }
    }

    if (best >= 0) return best;

    /* On Save/Load slots, pressing Up past Slot 1 or Down past Slot 5 auto-scrolls the list! */
    if (cur_is_slot && dy != 0) {
        *out_scroll = (dy < 0) ? WHEEL_DELTA : -WHEEL_DELTA;
        return cur;
    }

    /* Wrap-around along primary axis (prefer same column/row) */
    int wrap = -1;
    int wrap_score = 0x7FFFFFFF;
    for (int i = 0; i < n; i++) {
        if (i == cur) continue;
        int p = (btns[i].cx - cx) * dx + (btns[i].cy - cy) * dy;
        int c = iabs32((btns[i].cx - cx) * dy - (btns[i].cy - cy) * dx);
        if (p >= -6) continue;
        int score = p + c * 4;
        if (dx != 0 && c > 80) continue;
        if (score < wrap_score) {
            wrap_score = score;
            wrap = i;
        }
    }
    return (wrap >= 0) ? wrap : cur;
}

typedef struct {
    BOOL  held;
    DWORD next_tick;
} RepeatState;

static BOOL poll_repeat(RepeatState *rs, BOOL pressed, DWORD now, DWORD delay_ms, DWORD repeat_ms) {
    if (pressed) {
        if (!rs->held) {
            rs->held = TRUE;
            rs->next_tick = now + delay_ms;
            return TRUE;
        }
        if ((LONG)(now - rs->next_tick) >= 0) {
            rs->next_tick = now + repeat_ms;
            return TRUE;
        }
    } else {
        rs->held = FALSE;
    }
    return FALSE;
}

static DWORD WINAPI pad_thread_proc(LPVOID param) {
    (void)param;
    PFN_XInputGetState pGetState = load_xinput();
    if (!pGetState) return 0;

    DWORD my_pid = GetCurrentProcessId();
    int active_slot = -1;
    WORD prev_btns = 0;
    WORD suppress_btns = 0;
    BYTE suppress_ls = 0;
    BOOL suppress_lt = FALSE;
    BOOL suppress_rt = FALSE;
    BOOL was_focused = FALSE;
    BOOL was_in_dialog = FALSE;
    BOOL was_in_textwait = FALSE;
    BOOL ctrl_down = FALSE;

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
        MGQ_XINPUT_STATE st;
        BOOL connected = FALSE;

        if (active_slot >= 0) {
            if (pGetState((DWORD)active_slot, &st) == ERROR_SUCCESS) {
                connected = TRUE;
            } else {
                active_slot = -1;
            }
        }
        if (!connected) {
            for (int i = 0; i < 4; i++) {
                if (pGetState((DWORD)i, &st) == ERROR_SUCCESS) {
                    active_slot = i;
                    connected = TRUE;
                    break;
                }
            }
        }

        if (!connected) {
            if (ctrl_down) { send_key(VK_CONTROL, FALSE); ctrl_down = FALSE; }
            set_cursor_hidden(g_main_hwnd, FALSE);
            prev_btns = 0;
            suppress_btns = 0;
            suppress_ls = 0;
            suppress_lt = FALSE;
            suppress_rt = FALSE;
            was_focused = FALSE;
            was_in_dialog = FALSE;
            was_in_textwait = FALSE;
            Sleep(250);
            continue;
        }

        WORD raw_btns = st.Gamepad.wButtons;
        BOOL raw_lt = (st.Gamepad.bLeftTrigger > XINPUT_TRIGGER_THRESHOLD);
        BOOL raw_rt = (st.Gamepad.bRightTrigger > XINPUT_TRIGGER_THRESHOLD);
        BYTE raw_ls = 0;
        {
            int lx = (int)st.Gamepad.sThumbLX;
            int ly = (int)st.Gamepad.sThumbLY;
            if (iabs32(lx) > STICK_NAV_DEADZONE || iabs32(ly) > STICK_NAV_DEADZONE) {
                if (iabs32(lx) >= iabs32(ly)) raw_ls = (lx > 0) ? 0x08 : 0x04;
                else raw_ls = (ly > 0) ? 0x01 : 0x02;
            }
        }

        HWND fg = GetForegroundWindow();
        DWORD fg_pid = 0;
        if (fg) GetWindowThreadProcessId(fg, &fg_pid);
        if (!fg || fg_pid != my_pid) {
            if (ctrl_down) { send_key(VK_CONTROL, FALSE); ctrl_down = FALSE; }
            set_cursor_hidden(g_main_hwnd, FALSE);
            was_focused = FALSE;
            prev_btns = raw_btns;
            Sleep(50);
            continue;
        }

        BOOL in_dialog = (fg != g_main_hwnd);

        /* Suppress held buttons, analog Left Stick, and RT across focus/dialog transitions until released */
        if (!was_focused || in_dialog != was_in_dialog) {
            if (ctrl_down) { send_key(VK_CONTROL, FALSE); ctrl_down = FALSE; }
            if (in_dialog) set_cursor_hidden(g_main_hwnd, FALSE);
            suppress_btns = raw_btns;
            suppress_ls = raw_ls;
            suppress_lt = raw_lt;
            suppress_rt = raw_rt;
            rs_up.held = rs_dn.held = rs_lt.held = rs_rt.held = FALSE;
            rs_pgup.held = rs_pgdn.held = FALSE;
            was_focused = TRUE;
            was_in_dialog = in_dialog;
            prev_btns = raw_btns;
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
        DWORD now = GetTickCount();

        /* Combine D-Pad + Left Stick into crisp 4-way digital navigation directions */
        BOOL dir_up = poll_repeat(&rs_up, ((btns & XINPUT_GAMEPAD_DPAD_UP) != 0)    || ((ls_dirs & 0x01) != 0), now, 240, 90);
        BOOL dir_dn = poll_repeat(&rs_dn, ((btns & XINPUT_GAMEPAD_DPAD_DOWN) != 0)  || ((ls_dirs & 0x02) != 0), now, 240, 90);
        BOOL dir_lt = poll_repeat(&rs_lt, ((btns & XINPUT_GAMEPAD_DPAD_LEFT) != 0)  || ((ls_dirs & 0x04) != 0), now, 240, 90);
        BOOL dir_rt = poll_repeat(&rs_rt, ((btns & XINPUT_GAMEPAD_DPAD_RIGHT) != 0) || ((ls_dirs & 0x08) != 0), now, 240, 90);

        if (in_dialog) {
            /* Optional Win32 dialog handling (e.g. Desktop "Set Comment" Input box) */
            if (dir_up) tap_key(VK_UP);
            if (dir_dn) tap_key(VK_DOWN);
            if (dir_lt) tap_key(VK_LEFT);
            if (dir_rt) tap_key(VK_RIGHT);

            HWND hNo = GetDlgItem(fg, IDNO);
            HWND hInputOk = GetDlgItem(fg, 1000);
            if (newly_pressed & (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_X)) {
                if (hInputOk) {
                    PostMessageA(fg, WM_COMMAND, MAKEWPARAM(1000, BN_CLICKED), (LPARAM)hInputOk);
                } else {
                    tap_key(VK_RETURN);
                }
            }
            if (newly_pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_START)) {
                if (hNo) {
                    PostMessageA(fg, WM_COMMAND, MAKEWPARAM(IDNO, BN_CLICKED), (LPARAM)hNo);
                } else if (hInputOk) {
                    PostMessageA(fg, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
                } else {
                    tap_key(VK_ESCAPE);
                }
            }
            prev_btns = btns;
            Sleep(16);
            continue;
        }

        /* Read NScripter's live UI mode & active button table */
        BOOL in_textwait = (*NS_IN_TEXTWAIT != 0);
        DWORD sig = 0;
        BOOL is_saveload = FALSE;
        int nav_count = collect_buttons(nav, MAX_NAV_BTNS, &sig, &is_saveload);
        if (nav_count < 0) {
            /* Main thread is mid-update of button table; reset stability and retry on next 16ms tick */
            stable_ticks = 0;
            prev_btns = btns;
            Sleep(16);
            continue;
        }

        /* When entering dialogue mode from a menu, park cursor safely off mini-buttons */
        if (in_textwait && !was_in_textwait) {
            dialogue_mini_active = FALSE;
            if (!using_free_cursor) {
                move_cursor_game_xy(g_main_hwnd, SAFE_DIALOGUE_X, SAFE_DIALOGUE_Y, TRUE);
            }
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

        /* Auto-focus primary button when a new menu opens; keep scrolled row on Save/Load scroll */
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

        /* Right Stick -> Free analog mouse cursor anytime (shows cursor; hold LT for 0.35x precision) */
        {
            float rx = (float)st.Gamepad.sThumbRX;
            float ry = (float)st.Gamepad.sThumbRY;
            float mag = fsqrt32(rx * rx + ry * ry);
            if (mag > (float)STICK_MOUSE_DEADZONE) {
                using_free_cursor = TRUE;
                set_cursor_hidden(g_main_hwnd, FALSE);
                float norm = (mag - (float)STICK_MOUSE_DEADZONE) / (32767.0f - (float)STICK_MOUSE_DEADZONE);
                if (norm > 1.0f) norm = 1.0f;
                float speed = lt_held ? 4.5f : 13.0f;
                float curve = norm * norm * speed;
                accum_x += (rx / mag) * curve;
                accum_y -= (ry / mag) * curve;
                int dx = (int)accum_x;
                int dy = (int)accum_y;
                if (dx != 0 || dy != 0) {
                    accum_x -= (float)dx;
                    accum_y -= (float)dy;
                    POINT pt;
                    if (GetCursorPos(&pt)) {
                        pt.x += dx;
                        pt.y += dy;
                        RECT rc;
                        if (GetClientRect(g_main_hwnd, &rc)) {
                            POINT tl = { rc.left, rc.top };
                            POINT br = { rc.right - 1, rc.bottom - 1 };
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
                accum_x = 0.0f;
                accum_y = 0.0f;
            }
        }

        if (in_textwait) {
            /* ===== DIALOGUE MODE ===== */
            /* 1-chord Quick-Save (LT + A) & Quick-Load (LT + B or LT + X) directly from dialogue! */
            if (lt_held && (newly_pressed & XINPUT_GAMEPAD_A)) {
                dialogue_mini_active = FALSE;
                using_free_cursor = FALSE;
                int s_idx = find_btn_by_id(nav, nav_count, 3); /* SAVE mini-button */
                if (s_idx >= 0) click_game_xy(g_main_hwnd, my_pid, nav[s_idx].cx, nav[s_idx].cy);
                else tap_key(VK_ESCAPE);
                prev_btns = btns;
                Sleep(16);
                continue;
            }
            if (lt_held && (newly_pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_X))) {
                /* Require SAVE (ID 3) alongside LOAD (ID 4) so Monsterpedia/Lab RETURN (ID 4 alone) is never triggered! */
                int s_idx = find_btn_by_id(nav, nav_count, 3);
                int l_idx = find_btn_by_id(nav, nav_count, 4);
                if (s_idx >= 0 && l_idx >= 0) {
                    dialogue_mini_active = FALSE;
                    using_free_cursor = FALSE;
                    click_game_xy(g_main_hwnd, my_pid, nav[l_idx].cx, nav[l_idx].cy);
                    prev_btns = btns;
                    Sleep(16);
                    continue;
                }
            }

            if (dir_lt || dir_rt) {
                /* Snap across dialogue mini-buttons (WINDOW / SKIP / AUTO / SAVE / LOAD) */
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
                send_mouse_wheel(WHEEL_DELTA); /* Open Backlog */
            }
            if (dir_dn) {
                dialogue_mini_active = FALSE;
                using_free_cursor = FALSE;
                advance_dialogue(g_main_hwnd, my_pid);
            }

            /* A -> Click focused mini-button if selected via Left/Right, else advance dialogue cleanly! */
            if (newly_pressed & XINPUT_GAMEPAD_A) {
                if (using_free_cursor && cursor_targets_game(g_main_hwnd, my_pid)) {
                    send_mouse_btn(MOUSEEVENTF_LEFTDOWN);
                    Sleep(28);
                    send_mouse_btn(MOUSEEVENTF_LEFTUP);
                } else if (dialogue_mini_active) {
                    int idx = find_btn_by_id(nav, nav_count, focused_id);
                    if (idx >= 0) click_game_xy(g_main_hwnd, my_pid, nav[idx].cx, nav[idx].cy);
                    else advance_dialogue(g_main_hwnd, my_pid);
                    dialogue_mini_active = FALSE;
                } else {
                    advance_dialogue(g_main_hwnd, my_pid);
                }
            }
            if (newly_pressed & XINPUT_GAMEPAD_X) {
                dialogue_mini_active = FALSE;
                using_free_cursor = FALSE;
                advance_dialogue(g_main_hwnd, my_pid);
            }
            if (newly_pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_START)) {
                dialogue_mini_active = FALSE;
                set_cursor_hidden(g_main_hwnd, TRUE);
                tap_key(VK_ESCAPE); /* Open System Menu */
            }
            if (newly_pressed & XINPUT_GAMEPAD_Y) {
                dialogue_mini_active = FALSE;
                set_cursor_hidden(g_main_hwnd, TRUE);
                send_mouse_wheel(WHEEL_DELTA); /* Open Backlog */
            }
            if (newly_pressed & XINPUT_GAMEPAD_LEFT_SHOULDER) {
                int w_idx = find_btn_by_id(nav, nav_count, 2); /* WINDOW (hide box) */
                if (w_idx >= 0) click_game_xy(g_main_hwnd, my_pid, nav[w_idx].cx, nav[w_idx].cy);
                else tap_key(VK_PRIOR);
            }
            if (newly_pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) {
                int a_idx = find_btn_by_id(nav, nav_count, 6); /* AUTO mode */
                if (a_idx >= 0) click_game_xy(g_main_hwnd, my_pid, nav[a_idx].cx, nav[a_idx].cy);
                else tap_key(VK_NEXT);
            }
        } else if (nav_count > 0) {
            /* ===== MENU / CHOICE / BATTLE / TOWN / WORLD MAP / SAVE-LOAD MODE ===== */
            if (dir_up || dir_dn || dir_lt || dir_rt) {
                using_free_cursor = FALSE;
                int dx = dir_rt ? 1 : (dir_lt ? -1 : 0);
                int dy = dir_dn ? 1 : (dir_up ? -1 : 0);
                int cur = find_btn_by_id(nav, nav_count, focused_id);
                if (cur < 0) {
                    int gx = 0, gy = 0;
                    if (get_cursor_game_xy(g_main_hwnd, &gx, &gy)) {
                        cur = find_btn_at_xy(nav, nav_count, gx, gy);
                    }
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

            if ((newly_pressed & XINPUT_GAMEPAD_A) && stable_ticks >= 2) {
                if (using_free_cursor) {
                    if (cursor_targets_game(g_main_hwnd, my_pid)) {
                        send_mouse_btn(MOUSEEVENTF_LEFTDOWN);
                        Sleep(28);
                        send_mouse_btn(MOUSEEVENTF_LEFTUP);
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
            if (newly_pressed & XINPUT_GAMEPAD_X) {
                tap_key(VK_RETURN);
            }
            if (newly_pressed & XINPUT_GAMEPAD_B) {
                set_cursor_hidden(g_main_hwnd, TRUE);
                if (cursor_targets_game(g_main_hwnd, my_pid)) {
                    send_mouse_btn(MOUSEEVENTF_RIGHTDOWN);
                    Sleep(28);
                    send_mouse_btn(MOUSEEVENTF_RIGHTUP);
                } else {
                    tap_key(VK_ESCAPE);
                }
            }
            if (newly_pressed & XINPUT_GAMEPAD_START) {
                set_cursor_hidden(g_main_hwnd, TRUE);
                tap_key(VK_ESCAPE);
            }
            if (newly_pressed & XINPUT_GAMEPAD_Y) {
                send_mouse_wheel(WHEEL_DELTA);
            }
            if (poll_repeat(&rs_pgup, (btns & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0, now, 260, 90)) {
                tap_key(VK_PRIOR);
            }
            if (poll_repeat(&rs_pgdn, (btns & XINPUT_GAMEPAD_RIGHT_SHOULDER) != 0, now, 260, 90)) {
                tap_key(VK_NEXT);
            }
        } else {
            /* ===== NO BUTTONS ACTIVE (Mid-typing text / Backlog scroll / Hidden text window / Cutscene click-wait) ===== */
            if (dir_up) send_mouse_wheel(WHEEL_DELTA);
            if (dir_dn) send_mouse_wheel(-WHEEL_DELTA);
            if (newly_pressed & (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_X)) {
                if (using_free_cursor && cursor_targets_game(g_main_hwnd, my_pid)) {
                    send_mouse_btn(MOUSEEVENTF_LEFTDOWN);
                    Sleep(28);
                    send_mouse_btn(MOUSEEVENTF_LEFTUP);
                } else {
                    advance_dialogue(g_main_hwnd, my_pid);
                }
            }
            if (newly_pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_START)) {
                set_cursor_hidden(g_main_hwnd, TRUE);
                if (cursor_targets_game(g_main_hwnd, my_pid)) {
                    send_mouse_btn(MOUSEEVENTF_RIGHTDOWN);
                    Sleep(28);
                    send_mouse_btn(MOUSEEVENTF_RIGHTUP);
                } else {
                    tap_key(VK_ESCAPE);
                }
            }
            if (poll_repeat(&rs_pgup, (btns & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0, now, 260, 90)) {
                tap_key(VK_PRIOR);
            }
            if (poll_repeat(&rs_pgdn, (btns & XINPUT_GAMEPAD_RIGHT_SHOULDER) != 0, now, 260, 90)) {
                tap_key(VK_NEXT);
            }
        }

        /* Global controls (main game window): RT -> Hold Ctrl fast-skip; Back/View -> Alt+Enter fullscreen */
        if (rt_now && !ctrl_down) { send_key(VK_CONTROL, TRUE); ctrl_down = TRUE; }
        else if (!rt_now && ctrl_down) { send_key(VK_CONTROL, FALSE); ctrl_down = FALSE; }

        if (newly_pressed & XINPUT_GAMEPAD_BACK) {
            tap_alt_enter();
        }

        prev_btns = btns;
        Sleep(16); /* ~60 Hz */
    }

    if (ctrl_down) send_key(VK_CONTROL, FALSE);
    return 0;
}

/* Called on the main GUI thread by mon_que.exe Hook 6 right after ShowWindow(hMainWnd) */
__declspec(dllexport) void WINAPI mgq_pad_init(HWND main_hwnd) {
    if (!main_hwnd || !IsWindow(main_hwnd)) return;
    if (InterlockedCompareExchange(&g_initialized, 1, 0) != 0) return;

    /* Pin DLL in process address space so subclass proc and worker thread can never be unmapped */
    HMODULE hSelf = NULL;
    GetModuleHandleExA(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
        (LPCSTR)(void *)mgq_pad_init,
        &hSelf);

    g_main_hwnd = main_hwnd;
    g_stop = 0;
    WNDPROC prev = (WNDPROC)(intptr_t)SetWindowLongA(main_hwnd, GWL_WNDPROC, (LONG)(intptr_t)mgq_wndproc);
    if (prev) g_orig_wndproc = prev;
    HANDLE th = CreateThread(NULL, 0, pad_thread_proc, NULL, 0, NULL);
    if (th) g_thread = th;
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    (void)hinst;
    (void)reserved;
    if (reason == DLL_PROCESS_DETACH) {
        g_stop = 1;
    }
    return TRUE;
}

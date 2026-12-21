/*
 * mgq_pad.c (v2) — True Console-Native XInput Controller Support for Monster Girl Quest!
 *
 * Loaded automatically by patched mon_que.exe after ShowWindow(hMainWnd).
 * Reads NScripter's live active button table (spbtn / btn / exbtn) directly from process
 * memory so D-Pad AND Left Stick perform instant 2D directional focus-snapping across
 * EVERY menu, choice, battle command, skill list, town, world map, and save/load screen!
 *
 * Zero CRT dependencies (imports KERNEL32.dll and USER32.dll only).
 *
 * Controls — Menus / Choices / Battles / Towns / World Map / Save-Load:
 *   D-Pad / Left Stick : Instant 2D directional snap between buttons (with auto-focus & wrap)
 *                        Auto-scrolls Save/Load list when pressing Up/Down past top/bottom slot
 *   A (Cross)          : Click highlighted button (Confirm / Select)
 *   B (Circle)         : Right Click (Back / Cancel / Close Menu)
 *   X (Square)         : Enter (Secondary Confirm)
 *   Y (Triangle)       : Wheel Up (Backlog / Scroll Up)
 *   LB / RB (L1 / R1)  : Page Up / Page Down (Scroll Save/Load, Backlog, Skill pages)
 *   RT (R2) hold       : Hold Ctrl (Fast-Forward Skip)
 *   Start (Menu)       : Escape (System Menu / Back)
 *   Back / View        : Alt+Enter (Toggle Fullscreen / Windowed)
 *   Right Stick        : Free analog mouse cursor anytime (hold LT for 0.35x precision aim)
 *
 * Controls — Dialogue Screens (textbtnwait):
 *   A / X / D-Pad Down : Advance dialogue cleanly (Enter) — or click focused mini-button
 *   B / Start          : Open System Menu (Right Click)
 *   Y / D-Pad Up       : Open Backlog (Wheel Up)
 *   D-Pad Left / Right : Snap across dialogue mini-buttons (WINDOW / SKIP / AUTO / SAVE / LOAD)
 *   LB (L1)            : Hide / Show Text Window (clicks WINDOW mini-button)
 *   RB (R1)            : Toggle Auto-Read (clicks AUTO mini-button)
 *   RT (R2) hold       : Hold Ctrl (Fast-Forward Skip)
 *   Right Stick        : Free analog mouse cursor
 *
 * Controls — Optional Win32 Dialogs (e.g. Desktop "Edit Comment"):
 *   A / X              : Confirm (OK / Enter)
 *   B / Start          : Explicit Cancel (IDNO / IDCANCEL)
 *   D-Pad / Left Stick : Arrow Keys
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
static HWND g_main_hwnd = NULL;
static HANDLE g_thread = NULL;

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
    send_key(vk, FALSE);
}

static void tap_alt_enter(void) {
    INPUT in[4];
    zero_mem(in, sizeof(in));
    in[0].type = INPUT_KEYBOARD; in[0].ki.wVk = VK_MENU;
    in[1].type = INPUT_KEYBOARD; in[1].ki.wVk = VK_RETURN;
    in[2].type = INPUT_KEYBOARD; in[2].ki.wVk = VK_RETURN; in[2].ki.dwFlags = KEYEVENTF_KEYUP;
    in[3].type = INPUT_KEYBOARD; in[3].ki.wVk = VK_MENU;   in[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, in, sizeof(INPUT));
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
static void move_cursor_game_xy(HWND main_hwnd, int gx, int gy) {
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
    move_cursor_game_xy(main_hwnd, gx, gy);
    Sleep(18);
    if (cursor_targets_game(main_hwnd, my_pid)) {
        send_mouse_btn(MOUSEEVENTF_LEFTDOWN);
        Sleep(25);
        send_mouse_btn(MOUSEEVENTF_LEFTUP);
    }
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
        /* Want the farthest button in the opposite direction, aligned with current column/row */
        int score = p + c * 4; /* most negative p wins */
        if (dx != 0 && c > 80) continue; /* don't wrap horizontally across unrelated rows */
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
    BOOL suppress_rt = FALSE;
    BOOL was_focused = FALSE;
    BOOL was_in_dialog = FALSE;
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
            prev_btns = 0;
            suppress_btns = 0;
            suppress_ls = 0;
            suppress_rt = FALSE;
            was_focused = FALSE;
            was_in_dialog = FALSE;
            Sleep(250);
            continue;
        }

        WORD raw_btns = st.Gamepad.wButtons;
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
            was_focused = FALSE;
            prev_btns = raw_btns;
            Sleep(50);
            continue;
        }

        BOOL in_dialog = (fg != g_main_hwnd);

        /* Suppress held buttons, analog Left Stick, and RT across focus/dialog transitions until released */
        if (!was_focused || in_dialog != was_in_dialog) {
            if (ctrl_down) { send_key(VK_CONTROL, FALSE); ctrl_down = FALSE; }
            suppress_btns = raw_btns;
            suppress_ls = raw_ls;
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
        if (!raw_rt) suppress_rt = FALSE;

        WORD btns = (WORD)(raw_btns & ~suppress_btns);
        BYTE ls_dirs = (BYTE)(raw_ls & ~suppress_ls);
        WORD newly_pressed = (WORD)(btns & ~prev_btns);
        BOOL rt_now = raw_rt && !suppress_rt;
        DWORD now = GetTickCount();

        /* Combine D-Pad + Left Stick into crisp 4-way digital navigation directions */
        BOOL dir_up = poll_repeat(&rs_up, ((btns & XINPUT_GAMEPAD_DPAD_UP) != 0)    || ((ls_dirs & 0x01) != 0), now, 240, 90);
        BOOL dir_dn = poll_repeat(&rs_dn, ((btns & XINPUT_GAMEPAD_DPAD_DOWN) != 0)  || ((ls_dirs & 0x02) != 0), now, 240, 90);
        BOOL dir_lt = poll_repeat(&rs_lt, ((btns & XINPUT_GAMEPAD_DPAD_LEFT) != 0)  || ((ls_dirs & 0x04) != 0), now, 240, 90);
        BOOL dir_rt = poll_repeat(&rs_rt, ((btns & XINPUT_GAMEPAD_DPAD_RIGHT) != 0) || ((ls_dirs & 0x08) != 0), now, 240, 90);

        if (in_dialog) {
            /* Optional Win32 dialog handling (e.g. Desktop "Edit Comment" Input box) */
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
            } else {
                int def_i = pick_default_btn(nav, nav_count, is_saveload);
                if (def_i >= 0) {
                    focused_id = nav[def_i].id;
                    move_cursor_game_xy(g_main_hwnd, nav[def_i].cx, nav[def_i].cy);
                }
            }
        }

        /* Right Stick -> Free analog mouse cursor anytime (hold LT for 0.35x precision aim) */
        {
            float rx = (float)st.Gamepad.sThumbRX;
            float ry = (float)st.Gamepad.sThumbRY;
            float mag = fsqrt32(rx * rx + ry * ry);
            if (mag > (float)STICK_MOUSE_DEADZONE) {
                using_free_cursor = TRUE;
                float norm = (mag - (float)STICK_MOUSE_DEADZONE) / (32767.0f - (float)STICK_MOUSE_DEADZONE);
                if (norm > 1.0f) norm = 1.0f;
                float speed = (st.Gamepad.bLeftTrigger > XINPUT_TRIGGER_THRESHOLD) ? 4.5f : 13.0f;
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
                        move_cursor_game_xy(g_main_hwnd, nav[nxt].cx, nav[nxt].cy);
                    }
                }
            }
            if (dir_up) {
                dialogue_mini_active = FALSE;
                send_mouse_wheel(WHEEL_DELTA); /* Open Backlog */
            }
            if (dir_dn) {
                dialogue_mini_active = FALSE;
                tap_key(VK_RETURN); /* Advance dialogue */
            }

            /* A -> Click focused mini-button if selected, else advance dialogue cleanly! */
            if ((newly_pressed & XINPUT_GAMEPAD_A) && stable_ticks >= 2) {
                if (using_free_cursor && cursor_targets_game(g_main_hwnd, my_pid)) {
                    send_mouse_btn(MOUSEEVENTF_LEFTDOWN);
                    Sleep(22);
                    send_mouse_btn(MOUSEEVENTF_LEFTUP);
                } else if (dialogue_mini_active) {
                    int idx = find_btn_by_id(nav, nav_count, focused_id);
                    if (idx >= 0) click_game_xy(g_main_hwnd, my_pid, nav[idx].cx, nav[idx].cy);
                    else tap_key(VK_RETURN);
                    dialogue_mini_active = FALSE;
                } else {
                    tap_key(VK_RETURN);
                }
            }
            if (newly_pressed & XINPUT_GAMEPAD_X) {
                dialogue_mini_active = FALSE;
                tap_key(VK_RETURN);
            }
            if (newly_pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_START)) {
                dialogue_mini_active = FALSE;
                tap_key(VK_ESCAPE); /* Open System Menu cleanly without relying on cursor position */
            }
            if (newly_pressed & XINPUT_GAMEPAD_Y) {
                dialogue_mini_active = FALSE;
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
                    send_mouse_wheel(scroll);
                } else if (nxt >= 0) {
                    focused_id = nav[nxt].id;
                    move_cursor_game_xy(g_main_hwnd, nav[nxt].cx, nav[nxt].cy);
                }
            }

            if ((newly_pressed & XINPUT_GAMEPAD_A) && stable_ticks >= 2) {
                if (using_free_cursor) {
                    if (cursor_targets_game(g_main_hwnd, my_pid)) {
                        send_mouse_btn(MOUSEEVENTF_LEFTDOWN);
                        Sleep(22);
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
                if (cursor_targets_game(g_main_hwnd, my_pid)) {
                    send_mouse_btn(MOUSEEVENTF_RIGHTDOWN);
                    Sleep(22);
                    send_mouse_btn(MOUSEEVENTF_RIGHTUP);
                } else {
                    tap_key(VK_ESCAPE);
                }
            }
            if (newly_pressed & XINPUT_GAMEPAD_START) {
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
            /* ===== NO BUTTONS ACTIVE (Backlog scroll / Hidden text window / Cutscene click-wait) ===== */
            if (dir_up) send_mouse_wheel(WHEEL_DELTA);
            if (dir_dn) send_mouse_wheel(-WHEEL_DELTA);
            if (newly_pressed & (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_X)) {
                if (cursor_targets_game(g_main_hwnd, my_pid)) {
                    send_mouse_btn(MOUSEEVENTF_LEFTDOWN);
                    Sleep(22);
                    send_mouse_btn(MOUSEEVENTF_LEFTUP);
                } else {
                    tap_key(VK_RETURN);
                }
            }
            if (newly_pressed & (XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_START)) {
                if (cursor_targets_game(g_main_hwnd, my_pid)) {
                    send_mouse_btn(MOUSEEVENTF_RIGHTDOWN);
                    Sleep(22);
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

__declspec(dllexport) void WINAPI mgq_pad_init(HWND main_hwnd) {
    if (!main_hwnd) return;
    if (InterlockedCompareExchange(&g_initialized, 1, 0) != 0) return;
    g_main_hwnd = main_hwnd;
    g_stop = 0;
    g_thread = CreateThread(NULL, 0, pad_thread_proc, NULL, 0, NULL);
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    (void)hinst;
    (void)reserved;
    if (reason == DLL_PROCESS_DETACH) {
        g_stop = 1;
        if (g_thread) {
            CloseHandle(g_thread);
            g_thread = NULL;
        }
    }
    return TRUE;
}

/*
 * mgq_pad.c — Native XInput Controller Support for Monster Girl Quest! Complete Trilogy
 *
 * Loaded automatically by patched mon_que.exe after ShowWindow(hMainWnd).
 * Supports Xbox / Steam Deck / DualSense (via Steam Input / Proton XInput) natively on
 * Windows, Bazzite Linux, and SteamOS with zero CRT dependencies (KERNEL32 + USER32 only).
 *
 * Controls (Main Game Window):
 *   Left Stick        : Analog mouse cursor (clamped to game client rect)
 *   LT (L2) hold      : Precision cursor speed (0.35x)
 *   Right Stick Up/Dn : Mouse wheel scroll (Backlog / Save-Load list)
 *   A (Cross)         : Left Click (only when cursor targets game window)
 *   B (Circle)        : Right Click (System Menu / Back; only when cursor targets game window)
 *   X (Square)        : Enter (Advance dialogue without clicking hovered UI)
 *   Y (Triangle)      : Mouse Wheel Up (Open Backlog / scroll up)
 *   D-Pad             : Arrow Keys (with repeat)
 *   LB / RB (L1 / R1) : Page Up / Page Down (with repeat)
 *   RT (R2) hold      : Hold Ctrl (Fast-Forward Skip)
 *   Start (Menu)      : Escape (System Menu / Back)
 *   Back / View       : Alt+Enter (Toggle Fullscreen / Windowed)
 *
 * Controls (Win32 Confirmation / Input Dialogs):
 *   A / X             : Confirm (Enter on Yes/No; OK button on Input dialog)
 *   B / Start         : Cancel (explicit No on Yes/No; explicit Cancel on Input dialog)
 *   D-Pad             : Arrow Keys (Switch Yes / No)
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

/* Minimal XInput definitions (no SDK header dependency required) */
#define XINPUT_GAMEPAD_DPAD_UP        0x0001
#define XINPUT_GAMEPAD_DPAD_DOWN      0x0002
#define XINPUT_GAMEPAD_DPAD_LEFT      0x0004
#define XINPUT_GAMEPAD_DPAD_RIGHT     0x0008
#define XINPUT_GAMEPAD_START          0x0010
#define XINPUT_GAMEPAD_BACK           0x0020
#define XINPUT_GAMEPAD_LEFT_THUMB     0x0040
#define XINPUT_GAMEPAD_RIGHT_THUMB    0x0080
#define XINPUT_GAMEPAD_LEFT_SHOULDER  0x0100
#define XINPUT_GAMEPAD_RIGHT_SHOULDER 0x0200
#define XINPUT_GAMEPAD_A              0x1000
#define XINPUT_GAMEPAD_B              0x2000
#define XINPUT_GAMEPAD_X              0x4000
#define XINPUT_GAMEPAD_Y              0x8000

#define XINPUT_DEADZONE_L             7849
#define XINPUT_DEADZONE_R             9000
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

/* Verify cursor is inside main game client area and targeting this process before mouse-down */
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

typedef struct {
    BOOL  held;
    DWORD next_tick;
} RepeatKey;

static void update_repeat_key(RepeatKey *rk, BOOL pressed, WORD vk, DWORD now) {
    if (pressed) {
        if (!rk->held) {
            rk->held = TRUE;
            rk->next_tick = now + 280;
            tap_key(vk);
        } else if ((LONG)(now - rk->next_tick) >= 0) {
            rk->next_tick = now + 85;
            tap_key(vk);
        }
    } else {
        rk->held = FALSE;
    }
}

static DWORD WINAPI pad_thread_proc(LPVOID param) {
    (void)param;
    PFN_XInputGetState pGetState = load_xinput();
    if (!pGetState) return 0;

    DWORD my_pid = GetCurrentProcessId();
    int active_slot = -1;
    WORD prev_btns = 0;
    WORD suppress_btns = 0;
    BOOL suppress_rt = FALSE;
    BOOL was_focused = FALSE;
    BOOL was_in_dialog = FALSE;
    BOOL lmb_down = FALSE;
    BOOL rmb_down = FALSE;
    BOOL ctrl_down = FALSE;
    float accum_x = 0.0f, accum_y = 0.0f;
    BOOL rstick_active = FALSE;
    DWORD next_rstick_tick = 0;

    RepeatKey rk_up = {0}, rk_dn = {0}, rk_lt = {0}, rk_rt = {0};
    RepeatKey rk_pgup = {0}, rk_pgdn = {0};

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
            if (lmb_down) { send_mouse_btn(MOUSEEVENTF_LEFTUP); lmb_down = FALSE; }
            if (rmb_down) { send_mouse_btn(MOUSEEVENTF_RIGHTUP); rmb_down = FALSE; }
            if (ctrl_down) { send_key(VK_CONTROL, FALSE); ctrl_down = FALSE; }
            prev_btns = 0;
            suppress_btns = 0;
            suppress_rt = FALSE;
            was_focused = FALSE;
            was_in_dialog = FALSE;
            rstick_active = FALSE;
            Sleep(250);
            continue;
        }

        WORD raw_btns = st.Gamepad.wButtons;
        BOOL raw_rt = (st.Gamepad.bRightTrigger > XINPUT_TRIGGER_THRESHOLD);

        HWND fg = GetForegroundWindow();
        DWORD fg_pid = 0;
        if (fg) GetWindowThreadProcessId(fg, &fg_pid);
        if (!fg || fg_pid != my_pid) {
            if (lmb_down) { send_mouse_btn(MOUSEEVENTF_LEFTUP); lmb_down = FALSE; }
            if (rmb_down) { send_mouse_btn(MOUSEEVENTF_RIGHTUP); rmb_down = FALSE; }
            if (ctrl_down) { send_key(VK_CONTROL, FALSE); ctrl_down = FALSE; }
            was_focused = FALSE;
            rstick_active = FALSE;
            prev_btns = raw_btns;
            Sleep(50);
            continue;
        }

        BOOL in_dialog = (fg != g_main_hwnd);

        /* Suppress any already-held buttons/RT across focus-gain or dialog transitions until released */
        if (!was_focused || in_dialog != was_in_dialog) {
            if (lmb_down) { send_mouse_btn(MOUSEEVENTF_LEFTUP); lmb_down = FALSE; }
            if (rmb_down) { send_mouse_btn(MOUSEEVENTF_RIGHTUP); rmb_down = FALSE; }
            if (ctrl_down) { send_key(VK_CONTROL, FALSE); ctrl_down = FALSE; }
            suppress_btns = raw_btns;
            suppress_rt = raw_rt;
            rstick_active = FALSE;
            rk_up.held = rk_dn.held = rk_lt.held = rk_rt.held = FALSE;
            rk_pgup.held = rk_pgdn.held = FALSE;
            was_focused = TRUE;
            was_in_dialog = in_dialog;
            prev_btns = raw_btns;
            Sleep(16);
            continue;
        }

        /* Release suppression bits once physical buttons/RT are released */
        suppress_btns &= raw_btns;
        if (!raw_rt) suppress_rt = FALSE;

        WORD btns = (WORD)(raw_btns & ~suppress_btns);
        WORD newly_pressed = (WORD)(btns & ~prev_btns);
        BOOL rt_now = raw_rt && !suppress_rt;
        DWORD now = GetTickCount();

        /* 1. Left Stick -> Analog Mouse Cursor (clamped to main game window client rect) */
        {
            float lx = (float)st.Gamepad.sThumbLX;
            float ly = (float)st.Gamepad.sThumbLY;
            float mag = fsqrt32(lx * lx + ly * ly);
            if (mag > (float)XINPUT_DEADZONE_L) {
                float norm = (mag - (float)XINPUT_DEADZONE_L) / (32767.0f - (float)XINPUT_DEADZONE_L);
                if (norm > 1.0f) norm = 1.0f;
                float speed = (st.Gamepad.bLeftTrigger > XINPUT_TRIGGER_THRESHOLD) ? 4.5f : 13.0f;
                float curve = norm * norm * speed;
                accum_x += (lx / mag) * curve;
                accum_y -= (ly / mag) * curve; /* Y axis inverted: stick up -> cursor up */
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

        /* 2. D-Pad -> Arrow Keys (works in menus, choices, Save/Load, and Yes/No dialogs) */
        update_repeat_key(&rk_up, (btns & XINPUT_GAMEPAD_DPAD_UP) != 0,    VK_UP,    now);
        update_repeat_key(&rk_dn, (btns & XINPUT_GAMEPAD_DPAD_DOWN) != 0,  VK_DOWN,  now);
        update_repeat_key(&rk_lt, (btns & XINPUT_GAMEPAD_DPAD_LEFT) != 0,  VK_LEFT,  now);
        update_repeat_key(&rk_rt, (btns & XINPUT_GAMEPAD_DPAD_RIGHT) != 0, VK_RIGHT, now);

        if (in_dialog) {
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
                    /* MB_YESNO ignores ESC; explicitly click No */
                    PostMessageA(fg, WM_COMMAND, MAKEWPARAM(IDNO, BN_CLICKED), (LPARAM)hNo);
                } else if (hInputOk) {
                    /* Input dialog: explicitly send IDCANCEL (Hook 7 sets getret=1 to abort save!) */
                    PostMessageA(fg, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
                } else {
                    tap_key(VK_ESCAPE);
                }
            }
        } else {
            /* 3. A -> Left Click, B -> Right Click (guarded so clicks never target other apps) */
            BOOL a_now = (btns & XINPUT_GAMEPAD_A) != 0;
            if (a_now && !lmb_down) {
                if (cursor_targets_game(g_main_hwnd, my_pid)) {
                    send_mouse_btn(MOUSEEVENTF_LEFTDOWN);
                    lmb_down = TRUE;
                }
            } else if (!a_now && lmb_down) {
                send_mouse_btn(MOUSEEVENTF_LEFTUP);
                lmb_down = FALSE;
            }

            BOOL b_now = (btns & XINPUT_GAMEPAD_B) != 0;
            if (b_now && !rmb_down) {
                if (cursor_targets_game(g_main_hwnd, my_pid)) {
                    send_mouse_btn(MOUSEEVENTF_RIGHTDOWN);
                    rmb_down = TRUE;
                }
            } else if (!b_now && rmb_down) {
                send_mouse_btn(MOUSEEVENTF_RIGHTUP);
                rmb_down = FALSE;
            }

            /* 4. X -> Enter (advance dialogue cleanly), Y -> Wheel Up (Backlog) */
            if (newly_pressed & XINPUT_GAMEPAD_X) tap_key(VK_RETURN);
            if (newly_pressed & XINPUT_GAMEPAD_Y) send_mouse_wheel(WHEEL_DELTA);

            /* 5. LB / RB -> PageUp / PageDown */
            update_repeat_key(&rk_pgup, (btns & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0,  VK_PRIOR, now);
            update_repeat_key(&rk_pgdn, (btns & XINPUT_GAMEPAD_RIGHT_SHOULDER) != 0, VK_NEXT,  now);

            /* 6. RT -> Hold Ctrl (Fast-Forward Skip) */
            if (rt_now && !ctrl_down) { send_key(VK_CONTROL, TRUE); ctrl_down = TRUE; }
            else if (!rt_now && ctrl_down) { send_key(VK_CONTROL, FALSE); ctrl_down = FALSE; }

            /* 7. Right Stick Y -> Smooth Wheel Scroll (wraparound-safe via explicit active flag) */
            int ry = (int)st.Gamepad.sThumbRY;
            if (ry > XINPUT_DEADZONE_R || ry < -XINPUT_DEADZONE_R) {
                if (!rstick_active || (LONG)(now - next_rstick_tick) >= 0) {
                    send_mouse_wheel(ry > 0 ? WHEEL_DELTA : -WHEEL_DELTA);
                    int mag_r = ry > 0 ? ry : -ry;
                    DWORD interval = (mag_r > 26000) ? 110 : 210;
                    next_rstick_tick = now + interval;
                    rstick_active = TRUE;
                }
            } else {
                rstick_active = FALSE;
            }

            /* 8. Start -> Escape (System Menu), Back/View -> Alt+Enter (Fullscreen toggle) */
            if (newly_pressed & XINPUT_GAMEPAD_START) tap_key(VK_ESCAPE);
            if (newly_pressed & XINPUT_GAMEPAD_BACK)  tap_alt_enter();
        }

        prev_btns = btns;
        Sleep(16); /* ~60 Hz */
    }

    if (lmb_down) send_mouse_btn(MOUSEEVENTF_LEFTUP);
    if (rmb_down) send_mouse_btn(MOUSEEVENTF_RIGHTUP);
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

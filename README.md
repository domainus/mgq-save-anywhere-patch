# Monster Girl Quest! Complete Trilogy — Save Anywhere, Gamescope Save UI, Bugfix & Console-Native Controller Patch (v5.1)

A deterministic, SHA-256-verified binary + script patcher and zero-CRT XInput controller DLL for **Monster Girl Quest! Final Chapter / Complete Trilogy** running RogueTranslations' **Complete Updated Patch v1.1** (Jan 2, 2014, word-wrap `mon_que.exe`).

No copyrighted game archives (`.nsa`), executables, or scripts are distributed in this repository; `apply_patch.py` patches your local installation in-place while creating `.pre-savefix` backups and leaving your `save/` folder untouched.

---

## Features

### 1. True Save Anywhere (with Legacy Save Compatibility)
In the original RogueTranslations patch, `>` English dialogue lines jumped straight to `0x45FFE1`, bypassing NScripter's `savepoint()` (`0x442E80`) so saving outside designated `"Save Location"` checkpoints reloaded stale positions.

- **Hook 1 (`0x45FFE1 -> 0x781380`):** Clears pending `newpage_flag` and calls native `savepoint()` on every `>` English dialogue page.
- **Hook 3 (`0x4608B0 -> 0x781480`):** Fast-path range check + binary search over a sorted 84-entry table of exact first-command script offsets for all 84 town (`*city*_main`) and world-map (`*map*_2`) menus — preserves cumulative 0-byte offset across lines `1..371,050` (excluding only documented Request/menu blocks) so existing RogueTranslations legacy town/map saves keep exact `gosub` return addresses.
- **Hook 4 (`0x4355D7 -> 0x781500`):** Calls `savepoint()` at the entry of every `csel` command (all 117 conditional and unconditional choice menus).
- **Script checkpoints:** Explicit `savepoint` added at all 5 story maps and all 7 battle menus (including Request submenu page 2 `*cmd_onedarib`, preserving `%onedari_page` on Save/Load return), plus dedicated `%190`/`%191` screenshot-guard flags that never collide with Request menu sprites `501..508`.

### 2. Gamescope / SteamOS Gaming Mode In-Game Save, Load, Title & Quit Overlays
Secondary Win32 `#32770` popups (`yesnobox` / `input`) get hidden behind the fullscreen game window under SteamOS Gaming Mode (Gamescope), forcing blind Enter presses.

- **In-game confirmation overlay (`*mgq_confirm`, appended after L376,820 for zero line/offset shift in `L1..376,820`):** Replaces all 4 Win32 `yesnobox` popups (`*save_yesno`, `*load_yesno`, `*reset`, `*game_end`) with native in-game hoverable menus rendered directly on the game canvas (sprites `20..29` over `window9.bmp`).
- **One-click / one-tap Gamescope Saving:** Clicking a save slot opens **`Save? (Slot NNN)`** with **`[ Save ]`** (saves immediately using the auto-captured English dialogue comment with **zero Win32 popups**), **`[ Set Comment ]`** (optional desktop comment input box with full Cancel support), and **`[ Cancel ]`**.
- **In-game Load / Return to Title / Quit confirmations:** Zero Win32 popups; works seamlessly with controller D-Pad/Left Stick + `A`/`B` as well as mouse/touch.

### 3. Atomic Save Writes & Safe Input Cancellation
- **Hook 5 (`0x442C96`, `0x42543C` -> `0x781640`):** Both `saveN.dat` and `gloval.sav` write to `<file>.tmp`, verify full `fwrite` count and `fclose == 0`, and replace atomically via `MoveFileExA(tmp, dst, MOVEFILE_REPLACE_EXISTING)` (cleaning up `.tmp` on any failure).
- **Hook 7 (`0x43EC1D`, `0x433B57` -> `0x781760`):** Propagates optional Input dialog cancellation (`Escape` / window Close / controller `B` or `Start`) via `getret`, aborting `*save_yesno` before `savegame` ever runs.
- `*save_yesno` checks `getret` after `savegame` before overwriting `saveN.bmp`, global comment metadata, or `%savenew`.

### 4. Text Box Centering, Rendering, Font & Complete English Localization
- **Y-axis text box centering:** Centers 4-line dialogue text inside `window1.bmp` (`y=445 -> 460`, balanced top/bottom padding) and 3-line battle text inside `window2.bmp` (`y=435 -> 441`, keeping the animated click cursor cleanly inside the lower border).
- **Hook 2 (`0x42E70B -> 0x781400`):** Clamps negative `mid()` lengths to 0 and trims any dangling trailing CP932 lead byte before NUL termination.
- **Full English comment support:** Enables 1-byte ASCII input, removes the Japanese ruby-stripper that mangled `(parentheses)`, uses dynamic header-length extraction in `*data_make` (preserving unlimited commas, empty fields, and legacy fullwidth saves), ensures non-empty defaults (`"Save"` / `"Saved Game"`), and even-byte pads strings before `strsp` / `:s/`.
- **Wine / Proton / Steam Deck font fix:** Replaces raw Shift-JIS `"ＭＳ ゴシック"` with pure ASCII `"MS Gothic"` in `mon_que.exe` (4 offsets), `nscript.dat` (`defaultfont`), and existing `envdata` — eliminating proportional-font fallback and garbled kerning on non-Japanese Linux/SteamOS locales.
- **Clean ASCII Save/Load UI:** Pure ASCII zero-padded slot numbers (`001`–`100`) and timestamps (`MM/DD HH:MM`), translated Win32 `.rsrc` dialog template (`Input` / `OK`), translated native Input validation error messages (`0x482DDC`, `0x482E04`, `0x482E28`), and an English calligraphic `"No Data"` replacement for `system/saveload_dummy.jpg`.
- **100% English script + bug/typo fixes:** Translates all remaining Japanese Monsterpedia names (7 lines) and Mod Library battle lines (48 lines), fixes 4 original script syntax bugs (`L17000`, `L325507`, `L325509`, `L372755`), and cleans up stray period typos (`L77`, `L75709`, `L79708`, `L99404`, `L352090`). Verified **0 Japanese executable lines remaining**.

### 5. Console-Native XInput Controller Support (`mgq_pad.dll` v2)
- **Hook 6 (`0x461E82 -> 0x781720`):** Loads `mgq_pad.dll` (15 KB, zero-CRT, imports only `KERNEL32.dll` + `USER32.dll`) after `ShowWindow(hMainWnd)` and passes `hMainWnd` to `mgq_pad_init`.
- **Direct NScripter button-table navigation:** Reads NScripter's live active button table (`spbtn`/`btn`/`exbtn`) and text-wait mode directly from process memory with concurrency revalidation and stabilization gating. Both **D-Pad and Left Stick** snap focus instantaneously across every menu, choice, battle command, skill list, town, world map, and Save/Load slot (auto-focusing the first primary button when a menu opens, filtering invisible scrollbar hit strips, and auto-scrolling the Save/Load list past slot 1/5).

| Controller Input | Menus / Choices / Battles / Towns / Maps / Save-Load | Dialogue Screens (`textbtnwait`) | Optional Win32 Input Dialog |
|---|---|---|---|
| **D-Pad / Left Stick** | Instant 2D directional focus snap (auto-scrolls Save/Load) | Left/Right: mini-buttons (`WINDOW`/`SKIP`/`AUTO`/`SAVE`/`LOAD`); Up: Backlog; Down: Advance | Arrow Keys |
| **A (Cross)** | Confirm / click highlighted button | Advance dialogue (or click focused mini-button) | Confirm (`OK`) |
| **B (Circle)** | Right Click (Back / Cancel / Close Menu) | Open System Menu (`Escape`) | Explicit Cancel (`IDCANCEL`) |
| **X (Square)** | `Enter` (Secondary Confirm) | Advance dialogue (`Enter`) | Confirm (`OK`) |
| **Y (Triangle)** | Wheel Up (Scroll Up / Backlog) | Open Backlog (Wheel Up) | — |
| **LB / RB (L1 / R1)** | `PageUp` / `PageDown` (scroll lists & pages) | `LB`: Hide/Show Text Window · `RB`: Toggle Auto-Read | — |
| **RT (R2)** (hold) | Hold `Ctrl` (Fast-Forward Skip) | Hold `Ctrl` (Fast-Forward Skip) | — |
| **Start (Menu)** | `Escape` (System Menu / Back) | Open System Menu (`Escape`) | Explicit Cancel |
| **Back / View** | `Alt+Enter` (Toggle Fullscreen / Windowed) | `Alt+Enter` (Toggle Fullscreen / Windowed) | — |
| **Right Stick (+ LT)** | Free analog mouse cursor anytime (`LT` = 0.35x precision) | Free analog mouse cursor anytime (`LT` = 0.35x precision) | — |

Held digital buttons, analog Left Stick directions, and RT are automatically suppressed across focus and dialog transitions until physically released.

---

## Installation

### Prerequisites
- MGQ Part 3 (`もんむす・くえすと！終章`) with **RogueTranslations Complete Updated Patch v1.1** installed (optional: Parts 1 & 2 `arc.nsa` / `arc1.nsa` copied in and combined via *Extras → Convert*).
- Python 3.10+.

Expected unmodified RogueTranslations v1.1 SHA-256 hashes:
- `mon_que.exe` (`1,098,104` bytes): `ea5fef0c7c31bc77c879ad3798a64d618dfcad324d8c7d1a38a00022e041c397`
- `nscript.dat` (`11,255,467` bytes): `db7f0bcf782a66ee85e53b57ca5cb1d4c291b2b12e2cf75eba940464f0ffb806`

### Apply Patch
```bash
python3 apply_patch.py "/path/to/もんむす・くえすと！終章"
```

### Restore Original RogueTranslations v1.1 Files
```bash
python3 apply_patch.py "/path/to/もんむす・くえすと！終章" --restore
```

### Rebuild `mgq_pad.dll` from Source
Requires MinGW-w64 32-bit cross-compiler (`i686-w64-mingw32-gcc`):
```bash
make clean && make
```

---

## Verified Output SHA-256 Checksums (v5.1)
- `mon_que.exe`: `46573a43d0c832870ed20e642cd822382e03deef0f88f8c7515b570b298bbc85`
- `nscript.dat`: `5bd9aa7089b0508507629e755af4f592c34a5665d6d8e8b02b2b8d6476ae4ce3`
- `mgq_pad.dll`: `2005ac5b238dd1238f457eabf074426a0fc05ba0663bf2b853f0ab9a17acae3a`
- `system/saveload_dummy.jpg`: `2086b5057e1ed5ae14f6281a80d82fa9af83fcab2afe072b90b682875492e330`

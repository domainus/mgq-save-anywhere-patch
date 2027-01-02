# Monster Girl Quest! Complete Trilogy — Save Anywhere, Native Configure UI, Gamescope Save UI, Bugfix & Rebindable Controller Patch (v6.5.6)

A deterministic, SHA-256-verified binary + script patcher, 18 English UI bitmap replacements, and a zero-CRT XInput controller DLL for **Monster Girl Quest! Final Chapter / Complete Trilogy** running RogueTranslations' **Complete Updated Patch v1.1** (Jan 2, 2014, word-wrap `mon_que.exe`).

No copyrighted game archives (`.nsa`), executables, or scripts are distributed in this repository; `apply_patch.py` patches your local installation in-place while creating `.pre-savefix` backups and preserving existing save files.

---

**Graphics → OLED Mode** darkens near-neutral backgrounds connected to the screen edges. The engine supplies a flattened frame, so the filter skips isolated dark details, protects the dialogue area and leaves menus alone.

**Resizable Window** remembers your last windowed size. Select a resolution preset to reset it. The minimum client size is 400×300. Clicks in the black bars are ignored.

**Trilogy conversion** requires all three chapter archives. Run **Extras → Convert** once. After successful conversion the title logo drops “Part 3”. The patch records this in `save/mgq_aio.flag` and also recognizes an existing converted global save. Keep this marker with your saves. A missing chapter temporarily disables trilogy mode. Restoring the archives re-enables it.

## Features

### 1. True Save Anywhere + Smart Context Auto-Comments
In the original RogueTranslations patch, `>` English dialogue lines jumped straight to `0x45FFE1`, bypassing NScripter's `savepoint()` (`0x442E80`) so saving outside designated `"Save Location"` checkpoints reloaded stale positions.

- **Hook 1 (`0x45FFE1 -> 0x781380`):** Sets context `%193 = 0` (dialogue), clears pending `newpage_flag`, and calls native `savepoint()` on every `>` English dialogue page.
- **Hook 3 (`0x4608B0 -> 0x781480`):** Fast-path range check + binary search over a sorted 89-entry table (`0x781800`) + parallel mode table (`0x781980`) covering all **71 towns (`*city*_main`, `%193 = 1`)**, **13 main world maps (`*map*_2`, `%193 = 3`)**, and **5 Part-1 story maps (`%193 = 3`)** — preserves cumulative 0-byte offset across lines `1..371,050` (excluding only documented Request/menu blocks) so existing RogueTranslations legacy town/map saves keep exact `gosub` return addresses.
- **Hook 4 (`0x4355D7 -> 0x781500`):** Sets `%193 = 2` (choice) and calls `savepoint()` at the entry of every `csel` command (all 117 conditional and unconditional choice menus).
- **Script checkpoints:** Explicit `savepoint` at all 5 story maps and all 7 battle menus (including Request submenu page 2 `*cmd_onedarib`, preserving `%onedari_page` on Save/Load return), plus dedicated `%190`/`%191` screenshot-guard flags that never collide with Request menu sprites `501..508`.
- **Smart auto-comments (`*mgq_smart_comment`):** Automatically formats helpful save-slot labels based on live game context instead of reusing stale dialogue:
  - **Battle (`%battle = 1`):** `Battle: <Enemy> (Lv N)`
  - **Town (`%193 = 1`):** `<TownName> (Lv N)` (all 19 regions/towns mapped from `%genzaiti`)
  - **World Map (`%193 = 3`):** `World Map (Lv N)`
  - **Choice (`%193 = 2`):** `Choice: <prompt text>`
  - **Dialogue (`%193 = 0`):** Exact current English dialogue sentence

### 2. Gamescope / SteamOS Gaming Mode In-Game Save, Load, Title & Quit Overlays
Secondary Win32 `#32770` popups (`yesnobox` / `input`) get hidden behind the fullscreen game window under SteamOS Gaming Mode (Gamescope), forcing blind Enter presses.

- **In-game confirmation overlay (`*mgq_confirm`, appended after L376,820 for zero line/offset shift in `L1..376,820`):** Replaces all 4 Win32 `yesnobox` popups (`*save_yesno`, `*load_yesno`, `*reset`, `*game_end`) with native in-game hoverable menus rendered directly on the game canvas (sprites `20..29` over `window9.bmp`).
- **One-tap Gamescope Saving:** Clicking a save slot opens **`Save? (Slot NNN)`** with **`Save`** (saves immediately with the smart auto-comment — **zero Win32 popups**), **`Set Comment`** (optional desktop comment box with safe Cancel abort), and **`Cancel`**.
- **In-game Load / Return to Title / Quit confirmations:** Zero Win32 popups; works seamlessly with controller D-Pad/Left Stick + `A`/`B` as well as mouse/touch.

### 3. Atomic Save Writes & Safe Input Cancellation
- **Hook 5 (`0x442C96`, `0x42543C` -> `0x781640`):** Both `saveN.dat` and `gloval.sav` write to `<file>.tmp`, verify full `fwrite` count and `fclose == 0`, and replace atomically via `MoveFileExA(tmp, dst, MOVEFILE_REPLACE_EXISTING)` (cleaning up `.tmp` on any failure).
- **Hook 7 (`0x43EC1D`, `0x433B57` -> `0x781760`):** Propagates optional Input dialog cancellation (`Escape` / window Close / controller `B` or `Start`) via `getret`, aborting `*save_yesno` before `savegame` ever runs.
- `*save_yesno` checks `getret` after `savegame` before overwriting `saveN.bmp`, global comment metadata, or `%savenew`.

Legacy save timestamps display as ASCII digits. The patch leaves slot comments and saved timestamps intact.

### 4. Text Box Centering, Rendering, Font & Complete English Localization
- **Y-axis text box centering:** Centers 4-line dialogue text inside `window1.bmp` (`y=445 -> 460`) and 3-line battle text inside `window2.bmp` (`y=435 -> 441`, keeping the animated click cursor cleanly inside the lower border).
- **Hook 2 (`0x42E70B -> 0x781400`):** Clamps negative `mid()` lengths to 0 and trims any dangling trailing CP932 lead byte before NUL termination.
- **Full English comment support:** Enables 1-byte ASCII input, removes the Japanese ruby-stripper that mangled `(parentheses)`, uses dynamic header-length extraction in `*data_make` (preserving unlimited commas, empty fields, and legacy fullwidth saves), ensures non-empty defaults, and even-byte pads strings before `strsp` / `:s/`.
- **Wine / Proton / Steam Deck font fix:** Replaces raw Shift-JIS `"ＭＳ ゴシック"` with pure ASCII `"MS Gothic"` in `mon_que.exe` (4 offsets), `nscript.dat` (`defaultfont`), and existing `envdata` — eliminating proportional-font fallback and garbled kerning on non-Japanese Linux/SteamOS locales.
- **100% English UI art & script + typo/bug fixes:**
  - Replaces all **18 remaining Japanese `system/` bitmaps** (calligraphic `"No Data"` `saveload_dummy.jpg`, 9 `menu_*.jpg` hover buttons, 6 `config_*.jpg` headers, and 2 `mini_menu_*.jpg` buttons).
  - Translates all remaining Japanese Monsterpedia names (7 lines), Mod Library battle lines (48 lines), Win32 `.rsrc` dialog template (`Input` / `OK`), and all 3 native Input validation error messages (`0x482DDC`, `0x482E04`, `0x482E28`). Verified **0 Japanese executable lines remaining**.
  - **Hook 8 (`0x78106D -> 0x781A00`):** Collapses trailing odd-length padding double-spaces (`"  @"` / `"  \"`) into 1 normal space mid-line (fixing ~12,903 `@` dialogue gaps) and `0` advance when wrapped onto a fresh line (keeping `▼` flush-left).
  - **Hook 9 (`0x781289 -> 0x781A60`):** Replaces RogueTranslations' buggy `TextOutA -> TextOutW` wrapper across all 4 text renderers (`dialogue`, `strsp`, `:s/`, `backlog`): stops before NUL (`0x00`) and passes the exact `MultiByteToWideChar` returned `WCHAR` count to `TextOutW`, eliminating stray `U+0000` floating dots (`·`) after wrapped/left-margin lines (e.g., `"abuse you freely."`, wrapped `"I "`/`"a "`) and preventing uninitialized stack garbage after 2-byte CP932 symbols (`♪`/`♥`/`☆`).
  - **Dynamic battle text cleanup (`*eng` → `*mgq_eng_clean`):** Collapses double spaces, fixes `" 's"` → `"'s"`, and replaces fullwidth spaces across all 180+ dynamic `eng` battle/damage/status messages (e.g., `"Luka  takes 29 damage!"` → `"Luka takes 29 damage!"`, `"Luka 's body"` → `"Luka's body"`).
  - Fixes 4 original script syntax bugs (`L17000`, `L325507`, `L325509`, `L372755`), 7 stray period/punctuation typos, all 90 `..` two-dot ellipses, and **586** extra-period (`....`/`.....`), double-space, and stray-space-before-punctuation dialogue typos (0-byte shift across `L1..371,050`).

### 5. Graphics Scaler, Audio Controls, Rebindable Keys, In-Game Options Overlay & Console-Native XInput Controller (`mgq_pad.dll` v4)
- **Hook 6 (`0x461E82 -> 0x781720`):** Loads `mgq_pad.dll` (zero-CRT, pinned for process lifetime, imports only `KERNEL32.dll`, `USER32.dll`, `GDI32.dll`, `WINMM.dll`) after `ShowWindow(hMainWnd)` and passes `hMainWnd` to `mgq_pad_init`.
- **Unified Native Configure Menu (`mgq_options.ini`):** Natively integrated into MGQ's **Configure** screen from the Title Screen, In-Game Menu (`Config`), and Music Room as a seamless 6-tab MGQ interface (**Game · Graphics · Audio · Keys · Gamepad · Gameplay**), rendered in MGQ's native black-and-crimson style with zero extra assets; also accessible anytime via **`F10`** or **`LB + RB`** on controller (zero Win32 popups, fully Gamescope/SteamOS-safe; supports Mouse, Keyboard, and XInput Gamepad):
  - **Graphics:** Display Mode (`Windowed`, `Borderless`, `Windowed Fullscreen`, `Fullscreen`), Resolution (`800×600` through `2560×1440` + `Fit Screen`), Aspect Ratio (`Keep 4:3` with black bars / `Stretch`), Scaling Filter (`Smooth` bilinear / `Sharp` nearest-neighbor), Resizable Window (`WS_THICKFRAME | WS_MAXIMIZEBOX`), Always on Top, Screen Brightness (`-40%`..`+40%`), and FPS Counter. Implemented via zero-flicker GDI `BitBlt`/`StretchBlt` IAT hooks with hardware GPU scaling (Direct3D 9 / DXVK Vulkan primary, OpenGL 1.2+ fallback, automatic GDI fallback) and pixel-accurate mouse and controller coordinate remapping.
  - **Audio:** Live Master, Music (BGM), and Sound Effects (SE) volume sliders (`0%`–`100%`), Mute All Audio, and Mute When Unfocused via DirectSound COM vtable hooks (`IDirectSound::CreateSoundBuffer` / `IDirectSoundBuffer::SetVolume`) and `waveOutSetVolume` scaling.
  - **Keys:** Rebindable keyboard bindings (Advance/Confirm, Cancel/Menu, Fast Skip, Backlog/Scroll Up, Scroll Down, Auto-Read, Hide Text Window, Quick-Save, Quick-Load, Toggle Fullscreen, Options Menu) with in-overlay key capture and Reset Keys.
  - **Gamepad:** **Xbox (A=OK)** and **Nintendo (B=OK)** presets plus live per-action XInput controller button rebinding for all 10 actions (Confirm/Advance, Cancel/Back, Secondary Confirm, Backlog, Hide Box/Page Up, Auto-Read/Page Down, Fast Skip, Quick-Save Mod/Slow Stick, System Menu, Toggle Fullscreen) with conflict swapping and `[Gamepad]` persistence in `mgq_options.ini` (`LB + RB` always toggles the Options overlay).
  - **Gameplay:** Auto-Hide Mouse Cursor, Right-Stick Cursor Speed (`0.6x`–`2.0x`), Quick-Save Chord toggle (`Mod+OK`/`Mod+Back`), and Reset All Options.
- **Direct NScripter button-table navigation:** Reads NScripter's live active button table (`spbtn`/`btn`/`exbtn`) and text-wait mode directly from memory with concurrency revalidation, stabilization gating, and 480px scrollbar hit-strip filtering.
- **Auto-hiding mouse cursor:** Subclasses `WM_SETCURSOR` on the main game window so the Windows arrow cursor disappears cleanly during D-Pad / Left Stick navigation and reappears immediately when moving the Right Stick or a physical mouse.
- **Reliable dialogue advancing + 1-chord Quick-Save/Load:** `A` / `X` / D-Pad Down cleanly click the safe dialogue-box center `(320, 515)` (works during `textbtnwait`, mid-typing fast-forward, click waits, and unhiding the text box); **`LT + A`** jumps straight to Save and **`LT + B` / `LT + X`** jumps straight to Load (guarded so Monsterpedia/Lab `RETURN` is never accidentally triggered).

| Controller Input | Menus / Choices / Battles / Towns / Maps / Save-Load | Dialogue Screens (`textbtnwait`) | Optional Win32 Input Dialog |
|---|---|---|---|
| **D-Pad / Left Stick** | Instant 2D directional focus snap (auto-scrolls Save/Load) | Left/Right: mini-buttons (`WINDOW`/`SKIP`/`AUTO`/`SAVE`/`LOAD`); Up: Backlog; Down: Advance | Arrow Keys |
| **A (Cross)** | Confirm / click highlighted button | Advance dialogue cleanly (or click focused mini-button) | Confirm (`OK`) |
| **B (Circle)** | Right Click (Back / Cancel / Close Menu) | Open System Menu (`Escape`) | Explicit Cancel (`IDCANCEL`) |
| **X (Square)** | `Enter` (Secondary Confirm) | Advance dialogue cleanly | Confirm (`OK`) |
| **Y (Triangle)** | Wheel Up (Scroll Up / Backlog) | Open Backlog (Wheel Up) | — |
| **LT + A / LT + B (or X)** | — | **Quick-Save** (`SAVE` screen) / **Quick-Load** (`LOAD` screen) | — |
| **LB + RB (L1 + R1)** | Open / Close In-Game **Options** Overlay | Open / Close In-Game **Options** Overlay | — |
| **LB / RB (L1 / R1)** | `PageUp` / `PageDown` (scroll lists & pages) | `LB`: Hide/Show Text Window · `RB`: Toggle Auto-Read | — |
| **RT (R2)** (hold) | Hold `Ctrl` (Fast-Forward Skip) | Hold `Ctrl` (Fast-Forward Skip) | — |
| **Start (Menu)** | `Escape` (System Menu / Back) | Open System Menu (`Escape`) | Explicit Cancel |
| **Back / View** | Toggle Windowed Fullscreen (`F11`) | Toggle Windowed Fullscreen (`F11`) | — |
| **Right Stick (+ LT)** | Free analog mouse cursor anytime (`LT` = 0.35x precision) | Free analog mouse cursor anytime (`LT` = 0.35x precision) | — |

Held digital buttons, analog Left Stick directions, and LT/RT are automatically suppressed across focus and dialog transitions until physically released.

---

## Installation (Drag & Drop)

### Prerequisites
- MGQ Part 3 (`もんむす・くえすと！終章`) with **RogueTranslations Complete Updated Patch v1.1** installed (optional: Parts 1 & 2 `arc.nsa` / `arc1.nsa` copied in and combined via *Extras → Convert*).

### Drag & Drop Install (Recommended — No Python Required)
1. Back up your `system/` folder. Download the drag-and-drop ZIP from the [latest release](https://github.com/domainus/mgq-save-anywhere-patch/releases/latest).
2. Extract all files directly into your MGQ folder (`もんむす・くえすと！終章`, beside `mon_que.exe` and `nscript.dat`), allowing the 18 English `system/*.jpg` button overrides when prompted.
3. Launch `mon_que.exe` normally — works on Windows, Proton, Steam Deck, and SteamOS with **no Python** and **no launch options** required:
   - `mon_que.exe` loads `dll\nsogg2.dll` natively before reading `nscript.dat`, forwards all audio calls to your untouched `nsogg2.dll`, applies all 9 binary hooks & font/localization fixes in RAM, builds a cached CRC32-verified `dll\nsc.dat` on first launch (leaving `nscript.dat` untouched), and loads `mgq_pad.dll`.
   - Open **Options** anytime with **F10** or **LB + RB**; press **F11** (or **Back/View**) to toggle Windowed Fullscreen.

To uninstall, remove only the files supplied by the ZIP and the generated `dll/nsc.dat`. Restore any replaced UI images from your backup. Keep your `system/` and `save/` folders.

### Alternative: CLI In-Place Patcher (Python 3.10+)

Expected unmodified RogueTranslations v1.1 SHA-256 hashes:
- `mon_que.exe` (`1,098,104` bytes): `ea5fef0c7c31bc77c879ad3798a64d618dfcad324d8c7d1a38a00022e041c397`
- `nscript.dat` (`11,255,467` bytes): `db7f0bcf782a66ee85e53b57ca5cb1d4c291b2b12e2cf75eba940464f0ffb806`

```bash
python3 apply_patch.py "/path/to/もんむす・くえすと！終章"
# Restore original files:
python3 apply_patch.py "/path/to/もんむす・くえすと！終章" --restore
```

### Rebuild DLLs from Source
Requires MinGW-w64 32-bit cross-compiler (`i686-w64-mingw32-gcc`):
```bash
make clean && make
```

---

## Verified Output SHA-256 Checksums (v6.4)
- `mon_que.exe`: `42b6891e3b940f9f3c758ef30a6e9c50d7fb66259550952336af1518fdd55e65`
- `nscript.dat`: `7c0856b45343fec23d1eb5bd228ed423bb42d73c375b44c6f375be2dec3bbb92`
- `mgq_pad.dll`: `14aa18768f48f07a7181f6c5000dc1226c6c12db7239da165049819500724626`
- `system/saveload_dummy.jpg`: `2086b5057e1ed5ae14f6281a80d82fa9af83fcab2afe072b90b682875492e330`

# Hex & Binary File Inspector

A fast, keyboard-driven Win32 hex editor / binary structure analyzer.
Opens multi-megabyte (and larger) files through a chunked sliding window —
the whole file is never resident in memory — and decodes little-endian
integers/floats at the cursor.

Version string: **20261223.02** (see Help -> About for the MIT license text).

## Features

- **Chunked 64-bit file window** (`buffer.h` / `buffer.cpp`): a 4 MB sliding
  window around the cursor with `uint64_t` offsets/sizes; partial reads near
  EOF are handled safely. File mode uses `CreateFileW`/`SetFilePointerEx`/`ReadFile`.
- **Synthetic test buffer**: on startup (and via File -> Close) a deterministic
  1 MiB in-memory buffer is used so the app is testable without a file.
- **Little-endian cursor decoder** (`view.h` / `view.cpp`): explicit
  `b0 | (b1 << 8) | ...` byte assembly plus `memcpy` into typed variables, so
  unaligned cursor positions decode cleanly without UB.
- **Keyboard controls**: Arrow keys (±1 byte / ±16 bytes), PageUp/PageDown,
  Home/End, Tab (Hex/ASCII pane focus switch), Ctrl+O (open), Ctrl+H (jump to
  hex offset, optional `0x` prefix), Ctrl+F (ASCII forward search), Ctrl+I
  (toggle Data Inspector panel). Mouse click places the cursor; wheel scrolls.
- **Menus**: File (Open/Close/Exit), View (Data Inspector Panel),
  Options (Hex Search / ASCII Search), Help (Controls / About).
- **Data Inspector panel**: file/cursor/window info plus U8/U16/U32/U64,
  I16/I32/I64, F32/F64 decoded little-endian at the cursor (EOF-safe).
- **App icon**: `app.ico` embedded verbatim via windres.
- **Statically linked MinGW runtime**: `-static -static-libgcc -static-libstdc++`
  — the .exe depends only on system DLLs (no libgcc/libstdc++ DLLs).

## Build

Requires MinGW-w64 (g++, windres) on PATH. From this folder:

    build.bat

Output: `hexbin.exe`.

## Run

    hexbin.exe                 # starts with the synthetic test buffer
    hexbin.exe somefile.bin    # opens a file at startup
    hexbin.exe --selftest      # headless logic self-test (exit 0 = all pass)

## Source layout

| File         | Purpose                                              |
|--------------|------------------------------------------------------|
| `buffer.h/cpp` | Chunked 64-bit sliding file window + search       |
| `view.h/cpp`   | Little-endian cursor decoder (explicit assembly)   |
| `main.cpp`     | Win32 Unicode GUI: panes, menus, dialogs, hotkeys |
| `app.rc`       | Icon (`app.ico`) + modal prompt dialog template    |
| `app.ico`      | Application icon (used as-is, not regenerated)      |
| `build.bat`    | windres + g++ build script                         |
| `driver.cpp`   | Optional automated GUI regression test (SendInput-based; see below) |

## Regression test (Ctrl+I inspector toggle)

`driver.cpp` is an optional automated harness that launches `hexbin.exe`,
injects real keystrokes with `SendInput` and verifies that the Data Inspector
panel toggles (open/close/open) via the Ctrl+I shortcut even while the
inspector edit control holds keyboard focus, and that Ctrl+H/Ctrl+F/Ctrl+O
still raise their dialogs from that focus state. Build and run it:

    g++ -std=c++17 -O2 driver.cpp -o driver.exe -static -static-libgcc -static-libstdc++
    driver.exe            # exits 0 = PASS, 1 = FAIL
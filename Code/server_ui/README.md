# ServerUI — dual-mode (CLI / GUI) dedicated server, proof of concept

Isolated redesign tree. **Nothing here is part of the shipping build**: `Code/xmake.lua`
includes a fixed list of subdirectories and `server_ui` is not one of them.

## Why a separate tree

`Code/server_runner/xmake.lua` uses `add_files("**.cpp|gui/**.cpp")`. Any new `.cpp`
dropped under `Code/server_runner/` is compiled straight into the shipping runner, so the
existing Win32 panel cannot be redesigned in place without risking the live server binary.

## Layout

| Path | Contents |
| --- | --- |
| `src/log/` | `LogRing` (lock-free MP/SC ring), `LogSink` (spdlog adapter), `LogModel` (virtualized view model) |
| `src/launch/` | `LaunchMode` (CLI/GUI/headless routing), `ConsoleHost` (no-black-window console control) |
| `src/core/` | `ServerCore` facade + `ICoreBackend` seam to `STServer.dll` |
| `src/metrics/`, `src/players/` | Throughput sampling; player list and moderation stream |
| `src/ui/` | `DashboardModel` (everything the panel decides), `DashboardImGui` (the drawing layer), `DashboardFonts` (CJK font loading) |
| `src/i18n/` | `Localization` — the dashboard's strings, one table per language |
| `tests/` | Standalone executables, plain asserts, no gtest dependency |

## Languages

The dashboard ships English and 简体中文. The picker sits in the status bar; the choice is
written to `config/ui-language.txt` (not `STServer.ini`: the core parses that file strictly).

Resolution order, first hit wins:

1. `STSERVER_UI_LANG` (`en`, `zh-CN`, or any `zh…` tag) — for support sessions and CI, no
   machine settings involved.
2. `config/ui-language.txt`.
3. The OS UI language (`GetUserDefaultUILanguage()` on Windows; `LC_ALL`/`LC_MESSAGES`/`LANG`
   on POSIX).

Adding a language:

1. Add the enum value to `Language` in `src/i18n/Localization.h`.
2. Add a table in `src/i18n/Localization.cpp`, in the **same key order** as `Text` — the
   `static_assert` on `std::size` fails the build if an entry is missing.
3. Add its name and code to `kNames` / `kCodes`, and its table to `kTables`. Keep the format
   keys (`RowsFormat`, `PacketsInOutFormat`) with exactly two conversions each;
   `tests/localization_test.cpp` checks that.
4. If the language needs glyphs outside Latin, check the font candidates in
   `src/ui/DashboardFonts.cpp` cover it.

Two build details that are easy to lose:

- **`Localization.cpp` carries UTF-8 literals.** MSVC decodes sources with the machine's ANSI
  code page unless `/utf-8` is on, so every target that compiles it sets
  `set_encodings("utf-8")`. Add the same line to any new target that pulls this file in.
- **ImGui's built-in font has no CJK glyphs.** `ConfigureDashboardFonts()` must run after
  `ImGui::CreateContext()` and before the backend's first `NewFrame()`; when no CJK font is
  installed the panel runs in English and the picker hides 简体中文 rather than drawing boxes.


## Verifying without xmake

xmake is not installed on every dev host. The core pieces are dependency-free and can be
checked directly:

```sh
clang++ -std=c++20 -O2 -Wall -Wextra -Werror -fsyntax-only src/log/LogRing.cpp
clang++ -std=c++20 -O2 -Wall -Wextra -Werror -o /tmp/logring tests/log_ring_test.cpp src/log/LogRing.cpp src/log/LogModel.cpp
/tmp/logring
```

## Opting into the real build

Add to `Code/xmake.lua`:

```lua
includes("server_ui")
```

and uncomment the `SkyrimTogetherServerUi` target in `xmake.lua` here.

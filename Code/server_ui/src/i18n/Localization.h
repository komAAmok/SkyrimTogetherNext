#pragma once

// Localization for the server dashboard.
//
// The dashboard is the one place a dedicated-server operator reads text that is
// not a log line, so it is where "run it in my language" actually matters.
//
// Design constraints, in the order they shaped the file:
//
//   * The string table is compiled in. The runner ships as a single executable
//     next to STServer.dll; a translation that lives in a data file can go
//     missing, and then the panel silently falls back to English with no way to
//     tell why.
//   * Keys are an enum, not strings: a missing translation is a compile error or
//     a test failure, never a runtime "???" in the UI.
//   * Every language must define every key. The table is checked at startup in
//     debug builds and by tests/localization_test.cpp in CI.
//   * The draw layer keeps taking `const char*`, which is what ImGui wants, so
//     Tr() returns the UTF-8 bytes directly and nothing allocates per frame.
//
// The selected language is persisted to config/ui-language.txt rather than the
// server ini: STServer.ini is parsed by the core with a strict reader and a
// key it does not know is not this layer's to add.

#include <cstddef>
#include <string_view>

namespace serverui::l10n
{

enum class Language : int
{
    English = 0,
    ChineseSimplified,
    Count
};

// Every user-visible string the dashboard draws itself. Text that the model
// formats from numbers (durations, byte counts) keeps the units it already uses:
// "MB/s", "ms" and "TPS" read the same in every language this ships with.
enum class Text : int
{
    // status bar
    Uptime = 0,
    Port,
    Players,
    Start,
    Restart,
    GracefulShutdown,
    Language,

    // metrics panel
    Tps,
    FrameTime,
    Cpu,
    RamRss,
    NetInOut,
    PacketsPerSec,
    PacketsInOutFormat, // "in %s  out %s"

    // player table
    Connections,
    ColumnId,
    ColumnUsername,
    ColumnPing,
    ColumnEndpoint,
    ColumnState,
    ColumnConnected,
    Kick,
    Ban,
    SendDirectMessage,

    // console panel
    Filter,
    SearchHint,
    AutoScroll,
    Export,
    RowsFormat, // "%zu / %zu rows"
    CommandHint,
    Send,

    // settings panel
    SettingsTitle,
    PortLabel,
    MaxPlayersLabel,
    TickRateLabel,
    LogLevelLabel,
    Apply,
    SettingsHint,

    // run states and roles, drawn through the model
    StateStopped,
    StateStarting,
    StateRunning,
    StateStopping,
    StateUnknown,
    RoleAdmin,
    RolePlayer,

    // window title of the (currently unwired) standalone settings panel
    ConfigurationWindow,

    // Win32 fallback panels (gui/ServerGui.cpp). They are a second front end for
    // the same server, so their text belongs in this table; a second table would
    // drift from this one the first time a label changed.
    GuiWindowTitle,       // "Skyrim Together Next Server"
    GuiWindowTitleCore,   // "Skyrim Together Next - Dedicated Server"
    GuiStatus,            // "Status"
    GuiStop,              // "Stop"
    GuiEditConfig,        // "Edit config"
    GuiStoppedRestart,    // "Stopped (restart the app to run again)"
    GuiLogStarting,       // "server: starting"
    GuiLogRunning,        // "server: running (port and settings are logged to the console file)"
    GuiLogStopped,        // "server: stopped"
    GuiLogStopRequested,  // "server: stop requested"
    GuiLogHint,           // "Server is running. Console commands and log output are written to ..."

    Count
};

// Loads the saved language once, or detects it from the OS the first time any
// of the accessors below is used. Cheap and idempotent; the draw layer calls it
// every frame.
void EnsureInitialized();

// The language the strings are currently served in.
Language Current();

// Switches the language and writes the choice to config/ui-language.txt. A
// failed write is ignored: the panel still works for this session.
// aPersist = false is for the tests, which must not edit the operator's saved
// choice just by running.
void SetLanguage(Language aLanguage, bool aPersist = true);

size_t LanguageCount();

// Returns Language::Count for an out-of-range index.
Language LanguageAt(size_t aIndex);

// The language's own name, so the picker reads "English / 简体中文" instead of a
// translated language name the user may not recognize.
const char* LanguageName(Language aLanguage);

// UTF-8 bytes for the key in the current language. Never null.
const char* Tr(Text aText);

// Same, for an explicit language; used by the tests to check every table.
const char* TrIn(Language aLanguage, Text aText);

// Where the choice is remembered. Exposed for the tests and for the docs.
const char* SettingsPath();

} // namespace serverui::l10n

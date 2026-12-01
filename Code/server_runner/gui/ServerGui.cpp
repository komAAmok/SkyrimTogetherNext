// Minimal native Win32 control panel for the dedicated server.
// Deliberately dependency free (user32/gdi32 only) so it cannot destabilize
// the server build: the existing console server loop runs on a background
// thread, this window surfaces status, player count, uptime and a log tail,
// plus Start/Stop and Edit-config actions. Passing --nogui (or --console)
// keeps the classic terminal behavior.

#include "ServerGui.h"

#ifdef _WIN32

// this file uses the W variants of the win32 api exclusively; make the
// TCHAR-dependent macros (IDC_ARROW etc.) resolve to the wide versions too
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

// winsock2.h must come before Windows.h: DediRunner.h pulls in uv.h and
// the two sockets headers conflict when windows.h got there first
#include <winsock2.h>
#include <Windows.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "../DediRunner.h"

// CoreSnapshot, RunState and ServerCore: DediRunner.h does not pull this in, and
// the telemetry block below deliberately avoids reaching into GameServer.h.
#include "../../server_ui/src/core/ServerCore.h"

// The same string table the ImGui dashboard uses. Two front ends, one table: a
// second copy of the labels would drift the first time one of them changed.
#include "../../server_ui/src/i18n/Localization.h"

// telemetry exports from STServer.dll (see Code/server/main.cpp) - the gui
// must not reach into GameServer.h directly, its include chain drags the
// whole server + TiltedConnect header world along
#ifdef _WIN32
#define GS_GUI_IMPORT extern __declspec(dllimport)
#else
#define GS_GUI_IMPORT extern
#endif
GS_GUI_IMPORT uint32_t QueryServerPlayerCount();
GS_GUI_IMPORT void RequestServerShutdown();

namespace fs = std::filesystem;

namespace
{
constexpr wchar_t kClassName[] = L"STRServerGui";

constexpr COLORREF kBackground = RGB(24, 26, 32);
constexpr COLORREF kText = RGB(226, 230, 236);

constexpr UINT_PTR kTimerId = 1;
constexpr UINT kTimerMs = 500;
constexpr UINT kRefreshMsg = WM_APP + 1; // posted by the server thread

// The string table is UTF-8; every Win32 call here takes the W variant, so each
// label is converted once per update - a handful of short strings per tick.
std::wstring Utf8ToWide(const char* acpText)
{
    if (acpText == nullptr || *acpText == '\0')
        return std::wstring();

    const int needed = MultiByteToWideChar(CP_UTF8, 0, acpText, -1, nullptr, 0);
    if (needed <= 1)
        return std::wstring();

    std::wstring out(static_cast<size_t>(needed), L'\0');
    const int written = MultiByteToWideChar(CP_UTF8, 0, acpText, -1, out.data(), needed);
    if (written <= 1)
        return std::wstring();

    out.resize(static_cast<size_t>(written - 1));
    return out;
}

std::wstring TrW(const serverui::l10n::Text aText)
{
    return Utf8ToWide(serverui::l10n::Tr(aText));
}

// Segoe UI carries no CJK glyphs. Windows' font linking usually substitutes one,
// but its spacing differs from the Latin text next to it; asking for a CJK UI
// face up front keeps the Chinese panel looking like a Windows dialog. A host
// without the face still falls back through GDI's own substitution.
const wchar_t* UiFontFace()
{
    return serverui::l10n::Current() == serverui::l10n::Language::ChineseSimplified ? L"Microsoft YaHei UI"
                                                                                   : L"Segoe UI";
}

struct GuiState
{
    HWND window{nullptr};
    HWND statusLabel{nullptr};
    HWND playersLabel{nullptr};
    HWND logView{nullptr};
    HWND startBtn{nullptr};
    HWND stopBtn{nullptr};
    HWND configBtn{nullptr};

    std::thread serverThread;
    std::atomic<bool> serverRunning{false};
    std::atomic<bool> startRequested{false};

    std::chrono::steady_clock::time_point startedAt{};

    std::mutex logMutex;
    std::deque<std::wstring> logLines;

    int storedArgc{0};
    char** storedArgv{nullptr};
};

GuiState* g_gui{nullptr};

void AppendLogLine(const std::wstring& aLine)
{
    if (!g_gui)
        return;

    std::scoped_lock lock(g_gui->logMutex);
    g_gui->logLines.push_back(aLine);
    while (g_gui->logLines.size() > 400)
        g_gui->logLines.pop_front();
}

unsigned QueryPlayerCount()
{
    return QueryServerPlayerCount();
}

void StartServerThread(int argc, char** argv)
{
    if (g_gui->serverRunning.exchange(true))
        return;

    // the runner cannot be constructed twice in one process; a stopped
    // server stays stopped until the app is relaunched
    if (g_gui->startRequested.exchange(true))
    {
        g_gui->serverRunning.store(false);
        return;
    }

    g_gui->startedAt = std::chrono::steady_clock::now();

    // Resolved on the UI thread and captured: the string table's language is a
    // plain global that EnsureInitialized() fills in, and this lambda runs next to
    // that init. Three strings are known before the thread starts, so there is no
    // reason for the worker to read the table at all.
    const std::wstring logStarting = TrW(serverui::l10n::Text::GuiLogStarting);
    const std::wstring logRunning = TrW(serverui::l10n::Text::GuiLogRunning);
    const std::wstring logStopped = TrW(serverui::l10n::Text::GuiLogStopped);

    g_gui->serverThread = std::thread([argc, argv, logStarting, logRunning, logStopped]() {
        AppendLogLine(logStarting);

        auto runner = std::make_unique<DediRunner>(argc, argv);
        AppendLogLine(logRunning);
        runner->RunGSThread();
        // runner intentionally leaks its shutdown here; process exit cleans up

        if (g_gui)
        {
            g_gui->serverRunning.store(false);
            AppendLogLine(logStopped);
            PostMessageW(g_gui->window, kRefreshMsg, 0, 0);
        }
    });
}

void StopServerThread()
{
    if (!g_gui->serverRunning.load())
        return;

    AppendLogLine(TrW(serverui::l10n::Text::GuiLogStopRequested));
    RequestServerShutdown();
}

void FormatUptime(wchar_t* aBuffer, size_t aSize)
{
    const auto secs = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::steady_clock::now() - g_gui->startedAt).count();

    const auto h = secs / 3600, m = (secs % 3600) / 60, s = secs % 60;
    const std::wstring label = TrW(serverui::l10n::Text::Uptime);
    swprintf_s(aBuffer, aSize, L"%s:  %02dh %02dm %02ds", label.c_str(), static_cast<unsigned>(h),
               static_cast<unsigned>(m), static_cast<unsigned>(s));
}

void UpdateLabels()
{
    if (!g_gui)
        return;

    const bool running = g_gui->serverRunning.load();

    const std::wstring statusLabel = TrW(serverui::l10n::Text::GuiStatus);
    const std::wstring stateText = running ? TrW(serverui::l10n::Text::StateRunning)
                                           : (g_gui->startRequested.load()
                                                  ? TrW(serverui::l10n::Text::GuiStoppedRestart)
                                                  : TrW(serverui::l10n::Text::StateStopped));

    wchar_t status[160]{};
    swprintf_s(status, L"%s:  %s", statusLabel.c_str(), stateText.c_str());
    SetWindowTextW(g_gui->statusLabel, status);

    wchar_t players[64]{};
    const std::wstring playersLabel = TrW(serverui::l10n::Text::Players);
    swprintf_s(players, L"%s:  %u", playersLabel.c_str(), running ? QueryPlayerCount() : 0u);
    SetWindowTextW(g_gui->playersLabel, players);

    EnableWindow(g_gui->startBtn, !running && !g_gui->startRequested.load());
    EnableWindow(g_gui->stopBtn, running);
}

void PumpLog()
{
    if (!g_gui)
        return;

    std::wstring text;
    {
        std::scoped_lock lock(g_gui->logMutex);
        for (const auto& line : g_gui->logLines)
            text += line + L"\r\n";
    }
    SetWindowTextW(g_gui->logView, text.c_str());

    // keep the tail visible
    const LRESULT lines = SendMessageW(g_gui->logView, EM_GETLINECOUNT, 0, 0);
    SendMessageW(g_gui->logView, EM_LINESCROLL, 0, lines);
}

void OpenConfigInNotepad()
{
    fs::path configPath = fs::current_path() / "config" / "STServer.ini";
    if (!fs::exists(configPath))
    {
        fs::create_directories(configPath.parent_path());
    }

    ShellExecuteW(nullptr, L"open", L"notepad.exe", configPath.c_str(), nullptr, SW_SHOWNORMAL);
}

LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        g_gui = static_cast<GuiState*>(cs->lpCreateParams);

        // Status gets 400 px: "Stopped (restart the app to run again)" and its
        // Chinese counterpart both overflowed the old 200 px strip and were cut
        // off mid-word. The window was widened to match, see RunGui below.
        g_gui->statusLabel = CreateWindowExW(0, L"STATIC", L"",
            WS_CHILD | WS_VISIBLE | SS_LEFT, 20, 18, 400, 22, hWnd, nullptr, nullptr, nullptr);
        g_gui->playersLabel = CreateWindowExW(0, L"STATIC", L"",
            WS_CHILD | WS_VISIBLE | SS_LEFT, 430, 18, 110, 22, hWnd, nullptr, nullptr, nullptr);

        g_gui->startBtn = CreateWindowExW(0, L"BUTTON", TrW(serverui::l10n::Text::Start).c_str(),
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 550, 14, 90, 28, hWnd, reinterpret_cast<HMENU>(1), nullptr, nullptr);
        g_gui->stopBtn = CreateWindowExW(0, L"BUTTON", TrW(serverui::l10n::Text::GuiStop).c_str(),
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_DISABLED, 650, 14, 90, 28, hWnd, reinterpret_cast<HMENU>(2), nullptr, nullptr);
        g_gui->configBtn = CreateWindowExW(0, L"BUTTON", TrW(serverui::l10n::Text::GuiEditConfig).c_str(),
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 750, 14, 120, 28, hWnd, reinterpret_cast<HMENU>(3), nullptr, nullptr);

        g_gui->logView = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY, 20, 60, 840, 380, hWnd, nullptr, nullptr, nullptr);

        HFONT font = CreateFontW(18, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, UiFontFace());
        for (HWND h : {g_gui->statusLabel, g_gui->playersLabel, g_gui->logView, g_gui->startBtn, g_gui->stopBtn, g_gui->configBtn})
            SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        break;
    }

    case WM_TIMER:
        UpdateLabels();
        PumpLog();
        return 0;

    case kRefreshMsg:
        UpdateLabels();
        PumpLog();
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case 1: StartServerThread(g_gui->storedArgc, g_gui->storedArgv); break;
        case 2: StopServerThread(); break;
        case 3: OpenConfigInNotepad(); break;
        }
        return 0;

    case WM_CTLCOLORSTATIC: {
        const HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, kText);
        SetBkColor(dc, kBackground);
        return reinterpret_cast<LRESULT>(GetStockObject(DKGRAY_BRUSH));
    }

    case WM_DESTROY:
        StopServerThread();
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hWnd, msg, wParam, lParam);
}
} // namespace

namespace server_gui
{
bool RequestGuiMode(int argc, char** argv)
{
    for (int i = 1; i < argc; i++)
    {
        if (std::strcmp(argv[i], "--nogui") == 0 || std::strcmp(argv[i], "--console") == 0)
            return false;

        // A config generation run has no server to show, and the GUI would
        // otherwise swallow the argument and start a window instead.
        if (std::strcmp(argv[i], "--generate-config") == 0)
            return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Dashboard path: a core already exists and owns the server.
//
// Deliberately separate from the legacy RunGui above rather than a refactor of
// it. The legacy path owns its own DediRunner on a thread; this one only reads
// an externally owned ServerCore. Sharing the globals would mean one of the two
// paths silently driving the other's server.
// ---------------------------------------------------------------------------
namespace
{
constexpr wchar_t kCoreClassName[] = L"STRServerGuiCore";
constexpr UINT_PTR kCoreTimerId = 1;
constexpr UINT kCoreTimerMs = 250;

struct CoreGuiState
{
    HWND window{nullptr};
    HWND statusLabel{nullptr};
    HWND playersLabel{nullptr};
    HWND metricsLabel{nullptr};
    HWND logView{nullptr};
    HWND stopBtn{nullptr};
    HWND consoleEdit{nullptr};
    serverui::ServerCore* core{nullptr};
};

CoreGuiState* g_coreGui{nullptr};

void CoreUpdateLabels()
{
    if (g_coreGui == nullptr || g_coreGui->core == nullptr)
        return;

    const serverui::CoreSnapshot snap = g_coreGui->core->Snapshot();

    // State
    serverui::l10n::Text stateKey = serverui::l10n::Text::StateStopped;
    switch (snap.state)
    {
    case serverui::RunState::Starting: stateKey = serverui::l10n::Text::StateStarting; break;
    case serverui::RunState::Running: stateKey = serverui::l10n::Text::StateRunning; break;
    case serverui::RunState::Stopping: stateKey = serverui::l10n::Text::StateStopping; break;
    case serverui::RunState::Stopped:
    default: stateKey = serverui::l10n::Text::StateStopped; break;
    }
    const std::wstring stateText = TrW(stateKey);

    const uint64_t totalSeconds = snap.uptimeMs / 1000;
    const uint64_t h = totalSeconds / 3600;
    const uint64_t m = (totalSeconds % 3600) / 60;
    const uint64_t s = totalSeconds % 60;

    wchar_t status[320]{};
    swprintf_s(status, L"%s:  %s     %s:  %02lluh %02llum %02llus     %s:  %u",
        TrW(serverui::l10n::Text::GuiStatus).c_str(),
        stateText.c_str(),
        TrW(serverui::l10n::Text::Uptime).c_str(),
        static_cast<unsigned long long>(h),
        static_cast<unsigned long long>(m),
        static_cast<unsigned long long>(s),
        TrW(serverui::l10n::Text::Port).c_str(),
        static_cast<unsigned>(snap.port));
    SetWindowTextW(g_coreGui->statusLabel, status);

    wchar_t players[128]{};
    swprintf_s(players, L"%s:  %u", TrW(serverui::l10n::Text::Players).c_str(), snap.playerCount);
    SetWindowTextW(g_coreGui->playersLabel, players);

    // A 0 metric means "not measured" and renders as "-", never as a fake 0.
    wchar_t metrics[512]{};
    wchar_t cpu[32]{};
    if (snap.cpuPercent > 0.0)
        swprintf_s(cpu, L"%.1f%%", snap.cpuPercent);
    else
        swprintf_s(cpu, L"-");

    wchar_t rss[32]{};
    if (snap.memRssBytes > 0)
        swprintf_s(rss, L"%.1f MiB", static_cast<double>(snap.memRssBytes) / (1024.0 * 1024.0));
    else
        swprintf_s(rss, L"-");

    swprintf_s(metrics, L"%s:  %.1f     %s:  %.2f ms     %s:  %s     %s:  %s     %s:  %llu / %llu KB/s",
        TrW(serverui::l10n::Text::Tps).c_str(),
        snap.tps,
        TrW(serverui::l10n::Text::FrameTime).c_str(),
        snap.frameTimeMs,
        TrW(serverui::l10n::Text::Cpu).c_str(),
        cpu,
        TrW(serverui::l10n::Text::RamRss).c_str(),
        rss,
        TrW(serverui::l10n::Text::NetInOut).c_str(),
        static_cast<unsigned long long>(snap.netInBytesPerSec / 1024),
        static_cast<unsigned long long>(snap.netOutBytesPerSec / 1024));
    SetWindowTextW(g_coreGui->metricsLabel, metrics);

    EnableWindow(g_coreGui->stopBtn, snap.state == serverui::RunState::Running);
}

void CorePumpLog()
{
    if (g_coreGui == nullptr || g_coreGui->logView == nullptr)
        return;

    // This panel has no access to the core's log ring - ServerCore does not
    // expose one, and the ImGui dashboard gets its lines from the host, not from
    // the core - so the control carries the pointer to the log file instead of a
    // tail it cannot read. Written once; the text never changes.
    static std::wstring s_last;
    const std::wstring hint = TrW(serverui::l10n::Text::GuiLogHint);
    wchar_t buffer[4096]{};
    swprintf_s(buffer, L"%s\r\n", hint.c_str());

    if (s_last != buffer)
    {
        SetWindowTextW(g_coreGui->logView, buffer);
        s_last = buffer;
    }
}

LRESULT CALLBACK CoreWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        g_coreGui = static_cast<CoreGuiState*>(cs->lpCreateParams);

        g_coreGui->statusLabel = CreateWindowExW(0, L"STATIC", L"",
            WS_CHILD | WS_VISIBLE | SS_LEFT, 16, 12, 720, 22, hWnd, nullptr, nullptr, nullptr);
        g_coreGui->playersLabel = CreateWindowExW(0, L"STATIC", L"",
            WS_CHILD | WS_VISIBLE | SS_LEFT, 16, 38, 240, 22, hWnd, nullptr, nullptr, nullptr);
        g_coreGui->metricsLabel = CreateWindowExW(0, L"STATIC", L"",
            WS_CHILD | WS_VISIBLE | SS_LEFT, 16, 64, 900, 22, hWnd, nullptr, nullptr, nullptr);

        g_coreGui->stopBtn = CreateWindowExW(0, L"BUTTON", TrW(serverui::l10n::Text::GracefulShutdown).c_str(),
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 760, 12, 160, 30, hWnd, reinterpret_cast<HMENU>(1), nullptr, nullptr);

        g_coreGui->logView = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY, 16, 96, 904, 380, hWnd, nullptr, nullptr, nullptr);

        g_coreGui->consoleEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 16, 486, 780, 26, hWnd, nullptr, nullptr, nullptr);

        CreateWindowExW(0, L"BUTTON", TrW(serverui::l10n::Text::Send).c_str(),
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 804, 486, 116, 26, hWnd, reinterpret_cast<HMENU>(2), nullptr, nullptr);

        HFONT font = CreateFontW(16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, UiFontFace());
        for (HWND h : {g_coreGui->statusLabel, g_coreGui->playersLabel, g_coreGui->metricsLabel,
                 g_coreGui->logView, g_coreGui->consoleEdit, g_coreGui->stopBtn})
        {
            SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        }
        break;
    }

    case WM_TIMER:
        CoreUpdateLabels();
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case 1: // graceful shutdown
            if (g_coreGui != nullptr && g_coreGui->core != nullptr)
                g_coreGui->core->RequestStop();
            return 0;

        case 2: { // send console command
            if (g_coreGui == nullptr || g_coreGui->core == nullptr)
                return 0;

            wchar_t text[1024]{};
            GetWindowTextW(g_coreGui->consoleEdit, text, static_cast<int>(std::size(text)));
            if (text[0] == L'\0')
                return 0;

            // Convert to UTF-8 for the core, which speaks std::string_view.
            char utf8[2048]{};
            const int written = WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, static_cast<int>(sizeof(utf8)), nullptr, nullptr);
            if (written > 0)
                g_coreGui->core->SubmitCommand(std::string_view(utf8, static_cast<size_t>(written - 1)));

            SetWindowTextW(g_coreGui->consoleEdit, L"");
            return 0;
        }
        }
        return 0;

    case WM_CTLCOLORSTATIC: {
        const HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, RGB(226, 230, 236));
        SetBkColor(dc, RGB(24, 26, 32));
        return reinterpret_cast<LRESULT>(GetStockObject(DKGRAY_BRUSH));
    }

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hWnd, msg, wParam, lParam);
}
} // namespace

int RunGuiWithCore(int argc, char** argv, serverui::ServerCore& aCore)
{
    (void)argc;
    (void)argv;

    // Picks up config/ui-language.txt (or the OS language) before the window
    // title and every child label are created from the table.
    serverui::l10n::EnsureInitialized();

    CoreGuiState state;
    state.core = &aCore;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = CoreWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(24, 26, 32));
    wc.lpszClassName = kCoreClassName;
    RegisterClassExW(&wc);

    state.window = CreateWindowExW(0, kCoreClassName, TrW(serverui::l10n::Text::GuiWindowTitleCore).c_str(),
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 960, 580,
        nullptr, nullptr, wc.hInstance, &state);
    if (state.window == nullptr)
        return 1;

    ShowWindow(state.window, SW_SHOW);
    UpdateWindow(state.window);
    SetTimer(state.window, kCoreTimerId, kCoreTimerMs, nullptr);

    CoreUpdateLabels();
    CorePumpLog();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    return static_cast<int>(msg.wParam);
}

int RunGui(int argc, char** argv)
{
    // Before the window is created: CreateWindowExW below copies the title
    // immediately, and an uninitialized table would leave it empty.
    serverui::l10n::EnsureInitialized();

    GuiState state;
    state.storedArgc = argc;
    state.storedArgv = argv;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(kBackground);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    state.window = CreateWindowExW(0, kClassName, TrW(serverui::l10n::Text::GuiWindowTitle).c_str(),
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, CW_USEDEFAULT, CW_USEDEFAULT, 900, 500,
        nullptr, nullptr, wc.hInstance, &state);
    if (!state.window)
        return 1;

    ShowWindow(state.window, SW_SHOW);
    UpdateWindow(state.window);
    SetTimer(state.window, kTimerId, kTimerMs, nullptr);

    // Fills the two labels now: WM_CREATE leaves them empty on purpose, and
    // waiting for the first timer tick would show a blank strip for 500 ms.
    UpdateLabels();

    StartServerThread(argc, argv);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (state.serverThread.joinable())
        state.serverThread.join();

    return static_cast<int>(msg.wParam);
}
} // namespace server_gui

#endif // _WIN32

#include "Localization.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace serverui::l10n
{
namespace
{

constexpr size_t kTextCount = static_cast<size_t>(Text::Count);

// One array per language, sized by its own initializer and then compared against
// the enum below. Declaring them `[kTextCount]` would let a forgotten entry slide
// through as a null pointer (an array initializer may be short); the static
// assert below turns that into a build error instead. An entry that is present
// but empty is caught by tests/localization_test.cpp.
const char* const kEnglish[] = {
    // status bar
    "Uptime",
    "Port",
    "Players",
    "Start",
    "Restart",
    "Graceful Shutdown",
    "Language",

    // metrics
    "TPS",
    "Frame time",
    "CPU",
    "RAM (RSS)",
    "Net in / out",
    "Packets/s",
    "in %s  out %s",

    // players
    "Connections",
    "ID",
    "Username",
    "Ping",
    "Endpoint",
    "State",
    "Connected",
    "Kick",
    "Ban",
    "Send DM",

    // console
    "Filter",
    "search...",
    "Auto-scroll",
    "Export",
    "%zu / %zu rows",
    "enter a command, Up/Down for history",
    "Send",

    // settings
    "Dedicated server settings",
    "Port",
    "Max players",
    "Tick rate",
    "Log level",
    "Apply",
    "Port and tick rate need a restart; the core rejects what it cannot apply live.",

    // states and roles
    "Stopped",
    "Starting",
    "Running",
    "Stopping",
    "Unknown",
    "admin",
    "player",

    "Configuration",

    // Win32 fallback panels (gui/ServerGui.cpp)
    "Skyrim Together Next Server",
    "Skyrim Together Next - Dedicated Server",
    "Status",
    "Stop",
    "Edit config",
    "Stopped (restart the app to run again)",
    "server: starting",
    "server: running (port and settings are logged to the console file)",
    "server: stopped",
    "server: stop requested",
    "Server is running. Console commands and log output are written to logs/STServerOut.log.",
};

const char* const kChineseSimplified[] = {
    // status bar
    "运行时长",
    "端口",
    "玩家",
    "启动",
    "重启",
    "优雅关闭",
    "语言",

    // metrics
    "TPS",
    "帧耗时",
    "CPU",
    "内存 (RSS)",
    "网络 入 / 出",
    "包/秒",
    "入 %s  出 %s",

    // players
    "连接",
    "编号",
    "用户名",
    "延迟",
    "地址",
    "状态",
    "已连接",
    "踢出",
    "封禁",
    "发送私信",

    // console
    "过滤",
    "搜索…",
    "自动滚动",
    "导出",
    "%zu / %zu 行",
    "输入命令，↑/↓ 翻历史",
    "发送",

    // settings
    "专用服务器设置",
    "端口",
    "最大玩家数",
    "Tick 频率",
    "日志级别",
    "应用",
    "端口与 Tick 频率需要重启后生效；核心会拒绝无法热改的设置。",

    // states and roles
    "已停止",
    "启动中",
    "运行中",
    "停止中",
    "未知",
    "管理员",
    "玩家",

    "配置",

    // Win32 fallback panels (gui/ServerGui.cpp)
    "Skyrim Together Next 服务器",
    "Skyrim Together Next - 专用服务器",
    "状态",
    "停止",
    "编辑配置",
    "已停止（重启程序后才能再次开服）",
    "服务器：正在启动",
    "服务器：运行中（端口与设置已写入控制台日志文件）",
    "服务器：已停止",
    "服务器：已请求停止",
    "服务器运行中。控制台命令和日志输出写入 logs/STServerOut.log。",
};

constexpr size_t kTableCount = static_cast<size_t>(Language::Count);
static_assert(kTableCount == 2, "add the new table to kTables and LanguageName below");

// A key added to Text but forgotten in a table is a build error, not a blank
// label at runtime: both arrays are sized by their initializer, so a short one
// fails here.
static_assert(std::size(kEnglish) == kTextCount, "kEnglish is missing an entry for a Text key");
static_assert(std::size(kChineseSimplified) == kTextCount,
              "kChineseSimplified is missing an entry for a Text key");

const char* const* const kTables[kTableCount] = {kEnglish, kChineseSimplified};

const char* const kNames[kTableCount] = {"English", "简体中文"};

// The language codes written to disk. Stable, unlike the display names.
const char* const kCodes[kTableCount] = {"en", "zh-CN"};

Language g_language = Language::English;
bool g_initialized = false;

constexpr const char* kSettingsPath = "config/ui-language.txt";

const char* CodeOf(Language aLanguage)
{
    const auto index = static_cast<size_t>(aLanguage);
    return index < kTableCount ? kCodes[index] : kCodes[0];
}

Language FromCode(std::string_view aCode)
{
    for (size_t i = 0; i < kTableCount; ++i)
    {
        if (aCode == kCodes[i])
            return static_cast<Language>(i);
    }

    // "zh", "zh-Hans", "zh-hans-CN"... all mean the same table here.
    if (aCode.rfind("zh", 0) == 0)
        return Language::ChineseSimplified;

    return Language::English;
}

Language DetectSystemLanguage()
{
#ifdef _WIN32
    const LANGID id = GetUserDefaultUILanguage();
    if (PRIMARYLANGID(id) == LANG_CHINESE)
        return Language::ChineseSimplified;
    return Language::English;
#else
    // The POSIX side has no API for this; the locale environment is the
    // convention, and LC_ALL wins over LC_MESSAGES and LANG.
    for (const char* name : {"LC_ALL", "LC_MESSAGES", "LANG"})
    {
        const char* value = std::getenv(name);
        if (value != nullptr && value[0] != '\0')
        {
            const std::string_view tag(value);
            return tag.rfind("zh", 0) == 0 ? Language::ChineseSimplified : Language::English;
        }
    }
    return Language::English;
#endif
}

Language LoadSaved()
{
    std::ifstream file(kSettingsPath, std::ios::binary);
    if (!file)
        return Language::Count; // "nothing saved", not a real language

    std::string code;
    std::getline(file, code);
    while (!code.empty() && (code.back() == '\r' || code.back() == '\n' || code.back() == ' '))
        code.pop_back();

    if (code.empty())
        return Language::Count;

    return FromCode(code);
}

void SaveLanguage(Language aLanguage)
{
    std::error_code ignored;
    const std::filesystem::path path(kSettingsPath);
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path(), ignored);

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file)
        return;

    file << CodeOf(aLanguage) << '\n';
}

} // namespace

void EnsureInitialized()
{
    if (g_initialized)
        return;

    g_initialized = true;

    // An explicit override outranks both the saved choice and the OS: it is what
    // a support session tells the operator to try, and what CI uses to render a
    // language without changing the machine.
    if (const char* overrideCode = std::getenv("STSERVER_UI_LANG"))
    {
        if (overrideCode[0] != '\0')
        {
            g_language = FromCode(overrideCode);
            return;
        }
    }

    const Language saved = LoadSaved();
    g_language = saved != Language::Count ? saved : DetectSystemLanguage();
}

Language Current()
{
    EnsureInitialized();
    return g_language;
}

void SetLanguage(Language aLanguage, bool aPersist)
{
    if (static_cast<size_t>(aLanguage) >= kTableCount)
        return;

    EnsureInitialized();
    if (g_language == aLanguage)
    {
        // Still persist: the user may be re-asserting the detected default, and
        // that is a real choice worth remembering for the next launch.
        if (aPersist)
            SaveLanguage(aLanguage);
        return;
    }

    g_language = aLanguage;
    if (aPersist)
        SaveLanguage(aLanguage);
}

size_t LanguageCount()
{
    return kTableCount;
}

Language LanguageAt(size_t aIndex)
{
    return aIndex < kTableCount ? static_cast<Language>(aIndex) : Language::Count;
}

const char* LanguageName(Language aLanguage)
{
    const auto index = static_cast<size_t>(aLanguage);
    return index < kTableCount ? kNames[index] : kNames[0];
}

const char* TrIn(Language aLanguage, Text aText)
{
    const auto language = static_cast<size_t>(aLanguage);
    const auto text = static_cast<size_t>(aText);
    if (language >= kTableCount || text >= kTextCount)
        return "";

    return kTables[language][text];
}

const char* Tr(Text aText)
{
    return TrIn(Current(), aText);
}

const char* SettingsPath()
{
    return kSettingsPath;
}

} // namespace serverui::l10n

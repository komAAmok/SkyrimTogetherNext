#include "DashboardFonts.h"

#include <imgui.h>

#include <cstdio>
#include <cstring>
#include <filesystem>

namespace serverui
{
namespace
{

// 17 px keeps a CJK glyph legible at 100% scaling without inflating the atlas;
// the built-in font this replaces was 13 px.
constexpr float kFontSize = 17.0f;

// System fonts only. Nothing is downloaded and nothing is shipped: a file that
// is not there is simply skipped, and the next candidate is tried.
//
// Windows: Microsoft YaHei (msyh.ttc) is the shell UI font on every SKU that can
// run this server, and it is a collection - face 0 is the regular weight.
// Linux: Noto CJK is the common package; DejaVu is the last resort and carries
// no CJK, which the return value below reports honestly.
const char* const kFontCandidates[] = {
#ifdef _WIN32
    "C:/Windows/Fonts/msyh.ttc",
    "C:/Windows/Fonts/msyh.ttf",
    "C:/Windows/Fonts/msyhl.ttc",
    "C:/Windows/Fonts/simhei.ttf",
    "C:/Windows/Fonts/simsun.ttc",
    "C:/Windows/Fonts/segoeui.ttf",
#else
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJKsc-Regular.otf",
    "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
#endif
};

// Files that carry no CJK coverage; loading one of these must not make the
// picker claim Chinese is drawable.
bool IsLatinOnly(const char* apPath)
{
    const char* const kLatinOnly[] = {
        "segoeui.ttf",
        "DejaVuSans.ttf",
    };

    for (const char* name : kLatinOnly)
    {
        if (std::strstr(apPath, name) != nullptr)
            return true;
    }
    return false;
}

bool g_supportsChinese = false;

} // namespace

bool ConfigureDashboardFonts()
{
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();

    ImFontConfig config;
    config.OversampleH = 2;
    config.OversampleV = 2;
    config.PixelSnapH = false;
    // Face 0 of a .ttc collection; ignored for plain .ttf files.
    config.FontNo = 0;

    // ~2500 common glyphs instead of the full 20k+ range: the atlas stays small
    // enough for the D3D11/OpenGL texture limits on the oldest supported hosts.
    const ImWchar* ranges = io.Fonts->GetGlyphRangesChineseSimplifiedCommon();

    std::error_code ec;
    for (const char* path : kFontCandidates)
    {
        if (!std::filesystem::exists(path, ec))
            continue;

        ImFont* font = io.Fonts->AddFontFromFileTTF(path, kFontSize, &config, ranges);
        if (font == nullptr)
            continue;

        // A .ttc that failed to open leaves the default font in place; ImGui
        // reports that as a non-null font with no glyphs, so the name is the
        // only honest signal available here.
        g_supportsChinese = !IsLatinOnly(path);
        return g_supportsChinese;
    }

    io.Fonts->AddFontDefault();
    g_supportsChinese = false;
    return false;
}

bool DashboardFontSupportsChinese()
{
    return g_supportsChinese;
}

} // namespace serverui

#pragma once

// Font setup for the ImGui dashboard.
//
// ImGui ships ProggyClean, which carries Latin glyphs only: a Chinese label
// drawn with it comes out as boxes. The dashboard therefore needs a real UI font
// from the host, and the atlas has to be built before the first frame - adding a
// font later means rebuilding the atlas and re-uploading the texture through the
// backend, which is exactly the kind of per-host plumbing this file avoids.
//
// Call it once, right after ImGui::CreateContext() and before the backend's
// first NewFrame(). It never fails: with no usable font file the default font is
// installed and the dashboard keeps working, in English.

namespace serverui
{

// Returns true when a font with CJK coverage was installed. The language picker
// uses that to avoid offering 简体中文 on a host that cannot draw it.
bool ConfigureDashboardFonts();

// Result of the last ConfigureDashboardFonts() call.
bool DashboardFontSupportsChinese();

} // namespace serverui

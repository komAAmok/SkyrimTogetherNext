local function istable(t) return type(t) == 'table' end

local function build_runner()
    set_kind("binary")
    set_group("Server")
    set_symbols("debug", "hidden")
    add_includedirs(
        ".",
        "../",
        "../server/",
        "../../Libraries/")
    add_headerfiles("**.h")
    -- Everything except the GUI subdirectory, which each platform adds
    -- explicitly, and tests/, which is a binary of its own below - that file
    -- carries a main() and, globbed in here, was linked next to main.cpp's.
    -- The four launch-layer files below are excluded here and added by the
    -- target, because DashboardHost.cpp includes <d3d11.h> and must never
    -- reach a Linux compile:
    --   DediCoreBackend.cpp  portable, added by the target on both platforms
    --   RunnerLaunch.cpp     portable, added by the target on both platforms
    --   DashboardHost.cpp    Windows + D3D11 only, added inside is_plat("windows")
    add_files(
        "**.cpp|gui/**.cpp|tests/**.cpp|DashboardHost.cpp|DashboardHostLinux.cpp|DediCoreBackend.cpp|RunnerLaunch.cpp")
    if is_plat("windows") then
        add_files("server_runner.rc")
        -- windowed control panel (pure win32, no extra deps)
        add_files("gui/ServerGui.cpp")
        add_syslinks("gdi32")
    end
    add_deps(
        "CommonLib",
        "Console",
        "BaseLib")
    add_packages(
        "tiltedcore",
        "spdlog",
        "hopscotch-map",
        "libuv")
    add_defines("SPDLOG_HEADER_ONLY")
end

target("SkyrimServerRunner")
    set_basename("SkyrimTogetherServer")
    add_defines("TARGET_PREFIX=\"st\"")
    -- we want uniform names for both runner and dll under windows for
    -- scripting/ux reasons
    build_runner()
    -- core dll
    add_deps("SkyrimTogetherServer")

    -- Dual-mode launch layer. The core (log capture, mode routing, player list,
    -- moderation, metrics) is platform independent and is built on BOTH Windows
    -- and Linux. Only the presentation differs:
    --
    --   Windows  ImGui + D3D11 dashboard via the vendored backends (ImGuiImpl).
    --   Linux    the SAME draw layer (ui/DashboardImGui.cpp), hosted by
    --            GLFW + OpenGL3 instead of Win32 + D3D11.
    --
    -- Both platforms default to the GUI when a display is reachable and fall
    -- back to the console when it is not, so a headless VPS needs no
    -- configuration. Either way there is exactly one ServerCore and one server
    -- per process: DashboardHostLinux.cpp and DashboardHost.cpp are mutually
    -- exclusive, and the shared draw layer is added once per platform.
    add_defines("SERVERUI_ENABLED=1")
    add_includedirs("../server_ui/src")
    add_files(
        "../server_ui/src/log/**.cpp",
        "../server_ui/src/launch/**.cpp",
        "../server_ui/src/core/**.cpp",
        "../server_ui/src/metrics/**.cpp",
        "../server_ui/src/players/**.cpp",
        "../server_ui/src/i18n/**.cpp",
        "../server_ui/src/ui/DashboardModel.cpp",
        "../server_ui/src/ui/Sparkline.cpp",
        "DediCoreBackend.cpp",
        "RunnerLaunch.cpp")

    if is_plat("windows") then
        -- user32 is not incidental: LaunchMode.cpp probes the window station
        -- (OpenInputDesktop, GetProcessWindowStation, GetUserObjectInformation)
        -- to decide whether a GUI is even possible, and those are User32 entry
        -- points. The GUI backends below pull user32 in as a side effect, but
        -- the console-only build does not compile them, so the dependency is
        -- named here rather than left to depend on which dashboard is enabled.
        add_syslinks("psapi", "iphlpapi", "user32")

        -- The ImGui dashboard. ImGuiImpl already compiles the vendored Win32 and
        -- DX11 backends (Code/components/imgui), so they are a dependency here,
        -- never a second copy of the same sources: adding those .cpp files again
        -- would duplicate ImGui_ImplWin32_*/ImGui_ImplDX11_* at link time.
        --
        -- The package is still declared on THIS target: add_packages inside a
        -- dependency is private to that dependency, so ImGuiImpl's imgui package
        -- publishes no include directory to its dependents. Without this line
        -- DashboardImGui.cpp and DashboardHost.cpp fail with
        -- C1083: cannot open include file: 'imgui.h' - and only on Windows,
        -- because the Linux branch below names the package itself. That asymmetry
        -- is why the Windows build was the one that broke.
        add_deps("ImGuiImpl")
        add_packages("imgui")
        add_defines("SERVERUI_DASHBOARD_IMGUI=1")
        add_includedirs("../components/imgui")
        add_files(
            "../server_ui/src/ui/DashboardImGui.cpp",
            "../server_ui/src/ui/DashboardFonts.cpp",
            "DashboardHost.cpp")
        add_syslinks("d3d11", "dxgi", "d3dcompiler")
        -- Localization.cpp carries UTF-8 string literals. Without this MSVC
        -- decodes them with the machine's ANSI code page (GBK on Chinese
        -- Windows) and the panel shows mojibake instead of 中文.
        set_encodings("utf-8")
    end

    -- Linux dashboard: the same draw layer, hosted by GLFW + OpenGL3 instead of
    -- Win32 + D3D11. DashboardImGui.cpp is shared - it only ever calls ImGui
    -- core API, so it needs no per-platform variant.
    if is_plat("linux") then
        add_defines("SERVERUI_DASHBOARD_IMGUI=1")
        add_files(
            "../server_ui/src/ui/DashboardImGui.cpp",
            "../server_ui/src/ui/DashboardFonts.cpp",
            "DashboardHostLinux.cpp")
        add_packages("imgui", "glfw", "opengl")
    end

-- The launch decision's checks. They are kept next to the runner because they
-- test RunnerLaunch, but they end in a binary of their own: the test file has a
-- main(), and building it into the runner linked two of them. Nothing here
-- needs a package - RunnerLaunch.h promises to use std:: only.
target("RunnerLaunchTest")
    set_kind("binary")
    set_group("Tests")
    add_includedirs(".", "../server_ui/src")
    add_files(
        "tests/runner_launch_test.cpp",
        "RunnerLaunch.cpp",
        "../server_ui/src/launch/LaunchMode.cpp")

    -- LaunchMode.cpp is not std-only on Windows: it asks User32 whether the
    -- process owns an interactive window station. Nothing else in this test
    -- pulls User32 in, so the link stopped on LNK2019 for OpenInputDesktop and
    -- the three calls around it.
    if is_plat("windows") then
        add_syslinks("user32")
    end

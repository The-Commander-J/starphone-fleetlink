-- StarPhone Browser ("NetView"): web pages on StarPhone Pro Max (Starfield). An SFSE plugin built on CommonLibSF, and
-- a program beside it that runs the page in WebView2.
includes("lib/commonlibsf")

set_project("StarPhoneBrowser")
set_version("0.1.0")
set_languages("c++23")
set_warnings("allextra")

add_rules("mode.debug", "mode.releasedbg")

add_requires("stb")            -- stb_truetype: text; stb_image: the screencast's JPEG pictures
add_requires("nlohmann_json")  -- DevTools messages in the host

-- the unpacked NuGet package Microsoft.Web.WebView2 (the workflow fetches it)
option("webview2")
    set_default("build/webview2")
    set_showmenu(true)
    set_description("Folder of the Microsoft.Web.WebView2 package")
option_end()

local app_files = { "src/app.cpp", "src/core/canvas.cpp", "src/core/util.cpp", "src/win/hostlink.cpp", "src/win/mouse.cpp" }

target("StarPhoneBrowser")
    add_rules("commonlibsf.plugin", {
        name = "StarPhoneBrowser",
        author = "The-Commander-J",
        description = "Web pages on StarPhone Pro Max"
    })
    add_files("src/plugin.cpp", app_files)
    add_includedirs("src", "include")
    add_packages("stb")
    add_syslinks("user32", "ole32", "oleaut32", "shell32", "uuid")
    add_cxflags("/utf-8")

target("NetViewHost")
    set_kind("binary")
    set_runtimes("MT")  -- no Visual C++ runtime needed for it
    add_files("host/main.cpp")
    add_includedirs("src")
    add_packages("stb", "nlohmann_json")
    add_defines("UNICODE", "_UNICODE")
    add_cxflags("/utf-8")
    add_ldflags("/SUBSYSTEM:WINDOWS", { force = true })
    add_syslinks("WebView2LoaderStatic", "windowsapp", "d3d11", "dxgi", "coremessaging", "user32", "ole32", "oleaut32", "shell32", "advapi32", "version", "shlwapi")
    on_load(function (target)
        local dir = path.absolute(get_config("webview2") or "build/webview2", os.projectdir())
        target:add("sysincludedirs", path.join(dir, "build/native/include"))
        target:add("linkdirs", path.join(dir, "build/native/x64"))
    end)

-- BrowserTest: the app with a fake phone and the real host
target("BrowserTest")
    set_kind("binary")
    set_default(false)
    add_files("test/browser_test.cpp", app_files)
    add_includedirs("src", "include")
    add_packages("stb")
    add_syslinks("user32", "ole32", "oleaut32", "shell32", "uuid")
    add_cxflags("/utf-8")

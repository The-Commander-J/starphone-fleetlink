-- StarPhone Arcade: handheld titles on StarPhone Pro Max (Starfield). An SFSE plugin built on CommonLibSF, with mGBA
-- linked in.
includes("lib/commonlibsf")

set_project("StarPhoneArcade")
set_version("0.1.0")
set_languages("c++23")
set_warnings("allextra")
set_runtimes("MT")  -- as mGBA is built

add_rules("mode.debug", "mode.releasedbg")

add_requires("stb")  -- stb_truetype: text; stb_image_write: the test's pictures

-- mGBA as a static library, built with CMake before (see .github/workflows/build.yml)
option("mgba")
    set_default("build/mgba")
    set_showmenu(true)
    set_description("Folder of the built mGBA library")
option_end()

local app_files = { "src/app.cpp", "src/engine.cpp", "src/screen.cpp", "src/core/canvas.cpp", "src/core/util.cpp", "src/win/pads.cpp", "src/win/speaker.cpp" }

rule("mgba")
    on_load(function (target)
        local dir = path.absolute(get_config("mgba") or "build/mgba", os.projectdir())
        target:add("sysincludedirs", path.join(os.projectdir(), "lib/mgba/include"), path.join(dir, "include"))
        target:add("linkdirs", dir, path.join(dir, "Release"))
        target:add("links", "mgba")
        target:add("syslinks", "ws2_32", "shlwapi", "shell32", "ole32", "user32", "winmm")
        target:add("defines", "BUILD_STATIC")
    end)
rule_end()

target("StarPhoneArcade")
    add_rules("commonlibsf.plugin", {
        name = "StarPhoneArcade",
        author = "The-Commander-J",
        description = "Handheld titles on StarPhone Pro Max"
    })
    add_rules("mgba")
    add_files("src/plugin.cpp", app_files)
    add_includedirs("src", "include")
    add_packages("stb")
    add_cxflags("/utf-8")

-- ArcadeTest: the app with a fake phone and the real titles
target("ArcadeTest")
    set_kind("binary")
    set_default(false)
    add_rules("mgba")
    add_files("test/arcade_test.cpp", app_files)
    add_includedirs("src", "include")
    add_packages("stb")
    add_cxflags("/utf-8")

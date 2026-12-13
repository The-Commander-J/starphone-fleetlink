-- StarPhone Fleet Link: tactical map, fleet and crew board for StarPhone Pro Max (Starfield), as an SFSE plugin built on CommonLibSF
includes("lib/commonlibsf")

set_project("StarPhoneFleetLink")
set_version("0.1.0")
set_languages("c++23")
set_warnings("allextra")

add_rules("mode.debug", "mode.releasedbg")

add_requires("stb")            -- stb_truetype: text on the canvas page
add_requires("nlohmann_json")  -- saved state

-- the Fleet Link core: contacts, ships, crew, commands, drawing, the app (no game or Windows headers; also used by the test)
local core_files = { "src/core/util.cpp", "src/core/canvas.cpp", "src/core/image.cpp", "src/core/fleet.cpp",
                     "src/core/draw.cpp", "src/core/app.cpp" }

target("StarPhoneFleetLink")
    add_rules("commonlibsf.plugin", {
        name = "StarPhoneFleetLink",
        author = "The-Commander-J",
        description = "Tactical map, fleet and crew board for StarPhone Pro Max"
    })
    add_files("src/plugin.cpp", "src/win/lang.cpp", core_files)
    add_includedirs("src", "include")
    add_packages("stb", "nlohmann_json")
    add_syslinks("user32")
    add_cxflags("/utf-8")
    -- the commit in the log, so a test can tell which build runs (GitHub Actions: FLEETLINK_SHA, the branch's commit)
    on_load(function (target)
        local sha = os.getenv("FLEETLINK_SHA") or ""
        if sha == "" then
            sha = try { function () return os.iorun("git rev-parse --short HEAD") end } or "local"
        end
        sha = sha:gsub("%s+", ""):sub(1, 7)
        target:add("defines", "FLEETLINK_BUILD=\"" .. sha .. "\"")
        -- the version: 0.1.<commits up to this one>, so every build counts up (0.1.40, 0.1.41, ...)
        local base = os.getenv("FLEETLINK_SHA") or ""
        if base == "" then base = "HEAD" end
        local count = try { function () return os.iorun("git rev-list --count " .. base) end } or ""
        count = count:gsub("%s+", "")
        if count ~= "" then
            local version = "0.1." .. count
            target:set("version", version)
            target:add("defines", "FLEETLINK_VERSION=\"" .. version .. "\"")
        end
    end)

-- FleetTest: drives the app through a fake phone and game and writes pictures of every view
--   xmake run FleetTest <scratch folder> [font file]
target("FleetTest")
    set_kind("binary")
    set_default(false)
    add_files("test/fleet_test.cpp", core_files)
    add_includedirs("src")
    add_packages("stb", "nlohmann_json")
    add_cxflags("/utf-8")

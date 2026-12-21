// Tests for the Fleet Link core: the settings file, the ship frame, skills and the app driven through a fake phone
// and game.
//
//   FleetTest <scratch folder> [font file]
//
// Pictures of every view are written to the scratch folder (fleet_*.png). Exit code 0 = all passed.

#include "core/app.h"
#include "core/util.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#if __has_include(<stb_image_write.h>)
#	include <stb_image_write.h>
#else
#	include <stb/stb_image_write.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>

#include <nlohmann/json.hpp>

using namespace Fleet;

namespace
{
	int g_failed = 0, g_checks = 0;

#define CHECK(cond)                                                       \
	do {                                                                  \
		++g_checks;                                                       \
		if (!(cond)) {                                                    \
			++g_failed;                                                   \
			std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		}                                                                 \
	} while (0)

	std::filesystem::path g_scratch;

	struct FakeHost : Host
	{
		std::string                        page, dialogTag, dialogText, lastSound;
		std::map<std::string, std::string> store[2];
		bool                               character = true, german = true, ctrl = false, fc = true;
		SpaceView                          space;
		std::vector<ShipInfo>              ships;
		std::vector<CrewMember>            crew;
		std::vector<std::string>           console;
		std::map<std::string, uint32_t>    timers;
		int                                w = 636, h = 566;  // the test phone (docs/display-masse.md)
		Image                              screen;
		std::string                        dir;
		float                              days = -1.0f;  // GameDaysPassed; below 0: unknown
		std::map<std::string, float>       globals;
		std::vector<uint32_t>              known;

		bool GlobalValue(const std::string& a_id, float& a_v) override
		{
			if (const auto it = globals.find(a_id); it != globals.end()) {
				a_v = it->second;
				return true;
			}
			if (a_id != "GameDaysPassed" || days < 0.0f) return false;
			a_v = days;
			return true;
		}
		void KnownCrew(const std::vector<uint32_t>& a_ids) override { known = a_ids; }
		void SetPage(const std::string& a_json) override { page = a_json; }
		void SetImage(const std::string& a_name, const Image* a_image) override
		{
			if (a_name == "screen" && a_image) screen = *a_image;
		}
		bool StoreGet(int s, const std::string& k, std::string& v) override
		{
			if (s == kCharacter && !character) return false;
			const auto it = store[s].find(k);
			if (it == store[s].end()) return false;
			v = it->second;
			return true;
		}
		bool StoreSet(int s, const std::string& k, const std::string* v) override
		{
			if (s == kCharacter && !character) return false;
			if (v) store[s][k] = *v;
			else store[s].erase(k);
			return true;
		}
		bool Space(const Config&, bool, SpaceView& out) override
		{
			if (!character) return false;
			out = space;
			return true;
		}
		void Ships(std::vector<ShipInfo>& s, std::vector<CrewMember>& c) override { s = ships, c = crew; }
		bool CtrlHeld() override { return ctrl; }
		std::string lastFetch;
		void        Fetch(const std::string& k, const std::string&) override { lastFetch = k; }
		void Console(const std::string& l) override { console.push_back(l); }
		bool FormId(const std::string& a_edid, uint32_t& id) override
		{
			// Fleet Commander's quest and the game's Health
			id = a_edid == "FC_QUST_Manager" ? (fc ? 0x01000806u : 0u) : a_edid == "Health" ? 0x000002D4u : a_edid == "SQ_PlayerShip" ? 0x000174A2u : 0u;
			return id != 0;
		}
		void SetTimer(const std::string& t, uint32_t ms, bool) override { timers[t] = ms; }
		void Dialog(const std::string& tag, const std::string&, const std::string& text, const std::string&, const std::string&) override
		{
			dialogTag = tag;
			dialogText = text;
		}
		void Sound(const std::string& s) override { lastSound = s; }
		bool PreferGerman() override { return german; }
		void Post(Job j) override
		{
			if (auto then = j()) then();
		}
		std::vector<std::string> logs;
		void        Log(const std::string& t) override { logs.push_back(t); std::printf("  log: %s\n", t.c_str()); }
		void        CanvasSize(int& a_w, int& a_h) override { a_w = w, a_h = h; }
		std::string DataDir() override { return dir; }
	};

	int  Key(App& a, int k) { return a.OnEvent({ kKeyEvent, "", k, 0, "" }); }
	void Tick(App& a) { a.OnEvent({ kTimer, "tick", 0, 0, "" }); }
	void Open(App& a, const std::string& target = "") { a.OnEvent({ kOpen, target, 0, 0, "" }); }
	void Dialog(App& a, const std::string& tag, int v) { a.OnEvent({ kDialog, tag, 0, v, "" }); }

	void Save(const FakeHost& h, const std::string& a_name)
	{
		const auto path = Utf8(g_scratch / ("fleet_" + a_name + ".png"));
		stbi_write_png(path.c_str(), h.screen.w, h.screen.h, 4, h.screen.rgba.data(), h.screen.w * 4);
	}

	Contact Ship(uint32_t id, const char* name, Side side, float x, float y, float z, float hull, float shield, uint32_t target = 0, const char* pilot = "")
	{
		Contact c;
		c.id = id, c.name = name, c.kind = Kind::kShip, c.side = side;
		c.x = x, c.y = y, c.z = z, c.hull = hull, c.shield = shield, c.target = target, c.pilot = pilot;
		c.combat = side == Side::kEnemy;
		return c;
	}

	// a made-up screenshot: a ship against a nebula
	void Shot(const std::string& a_path, int a_kind)
	{
		const int                w = 640, h = 360;
		std::vector<uint8_t>     px(std::size_t(w) * h * 4);
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x) {
				uint8_t* p = &px[(std::size_t(y) * w + x) * 4];
				const float n = std::sin(float(x) * 0.013f + float(y) * 0.02f) * 0.5f + 0.5f;
				p[0] = uint8_t(20 + (a_kind ? 70 : 30) * n), p[1] = uint8_t(18 + 25 * n), p[2] = uint8_t(40 + (a_kind ? 40 : 90) * n), p[3] = 255;
				if ((x * 7 + y * 13) % 997 == 0) p[0] = p[1] = p[2] = 230;
				// the hull: a long wedge
				const float cx = 320, cy = 190, dx = (float(x) - cx) / 210.0f, dy = (float(y) - cy) / 34.0f;
				if (std::fabs(dy) < 1.0f - std::fabs(dx) * 0.7f && std::fabs(dx) < 1.0f) {
					const uint8_t g = uint8_t(120 + 60 * (1 - std::fabs(dy)));
					p[0] = g, p[1] = g, p[2] = uint8_t(g + 10);
				}
			}
		stbi_write_png(a_path.c_str(), w, h, 4, px.data(), w * 4);
	}

	Skill Sk(const char* name, int rank) { return Skill{ name, rank, RoleOf(name) }; }

	// a fight in orbit: two escorts, three raiders, a hauler, a station, cargo and the planet
	void Scene(FakeHost& h)
	{
		h.space = {};
		h.space.inSpace = true;
		h.space.combat = true;
		h.space.where = "Orbit Jemison";
		auto& k = h.space.contacts;
		k.push_back(Ship(0x100, "Frontier", Side::kPlayer, 0, 0, 0, 0.8f, 0.6f));
		k.push_back(Ship(0x200, "Mantis Vanguard", Side::kNeutral, -420, -260, 60, 0.9f, 0.7f, 0x301, "Sarah Morgan"));  // the app makes it fleet
		k.push_back(Ship(0x201, "Starhawk", Side::kNeutral, 380, -120, -90, 0.45f, 0.0f, 0, "Jessamine Griffin"));
		k.push_back(Ship(0x301, "Ecliptic Raider", Side::kEnemy, -300, 900, 220, 0.6f, 0.3f, 0x200, "Ecliptic Pilot"));
		k.push_back(Ship(0x302, "Ecliptic Lancer", Side::kEnemy, 520, 1050, -160, 1.0f, 0.8f, 0x201, "Ecliptic Pilot"));
		k.push_back(Ship(0x303, "Ecliptic Marauder", Side::kEnemy, 120, 1300, 400, 0.9f, 0.9f, 0x100, "Ecliptic Pilot"));
		k.push_back(Ship(0x400, "Trade Authority Hauler", Side::kNeutral, -900, 300, -40, 1.0f, 1.0f));
		Contact st = Ship(0x500, "Jemison Mercantile", Side::kNeutral, 1100, -500, 150, 1.0f, 1.0f);
		st.kind = Kind::kStation;
		k.push_back(st);
		Contact cargo;
		cargo.id = 0x600, cargo.name = "Frachtcontainer", cargo.kind = Kind::kCargo, cargo.side = Side::kNeutral;
		cargo.x = 150, cargo.y = 420, cargo.z = -30, cargo.mass = 42.5f, cargo.value = 3150;
		cargo.items = { { "Aldumit", 12 }, { "Medpack", 3 }, { "Ballistische Munition", 120 } };
		k.push_back(cargo);
		Contact planet;
		planet.id = 0x700, planet.name = "Jemison", planet.kind = Kind::kPlanet, planet.side = Side::kNeutral;
		planet.x = -60000, planet.y = -80000, planet.z = -20000;
		k.push_back(planet);

		h.ships.clear();
		ShipInfo home;
		home.id = 0x100, home.name = "Frontier", home.home = true, home.crewMax = 4;
		ShipInfo mantis;
		mantis.id = 0x200, mantis.name = "Mantis Vanguard", mantis.crewMax = 3, mantis.pilot = 0x10;
		ShipInfo hawk;
		hawk.id = 0x201, hawk.name = "Starhawk", hawk.crewMax = 2, hawk.pilot = 0;
		ShipInfo razor;
		razor.id = 0x202, razor.name = "Razorleaf", razor.fleet = false, razor.crewMax = 2, razor.where = "New Atlantis";
		h.ships = { home, mantis, hawk, razor };

		h.crew.clear();
		auto add = [&](uint32_t id, const char* name, uint32_t ship, std::vector<Skill> skills, const char* where = "") {
			CrewMember m;
			m.id = id, m.name = name, m.ship = ship, m.skills = std::move(skills), m.where = where;
			h.crew.push_back(m);
		};
		add(0x10, "Sarah Morgan", 0x200, { Sk("Piloting", 3), Sk("Leadership", 4), Sk("Shield Systems", 1) });
		add(0x11, "Barrett", 0x100, { Sk("Starship Engineering", 2), Sk("Particle Beam Weapon Systems", 3) });
		add(0x12, "Ballistic Weapons Specialist", 0x100, { Sk("Ballistic Weapon Systems", 3) });
		add(0x13, "Jessamine Griffin", 0x201, { Sk("Piloting", 2), Sk("Energy Weapon Systems", 2) });
		add(0x14, "Shield Systems Specialist", 0, { Sk("Shield Systems", 3) });
		add(0x15, "Andromeda Kepler", 0, { Sk("Piloting", 1), Sk("Astrodynamics", 2), Sk("Botany", 3) });
		add(0x16, "Lin", 0, { Sk("Outpost Engineering", 4), Sk("Geology", 2) }, "Outpost Ninhursag");		h.crew.back().outpost = true;
	}

	void Select(App& a, uint32_t id)
	{
		for (int i = 0; i < 20 && a.MapSelection() != id; ++i) Key(a, kRight);
		for (int i = 0; i < 20 && a.MapSelection() != id; ++i) Key(a, kDown);
	}

	void TestCore()
	{
		// the settings round trip
		Settings s;
		s.language = 2, s.illegal = true, s.allLabels = true, s.cargo = false;
		Settings t;
		t.Load(s.Save());
		CHECK(t.language == 2 && t.illegal && t.allLabels && !t.cargo && t.shieldWarn);

		// skills: roles
		bool ship = false;
		CHECK(RoleOf("Piloting", &ship) == Role::kPilot && ship);
		CHECK(RoleOf("Ballistic Weapon Systems") == Role::kWeapons);
		CHECK(RoleOf("Schildsysteme") == Role::kShields);
		CHECK(RoleOf("Aneutronic Fusion") == Role::kTech);
		CHECK(RoleOf("Leadership", &ship) == Role::kOther && ship);
		CHECK(RoleOf("Botany", &ship) == Role::kOther && !ship);

		// the ship frame: heading 0 looks along +y
		float x, y, z;
		ToShipFrame(0, 100, 0, 0, 0, 0, x, y, z);
		CHECK(std::fabs(x) < 0.01f && std::fabs(y - 100) < 0.01f && std::fabs(z) < 0.01f);
		ToShipFrame(0, 0, 50, 0, 0, 0, x, y, z);
		CHECK(std::fabs(z - 50) < 0.01f);
		// turned 90 degrees (heading): what was east is now ahead or behind, never to the side
		ToShipFrame(100, 0, 0, 0, 0, 1.5707963f, x, y, z);
		CHECK(std::fabs(x) < 0.5f && std::fabs(std::fabs(y) - 100) < 0.5f);

		// the ini
		Config c = Config::Defaults();
		for (int k = 0; k < int(Cmd::kCount); ++k) CHECK(c.Has(Cmd(k)) == (Cmd(k) != Cmd::kCalm));  // calm: empty by default
		Config::Args a;
		a.id = 0x200, a.target = 0x301;
		const auto lines = c.Lines(Cmd::kAttack, a);
		CHECK(lines.size() == 3 && lines[0] == "00000200.cf \"SpaceshipReference.SetAlert\" 1" && lines[1] == "00000200.cf \"SpaceshipReference.StartCombat\" 00000301 1" &&
			  lines[2] == "00000301.cf \"SpaceshipReference.StartCombat\" 00000200 1");
		// Fleet Commander: the distance as its step, the directive for the whole fleet, crew through its quest
		CHECK(DistanceStep(1000) == 5 && DistanceStep(2500) == 10 && DistanceStep(100) == 0 && DistanceStep(500) == 2);
		a.step = 5;
		CHECK(c.Lines(Cmd::kDistance, a) == std::vector<std::string>{ "fl:setav 00000200 FC_AVIF_FollowDistance 5" });
		a.value = 1;
		CHECK(c.Lines(Cmd::kDirective, a).size() == 2 && c.Lines(Cmd::kDirective, a)[0] == "fl:global FC_GLOB_FleeCombat 1");
		a.ship = 0x0E9626;
		CHECK(c.Lines(Cmd::kAssign, a) == std::vector<std::string>{ "cqf {form:FC_QUST_Manager} \"FC_Script_FleetManager.AssignCrewToShip\" 00000200 000E9626" });
		{
			const auto un = c.Lines(Cmd::kUnassign, a);
			CHECK(un.size() == 1);
			const auto r = Config::Resolve(un[0], [](const std::string& e, uint32_t& id) { id = e == "FC_QUST_Manager" ? 0x01000806u : 0u; return id != 0; },
				[](const std::string&, float&) { return false; });
			CHECK(r == "cqf 01000806 \"FC_Script_FleetManager.DismissCrewFromShip\" 00000200 000E9626 1");
		}
		Config p = Config::Defaults();
		p.Parse("[general]\nversion=1\n[commands]\njump = {id}.fc_jump | cgf \"FC.Jump\" {id}\ndistance = set fc_dist to {value}\n");
		a.value = 1500;
		CHECK(p.Lines(Cmd::kJump, a).size() == 2);
		CHECK(p.Lines(Cmd::kDistance, a).size() == 1 && p.Lines(Cmd::kDistance, a)[0] == "set fc_dist to 1500");
		CHECK(c.IsStationName("Deimos Staryard Station") && !c.IsStationName("Razorleaf"));
	}

	void TestApp(int a_w, int a_h, const std::string& a_tag, bool a_all)
	{
		FakeHost h;
		h.w = a_w, h.h = a_h;
		h.dir = Utf8(g_scratch);
		Scene(h);
		App app(h);
		app.Start();
		Open(app);
		CHECK(app.CurrentView() == App::View::kHome);
		CHECK(h.page.find("mem:screen") != std::string::npos);
		CHECK(h.timers["tick"] == 1000);
		// the escorts were seen as fleet ships
		int fleet = 0;
		for (const auto& c : app.Space().contacts) fleet += c.side == Side::kFleet;
		CHECK(fleet == 2);
		Save(h, a_tag + "home");
		if (!a_all) return;

		// the map
		Key(app, kEnter);
		CHECK(app.CurrentView() == App::View::kRadar);
		CHECK(app.MapSelection() == 0x100);
		Save(h, a_tag + "map");

		// a raider: the attack order for the whole fleet
		Select(app, 0x303);
		CHECK(app.MapSelection() == 0x303);
		Save(h, a_tag + "map_enemy");
		Key(app, kEnter);
		CHECK(app.MenuOpen());
		Save(h, a_tag + "map_attack");
		h.console.clear();
		Key(app, kEnter);  // whole fleet
		CHECK(!app.MenuOpen());
		CHECK(h.console.size() == 6);  // two escorts, three lines each
		CHECK(!h.console.empty() && h.console[1].find("StartCombat\" 00000303") != std::string::npos);

		// one ship
		Key(app, kEnter);
		Key(app, kDown);
		h.console.clear();
		Key(app, kEnter);
		CHECK(h.console.size() == 3);

		// a neutral hauler: safety protocols on, the orders are greyed
		Select(app, 0x400);
		Key(app, kEnter);
		CHECK(app.MenuOpen());
		h.console.clear();
		Key(app, kEnter);
		CHECK(h.console.empty());
		Save(h, a_tag + "map_neutral_safe");
		Key(app, kBack);

		// cargo: its contents
		Select(app, 0x600);
		Save(h, a_tag + "map_cargo");

		// an escort: its orders (the distance goes to Fleet Commander as its step)
		Select(app, 0x201);
		CHECK(app.MapSelection() == 0x201);
		Key(app, kEnter);
		Save(h, a_tag + "map_escort");
		h.console.clear();
		Key(app, kRight);
		Key(app, kLeft);
		CHECK(h.console.size() == 2 && h.console[0] == "fl:setav 00000201 FC_AVIF_FollowDistance 5" && h.console[1] == "fl:setav 00000201 FC_AVIF_FollowDistance 4");
		Key(app, kBack);
		CHECK(app.CurrentView() == App::View::kRadar);
		h.ctrl = true;
		Tick(app);
		Save(h, a_tag + "map_names");
		h.ctrl = false;

		// options: the safety protocols off
		Key(app, kBack);
		CHECK(app.CurrentView() == App::View::kHome);
		Key(app, kDown);
		if (a_w > a_h) Key(app, kDown);  // landscape: past the crew board under the map
		Key(app, kEnter);
		CHECK(app.CurrentView() == App::View::kOptions);
		Key(app, kDown);
		Key(app, kEnter);
		CHECK(app.CurrentSettings().illegal);
		Save(h, a_tag + "options");
		CHECK(h.store[kGlobal]["settings"].find("\"illegal\":true") != std::string::npos);
		Key(app, kBack);
		CHECK(app.CurrentView() == App::View::kHome);
		Key(app, kUp);
		if (a_w > a_h) Key(app, kUp);  // landscape: from the crew board up to the map

		// now the hauler can be attacked: a red menu (the game names no targets for the escorts here, as in space)
		for (auto& k : h.space.contacts)
			if (k.id == 0x200 || k.id == 0x201) k.target = 0;
		Key(app, kEnter);
		Select(app, 0x400);
		Key(app, kEnter);
		Save(h, a_tag + "map_neutral_illegal");
		h.console.clear();
		Key(app, kEnter);
		CHECK(h.console.size() == 7);  // the alarm on the hauler alone (Fleet Link's own line), then three lines per escort
		CHECK(!h.console.empty() && h.console[0] == "fl:alarm 00000400");
		// the phone put away while the order runs: the fight is still read and logged every 3 s
		app.OnEvent({ kClose, "", 0, 0, "" });
		CHECK(h.timers.count("watch") && h.timers["watch"] == 3000);
		h.logs.clear();
		app.OnEvent({ kTimer, "watch", 0, 0, "" });
		CHECK(std::any_of(h.logs.begin(), h.logs.end(), [](const std::string& l) { return l.rfind("watch (phone closed): ", 0) == 0; }));
		Open(app);
		Key(app, kEnter);  // back to the map
		Select(app, 0x400);
		// the game does not say: the hauler is an enemy now, and the escorts' arrows point at it
		for (const auto& c : app.Space().contacts) {
			if (c.id == 0x400) CHECK(c.side == Side::kEnemy);
			if (c.side == Side::kFleet) CHECK(c.target == 0x400);
		}
		Save(h, a_tag + "map_neutral_attacked");
		// the escorts fight the hauler, then the game drops the fight while the hauler is still hostile: the order again
		auto aim = [&](uint32_t a_t) {
			for (auto& k : h.space.contacts)
				if (k.id == 0x200 || k.id == 0x201) k.target = a_t;
			for (int i = 0; i < 3; ++i) Tick(app);
		};
		aim(0x400);
		h.logs.clear();
		h.console.clear();
		aim(0);
		CHECK(std::any_of(h.logs.begin(), h.logs.end(), [](const std::string& l) { return l.find("broke off the fight with 00000400; order again (1)") != std::string::npos; }));
		CHECK(std::any_of(h.console.begin(), h.console.end(), [](const std::string& l) { return l.find("StartCombat\" 00000400") != std::string::npos; }));
		CHECK(std::find(h.console.begin(), h.console.end(), "fl:alarm 00000400") == h.console.end());  // no new alarm
		aim(0);
		// the whole fleet on the raider instead: no order is left on the hauler, so its mark is taken back
		Select(app, 0x303);
		h.console.clear();
		Key(app, kEnter);
		Key(app, kEnter);
		CHECK(std::find(h.console.begin(), h.console.end(), "fl:alarm 00000400") == h.console.end());  // no calm line set
		// the hauler fights back, then the game calms it (bounty paid): neutral again, and a new order alarms again
		for (auto& c : h.space.contacts)
			if (c.id == 0x400) c.combat = true;
		Tick(app);
		for (auto& c : h.space.contacts)
			if (c.id == 0x400) c.combat = false;
		Tick(app);
		for (const auto& c : app.Space().contacts)
			if (c.id == 0x400) CHECK(c.side == Side::kNeutral);
		Select(app, 0x400);
		h.console.clear();
		Key(app, kEnter);
		Key(app, kEnter);
		CHECK(!h.console.empty() && h.console[0] == "fl:alarm 00000400");
		// the game names who fights whom: a neutral that attacks an escort turns red
		// security in a fight without a ship named (the game names ships only): it aims at the player, red too
		Contact guard = Ship(0x411, "UC Sentinel", Side::kNeutral, -200, 500, 0, 1.0f, 1.0f, 0x100);
		guard.targetGuessed = true;
		h.space.contacts.push_back(guard);
		Contact rambler = Ship(0x410, "Freestar Rambler", Side::kNeutral, 200, 300, 0, 1.0f, 1.0f, 0x201);
		h.space.contacts.push_back(rambler);
		Tick(app);
		for (const auto& c : app.Space().contacts)
			if (c.id == 0x410 || c.id == 0x411) CHECK(c.side == Side::kEnemy);
		// a swarm on one escort: the panel lists as many as fit, the nearest first, the rest as "+N Angreifer"
		for (uint32_t i = 0; i < 9; ++i) {
			const std::string n = "Swarm Fighter " + std::to_string(i + 1);
			static std::vector<std::string> names;
			names.push_back(n);
			h.space.contacts.push_back(Ship(0x600 + i, names.back().c_str(), Side::kEnemy, -600.f + 90.f * float(i), 700.f - 60.f * float(i), 0, 1.0f, 1.0f, 0x200));
		}
		Tick(app);
		Select(app, 0x200);
		CHECK(app.MapSelection() == 0x200);
		Save(h, a_tag + "map_swarm");
		for (uint32_t i = 0; i < 9; ++i)
			std::erase_if(h.space.contacts, [i](const Contact& c) { return c.id == 0x600 + i; });
		Tick(app);
		Key(app, kBack);

		// the fleet
		Key(app, kRight);
		Key(app, kEnter);
		CHECK(app.CurrentView() == App::View::kFleet);
		Save(h, a_tag + "fleet");
		Key(app, kDown);
		Key(app, kEnter);
		Save(h, a_tag + "fleet_orders");
		// no GRV jump here (the map has it); the ship's picture comes first: Enter opens the album of the phone's photos
		h.dialogTag.clear();
		Key(app, kEnter);
		CHECK(h.dialogTag.empty());
		CHECK(h.lastFetch == "photos");
		const std::string shots = Utf8(g_scratch / "shots");
		std::filesystem::create_directories(shots);
		const std::string shot1 = shots + "/Photo_0001.png", shot2 = shots + "/Photo_0002.png";
		Shot(shot1, 0), Shot(shot2, 1);
		app.OnEvent({ kFetch, "photos", 0, 1, nlohmann::json{ { "photos", { { { "path", shot2 }, { "taken", "today" } }, { { "path", shot1 } } } } }.dump() });
		Save(h, a_tag + "fleet_album");
		Key(app, kRight);  // past "no picture" (first) to the newest photo
		Key(app, kRight);
		Key(app, kEnter);  // large
		Save(h, a_tag + "fleet_large");
		Key(app, kEnter);  // take it
		CHECK(h.store[kCharacter]["fleet"].find("Photo_0001.png") != std::string::npos);
		Key(app, kLeft);  // from the picture back to the list
		Save(h, a_tag + "fleet_picture");
		Key(app, kBack);

		// the crew board
		Key(app, kLeft);
		Key(app, kDown);  // landscape: the crew board under the map
		Key(app, kEnter);
		CHECK(app.CurrentView() == App::View::kBoard);
		Save(h, a_tag + "board");
		Key(app, kEnter);  // the first free crew member
		CHECK(app.MenuOpen());
		Save(h, a_tag + "board_menu");
		for (int i = 0; i < 10; ++i) Key(app, kDown);
		// a free crew member: skills, inventory, every ship, fire
		Key(app, kBack);
		Key(app, kEnter);
		Key(app, kDown);
		h.console.clear();
		Key(app, kEnter);  // the crew member's inventory
		CHECK(h.console.size() == 1 && h.console[0] == "00000014.openactorcontainer 1");
		Key(app, kEnter);
		Key(app, kEnter);  // skills: the first line
		Save(h, a_tag + "board_skills");
		Key(app, kBack);
		Key(app, kRight);
		Key(app, kRight);
		Key(app, kRight);
		Save(h, a_tag + "board_ships");
		// the columns slide softly when the view moves on
		if (h.timers.count("slide") && h.timers["slide"] == 30) {
			app.OnEvent({ kTimer, "slide", 0, 0, "" });
			Save(h, a_tag + "board_slide");
			for (int i = 0; i < 40 && h.timers["slide"]; ++i) app.OnEvent({ kTimer, "slide", 0, 0, "" });
			CHECK(h.timers["slide"] == 0);
		} else std::printf("  (%s: the board did not scroll)\n", a_tag.c_str());
		Key(app, kEnter);  // Starhawk: "pilot missing"
		Save(h, a_tag + "board_pilot");
		Key(app, kBack);
		Key(app, kBack);

		// planet side: the map tile is greyed and closed
		h.space.inSpace = false;
		h.space.contacts.clear();
		h.space.where = "Jemison";
		h.space.combat = false;
		Tick(app);
		Key(app, kLeft);
		Key(app, kLeft);
		Key(app, kUp);  // landscape: from the crew board up to the map
		Key(app, kEnter);
		CHECK(app.CurrentView() == App::View::kHome);
		Save(h, a_tag + "home_planet");

		// English
		h.german = false;
		app.OnEvent({ kLanguage, "", 0, 0, "" });
		Save(h, a_tag + "home_planet_en");
	}

	// with Fleet Commander's lines in the ini: the GRV jump asks first, then runs
	void TestConfigured()
	{
		FakeHost h;
		const auto dir = g_scratch / "configured";
		std::filesystem::create_directories(dir);
		WriteFile(dir / kIniName, "[general]\nversion=" + std::to_string(kConfigVersion) + "\n[commands]\njump = {id}.fcjump\ndistance = {id}.fcdistance {value}\ndirective = fcdir {value}\n");
		h.dir = Utf8(dir);
		Scene(h);
		App app(h);
		app.Start();
		Open(app);
		Key(app, kEnter);
		Select(app, 0x200);
		Key(app, kEnter);  // the fields
		Key(app, kRight);  // 750 -> 1000 m
		CHECK(!h.console.empty() && h.console.back() == "00000200.fcdistance 1000");
		// the directive: Fleet Commander has one for the whole fleet
		Key(app, kDown);
		Key(app, kRight);
		CHECK(!h.console.empty() && h.console.back() == "fcdir 0");
		CHECK(app.DirectiveOf(0x200) == Directive::kShieldsDown && app.DirectiveOf(0x201) == Directive::kShieldsDown);
		Key(app, kDown);
		Key(app, kDown);
		Key(app, kEnter);
		CHECK(h.dialogTag == "jump");
		h.console.clear();
		Dialog(app, "jump", 0);
		CHECK(h.console.size() == 1 && h.console[0] == "00000200.fcjump");
		// the distance is kept for the character
		CHECK(h.store[kCharacter]["fleet"].find("1000") != std::string::npos);
	}


	// a ship out of the active fleet and back in: Fleet Link keeps its regular crew and puts it back aboard
	void TestFleetMembers()
	{
		FakeHost h;
		const auto dir = g_scratch / "members";
		std::filesystem::create_directories(dir);
		h.dir = Utf8(dir);
		Scene(h);
		App app(h);
		app.Start();
		Open(app);
		Key(app, kRight);
		Key(app, kEnter);
		CHECK(app.CurrentView() == App::View::kFleet);
		Key(app, kDown);   // Mantis Vanguard, flown by Sarah Morgan
		Key(app, kEnter);  // the picture
		Key(app, kDown);
		Key(app, kDown);
		Key(app, kDown);   // remove from the fleet
		Save(h, "fleet_remove_field");
		Key(app, kEnter);
		CHECK(h.dialogTag == "fleet_remove");
		h.console.clear();
		Dialog(app, "fleet_remove", 0);
		CHECK(h.console.size() == 1 && h.console[0] == "cqf 01000806 \"FC_Script_FleetManager.RemoveShipFromActiveFleet\" 00000200");
		// Fleet Commander takes Sarah off for a moment: the lists still show her aboard, the ship keeps its pilot
		for (auto& m : h.crew)
			if (m.id == 0x10) m.ship = 0;
		app.OnEvent({ kTimer, "tick", 0, 0, "" });
		for (int i = 0; i < 5; ++i) app.OnEvent({ kTimer, "tick", 0, 0, "" });
		for (const auto& m : app.Crew())
			if (m.id == 0x10) CHECK(m.ship == 0x200);
		for (const auto& sh : app.Ships())
			if (sh.id == 0x200) CHECK(sh.pilot == 0x10);
		CHECK(h.store[kCharacter]["fleet"].find("regulars") != std::string::npos);
		// the crew stays with the ship: back aboard once Fleet Commander has taken it off
		CHECK(h.timers.count("restore") && h.timers["restore"] == 2500);
		h.console.clear();
		app.OnEvent({ kTimer, "restore", 0, 0, "" });
		// out of the fleet: the game's own assignment to the parked ship, and off to where she comes from
		CHECK(h.console.size() == 2 && h.console[0] == "00000200.cf \"SpaceshipReference.AssignCrew\" 00000010" &&
			  h.console[1] == "cqf 000174A2 \"SQ_PlayerShipScript.MoveCrewToHome\" 00000010");
		for (auto& m : h.crew)
			if (m.id == 0x10) m.ship = 0x200;  // the game follows
		Tick(app);
		h.timers.erase("restore");
		const ShipInfo* mantis = nullptr;
		for (const auto& s : app.Ships())
			if (s.id == 0x200) mantis = &s;
		CHECK(mantis && !mantis->fleet);
		// still ready to fly (its pilot aboard): it keeps its place, and the selection stays on it
		Save(h, "fleet_out");
		Key(app, kEnter);
		Key(app, kDown);  // add to the fleet
		Key(app, kEnter);
		CHECK(h.dialogTag == "fleet_add");
		h.console.clear();
		Dialog(app, "fleet_add", 0);
		CHECK(h.console.size() == 1 && h.console[0] == "cqf 01000806 \"FC_Script_FleetManager.AddShipToActiveFleet\" 00000200");
		CHECK(h.timers.count("restore") && h.timers["restore"] == 2500);
		h.console.clear();
		app.OnEvent({ kTimer, "restore", 0, 0, "" });
		CHECK(!h.console.empty() && h.console.back() == "cqf 01000806 \"FC_Script_FleetManager.AssignPilot\" 00000010 00000200");
		CHECK(!h.timers.count("fleetcheck"));  // no count to check without Fleet Commander's globals
		// the pilot Fleet Link set is kept (Fleet Commander's own link cannot be read)
		{
			const auto st = nlohmann::json::parse(h.store[kCharacter]["fleet"], nullptr, false);
			CHECK(st.is_object() && st["pilot"].contains("00000200") && st["pilot"]["00000200"] == 0x10);
		}

		// Fleet Commander refuses (limit 0): the ship shows as out again, with the reason
		h.globals["FC_GLOB_NumShipsActiveFleet"] = 2;
		Key(app, kEnter);
		Key(app, kDown);
		Key(app, kDown);
		Key(app, kDown);  // remove
		Key(app, kEnter);
		Dialog(app, "fleet_remove", 0);
		h.globals["FC_GLOB_NumShipsActiveFleet"] = 1;
		app.OnEvent({ kTimer, "fleetcheck", 0, 0, "" });
		h.globals["FC_GLOB_MaxShipsActiveFleet"] = 0;
		h.globals["FC_GLOB_NumShipsActiveFleet"] = 0;
		h.dialogTag.clear();
		Key(app, kEnter);
		Key(app, kDown);  // add
		Key(app, kEnter);
		CHECK(h.dialogTag == "fleet_add");
		Dialog(app, "fleet_add", 0);
		CHECK(h.timers.count("fleetcheck") && h.timers["fleetcheck"] == 2000);
		// Fleet Commander's script may take a while: about 30 s before it counts as refused
		app.OnEvent({ kTimer, "fleetcheck", 0, 0, "" });
		CHECK(h.dialogTag != "info");
		for (int i = 0; i < 20 && h.dialogTag != "info"; ++i) app.OnEvent({ kTimer, "fleetcheck", 0, 0, "" });
		CHECK(h.dialogTag == "info" && h.dialogText.find("Raumschiffkommando") != std::string::npos);
		// crew seen once stays known, so a dismissed one (on no list) is still asked for
		h.crew.erase(h.crew.begin());
		app.OnEvent({ kTimer, "tick", 0, 0, "" });
		for (int i = 0; i < 5; ++i) app.OnEvent({ kTimer, "tick", 0, 0, "" });
		CHECK(h.known.size() >= 2);
		// what the game says counts again (here: the scene's own fleet flag)
		const auto stored = nlohmann::json::parse(h.store[kCharacter]["fleet"], nullptr, false);
		// the refused add took Fleet Link's own entry away: what the game says counts again
		CHECK(stored.is_object() && !stored["member"].contains("00000200"));
	}

	// Fleet Commander takes a ship late (after a start: about 20 s, 0.1.64): still in the fleet, and the regulars go
	// back only then
	void TestLateFleetAdd()
	{
		FakeHost h;
		const auto dir = g_scratch / "lateadd";
		std::filesystem::create_directories(dir);
		h.dir = Utf8(dir);
		Scene(h);
		App app(h);
		app.Start();
		Open(app);
		Key(app, kRight);
		Key(app, kEnter);
		Key(app, kDown);   // Mantis Vanguard
		Key(app, kEnter);
		Key(app, kDown);
		Key(app, kDown);
		Key(app, kDown);   // remove
		Key(app, kEnter);
		h.globals["FC_GLOB_NumShipsActiveFleet"] = 2;
		Dialog(app, "fleet_remove", 0);
		h.globals["FC_GLOB_NumShipsActiveFleet"] = 1;
		app.OnEvent({ kTimer, "fleetcheck", 0, 0, "" });
		app.OnEvent({ kTimer, "restore", 0, 0, "" });
		Key(app, kEnter);
		Key(app, kDown);   // add
		Key(app, kEnter);
		h.timers.erase("restore");
		Dialog(app, "fleet_add", 0);
		CHECK(!h.timers.count("restore"));  // not before Fleet Commander has it
		for (int i = 0; i < 8; ++i) app.OnEvent({ kTimer, "fleetcheck", 0, 0, "" });
		CHECK(h.timers["fleetcheck"] == 2000 && !h.timers.count("restore"));
		h.globals["FC_GLOB_NumShipsActiveFleet"] = 2;
		h.dialogTag.clear();
		app.OnEvent({ kTimer, "fleetcheck", 0, 0, "" });
		CHECK(h.dialogTag.empty());
		CHECK(h.timers.count("restore") && h.timers["restore"] == 2500);
		h.console.clear();
		app.OnEvent({ kTimer, "restore", 0, 0, "" });
		CHECK(!h.console.empty() && h.console.back() == "cqf 01000806 \"FC_Script_FleetManager.AssignPilot\" 00000010 00000200");
		const auto stored = nlohmann::json::parse(h.store[kCharacter]["fleet"], nullptr, false);
		CHECK(stored.is_object() && stored["member"].contains("00000200"));
	}

	// a summoned escort that stays away: the busy list gives up after about 12 s and says where it is (0.1.66: no
	// more tricks; a ship taken into the fleet in space comes)
	void TestSummonGivesUp()
	{
		FakeHost h;
		const auto dir = g_scratch / "summon";
		std::filesystem::create_directories(dir);
		h.dir = Utf8(dir);
		Scene(h);
		std::erase_if(h.space.contacts, [](const Contact& c) { return c.id == 0x200; });  // not around
		App app(h);
		app.Start();
		Open(app);
		Key(app, kRight);
		Key(app, kEnter);
		Key(app, kDown);   // Mantis Vanguard
		Key(app, kEnter);
		Key(app, kDown);
		Key(app, kDown);
		Key(app, kDown);   // remove
		Key(app, kEnter);
		Dialog(app, "fleet_remove", 0);
		app.OnEvent({ kTimer, "restore", 0, 0, "" });
		Key(app, kEnter);
		Key(app, kDown);   // add
		Key(app, kEnter);
		Dialog(app, "fleet_add", 0);
		app.OnEvent({ kTimer, "restore", 0, 0, "" });
		CHECK(h.timers.count("summon") && h.timers["summon"] == 3000);
		h.console.clear();
		app.OnEvent({ kTimer, "summon", 0, 0, "" });
		CHECK(!h.console.empty() && h.console[0] == "fl:arrive 00000200");
		h.console.clear();
		h.dialogTag.clear();
		for (int i = 0; i < 1000 && h.timers["busy"]; ++i) app.OnEvent({ kTimer, "busy", 0, 0, "" });
		CHECK(!h.timers["busy"] && h.dialogTag.empty());
		for (const auto& c : h.console) CHECK(c.find("RemoveShipFromActiveFleet") == std::string::npos);
	}

	// an escort taken into the fleet on the ground waits: Fleet Commander gets it only in space, where a ship it takes
	// comes at once (0.1.62/0.1.63: taken on the ground, nothing brought it)
	void TestLaunchFromGround()
	{
		FakeHost h;
		const auto dir = g_scratch / "launch";
		std::filesystem::create_directories(dir);
		h.dir = Utf8(dir);
		Scene(h);
		std::erase_if(h.space.contacts, [](const Contact& c) { return c.id == 0x200; });  // not around
		h.space.inSpace = false;  // landed
		App app(h);
		app.Start();
		Open(app);
		Key(app, kRight);
		Key(app, kEnter);
		Key(app, kDown);   // Mantis Vanguard
		Key(app, kEnter);
		Key(app, kDown);
		Key(app, kDown);
		Key(app, kDown);   // remove
		Key(app, kEnter);
		Dialog(app, "fleet_remove", 0);
		app.OnEvent({ kTimer, "restore", 0, 0, "" });
		Key(app, kEnter);
		Key(app, kDown);   // add
		Key(app, kEnter);
		h.console.clear();
		Dialog(app, "fleet_add", 0);
		CHECK(h.console.empty());  // nothing to Fleet Commander on the ground
		CHECK(h.timers.count("await_space") && h.timers["await_space"] == 3000);
		Save(h, "fleet_waiting");
		app.OnEvent({ kTimer, "summon", 0, 0, "" });  // nothing to bring yet
		CHECK(h.console.empty());
		h.timers.erase("launch");
		app.OnEvent({ kTimer, "await_space", 0, 0, "" });  // still landed
		CHECK(h.timers["await_space"] == 3000 && !h.timers.count("launch"));
		h.space.inSpace = true;  // take-off
		app.OnEvent({ kTimer, "await_space", 0, 0, "" });
		CHECK(h.timers["await_space"] == 0);
		CHECK(h.timers.count("launch") && h.timers["launch"] == 3000);
		for (int i = 0; i < 40 && h.timers["busy"]; ++i) app.OnEvent({ kTimer, "busy", 0, 0, "" });
		app.OnEvent({ kTimer, "launch", 0, 0, "" });
		CHECK(!h.console.empty() && h.console[0] == "cqf 01000806 \"FC_Script_FleetManager.AddShipToActiveFleet\" 00000200");
		// the regulars go aboard, the pilot brings it
		h.console.clear();
		app.OnEvent({ kTimer, "restore", 0, 0, "" });
		CHECK(!h.console.empty() && h.console.back() == "cqf 01000806 \"FC_Script_FleetManager.AssignPilot\" 00000010 00000200");
		CHECK(h.timers.count("summon") && h.timers["summon"] == 3000);
		h.console.clear();
		app.OnEvent({ kTimer, "summon", 0, 0, "" });
		CHECK(!h.console.empty() && h.console[0] == "fl:arrive 00000200");
	}

	// taken off the waiting list on the ground: Fleet Commander never hears of it
	void TestQueueRemove()
	{
		FakeHost h;
		const auto dir = g_scratch / "queueremove";
		std::filesystem::create_directories(dir);
		h.dir = Utf8(dir);
		Scene(h);
		h.space.inSpace = false;
		App app(h);
		app.Start();
		Open(app);
		Key(app, kRight);
		Key(app, kEnter);
		Key(app, kDown);
		Key(app, kEnter);
		Key(app, kDown);
		Key(app, kDown);
		Key(app, kDown);   // remove
		Key(app, kEnter);
		Dialog(app, "fleet_remove", 0);
		app.OnEvent({ kTimer, "restore", 0, 0, "" });
		Key(app, kEnter);
		Key(app, kDown);   // add: waits
		Key(app, kEnter);
		Dialog(app, "fleet_add", 0);
		Key(app, kEnter);
		Key(app, kDown);   // a waiting ship: picture, remove
		Key(app, kEnter);
		CHECK(h.dialogTag == "fleet_remove");
		h.console.clear();
		Dialog(app, "fleet_remove", 0);
		CHECK(h.console.empty());
		h.space.inSpace = true;
		app.OnEvent({ kTimer, "await_space", 0, 0, "" });
		for (int i = 0; i < 40 && h.timers["busy"]; ++i) app.OnEvent({ kTimer, "busy", 0, 0, "" });
		app.OnEvent({ kTimer, "launch", 0, 0, "" });
		for (const auto& c : h.console) CHECK(c.find("AddShipToActiveFleet") == std::string::npos);
	}

	// changes follow the save: one made later in the game than the loaded save is dropped; the first add keeps the crew
	void TestSaveBinding()
	{
		FakeHost h;
		const auto dir = g_scratch / "savebinding";
		std::filesystem::create_directories(dir);
		h.dir = Utf8(dir);
		Scene(h);
		h.days = 10.0f;
		App app(h);
		app.Start();
		Open(app);
		Key(app, kRight);
		Key(app, kEnter);
		Key(app, kDown);  // Mantis Vanguard
		Key(app, kEnter);
		Key(app, kDown);
		Key(app, kDown);
		Key(app, kDown);  // remove from the fleet
		Key(app, kEnter);
		Dialog(app, "fleet_remove", 0);
		CHECK(h.store[kCharacter]["fleet"].find("\"t\":10") != std::string::npos);
		auto inFleet = [&](uint32_t a_id) {
			for (const auto& s : app.Ships())
				if (s.id == a_id) return s.fleet;
			return false;
		};
		CHECK(!inFleet(0x200));
		// an older save: the removal had not happened there
		h.days = 5.0f;
		app.OnGameLoad();
		Open(app);
		CHECK(inFleet(0x200));
		CHECK(h.store[kCharacter]["fleet"].find("00000200") == std::string::npos || h.store[kCharacter]["fleet"].find("\"t\":10") == std::string::npos);
		// a newer one keeps it
		FakeHost h2;
		h2.dir = h.dir;
		Scene(h2);
		h2.days = 12.0f;
		App app2(h2);
		app2.Start();
		Open(app2);
		h2.store[kCharacter]["fleet"] = R"({"member":{"00000200":{"v":0,"t":10}}})";
		app2.OnGameLoad();
		Open(app2);
		bool out = false;
		for (const auto& s : app2.Ships())
			if (s.id == 0x200) out = !s.fleet;
		CHECK(out);
	}

	// a command on its way: a spinner on the card until the game shows the change
	void TestBusy()
	{
		FakeHost h;
		h.dir = Utf8(g_scratch);
		Scene(h);
		h.space.landed = true;  // crew moves to the home ship only on the ground or docked at a station
		App app(h);
		app.Start();
		Open(app);
		Key(app, kDown);
		Key(app, kEnter);
		CHECK(app.CurrentView() == App::View::kBoard);
		Key(app, kEnter);  // the first free crew member
		Key(app, kDown);
		Key(app, kDown);   // station on the first ship
		h.console.clear();
		Key(app, kEnter);
		// the home ship: the game's own assignment, no Fleet Commander
		CHECK(h.console.size() == 1 && h.console[0].find("SpaceshipReference.AssignCrew") != std::string::npos);
		CHECK(h.timers.count("busy") && h.timers["busy"] == 120);
		app.OnEvent({ kTimer, "busy", 0, 0, "" });
		Save(h, "board_busy");
		// the game moves them: the spinner stops
		for (auto& m : h.crew)
			if (m.id == 0x14) m.ship = h.ships[0].id;
		for (int i = 0; i < 16 && h.timers["busy"]; ++i) app.OnEvent({ kTimer, "busy", 0, 0, "" });
		CHECK(h.timers["busy"] == 0);
	}

	// stationed with Piloting on a ship without a pilot: the pilot; an escort flying with the player keeps its crew
	void TestPilotAndDeployed()
	{
		FakeHost h;
		h.dir = Utf8(g_scratch);
		Scene(h);
		App app(h);
		app.Start();
		Open(app);
		Key(app, kDown);
		Key(app, kEnter);
		CHECK(app.CurrentView() == App::View::kBoard);
		Key(app, kDown);
		Key(app, kEnter);  // the second free crew member: Andromeda Kepler (Piloting)
		CHECK(app.MenuOpen());
		const auto items = app.MenuItems();
		int razor = -1;
		bool hawkLocked = false;
		for (int i = 0; i < int(items.size()); ++i) {
			if (items[std::size_t(i)].first.find("Razorleaf") != std::string::npos) razor = i;
			if (items[std::size_t(i)].first.find("Starhawk") != std::string::npos) hawkLocked = !items[std::size_t(i)].second;
		}
		CHECK(hawkLocked);  // around the player: deployed
		CHECK(razor > 0);
		for (int i = 0; i < 20 && app.MenuSelection() != razor; ++i) Key(app, kDown);
		CHECK(app.MenuSelection() == razor);
		h.console.clear();
		Key(app, kEnter);
		// Fleet Commander's seat, then the game's own assignment and off to where she comes from (a parked ship)
		CHECK(h.console.size() == 3 && h.console[0].find("AssignPilot\" 00000015 00000202") != std::string::npos &&
			  h.console[1] == "00000202.cf \"SpaceshipReference.AssignCrew\" 00000015" && h.console[2].find("MoveCrewToHome") != std::string::npos);
		Save(h, "board_pilot");
	}

	// the crew transfer lock: in space no crew moves to or from the home ship or the active fleet; docked with an
	// escort, only between the two; ships out of the fleet always
	void TestTransferLock()
	{
		FakeHost h;
		h.dir = Utf8(g_scratch);
		Scene(h);
		auto menu = [&](App& app) {
			std::map<std::string, bool> out;
			for (const auto& [label, on] : app.MenuItems())
				for (const char* n : { "Frontier", "Mantis", "Starhawk", "Razorleaf" })
					if (label.find(n) != std::string::npos) out[n] = on;
			return out;
		};
		{
			App app(h);
			app.Start();
			Open(app);
			Key(app, kDown);
			Key(app, kEnter);
			Key(app, kEnter);  // the first free crew member, in space
			auto m = menu(app);
			CHECK(m.count("Frontier") && !m["Frontier"]);
			CHECK(m.count("Starhawk") && !m["Starhawk"]);
			CHECK(m.count("Razorleaf") && m["Razorleaf"]);
		}
		h.space.docked = true, h.space.dockedWith = 0x201;  // docked with the Starhawk
		{
			App app(h);
			app.Start();
			Open(app);
			Key(app, kDown);
			Key(app, kEnter);
			Key(app, kRight);  // the home ship's column
			Key(app, kEnter);  // its first crew member
			auto m = menu(app);
			CHECK(m.count("Starhawk") && m["Starhawk"]);
			CHECK(m.count("Mantis") && !m["Mantis"]);
		}
		h.space.dockedWith = 0x999;  // a station
		{
			App app(h);
			app.Start();
			Open(app);
			Key(app, kDown);
			Key(app, kEnter);
			Key(app, kEnter);
			auto m = menu(app);
			CHECK(m.count("Frontier") && m["Frontier"]);
			CHECK(m.count("Mantis") && m["Mantis"]);
		}
	}

	// a long crew list on one ship scrolls with the selection
	void TestLongCrew()
	{
		FakeHost h;
		h.dir = Utf8(g_scratch);
		Scene(h);
		h.ships[0].crewMax = 16;
		for (int i = 0; i < 12; ++i) {
			CrewMember m;
			m.id = 0x900 + uint32_t(i);
			m.name = "Crew " + std::to_string(i + 1);
			m.ship = 0x100;
			m.skills = { Sk(i % 2 ? "Shield Systems" : "Energy Weapon Systems", 1 + i % 3) };
			h.crew.push_back(m);
		}
		App app(h);
		app.Start();
		Open(app);
		Key(app, kDown);
		Key(app, kEnter);  // the crew board
		Key(app, kRight);  // the Frontier column
		for (int i = 0; i < 13; ++i) Key(app, kDown);
		Save(h, "board_scroll");
		CHECK(app.CurrentView() == App::View::kBoard);
	}

	void TestNoCharacter()
	{
		FakeHost h;
		h.character = false;
		h.dir = Utf8(g_scratch);
		App app(h);
		app.Start();
		Open(app);
		CHECK(app.CurrentView() == App::View::kNoCharacter);
		Save(h, "nochar");
	}

	// a save from another branch of the game: Fleet Commander counts no ship, so none Fleet Link remembered is in the fleet
	void TestFleetCountWins()
	{
		FakeHost h;
		h.dir = Utf8(g_scratch);
		Scene(h);
		h.days = 5.0f;
		h.globals["FC_GLOB_NumShipsActiveFleet"] = 0;
		h.store[kCharacter]["fleet"] = R"({"member":{"00000201":{"v":1,"t":1.0}}})";
		App app(h);
		app.Start();
		Open(app);
		const auto st = nlohmann::json::parse(h.store[kCharacter]["fleet"], nullptr, false);
		CHECK(st.is_object() && st["member"].contains("00000201") && st["member"]["00000201"] == 0);
	}
}

	// a new home ship: the game takes the old home ship's crew along; Fleet Link puts it back and sends it home, and
	// once more when one turns up on the new ship later (the crew mod's flaw)
	void TestHomeSwitch()
	{
		FakeHost h;
		const auto dir = g_scratch / "homeswitch";
		std::filesystem::create_directories(dir);
		h.dir = Utf8(dir);
		Scene(h);
		h.space.landed = true;
		App app(h);
		app.Start();
		Open(app);
		CHECK(h.timers.count("homewatch") && h.timers["homewatch"] == 3000);
		// the Razorleaf becomes the home ship; the game moves the Frontier's crew (Barrett) along
		std::vector<uint32_t> fromFrontier;
		for (const auto& m : h.crew)
			if (m.ship == 0x100) fromFrontier.push_back(m.id);
		CHECK(!fromFrontier.empty());
		for (auto& s : h.ships) s.home = s.id == 0x202;
		for (auto& m : h.crew)
			if (m.ship == 0x100) m.ship = 0x202;
		h.console.clear();
		app.OnEvent({ kTimer, "homewatch", 0, 0, "" });  // HomeShipId unknown in the fake: the next look finds it
		Tick(app);
		Open(app);
		CHECK(h.timers.count("homeswitch"));
		app.OnEvent({ kTimer, "homeswitch", 0, 0, "" });
		int back = 0, home = 0;
		for (const auto& l : h.console) {
			back += l.find("00000100.cf \"SpaceshipReference.AssignCrew\"") != std::string::npos;
			home += l.find("MoveCrewToHome") != std::string::npos;
		}
		CHECK(back == int(fromFrontier.size()) && home == int(fromFrontier.size()));
		// the game follows; one of them turns up on the new ship again a little later: put back once more
		for (auto& m : h.crew)
			if (m.ship == 0x202 && std::find(fromFrontier.begin(), fromFrontier.end(), m.id) != fromFrontier.end()) m.ship = 0x100;
		h.console.clear();
		app.OnEvent({ kTimer, "homeswitch", 0, 0, "" });
		CHECK(h.console.empty());
		for (auto& m : h.crew)
			if (m.id == fromFrontier[0]) m.ship = 0x202;
		app.OnEvent({ kTimer, "homeswitch", 0, 0, "" });
		// put back once more (and, on this look, everyone put back is sent home again: the game's script runs late)
		CHECK(!h.console.empty() && h.console[0].find("00000100.cf") == 0);
		int sent = 0;
		for (const auto& l : h.console) sent += l.find("MoveCrewToHome") != std::string::npos;
		CHECK(sent >= int(fromFrontier.size()));
		// crew that belonged to the new ship before stays; after about 30 s the watch ends
		for (int i = 0; i < 12; ++i) app.OnEvent({ kTimer, "homeswitch", 0, 0, "" });
		bool done = false;
		for (const auto& l : h.logs) done = done || l == "home ship: switch done";
		CHECK(done);
	}

	// generic crew (hired at a bar) of a parked ship: hidden, not sent home; shown again once the ship is the home ship
	void TestGenericCrew()
	{
		FakeHost h;
		const auto dir = g_scratch / "generic";
		std::filesystem::create_directories(dir);
		h.dir = Utf8(dir);
		Scene(h);
		h.space.landed = true;
		CrewMember spec;
		spec.id = 0x30, spec.name = "Ballistic Weapons Specialist", spec.ship = 0x100, spec.generic = true;
		h.crew.push_back(spec);
		App app(h);
		app.Start();
		Open(app);
		// the Razorleaf becomes the home ship; the game takes the specialist along: put back and hidden
		for (auto& s : h.ships) s.home = s.id == 0x202;
		for (auto& m : h.crew)
			if (m.ship == 0x100) m.ship = 0x202;
		Tick(app);
		Open(app);
		h.console.clear();
		app.OnEvent({ kTimer, "homeswitch", 0, 0, "" });
		bool hidden = false, sentHome = false;
		for (const auto& l : h.console) {
			hidden = hidden || l == "00000030.disable";
			sentHome = sentHome || (l.find("MoveCrewToHome") != std::string::npos && l.find("00000030") != std::string::npos);
		}
		CHECK(hidden && !sentHome);
		// the game hides them; back to the Frontier as home ship: shown again
		for (auto& m : h.crew) {
			if (m.id == 0x30) m.disabled = true;
			if (m.ship == 0x202) m.ship = 0x100;
		}
		for (auto& s : h.ships) s.home = s.id == 0x100;
		h.console.clear();
		Open(app);
		bool shown = false;
		for (const auto& l : h.console) shown = shown || l == "00000030.enable";
		CHECK(shown);
	}

	// without Fleet Commander: no fleet (every ship but the home ship parked), no pilot, fire or fleet commands; crew
	// goes onto any ship through the game's own functions
	void TestNoFleetCommander()
	{
		FakeHost h;
		h.fc = false;
		const auto dir = g_scratch / "nofc";
		std::filesystem::create_directories(dir);
		h.dir = Utf8(dir);
		Scene(h);
		App app(h);
		app.Start();
		Open(app);
		bool noted = false;
		for (const auto& l : h.logs) noted = noted || l.find("fleet commander: not found") != std::string::npos;
		CHECK(noted);
		CHECK(!app.CurrentConfig().Has(Cmd::kPilot) && !app.CurrentConfig().Has(Cmd::kFire) && !app.CurrentConfig().Has(Cmd::kFleetAdd));
		CHECK(app.CurrentConfig().Has(Cmd::kStation) && app.CurrentConfig().Has(Cmd::kAttack));
		int fleet = 0;
		for (const auto& s : app.Ships()) fleet += s.fleet;
		CHECK(fleet == 1);  // the home ship
		Key(app, kDown);
		Key(app, kEnter);
		CHECK(app.CurrentView() == App::View::kBoard);
		Key(app, kDown);
		Key(app, kEnter);  // Andromeda Kepler (Piloting), free
		CHECK(app.MenuOpen());
		const auto items = app.MenuItems();
		int  razor = -1;
		bool fire = false, hawkOpen = false;
		for (int i = 0; i < int(items.size()); ++i) {
			const auto& [label, on] = items[std::size_t(i)];
			if (label.find("Razorleaf") != std::string::npos) razor = i;
			if (label.find("Starhawk") != std::string::npos) hawkOpen = on;
			fire = fire || label.find("Feuern") != std::string::npos;
		}
		CHECK(!fire && hawkOpen && razor > 0);
		for (int i = 0; i < 20 && app.MenuSelection() != razor; ++i) Key(app, kDown);
		h.console.clear();
		Key(app, kEnter);
		bool station = false, pilot = false;
		for (const auto& l : h.console) {
			station = station || l.find("SpaceshipReference.AssignCrew\" 00000015") != std::string::npos;
			pilot = pilot || l.find("FC_") != std::string::npos || l.find("01000806") != std::string::npos;
		}
		CHECK(station && !pilot);
	}

	// the game gives a crew member's skills only while loaded: the last ones read stand in, also after a new start
	void TestSkillCache()
	{
		FakeHost h;
		const auto dir = g_scratch / "skills";
		std::filesystem::create_directories(dir);
		h.dir = Utf8(dir);
		Scene(h);
		{
			App app(h);
			app.Start();
			Open(app);
		}
		for (auto& m : h.crew)
			if (m.id == 0x14) m.skills.clear();
		App app(h);
		app.Start();
		Open(app);
		bool kept = false;
		for (const auto& m : app.Crew())
			if (m.id == 0x14) kept = !m.skills.empty() && m.skills[0].name == "Shield Systems" && m.skills[0].rank == 3;
		CHECK(kept);
	}

	// a parked ship's pilot stays its pilot when the game takes them along to a new home ship and Fleet Link puts them
	// back (0.1.85: the pilot had to be set again)
	void TestPilotKeptOnSwitch()
	{
		FakeHost h;
		const auto dir = g_scratch / "pilotkept";
		std::filesystem::create_directories(dir);
		h.dir = Utf8(dir);
		Scene(h);
		h.space = {};
		h.space.landed = true;
		App app(h);
		app.Start();
		Open(app);
		Key(app, kDown);
		Key(app, kEnter);
		Key(app, kDown);
		Key(app, kEnter);  // Andromeda Kepler: pilot of the Razorleaf
		const auto items = app.MenuItems();
		int razor = -1;
		for (int i = 0; i < int(items.size()); ++i)
			if (items[std::size_t(i)].first.find("Razorleaf") != std::string::npos) razor = i;
		for (int i = 0; i < 20 && app.MenuSelection() != razor; ++i) Key(app, kDown);
		Key(app, kEnter);
		{
			// a parked ship: the game's own assignment as well, and she leaves for where she comes from
			bool station = false, sent = false;
			for (const auto& l : h.console) {
				station = station || l == "00000202.cf \"SpaceshipReference.AssignCrew\" 00000015";
				sent = sent || (l.find("MoveCrewToHome") != std::string::npos && l.find("00000015") != std::string::npos);
			}
			CHECK(station && sent);
		}
		for (auto& m : h.crew)
			if (m.id == 0x15) m.ship = 0x202;
		Open(app);
		auto pilotOfRazor = [&]() {
			for (const auto& s : app.Ships())
				if (s.id == 0x202) return s.pilot;
			return 0u;
		};
		CHECK(pilotOfRazor() == 0x15);
		// the Razorleaf becomes the home ship and the Frontier again: the game takes Andromeda along, Fleet Link puts her back
		for (auto& s : h.ships) s.home = s.id == 0x202;
		Tick(app);
		Open(app);
		for (auto& s : h.ships) s.home = s.id == 0x100;
		for (auto& m : h.crew)
			if (m.id == 0x15) m.ship = 0x100;
		Tick(app);
		Open(app);
		app.OnEvent({ kTimer, "homeswitch", 0, 0, "" });
		for (auto& m : h.crew)
			if (m.id == 0x15) m.ship = 0x202;
		Open(app);
		CHECK(pilotOfRazor() == 0x15);
	}

	// a refit takes the crew off a parked ship without an order: Fleet Link puts them back (also with the phone away)
	void TestRefitRoster()
	{
		FakeHost h;
		const auto dir = g_scratch / "roster";
		std::filesystem::create_directories(dir);
		h.dir = Utf8(dir);
		Scene(h);
		h.space = {};
		h.space.landed = true;
		for (auto& m : h.crew)
			if (m.id == 0x14) m.ship = 0x202, m.generic = true;  // a specialist on the parked Razorleaf
		for (auto& sh : h.ships)
			if (sh.id == 0x202) sh.base = 0xFF000001;
		App app(h);
		app.Start();
		Open(app);
		app.OnEvent({ kClose, "", 0, 0, "" });
		// the refit: a new base form, and off the ship
		for (auto& m : h.crew)
			if (m.id == 0x14) m.ship = 0;
		for (auto& sh : h.ships)
			if (sh.id == 0x202) sh.base = 0xFF000002;
		h.console.clear();
		for (int i = 0; i < 3; ++i) app.OnEvent({ kTimer, "homewatch", 0, 0, "" });
		bool back = false;
		for (const auto& l : h.console) back = back || l == "00000202.cf \"SpaceshipReference.AssignCrew\" 00000014";
		CHECK(back);
		// taken off in the game's own crew menu (the ship unchanged): stays off
		for (auto& m : h.crew)
			if (m.id == 0x14) m.ship = 0x202;
		for (int i = 0; i < 20 && h.timers["busy"]; ++i) app.OnEvent({ kTimer, "busy", 0, 0, "" });
		for (int i = 0; i < 3; ++i) app.OnEvent({ kTimer, "homewatch", 0, 0, "" });
		for (auto& m : h.crew)
			if (m.id == 0x14) m.ship = 0;
		h.console.clear();
		for (int i = 0; i < 3; ++i) app.OnEvent({ kTimer, "homewatch", 0, 0, "" });
		CHECK(h.console.empty());
	}

	// after loading, created forms have new IDs: what is kept per character is found again by name
	void TestRemapAfterLoad()
	{
		FakeHost h;
		const auto dir = g_scratch / "remap";
		std::filesystem::create_directories(dir);
		h.dir = Utf8(dir);
		Scene(h);
		h.space = {};
		h.space.landed = true;
		for (auto& m : h.crew) {
			if (m.id == 0x15) m.ship = 0x202;
			if (m.id == 0x14) m.skills.clear();
		}
		h.store[kCharacter]["fleet"] =
			R"({"pilot":{"FF000202":4278190101},"skills":{"FF000014":[["Shield Systems",3,2]]},)"
			R"("names":{"FF000202":"Razorleaf","FF000015":"Andromeda Kepler","FF000014":"Shield Systems Specialist"}})";
		App app(h);
		app.Start();
		Open(app);
		uint32_t pilot = 0;
		for (const auto& s : app.Ships())
			if (s.id == 0x202) pilot = s.pilot;
		CHECK(pilot == 0x15);
		bool skills = false;
		for (const auto& m : app.Crew())
			if (m.id == 0x14) skills = !m.skills.empty();
		CHECK(skills);
		const auto saved = h.store[kCharacter]["fleet"];
		CHECK(saved.find("FF000202") == std::string::npos && saved.find("00000202") != std::string::npos);
	}

	// a kept ID the game gave to someone else after loading (another name, or none): not shown as crew, its data dropped
	void TestStaleIdAfterLoad()
	{
		FakeHost h;
		const auto dir = g_scratch / "staleid";
		std::filesystem::create_directories(dir);
		h.dir = Utf8(dir);
		Scene(h);
		h.space = {};
		h.space.landed = true;
		CrewMember ghost;
		ghost.id = 0xFF000099, ghost.name = "";  // listed only as known crew from before
		h.crew.push_back(ghost);
		h.store[kCharacter]["fleet"] =
			R"({"known":{"FF000099":1},"skills":{"FF000099":[["Robotics",1,5]]},"names":{"FF000099":"UC Robotics Officer"}})";
		App app(h);
		app.Start();
		Open(app);
		bool shown = false;
		for (const auto& m : app.Crew()) shown = shown || m.id == 0xFF000099;
		CHECK(!shown);
		const auto saved = h.store[kCharacter]["fleet"];
		CHECK(saved.find("FF000099") == std::string::npos);
	}

	// hired crew of a parked ship still in sight (after a load or a refit): hidden at the next look
	void TestGenericInSight()
	{
		FakeHost h;
		const auto dir = g_scratch / "insight";
		std::filesystem::create_directories(dir);
		h.dir = Utf8(dir);
		Scene(h);
		h.space = {};
		h.space.landed = true;
		for (auto& m : h.crew)
			if (m.id == 0x14) m.ship = 0x202, m.generic = true;
		App app(h);
		app.Start();
		Open(app);
		bool hidden = false;
		for (const auto& l : h.console) hidden = hidden || l == "00000014.disable";
		CHECK(hidden);
		// once hidden: not again
		for (auto& m : h.crew)
			if (m.id == 0x14) m.disabled = true;
		h.console.clear();
		Open(app);
		bool again = false;
		for (const auto& l : h.console) again = again || l == "00000014.disable";
		CHECK(!again);
	}

int main(int argc, char** argv)
{
	g_scratch = argc > 1 ? argv[1] : "scratch";
	std::filesystem::create_directories(g_scratch);
	if (argc > 2) SetFontSearch({ argv[2] });
	TestCore();
	TestApp(636, 566, "", true);
	TestApp(1332, 990, "1332_", true);
	TestApp(756, 1240, "756_", false);
	TestConfigured();
	TestFleetMembers();
	TestSaveBinding();
	TestBusy();
	TestPilotAndDeployed();
	TestTransferLock();
	TestLongCrew();
	TestNoCharacter();
	TestFleetCountWins();
	TestLateFleetAdd();
	TestSummonGivesUp();
	TestLaunchFromGround();
	TestQueueRemove();
	TestHomeSwitch();
	TestGenericCrew();
	TestNoFleetCommander();
	TestSkillCache();
	TestPilotKeptOnSwitch();
	TestRefitRoster();
	TestRemapAfterLoad();
	TestStaleIdAfterLoad();
	TestGenericInSight();
	std::printf("%d of %d checks passed\n", g_checks - g_failed, g_checks);
	return g_failed ? 1 : 0;
}

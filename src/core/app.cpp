#include "core/app.h"

#include "core/util.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace Fleet
{
	namespace
	{
		const char* const kArrowsLR = "\xE2\x86\x90\xE2\x86\x92";
		const char* const kArrowsUD = "\xE2\x86\x91\xE2\x86\x93";
		const char* const kDot = " \xC2\xB7 ";

		std::string Meters(float a_m, bool a_german)
		{
			char buf[32];
			if (a_m >= 1000.0f) std::snprintf(buf, sizeof(buf), "%.1f km", a_m / 1000.0f);
			else std::snprintf(buf, sizeof(buf), "%.0f m", a_m);
			std::string s = buf;
			if (a_german)
				for (auto& ch : s)
					if (ch == '.') ch = ',';
			return s;
		}

		std::string Upper(std::string a_text)
		{
			for (std::size_t i = 0; i < a_text.size(); ++i) {
				char& ch = a_text[i];
				if (ch >= 'a' && ch <= 'z') ch = char(ch - 'a' + 'A');
				// ä ö ü (UTF-8 C3 A4 / B6 / BC) -> Ä Ö Ü
				else if (uint8_t(ch) == 0xC3 && i + 1 < a_text.size()) {
					const uint8_t n = uint8_t(a_text[i + 1]);
					if (n == 0xA4 || n == 0xB6 || n == 0xBC) a_text[i + 1] = char(n - 0x20);
					++i;
				}
			}
			return a_text;
		}

		Rgb SideColor(const Contact& a_c)
		{
			if (a_c.kind == Kind::kPlanet) return Ink::kPlanet;
			if (a_c.kind == Kind::kCargo) return Rgb{ 236, 236, 230 };
			switch (a_c.side) {
			case Side::kPlayer:
			case Side::kFleet: return Radar::kFriend;
			case Side::kEnemy: return Radar::kFoe;
			default: return Radar::kNeutral;
			}
		}

		bool IsPicturePath(const std::string& a_text)
		{
			const std::string l = Lower(a_text);
			for (const char* ext : { ".png", ".jpg", ".jpeg", ".bmp", ".dds" })
				if (EndsWith(l, ext)) return true;
			return false;
		}

		// every string in the answer that names a picture file, in order
		void CollectPaths(const nlohmann::json& a_j, std::vector<std::string>& a_out)
		{
			if (a_j.is_string()) {
				const auto t = a_j.get<std::string>();
				if (IsPicturePath(t) && std::find(a_out.begin(), a_out.end(), t) == a_out.end()) a_out.push_back(t);
			} else if (a_j.is_array() || a_j.is_object())
				for (const auto& v : a_j) CollectPaths(v, a_out);
		}

		constexpr int kMaxMenuItems = 40;  // the menu scrolls
	}

	App::App(Host& a_host) :
		m_host(a_host), m_config(Config::Defaults())
	{}

	bool App::German() const
	{
		return m_settings.language == 1 || (m_settings.language == 0 && m_host.PreferGerman());
	}

	void App::Start()
	{
		std::string s;
		if (m_host.StoreGet(kGlobal, "settings", s)) m_settings.Load(s);
		LoadConfig();
	}

	void App::SaveSettings()
	{
		const std::string s = m_settings.Save();
		m_host.StoreSet(kGlobal, "settings", &s);
	}

	void App::LoadConfig()
	{
		m_config = Config::Defaults();
		const auto path = PathFromUtf8(m_host.DataDir()) / kIniName;
		if (const auto text = ReadFile(path, 1u << 20)) {
			m_config.version = 0;  // the file's own
			m_config.Parse(*text);
			if (m_config.version < kConfigVersion) {
				// an older file: keep it as .bak and write the new defaults
				WriteFile(PathFromUtf8(Utf8(path) + ".bak"), *text);
				m_config = Config::Defaults();
				if (WriteFile(path, Config::DefaultText())) m_host.Log(std::string("updated ") + kIniName + " (old one kept as .bak)");
			}
		} else if (WriteFile(path, Config::DefaultText())) {
			m_host.Log(std::string("wrote ") + kIniName + " with the default commands");
		}
		std::string have;
		for (int c = 0; c < int(Cmd::kCount); ++c)
			if (m_config.Has(Cmd(c))) have += std::string(have.empty() ? "" : ", ") + CmdKey(Cmd(c));
		m_host.Log("commands set up: " + (have.empty() ? std::string("none") : have));
		m_configAll = m_config;
		m_fcKnown = false;
	}

	// Fleet Commander is optional: without it, every command that names one of its forms (FC_...) is left out, so
	// its menu entries and fields go away and every ship takes crew through the game's own functions. Asked once
	// the game's forms are there (a character is loaded)
	void App::DetectFleetCommander()
	{
		uint32_t   id = 0;
		const bool fc = m_host.FormId("FC_QUST_Manager", id) && id;
		if (m_fcKnown && fc == m_fc) return;
		m_fcKnown = true;
		m_fc = fc;
		m_config = m_configAll;
		if (fc) {
			m_host.Log("fleet commander: found (" + Hex8(id) + "), fleet functions on");
			return;
		}
		std::string off;
		for (int c = 0; c < int(Cmd::kCount); ++c) {
			auto it = m_config.commands.find(CmdKey(Cmd(c)));
			if (it == m_config.commands.end() || it->second.find("FC_") == std::string::npos) continue;
			off += std::string(off.empty() ? "" : ", ") + CmdKey(Cmd(c));
			it->second.clear();
		}
		m_host.Log("fleet commander: not found, crew management only (off: " + (off.empty() ? std::string("nothing") : off) + ")");
	}

	// ---- per character: what Fleet Link set for each ship (Fleet Commander does not tell) ----

	bool App::LoadCharacter()
	{
		DetectFleetCommander();
		std::string text;
		if (!m_host.StoreGet(kCharacter, "fleet", text)) {
			// none saved yet, or no character: a write tells them apart
			const std::string empty = "{}";
			if (!m_host.StoreSet(kCharacter, "fleet", &empty)) {
				m_charLoaded = false;
				return false;
			}
			text = empty;
		}
		m_distance.clear();
		m_directive.clear();
		m_picture.clear();
		m_member.clear();
		m_regulars.clear();
		m_known.clear();
		m_pilotOf.clear();
		m_skillCache.clear();
		m_names.clear();
		m_remap = true;
		m_time.clear();
		float      nowF = 0.0f;
		const bool knowNow = m_host.GlobalValue("GameDaysPassed", nowF);
		const double now = nowF;
		int        dropped = 0;
		// false: made later in the game than the loaded save, so not part of it
		auto keep = [&](const std::string& a_key, const nlohmann::json& a_v) {
			if (!a_v.is_object() || !a_v.contains("t") || !a_v["t"].is_number()) return true;
			const double t = a_v["t"].get<double>();
			if (knowNow && t > now + 0.0005) {
				++dropped;
				return false;
			}
			m_time[a_key] = t;
			return true;
		};
		const auto j = nlohmann::json::parse(text, nullptr, false);
		if (j.is_object()) {
			try {
				if (j.contains("names") && j["names"].is_object())
					for (const auto& [k, v] : j["names"].items())
						if (const uint32_t id = ParseHex(k); id && v.is_string()) m_names[id] = v.get<std::string>();
				if (j.contains("skills") && j["skills"].is_object())
					for (const auto& [k, v] : j["skills"].items()) {
						const uint32_t id = ParseHex(k);
						if (!id || !v.is_array()) continue;
						std::vector<Skill> list;
						for (const auto& e : v)
							if (e.is_array() && e.size() == 3 && e[0].is_string() && e[1].is_number_integer() && e[2].is_number_integer())
								list.push_back({ e[0].get<std::string>(), e[1].get<int>(), Role(std::clamp(e[2].get<int>(), 0, kRoleCount - 1)) });
						if (!list.empty()) m_skillCache[id] = std::move(list);
					}
				if (j.contains("picture") && j["picture"].is_object())
					for (const auto& [k, v] : j["picture"].items())
						if (const uint32_t id = ParseHex(k); id && v.is_string()) m_picture[id] = v.get<std::string>();
				if (j.contains("regulars") && j["regulars"].is_object())
					for (const auto& [k, v] : j["regulars"].items()) {
						const uint32_t id = ParseHex(k);
						if (!id || !v.is_object() || !keep("regulars:" + Hex8(id), v)) continue;
						Regulars r;
						if (v.contains("pilot") && v["pilot"].is_string()) r.pilot = ParseHex(v["pilot"].get<std::string>());
						if (v.contains("crew") && v["crew"].is_array())
							for (const auto& c : v["crew"])
								if (c.is_string())
									if (const uint32_t m = ParseHex(c.get<std::string>())) r.crew.push_back(m);
						m_regulars[id] = r;
					}
				for (const auto& [key, map] : { std::pair<const char*, std::map<uint32_t, int>*>{ "distance", &m_distance }, { "directive", &m_directive }, { "member", &m_member }, { "known", &m_known }, { "pilot", &m_pilotOf } })
					if (j.contains(key) && j[key].is_object())
						for (const auto& [k, v] : j[key].items())
							if (const uint32_t id = ParseHex(k); id) {
								if (v.is_number_integer()) (*map)[id] = v.get<int>();
								else if (v.is_object() && v.contains("v") && v["v"].is_number_integer() && keep(std::string(key) + ":" + Hex8(id), v))
									(*map)[id] = v["v"].get<int>();
							}
			} catch (...) {
			}
		}
		m_charLoaded = true;
		m_host.SetTimer("homewatch", 3000, true);
		for (const auto& [id, v] : m_member)
			if (v == 2) {
				AwaitSpace(Hex8(id));  // saved while waiting on the ground
				break;
			}
		// Fleet Commander's own count wins: with no ship in its fleet, no ship is ours (a save from another branch of the
		// game, later in game time, keeps what Fleet Link remembered from the first one)
		float fcCount = 0.0f;
		if (m_host.GlobalValue("FC_GLOB_NumShipsActiveFleet", fcCount) && fcCount < 0.5f) {
			int gone = 0;
			for (auto& [id, v] : m_member)
				if (v == 1) v = 0, m_time.erase("member:" + Hex8(id)), ++gone;
			if (gone) {
				m_host.Log("fleet: Fleet Commander has no ship in its fleet; " + std::to_string(gone) + " remembered as members dropped");
				++dropped;
			}
		}
		if (dropped) {
			// they would come back once the game time passes them again
			m_host.Log("store: " + std::to_string(dropped) + " changes made later than this save dropped");
			SaveCharacter();
		}
		return true;
	}

	void App::SaveCharacter()
	{
		if (!m_charLoaded) return;
		nlohmann::json j = { { "v", 1 }, { "distance", nlohmann::json::object() }, { "directive", nlohmann::json::object() } };
		auto stamped = [&](const char* a_kind, uint32_t a_id, int a_v) -> nlohmann::json {
			const auto it = m_time.find(std::string(a_kind) + ":" + Hex8(a_id));
			if (it == m_time.end()) return a_v;
			return { { "v", a_v }, { "t", it->second } };
		};
		for (const auto& [id, v] : m_distance) j["distance"][Hex8(id)] = stamped("distance", id, v);
		for (const auto& [id, v] : m_directive) j["directive"][Hex8(id)] = stamped("directive", id, v);
		j["picture"] = nlohmann::json::object();
		for (const auto& [id, v] : m_picture) j["picture"][Hex8(id)] = v;
		j["member"] = nlohmann::json::object();
		for (const auto& [id, v] : m_member) j["member"][Hex8(id)] = stamped("member", id, v);
		j["pilot"] = nlohmann::json::object();
		for (const auto& [id, v] : m_pilotOf) j["pilot"][Hex8(id)] = stamped("pilot", id, v);
		j["known"] = nlohmann::json::object();
		for (const auto& [id, v] : m_known) j["known"][Hex8(id)] = stamped("known", id, v);
		j["regulars"] = nlohmann::json::object();
		for (const auto& [id, r] : m_regulars) {
			nlohmann::json crew = nlohmann::json::array();
			for (const auto m : r.crew) crew.push_back(Hex8(m));
			j["regulars"][Hex8(id)] = { { "pilot", Hex8(r.pilot) }, { "crew", crew } };
			if (const auto it = m_time.find("regulars:" + Hex8(id)); it != m_time.end()) j["regulars"][Hex8(id)]["t"] = it->second;
		}
		{
			// the names of every created form kept here (FFxxxxxx: a new ID after loading, found again by name)
			std::set<uint32_t> ids;
			auto add = [&](uint32_t a_id) {
				if (a_id >= 0xFF000000u) ids.insert(a_id);
			};
			for (const auto& [id, v] : m_distance) add(id);
			for (const auto& [id, v] : m_directive) add(id);
			for (const auto& [id, v] : m_picture) add(id);
			for (const auto& [id, v] : m_member) add(id);
			for (const auto& [id, v] : m_pilotOf) add(id), add(uint32_t(v));
			for (const auto& [id, v] : m_known) add(id);
			for (const auto& [id, r] : m_regulars) {
				add(id), add(r.pilot);
				for (const auto c : r.crew) add(c);
			}
			for (const auto& [id, v] : m_skillCache) add(id);
			j["names"] = nlohmann::json::object();
			for (const auto id : ids)
				if (const auto it = m_names.find(id); it != m_names.end() && !it->second.empty()) j["names"][Hex8(id)] = it->second;
		}
		j["skills"] = nlohmann::json::object();
		for (const auto& [id, list] : m_skillCache) {
			nlohmann::json a = nlohmann::json::array();
			for (const auto& sk : list) a.push_back({ sk.name, sk.rank, int(sk.role) });
			j["skills"][Hex8(id)] = a;
		}
		const std::string text = j.dump();
		m_host.StoreSet(kCharacter, "fleet", &text);
	}

	void App::Refresh(bool a_ships)
	{
		// the ship lists sort by state (pilot, crew): the selection stays on its ship
		uint32_t keepCol = 0, keepFleet = 0;
		if (a_ships) {
			const auto cols = BoardColumns();
			if (m_col >= 0 && m_col < int(cols.size())) keepCol = cols[std::size_t(m_col)].ship;
			const auto ships = FleetShips();
			if (m_fleetSel >= 0 && m_fleetSel < int(ships.size())) keepFleet = ships[std::size_t(m_fleetSel)]->id;
		}
		const uint32_t homeBefore = m_lastHome;
		RefreshLists(a_ships);
		if (a_ships) {
			// a new home ship: the board and the list start at it (the selection stayed on the old one, which looked as if
			// the switch had not arrived)
			if (homeBefore && m_lastHome != homeBefore) {
				keepCol = keepFleet = m_lastHome;
				m_first = 0, m_scroll = 0;
			}
			const auto cols = BoardColumns();
			for (int i = 0; keepCol && i < int(cols.size()); ++i)
				if (cols[std::size_t(i)].ship == keepCol) {
					if (m_col != i) {
						m_first = std::clamp(m_first + i - m_col, 0, std::max(0, int(cols.size()) - 2));
						m_scroll = float(m_first);
					}
					m_col = i;
				}
			const auto ships = FleetShips();
			for (int i = 0; keepFleet && i < int(ships.size()); ++i)
				if (ships[std::size_t(i)]->id == keepFleet) m_fleetSel = i;
		}
	}

	void App::RefreshLists(bool a_ships)
	{
		SpaceView v;
		if (!m_host.Space(m_config, m_settings.cargo, v)) v = SpaceView{};
		m_space = std::move(v);
		// from the ground into space: a ship taken into the fleet on the ground stays behind (0.1.62), and no pilot
		// order or regular crew asks for it there, so a look a few seconds later brings what is missing
		if (m_space.inSpace && !m_wasInSpace && m_charLoaded) {
			m_launchTried.clear();
			bool queued = false;
			for (const auto& [id, v] : m_member)
				if (v == 2) queued = true;
			m_host.SetTimer("launch", queued ? 3000 : 8000, false);
		}
		m_wasInSpace = m_space.inSpace;
		if (a_ships) {
			{
				std::vector<uint32_t> known;
				for (const auto& [id, v] : m_known)
					if (v) known.push_back(id);
				m_host.KnownCrew(known);
			}
			m_host.Ships(m_ships, m_crew);
			// after loading: the kept IDs of created forms found again by name, before anything uses them
			if (m_charLoaded && m_remap && !m_ships.empty()) {
				m_remap = false;
				Remap();
			}
			// skills: the game gives a crew member's perks only while it has them loaded (specialists lost theirs after
			// a while and had them again once moved); the last skills read stand in until it gives them again
			bool learnt = false;
			for (auto& m : m_crew) {
				if (!m.skills.empty()) {
					auto& c = m_skillCache[m.id];
					bool  same = c.size() == m.skills.size();
					for (std::size_t i = 0; same && i < c.size(); ++i) same = c[i].name == m.skills[i].name && c[i].rank == m.skills[i].rank;
					if (!same) c = m.skills, learnt = true;
				} else if (const auto it = m_skillCache.find(m.id); it != m_skillCache.end())
					m.skills = it->second;
			}
			for (const auto& sh : m_ships) m_names[sh.id] = sh.name;
			for (const auto& m : m_crew) m_names[m.id] = m.name;
			if (learnt) SaveCharacter();  // kept with the character: after loading, before the game gives them
			// without Fleet Commander there is no active fleet: every ship but the home ship is parked
			if (!m_fc)
				for (auto& sh : m_ships) sh.fleet = sh.home, sh.waiting = false;
			if (m_charLoaded) {
				bool added = false;
				for (const auto& m : m_crew)
					if (!m.dead && !m_known.count(m.id)) {
						m_known[m.id] = 1;
						Stamp("known", m.id);
						added = true;
					}
				if (added) SaveCharacter();
				// a new home ship (chosen at a ship technician, or by taking the controls of another ship)
				uint32_t home = 0;
				for (const auto& s : m_ships)
					if (s.home) home = s.id;
				if (home && m_lastHome && home != m_lastHome) StartHomeSwitch(m_lastHome, home);
				if (home) m_lastHome = home;
				if (!m_switch.from) {
					m_lastShipOf.clear();
					for (const auto& m : m_crew)
						if (!m.dead) m_lastShipOf[m.id] = m.ship;
				}
				ShowHidden();
			}
			HoldCrew();
			// what Fleet Commander has set wins over what Fleet Link remembers
			for (auto& s : m_ships) {
				if (s.home) continue;
				// added or taken out through Fleet Link (Fleet Commander does not tell which ships are in its fleet)
				if (const auto it = m_member.find(s.id); it != m_member.end()) s.fleet = it->second != 0, s.waiting = it->second == 2;
				if (!m_fc) s.fleet = s.waiting = false;
				// the pilot Fleet Link set, while that person is still aboard
				if (!s.pilot)
					if (const auto it = m_pilotOf.find(s.id); it != m_pilotOf.end() && it->second)
						if (const CrewMember* m = Member(uint32_t(it->second)); m && !m->dead && m->ship == s.id) s.pilot = m->id;
				if (s.follow >= 0) m_distance[s.id] = s.follow;
				if (s.waiting && !s.pilot)
					if (const auto it = m_regulars.find(s.id); it != m_regulars.end()) s.pilot = it->second.pilot;
				if (s.fleet && s.directive != Directive::kUnknown) m_directive[s.id] = int(s.directive);
			}
			if (m_charLoaded) KeepRoster();
			// ships waiting for the start: their crew shows aboard already (Fleet Link puts it there once in space)
			for (const auto& s : m_ships)
				if (s.waiting)
					if (const auto it = m_regulars.find(s.id); it != m_regulars.end())
						for (auto& m : m_crew) {
							const auto& r = it->second;
							if (!m.dead && (m.id == r.pilot || std::find(r.crew.begin(), r.crew.end(), m.id) != r.crew.end())) m.ship = s.id;
						}
		}
		// ships of the player's fleet that fly around us are escorts; the list gets their state from the map
		for (auto& c : m_space.contacts) {
			for (auto& s : m_ships) {
				if (s.id != c.id) continue;
				if (c.side != Side::kPlayer && s.fleet && !s.home) c.side = Side::kFleet;
				if (c.hull >= 0) s.hull = c.hull;
				if (c.shield >= 0) s.shield = c.shield;
				s.distance = c.side == Side::kPlayer ? -1 : c.Distance();
			}
		}
		// an escort that turns up again on its own (back after a retreat, with the next jump): Fleet Commander's steps,
		// so it follows instead of standing still
		{
			std::set<uint32_t> now;
			for (const auto& c : m_space.contacts)
				if (c.side == Side::kFleet && c.kind == Kind::kShip) now.insert(c.id);
			for (const auto id : now)
				if (m_aroundKnown && !m_around.count(id) && !m_settle && m_space.inSpace && m_config.Has(Cmd::kSettle)) {
					bool summoned = false;
					for (const auto& b : m_busy)
						if (b.cmd == Cmd::kSummon && b.ship == id) summoned = true;
					if (summoned || m_summon == id) continue;
					m_settle = id;
					m_host.Log("escort " + Hex8(id) + " is around again: engines, AI and crew in a moment");
					m_host.SetTimer("settle", 1500, false);
				}
			m_around = std::move(now);
			m_aroundKnown = true;  // the first look only learns who is around
		}
		MarkCombat();
		if (m_view == View::kRadar && !Find(m_mapSel)) {
			m_mapSel = 0;
			m_field = -1;
			for (const auto& c : m_space.contacts)
				if (c.side == Side::kPlayer) m_mapSel = c.id;
		}
	}

	// ---- the map ----

	// what the game does not tell about ships' fights: who was ordered to attack whom, and the neutral ships attacked
	// by order (enemies now)
	void App::MarkCombat()
	{
		std::set<uint32_t> here;
		for (const auto& c : m_space.contacts) here.insert(c.id);
		std::erase_if(m_orders, [&](const auto& e) { return !here.count(e.second); });
		// a neutral ship marked for the attack with no order left on it (ordered elsewhere): unmark it
		std::erase_if(m_provoked, [&](uint32_t t) {
			for (const auto& [e, o] : m_orders)
				if (o == t) return false;
			if (here.count(t) && m_config.Has(Cmd::kCalm)) {
				Config::Args a;
				a.target = t;
				if (RunLines(m_config.Lines(Cmd::kCalm, a))) m_host.Log("attack: " + Hex8(t) + " no longer ordered; unmarked");
			}
			return true;
		});
		// a guess (in a fight, no ship named: the player) is for strangers only; our own ships fight what they fight
		for (auto& c : m_space.contacts)
			if (c.targetGuessed && (c.side == Side::kFleet || c.side == Side::kPlayer)) c.target = 0, c.targetGuessed = false;
		// whoever the game says attacks the player or an escort is an enemy (and stays so while it is around)
		std::set<uint32_t> ours;
		for (const auto& c : m_space.contacts)
			if (c.side == Side::kPlayer || c.side == Side::kFleet) ours.insert(c.id);
		for (const auto& c : m_space.contacts)
			if (c.kind == Kind::kShip && c.side == Side::kNeutral && c.target && ours.count(c.target) && m_hostile.insert(c.id).second)
				m_host.Log("map: " + Hex8(c.id) + " " + c.name + " attacks " + Hex8(c.target) + ": enemy");
		{
			// for the log: a ship with a target that does not count as an attack on us (once per pair, at most 100 lines)
			static std::set<std::pair<uint32_t, uint32_t>> seen;
			for (const auto& c : m_space.contacts) {
				if (!c.target || ours.count(c.target) || seen.size() >= 100 || !seen.insert({ c.id, c.target }).second) continue;
				const Contact* t = nullptr;
				for (const auto& o : m_space.contacts)
					if (o.id == c.target) t = &o;
				m_host.Log("map: " + Hex8(c.id) + " " + c.name + " (side " + std::to_string(int(c.side)) + ", kind " + std::to_string(int(c.kind)) + ") targets " +
						   Hex8(c.target) + (t ? " " + t->name + " (side " + std::to_string(int(t->side)) + ")" : std::string(" (not on the map)")) + ": not ours");
			}
		}
		// a neutral ship marked hostile that fought and is out of the fight again (the game calmed it: bounty paid, fight
		// over): neutral again, and the next order on it sends the alarm again
		for (const auto& c : m_space.contacts) {
			if (c.kind != Kind::kShip || c.side != Side::kNeutral || !m_hostile.count(c.id)) continue;
			if (c.combat) m_fought.insert(c.id);
			else if (m_fought.count(c.id)) {
				m_fought.erase(c.id);
				m_hostile.erase(c.id);
				m_provoked.erase(c.id);
				m_host.Log("map: " + Hex8(c.id) + " " + c.name + " out of the fight: neutral again");
			}
		}
		for (auto& c : m_space.contacts) {
			if (c.side == Side::kNeutral && c.kind == Kind::kShip && m_hostile.count(c.id)) c.side = Side::kEnemy;
			if (c.side == Side::kEnemy) m_space.combat = true;
			if (c.side == Side::kFleet)  // the order counts until its target is gone
				if (const auto it = m_orders.find(c.id); it != m_orders.end()) {
					m_gameTarget[c.id] = c.target;
					c.target = it->second;
				}
		}
	}

	// the game refuses combat with a ship that is not hostile: mark it as everyone's target first (no alarm, no faction)
	void App::Provoke(uint32_t a_target)
	{
		const Contact* t = Find(a_target);
		if (!t || t->side != Side::kNeutral || !m_config.Has(Cmd::kProvoke)) return;
		Config::Args a;
		a.target = a_target;
		if (RunLines(m_config.Lines(Cmd::kProvoke, a))) {
			m_provoked.insert(a_target);
			m_host.Log("attack: " + Hex8(a_target) + " " + t->name + " is neutral; marked for attack");
		}
	}

	// a ship out of the fleet or into it: Fleet Commander takes the crew off and Fleet Link puts it back a moment later.
	// Meanwhile the lists show the regulars aboard, so neither the crew nor the ship's tile jumps about
	void App::HoldCrew()
	{
		std::erase_if(m_hold, [&](const auto& e) {
			const auto r = m_regulars.find(e.first);
			if (r == m_regulars.end() || m_ticks > e.second) return true;
			// back aboard in the game: nothing to hold
			bool all = true;
			for (const auto& m : m_crew)
				if (!m.dead && (m.id == r->second.pilot || std::find(r->second.crew.begin(), r->second.crew.end(), m.id) != r->second.crew.end()))
					all = all && m.ship == e.first;
			return all && m_restore != e.first;  // not before Fleet Commander had its turn and the crew went back
		});
		uint32_t home = 0;
		for (const auto& s : m_ships)
			if (s.home) home = s.id;
		for (const auto& [ship, until] : m_hold) {
			const Regulars& r = m_regulars[ship];
			for (auto& m : m_crew) {
				const bool regular = m.id == r.pilot || std::find(r.crew.begin(), r.crew.end(), m.id) != r.crew.end();
				if (regular && !m.dead && (!m.ship || m.ship == home)) m.ship = ship;
			}
			for (auto& s : m_ships)
				if (s.id == ship && !s.pilot && r.pilot)
					for (const auto& m : m_crew)
						if (m.id == r.pilot && m.ship == ship) s.pilot = r.pilot;
		}
	}

	// an escort that does not take up its order (its follow package wins, or the target is far away): the attack lines
	// again every few seconds until the game names the ordered ship as its target (at most ten times per order)
	void App::Engage()
	{
		if (!m_space.inSpace || !m_config.Has(Cmd::kAttack)) return;
		for (const auto& [escort, target] : m_orders) {
			const auto gt = m_gameTarget.find(escort);
			if (gt == m_gameTarget.end()) continue;
			int& n = m_engage[escort];
			if (gt->second == target) {
				if (n >= 0) m_host.Log("attack: " + Hex8(escort) + " engages " + Hex8(target));
				n = -1;  // engaged: leave it to the game
				continue;
			}
			if (n < 0) {
				// it fought and broke off while the target is still there and hostile (the game drops a fight after
				// some seconds, 0.1.54): the order again, a few times; a target calm again needs a new order (and alarm)
				const Contact* t = Find(target);
				int&           again = m_reengage[escort];
				if (!t || t->side != Side::kEnemy || again >= 8) continue;
				++again;
				n = 0;
				m_host.Log("attack: " + Hex8(escort) + " broke off the fight with " + Hex8(target) + "; order again (" + std::to_string(again) + ")");
				Config::Args a;
				a.id = escort, a.target = target;
				RunLines(m_config.Lines(Cmd::kAttack, a));
				continue;
			}
			if (n >= 10) continue;
			++n;
			Config::Args a;
			a.id = escort, a.target = target;
			m_host.Log("attack: " + Hex8(escort) + " targets " + Hex8(gt->second) + ", not " + Hex8(target) + "; order again (" +
					   std::to_string(n) + ")");
			RunLines(m_config.Lines(Cmd::kAttack, a));
		}
	}

	void App::LogOrders()
	{
		if (m_orders.empty()) return;
		auto who = [&](uint32_t a_id) {
			const Contact* c = Find(a_id);
			if (!c) return Hex8(a_id) + " (gone)";
			char buf[160];
			const auto gt = m_gameTarget.find(a_id);
			const uint32_t t = gt != m_gameTarget.end() ? gt->second : c->target;
			std::snprintf(buf, sizeof(buf), " fight %d target %08X hull %.0f%% shield %.0f%% %.0f m", c->combat ? 1 : 0, t, c->hull * 100, c->shield * 100, c->Distance());
			return Hex8(a_id) + " " + c->name + buf;
		};
		int onUs = 0;
		for (const auto& c : m_space.contacts)
			if (c.side != Side::kPlayer && c.side != Side::kFleet && c.target && Find(c.target) && (Find(c.target)->side == Side::kPlayer || Find(c.target)->side == Side::kFleet)) ++onUs;
		for (const auto& [escort, target] : m_orders)
			m_host.Log(std::string("watch") + (m_shown ? "" : " (phone closed)") + ": " + who(escort) + " -> " + who(target) + "; " + std::to_string(onUs) + " ships on us");
	}

	const Contact* App::Find(uint32_t a_id) const
	{
		if (!a_id) return nullptr;
		for (const auto& c : m_space.contacts)
			if (c.id == a_id) return &c;
		return nullptr;
	}

	const ShipInfo* App::Ship(uint32_t a_id) const
	{
		for (const auto& s : m_ships)
			if (s.id == a_id) return &s;
		return nullptr;
	}

	std::vector<const Contact*> App::Escorts() const
	{
		std::vector<const Contact*> out;
		for (const auto& c : m_space.contacts)
			if (c.side == Side::kFleet && c.kind == Kind::kShip) out.push_back(&c);
		std::sort(out.begin(), out.end(), [](const Contact* a, const Contact* b) { return a->Distance() < b->Distance(); });
		return out;
	}

	std::vector<const Contact*> App::Cycle(bool a_fleet) const
	{
		std::vector<const Contact*> out;
		if (a_fleet) {
			// up / down: the player's ship, then the escorts by distance
			for (const auto& c : m_space.contacts)
				if (c.side == Side::kPlayer) out.push_back(&c);
			for (const auto* c : Escorts()) out.push_back(c);
			return out;
		}
		// left / right: everything else, clockwise from straight ahead
		for (const auto& c : m_space.contacts)
			if (c.side != Side::kPlayer && c.side != Side::kFleet && c.kind != Kind::kPlanet) out.push_back(&c);
		std::sort(out.begin(), out.end(), [](const Contact* a, const Contact* b) {
			const float pa = std::atan2(a->x, a->y), pb = std::atan2(b->x, b->y);
			return pa != pb ? pa < pb : a->Distance() < b->Distance();
		});
		return out;
	}

	bool App::Illegal(const Contact& a_c) const
	{
		return a_c.side == Side::kNeutral && (a_c.kind == Kind::kShip || a_c.kind == Kind::kStation);
	}

	bool App::Attackable(const Contact& a_c) const
	{
		if (a_c.kind == Kind::kCargo || a_c.kind == Kind::kPlanet) return false;
		if (a_c.side == Side::kEnemy) return true;
		return Illegal(a_c) && m_settings.illegal;
	}

	int App::DistanceOf(uint32_t a_ship) const
	{
		const auto it = m_distance.find(a_ship);
		return it != m_distance.end() ? it->second : 750;
	}

	Directive App::DirectiveOf(uint32_t a_ship) const
	{
		const auto it = m_directive.find(a_ship);
		return it != m_directive.end() ? Directive(std::clamp(it->second, 0, 3)) : Directive::kUnknown;
	}

	std::string App::DirectiveName(Directive a_d) const
	{
		switch (a_d) {
		case Directive::kShieldsDown: return "Jump at shields down";
		case Directive::kHullBreach: return "Jump at hull breach";
		case Directive::kNoRetreat: return "No retreat";
		default: return T("Nicht gesetzt", "Not set");
		}
	}

	Rgb App::DirectiveColor(Directive a_d) const
	{
		switch (a_d) {
		case Directive::kShieldsDown: return Ink::kGreen;
		case Directive::kHullBreach: return Ink::kYellow;
		case Directive::kNoRetreat: return Ink::kRed;
		default: return Rgb{ 150, 158, 168 };
		}
	}

	int App::RadarKey(int a_key)
	{
		if (m_menu.open) return MenuKey(a_key);
		if (m_field >= 0) return FieldKey(a_key);
		switch (a_key) {
		case kUp:
		case kDown:
		case kLeft:
		case kRight: {
			const auto list = Cycle(a_key == kUp || a_key == kDown);
			if (list.empty()) return 1;
			const int n = int(list.size());
			int       at = -1;
			for (int i = 0; i < n; ++i)
				if (list[std::size_t(i)]->id == m_mapSel) at = i;
			const int step = a_key == kDown || a_key == kRight ? 1 : -1;
			at = at < 0 ? (step > 0 ? 0 : n - 1) : (at + step + n) % n;
			m_mapSel = list[std::size_t(at)]->id;
			break;
		}
		case kEnter: {
			const Contact* c = Find(m_mapSel);
			if (!c) return 1;
			if (c->side == Side::kFleet) {
				m_field = 0;
				break;
			}
			if (c->side == Side::kPlayer || c->kind == Kind::kCargo || c->kind == Kind::kPlanet) {
				m_host.Sound("back");
				return 1;
			}
			// an attack order: the whole fleet, or one ship
			const auto escorts = Escorts();
			const bool illegal = Illegal(*c), allowed = Attackable(*c);
			m_menu = {};
			m_menu.open = true;
			m_menu.red = illegal && allowed;
			m_menu.title = Upper(c->name + T(" angreifen mit", ": attack with"));
			MenuItem all;
			all.button.label = T("Ganze Flotte", "Whole fleet");
			all.button.right = std::to_string(escorts.size()) + T(" Schiffe", " ships");
			all.button.glyph = Glyph::kFleet;
			all.button.glyphColor = illegal ? Ink::kRed : Ink::kGreen;
			all.button.enabled = allowed && escorts.size() > 1;
			all.act = Act::kAttackAll;
			all.other = c->id;
			if (escorts.size() > 1) m_menu.items.push_back(all);
			for (const auto* e : escorts) {
				if (int(m_menu.items.size()) >= kMaxMenuItems) break;
				MenuItem it;
				it.button.label = e->name;
				it.button.right = Meters(e->Distance(), German());
				it.button.glyph = Glyph::kShip;
				it.button.glyphColor = illegal ? Ink::kRed : Ink::kGreen;
				it.button.enabled = allowed;
				it.act = Act::kAttack;
				it.id = e->id;
				it.other = c->id;
				m_menu.items.push_back(it);
			}
			if (escorts.empty()) {
				MenuItem none;
				none.button.label = m_fc ? T("Keine Begleitschiffe im All", "No escorts in space")
				                         : T("Ohne Fleet Commander keine Flotte", "No fleet without Fleet Commander");
				none.button.enabled = false;
				m_menu.items.push_back(none);
			}
			if (illegal && allowed) m_menu.note = T("Illegales Ziel. Kopfgeld und Notruf an lokale Autorität möglich.",
				"Illegal target. Bounty and a distress call to the local authority possible.");
			else if (illegal)
				m_menu.note = T("Neutrales Ziel. Sicherheitsprotokolle aktiv (in den Optionen deaktivierbar).",
					"Neutral target. Safety protocols are on (they can be disabled in the options).");
			m_menu.sel = 0;
			break;
		}
		case kBack:
			m_view = View::kHome;
			break;
		default: return 0;
		}
		m_host.Sound("move");
		Redraw();
		return 1;
	}

	int App::FieldKey(int a_key)
	{
		const Contact* c = Find(m_mapSel);
		if (!c || c->side != Side::kFleet) {
			m_field = -1;
			Redraw();
			return 1;
		}
		ShipInfo info;
		if (const ShipInfo* s = Ship(c->id)) info = *s;
		else info.id = c->id, info.name = c->name;
		const auto kinds = FieldKinds(info, true);
		if (a_key == kBack) {
			m_field = -1;
			m_host.Sound("move");
			Redraw();
			return 1;
		}
		if (a_key == kUp || a_key == kDown) {
			const int n = int(kinds.size());
			m_field = std::clamp(m_field + (a_key == kDown ? 1 : -1), 0, n - 1);
			m_host.Sound("move");
			Redraw();
			return 1;
		}
		m_fleetField = m_field;  // the same handler as the fleet page
		const int r = ShipFieldKey(info, a_key, true);
		m_field = m_fleetField;
		return r;
	}

	// ---- commands ----

	void App::NotSetUp(Cmd a_cmd)
	{
		m_host.Sound("back");
		m_host.Dialog("info", T("Noch nicht eingerichtet", "Not set up yet"),
			T("Für diesen Befehl steht noch kein Eintrag in Data\\SFSE\\Plugins\\StarPhoneFleetLink.ini (Abschnitt [commands], Schlüssel ",
				"There is no entry for this command in Data\\SFSE\\Plugins\\StarPhoneFleetLink.ini yet (section [commands], key ") +
				CmdKey(a_cmd) + T("). Dort die Funktion von Fleet Commander eintragen.", "). Put the function of Fleet Commander there."),
			"OK", "");
	}

	bool App::RunLines(const std::vector<std::string>& a_lines)
	{
		std::vector<std::string> ready;
		for (const auto& l : a_lines) {
			std::string r = Config::Resolve(
				l, [this](const std::string& a_edid, uint32_t& a_id) { return m_host.FormId(a_edid, a_id); },
				[this](const std::string& a_edid, float& a_v) { return m_host.GlobalValue(a_edid, a_v); });
			if (r.empty()) {
				m_host.Log("cannot run (a quest is missing): " + l);
				m_host.Sound("back");
				m_host.Dialog("info", T("Befehl nicht möglich", "Command not possible"),
					T("Eine Quest dafür fehlt. Ist Fleet Commander installiert? Die Zeile steht in "
					  "Data\\SFSE\\Plugins\\StarPhoneFleetLink.ini.",
						"A quest it needs is missing. Is Fleet Commander installed? The line is in "
						"Data\\SFSE\\Plugins\\StarPhoneFleetLink.ini."),
					"OK", "");
				return false;
			}
			ready.push_back(std::move(r));
		}
		for (const auto& r : ready) m_host.Console(r);
		return true;
	}

	bool App::Run(Cmd a_cmd, const Config::Args& a_args)
	{
		const auto lines = m_config.Lines(a_cmd, a_args);
		if (lines.empty()) {
			NotSetUp(a_cmd);
			return false;
		}
		return RunLines(lines);
	}

	// ---- menus ----

	Menu App::MenuScene() const
	{
		Menu m;
		m.open = m_menu.open;
		m.title = m_menu.title;
		m.note = m_menu.note;
		m.red = m_menu.red;
		m.sel = m_menu.sel;
		for (const auto& it : m_menu.items) m.items.push_back(it.button);
		return m;
	}

	int App::MenuKey(int a_key)
	{
		const int n = int(m_menu.items.size());
		switch (a_key) {
		case kUp:
			if (n) m_menu.sel = (m_menu.sel + n - 1) % n;
			break;
		case kDown:
			if (n) m_menu.sel = (m_menu.sel + 1) % n;
			break;
		case kLeft:
		case kRight: return 1;
		case kEnter: {
			if (m_menu.sel < 0 || m_menu.sel >= n) return 1;
			const MenuItem it = m_menu.items[std::size_t(m_menu.sel)];
			if (!it.button.enabled) {
				m_host.Sound("back");
				return 1;
			}
			RunAct(it);
			Redraw();
			return 1;
		}
		case kBack: m_menu.open = false; break;
		default: return 0;
		}
		m_host.Sound("move");
		Redraw();
		return 1;
	}

	void App::RunAct(const MenuItem& a_item)
	{
		switch (a_item.act) {
		case Act::kAttackAll: {
			// every escort; one line set per ship
			if (!m_config.Has(Cmd::kAttack)) {
				NotSetUp(Cmd::kAttack);
				return;
			}
			Provoke(a_item.other);
			bool ok = true;
			for (const auto* e : Escorts()) {
				Config::Args a;
				a.id = e->id, a.target = a_item.other;
				ok = RunLines(m_config.Lines(Cmd::kAttack, a)) && ok;
				if (!ok) return;
				m_orders[e->id] = a_item.other;
				m_engage[e->id] = 0, m_reengage[e->id] = 0;
			}
			m_hostile.insert(a_item.other);
			MarkCombat();
			m_host.Log("attack order: whole fleet on " + Hex8(a_item.other));
			m_host.Sound("ok");
			m_menu.open = false;
			return;
		}
		case Act::kAttack: {
			Config::Args a;
			a.id = a_item.id, a.target = a_item.other;
			Provoke(a_item.other);
			if (!Run(Cmd::kAttack, a)) return;
			m_orders[a_item.id] = a_item.other;
			m_engage[a_item.id] = 0, m_reengage[a_item.id] = 0;
			m_hostile.insert(a_item.other);
			MarkCombat();
			m_host.Log("attack order: " + Hex8(a_item.id) + " on " + Hex8(a_item.other));
			m_host.Sound("ok");
			m_menu.open = false;
			return;
		}
		case Act::kAssign:
		case Act::kUnassign:
		case Act::kPilot: {
			Config::Args a;
			a.id = a_item.id, a.ship = a_item.other;
			m_switch.crew.erase(a.id);  // moved by the player: no longer put back after a home ship switch
			m_roster.erase(a.id);       // nor after a refit: their new place counts once the game shows it
			Cmd cmd = a_item.act == Act::kAssign ? Cmd::kAssign : a_item.act == Act::kUnassign ? Cmd::kUnassign : Cmd::kPilot;
			if (const CrewMember* m = Member(a.id)) {
				const uint32_t from = m->ship, to = a_item.act == Act::kUnassign ? 0 : a.ship;
				if (from != to)
					if (const std::string why = TransferLock(from, to); !why.empty()) {
						m_host.Log("transfer refused: " + Hex8(a.id) + " " + Hex8(from) + " -> " + Hex8(to));
						m_host.Sound("back");
						return;
					}
			}
			// stationed with Piloting on a ship without a pilot: the pilot (Fleet Commander boards them as crew too)
			if (cmd == Cmd::kAssign)
				if (const ShipInfo* sh = Ship(a.ship); sh && !sh->home && !sh->pilot && m_config.Has(Cmd::kPilot))
					if (const CrewMember* m = Member(a.id); m && m->CanPilot()) cmd = Cmd::kPilot;
			// ships waiting for the start: Fleet Commander does not know them yet, so their crew is only kept for then
			// (it shows aboard at once). Whoever moves elsewhere leaves the waiting ship's list
			{
				const ShipInfo* target = Ship(a.ship);
				const bool      toWaiting = target && target->waiting && cmd != Cmd::kUnassign;
				bool            wasWaiting = false;
				for (const auto& s : m_ships)
					if (s.waiting && !(toWaiting && s.id == a.ship))
						if (auto it = m_regulars.find(s.id); it != m_regulars.end()) {
							auto& r = it->second;
							const auto n = r.crew.size();
							std::erase(r.crew, a.id);
							bool hit = r.crew.size() != n;
							if (r.pilot == a.id) r.pilot = 0, hit = true, NotePilot(a.id, 0);
							if (hit) Stamp("regulars", s.id), wasWaiting = true;
						}
				if (toWaiting) {
					auto& r = m_regulars[target->id];
					std::erase(r.crew, a.id);
					if (cmd == Cmd::kPilot) {
						if (r.pilot && r.pilot != a.id) r.crew.push_back(r.pilot);  // the old pilot stays aboard as crew
						r.pilot = a.id;
						std::erase(r.crew, a.id);
						NotePilot(a.id, target->id);
					} else if (r.pilot != a.id)
						r.crew.push_back(a.id);
					Stamp("regulars", target->id);
					m_host.Log("queue: " + Hex8(a.id) + (cmd == Cmd::kPilot ? " flies " : " goes aboard ") + target->name + " once it is in the fleet");
				}
				if (toWaiting || wasWaiting) {
					SaveCharacter();
					// only Fleet Link knew: nothing for the game (they were never moved there)
					if (toWaiting || cmd == Cmd::kUnassign) {
						m_host.Sound("ok");
						m_menu.open = false;
						Refresh(true);
						return;
					}
				}
			}
			// off the home ship or a parked ship: the game's own UnassignCrew (the game then handles them as its crew menu does)
			if (cmd == Cmd::kUnassign && m_config.Has(Cmd::kUnstation))
				if (const ShipInfo* sh = Ship(a.ship); sh && (sh->home || !sh->fleet) && !sh->waiting) {
					if (!Run(Cmd::kUnstation, a)) return;
					NotePilot(a.id, 0);
					AddBusy(Cmd::kUnassign, a.id, a.ship);
					m_host.Log("unstation: " + Hex8(a.id) + " off " + sh->name);
					m_host.Sound("ok");
					m_menu.open = false;
					Refresh(true);
					return;
				}
			// the home ship or a parked ship (not in the fleet): the game's own assignment, no Fleet Commander. Crew of a
			// parked ship goes to where it comes from (else it would stand on the home ship, as if twice there)
			if (cmd == Cmd::kAssign && m_config.Has(Cmd::kStation))
				if (const ShipInfo* sh = Ship(a.ship); sh && (sh->home || !sh->fleet) && !sh->waiting) {
					if (!Station(a.id, a.ship, !sh->home)) return;
					AddBusy(Cmd::kAssign, a.id, a.ship);
					m_host.Sound("ok");
					m_menu.open = false;
					Refresh(true);
					return;
				}
			if (!Run(cmd, a)) return;
			NotePilot(a.id, cmd == Cmd::kPilot ? a.ship : 0);
			// pilot of a parked ship (not in the fleet): Fleet Commander only notes the seat, they would stay aboard the
			// home ship. The game's own assignment too, and off to where they come from (0.1.95: Andromeda Kepler stayed)
			if (cmd == Cmd::kPilot && m_config.Has(Cmd::kStation))
				if (const ShipInfo* sh = Ship(a.ship); sh && !sh->home && !sh->fleet && !sh->waiting) Station(a.id, a.ship, true);
			AddBusy(cmd, a.id, a.ship);
			// a new pilot on an escort that is not around: bring it over
			if (cmd == Cmd::kPilot)
				if (const ShipInfo* sh = Ship(a.ship); sh && sh->fleet && !sh->home && sh->distance < 0) {
					m_summon = sh->id;
					m_host.SetTimer("summon", 3000, false);
				}
			m_host.Sound("ok");
			m_menu.open = false;
			Refresh(true);
			return;
		}
		case Act::kInventory: {
			Config::Args a;
			a.id = a_item.id;
			if (!Run(Cmd::kInventory, a)) return;
			m_host.Sound("ok");
			m_menu.open = false;
			return;
		}
		case Act::kSkills:
			m_menu.open = false;
			m_skills = true;
			m_skillsId = a_item.id;
			m_host.Sound("move");
			return;
		case Act::kFire: {
			const CrewMember* m = Member(a_item.id);
			if (!m_config.Has(Cmd::kFire)) {
				NotSetUp(Cmd::kFire);
				return;
			}
			m_pending = a_item.id;
			m_host.Dialog("fire", T("Crewmitglied feuern?", "Fire crew member?"),
				(m ? m->name : std::string("?")) + T(" verlässt deine Crew.", " leaves your crew."), T("Feuern", "Fire"), T("Abbrechen", "Cancel"));
			return;
		}
		default: return;
		}
	}

	// ---- ships ----

	// crew moves only where it can walk over (Michael's rules): crew of the active fleet and of the home ship only while
	// landed or docked at a station; docked with an escort, only between the home ship and that escort. Ships out of
	// the fleet: always (nobody is aboard them)
	std::string App::TransferLock(uint32_t a_from, uint32_t a_to) const
	{
		const ShipInfo* from = a_from ? Ship(a_from) : nullptr;
		const ShipInfo* to = a_to ? Ship(a_to) : nullptr;
		auto active = [](const ShipInfo* s) { return s && !s->home && s->fleet && !s->waiting; };
		auto home = [](const ShipInfo* s) { return s && s->home; };
		const ShipInfo* dockedWith = m_space.docked && m_space.dockedWith ? Ship(m_space.dockedWith) : nullptr;
		const bool      atEscort = m_space.docked && active(dockedWith);
		if (m_space.landed || (m_space.docked && !atEscort)) return {};
		if (atEscort && ((home(from) && to == dockedWith) || (home(to) && from == dockedWith))) return {};
		if (active(from) || active(to)) return T("Crew-Transfer für die aktive Flotte im All nicht möglich.", "No crew transfer for the active fleet in space.");
		if (home(from) || home(to))
			return T("Crew-Transfer für das Heimatschiff nur gelandet oder an einer Station angedockt möglich.",
				"Crew transfer for the home ship only while landed or docked at a station.");
		return {};
	}

	std::vector<const ShipInfo*> App::FleetShips() const
	{
		std::vector<const ShipInfo*> out;
		for (const auto& s : m_ships)
			if (s.home) out.push_back(&s);
		// then ready to fly first (a pilot), then ships with crew, then the active fleet before the rest
		std::vector<const ShipInfo*> rest;
		for (const auto& s : m_ships)
			if (!s.home) rest.push_back(&s);
		auto rank = [this](const ShipInfo* a_s) {
			bool crew = false;
			for (const auto& m : m_crew) crew = crew || (!m.dead && m.ship == a_s->id);
			return (a_s->pilot ? 4 : 0) + (crew ? 2 : 0) + (a_s->fleet ? 1 : 0);
		};
		std::stable_sort(rest.begin(), rest.end(), [&](const ShipInfo* a, const ShipInfo* b) { return rank(a) > rank(b); });
		out.insert(out.end(), rest.begin(), rest.end());
		return out;
	}

	// 0 distance, 1 directive, 2 inventory, 3 GRV jump (the map only), 5 the picture (the fleet page only: first,
	// above the bars, not a field of its own)
	std::vector<int> App::FieldKinds(const ShipInfo& a_ship, bool a_map) const
	{
		// (the ship inventory (2) is left out: ships are no actors, and no known way opens another ship's cargo)
		if (a_map) return a_ship.home ? std::vector<int>{} : std::vector<int>{ 0, 1, 3 };
		// 6 out of the active fleet, 7 into it
		if (a_ship.home) return { 5 };
		if (a_ship.waiting) return { 5, 6 };
		if (!a_ship.fleet) return m_config.Has(Cmd::kFleetAdd) ? std::vector<int>{ 5, 7 } : std::vector<int>{ 5 };
		return { 5, 0, 1, 6 };
	}

	std::vector<Field> App::ShipFields(const ShipInfo& a_ship, bool a_map) const
	{
		std::vector<Field> out;
		for (const int k : FieldKinds(a_ship, a_map)) {
			if (k == 5) continue;
			Field f;
			switch (k) {
			case 0:
				f.label = T("DISTANZ", "DISTANCE");
				f.value = Meters(float(DistanceOf(a_ship.id)), German());
				break;
			case 1: {
				const Directive d = DirectiveOf(a_ship.id);
				f.label = T("DIREKTIVE", "DIRECTIVE");
				f.value = DirectiveName(d);
				f.color = DirectiveColor(d);
				break;
			}
			case 2:
				f.value = T("Inventar", "Inventory");
				f.button = true;
				break;
			case 6:
				f.value = T("Aus der Flotte entfernen", "Remove from the fleet");
				f.button = true;
				f.danger = true;
				break;
			case 7:
				f.value = T("Zur Flotte hinzufügen", "Add to the fleet");
				f.button = true;
				break;
			default:
				f.value = T("GRV Sprung", "GRV Jump");
				f.button = true;
				f.danger = true;
			}
			out.push_back(f);
		}
		return out;
	}

	int App::ShipFieldKey(const ShipInfo& a_ship, int a_key, bool a_map)
	{
		const auto kinds = FieldKinds(a_ship, a_map);
		if (m_fleetField < 0 || m_fleetField >= int(kinds.size())) return 1;
		const int kind = kinds[std::size_t(m_fleetField)];
		Config::Args a;
		a.id = a_ship.id;
		if ((a_key == kLeft || a_key == kRight) && kind == 0) {
			constexpr int n = int(std::size(kDistances));
			const int     cur = DistanceStep(DistanceOf(a_ship.id));
			const int     at = std::clamp(cur + (a_key == kRight ? 1 : -1), 0, n - 1);
			if (at == cur) return 1;
			a.value = kDistances[at];
			a.step = at;
			if (!Run(Cmd::kDistance, a)) return 1;
			m_distance[a_ship.id] = a.value;
			Stamp("distance", a_ship.id);
			SaveCharacter();
			m_host.Sound("move");
			Redraw();
			return 1;
		}
		if ((a_key == kLeft || a_key == kRight) && kind == 1) {
			int d = int(DirectiveOf(a_ship.id));
			d = d == int(Directive::kUnknown) ? (a_key == kRight ? 0 : 2) : (d + (a_key == kRight ? 1 : 2)) % 3;
			a.value = d;
			if (!Run(Cmd::kDirective, a)) return 1;
			// Fleet Commander has one directive for the whole fleet
			m_directive[a_ship.id] = d;
			Stamp("directive", a_ship.id);
			for (const auto& s : m_ships)
				if (s.fleet && !s.home) {
					m_directive[s.id] = d;
					Stamp("directive", s.id);
				}
			SaveCharacter();
			m_host.Sound("move");
			Redraw();
			return 1;
		}
		if (a_key == kEnter && kind == 2) {
			if (Run(Cmd::kInventory, a)) m_host.Sound("ok");
			return 1;
		}
		if (a_key == kEnter && kind == 5) {
			OpenPicker(a_ship);
			return 1;
		}
		if (a_key == kEnter && (kind == 6 || kind == 7)) {
			const Cmd cmd = kind == 6 ? Cmd::kFleetRemove : Cmd::kFleetAdd;
			if (!m_config.Has(cmd)) {
				NotSetUp(cmd);
				return 1;
			}
			m_pending = a_ship.id;
			if (kind == 6 && a_ship.waiting)
				m_host.Dialog("fleet_remove", T("Nicht mehr vormerken?", "No longer waiting?"),
					a_ship.name + T(" wartet auf den Start ins All. Es bleibt dann außerhalb der Flotte.", " waits for the start into space. It then stays out of the fleet."),
					T("Entfernen", "Remove"), T("Abbrechen", "Cancel"));
			else if (kind == 6)
				m_host.Dialog("fleet_remove", T("Aus der Flotte entfernen?", "Remove from the fleet?"),
					a_ship.name + T(" verlässt die aktive Flotte. Die Crew bleibt dem Schiff zugeteilt, wartet aber auf deinem Heimatschiff, bis es wieder in der Flotte ist (so macht es Fleet Commander).",
									" leaves the active fleet. The crew stays assigned to it but waits on your home ship until it is back in the fleet (Fleet Commander's way)."),
					T("Entfernen", "Remove"), T("Abbrechen", "Cancel"));
			else {
				const auto it = m_regulars.find(a_ship.id);
				bool       has = it != m_regulars.end() && (it->second.pilot || !it->second.crew.empty());
				if (it == m_regulars.end()) {
					has = a_ship.pilot != 0;
					for (const auto& m : m_crew)
						if (!m.dead && m.ship == a_ship.id) has = true;
				}
				m_host.Dialog("fleet_add", T("Zur Flotte hinzufügen?", "Add to the fleet?"),
					a_ship.name + T(" kommt in die aktive Flotte. Fleet Commander nimmt dabei die jetzige Crew vom Schiff.", " joins the active fleet. Fleet Commander takes the current crew off the ship.") +
						(has ? T(" Danach setzt Fleet Link die Stammcrew wieder ein.", " Fleet Link then puts the regular crew back aboard.") : std::string()) +
						(m_space.inSpace ? std::string() : T(" Du bist am Boden: Das Schiff wird vorgemerkt und kommt erst nach dem Start ins All in die Flotte.",
																" You are on the ground: the ship waits and joins the fleet once you are in space.")),
					T("Hinzufügen", "Add"), T("Abbrechen", "Cancel"));
			}
			return 1;
		}
		if (a_key == kEnter && kind == 3) {
			if (!m_config.Has(Cmd::kJump)) {
				NotSetUp(Cmd::kJump);
				return 1;
			}
			m_pending = a_ship.id;
			m_host.Dialog("jump", T("GRV Sprung?", "GRV jump?"),
				a_ship.name + T(" springt aus dem System und verlässt den Kampf.", " jumps out of the system and leaves the fight."), T("Springen", "Jump"),
				T("Abbrechen", "Cancel"));
			return 1;
		}
		return 1;
	}

	// ---- ship pictures ----

	void App::ParsePhotos(const std::string& a_json)
	{
		m_photos.clear();
		const auto j = nlohmann::json::parse(a_json, nullptr, false);
		if (!j.is_discarded()) CollectPaths(j, m_photos);
		m_host.Log("photos: " + std::to_string(m_photos.size()) + (m_photos.empty() ? std::string() : " (first: " + m_photos.front() + ")") +
				   (m_photos.empty() ? " answer: " + a_json.substr(0, 300) : std::string()));
	}

	const Image* App::Picture(const std::string& a_path, bool a_thumb)
	{
		auto&             cache = a_thumb ? m_thumbs : m_images;
		const std::string key = (a_thumb ? "t:" : "p:") + a_path;
		if (const auto it = cache.find(a_path); it != cache.end()) return it->second.Empty() ? nullptr : &it->second;
		if (m_loading.count(key)) return nullptr;
		// read and scale on the worker (a screenshot takes a moment), then show it
		m_loading.insert(key);
		const int w = a_thumb ? 320 : 960, h = a_thumb ? 180 : 540;
		m_host.Post([this, a_path, a_thumb, key, w, h]() -> std::function<void()> {
			Image img;
			if (const auto bytes = ReadFile(PathFromUtf8(a_path), 64u << 20); !bytes || !DecodeFit(*bytes, w, h, img)) img = {};
			return [this, a_path, a_thumb, key, img]() {
				(a_thumb ? m_thumbs : m_images)[a_path] = img;
				m_loading.erase(key);
				if (img.Empty()) m_host.Log("picture cannot be read: " + a_path);
				Redraw();
			};
		});
		// a host that runs jobs at once (the tests) has it already
		if (const auto it = cache.find(a_path); it != cache.end()) return it->second.Empty() ? nullptr : &it->second;
		return nullptr;
	}

	void App::OpenPicker(const ShipInfo& a_ship)
	{
		m_host.Fetch("photos", "photos");  // the newest list (answers as kFetch)
		m_pick = true;
		m_pickLarge = false;
		m_pickShip = a_ship.id;
		m_pickSel = 0;
		if (const auto it = m_picture.find(a_ship.id); it != m_picture.end()) {
			const auto at = std::find(m_photos.begin(), m_photos.end(), it->second);
			if (at != m_photos.end()) m_pickSel = int(at - m_photos.begin()) + 1;  // 0 is "no picture"
		}
		m_host.Sound("move");
		Redraw();
	}

	int App::PickerKey(int a_key)
	{
		const int photos = int(m_photos.size());
		if (m_pickLarge) {
			// one picture large: left / right through the photos, Enter takes it, Back to the album
			switch (a_key) {
			case kLeft:
			case kRight:
				if (photos) m_pickSel = (m_pickSel - 1 + (a_key == kRight ? 1 : photos - 1)) % photos + 1;
				break;
			case kEnter:
				if (m_pickSel >= 1 && m_pickSel <= photos) m_picture[m_pickShip] = m_photos[std::size_t(m_pickSel - 1)];
				SaveCharacter();
				m_pick = m_pickLarge = false;
				m_host.Sound("ok");
				Redraw();
				return 1;
			case kBack: m_pickLarge = false; break;
			case kUp:
			case kDown: return 1;
			default: return 0;
			}
			m_host.Sound("move");
			Redraw();
			return 1;
		}
		// the album: "no picture" first, then the photos
		const int n = photos + 1, cols = 4;
		switch (a_key) {
		case kLeft: m_pickSel = std::max(0, m_pickSel - 1); break;
		case kRight: m_pickSel = std::min(n - 1, m_pickSel + 1); break;
		case kUp:
			if (m_pickSel >= cols) m_pickSel -= cols;
			break;
		case kDown: m_pickSel = std::min(n - 1, m_pickSel + cols); break;
		case kEnter:
			if (m_pickSel > 0) {
				m_pickLarge = true;
				break;
			}
			m_picture.erase(m_pickShip);
			SaveCharacter();
			m_pick = false;
			m_host.Sound("ok");
			Redraw();
			return 1;
		case kBack: m_pick = false; break;
		default: return 0;
		}
		m_host.Sound("move");
		Redraw();
		return 1;
	}

	// the regular crew of a ship that came back into the fleet: aboard again, the pilot in the seat. Who is on
	// another ship now, gone or fired stays where they are; the phone says who is missing.
	void App::RestoreRegulars()
	{
		const uint32_t ship = m_restore;
		m_restore = 0;
		const auto it = m_regulars.find(ship);
		if (!ship || it == m_regulars.end()) return;
		Refresh(true);
		const ShipInfo* sh = Ship(ship);
		if (!sh) return;
		std::vector<std::string> missing;
		int                      aboard = 0;
		// out of the fleet now: the crew stays assigned to the parked ship (the game's own assignment) and goes to where
		// it comes from, instead of standing on the home ship
		const bool               parked = !sh->fleet && !sh->home && !sh->waiting && m_config.Has(Cmd::kStation);
		auto                     free = [&](uint32_t a_id) -> const CrewMember* {
			const CrewMember* m = Member(a_id);
			if (!m || m->dead) {
				missing.push_back(m ? m->name : Hex8(a_id));
				return nullptr;
			}
			if (m->ship && m->ship != ship) {
				const ShipInfo* other = Ship(m->ship);
				missing.push_back(m->name + T(" (auf ", " (on ") + (other ? other->name : std::string("?")) + ")");
				return nullptr;
			}
			return m;
		};
		for (const auto id : it->second.crew) {
			const CrewMember* m = free(id);
			if (!m) continue;
			if (sh->crewMax >= 0 && aboard >= sh->crewMax - (it->second.pilot ? 1 : 0)) {
				missing.push_back(m->name + T(" (kein Platz)", " (no room)"));
				continue;
			}
			Config::Args a;
			a.id = id, a.ship = ship;
			// parked: always (the lists may still show them aboard while Fleet Commander's change settles; the same
			// assignment again does no harm)
			if (parked) {
				if (Station(id, ship, true)) ++aboard;
			}
			// into the fleet: always through Fleet Commander, also when the lists still show them aboard. Adding the ship
			// takes its crew off (0.1.97: four of the Hammerhead's crew on no ship right after, the lists still had them
			// aboard two seconds later, and the escort flew with its pilot only)
			else if (Run(Cmd::kAssign, a)) ++aboard, AddBusy(Cmd::kAssign, id, ship);
		}
		if (const uint32_t p = it->second.pilot)
			if (parked) {
				// no one flies a parked ship: aboard as crew; Fleet Link keeps them as its pilot for the next time in the fleet
				if (free(p) && Station(p, ship, true)) NotePilot(p, ship);
			} else if (free(p)) {
				Config::Args a;
				a.id = p, a.ship = ship;
				if (Run(Cmd::kPilot, a)) {
					NotePilot(p, ship);
					AddBusy(Cmd::kPilot, p, ship);
				}
			}
		m_host.Log("regular crew of " + sh->name + ": " + std::to_string(aboard) + " aboard, " + std::to_string(missing.size()) + " missing");
		// Fleet Commander brings escorts that have a pilot with the next jump; this brings it now
		if (it->second.pilot && sh->distance < 0) {
			m_summon = ship;
			m_host.SetTimer("summon", 3000, false);
		}
		if (!missing.empty()) {
			std::string list;
			for (const auto& n : missing) list += (list.empty() ? "" : ", ") + n;
			m_host.Dialog("info", T("Stammcrew", "Regular crew"), sh->name + T(": nicht wieder an Bord: ", ": not back aboard: ") + list, "OK", "");
		}
		Refresh(true);
		if (m_shown) Redraw();
	}

	int App::FleetKey(int a_key)
	{
		const auto ships = FleetShips();
		if (ships.empty()) {
			if (a_key == kBack) {
				m_view = View::kHome;
				Redraw();
			}
			return 1;
		}
		m_fleetSel = std::clamp(m_fleetSel, 0, int(ships.size()) - 1);
		const ShipInfo& ship = *ships[std::size_t(m_fleetSel)];
		if (m_pick) return PickerKey(a_key);
		const int       fields = int(FieldKinds(ship, false).size());
		if (m_fleetField >= 0) {
			// left from the picture goes back to the list (on distance / directive left / right change the value)
			if (a_key == kBack || (a_key == kLeft && m_fleetField == 0)) m_fleetField = -1;
			else if (a_key == kUp || a_key == kDown) m_fleetField = std::clamp(m_fleetField + (a_key == kDown ? 1 : -1), 0, fields - 1);
			else return ShipFieldKey(ship, a_key, false);
			m_host.Sound("move");
			Redraw();
			return 1;
		}
		switch (a_key) {
		case kUp: m_fleetSel = (m_fleetSel + int(ships.size()) - 1) % int(ships.size()); break;
		case kDown: m_fleetSel = (m_fleetSel + 1) % int(ships.size()); break;
		case kEnter:
		case kRight: m_fleetField = 0; break;
		case kLeft: return 1;
		case kBack: m_view = View::kHome; break;
		default: return 0;
		}
		m_host.Sound("move");
		Redraw();
		return 1;
	}

	// ---- the crew board ----

	const CrewMember* App::Member(uint32_t a_id) const
	{
		for (const auto& m : m_crew)
			if (m.id == a_id) return &m;
		return nullptr;
	}

	std::string App::RoleName(Role a_role, bool a_short) const
	{
		switch (a_role) {
		case Role::kPilot: return a_short ? "PIL" : T("PILOTEN", "PILOTS");
		case Role::kWeapons: return a_short ? T("WAF", "WPN") : T("WAFFEN", "WEAPONS");
		case Role::kShields: return a_short ? T("SCH", "SHD") : T("SCHILDE", "SHIELDS");
		case Role::kTech: return a_short ? T("TEC", "ENG") : T("TECHNIK", "ENGINEERING");
		default: return a_short ? "" : T("WEITERE", "OTHERS");
		}
	}

	std::string App::SkillLine(const CrewMember& a_m, bool a_pilot) const
	{
		// the best ship skill with its rank (a pilot: piloting; a station's role before leadership), then how many more
		const Skill* best = nullptr;
		int          more = 0;
		auto         score = [a_pilot](const Skill& s) { return s.rank * 10 + (s.role != Role::kOther ? 100 : 0) + (a_pilot && s.role == Role::kPilot ? 1000 : 0); };
		for (const auto& s : a_m.skills) {
			bool ship = false;
			RoleOf(s.name, &ship);
			if (!ship) continue;
			if (!best || score(s) > score(*best)) {
				if (best) ++more;
				best = &s;
			} else ++more;
		}
		if (!best) return a_m.skills.empty() ? T("Keine Schiffsfähigkeit", "No ship skill") : a_m.skills.front().name;
		std::string out = best->name + " " + std::to_string(best->rank);
		if (more) out += "  +" + std::to_string(more);
		return out;
	}

	std::vector<App::BoardColumn> App::BoardColumns() const
	{
		auto byRole = [this](std::vector<const CrewMember*>& a_list) {
			std::stable_sort(a_list.begin(), a_list.end(), [](const CrewMember* a, const CrewMember* b) {
				const int ra = int(a->MainRole()), rb = int(b->MainRole());
				return ra != rb ? ra < rb : a->name < b->name;
			});
		};
		std::vector<BoardColumn> out;
		BoardColumn free;
		std::vector<const CrewMember*> list;
		for (const auto& m : m_crew)
			if (!m.dead && !m.ship) list.push_back(&m);
		byRole(list);
		// unassigned first, then the crew on outposts (by outpost)
		std::stable_sort(list.begin(), list.end(), [](const CrewMember* a, const CrewMember* b) {
			if (a->outpost != b->outpost) return !a->outpost;
			return a->outpost && a->where < b->where;
		});
		for (const auto* m : list) free.cards.push_back({ BoardCard::kCrew, m->id });
		out.push_back(free);
		for (const auto* s : FleetShips()) {
			BoardColumn col;
			col.ship = s->id;
			if (!s->home && !s->pilot) col.cards.push_back({ BoardCard::kNeedPilot, 0 });
			std::vector<const CrewMember*> on;
			for (const auto& m : m_crew)
				if (!m.dead && m.ship == s->id) on.push_back(&m);
			byRole(on);
			// the pilot first
			std::stable_partition(on.begin(), on.end(), [s](const CrewMember* m) { return s->pilot && m->id == s->pilot; });
			for (const auto* m : on) col.cards.push_back({ BoardCard::kCrew, m->id });
			if (s->crewMax < 0 || int(on.size()) < s->crewMax) col.cards.push_back({ BoardCard::kAdd, 0 });
			else col.cards.push_back({ BoardCard::kFull, 0 });
			out.push_back(col);
		}
		return out;
	}

	void App::OpenCardMenu(const BoardColumn& a_col, const BoardCard& a_card)
	{
		m_menu = {};
		const ShipInfo* ship = a_col.ship ? Ship(a_col.ship) : nullptr;
		auto            add = [&](const std::string& a_label, Act a_act, uint32_t a_id, uint32_t a_other, bool a_danger = false) {
            if (int(m_menu.items.size()) >= kMaxMenuItems) return;
            MenuItem it;
            it.button.label = a_label;
            it.button.danger = a_danger;
            it.act = a_act;
            it.id = a_id;
            it.other = a_other;
            m_menu.items.push_back(it);
		};
		switch (a_card.kind) {
		case BoardCard::kCrew: {
			const CrewMember* m = Member(a_card.id);
			if (!m) return;
			m_menu.title = Upper(m->name);
			const uint32_t    from = ship ? ship->id : m->ship;
			const std::string off = TransferLock(from, 0);
			auto              lock = [&](const std::string& a_why) {
                if (a_why.empty()) return;
                m_menu.items.back().button.enabled = false;
                if (m_menu.note.empty()) m_menu.note = a_why;
			};
			if (ship) {
				add(T("Vom Schiff nehmen", "Take off the ship"), Act::kUnassign, m->id, ship->id);
				lock(off);
				// the seat on the same ship: no transfer
				if (!ship->home && ship->pilot != m->id && m->CanPilot() && m_config.Has(Cmd::kPilot)) add(T("Als Pilot einsetzen", "Make pilot"), Act::kPilot, m->id, ship->id);
			}
			add(T("Fähigkeiten", "Skills"), Act::kSkills, m->id, 0);
			add(T("Inventar", "Inventory"), Act::kInventory, m->id, 0);
			m_menu.items.back().button.glyph = Glyph::kInventory;
			m_menu.items.back().button.glyphColor = Rgb{ 236, 236, 230 };
			// every ship of the player's (the list scrolls); the active fleet first, with its crew count
			for (const auto* s : FleetShips())
				if (!ship || s->id != ship->id) {
					add((ship ? T("Versetzen: ", "Move to: ") : T("Stationieren: ", "Station on: ")) + s->name, Act::kAssign, m->id, s->id);
					int aboard = 0;
					for (const auto& c : m_crew) aboard += !c.dead && c.ship == s->id;
					m_menu.items.back().button.right = std::to_string(aboard) + "/" + std::to_string(std::max(aboard, s->crewMax));
					if (s->crewMax > 0 && aboard >= s->crewMax) m_menu.items.back().button.enabled = false;
					if (const std::string why = TransferLock(from, s->id); !why.empty()) {
						lock(why);
						m_menu.items.back().button.right = T("gesperrt", "locked");
					}
				}
			if (m_config.Has(Cmd::kFire)) {
				add(T("Feuern", "Fire"), Act::kFire, m->id, 0, true);
				lock(off);
			}
			break;
		}
		case BoardCard::kAdd: {
			if (!ship) return;
			m_menu.title = Upper(ship->name) + T(": CREW STATIONIEREN", ": STATION CREW");
			if (const std::string why = TransferLock(0, ship->id); !why.empty()) {
				add(T("Gesperrt", "Locked"), Act::kNone, 0, 0);
				m_menu.items.back().button.enabled = false;
				m_menu.note = why;
				break;
			}
			for (const auto& m : m_crew)
				if (!m.dead && !m.ship) add(m.name, Act::kAssign, m.id, ship->id);
			if (m_menu.items.empty()) {
				add(T("Keine freie Crew", "No free crew"), Act::kNone, 0, 0);
				m_menu.items.back().button.enabled = false;
			}
			break;
		}
		case BoardCard::kNeedPilot: {
			if (!ship) return;
			m_menu.title = Upper(ship->name) + T(": PILOT EINSETZEN", ": ASSIGN PILOT");
			for (const auto& m : m_crew)
				if (!m.dead && m.CanPilot()) {
					add(m.name, Act::kPilot, m.id, ship->id);
					if (const ShipInfo* on = Ship(m.ship)) m_menu.items.back().button.right = on->name;
					if (m.ship != ship->id)
						if (const std::string why = TransferLock(m.ship, ship->id); !why.empty()) {
							m_menu.items.back().button.enabled = false;
							if (m_menu.note.empty()) m_menu.note = why;
						}
				}
			if (m_menu.items.empty()) {
				add(T("Niemand mit Steuerung", "Nobody with Piloting"), Act::kNone, 0, 0);
				m_menu.items.back().button.enabled = false;
			}
			break;
		}
		default: return;
		}
		m_menu.open = true;
	}

	int App::BoardKey(int a_key)
	{
		if (m_skills) {
			if (a_key == kBack || a_key == kEnter) {
				m_skills = false;
				m_host.Sound("move");
				Redraw();
			}
			return 1;
		}
		if (m_menu.open) return MenuKey(a_key);
		const auto cols = BoardColumns();
		if (cols.empty()) return 1;
		m_col = std::clamp(m_col, 0, int(cols.size()) - 1);
		auto clampCard = [&]() {
			const int n = int(cols[std::size_t(m_col)].cards.size());
			m_card = n ? std::clamp(m_card, 0, n - 1) : 0;
		};
		switch (a_key) {
		case kLeft:
		case kRight: {
			const int n = int(cols.size());
			m_col = std::clamp(m_col + (a_key == kRight ? 1 : -1), 0, n - 1);
			clampCard();
			// the ship columns scroll; the crew column stays
			int w = 0, h = 0;
			m_host.CanvasSize(w, h);
			const float ref = w > h ? std::min(float(h) * 1.07f, float(w) * 737.0f / 775.0f) : float(std::min(w, h));
			const float s = ref / 737.0f, pad = ref * 0.05f, gap = 8 * s;
			const float colW = std::max(130 * s, (float(w) - 2 * pad - gap * 3) / 3.5f);
			const int   fit = std::max(1, int((float(w) - 2 * pad - colW - gap) / (colW + gap)));
			const int was = m_first;
			if (m_col >= 1) {
				if (m_col - 1 < m_first) m_first = m_col - 1;
				if (m_col - 1 >= m_first + fit) m_first = m_col - fit;
			}
			// a soft slide to the new columns
			if (m_first != was) {
				if (!m_sliding) m_scroll = float(was);
				m_sliding = true;
				m_host.SetTimer("slide", 30, true);
			}
			break;
		}
		case kUp:
		case kDown: {
			const int n = int(cols[std::size_t(m_col)].cards.size());
			if (!n) return 1;
			m_card = (m_card + (a_key == kDown ? 1 : n - 1)) % n;
			break;
		}
		case kEnter: {
			const auto& col = cols[std::size_t(m_col)];
			if (m_card < 0 || m_card >= int(col.cards.size())) return 1;
			OpenCardMenu(col, col.cards[std::size_t(m_card)]);
			if (!m_menu.open) {
				m_host.Sound("back");
				return 1;
			}
			break;
		}
		case kBack: m_view = View::kHome; break;
		default: return 0;
		}
		m_host.Sound("move");
		Redraw();
		return 1;
	}

	// ---- options and the start page ----

	int App::OptionsKey(int a_key)
	{
		constexpr int rows = 5;
		switch (a_key) {
		case kUp: m_optSel = (m_optSel + rows - 1) % rows; break;
		case kDown: m_optSel = (m_optSel + 1) % rows; break;
		case kLeft:
		case kRight:
		case kEnter:
			switch (m_optSel) {
			case 0: m_settings.language = (m_settings.language + (a_key == kLeft ? 2 : 1)) % 3; break;
			case 1: m_settings.illegal = !m_settings.illegal; break;
			case 2: m_settings.allLabels = !m_settings.allLabels; break;
			case 3: m_settings.cargo = !m_settings.cargo; break;
			default: m_settings.shieldWarn = !m_settings.shieldWarn;
			}
			SaveSettings();
			break;
		case kBack:
			if (m_optionsFromPhone || !m_charLoaded) return 0;
			m_view = View::kHome;
			break;
		default: return 0;
		}
		m_host.Sound("move");
		Redraw();
		return 1;
	}

	int App::HomeKey(int a_key)
	{
		int w = 0, h = 0;
		m_host.CanvasSize(w, h);
		const bool row = w > h;  // the tiles side by side (else stacked)
		switch (a_key) {
		// landscape: the map (0) over the crew board (2) at the left, the fleet (1) at the right
		case kLeft:
		case kRight:
			if (!row || m_optionsSel) return 1;
			if (a_key == kRight && m_tile != 1) m_leftTile = m_tile, m_tile = 1;
			else if (a_key == kLeft && m_tile == 1) m_tile = m_leftTile;
			else return 1;
			break;
		case kUp:
			if (m_optionsSel) m_optionsSel = false;
			else if (row && m_tile == 2) m_tile = 0;
			else if (!row && m_tile > 0) --m_tile;
			else return 1;
			break;
		case kDown:
			if (m_optionsSel) return 1;
			if (row && m_tile == 0) m_tile = 2;
			else if (!row && m_tile < 2) ++m_tile;
			else m_optionsSel = true;
			break;
		case kEnter:
			if (m_optionsSel) {
				m_view = View::kOptions;
				m_optSel = 0;
				break;
			}
			if (m_tile == 0) {
				if (!m_space.inSpace) {
					m_host.Log("map: not in space (where '" + m_space.where + "')");
					m_host.Sound("back");
					return 1;
				}
				m_view = View::kRadar;
				m_mapSel = 0;
				m_field = -1;
				Refresh(false);
			} else if (m_tile == 1) {
				m_view = View::kFleet;
				m_fleetField = -1;
			} else {
				m_view = View::kBoard;
				m_skills = false;
			}
			m_menu.open = false;
			break;
		case kBack: return 0;  // the phone closes the app
		default: return 0;
		}
		m_host.Sound("move");
		Redraw();
		return 1;
	}

	// ---- events ----

	int App::OnEvent(const Event& ev)
	{
		switch (ev.type) {
		case kOpen:
			if (m_trace > 0) m_host.Log("open after loading (character " + std::string(m_charLoaded ? "read" : "not read yet") + ", page still queued " + (m_drawQueued ? "yes" : "no") + ")");
			m_shown = true;
			m_pageSet = false;
			m_menu.open = false;
			m_skills = false;
			m_optionsFromPhone = ev.target == "settings";
			if (!m_charLoaded && !LoadCharacter()) {
				m_view = m_optionsFromPhone ? View::kOptions : View::kNoCharacter;
				Show();
				return 0;
			}
			m_view = m_optionsFromPhone ? View::kOptions : View::kHome;
			m_pick = false;
			m_host.Fetch("photos", "photos");
			Refresh(true);
			m_host.SetTimer("tick", 1000, true);
			m_host.SetTimer("watch", 0, false);
			m_host.SetTimer("anim", 100, true);  // the map moves with the ships; warnings blink
			Show();
			return 0;
		case kClose:
			if (m_trace > 0) m_host.Log("closed after loading");
			m_shown = false;
			m_menu.open = false;
			m_host.SetTimer("tick", 0, false);
			m_host.SetTimer("anim", 0, false);
			// an attack order running: keep reading the fight while the phone is away (for the log; orders again too)
			if (!m_orders.empty()) {
				m_watch = 0;
				m_host.SetTimer("watch", 3000, true);
			}
			return 0;
		case kKeyEvent:
			switch (m_view) {
			case View::kHome: return HomeKey(ev.key);
			case View::kRadar: return RadarKey(ev.key);
			case View::kFleet: return FleetKey(ev.key);
			case View::kBoard: return BoardKey(ev.key);
			case View::kOptions: return OptionsKey(ev.key);
			default: return 0;
			}
		case kTimer:
			if (ev.target == "restore") {
				RestoreRegulars();
				return 0;
			}
			if (ev.target == "homewatch") {
				// a new home ship also with the phone away: the game moves the crew at once
				if (m_charLoaded && !m_switch.from) {
					if (const uint32_t id = m_host.HomeShipId(); id && m_lastHome && id != m_lastHome) Refresh(true);
					// every 9 s with the phone away: the crew lists, so crew a refit took off goes back before the game
					// clears hired crew away (with the phone open the lists are read anyway)
					else if (!m_shown && ++m_rosterTick >= 3) {
						m_rosterTick = 0;
						RefreshLists(true);
					}
				}
				return 0;
			}
			if (ev.target == "homeswitch") {
				StepHomeSwitch();
				return 0;
			}
			if (ev.target == "fleetcheck") {
				CheckFleetChange();
				return 0;
			}
			if (ev.target == "busy") {
				StepBusy();
				return 0;
			}
			if (ev.target == "summon") {
				const uint32_t id = m_summon;
				m_summon = 0;
				const ShipInfo* sh = Ship(id);
				if (sh && sh->fleet && !sh->waiting && sh->distance < 0 && m_space.inSpace && m_config.Has(Cmd::kSummon)) {
					Config::Args a;
					a.id = id;
					for (const auto& h : m_ships)
						if (h.home) a.target = h.id;
					if (a.target && Run(Cmd::kSummon, a)) {
						m_host.Log("summon: " + sh->name + " (where '" + sh->where + "', pilot " + Hex8(sh->pilot) + ")");
						AddBusy(Cmd::kSummon, 0, id);
						m_summon = id;
						m_host.SetTimer("summon_all", 5000, false);  // not around by then: the whole fleet
					}
				}
				return 0;
			}
			if (ev.target == "await_space") {
				// on the ground with an escort that waits for us: a cheap look every few seconds, also with the phone
				// closed, until the ship is in space (RefreshLists then starts "launch")
				RefreshLists(false);
				if (m_space.inSpace || !m_charLoaded) {
					m_awaitSpace = false;
					m_host.SetTimer("await_space", 0, false);
				}
				return 0;
			}
			if (ev.target == "launch") {
				// escorts with a pilot that did not come along: brought over one after the other
				if (!m_space.inSpace || !m_config.Has(Cmd::kSummon)) return 0;
				Refresh(true);
				bool busy = m_summon != 0;
				for (const auto& b : m_busy)
					if (b.cmd == Cmd::kSummon || b.cmd == Cmd::kFleetAdd || b.cmd == Cmd::kFleetRemove) busy = true;
				// ships waiting for the start: now into Fleet Commander's fleet, one at a time (its count is checked
				// for each, the regulars go aboard, the pilot brings it)
				for (const auto& s : m_ships)
					if (s.waiting) {
						if (busy || m_check.ship || m_restore) {
							m_host.SetTimer("launch", 3000, false);
							return 0;
						}
						const uint32_t id = s.id;
						const std::string name = s.name;
						m_member[id] = 0;  // FleetAdd sets it again, now for real
						m_host.Log("queue: " + name + " into the fleet, now in space");
						if (!FleetAdd(id)) {
							m_member.erase(id);
							SaveCharacter();
						}
						Refresh(true);
						m_host.SetTimer("launch", 8000, false);
						return 0;
					}
				std::vector<const ShipInfo*> left;
				for (const auto& s : m_ships)
					if (!s.home && s.fleet && !s.waiting && s.pilot && s.distance < 0 && !m_launchTried.count(s.id)) left.push_back(&s);
				if (left.empty()) return 0;
				if (busy) {
					m_host.SetTimer("launch", 5000, false);
					return 0;
				}
				const ShipInfo* sh = left.front();
				m_launchTried.insert(sh->id);
				m_host.Log("launch: " + sh->name + " is in the fleet but not around; bringing it over");
				m_summon = sh->id;
				m_host.SetTimer("summon", 300, false);
				if (left.size() > 1) m_host.SetTimer("launch", 20000, false);
				return 0;
			}
			if (ev.target == "settle") {
				const uint32_t id = m_settle;
				m_settle = 0;
				if (const ShipInfo* sh = Ship(id); sh && sh->distance >= 0 && m_space.inSpace) {
					Config::Args a;
					a.id = id;
					if (Run(Cmd::kSettle, a)) m_host.Log("settle: " + sh->name + " arrived; crew aboard, engines and AI on");
				}
				return 0;
			}
			if (ev.target == "summon_all") {
				const uint32_t id = m_summon;
				m_summon = 0;
				Refresh(true);
				const ShipInfo* sh = Ship(id);
				if (sh && sh->fleet && sh->distance < 0 && m_space.inSpace && m_config.Has(Cmd::kSummonAll)) {
					Config::Args a;
					a.id = id;
					if (Run(Cmd::kSummonAll, a)) {
						m_host.Log("summon: " + sh->name + " did not arrive alone; moving the whole fleet");
						AddBusy(Cmd::kSummon, 0, id);
					}
				}
				return 0;
			}
			if (ev.target == "watch") {
				if (m_shown || m_orders.empty() || ++m_watch > 60) {
					if (!m_shown && !m_orders.empty()) m_host.Log("watch: 3 minutes over; no more checks while the phone is closed");
					m_host.SetTimer("watch", 0, false);
					return 0;
				}
				RefreshLists(false);
				Engage();
				LogOrders();
				return 0;
			}
			if (ev.target == "slide") {
				const float d = float(m_first) - m_scroll;
				if (!m_shown || m_view != View::kBoard || !(std::fabs(d) >= 0.03f)) {
					m_scroll = float(m_first);
					m_sliding = false;
					m_host.SetTimer("slide", 0, false);
				} else
					m_scroll += d * 0.35f;  // eases out over about a quarter second
				if (m_shown) Redraw();
				return 0;
			}
			if (!m_shown || m_view == View::kNoCharacter) return 0;
			if (ev.target == "tick") {
				// ships and crew every few seconds (the crew lists take a moment), the map every tick
				Refresh(++m_ticks % 5 == 0);
				if (m_ticks % 3 == 0) Engage(), LogOrders();
				Redraw();
			} else if (ev.target == "anim" && m_view == View::kRadar) {
				++m_anim;
				if (m_anim % 2 == 0) Refresh(false);  // positions five times a second
				Redraw();
			}
			return 0;
		case kFetch:
			if (ev.target == "photos" && ev.value != 1) m_host.Log("photos: the phone answered no (" + ev.text.substr(0, 200) + ")");
			if (ev.target == "photos" && ev.value == 1) {
				ParsePhotos(ev.text);
				if (m_shown && m_pick) Redraw();
			}
			return 0;
		case kDialog:
			if (ev.value == 0 && m_pending) {
				Config::Args a;
				a.id = m_pending;
				if (ev.target == "jump" && Run(Cmd::kJump, a)) {
					m_host.Sound("ok");
					m_field = m_fleetField = -1;
				} else if (ev.target == "fleet_remove") {
					if (FleetRemove(m_pending)) {
						m_host.Sound("ok");
						m_fleetField = -1;
						Refresh(true);
					}
				} else if (ev.target == "fleet_add") {
					if (FleetAdd(m_pending)) {
						m_host.Sound("ok");
						m_fleetField = -1;
						Refresh(true);
					}
				} else if (ev.target == "fire" && Run(Cmd::kFire, a)) {
					m_roster.erase(m_pending);
					m_known[m_pending] = 0;  // gone for good
					Stamp("known", m_pending);
					SaveCharacter();
					m_host.Sound("ok");
					m_menu.open = false;
					Refresh(true);
				}
			}
			m_pending = 0;
			if (m_shown) Redraw();
			return 0;
		case kLanguage:
			if (m_shown) Show();
			return 0;
		default: return 0;
		}
	}

	void App::CheckFleetChange()
	{
		FleetCheck c = m_check;
		m_check = {};
		float now = 0.0f, max = 0.0f;
		if (!c.ship || !m_host.GlobalValue("FC_GLOB_NumShipsActiveFleet", now)) return;
		// taken out while Fleet Commander counts none: it was not in its fleet anyway
		const bool done = c.add ? now > c.before + 0.5f : now < c.before - 0.5f || now < 0.5f;
		if (done) {
			if (c.tries) m_host.Log("fleet: Fleet Commander took " + Hex8(c.ship) + " after about " + std::to_string(2 * (c.tries + 1)) + " s");
			// now its script has taken the crew off: the regulars go back
			if (c.restore && m_restore == c.ship) m_host.SetTimer("restore", 2500, false);
			return;
		}
		// Fleet Commander's script can take a while, right after a start or a fast travel about 20 s (0.1.64): about
		// 30 s before it counts as not done
		if (++c.tries < 15) {
			m_check = c;
			m_host.SetTimer("fleetcheck", 2000, false);
			return;
		}
		// Fleet Commander did not take it: show what the game has, not what was asked
		m_member.erase(c.ship);
		m_time.erase("member:" + Hex8(c.ship));
		if (m_restore == c.ship) m_restore = 0;
		SaveCharacter();
		const ShipInfo* sh = Ship(c.ship);
		const std::string name = sh ? sh->name : Hex8(c.ship);
		m_host.Log("fleet: Fleet Commander's count stayed at " + std::to_string(int(now)) + " after " + (c.add ? "adding " : "removing ") + Hex8(c.ship));
		std::string why;
		if (c.add) {
			const bool knowMax = m_host.GlobalValue("FC_GLOB_MaxShipsActiveFleet", max);
			why = knowMax && max < 0.5f
					  ? T(" Fleet Commander erlaubt dir zurzeit 0 Begleitschiffe: das Limit kommt vom Skill Raumschiffkommando (Rang 1 bis 4 = 1 bis 4 Schiffe).",
							" Fleet Commander allows you 0 escorts right now: the limit comes from the Starship Command skill (rank 1 to 4 = 1 to 4 ships).")
				  : knowMax && now >= max ? T(" Die aktive Flotte ist voll (", " The active fleet is full (") + std::to_string(int(now)) + " / " + std::to_string(int(max)) + ")."
										  : T(" Fleet Commander hat den Befehl nicht angenommen.", " Fleet Commander did not take the command.");
		} else
			why = T(" Fleet Commander hat den Befehl nicht angenommen.", " Fleet Commander did not take the command.");
		m_host.Dialog("info", c.add ? T("Nicht hinzugefügt", "Not added") : T("Nicht entfernt", "Not removed"), name + ":" + why, "OK", "");
		Refresh(true);
		if (m_shown) Redraw();
	}

	void App::AddBusy(Cmd a_cmd, uint32_t a_crew, uint32_t a_ship)
	{
		std::erase_if(m_busy, [&](const Busy& b) { return b.crew == a_crew && b.ship == a_ship && b.cmd == a_cmd; });
		m_busy.push_back({ a_cmd, a_crew, a_ship, 0 });
		m_host.SetTimer("busy", 120, true);
	}

	int App::SpinFor(uint32_t a_crew, uint32_t a_ship) const
	{
		for (const auto& b : m_busy)
			if ((a_crew && b.crew == a_crew) || (a_ship && b.ship == a_ship)) return m_spin;
		return -1;
	}

	bool App::FleetRemove(uint32_t a_ship)
	{
		// still waiting for space: Fleet Commander never had it
		if (const auto it = m_member.find(a_ship); it != m_member.end() && it->second == 2) {
			m_member[a_ship] = 0;
			Stamp("member", a_ship);
			SaveCharacter();
			m_host.Log("queue: " + Hex8(a_ship) + " no longer waits for space");
			return true;
		}
		Config::Args a;
		a.id = a_ship;
		// keep who flies and crews it, then take it out
		float      before = 0.0f;
		const bool counted = m_host.GlobalValue("FC_GLOB_NumShipsActiveFleet", before);
		if (!Run(Cmd::kFleetRemove, a)) return false;
		AddBusy(Cmd::kFleetRemove, 0, a_ship);
		if (counted) {
			m_check = { a_ship, before, false };
			m_host.SetTimer("fleetcheck", 2000, false);
		}
		CaptureRegulars(a_ship);
		// Fleet Commander takes the crew off (UnassignAllCrewFromShip); the crew stays with the ship, so it goes back aboard
		// once Fleet Commander has done it
		if (m_regulars.count(a_ship)) {
			m_restore = a_ship;
			m_hold[a_ship] = m_ticks + 45;
			if (counted) m_check.restore = true;
			else m_host.SetTimer("restore", 2500, false);
		}
		m_member[a_ship] = 0;
		Stamp("member", a_ship);
		SaveCharacter();
		return true;
	}

	bool App::FleetAdd(uint32_t a_ship)
	{
		Config::Args a;
		a.id = a_ship;
		// first time in the fleet with a crew aboard: that crew becomes its regulars, so it comes back
		if (!m_regulars.count(a_ship)) CaptureRegulars(a_ship);
		// on the ground: a ship Fleet Commander takes into its fleet there is never loaded around the player (0.1.62,
		// 0.1.63: no summon, not even out of the fleet and back in, brought it), one taken in space comes at once. So
		// on the ground it only waits; the start into space hands it over
		if (!m_space.inSpace) {
			if (!m_config.Has(Cmd::kFleetAdd)) return false;
			float now = 0.0f, max = 0.0f;
			if (m_host.GlobalValue("FC_GLOB_NumShipsActiveFleet", now) && m_host.GlobalValue("FC_GLOB_MaxShipsActiveFleet", max) && max >= 0.5f) {
				int waiting = 0;
				for (const auto& [id, v] : m_member)
					if (v == 2 && id != a_ship) ++waiting;
				if (now + float(waiting) >= max) {
					const ShipInfo* sh = Ship(a_ship);
					m_host.Dialog("info", T("Nicht hinzugefügt", "Not added"),
						(sh ? sh->name : Hex8(a_ship)) + T(": Die aktive Flotte ist voll (", ": The active fleet is full (") + std::to_string(int(now) + waiting) + " / " +
							std::to_string(int(max)) + T(", wartende Schiffe mitgezählt).", ", ships waiting for the start counted)."),
						"OK", "");
					return false;
				}
			}
			m_member[a_ship] = 2;
			Stamp("member", a_ship);
			SaveCharacter();
			const ShipInfo* sh = Ship(a_ship);
			m_host.Log("queue: " + (sh ? sh->name : Hex8(a_ship)) + " waits for the start into space; Fleet Commander gets it there");
			AwaitSpace(sh ? sh->name : Hex8(a_ship));
			return true;
		}
		float      before = 0.0f;
		const bool counted = m_host.GlobalValue("FC_GLOB_NumShipsActiveFleet", before);
		if (!Run(Cmd::kFleetAdd, a)) return false;
		AddBusy(Cmd::kFleetAdd, 0, a_ship);
		if (counted) {
			m_check = { a_ship, before, true };
			m_host.SetTimer("fleetcheck", 2000, false);
		}
		m_member[a_ship] = 1;
		Stamp("member", a_ship);
		SaveCharacter();
		// Fleet Commander takes the crew off first (its script runs on its own), then the regulars go back
		if (m_regulars.count(a_ship)) {
			m_restore = a_ship;
			m_hold[a_ship] = m_ticks + 45;
			if (counted) m_check.restore = true;
			else m_host.SetTimer("restore", 2500, false);
		}
		return true;
	}

	void App::StepBusy()
	{
		++m_spin;
		for (auto& b : m_busy) ++b.age;
		// the game's state about once a second
		if (m_spin % 8 == 0) {
			Refresh(true);
			std::erase_if(m_busy, [&](const Busy& b) {
				const CrewMember* m = Member(b.crew);
				const ShipInfo*   sh = Ship(b.ship);
				bool              done = b.age > 100;  // about 12 s
				switch (b.cmd) {
				case Cmd::kAssign: done = done || (m && m->ship == b.ship); break;
				case Cmd::kUnassign: done = done || !m || m->ship != b.ship; break;
				case Cmd::kPilot: done = done || (sh && sh->pilot == b.crew); break;
				case Cmd::kSummon:
					if (sh && sh->distance >= 0 && m_config.Has(Cmd::kSettle)) {
						// arrived: Fleet Commander's steps once more, now that the ship is loaded around the player
						m_settle = b.ship;
						m_host.SetTimer("settle", 1500, false);
					}
					done = done || (sh && sh->distance >= 0);
					break;
				default:  // into / out of the fleet: once Fleet Commander's count was checked and the regulars are back
					done = done || (b.age > 20 && m_check.ship != b.ship && m_restore != b.ship);
				}
				if (done && b.age > 100) {
					m_host.Log("busy: no change seen for " + std::string(CmdKey(b.cmd)) + " " + Hex8(b.crew) + " " + Hex8(b.ship));
					if (const ShipInfo* sh = Ship(b.ship); sh && b.cmd == Cmd::kSummon)
						m_host.Log("  " + sh->name + ": where '" + sh->where + "', fleet " + std::to_string(sh->fleet) + ", distance " +
								   std::to_string(sh->distance) + ", pilot " + Hex8(sh->pilot));
				}
				return done;
			});
		}
		if (m_busy.empty()) m_host.SetTimer("busy", 0, false);
		if (m_shown) Redraw();
	}

	bool App::Station(uint32_t a_crew, uint32_t a_ship, bool a_sendHome)
	{
		Config::Args a;
		a.id = a_crew, a.ship = a_ship;
		if (!Run(Cmd::kStation, a)) return false;
		// their seat goes, unless this is the ship they fly (put back after a home switch, or a parked ship's crew
		// restored: Fleet Link keeps them as its pilot there)
		if (const auto it = m_pilotOf.find(a_ship); it == m_pilotOf.end() || uint32_t(it->second) != a_crew) NotePilot(a_crew, 0);
		// generic crew (hired at a bar) is not sent away: the game takes them for crew for hire there and lets them go
		// (0.1.76: the Ballistic Weapons Specialist was free again after a switch)
		const CrewMember* m = Member(a_crew);
		const bool        generic = m && m->generic;
		const bool        send = a_sendHome && !generic && m_config.Has(Cmd::kSendHome);
		const bool        hide = a_sendHome && generic && m_config.Has(Cmd::kHide);
		if (send) RunLines(m_config.Lines(Cmd::kSendHome, a));
		if (hide) RunLines(m_config.Lines(Cmd::kHide, a));  // out of sight until their ship is home or in the fleet
		const ShipInfo* sh = Ship(a_ship);
		m_host.Log("station: " + Hex8(a_crew) + " on " + (sh ? sh->name : Hex8(a_ship)) +
				   (send ? ", sent to where they come from" : hide ? ", generic crew: hidden until the ship is in use" : ""));
		return true;
	}

	// after loading: created forms (FFxxxxxx) have new form IDs. Each kept ID that the game no longer has is found again
	// by its saved name, among the ships or the crew now (only a name that is unique there), and every map follows
	void App::Remap()
	{
		std::set<uint32_t>                           now;
		std::map<std::string, std::vector<uint32_t>> shipsByName, crewByName;
		std::map<uint32_t, std::string>              nameNow;
		for (const auto& sh : m_ships) now.insert(sh.id), shipsByName[sh.name].push_back(sh.id), nameNow[sh.id] = sh.name;
		for (const auto& m : m_crew) now.insert(m.id), crewByName[m.name].push_back(m.id), nameNow[m.id] = m.name;
		// a kept ID the game has given to someone else now (another name, or none): not ours any more. Its data is
		// found again by name, or dropped; whoever stands there now came in only as known crew (0.1.97: a nameless
		// actor and a botanist showed as unassigned crew, with a skill kept for the ID before)
		std::set<uint32_t> stale;
		for (const auto& [old, name] : m_names)
			if (old >= 0xFF000000u && !name.empty() && now.count(old) && nameNow[old] != name) stale.insert(old);
		for (const auto id : stale) now.erase(id);
		std::map<uint32_t, uint32_t> to;
		std::set<uint32_t>           taken;
		int                          unsure = 0;
		for (const auto& [old, name] : m_names) {
			if (old < 0xFF000000u || now.count(old) || name.empty()) continue;
			const auto s = shipsByName.find(name);
			const auto c = crewByName.find(name);
			const bool inShips = s != shipsByName.end(), inCrew = c != crewByName.end();
			const std::vector<uint32_t>* hits = inShips ? &s->second : inCrew ? &c->second : nullptr;
			if (!hits || hits->size() != 1 || (inShips && inCrew)) {
				++unsure;
				continue;
			}
			const uint32_t id = hits->front();
			if ((m_names.count(id) && !stale.count(id)) || !taken.insert(id).second) {  // the new ID was kept itself, or found twice: not sure
				++unsure;
				continue;
			}
			to[old] = id;
		}
		// a stale ID not found again: its data goes; one found again leaves its data to the new ID
		std::set<uint32_t> drop;
		for (const auto id : stale)
			if (!to.count(id)) drop.insert(id);
		if (!stale.empty()) {
			std::erase_if(m_crew, [&](const CrewMember& m) { return stale.count(m.id) && !m.ship && !m.outpost; });
			std::string list;
			for (const auto id : stale) list += " " + Hex8(id) + " (" + m_names[id] + ", now '" + nameNow[id] + "')";
			m_host.Log("remap: kept IDs now someone else's:" + list);
		}
		if (to.empty() && drop.empty()) {
			if (unsure) m_host.Log("remap: " + std::to_string(unsure) + " kept IDs not found again (name not unique or gone)");
			return;
		}
		auto map1 = [&](uint32_t a_id) {
			if (drop.count(a_id)) return 0u;
			const auto it = to.find(a_id);
			return it == to.end() ? a_id : it->second;
		};
		auto keys = [&](auto& a_map) {
			std::remove_reference_t<decltype(a_map)> out;
			for (auto& [k, v] : a_map)
				if (!drop.count(k)) out[map1(k)] = std::move(v);
			a_map = std::move(out);
		};
		keys(m_distance), keys(m_directive), keys(m_picture), keys(m_member), keys(m_known), keys(m_skillCache);
		keys(m_pilotOf);
		for (auto& [ship, pilot] : m_pilotOf) pilot = int(map1(uint32_t(pilot)));
		keys(m_regulars);
		for (auto& [ship, r] : m_regulars) {
			r.pilot = map1(r.pilot);
			for (auto& c : r.crew) c = map1(c);
			std::erase(r.crew, 0u);
		}
		{
			std::map<std::string, double> t;
			for (const auto& [k, v] : m_time) {
				const auto colon = k.find(':');
				if (colon == std::string::npos) t[k] = v;
				else if (const uint32_t id = map1(ParseHex(k.substr(colon + 1))); id) t[k.substr(0, colon + 1) + Hex8(id)] = v;
			}
			m_time = std::move(t);
		}
		std::string list;
		{
			std::map<uint32_t, std::string> names;
			for (const auto& [id, name] : m_names)
				if (!drop.count(id) && !to.count(id)) names[id] = name;
			for (const auto& [old, id] : to) {
				if (list.size() < 400) list += " " + m_names[old] + " " + Hex8(old) + "->" + Hex8(id) + ",";
				names[id] = m_names[old];
			}
			m_names = std::move(names);
		}
		{
			std::vector<uint32_t> known;  // the plugin lists known crew: no longer the ones now someone else
			for (const auto& [id, v] : m_known)
				if (v) known.push_back(id);
			m_host.KnownCrew(known);
		}
		m_host.Log("remap: " + std::to_string(to.size()) + " IDs new after loading, found by name:" + list +
				   (unsure ? " (" + std::to_string(unsure) + " not found again)" : std::string()));
		SaveCharacter();
	}

	// the crew of the home ship and the parked ships as last seen; whoever the game takes off without the player (a
	// refit at the shipyard drops the ship's crew; hired specialists left on no ship are cleared away or sent back to
	// where they were hired) goes back aboard. Not while Fleet Link or Fleet Commander moves crew itself
	void App::KeepRoster()
	{
		if (m_switch.from || m_check.ship || m_restore || !m_config.Has(Cmd::kStation)) return;
		auto byId = [this](uint32_t a_id) { return Ship(a_id); };
		auto byName = [this](const std::string& a_name) -> const ShipInfo* {
			const ShipInfo* hit = nullptr;
			for (const auto& s : m_ships)
				if (s.name == a_name) {
					if (hit) return nullptr;  // two of that name: not sure
					hit = &s;
				}
			return hit;
		};
		auto ours = [](const ShipInfo* s) { return s && (s->home || !s->fleet) && !s->waiting; };
		bool rescan = false;
		for (const auto& m : m_crew) {
			if (m.dead || m.outpost) {
				m_roster.erase(m.id);
				continue;
			}
			bool busy = false;
			for (const auto& b : m_busy) busy = busy || b.crew == m.id;
			if (busy) continue;
			if (m.ship) {
				const ShipInfo* s = byId(m.ship);
				if (ours(s)) m_roster[m.id] = { s->id, s->name, s->base, 0 };
				else m_roster.erase(m.id);  // in the active fleet: Fleet Commander and the regular crew look after them
				continue;
			}
			const auto it = m_roster.find(m.id);
			if (it == m_roster.end()) continue;
			RosterEntry& r = it->second;
			const ShipInfo* s = byId(r.ship);
			bool            refit = s && s->base && r.base && s->base != r.base;
			if (!s) {
				// the ship got a new reference with the refit: by its name (read again once)
				s = byName(r.shipName);
				if (!s) {
					rescan = true;
					continue;
				}
				r.ship = s->id;
				refit = true;
			}
			// the same ship as before: taken off in the game's crew menu or by a quest, which counts
			if (!refit) {
				m_roster.erase(it);
				continue;
			}
			if (!ours(s) || ++r.tries > 3) {
				if (r.tries == 4) m_host.Log("roster: " + m.name + " stays off " + r.shipName + " (put back three times)");
				if (!ours(s)) m_roster.erase(it);
				continue;
			}
			int aboard = 0;
			for (const auto& c : m_crew) aboard += !c.dead && c.ship == s->id;
			if (s->crewMax >= 0 && aboard >= s->crewMax) {
				m_host.Log("roster: no room for " + m.name + " on " + s->name + " any more (" + std::to_string(s->crewMax) + " stations)");
				m_roster.erase(it);
				continue;
			}
			m_host.Log("roster: " + m.name + " was taken off " + s->name + " without an order (a refit?); back aboard");
			if (Station(m.id, s->id, !s->home)) AddBusy(Cmd::kAssign, m.id, s->id);
		}
		if (rescan) m_host.Rescan();
	}

	// generic crew Fleet Link hid (their ship was parked): back in sight once their ship is the home ship or flies in
	// the fleet, or they are on no ship at all. Read from the game each time, so it holds after loading a save too
	void App::ShowHidden()
	{
		if (!m_config.Has(Cmd::kShow)) return;
		for (const auto& m : m_crew) {
			// hired crew of a parked ship still in sight (left standing on the home ship after a load or a refit, or
			// stationed before 0.1.95: sending them home does nothing, they have no home): out of sight as well
			if (m.generic && !m.disabled && !m.dead && m.ship && !m_switch.from && m_config.Has(Cmd::kHide)) {
				const ShipInfo* sh = Ship(m.ship);
				if (sh && !sh->home && !sh->fleet && !sh->waiting && !m_hiding.count(m.id)) {
					Config::Args a;
					a.id = m.id;
					if (RunLines(m_config.Lines(Cmd::kHide, a))) {
						m_hiding.insert(m.id);
						m_host.Log("generic crew: " + m.name + " hidden (on " + sh->name + ", parked)");
					}
				}
			}
			if (m.disabled || m.dead) m_hiding.erase(m.id);
			if (!m.generic || !m.disabled || m.dead) {
				m_showing.erase(m.id);
				continue;
			}
			const ShipInfo* sh = m.ship ? Ship(m.ship) : nullptr;
			const bool      inUse = !m.ship || (sh && (sh->home || (sh->fleet && !sh->waiting)));
			if (!inUse || m_showing.count(m.id)) continue;
			Config::Args a;
			a.id = m.id;
			if (RunLines(m_config.Lines(Cmd::kShow, a))) {
				m_showing.insert(m.id);
				m_host.Log("generic crew: " + m.name + " shown again (" + (sh ? sh->name : std::string("no ship")) + ")");
			}
		}
	}

	void App::StartHomeSwitch(uint32_t a_from, uint32_t a_to)
	{
		const ShipInfo* from = Ship(a_from);
		const ShipInfo* to = Ship(a_to);
		m_host.Log("home ship: " + (from ? from->name : Hex8(a_from)) + " -> " + (to ? to->name : Hex8(a_to)));
		m_switch = {};
		if (!from) {
			m_host.Log("home ship: the old one is gone (sold?): its crew stays with the new one");
			return;
		}
		if (!m_config.Has(Cmd::kStation)) return;
		for (const auto& [id, ship] : m_lastShipOf)
			if (ship == a_from) m_switch.crew[id] = 0;
		if (m_switch.crew.empty()) return;
		m_switch.from = a_from, m_switch.to = a_to;
		m_host.Log("home ship: " + std::to_string(m_switch.crew.size()) + " crew of " + from->name + " stay with it");
		m_host.SetTimer("homeswitch", 1500, false);
	}

	void App::StepHomeSwitch()
	{
		if (!m_switch.from) return;
		auto& sw = m_switch;
		++sw.looks;
		Refresh(true);
		if (!sw.from) return;           // a refresh found yet another home ship
		int moved = 0;
		for (auto& [id, tries] : sw.crew) {
			const CrewMember* m = Member(id);
			if (!m || m->dead || m->ship != sw.to || tries >= 3) continue;  // not taken along (or the player moved them since)
			++tries;
			if (Station(id, sw.from, true)) {
				++moved;
				m_host.Log("home ship: " + m->name + " back on the old home ship" + (tries > 1 ? " (again: try " + std::to_string(tries) + ")" : ""));
			}
		}
		// the game's own script for the new home ship brings the crew list aboard a little later (OnHomeShipSet ->
		// LoadCrewInterior, 0.1.75: most of them stood aboard although put back): send them home again once it is done
		if ((sw.looks == 3 || sw.looks == 7) && m_config.Has(Cmd::kSendHome))
			for (const auto& [id, tries] : sw.crew)
				if (const CrewMember* m = Member(id); tries > 0 && m && !m->dead && !m->generic && m->ship == sw.from) {
					Config::Args a;
					a.id = id;
					RunLines(m_config.Lines(Cmd::kSendHome, a));
				}
		// for the log: where they are now (only when it changes)
		for (const auto& [id, tries] : sw.crew)
			if (const CrewMember* m = Member(id); m && !m->place.empty()) {
				auto& last = sw.place[id];
				if (last != m->place) {
					last = m->place;
					m_host.Log("home ship: " + m->name + " is at " + m->place);
				}
			}
		if (moved) Refresh(true);
		if (sw.looks < 12) m_host.SetTimer("homeswitch", 3000, false);  // about 30 s
		else {
			m_host.Log("home ship: switch done");
			sw = {};
		}
	}

	void App::AwaitSpace(const std::string& a_name)
	{
		if (m_awaitSpace) return;
		m_awaitSpace = true;
		m_host.Log("launch: watching for the start into space (" + a_name + ")");
		m_host.SetTimer("await_space", 3000, true);
	}

	void App::NotePilot(uint32_t a_crew, uint32_t a_ship)
	{
		bool changed = false;
		for (auto& [ship, pilot] : m_pilotOf)
			if (uint32_t(pilot) == a_crew && ship != a_ship) {
				pilot = 0;
				Stamp("pilot", ship);
				changed = true;
			}
		if (a_ship) {
			m_pilotOf[a_ship] = int(a_crew);
			Stamp("pilot", a_ship);
			changed = true;
		}
		if (changed) SaveCharacter();
	}

	void App::CaptureRegulars(uint32_t a_ship)
	{
		Regulars r;
		if (const ShipInfo* sh = Ship(a_ship)) r.pilot = sh->pilot;
		for (const auto& m : m_crew)
			if (!m.dead && m.ship == a_ship && m.id != r.pilot) r.crew.push_back(m.id);
		if (!r.pilot && r.crew.empty()) return;
		m_regulars[a_ship] = r;
		Stamp("regulars", a_ship);
	}

	void App::Stamp(const char* a_kind, uint32_t a_id)
	{
		float d = 0.0f;
		if (m_host.GlobalValue("GameDaysPassed", d)) m_time[std::string(a_kind) + ":" + Hex8(a_id)] = d;
	}

	void App::OnGameLoad()
	{
		// another save: maybe another character
		m_charLoaded = false;
		m_space = {};
		m_ships.clear();
		m_crew.clear();
		m_distance.clear();
		m_directive.clear();
		m_orders.clear();
		m_watch = 0;
		m_host.SetTimer("watch", 0, false);
		m_provoked.clear();
		m_around.clear();
		m_aroundKnown = false;
		m_hold.clear();
		m_gameTarget.clear();
		m_engage.clear();
		m_reengage.clear();
		m_launchTried.clear();
		m_wasInSpace = false;
		m_awaitSpace = false;
		m_lastHome = 0;
		m_lastShipOf.clear();
		m_showing.clear();
		m_hiding.clear();
		m_roster.clear();
		m_switch = {};
		m_host.SetTimer("homewatch", 0, false);
		m_host.SetTimer("homeswitch", 0, false);
		m_host.SetTimer("launch", 0, false);
		m_host.SetTimer("await_space", 0, false);
		m_hostile.clear();
		m_fought.clear();
		m_menu.open = false;
		m_skills = false;
		m_mapSel = 0;
		m_field = m_fleetField = -1;
		m_picture.clear();
		m_pick = false;
		// what was on screen belonged to the save before: the board and the lists start over (0.1.99: the phone hung on
		// the crew board after loading another save)
		m_col = m_card = m_first = 0;
		m_scroll = 0.0f;
		m_sliding = false;
		m_host.SetTimer("slide", 0, false);
		m_fleetSel = 0;
		m_busy.clear();
		m_restore = m_summon = m_settle = 0;
		m_pending = m_skillsId = 0;
		m_trace = 8;
	}

	// ---- drawing ----

	void App::Show()
	{
		if (!m_pageSet) {
			// the whole page is our picture; the phone sends us every key
			m_host.SetPage("{ \"id\": \"fleet\", \"canvas\": \"mem:screen\", \"blocks\": [] }");
			m_pageSet = true;
		}
		Redraw();
	}

	void App::DrawHome(std::function<Image()>& a_draw, int w, int h)
	{
		HomeScene s;
		s.header = "FleetLink";
		s.right = m_space.where;
		s.combat = m_space.combat;
		s.combatLabel = T("KAMPF", "COMBAT");
		// the tactical map
		{
			Tile t;
			t.title = T("Taktikkarte", "Tactical map");
			t.preview = 0;
			t.enabled = m_space.inSpace;
			t.locked = T("Nur im Weltraum", "Only in space");
			int enemies = 0, fleet = 0, neutral = 0, stations = 0, cargo = 0;
			for (const auto& c : m_space.contacts) {
				if (c.kind == Kind::kPlanet || c.side == Side::kPlayer) continue;
				if (c.kind == Kind::kCargo) ++cargo;
				else if (c.kind == Kind::kStation) ++stations;
				else if (c.side == Side::kEnemy) ++enemies;
				else if (c.side == Side::kFleet) ++fleet;
				else ++neutral;
			}
			if (m_space.inSpace) {
				t.count = std::to_string(enemies + fleet + neutral + stations + cargo) + T(" Kontakte", " contacts");
				if (enemies) t.lines.push_back({ std::to_string(enemies) + T(" Feinde", " hostile"), "", Radar::kFoe });
				t.lines.push_back({ std::to_string(fleet) + T(" Begleitschiffe", " escorts"), "", Radar::kFriend });
				if (neutral + stations) t.lines.push_back({ std::to_string(neutral + stations) + T(" Neutrale", " neutral"), "", Radar::kNeutral });
				if (cargo && t.lines.size() < 3) t.lines.push_back({ std::to_string(cargo) + T(" Fracht", " cargo"), "", Rgb{ 236, 236, 230 } });
				if (enemies) t.badges.push_back({ 0, Radar::kFoe, std::to_string(enemies) });
				t.badges.push_back({ 0, Radar::kFriend, std::to_string(fleet) });
				if (neutral) t.badges.push_back({ 0, Radar::kNeutral, std::to_string(neutral) });
				if (stations) t.badges.push_back({ 1, Radar::kNeutral, std::to_string(stations) });
				if (cargo) t.badges.push_back({ 2, Rgb{ 236, 236, 230 }, std::to_string(cargo) });
			}
			s.tiles.push_back(t);
		}
		// the fleet: each ship's state
		{
			Tile t;
			t.title = m_fc ? T("Flotte", "Fleet") : T("Schiffe", "Ships");
			t.preview = 1;
			int n = 0;
			for (const auto* sh : FleetShips()) {
				if (!sh->fleet && m_fc) continue;
				++n;
				TileShip ts;
				ts.name = sh->name;
				ts.hull = sh->hull;
				ts.shield = sh->shield;
				ts.noPilot = !sh->home && !sh->pilot && sh->fleet;
				ts.warn = !sh->home && m_settings.shieldWarn && sh->shield >= 0 && sh->shield < 0.02f;
				if (!sh->home) {
					const Directive d = DirectiveOf(sh->id);
					if (d != Directive::kUnknown) ts.directive = DirectiveName(d), ts.directiveColor = DirectiveColor(d);
				}
				t.ships.push_back(ts);
			}
			t.count = std::to_string(n) + T(n == 1 ? " Schiff" : " Schiffe", n == 1 ? " ship" : " ships");
			if (!n) t.lines.push_back({ T("Kein Schiff gefunden", "No ship found"), "", Rgb{ 150, 158, 168 } });
			s.tiles.push_back(t);
		}
		// the crew board
		{
			Tile t;
			t.title = T("Crewboard", "Crew board");
			t.preview = 2;
			int all = 0, free = 0, outposts = 0;
			for (const auto& m : m_crew)
				if (!m.dead) ++all, free += !m.ship && !m.outpost, outposts += m.outpost;
			t.count = std::to_string(all) + " Crew";
			t.lines.push_back({ std::to_string(free) + T(" nicht zugewiesen", " unassigned"), "", Rgb{ 236, 236, 230 } });
			if (outposts) t.lines.push_back({ std::to_string(outposts) + T(" auf Außenposten", " on outposts"), "", Rgb{ 236, 236, 230 } });
			for (const auto* sh : FleetShips())
				if (!sh->home && sh->fleet && !sh->pilot) t.lines.push_back({ sh->name + T(": kein Pilot", ": no pilot"), "", Ink::kYellow });
			s.tiles.push_back(t);
		}
		s.sel = m_tile;
		s.optionsLabel = T("Optionen", "Options");
		s.optionsSel = m_optionsSel;
		s.prompts = { { w > h ? kArrowsLR : kArrowsUD, T("Wählen", "Select") }, { "Enter", T("Öffnen", "Open") },
			{ T("Rücktaste", "Backspace"), T("Schließen", "Close") } };
		s.stacked = true;  // landscape only (DrawHome)
		if (s.stacked) {
			// the live map: as the map page draws it
			float far = 0;
			for (const auto& c : m_space.contacts) {
				MapContact k;
				k.id = c.id, k.kind = c.kind, k.side = c.side, k.x = c.x, k.y = c.y, k.z = c.z;
				s.map.push_back(k);
				if (c.kind != Kind::kPlanet) far = std::max(far, c.Distance());
			}
			s.mapRange = 3000;
			for (const float r : { 1000.f, 1500.f, 2000.f, 3000.f })
				if (far * 1.1f <= r) {
					s.mapRange = r;
					break;
				}
			const auto escorts = Escorts();
			s.mapRing = float(DistanceOf(escorts.empty() ? 0 : escorts.front()->id));
			// the live board: the crew without a ship, then each ship of the fleet
			MiniColumn none;
			none.title = T("Nicht zugewiesen", "Unassigned");
			none.free = true;
			for (const auto& m : m_crew)
				if (!m.dead && !m.ship && !m.outpost) none.crew.push_back({ m.name, false });
			s.board.push_back(none);
			for (const auto* sh : FleetShips()) {
				if (!sh->fleet || s.board.size() >= 5) continue;
				MiniColumn col;
				col.title = sh->name;
				for (const auto& m : m_crew)
					if (!m.dead && m.ship == sh->id) col.crew.push_back({ m.name, m.id == sh->pilot });
				std::stable_sort(col.crew.begin(), col.crew.end(), [](const auto& a1, const auto& b1) { return a1.second > b1.second; });
				s.board.push_back(col);
			}
		}
		a_draw = [s, w, h]() { return Fleet::DrawHome(s, w, h); };
	}

	void App::DrawMap(std::function<Image()>& a_draw, int w, int h)
	{
		const bool de = German();
		RadarScene s;
		s.header = "FleetLink";
		s.right = m_space.where;
		s.combat = m_space.combat;
		s.combatLabel = T("KAMPF", "COMBAT");
		s.legend = { { Glyph::kShip, T("Schiff", "Ship") }, { Glyph::kNone, "Station" }, { Glyph::kInventory, T("Fracht", "Cargo") } };
		const bool ctrl = m_host.CtrlHeld();
		s.allLabels = m_settings.allLabels || ctrl;
		if (!s.allLabels) s.allNamesNote = T("Strg: alle Namen", "Ctrl: all names");
		float far = 0;
		for (const auto& c : m_space.contacts) {
			MapContact k;
			k.id = c.id;
			k.name = c.name;
			k.kind = c.kind;
			k.side = c.side;
			k.x = c.x, k.y = c.y, k.z = c.z;
			k.target = c.target;
			k.warn = m_settings.shieldWarn && c.side == Side::kFleet && c.shield >= 0 && c.shield < 0.02f;
			s.contacts.push_back(k);
			if (c.kind != Kind::kPlanet) far = std::max(far, c.Distance());
		}
		// at most 3 km (Michael): farther contacts sit on the rim, so the near ones do not pile up in the middle
		s.range = 3000;
		for (const float r : { 1000.f, 1500.f, 2000.f, 3000.f })
			if (far * 1.1f <= r) {
				s.range = r;
				break;
			}
		s.sel = m_mapSel;
		s.blink = m_anim;
		const auto escorts = Escorts();
		s.ring = float(DistanceOf(escorts.empty() ? 0 : escorts.front()->id));
		s.empty = m_space.inSpace ? T("Keine Kontakte in Reichweite", "No contacts in range") : T("Nicht im Weltraum", "Not in space");

		// the panel for the selection
		Panel& p = s.panel;
		Menu   orders;  // an escort's orders (distance, directive, GRV jump)
		p.hullLabel = T("Hülle", "Hull");
		p.shieldLabel = T("Schild", "Shield");
		if (const Contact* c = Find(m_mapSel)) {
			s.ring = c->side == Side::kFleet ? float(DistanceOf(c->id)) : s.ring;
			p.show = true;
			p.title = c->name;
			p.titleColor = c->side == Side::kPlayer ? Rgb{ 236, 236, 230 } : SideColor(*c);
			p.edge = c->side == Side::kEnemy ? Ink::kRedLine : c->side == Side::kFleet || c->side == Side::kPlayer ? Ink::kGreenLine : Ink::kBlueLine;
			std::string what;
			switch (c->kind) {
			case Kind::kStation: what = "Station"; break;
			case Kind::kCargo: what = T("Fracht", "Cargo"); break;
			case Kind::kPlanet: what = T("Planet", "Planet"); break;
			default:
				what = c->side == Side::kPlayer ? T("Dein Schiff", "Your ship") : c->side == Side::kFleet ? T("Begleitschiff", "Escort")
					: c->side == Side::kEnemy ? T("Feind", "Hostile") : T("Neutral", "Neutral");
			}
			p.sub = what;
			if (c->side != Side::kPlayer && c->kind != Kind::kPlanet) p.sub += kDot + Meters(c->Distance(), de);
			if (c->kind == Kind::kShip && c->side != Side::kPlayer && !c->pilot.empty()) p.sub += kDot + c->pilot;
			if (c->kind == Kind::kShip || c->kind == Kind::kStation) {
				p.hull = c->hull;
				p.shield = c->shield;
				if (c->shield >= 0 && c->shield < 0.02f) p.shieldText = T("ausgefallen", "down");
			}
			// who attacks it, and whom it attacks
			std::vector<const Contact*> att;
			for (const auto& o : m_space.contacts)
				if (o.target == c->id && o.id != c->id) att.push_back(&o);
			std::stable_sort(att.begin(), att.end(), [](const Contact* a, const Contact* b) { return a->Distance() < b->Distance(); });  // the nearest first
			std::vector<Line> by;
			for (const Contact* o : att) by.push_back({ o->name, Meters(o->Distance(), de), SideColor(*o) });
			if (const Contact* t = Find(c->target)) p.sections.push_back(
					{ T("ZIEL", "TARGET"), { Line{ t->name, t->side == Side::kPlayer ? T("du", "you") : Meters(t->Distance(), de), SideColor(*t) } } });
			if (!by.empty()) p.sections.push_back({ T("ANGEGRIFFEN VON", "ATTACKED BY"), by }), p.more.resize(p.sections.size()), p.more.back() = T("Angreifer", "attackers");
			if (c->kind == Kind::kCargo) {
				std::vector<Line> items;
				for (const auto& it : c->items) {
					if (items.size() >= 5) break;
					items.push_back({ it.name, it.count > 1 ? std::to_string(it.count) + "x" : "", Rgb{ 236, 236, 230 } });
				}
				if (c->items.size() > 5) items.push_back({ "+" + std::to_string(c->items.size() - 5) + T(" weitere", " more"), "", Rgb{ 150, 158, 168 } });
				if (items.empty())
					items.push_back({ m_settings.cargo ? T("Leer", "Empty") : T("Nicht gelesen (Optionen)", "Not read (options)"), "", Rgb{ 150, 158, 168 } });
				p.sections.push_back({ T("INHALT", "CONTENTS"), items });
				if (c->mass >= 0) {
					char buf[32];
					std::snprintf(buf, sizeof(buf), "%.1f kg", c->mass);
					std::string kg = buf;
					if (de) std::replace(kg.begin(), kg.end(), '.', ',');
					p.facts.push_back({ T("Gewicht", "Mass"), kg });
				}
				if (c->value >= 0) p.facts.push_back({ T("Wert", "Value"), std::to_string(c->value) + " Cr" });
			}
			if (c->side == Side::kFleet) {
				ShipInfo info;
				if (const ShipInfo* si = Ship(c->id)) info = *si;
				else info.id = c->id, info.name = c->name;
				// its settings under hull and shield; Enter opens its orders as a menu over the map
				const auto fields = ShipFields(info, true);
				for (const auto& f : fields)
					if (!f.button) {
						std::string l = f.label;
						for (std::size_t i = 1; i < l.size(); ++i) l[i] = char(std::tolower(static_cast<unsigned char>(l[i])));
						p.facts.push_back({ l, f.value });
					}
				p.hint = T("Enter: Befehle für ", "Enter: orders for ") + c->name;
				if (m_field >= 0) {
					orders.open = true;
					orders.title = Upper(c->name + T(": Befehle", ": orders"));
					orders.sel = std::clamp(m_field, 0, std::max(0, int(fields.size()) - 1));
					for (const auto& f : fields) {
						Button b;
						if (f.button) b.label = f.value, b.danger = f.danger;
						else {
							b.label = f.label.substr(0, 1);
							for (std::size_t i = 1; i < f.label.size(); ++i) b.label += char(std::tolower(static_cast<unsigned char>(f.label[i])));
							b.right = "< " + f.value + " >";
						}
						orders.items.push_back(b);
					}
				}
			} else if (Attackable(*c))
				p.hint = T("Enter: Angriffsbefehl", "Enter: attack order");
			else if (Illegal(*c))
				p.hint = T("Neutral: Sicherheitsprotokolle aktiv", "Neutral: safety protocols on");
		}
		s.menu = orders.open ? orders : MenuScene();
		const std::string back = T("Rücktaste", "Backspace");
		if (m_menu.open) s.prompts = { { kArrowsUD, T("Wählen", "Select") }, { "Enter", T("Befehlen", "Order") }, { back, T("Abbrechen", "Cancel") } };
		else if (m_field >= 0)
			s.prompts = { { kArrowsUD, T("Wählen", "Select") }, { kArrowsLR, T("Ändern", "Change") }, { "Enter", T("Ausführen", "Run") }, { back, T("Schließen", "Close") } };
		else
			s.prompts = { { kArrowsUD, T("Flotte", "Fleet") }, { kArrowsLR, T("Ziele", "Targets") }, { "Enter", T("Befehl", "Order") }, { back, T("Zurück", "Back") } };
		a_draw = [s, w, h]() { return DrawRadar(s, w, h); };
	}

	void App::DrawShips(std::function<Image()>& a_draw, int w, int h)
	{
		const bool de = German();
		FleetScene s;
		s.header = T("Flotte", "Fleet");
		const auto ships = FleetShips();
		s.right = std::to_string(ships.size()) + T(ships.size() == 1 ? " Schiff" : " Schiffe", ships.size() == 1 ? " ship" : " ships");
		{
			// Fleet Commander's count of its active fleet (escorts, the home ship not counted)
			float n = 0, max = 0;
			if (m_host.GlobalValue("FC_GLOB_NumShipsActiveFleet", n) && m_host.GlobalValue("FC_GLOB_MaxShipsActiveFleet", max) && max > 0)
				s.right = T("Aktive Flotte ", "Active fleet ") + std::to_string(int(n)) + " / " + std::to_string(int(max));
		}
		s.empty = T("Kein Schiff gefunden. Fleet Link zeigt das Heimatschiff und Schiffe mit deiner Crew.",
			"No ship found. Fleet Link shows the home ship and ships with your crew.");
		auto crewCount = [this](const ShipInfo& sh) {
			int n = 0;
			for (const auto& m : m_crew)
				if (!m.dead && m.ship == sh.id) ++n;
			return std::to_string(n) + (sh.crewMax >= 0 ? "/" + std::to_string(sh.crewMax) : std::string());
		};
		m_fleetSel = ships.empty() ? 0 : std::clamp(m_fleetSel, 0, int(ships.size()) - 1);
		for (const auto* sh : ships) {
			ShipRow r;
			r.name = sh->name;
			r.spin = SpinFor(0, sh->id);
			r.home = sh->home;
			r.dashed = !sh->fleet;
			r.piloted = !sh->home && sh->pilot;
			r.bar = sh->home ? Ink::kGreen : Ink::kGreenLine;
			const CrewMember* pilot = Member(sh->pilot);
			std::string       sub = "Crew " + crewCount(*sh);
			if (!sh->home) sub = (pilot ? T("Pilot: ", "Pilot: ") + pilot->name : T("Kein Pilot", "No pilot")) + kDot + sub;
			if (sh->waiting) sub += kDot + T("wartet auf Start", "waits for take-off");
			else if (!sh->fleet) sub += kDot + (sh->where.empty() ? T("nicht in der Flotte", "not in the fleet") : sh->where);
			r.sub = sub;
			if (sh->waiting) r.chip = T("WARTET", "WAITING"), r.chipColor = Ink::kYellow;
			else if (!sh->home && sh->fleet && !sh->pilot) r.chip = T("KEIN PILOT", "NO PILOT"), r.chipColor = Ink::kYellow;
			else if (!sh->home && sh->fleet && DirectiveOf(sh->id) != Directive::kUnknown) {
				const Directive d = DirectiveOf(sh->id);
				r.chip = d == Directive::kNoRetreat ? "NO RETREAT" : d == Directive::kHullBreach ? "HULL" : "SHIELDS";
				r.chipColor = DirectiveColor(d);
			}
			s.rows.push_back(r);
		}
		s.sel = m_fleetSel;
		s.action = m_fleetField >= 0 ? 0 : -1;  // the list's frame only while the list has the focus
		if (!ships.empty()) {
			const ShipInfo& sh = *ships[std::size_t(m_fleetSel)];
			Panel&          p = s.panel;
			p.show = true;
			p.hullLabel = T("Hülle", "Hull");
			p.shieldLabel = T("Schild", "Shield");
			p.title = sh.name;
			p.spin = SpinFor(0, sh.id);
			if (p.spin >= 0) p.busyText = T("Wird übernommen …", "Taking effect …");
			p.edge = sh.fleet ? Ink::kGreenLine : Ink::kGrey;
			p.sub = sh.home ? T("Heimatschiff", "Home ship") : sh.waiting ? T("Wartet auf den Start ins All", "Waits for the start into space") : sh.fleet ? T("Begleitschiff", "Escort") : T("Nicht in der Flotte", "Not in the fleet");
			if (!sh.where.empty()) p.sub += kDot + sh.where;
			if (!sh.home && sh.fleet && sh.distance >= 0) p.sub += kDot + Meters(sh.distance, de);
			p.hull = sh.hull;
			p.shield = sh.shield;
			if (sh.shield >= 0 && sh.shield < 0.02f) p.shieldText = T("ausgefallen", "down");
			if (!sh.home) {
				const CrewMember* pilot = Member(sh.pilot);
				p.facts.push_back({ "Pilot", pilot ? pilot->name : T("fehlt", "missing") });
			}
			p.facts.push_back({ "Crew", crewCount(sh) });
			if (const auto it = m_regulars.find(sh.id); it != m_regulars.end() && !sh.home) {
				const auto& r = it->second;
				std::string v = r.crew.empty() && r.pilot ? std::string("Pilot") : std::to_string(r.crew.size());
				if (r.pilot && !r.crew.empty()) v += T(" + Pilot", " + pilot");
				p.facts.push_back({ T("Stammcrew", "Regulars"), v });
			}
			bool has[kRoleCount] = {};
			for (const auto& m : m_crew)
				if (!m.dead && m.ship == sh.id)
					for (const auto& sk : m.skills) has[int(sk.role)] = true;
			for (const Role r : { Role::kWeapons, Role::kShields, Role::kTech })
				p.chips.push_back({ RoleName(r, true), has[int(r)] ? Ink::kGreen : Rgb{ 74, 82, 94 } });
			p.fields = ShipFields(sh, false);
			p.photoSlot = true;
			p.photoFocus = m_fleetField == 0 && !m_pick;
			p.photoEmpty = T("Bild wählen", "Choose picture");
			if (const auto it = m_picture.find(sh.id); it != m_picture.end()) {
				if (const Image* img = Picture(it->second)) p.photo = *img;
				else p.photoEmpty = T("Bild fehlt", "Picture missing");
			}
			p.field = m_fleetField > 0 ? m_fleetField - 1 : -1;  // the picture comes first
		}
		if (m_pick) {
			PhotoPicker& pk = s.picker;
			pk.open = true;
			pk.large = m_pickLarge;
			const ShipInfo* sh = Ship(m_pickShip);
			pk.title = Upper(T("Bild für ", "Picture for ") + (sh ? sh->name : std::string("?")));
			const int n = int(m_photos.size());
			pk.counter = m_pickSel > 0 ? std::to_string(m_pickSel) + " / " + std::to_string(n) : std::to_string(n) + T(" Fotos", " photos");
			if (m_pickLarge && m_pickSel > 0 && m_pickSel <= n) {
				const std::string& path = m_photos[std::size_t(m_pickSel - 1)];
				if (const Image* img = Picture(path)) pk.photo = *img;
				else pk.empty = m_images.count(path) ? T("Bild nicht lesbar", "Cannot read the picture") : T("Lädt ...", "Loading ...");
			} else {
				// the rows around the selection; the first tile takes the picture away
				const int first = std::max(0, m_pickSel / pk.cols - (pk.rows - 1)) * pk.cols;
				for (int i = first; i <= n && i < first + pk.cols * pk.rows; ++i) {
					PhotoPicker::Thumb t;
					if (i == 0) {
						t.label = T("Kein Bild", "No picture");
						t.stop = true;
					} else if (const Image* img = Picture(m_photos[std::size_t(i - 1)], true))
						t.image = *img;
					else
						t.label = "...";
					pk.thumbs.push_back(std::move(t));
				}
				pk.sel = m_pickSel - first;
				if (!n) pk.empty = T("Noch keine Fotos. Nimm mit der Kamera des Handys eins auf.", "No photos yet. Take one with the phone's camera.");
			}
		}
		const std::string back = T("Rücktaste", "Backspace");
		if (m_pick && m_pickLarge)
			s.prompts = { { kArrowsLR, T("Blättern", "Browse") }, { "Enter", T("Übernehmen", "Use") }, { back, T("Album", "Album") } };
		else if (m_pick)
			s.prompts = { { kArrowsLR, T("Wählen", "Select") }, { "Enter", T("Öffnen", "Open") }, { back, T("Abbrechen", "Cancel") } };
		else if (m_fleetField == 0)
			s.prompts = { { kArrowsUD, T("Feld", "Field") }, { "Enter", T("Bild wählen", "Choose picture") }, { back, T("Liste", "List") } };
		else if (m_fleetField > 0)
			s.prompts = { { kArrowsUD, T("Feld", "Field") }, { kArrowsLR, T("Ändern", "Change") }, { "Enter", T("Ausführen", "Run") }, { back, T("Liste", "List") } };
		else
			s.prompts = { { kArrowsUD, T("Schiff", "Ship") }, { "Enter", T("Befehle", "Orders") }, { back, T("Zurück", "Back") } };
		a_draw = [s, w, h]() { return DrawFleet(s, w, h); };
	}

	void App::DrawCrew(std::function<Image()>& a_draw, int w, int h)
	{
		BoardScene s;
		s.header = "Crewboard";
		const auto cols = BoardColumns();
		int        all = 0;
		for (const auto& m : m_crew) all += m.dead ? 0 : 1;
		s.right = std::to_string(all) + " Crew";
		m_col = cols.empty() ? 0 : std::clamp(m_col, 0, int(cols.size()) - 1);
		for (std::size_t ci = 0; ci < cols.size(); ++ci) {
			const BoardColumn& bc = cols[ci];
			const ShipInfo*    ship = bc.ship ? Ship(bc.ship) : nullptr;
			Column             col;
			col.crew = !bc.ship;
			col.title = ship ? ship->name : "Crew";
			if (ship) col.spin = SpinFor(0, ship->id);
			col.top = !ship ? Ink::kYellow : ship->home ? Ink::kGreen : ship->fleet ? Ink::kBlueLine : Ink::kGrey;
			int n = 0;
			// the roles on board: weapons, shields, engineering
			bool has[kRoleCount] = {};
			for (const auto& c : bc.cards)
				if (c.kind == BoardCard::kCrew)
					if (const CrewMember* m = Member(c.id)) {
						++n;
						for (const auto& sk : m->skills) has[int(sk.role)] = true;
					}
			col.count = std::to_string(n) + (ship && ship->crewMax >= 0 ? "/" + std::to_string(ship->crewMax) : std::string());
			if (ship)
				for (const Role r : { Role::kWeapons, Role::kShields, Role::kTech })
					col.chips.push_back({ RoleName(r, true), has[int(r)] ? Ink::kGreen : Rgb{ 74, 82, 94 } });
			int group = -2;
			for (const auto& c : bc.cards) {
				Card cd;
				int  g = -1;
				switch (c.kind) {
				case BoardCard::kCrew: {
					const CrewMember* m = Member(c.id);
					if (!m) continue;
					cd.name = m->name;
					cd.spin = SpinFor(m->id, 0);
					cd.pilot = ship && ship->pilot == m->id;
					cd.sub = SkillLine(*m, cd.pilot);
					g = cd.pilot ? -1 : int(m->MainRole());
					// the crew column: unassigned above, on outposts below (with the outpost)
					if (!ship) {
						g = m->outpost ? 101 : 100;
						if (m->outpost && !m->where.empty()) cd.sub = m->where + " · " + cd.sub;
					}
					break;
				}
				case BoardCard::kNeedPilot:
					cd.need = true;
					cd.name = T("Pilot fehlt", "Pilot missing");
					break;
				case BoardCard::kAdd: {
					cd.add = true;
					const int free = ship && ship->crewMax >= 0 ? ship->crewMax - n : -1;
					cd.name = free > 0 ? "+ " + std::to_string(free) + T(" frei", " free") : T("+ Crew", "+ Crew");
					break;
				}
				default:
					cd.full = true;
					cd.name = T("Voll besetzt", "Full");
				}
				if (g != group || col.groups.empty()) {
					col.groups.push_back({ g == 100 ? T("NICHT ZUGEWIESEN", "UNASSIGNED")
					                       : g == 101 ? T("AUF AUSSENPOSTEN", "ON OUTPOSTS")
					                       : g >= 0   ? RoleName(Role(g))
					                                  : std::string(),
						{} });
					group = g;
				}
				col.groups.back().second.push_back(cd);
			}
			if (col.groups.empty() && col.crew) col.groups.push_back({ T("NIEMAND NICHT ZUGEWIESEN", "NOBODY UNASSIGNED"), {} });
			s.columns.push_back(col);
		}
		s.first = m_first;
		s.scroll = m_sliding ? m_scroll : -1.0f;
		s.col = m_col;
		s.card = m_card;
		s.menu = MenuScene();
		if (m_skills) {
			if (const CrewMember* m = Member(m_skillsId)) {
				s.skills.open = true;
				s.skills.title = Upper(T("Fähigkeiten: ", "Skills: ") + m->name);
				std::vector<const Skill*> list;
				for (const auto& sk : m->skills) list.push_back(&sk);
				std::stable_sort(list.begin(), list.end(), [](const Skill* a, const Skill* b) {
					bool sa = false, sb = false;
					RoleOf(a->name, &sa);
					RoleOf(b->name, &sb);
					return sa != sb ? sa : a->rank > b->rank;
				});
				for (const auto* sk : list) {
					if (s.skills.rows.size() >= 6) break;
					s.skills.rows.push_back({ sk->name, sk->rank });
				}
				s.skills.note = T("Dieselbe Fähigkeit bei mehreren Crewmitgliedern eines Schiffs zählt nur einmal.",
					"The same skill on several crew members of one ship counts only once.");
			}
		}
		const std::string back = T("Rücktaste", "Backspace");
		if (m_skills) s.prompts = { { back, T("Schließen", "Close") } };
		else if (m_menu.open) s.prompts = { { kArrowsUD, T("Wählen", "Select") }, { "Enter", "OK" }, { back, T("Abbrechen", "Cancel") } };
		else
		{
			s.prompts = { { kArrowsLR, T("Spalte", "Column") }, { kArrowsUD, "Crew" }, { "Enter", T("Befehle", "Orders") }, { back, T("Zurück", "Back") } };
			const int ships = int(cols.size()) - 1;
			if (ships > 2) {
				const int a = m_first + 1, b = std::min(ships, m_first + 2);
				s.promptsLeft = T("Schiffe ", "Ships ") + std::to_string(a) + "\xE2\x80\x93" + std::to_string(b) + T(" von ", " of ") + std::to_string(ships) +
					(b < ships ? " \xE2\x96\xB8" : "");
			}
		}
		a_draw = [s, w, h]() { return DrawBoard(s, w, h); };
	}

	void App::DrawSettings(std::function<Image()>& a_draw, int w, int h)
	{
		OptionsScene s;
		s.header = T("Optionen", "Options");
		s.right = "FleetLink";
		const std::string on = T("An", "On"), off = T("Aus", "Off");
		auto              toggle = [&](const std::string& l, const std::string& d, bool v) {
            OptionRow r;
            r.label = l, r.desc = d, r.toggle = v ? 1 : 0, r.value = v ? on : off;
            return r;
		};
		OptionRow lang;
		lang.label = T("Sprache", "Language");
		lang.desc = T("Automatisch folgt der Systemsprache.", "Automatic follows the system language.");
		lang.value = m_settings.language == 1 ? "Deutsch" : m_settings.language == 2 ? "English" : T("Automatisch", "Automatic");
		s.rows.push_back(lang);
		OptionRow safety = toggle(T("Sicherheitsprotokolle deaktivieren", "Disable safety protocols"),
			T("Erlaubt illegale Angriffsbefehle auf neutrale Ziele und Stationen.", "Allows illegal attack orders on neutral targets and stations."),
			m_settings.illegal);
		safety.warn = true;
		safety.danger = true;
		s.rows.push_back(safety);
		s.rows.push_back(toggle(T("Alle Namen auf der Karte", "All names on the map"),
			T("Sonst nur der Name der Auswahl (am PC: Strg gedrückt halten).", "Else only the selection's name (on the PC: hold Ctrl)."), m_settings.allLabels));
		s.rows.push_back(toggle(T("Frachtinhalt anzeigen", "Show cargo contents"), T("Liest, was treibende Fracht enthält.", "Reads what drifting cargo holds."),
			m_settings.cargo));
		s.rows.push_back(toggle(T("Schildwarnung", "Shield warning"),
			T("Blinkendes Warndreieck, wenn die Schilde eines Begleitschiffs ausfallen.", "A blinking triangle when an escort's shields are down."),
			m_settings.shieldWarn));
		s.sel = m_optSel;
		if (m_settings.illegal)
			s.warning = T("Sicherheitsprotokolle deaktiviert: Angriffsbefehle auf neutrale Ziele sind möglich. Kopfgeld und Notruf an lokale Autorität möglich.",
				"Safety protocols disabled: attack orders on neutral targets are possible. Bounty and distress call to local authority possible.");
		s.promptsLeft = std::string("Fleet Link ") + kVersion;
		s.prompts = { { kArrowsUD, T("Wählen", "Select") }, { kArrowsLR, T("Ändern", "Change") },
			{ T("Rücktaste", "Backspace"), T("Zurück", "Back") } };
		a_draw = [s, w, h]() { return DrawOptions(s, w, h); };
	}

	void App::Redraw()
	{
		if (!m_shown) return;
		int w = 0, h = 0;
		m_host.CanvasSize(w, h);
		w = std::clamp(w, 64, 2048);
		h = std::clamp(h, 64, 2048);
		std::function<Image()> draw;
		switch (m_view) {
		case View::kNoCharacter: {
			MessageScene s;
			s.header = "FleetLink";
			s.title = T("Keine Verbindung", "No link");
			s.text = T("Fleet Link wartet auf die Verbindung zu deiner Flotte.", "Fleet Link is waiting for the link to your fleet.");
			s.prompts = { { T("Rücktaste", "Backspace"), T("Zurück", "Back") } };
			draw = [s, w, h]() { return DrawMessage(s, w, h); };
			break;
		}
		case View::kHome: DrawHome(draw, w, h); break;
		case View::kRadar: DrawMap(draw, w, h); break;
		case View::kFleet: DrawShips(draw, w, h); break;
		case View::kBoard: DrawCrew(draw, w, h); break;
		case View::kOptions: DrawSettings(draw, w, h); break;
		}
		if (!draw) return;

		// drawn on the worker; a newer scene replaces one that has not started yet
		{
			std::lock_guard lk(m_drawLock);
			m_nextDraw = std::move(draw);
			if (m_drawQueued) return;
			m_drawQueued = true;
		}
		m_host.Post([this]() -> std::function<void()> {
			while (true) {
				std::function<Image()> f;
				{
					std::lock_guard lk(m_drawLock);
					f = std::move(m_nextDraw);
					m_nextDraw = nullptr;
					if (!f) {
						m_drawQueued = false;
						return nullptr;
					}
				}
				const auto  t0 = std::chrono::steady_clock::now();
				const Image img = f();
				const auto  ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
				if (ms > 1500 || m_trace > 0) {
					m_host.Log("draw: a page in " + std::to_string(ms) + " ms (" + std::to_string(img.w) + " x " + std::to_string(img.h) + ")");
					if (m_trace > 0) --m_trace;
				}
				m_host.SetImage("screen", &img);
			}
		});
	}
}

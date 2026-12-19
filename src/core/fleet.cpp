#include "core/fleet.h"

#include "core/util.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace Fleet
{
	float Contact::Distance() const { return std::sqrt(x * x + y * y + z * z); }

	void ToShipFrame(float dx, float dy, float dz, float p, float r, float h, float& a_x, float& a_y, float& a_z)
	{
		// the game's angles as on every reference (as in Skyrim and Fallout 4): heading clockwise from north (+y),
		// pitch positive = nose down, roll about the forward axis. To be checked in the game (Fleet Link logs both).
		const float sh = std::sin(h), ch = std::cos(h), sp = std::sin(p), cp = std::cos(p), sr = std::sin(r), cr = std::cos(r);
		const float f[3] = { sh * cp, ch * cp, -sp };
		const float r0[3] = { ch, -sh, 0 };
		const float u0[3] = { r0[1] * f[2] - r0[2] * f[1], r0[2] * f[0] - r0[0] * f[2], r0[0] * f[1] - r0[1] * f[0] };
		float       rt[3], up[3];
		for (int i = 0; i < 3; ++i) {
			rt[i] = r0[i] * cr + u0[i] * sr;
			up[i] = u0[i] * cr - r0[i] * sr;
		}
		a_x = dx * rt[0] + dy * rt[1] + dz * rt[2];
		a_y = dx * f[0] + dy * f[1] + dz * f[2];
		a_z = dx * up[0] + dy * up[1] + dz * up[2];
	}

	Role RoleOf(const std::string& a_skill, bool* a_ship)
	{
		const std::string s = Lower(a_skill);
		auto              has = [&](const char* w) { return s.find(w) != std::string::npos; };
		Role              role = Role::kOther;
		bool              ship = true;
		if (has("pilot") || has("steuer")) role = Role::kPilot;
		else if (has("weapon system") || has("waffensystem") || has("waffen-system")) role = Role::kWeapons;
		else if (has("shield system") || has("schildsystem") || has("schild-system")) role = Role::kShields;
		else if (has("starship engineering") || has("raumschiff-ing") || has("raumschiffing") || has("aneutronic") || has("aneutronisch") ||
				 has("astrodynamic") || has("astrodynamik") || has("payload") || has("nutzlast"))
			role = Role::kTech;
		else ship = has("leadership") || has("führung");  // more crew stations
		if (a_ship) *a_ship = ship;
		return role;
	}

	bool CrewMember::CanPilot() const
	{
		return std::any_of(skills.begin(), skills.end(), [](const Skill& s) { return s.role == Role::kPilot && s.rank > 0; });
	}

	Role CrewMember::MainRole() const
	{
		// the first ship role by rank; piloting counts first so pilots stand at the top of every list
		int  best = 0;
		Role role = Role::kOther;
		for (const auto& s : skills) {
			if (s.role == Role::kOther) continue;
			const int score = s.rank * 10 + (s.role == Role::kPilot ? 5 : 0);
			if (score > best) best = score, role = s.role;
		}
		return role;
	}

	std::string Settings::Save() const
	{
		nlohmann::json j;
		j["language"] = language;
		j["illegal"] = illegal;
		j["allLabels"] = allLabels;
		j["cargo"] = cargo;
		j["shieldWarn"] = shieldWarn;
		return j.dump();
	}

	void Settings::Load(const std::string& a_text)
	{
		const auto j = nlohmann::json::parse(a_text, nullptr, false);
		if (!j.is_object()) return;
		auto get = [&](const char* k, auto& v) {
			if (j.contains(k)) {
				try {
					v = j[k].get<std::remove_reference_t<decltype(v)>>();
				} catch (...) {
				}
			}
		};
		get("language", language);
		get("illegal", illegal);
		get("allLabels", allLabels);
		get("cargo", cargo);
		get("shieldWarn", shieldWarn);
		language = std::clamp(language, 0, 2);
	}

	std::string Hex8(uint32_t a_id)
	{
		char buf[16];
		std::snprintf(buf, sizeof(buf), "%08X", a_id);
		return buf;
	}

	uint32_t ParseHex(const std::string& a_text)
	{
		const std::string t = Trim(a_text);
		if (t.empty()) return 0;
		char*               end = nullptr;
		const unsigned long v = std::strtoul(t.c_str(), &end, 16);
		return end && *end == '\0' ? uint32_t(v) : 0;
	}

	const char* CmdKey(Cmd a_cmd)
	{
		switch (a_cmd) {
		case Cmd::kAttack: return "attack";
		case Cmd::kJump: return "jump";
		case Cmd::kDistance: return "distance";
		case Cmd::kDirective: return "directive";
		case Cmd::kAssign: return "assign";
		case Cmd::kUnassign: return "unassign";
		case Cmd::kPilot: return "pilot";
		case Cmd::kFire: return "fire";
		case Cmd::kInventory: return "inventory";
		case Cmd::kFleetAdd: return "fleet_add";
		case Cmd::kFleetRemove: return "fleet_remove";
		case Cmd::kSummon: return "summon";
		case Cmd::kSummonAll: return "summon_all";
		case Cmd::kSettle: return "settle";
		case Cmd::kProvoke: return "provoke";
		case Cmd::kCalm: return "calm";
		case Cmd::kStation: return "station";
		case Cmd::kSendHome: return "send_home";
		case Cmd::kUnstation: return "unstation";
		case Cmd::kHide: return "hide";
		case Cmd::kShow: return "show";
		default: return "";
		}
	}

	int DistanceStep(int a_metres)
	{
		int best = 0;
		for (int i = 1; i < int(std::size(kDistances)); ++i)
			if (std::abs(kDistances[i] - a_metres) < std::abs(kDistances[best] - a_metres)) best = i;
		return best;
	}

	Config Config::Defaults()
	{
		Config c;
		c.Parse(DefaultText());
		return c;
	}

	std::string Config::DefaultText()
	{
		std::string t = "; StarPhone Fleet Link\n"
			   ";\n"
			   "; [commands]: Konsolenzeilen (wie in Squad Link). Leer = der Befehl ist noch nicht eingerichtet; die App sagt das dann.\n"
			   ";   Console lines (as in Squad Link). Empty = not set up yet; the app says so.\n"
			   ";\n"
			   ";   {id}     = Schiff bzw. Crewmitglied (Referenz-ID) / the ship or crew member (reference id)\n"
			   ";   {target} = das angegriffene Ziel / the contact to attack\n"
			   ";   {ship}   = das Schiff, auf das ein Crewmitglied kommt / the ship a crew member goes to\n"
			   ";   {value}  = Distanz in Metern bzw. Direktive (0 Sprung bei Schildausfall, 1 Sprung bei Huellenbruch, 2 kein Rueckzug)\n"
			   ";              distance in metres or directive (0 jump at shields down, 1 jump at hull breach, 2 no retreat)\n"
			   ";   {step}   = Distanz als Stufe von Fleet Commander (0 = 150 m, 1 = 300, 2 = 450, 3 = 600, 4 = 750, 5 = 1000,\n"
			   ";              6 = 1250, 7 = 1500, 8 = 1750, 9 = 2000, 10 = 2500) / the distance as Fleet Commander's step\n"
			   ";   Mehrere Zeilen mit \" | \" trennen. {quest:EditorID} = Form-ID einer Quest, {global:EditorID} = Wert einer\n"
			   ";   globalen Variable. \" || \" trennt Alternativen: die erste, deren Quests es gibt, gilt.\n"
			   ";   {form:EditorID} = Form-ID einer beliebigen Form (die Konsole kennt die Editor-IDs von Mods nicht).\n"
			   ";   Fleet Link selbst: \"fl:global EditorID Wert\" setzt eine globale Variable, \"fl:setav Ref EditorID Wert\"\n"
			   ";   einen Actor Value (beides ohne Konsole).\n"
			   ";\n"
			   ";   Fleet Commander (korodic): die Befehle rufen die Funktionen seines Skripts FC_Script_FleetManager auf der\n"
			   ";   Quest FC_QUST_Manager auf, wie sein Terminal es tut. Die Direktive gilt dort fuer die ganze Flotte\n"
			   ";   (FC_GLOB_FleeCombat), die Distanz fuer jedes Schiff (FC_AVIF_FollowDistance).\n"
			   ";   Fleet Commander: the commands call the functions of its script FC_Script_FleetManager on the quest\n"
			   ";   FC_QUST_Manager, as its terminal does. The directive is fleet-wide there, the distance per ship.\n"
			   "\n"
			   "[general]\n"
			   "version = @VERSION@\n"
			   "\n"
			   "[status]\n"
			   "; Wert (Actor Value) der Schilde eines Schiffs / the ship's shield value\n"
			   "shield_av = ShipSystemShieldsHealth\n"
			   "; Namen, an denen die Karte Stationen erkennt (mit ; getrennt) / words in the names of stations\n"
			   "stations = Station; Starstation; Starport; Staryard; Satellite; The Eye; The Key\n"
			   "; Wer wen angreift, aus den Skriptfunktionen des Spiels (SpaceshipReference.GetCombatTarget); 0 = aus\n"
			   ";   who attacks whom, from the game's script functions; 0 = off\n"
			   "combat_script = 1\n"
			   "\n"
			   "[commands]\n"
			   "; Angriff: das Schiff {id} greift {target} an (das Spiel: StartCombat) / attack\n"
			   ";   Schiffe sind keine Akteure: daher die Funktion StartCombat ihres Skripts SpaceshipReference (Creation Kit)\n"
			   ";   ships are no actors: so their script function SpaceshipReference.StartCombat\n"
			   ";   SetAlert macht es kampfbereit; nimmt es den Befehl nicht an, sendet Fleet Link die Zeile alle 3 s erneut\n"
			   ";   SetAlert makes it ready to fight; if it ignores the order, Fleet Link sends the line again every 3 s\n"
			   ";   Danach nimmt das Ziel das Begleitschiff als bevorzugtes Ziel (sonst zielt es nach einem Angriffsalarm auf dich)\n"
			   ";   then the target takes the escort as its preferred target (after an assault alarm it would go for you)\n"
			   "attack = {id}.cf \"SpaceshipReference.SetAlert\" 1 | {id}.cf \"SpaceshipReference.StartCombat\" {target} 1 | {target}.cf \"SpaceshipReference.StartCombat\" {id} 1\n"
			   "; Vor dem Angriff auf ein neutrales Schiff (einmal je Befehl): sonst lehnt das Spiel den Kampf gegen ein nicht\n"
			   ";   feindliches Schiff ab. fl:alarm sendet den Angriffsalarm wie bei einem eigenen Angriff (Kopfgeld, Fraktion und\n"
			   ";   Sicherheit werden feindlich), nimmt aber Passagiere an Bord deines Schiffs vorher aus der Verbrechensfraktion\n"
			   ";   des Ziels. Leer lassen = nur feindliche Schiffe angreifen\n"
			   "; before attacking a neutral ship (once per order): the assault alarm as if the player attacked (bounty, faction),\n"
			   ";   but passengers aboard the player's ship leave the target's crime faction first; empty = hostile ships only\n"
			   "provoke = fl:alarm {target}\n"
			   "; Befehl aufgehoben, das Ziel ist noch da / order gone, target still here (leer = nichts)\n"
			   "calm =\n"
			   "; Inventar eines Crewmitglieds / a crew member's inventory\n"
			   "inventory = {id}.openactorcontainer 1\n"
			   "; Fleet Commander: Rueckzug per GRV-Sprung wie bei seiner Direktive (das Schiff kehrt beim naechsten Sprung zurueck)\n"
			   ";   retreat by grav jump as its directive does (the ship returns with the next jump)\n"
			   "jump = cqf {form:FC_QUST_Manager} \"FC_Script_FleetManager.OnActorValueLessThan\" {id} {form:Health}\n"
			   "distance = fl:setav {id} FC_AVIF_FollowDistance {step}\n"
			   "directive = fl:global FC_GLOB_FleeCombat {value} | cqf {form:FC_QUST_Manager} \"FC_Script_FleetManager.ApplyFleeCombat\"\n"
			   "assign = cqf {form:FC_QUST_Manager} \"FC_Script_FleetManager.AssignCrewToShip\" {id} {ship}\n"
			   "unassign = cqf {form:FC_QUST_Manager} \"FC_Script_FleetManager.DismissCrewFromShip\" {id} {ship} 1\n"
			   "pilot = cqf {form:FC_QUST_Manager} \"FC_Script_FleetManager.AssignPilot\" {id} {ship}\n"
			   "; Crew auf das Heimatschiff oder ein abgestelltes Schiff (nicht in der Flotte): die Grundfunktion des Spiels\n"
			   ";   SpaceshipReference.AssignCrew, wie sein Crew-Menue (ohne Fleet Commander). Leer = auch hier Fleet Commander\n"
			   ";   crew onto the home ship or a parked ship: the game's own AssignCrew, as its crew menu does; empty = Fleet Commander\n"
			   "station = {ship}.cf \"SpaceshipReference.AssignCrew\" {id}\n"
			   "; Crew eines abgestellten Schiffs an ihren Ursprungsort (Lodge, Crucible ...), wie das Spiel es bei entlassener\n"
			   ";   Crew macht; sonst stuende sie auf deinem Heimatschiff. Wer dir gerade folgt, bleibt bei dir\n"
			   ";   crew of a parked ship to where they come from, as the game does for dismissed crew; active followers stay\n"
			   "send_home = cqf {form:SQ_PlayerShip} \"SQ_PlayerShipScript.MoveCrewToHome\" {id}\n"
			   "; Crew vom Heimatschiff oder einem abgestellten Schiff nehmen: die Grundfunktion des Spiels (leer = Fleet Commander)\n"
			   ";   take crew off the home ship or a parked ship: the game's own UnassignCrew (empty = Fleet Commander)\n"
			   "unstation = {ship}.cf \"ObjectReference.UnassignCrew\" {id}\n"
			   "; angeheuerte Spezialisten eines abgestellten Schiffs: ausgeblendet statt heimgeschickt (das Spiel gaebe sie dort\n"
			   ";   wieder frei), eingeblendet, sobald ihr Schiff Heimatschiff ist oder in der Flotte fliegt\n"
			   ";   generic crew of a parked ship: hidden instead of sent home, shown again once their ship is home or in the fleet\n"
			   "hide = {id}.disable\n"
			   "show = {id}.enable\n"
			   "fire = cqf {form:FC_QUST_Manager} \"FC_Script_FleetManager.FireCrewMember\" {id}\n"
			   "; Schiff in die aktive Flotte / aus ihr heraus (Fleet Commander nimmt dabei die Crew vom Schiff)\n"
			   ";   ship into / out of the active fleet (Fleet Commander takes the crew off the ship)\n"
			   "fleet_add = cqf {form:FC_QUST_Manager} \"FC_Script_FleetManager.AddShipToActiveFleet\" {id}\n"
			   "fleet_remove = cqf {form:FC_QUST_Manager} \"FC_Script_FleetManager.RemoveShipFromActiveFleet\" {id}\n"
			   "; ein Begleitschiff per GRV-Sprung zu dir holen (sonst kommt es erst beim naechsten Sprung), wie Fleet\n"
			   ";   Commanders MoveFleet es fuer jedes Schiff macht, aber nur fuer dieses ({target} = dein Heimatschiff)\n"
			   ";   bring one escort to you by grav jump, as Fleet Commander's MoveFleet does for each ship, but only this one\n"
			   ";   erst ausgeblendet: ein Schiff, das noch sichtbar woanders steht (z. B. am Boden in die Flotte genommen),\n"
			   ";   springt sonst nicht / first disabled: a ship still enabled elsewhere (added on the ground) would not jump\n"
			   "summon = fl:arrive {id} | {id}.cf \"ObjectReference.Disable\" 0 | {id}.cf \"ObjectReference.MoveNear\" {target} 2 1 2 | {id}.cf \"SpaceshipReference.EnableWithGravJump\""
			   " | cqf {form:FC_QUST_Manager} \"FC_Script_FleetManager.RefreshShipFollowerAI\" {id}"
			   " | cqf {form:FC_QUST_Manager} \"FC_Script_FleetManager.MoveAllCrewToShip\" {id}"
			   " | cqf {form:FC_QUST_Manager} \"FC_Script_FleetManager.ApplyFleeCombat\"\n"
			   "; falls das einzelne Schiff nicht ankommt: Fleet Commanders MoveFleet (versetzt alle Begleitschiffe)\n"
			   ";   if the one ship does not arrive: Fleet Commander's MoveFleet (moves every escort)\n"
			   "summon_all = cqf {form:FC_QUST_Manager} \"FC_Script_FleetManager.MoveFleet\" 1\n"
			   "; nach der Ankunft: Antrieb und KI des Schiffs ein, Crew und Pilot an Bord (Fleet Commanders Schritte)\n"
			   ";   after arrival: the ship's engines and AI on, crew and pilot aboard (Fleet Commander's steps)\n"
			   "settle = cqf {form:FC_QUST_Manager} \"FC_Script_FleetManager.MoveAllCrewToShip\" {id}"
			   " | cqf {form:FC_QUST_Manager} \"FC_Script_FleetManager.RefreshShipFollowerAI\" {id}\n";
		const auto at = t.find("@VERSION@");
		if (at != std::string::npos) t.replace(at, 9, std::to_string(kConfigVersion));  // the file stays as it is until the next change
		return t;
	}

	void Config::Parse(const std::string& a_text)
	{
		std::string section;
		for (auto line : Split(ToUtf8(a_text), '\n')) {
			line = Trim(line);
			if (line.empty() || line[0] == ';' || line[0] == '#') continue;
			if (line.front() == '[' && line.back() == ']') {
				section = Lower(Trim(line.substr(1, line.size() - 2)));
				continue;
			}
			const auto eq = line.find('=');
			if (eq == std::string::npos) continue;
			const std::string key = Lower(Trim(line.substr(0, eq))), value = Trim(line.substr(eq + 1));
			if (section == "general" && key == "version") version = std::atoi(value.c_str());
			else if (section == "status" && key == "shield_av") shieldAv = value;
			else if (section == "status" && key == "combat_script") combatScript = value != "0";
			else if (section == "status" && key == "stations") {
				stationWords.clear();
				for (const auto& n : Split(value, ';'))
					if (!Trim(n).empty()) stationWords.push_back(Trim(n));
			} else if (section == "commands") commands[key] = value;
		}
	}

	bool Config::IsStationName(const std::string& a_name) const
	{
		const std::string n = Lower(a_name);
		for (const auto& w : stationWords)
			if (!w.empty() && n.find(Lower(w)) != std::string::npos) return true;
		return false;
	}

	namespace
	{
		void ReplaceAll(std::string& a_text, const std::string& a_what, const std::string& a_with)
		{
			for (std::size_t p = 0; (p = a_text.find(a_what, p)) != std::string::npos; p += a_with.size()) a_text.replace(p, a_what.size(), a_with);
		}
	}

	bool Config::Has(Cmd a_cmd) const
	{
		const auto it = commands.find(CmdKey(a_cmd));
		return it != commands.end() && !Trim(it->second).empty();
	}

	std::vector<std::string> Config::Lines(Cmd a_cmd, const Args& a) const
	{
		std::vector<std::string> out;
		const auto               it = commands.find(CmdKey(a_cmd));
		if (it == commands.end() || Trim(it->second).empty()) return out;
		std::string all = it->second;
		ReplaceAll(all, "{id}", Hex8(a.id));
		ReplaceAll(all, "{target}", Hex8(a.target));
		ReplaceAll(all, "{ship}", Hex8(a.ship));
		ReplaceAll(all, "{value}", std::to_string(a.value));
		ReplaceAll(all, "{step}", std::to_string(a.step));
		for (std::size_t s = 0; s <= all.size();) {
			std::size_t e = all.find(" | ", s);
			if (e == std::string::npos) e = all.size();
			const std::string l = Trim(all.substr(s, e - s));
			if (!l.empty()) out.push_back(l);
			s = e + 3;
		}
		return out;
	}

	std::string Config::Resolve(const std::string& a_line, const std::function<bool(const std::string&, uint32_t&)>& a_lookup,
		const std::function<bool(const std::string&, float&)>& a_global)
	{
		for (std::size_t s = 0; s <= a_line.size();) {
			std::size_t e = a_line.find(" || ", s);
			if (e == std::string::npos) e = a_line.size();
			std::string alt = Trim(a_line.substr(s, e - s));
			s = e + 4;
			bool ok = !alt.empty();
			// {quest:EDID} / {form:EDID}: the console does not know the editor IDs of plugin forms (Fleet Commander's
			// quest: "Item 'FC_QUST_Manager' not found for parameter Quest"), so the form ID goes in
			for (const std::string tag : { "{quest:", "{form:" })
				for (std::size_t p; ok && (p = alt.find(tag)) != std::string::npos;) {
					const std::size_t q = alt.find('}', p);
					uint32_t          id = 0;
					if (q == std::string::npos || !a_lookup(alt.substr(p + tag.size(), q - p - tag.size()), id) || !id) ok = false;
					else alt.replace(p, q - p + 1, Hex8(id));
				}
			for (std::size_t p; ok && (p = alt.find("{global:")) != std::string::npos;) {
				const std::size_t q = alt.find('}', p);
				float             v = 0;
				if (q == std::string::npos || !a_global || !a_global(alt.substr(p + 8, q - p - 8), v)) ok = false;
				else {
					char buf[32];
					std::snprintf(buf, sizeof(buf), "%g", double(v));
					alt.replace(p, q - p + 1, buf);
				}
			}
			if (ok) return alt;
		}
		return {};
	}
}

// Fleet Link's data: what the game shows around the player's ship (contacts for the tactical map), the player's
// ships and crew, the settings and StarPhoneFleetLink.ini with the commands (console lines, as in Squad Link).
// Plain C++ without game or Windows headers, so the tests can use it.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace Fleet
{
	// ---- the tactical map ----

	enum class Kind { kShip, kStation, kCargo, kPlanet };
	// the player's own ship, a ship of the fleet (an escort), neutral, hostile
	enum class Side { kPlayer, kFleet, kNeutral, kEnemy };

	struct Item
	{
		std::string name;
		int         count = 1;
	};

	struct Contact
	{
		uint32_t    id = 0;  // the reference
		std::string name;
		Kind        kind = Kind::kShip;
		Side        side = Side::kNeutral;
		// position relative to the player's ship in metres, in the ship's frame: x right, y ahead, z up
		float       x = 0, y = 0, z = 0;
		float       hull = -1, shield = -1;  // 0..1, -1 unknown
		bool        targetGuessed = false;  // the game named no ship: the player's (a ship in a fight aims at the player)
		bool        combat = false;
		uint32_t    target = 0;  // the contact it is attacking (0: none or unknown)
		std::string pilot;       // ships: who flies it
		bool        hasPilot = true;
		// cargo: what is in it (empty and mass < 0: not read)
		std::vector<Item> items;
		float             mass = -1;
		int               value = -1;

		float Distance() const;
	};

	struct SpaceView
	{
		bool                 inSpace = false;  // the player flies or sits in a ship in space (else: the map is off)
		bool                 combat = false;
		bool                 landed = false;   // the home ship stands on a planet (or the player has none)
		bool                 docked = false;   // the home ship is docked
		uint32_t             dockedWith = 0;   // the ship it is docked with, as far as it can be told (0: not known)
		std::string          where;  // "Orbit Jemison", "Landed"
		std::vector<Contact> contacts;  // the player's ship is one of them (Side::kPlayer, at 0, 0, 0)
	};

	// a world offset (game axes: x east, y north, z up) turned into the frame of a ship with these angles
	// (radians, as the game keeps them on a reference: x pitch, y roll, z heading). Returns x right, y ahead, z up.
	void ToShipFrame(float a_dx, float a_dy, float a_dz, float a_pitch, float a_roll, float a_heading, float& a_x, float& a_y, float& a_z);

	// ---- ships and crew ----

	enum class Role { kPilot = 0, kWeapons = 1, kShields = 2, kTech = 3, kOther = 4 };
	inline constexpr int kRoleCount = 5;

	struct Skill
	{
		std::string name;
		int         rank = 0;  // 1..4
		Role        role = Role::kOther;
	};

	// the role a crew skill counts for (by its name, English or German): Piloting, the weapon systems, Shield Systems,
	// Starship Engineering / Aneutronic Fusion / Astrodynamics / Payloads; everything else is kOther. a_ship: false for
	// skills that do nothing on a ship.
	Role RoleOf(const std::string& a_skill, bool* a_ship = nullptr);

	struct CrewMember
	{
		uint32_t           id = 0;
		std::string        name;
		uint32_t           ship = 0;  // the ship they are assigned to (0: none, e.g. an outpost or unassigned)
		std::string        where;     // outpost / place when not on a ship
		std::string        place;     // where they are now, with the cell (for the log)
		bool               disabled = false;  // hidden by Fleet Link (generic crew of a parked ship)
		bool               generic = false;
		bool               outpost = false;  // on no ship, assigned to an outpost (where names it)  // hired at a bar (Crew_CrewTypeGeneric): the game cleans them up when sent away
		std::vector<Skill> skills;
		bool               dead = false;

		bool CanPilot() const;
		Role MainRole() const;  // the role of the highest ship skill (kOther without one)
	};

	enum class Directive { kShieldsDown = 0, kHullBreach = 1, kNoRetreat = 2, kUnknown = 3 };

	struct ShipInfo
	{
		uint32_t    id = 0;
		std::string name;
		uint32_t    base = 0;        // its base form (a refit at the shipyard makes a new one)
		bool        home = false;    // the player's home ship
		bool        fleet = true;    // in the active fleet (Fleet Commander), the home ship always
		bool        waiting = false; // taken into the fleet on the ground: Fleet Commander gets it once in space
		int         crewMax = -1;    // crew stations (-1 unknown)
		uint32_t    pilot = 0;       // the crew member flying it (home ship: the player, 0)
		float       hull = -1, shield = -1;
		float       distance = -1;   // how far it is from the player's ship (-1 unknown)
		int         follow = -1;     // Fleet Commander's follow distance in metres (-1 unknown)
		Directive   directive = Directive::kUnknown;  // Fleet Commander's directive (fleet-wide there)
		std::string where;
	};

	// ---- settings (saved with the phone, for every character) ----

	struct Settings
	{
		int  language = 0;          // 0 automatic, 1 German, 2 English
		bool illegal = false;       // "disable safety protocols": attack orders on neutral ships and stations
		bool allLabels = false;     // names of every contact on the map (else only the selected one)
		bool cargo = true;          // read what drifting cargo holds
		bool shieldWarn = true;     // a blinking warning when an escort's shields are down

		std::string Save() const;
		void        Load(const std::string& a_text);
	};

	std::string Hex8(uint32_t a_id);
	uint32_t    ParseHex(const std::string& a_text);  // 0 if none

	// the follow distances of Fleet Commander: its follow package reads the ship's value FC_AVIF_FollowDistance as an
	// index into these (its terminal offers 150 to 2500 m)
	inline constexpr int kDistances[] = { 150, 300, 450, 600, 750, 1000, 1250, 1500, 1750, 2000, 2500 };
	int DistanceStep(int a_metres);  // the index of the nearest step

	// ---- the commands: console lines in StarPhoneFleetLink.ini ----
	//   {id} = the ship or crew member, {target} = the contact attacked, {ship} = the ship a crew member goes to,
	//   {value} = the new distance (metres) or directive (0 jump at shields down, 1 jump at hull breach, 2 no retreat),
	//   {step} = the distance as Fleet Commander's index (0 = 150 m ... 10 = 2500 m)
	enum class Cmd { kAttack, kJump, kDistance, kDirective, kAssign, kUnassign, kPilot, kFire, kInventory, kFleetAdd, kFleetRemove, kSummon, kSummonAll, kSettle, kProvoke, kCalm, kStation, kSendHome, kUnstation, kHide, kShow, kCount };
	const char* CmdKey(Cmd a_cmd);

	inline constexpr int kConfigVersion = 22;

	struct Config
	{
		std::map<std::string, std::string> commands;
		std::string                        shieldAv = "ShipSystemShieldsHealth";  // [status] the ship's shield value
		std::vector<std::string>           stationWords = { "Station", "Starstation", "Starport", "Staryard", "Satellite", "The Eye", "The Key" };
		bool                               combatScript = true;  // [status] who attacks whom, from the game's script functions
		int                                version = 0;

		static Config      Defaults();
		void               Parse(const std::string& a_text);
		static std::string DefaultText();

		struct Args
		{
			uint32_t id = 0, target = 0, ship = 0;
			int      value = 0, step = 0;
		};
		std::vector<std::string> Lines(Cmd a_cmd, const Args& a_args) const;  // empty: not set up
		bool                     Has(Cmd a_cmd) const;
		bool                     IsStationName(const std::string& a_name) const;

		// {quest:EDID} -> the quest's form id, {global:EDID} -> the global's value; " || " alternatives: the first that
		// resolves ("" if none does)
		static std::string Resolve(const std::string& a_line, const std::function<bool(const std::string&, uint32_t&)>& a_lookup,
			const std::function<bool(const std::string&, float&)>& a_global = nullptr);
	};
}

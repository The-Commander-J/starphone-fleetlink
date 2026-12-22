// The Fleet Link app: a start page with three tiles (tactical map, fleet, crew board) and the options. It talks to
// the phone and the game only through Host, so the tests can drive it without the game.
//
// Threads: every App function runs under the caller's lock (the plugin holds one mutex for events). Pictures are
// drawn on the worker (Host::Post); the newest picture wins.
#pragma once

#include <atomic>

#include "core/draw.h"
#include "core/fleet.h"

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace Fleet
{
	inline constexpr const char* kAppId = "commanderj.fleetlink";
#ifndef FLEETLINK_VERSION
#	define FLEETLINK_VERSION "0.1.0"
#endif
	inline constexpr const char* kVersion = FLEETLINK_VERSION;  // 0.1.<commits>, from the build
	inline constexpr const char* kIniName = "StarPhoneFleetLink.ini";

	// the phone's event numbers and keys (StarPhoneAPI.h); the phone passes only these six keys to an app
	enum EventType { kOpen = 1, kClose = 2, kLink = 3, kKeyEvent = 4, kLanguage = 5, kPhone = 6, kText = 7, kDialog = 8, kTimer = 9, kFetch = 10 };
	enum KeyCode { kUp = 1, kDown = 2, kLeft = 3, kRight = 4, kEnter = 5, kBack = 6 };
	enum Scope { kGlobal = 0, kCharacter = 1 };

	struct Event
	{
		int         type = 0;
		std::string target;
		int         key = 0;
		int         value = 0;
		std::string text;
	};

	using Job = std::function<std::function<void()>()>;

	class Host
	{
	public:
		virtual ~Host() = default;
		virtual void SetPage(const std::string& a_json) = 0;
		virtual void SetImage(const std::string& a_name, const Image* a_image) = 0;  // any thread
		virtual bool StoreGet(int a_scope, const std::string& a_key, std::string& a_value) = 0;
		virtual bool StoreSet(int a_scope, const std::string& a_key, const std::string* a_value) = 0;  // nullptr removes
		// the game now: what is around the player's ship. false: no player (main menu)
		virtual bool Space(const Config& a_config, bool a_cargo, SpaceView& a_out) = 0;
		// the player's ships (the home ship first) and their crew, assigned or not
		virtual void Ships(std::vector<ShipInfo>& a_ships, std::vector<CrewMember>& a_crew) = 0;
		// crew Fleet Link has seen before: listed even when no ship or outpost holds them (Fleet Commander's
		// "dismiss" leaves them on no list at all)
		virtual void KnownCrew(const std::vector<uint32_t>&) {}
		// a held Ctrl on the PC (the phone passes only its six keys): every name on the map while it is held
		virtual bool CtrlHeld() { return false; }
		// the phone's data as JSON (kFetch answers): "photos" lists the pictures taken with the phone
		virtual void Fetch(const std::string&, const std::string&) {}
		virtual void Console(const std::string& a_line) = 0;
		virtual bool FormId(const std::string& a_editorId, uint32_t& a_id) = 0;
		virtual bool GlobalValue(const std::string&, float&) { return false; }
		// the player's home ship as the game names it, cheap enough to ask every few seconds (0: not known)
		virtual uint32_t HomeShipId() { return 0; }
		// the references with a crew list are read again at the next look (a refit may make a new ship reference)
		virtual void Rescan() {}
		virtual void SetTimer(const std::string& a_tag, uint32_t a_ms, bool a_repeat) = 0;  // 0 ms stops it
		virtual void Dialog(const std::string& a_tag, const std::string& a_title, const std::string& a_text, const std::string& a_button0,
			const std::string& a_button1) = 0;
		virtual void        Sound(const std::string& a_name) = 0;
		virtual bool        PreferGerman() = 0;
		virtual void        Post(Job a_job) = 0;
		virtual void        Log(const std::string& a_text) = 0;
		virtual void        CanvasSize(int& a_w, int& a_h) = 0;
		virtual std::string DataDir() = 0;  // UTF-8: the folder with StarPhoneFleetLink.ini (Data\SFSE\Plugins)
	};

	class App
	{
	public:
		explicit App(Host& a_host);

		void Start();  // after registering: settings, the ini

		// a phone event; the return value is the answer for a key (1 = used)
		int OnEvent(const Event& a_event);

		// the game began loading a save
		void OnGameLoad();

		enum class View { kHome, kRadar, kFleet, kBoard, kOptions, kNoCharacter };
		View                           CurrentView() const { return m_view; }
		const SpaceView&               Space() const { return m_space; }
		const std::vector<ShipInfo>&   Ships() const { return m_ships; }
		int                            DistanceOf(uint32_t a_ship) const;  // Fleet Commander's follow distance, metres
		Directive                      DirectiveOf(uint32_t a_ship) const;
		const std::vector<CrewMember>& Crew() const { return m_crew; }
		const Settings&                CurrentSettings() const { return m_settings; }
		const Config&                  CurrentConfig() const { return m_config; }
		uint32_t                       MapSelection() const { return m_mapSel; }
		bool                           MenuOpen() const { return m_menu.open; }
		// for the tests: the open menu's labels (with the right text), whether each can be chosen, and the selection
		std::vector<std::pair<std::string, bool>> MenuItems() const
		{
			std::vector<std::pair<std::string, bool>> out;
			for (const auto& it : m_menu.items) out.push_back({ it.button.label + "|" + it.button.right, it.button.enabled });
			return out;
		}
		int MenuSelection() const { return m_menu.sel; }
		int                            SelectedTile() const { return m_tile; }

	private:
		bool        German() const;
		std::string T(const char* a_de, const char* a_en) const { return German() ? a_de : a_en; }

		void LoadConfig();
		void DetectFleetCommander();
		bool   m_fc = true, m_fcKnown = false;  // Fleet Commander installed (true until asked)
		Config m_configAll;                     // the ini as read (m_config without Fleet Commander's commands if it is missing)
		bool LoadCharacter();  // false: no character
		void SaveCharacter();
		void Refresh(bool a_ships);  // the map (and the ships and crew) from the game
		void SaveSettings();

		// ---- the map ----
		std::vector<const Contact*> Cycle(bool a_fleet) const;  // up/down: the fleet; left/right: everything else
		const Contact*              Find(uint32_t a_id) const;
		const ShipInfo*             Ship(uint32_t a_id) const;
		bool                        Attackable(const Contact& a_c) const;  // hostile, or neutral with the protocols off
		bool                        Illegal(const Contact& a_c) const;
		std::vector<const Contact*> Escorts() const;  // fleet ships in space
		int                         RadarKey(int a_key);
		int                         FieldKey(int a_key);

		// a ship's settings that only Fleet Commander knows: remembered here (per character) after a command

		// ---- menus ----
		enum class Act { kNone, kAttackAll, kAttack, kAssign, kUnassign, kPilot, kSkills, kFire, kInventory, kJump };
		struct MenuItem
		{
			Button   button;
			Act      act = Act::kNone;
			uint32_t id = 0, other = 0;  // who, and the target or ship
		};
		struct OpenMenu
		{
			bool                  open = false;
			std::string           title, note;
			bool                  red = false;
			std::vector<MenuItem> items;
			int                   sel = 0;
		};
		int  MenuKey(int a_key);
		void RunAct(const MenuItem& a_item);
		Menu MenuScene() const;

		// ---- the fleet and the board ----
		std::vector<const ShipInfo*> FleetShips() const;  // home ship first, then the fleet, then the others
		int                          FleetKey(int a_key);
		// a ship's fields: on the map distance, directive, inventory, GRV jump; on the fleet page distance, directive,
		// inventory, picture
		std::vector<int>             FieldKinds(const ShipInfo& a_ship, bool a_map) const;
		std::vector<Field>           ShipFields(const ShipInfo& a_ship, bool a_map) const;
		int                          ShipFieldKey(const ShipInfo& a_ship, int a_key, bool a_map);

		// ship pictures from the phone's photos (paths, per character)
		void         ParsePhotos(const std::string& a_json);
		const Image* Picture(const std::string& a_path, bool a_thumb = false);  // nullptr while it loads (or unreadable)
		void         OpenPicker(const ShipInfo& a_ship);
		int          PickerKey(int a_key);

		struct BoardCard
		{
			enum Kind { kCrew, kNeedPilot, kAdd, kFull } kind = kCrew;
			uint32_t id = 0;  // crew member
		};
		struct BoardColumn
		{
			uint32_t               ship = 0;  // 0: the crew column (crew without a ship)
			std::vector<BoardCard> cards;     // in the drawn order
		};
		std::vector<BoardColumn> BoardColumns() const;
		std::string              TransferLock(uint32_t a_from, uint32_t a_to) const;  // why crew cannot move (empty: it can)
		void                     RefreshLists(bool a_ships);
		int                      BoardKey(int a_key);
		void                     OpenCardMenu(const BoardColumn& a_col, const BoardCard& a_card);
		const CrewMember*        Member(uint32_t a_id) const;
		std::string              RoleName(Role a_role, bool a_short = false) const;
		std::string              SkillLine(const CrewMember& a_m, bool a_pilot = false) const;

		int OptionsKey(int a_key);
		int HomeKey(int a_key);

		// ---- commands ----
		bool        Run(Cmd a_cmd, const Config::Args& a_args);  // false: not set up / not possible (a dialog is shown)
		void        NotSetUp(Cmd a_cmd);
		bool        RunLines(const std::vector<std::string>& a_lines);
		std::string DirectiveName(Directive a_d) const;
		Rgb         DirectiveColor(Directive a_d) const;

		void Show();
		void Redraw();
		void DrawHome(std::function<Image()>& a_draw, int a_w, int a_h);
		void DrawMap(std::function<Image()>& a_draw, int a_w, int a_h);
		void DrawShips(std::function<Image()>& a_draw, int a_w, int a_h);
		void DrawCrew(std::function<Image()>& a_draw, int a_w, int a_h);
		void DrawSettings(std::function<Image()>& a_draw, int a_w, int a_h);

		Host&    m_host;
		Settings m_settings;
		Config   m_config;
		View     m_view = View::kHome;
		bool     m_shown = false, m_optionsFromPhone = false;
		int      m_ticks = 0, m_anim = 0;

		// per character
		bool                     m_charLoaded = false;
		std::map<uint32_t, int>  m_distance;   // ship -> metres (set through Fleet Link)
		std::map<uint32_t, int>  m_directive;  // ship -> Directive
		std::map<uint32_t, std::string> m_picture;  // ship -> photo path
		std::map<uint32_t, int>  m_pilotOf;    // ship -> its pilot as set through Fleet Link (the id's bits; 0: none)
		std::map<uint32_t, int>  m_known;      // crew -> 1: seen as the player's crew (stamped: follows the save)
		std::map<uint32_t, int>  m_member;     // ship -> 1 added to / 0 taken out of the active fleet through Fleet Link / 2 waiting for space
		struct Regulars
		{
			uint32_t              pilot = 0;
			std::vector<uint32_t> crew;
		};
		std::map<uint32_t, Regulars> m_regulars;  // ship -> its regular crew, kept when it leaves the fleet
		std::map<uint32_t, int>      m_hold;      // ship -> tick until which its regulars show aboard (Fleet Commander takes them off and back)
		std::map<uint32_t, uint32_t> m_orders;   // escort -> the ship it was ordered to attack (the game does not tell)
		std::map<uint32_t, uint32_t> m_gameTarget;  // escort -> the target the game gives it (before the order wins)
		std::set<uint32_t>           m_launchTried;  // escorts brought over after the last start into space
		int                          m_leftTile = 0;  // start page, landscape: the left tile last chosen (map 0, crew board 2)
		std::map<uint32_t, int>      m_reengage;    // escort -> times the order was sent again after it broke off a fight
		std::map<uint32_t, int>      m_engage;      // escort -> attack lines sent again while it ignores its order
		std::set<uint32_t>           m_provoked;  // neutral ships marked for attack by order (calm when no order is left on them)
		std::set<uint32_t>           m_hostile;
		std::set<uint32_t>           m_fought;   // marked hostile ships seen in a fight: out of it again, they are neutral again  // ships attacked by order or seen taking damage: red on the map
		void                         MarkCombat();
		void                         Engage();
		void                         HoldCrew();
		void                         Provoke(uint32_t a_target);
		void                         LogOrders();  // the fight of each order, for the log (every 3 s while one runs)
		int                          m_watch = 0;  // checks while the app is closed (at most 60: 3 minutes)
		uint32_t                     m_restore = 0;  // the ship whose regular crew goes back aboard next
		// after adding or removing: whether Fleet Commander's count of active ships changed (it refuses beyond its limit)
		struct FleetCheck
		{
			uint32_t ship = 0;
			float    before = 0.0f;
			bool     add = false;
			bool     restore = false;  // the regulars go back once Fleet Commander has done it
			int      tries = 0;
		} m_check;
		void CheckFleetChange();
		// a command is on its way: the game (Fleet Commander's scripts) needs a moment; the cards, columns and rows
		// it touches show a spinner until the game shows the change (or about 12 s pass)
		struct Busy
		{
			Cmd      cmd = Cmd::kAssign;
			uint32_t crew = 0, ship = 0;
			int      age = 0;  // in steps of the "busy" timer (120 ms)
		};
		std::vector<Busy> m_busy;
		int               m_spin = 0;
		void              AddBusy(Cmd a_cmd, uint32_t a_crew, uint32_t a_ship);
		void              StepBusy();
		bool              FleetRemove(uint32_t a_ship);
		bool              FleetAdd(uint32_t a_ship);
		int               SpinFor(uint32_t a_crew, uint32_t a_ship) const;  // -1: not busy
		uint32_t          m_summon = 0;  // the ship to bring over once it has a pilot
		std::set<uint32_t> m_around;     // escorts around at the last look: one that turns up again gets engines, AI and crew
		bool              m_aroundKnown = false;
		bool              m_wasInSpace = false;
		bool              m_awaitSpace = false;  // polling the ground for the start into space  // the last look: a change to space brings escorts left behind on the ground
		uint32_t          m_settle = 0;  // the ship that just arrived: engines, AI and crew next
		void                         RestoreRegulars();
		void                         AwaitSpace(const std::string& a_name);  // from the ground: watch for the start into space
		void                         CaptureRegulars(uint32_t a_ship);  // who is aboard now becomes its regular crew
		// a new home ship: the game takes the old home ship's crew along; Fleet Link puts it back on the old ship (and
		// sends it to where it comes from), and looks again for 30 s (single crew members followed later before)
		struct HomeSwitch
		{
			uint32_t                from = 0, to = 0;
			std::map<uint32_t, int> crew;  // crew of the old home ship -> times put back
			std::map<uint32_t, std::string> place;  // where each was seen last (for the log)
			int                     looks = 0;
		};
		HomeSwitch                   m_switch;
		uint32_t                     m_lastHome = 0;
		std::map<uint32_t, uint32_t> m_lastShipOf;  // crew -> ship at the last look (before a switch)
		void                         StartHomeSwitch(uint32_t a_from, uint32_t a_to);
		// who is on the home ship and each parked ship, as last seen (this session only: form IDs of created forms
		// change with each load). Crew the game takes off without the player (a refit at the shipyard) goes back
		struct RosterEntry
		{
			uint32_t    ship = 0;
			std::string shipName;  // a refit may give the ship a new reference: found again by name
			uint32_t    base = 0;  // the ship's base form then: a refit makes a new one (else the player or the game took them off)
			int         tries = 0;
		};
		std::map<uint32_t, RosterEntry> m_roster;  // crew -> where
		int                             m_rosterTick = 0;
		void                            KeepRoster();
		// the game gives created forms (ships built or bought, hired crew: FFxxxxxx) new form IDs with each load; what
		// Fleet Link keeps per character is found again by the names saved with it
		std::map<uint32_t, std::string> m_names;  // id -> ship or crew name, as last seen
		bool                            m_remap = false;  // after loading the character: once the lists are read
		void                            Remap();
		void                         ShowHidden();
		std::set<uint32_t>           m_showing;  // generic crew asked to show, until the game shows them
		std::set<uint32_t>           m_hiding;   // generic crew of parked ships asked to hide, until the game hides them
		void                         StepHomeSwitch();
		bool                         Station(uint32_t a_crew, uint32_t a_ship, bool a_sendHome);  // the game's own assignment
		// game time (GameDaysPassed) of each change Fleet Link keeps, "member:0000ABCD": after loading an older save the
		// changes made later in the game are dropped, so the phone's character store follows the save
		std::map<std::string, double> m_time;
		void                          Stamp(const char* a_kind, uint32_t a_id);
		void                          NotePilot(uint32_t a_crew, uint32_t a_ship);  // a_ship 0: flies nothing now

		std::vector<std::string>        m_photos;  // the phone's photos, newest first
		std::map<std::string, Image>    m_images;  // decoded pictures (empty: unreadable)
		std::set<std::string>           m_loading;
		std::map<std::string, Image>    m_thumbs;
		bool                            m_pick = false, m_pickLarge = false;  // the album, one picture large
		int                             m_pickSel = 0;  // m_photos.size(): no picture
		uint32_t                        m_pickShip = 0;

		SpaceView               m_space;
		std::vector<ShipInfo>   m_ships;
		std::vector<CrewMember> m_crew;
		std::map<uint32_t, std::vector<Skill>> m_skillCache;  // crew -> the skills last read (the game gives them only while loaded)

		// the start page
		int  m_tile = 0;
		bool m_optionsSel = false;
		// the map
		uint32_t m_mapSel = 0;
		int      m_field = -1;  // the focused field of the selected escort (-1: the map)
		// the fleet
		int m_fleetSel = 0, m_fleetField = -1;
		// the board
		int m_col = 0, m_card = 0, m_first = 0;
		float m_scroll = 0.0f;  // the crew board's columns on screen, sliding towards m_first
		bool  m_sliding = false;
		bool m_skills = false;
		uint32_t m_skillsId = 0;
		// options
		int m_optSel = 0;

		OpenMenu m_menu;
		uint32_t m_pending = 0;  // the crew member a dialog asks about

		// drawing: the newest scene waits for the worker
		std::mutex             m_drawLock;
		std::function<Image()> m_nextDraw;
		bool                   m_drawQueued = false;
		std::atomic<int>       m_trace{ 0 };  // after loading: the next opens and pages in the log (0.1.99: the phone hung after a load)
		bool                   m_pageSet = false;
	};
}

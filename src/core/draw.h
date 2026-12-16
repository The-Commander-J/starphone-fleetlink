// Fleet Link's pages as pictures (canvas pages). The app fills in a scene; it is drawn here on the worker thread.
// Sizes follow the screen (docs: 636 x 566 on the test phone; s = 1 on a 737 pixel high landscape screen).
#pragma once

#include "core/canvas.h"
#include "core/fleet.h"

#include <string>
#include <utility>
#include <vector>

namespace Fleet
{
	using Prompts = std::vector<std::pair<std::string, std::string>>;  // key help: (key, label)

	// the colours every page shares
	namespace Ink
	{
		inline constexpr Rgb kGreen{ 79, 194, 122 }, kGreenLine{ 52, 150, 88 }, kBlue{ 74, 159, 224 }, kBlueLine{ 48, 128, 194 },
			kRed{ 255, 106, 85 }, kRedLine{ 214, 66, 44 }, kYellow{ 243, 198, 62 }, kYellowLine{ 184, 150, 47 }, kGrey{ 74, 82, 94 },
			kPlanet{ 201, 206, 214 };
	}

	// the contacts on the map: brighter and further apart than the page's colours, as the game's light, shadow and
	// reflections on the phone dull them (green and blue ran together next to the turquoise disc, 0.1.68): Michael's #00ff00, #0061ff, #ff0000
#ifndef FL_RADAR_FRIEND
#	define FL_RADAR_FRIEND 0, 255, 0
#	define FL_RADAR_NEUTRAL 0, 97, 255
#	define FL_RADAR_FOE 255, 0, 0
#	define FL_RADAR_HALO 0.55f
#endif
	namespace Radar
	{
		inline constexpr Rgb   kFriend{ FL_RADAR_FRIEND }, kNeutral{ FL_RADAR_NEUTRAL }, kFoe{ FL_RADAR_FOE };
		inline constexpr float kHalo = FL_RADAR_HALO;  // a dark disc behind each symbol
	}

	enum class Glyph { kNone, kInventory, kFleet, kShip, kWarn };

	struct Button
	{
		std::string label, right;  // right: a dim note at the right end (menus)
		bool        enabled = true, danger = false;
		Glyph       glyph = Glyph::kNone;
		Rgb         glyphColor = Ink::kGreen;
	};

	// a popup menu over the page; red = an illegal order
	struct Menu
	{
		bool                open = false;
		std::string         title, note;  // note: under the items (red when red)
		std::vector<Button> items;
		int                 sel = 0;
		bool                red = false;
	};

	struct Line
	{
		std::string text, right;
		Rgb         color{ 236, 236, 230 };
	};

	// ---- the start page: three tiles ----
	struct MapContact
	{
		uint32_t    id = 0;
		std::string name;
		Kind        kind = Kind::kShip;
		Side        side = Side::kNeutral;
		float       x = 0, y = 0, z = 0;  // metres in the player's ship frame
		bool        warn = false;          // shields down (fleet)
		uint32_t    target = 0;
	};

	struct TileShip  // the fleet tile: one row per ship
	{
		std::string name;
		float       hull = -1, shield = -1;
		bool        warn = false, noPilot = false;
		std::string directive;
		Rgb         directiveColor{};
	};

	struct Tile
	{
		std::string           title, count;
		std::vector<Line>     lines;
		std::vector<TileShip> ships;
		bool                  enabled = true;
		std::string           locked;  // shown on a disabled tile
		int                   preview = 0;  // 0 map, 1 ships, 2 board
		struct Badge
		{
			int         glyph = 0;  // 0 ship, 1 station, 2 cargo
			Rgb         color{};
			std::string text;
		};
		std::vector<Badge> badges;  // stacked page: the counts at the top right (symbol and number)
	};

	struct MiniColumn  // stacked page: the crew board in small (a ship and who is aboard)
	{
		std::string                               title;
		bool                                      free = false;  // the crew without a ship
		std::vector<std::pair<std::string, bool>> crew;          // name, flies it
	};

	struct HomeScene
	{
		std::string       header, right, combatLabel;
		bool              combat = false;
		std::vector<Tile> tiles;
		int               sel = 0;
		std::string       optionsLabel;  // the button under the tiles
		bool              optionsSel = false;
		Prompts           prompts;
		bool              stacked = false;  // landscape: map and crew board one over the other, the fleet the third column (tiles 0, 2 | 1)
		std::vector<MapContact> map;        // stacked: the live map in the tile
		float             mapRange = 1500, mapRing = 0;
		std::vector<MiniColumn> board;  // stacked: the live crew board in the tile
	};

	// ---- the tactical map ----

	struct Field  // a value changed with left / right (distance, directive), or a button
	{
		std::string label, value;
		Rgb         color{ 236, 236, 230 };
		bool        button = false, danger = false;
	};

	struct Panel
	{
		bool                                                    show = false;
		std::string                                             title, sub;
		Rgb                                                     titleColor{ 236, 236, 230 }, edge = Ink::kBlueLine;
		float                                                   hull = -2, shield = -2;  // -2: no bar, -1 unknown
		std::string                                             shieldText;  // instead of the shield bar ("ausgefallen")
		std::string                                             hullLabel = "Hull", shieldLabel = "Shield";
		Image                                                   photo;  // the ship's picture under its name
		bool                                                    photoSlot = false;   // the picture's place is shown (selectable)
		bool                                                    photoFocus = false;  // it has the focus
		std::string                                             photoEmpty;          // shown when there is no picture
		int                                                     spin = -1;           // a command on its way (-1: none)
		std::string                                             busyText;            // shown with the spinner
		std::vector<std::pair<std::string, std::vector<Line>>> sections;    // ANGEGRIFFEN VON, ZIEL, INHALT
		std::vector<std::string>                                more;        // per section: the noun for the lines that do not fit ("Angreifer": "+5 Angreifer"); empty: never cut
		std::vector<std::pair<std::string, std::string>>        facts;       // label, value (Gewicht, Wert)
		std::vector<std::pair<std::string, Rgb>>                chips;       // after the last fact: the roles on board (crew board)
		std::vector<Field>                                      fields;
		int                                                     field = -1;  // the focused field (-1: the map has the focus)
		std::string                                             hint;        // at the bottom ("Enter: Befehle für ...")
	};

	struct RadarScene
	{
		std::string             header, right, combatLabel;
		bool                    combat = false;
		std::vector<std::pair<Glyph, std::string>> legend;
		std::string             allNamesNote;
		std::vector<MapContact> contacts;
		uint32_t                sel = 0;
		bool                    allLabels = false;
		float                   ring = 750;  // the follow distance ring (metres)
		float                   range = 1500;
		int                     blink = 0;   // animation step (warnings blink)
		Panel                   panel;
		Menu                    menu;
		Prompts                 prompts;
		std::string             promptsLeft;
		std::string             empty;  // no contacts
	};

	// ---- the fleet: ships ----
	struct ShipRow
	{
		std::string name, sub, chip;
		Rgb         chipColor{}, bar{};
		bool        home = false, dashed = false;
		bool        piloted = false;  // a pilot aboard: ready to fly, a solid blue frame instead of the dashed one
		int         spin = -1;  // a command on its way: the spinner's step (-1: none)
	};

	// choosing a ship's picture from the phone's photos: an album of thumbnails, then one large (left / right)
	struct PhotoPicker
	{
		bool        open = false, large = false;
		std::string title, counter, empty;  // empty: shown instead of the large picture ("loading", "no photos yet")
		Image       photo;                  // the large one
		struct Thumb
		{
			Image       image;
			std::string label;  // instead of a picture ("No picture", "...")
			bool        stop = false;  // the stop sign above the label ("no picture")
		};
		std::vector<Thumb> thumbs;  // the visible ones, from the first shown row
		int                cols = 4, rows = 3, sel = -1;  // sel: index into thumbs
	};

	struct FleetScene
	{
		std::string          header, right;
		std::vector<ShipRow> rows;
		int                  sel = 0;
		Panel                panel;
		std::vector<Button>  actions;
		int                  action = -1;  // the focused action (-1: the list)
		Menu                 menu;
		PhotoPicker          picker;
		Prompts              prompts;
		std::string          empty;
	};

	// ---- the crew board ----
	struct Card
	{
		std::string name, sub;
		bool        pilot = false;  // green, with the plane
		bool        need = false;   // "pilot missing" (yellow, dashed)
		bool        add = false;    // "+ n free"
		bool        full = false;   // "full"
		int         spin = -1;      // a command on its way: the spinner's step (-1: none)
	};

	struct Column
	{
		std::string                                   title, count;
		Rgb                                           top = Ink::kBlueLine;
		std::vector<std::pair<std::string, Rgb>>      chips;  // WAF / SCH / TEC with their state colour
		std::vector<std::pair<std::string, std::vector<Card>>> groups;  // role heading, cards
		bool                                          crew = false;  // the first column (free crew)
		int                                           spin = -1;     // a command on its way (-1: none)
	};

	struct Skills
	{
		bool                                     open = false;
		std::string                              title, note;
		std::vector<std::pair<std::string, int>> rows;  // name, rank 1..4
	};

	struct BoardScene
	{
		std::string         header, right;
		std::vector<Column> columns;
		int                 first = 0;  // the first column shown after the crew column
		float               scroll = -1.0f;  // while sliding: the first column as a fraction (below 0: first)
		int                 col = 0, card = 0;  // the selected card: column, index over all its cards
		Menu                menu;
		Skills              skills;
		Prompts             prompts;
		std::string         promptsLeft;
	};

	// ---- options ----
	struct OptionRow
	{
		std::string label, desc, value;
		int         toggle = -1;     // -1: a choice (‹ value ›), 0 off, 1 on
		bool        warn = false;    // a warning triangle in front (grey, yellow when on)
		bool        danger = false;  // on = red
	};

	struct OptionsScene
	{
		std::string            header, right;
		std::vector<OptionRow> rows;
		int                    sel = 0;
		Prompts                prompts;
		std::string            promptsLeft;
		Rgb                    leftColor{ 150, 158, 168 };
		std::string            warning;  // a red box above the prompts (safety protocols off)
	};

	struct MessageScene
	{
		std::string header, title, text;
		Prompts     prompts;
	};

	Image DrawHome(const HomeScene& a_s, int a_w, int a_h);
	Image DrawRadar(const RadarScene& a_s, int a_w, int a_h);
	Image DrawFleet(const FleetScene& a_s, int a_w, int a_h);
	Image DrawBoard(const BoardScene& a_s, int a_w, int a_h);
	Image DrawOptions(const OptionsScene& a_s, int a_w, int a_h);
	Image DrawMessage(const MessageScene& a_s, int a_w, int a_h);

	// the map's projection (for the tests): a contact's point on the tilted plane and its symbol's height
	struct MapGeo
	{
		float cx = 0, cy = 0, rx = 0, ry = 0, range = 1500, zScale = 0;
		void  Project(float x, float y, float z, float& a_fx, float& a_fy, float& a_ty) const;  // foot and symbol y
	};
}

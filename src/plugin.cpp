// StarPhone Fleet Link: the SFSE plugin. Gets the StarPhone Pro Max API (include/StarPhoneAPI.h), registers the app and
// connects the phone and the game to the Fleet Link core (src/core/app.h).
//
// The game side (first build, to be checked in the game; the log says what was found):
//   - the tactical map: the references in the cell of the player's ship, found in the game's form table
//     (the cell's own list does not fit this game version), and the ships of running actors; a name from [status] stations makes one a station. Positions are turned into
//     the frame of the player's ship. Hull = the health value, shield = [status] shield_av (both as a share of the
//     maximum). A ship's target is its AI process target.
//   - hostility: a ship whose target is the player's ship or an escort (kept while it is around).
//   - the fleet: ships flown by hired crew or a teammate (escorts), the home ship, and ships whose crew list (extra
//     data 0xE2, as in Squad Link) holds hired crew.
//   - crew: actors in CurrentCrewFaction; their skills are their perks with ranks.
// Commands are console lines (from StarPhoneFleetLink.ini), run through Debug.ExecuteConsole as in Squad Link.
//
// Threads: the phone calls OnEvent on the game thread. Pictures are drawn on one worker thread; the app itself only
// runs under g_lock.

#include "RE/Starfield.h"
#include "SFSE/SFSE.h"

#include "StarPhoneAPI.h"
#include "core/app.h"

#ifndef FLEETLINK_BUILD
#	define FLEETLINK_BUILD "local"
#endif
#include "core/util.h"
#include "win/lang.h"

#include <algorithm>
#include <cctype>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string_view>
#include <thread>

namespace
{
	constexpr const char* kPhoneIni = "Data\\SFSE\\Plugins\\PhoneTest.ini";
	constexpr const char* kDataDir = "Data\\SFSE\\Plugins";

	// Debug.ExecuteConsole (native, as StarPhone Pro Max calls it: src/stats.cpp kExecuteConsole)
	constexpr REL::ID kExecuteConsole{ 117306 };

	const StarPhoneAPI* g_api = nullptr;
	int32_t             g_app = -1;
	std::mutex          g_lock;  // the app's state

	bool Has(std::size_t a_offset) { return g_api && g_api->size >= a_offset + sizeof(void*); }
#define HAS(fn) Has(offsetof(StarPhoneAPI, fn))

	RE::ActorValueInfo* ValueInfo(const std::string& a_editorId);
	void                Isolate(std::uint32_t a_ship);
	void                Arrive(std::uint32_t a_ship);

	// Fleet Link's own lines (the console does not know plugin editor IDs): "fl:global EDID value",
	// "fl:setav REFID EDID value"
	bool RunOwn(const std::string& a_line)
	{
		if (a_line.rfind("fl:", 0) != 0) return false;
		std::istringstream in(a_line.substr(3));
		std::string        op, a, b, c;
		in >> op >> a >> b >> c;
		bool ok = false;
		auto run = [&]() {
			if (op == "global") {
				if (auto* g = RE::TESForm::LookupByEditorID<RE::TESGlobal>(a.c_str())) {
					g->value = std::stof(b);
					ok = true;
				}
			} else if (op == "alarm" || op == "isolate") {
				Isolate(std::uint32_t(std::stoul(a, nullptr, 16)));
				ok = true;
			} else if (op == "arrive") {
				Arrive(std::uint32_t(std::stoul(a, nullptr, 16)));
				ok = true;
			} else if (op == "setav") {
				auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(std::uint32_t(std::stoul(a, nullptr, 16)));
				auto* av = ValueInfo(b);
				if (ref && av) {
					ref->SetActorValue(*av, std::stof(c));
					ok = true;
				}
			}
		};
		try {
			run();
		} catch (...) {
			ok = false;
		}
		REX::INFO("fleet link: {} ({})", a_line, ok ? "done" : "failed");
		return true;
	}

	void RunConsole(const std::string& a_line)
	{
		if (RunOwn(a_line)) return;
		REX::INFO("console: {}", a_line);
		RE::BSFixedString text{ a_line.c_str() };
		using fn_t = void (*)(void*, std::uint32_t, void*, const RE::BSFixedString*);
		reinterpret_cast<fn_t>(kExecuteConsole.address())(nullptr, 0, nullptr, &text);
	}

	// ---- helpers ----

	std::string RefName(RE::TESObjectREFR* a_ref)
	{
		const char* n = a_ref ? a_ref->GetDisplayFullName() : nullptr;
		return n ? n : "";
	}

	std::string FormName(RE::TESForm* a_form)
	{
		if (!a_form) return "";
		auto*       full = starfield_cast<RE::TESFullName*>(a_form);
		const char* n = full ? full->GetFullName() : nullptr;
		return n ? n : "";
	}

	std::string LocationName(RE::TESObjectREFR* a_ref)
	{
		RE::BGSLocation* loc = a_ref->GetCurrentLocation();
		if (!loc) loc = a_ref->GetEditorLocation();
		const char* n = loc ? loc->GetFullName() : nullptr;
		return n ? n : "";
	}

	RE::Actor* AsActor(RE::TESObjectREFR* a_ref) { return a_ref && a_ref->IsActor() ? static_cast<RE::Actor*>(a_ref) : nullptr; }

	// a value as a share of its maximum (-1: unknown)
	// (ships are references of a generic base form, not actors; references carry actor values too)
	float Share(RE::TESObjectREFR* a_ref, RE::ActorValueInfo* a_info)
	{
		if (!a_ref || !a_info) return -1;
		const float cur = a_ref->GetActorValue(*a_info), max = a_ref->GetPermanentActorValue(*a_info);
		return max > 0 ? std::clamp(cur / max, 0.0f, 1.0f) : -1;
	}

	RE::ActorValueInfo* ValueInfo(const std::string& a_editorId)
	{
		static std::map<std::string, RE::ActorValueInfo*> cache;
		const auto                                        it = cache.find(a_editorId);
		if (it != cache.end()) return it->second;
		auto* info = a_editorId.empty() ? nullptr : RE::TESForm::LookupByEditorID<RE::ActorValueInfo>(a_editorId.c_str());
		REX::INFO("actor value '{}': {}", a_editorId, info ? "found" : "not found");
		cache[a_editorId] = info;
		return info;
	}

	// the factions of hired crew and companions (as in Squad Link: CurrentCrewFaction 00014312 as The Gang's All
	// Here checks hired crew, AvailableCrewFaction, CurrentFollowerFaction)
	const std::vector<RE::TESFaction*>& CrewFactions()
	{
		static std::vector<RE::TESFaction*> out;
		static bool                         tried = false;
		if (!tried) {
			tried = true;
			if (auto* f = RE::TESForm::LookupByID<RE::TESFaction>(0x00014312)) out.push_back(f);
			for (const char* edid : { "CurrentCrewFaction", "AvailableCrewFaction", "CurrentFollowerFaction" })
				if (auto* f = RE::TESForm::LookupByEditorID<RE::TESFaction>(edid); f && std::find(out.begin(), out.end(), f) == out.end())
					out.push_back(f);
			REX::INFO("crew factions: {}", out.size());
			for (auto* f : out) REX::INFO("  faction {:08X} '{}'", f->GetFormID(), f->GetFormEditorID() ? f->GetFormEditorID() : "");
		}
		return out;
	}

	std::set<std::uint32_t> g_crewIds;  // everyone found as crew by the last read of ships and crew
	std::vector<std::uint32_t> g_knownCrew;  // crew the app has seen before (listed even when on no list)

	bool IsCrew(RE::Actor* a_actor)
	{
		if (!a_actor) return false;
		if (a_actor->boolBits.all(RE::Actor::BOOL_BITS::kPlayerTeammate) || g_crewIds.count(a_actor->GetFormID())) return true;
		for (auto* f : CrewFactions())
			if (a_actor->IsInFaction(f)) return true;
		return false;
	}

	std::string g_shieldAv = "ShipSystemShieldsHealth";

	// ---- crew lists on references (as in Squad Link / StarPhone Pro Max: extra data 0xE2) ----
	constexpr REL::ID kFindExtra{ 37878 };
	constexpr REL::ID kLookupHandle{ 35638 };
	constexpr REL::ID kReleaseRef{ 38742 };
	constexpr REL::ID kAllForms{ 883341 };

	const void* CrewExtra(const RE::TESForm* a_ref)
	{
		void* list = *reinterpret_cast<void* const*>(reinterpret_cast<const std::uint8_t*>(a_ref) + 0xC8);
		if (!list) return nullptr;
		using fn_t = void* (*)(void*, std::uint8_t);
		return reinterpret_cast<fn_t>(kFindExtra.address())(list, 0xE2);
	}

	std::vector<std::uint32_t> CrewHandles(const RE::TESForm* a_ref)
	{
		std::vector<std::uint32_t> out;
		const auto*                extra = static_cast<const std::uint8_t*>(CrewExtra(a_ref));
		if (!extra) return out;
		const auto  n = *reinterpret_cast<const std::uint32_t*>(extra + 0x18);
		const auto* h = *reinterpret_cast<const std::uint32_t* const*>(extra + 0x20);
		for (std::uint32_t i = 0; h && i < n && i < 256; ++i) out.push_back(h[i]);
		return out;
	}

	std::uint32_t HandleToId(std::uint32_t a_handle)
	{
		void* ref = nullptr;
		using fn_t = void** (*)(void**, const std::uint32_t*);
		reinterpret_cast<fn_t>(kLookupHandle.address())(&ref, &a_handle);
		if (!ref) return 0;
		const std::uint32_t id = static_cast<RE::TESForm*>(ref)->GetFormID();
		using rel_t = void (*)(void*);
		reinterpret_cast<rel_t>(kReleaseRef.address())(ref);
		return id;
	}

	// ---- the state between reads (cleared when a save loads) ----
	std::uint32_t                          g_home = 0;     // the player's home ship (the last one they were in)
	std::map<std::uint32_t, std::string>   g_escorts;      // ships seen flying with the player (id -> name)
	std::set<std::uint32_t>                g_hostile;      // ships seen attacking the player or an escort
	std::set<std::uint32_t>                g_ownShips;     // the player's ships other than the home ship (for the escort log)
	std::vector<std::uint32_t>             g_actorIds;     // every actor reference (from one pass over all forms)
	std::vector<std::uint32_t>             g_crewRefs;     // references with a crew list (ships, outposts)
	std::chrono::steady_clock::time_point  g_scanned{};

	void ResetGame()
	{
		g_home = 0;
		g_escorts.clear();
		g_hostile.clear();
		g_actorIds.clear();
		g_crewRefs.clear();
	}

	// ---- the tactical map ----

	// a fault in the game's data (a wrong offset in this game version) ends the step instead of the game; the log names it
	void LogFault(const char* a_step, std::uint32_t a_id)
	{
		static int n = 0;
		if (n < 20) ++n, REX::ERROR("{}: fault while reading {:08X}, skipped", a_step, a_id);
	}

	template <class F>
	bool Guard(const char* a_step, std::uint32_t a_id, F& a_f)
	{
		__try {
			a_f();
			return true;
		} __except (1) {
			LogFault(a_step, a_id);
			return false;
		}
	}

	// as Guard, without a line in the log (for probing memory)
	template <class F>
	bool Quiet(F& a_f)
	{
		__try {
			a_f();
			return true;
		} __except (1) {
			return false;
		}
	}

	// whether the game has the reference's 3D loaded (it is around the player). Read from the reference's loaded data
	// (TESObjectREFR + 0xB8, its first member the pointer, the 3D at +8); checked against the player's own ship.
	bool Loaded(RE::TESObjectREFR* a_ref)
	{
		bool yes = false;
		auto read = [&]() {
			const auto* data = *reinterpret_cast<const std::uint8_t* const*>(reinterpret_cast<const std::uint8_t*>(a_ref) + 0xB8);
			yes = data && *reinterpret_cast<void* const*>(data + 8) != nullptr;
		};
		return Guard("loaded", a_ref ? a_ref->GetFormID() : 0, read) && yes;
	}

	// where the game draws a loaded reference: the world transform of its 3D (NiAVObject: world at +0x80, its rotation
	// 3 rows of 4 floats, the translation at +0x30). The reference's own position lags or sits in another frame in
	// space (the last test: a ship 56 km away read as 16.7 km, and nothing moved).
	bool World3D(RE::TESObjectREFR* a_ref, float a_pos[3], float a_rot[9])
	{
		bool ok = false;
		auto read = [&]() {
			const auto* data = *reinterpret_cast<const std::uint8_t* const*>(reinterpret_cast<const std::uint8_t*>(a_ref) + 0xB8);
			const auto* obj = data ? *reinterpret_cast<const std::uint8_t* const*>(data + 8) : nullptr;
			if (!obj) return;
			const auto* m = reinterpret_cast<const float*>(obj + 0x80);
			for (int i = 0; i < 3; ++i) a_pos[i] = m[12 + i];
			if (a_rot)
				for (int r = 0; r < 3; ++r)
					for (int c = 0; c < 3; ++c) a_rot[r * 3 + c] = m[r * 4 + c];
			ok = std::isfinite(a_pos[0]) && std::isfinite(a_pos[1]) && std::isfinite(a_pos[2]);
		};
		return Guard("3d", a_ref ? a_ref->GetFormID() : 0, read) && ok;
	}

	// the references in the cell of the player's ship, from the game's table of all forms (the cell's own list does not
	// fit this game version). The table is walked in slices, a full round in about 8 refreshes; a new cell is walked
	// at once.
	struct CellScan
	{
		const RE::TESObjectCELL*   cell = nullptr;
		std::uint64_t              at = 0;
		std::vector<std::uint32_t> building, done;
	};
	CellScan g_cellScan;

	// ---- who attacks whom: the game's own script function SpaceshipReference.GetCombatTarget ----
	// The game keeps ship fights out of what CommonLibSF reads (the pilots' process target stays empty), and has no
	// address for IsHostileToActor in this version. Its script function does know: Fleet Link finds that native
	// function in the script engine's type of SpaceshipReference and calls it directly (no script, no callback).
	struct ScriptCombat
	{
		bool                                          searched = false;
		RE::BSScript::NF_util::NativeFunctionBase*    target = nullptr;    // GetCombatTarget
		RE::BSScript::NF_util::NativeFunctionBase*    inCombat = nullptr;  // IsInCombat
		int                                           faults = 0, logged = 0;
		std::uintptr_t                                lo = 0, hi = 0;    // the game's module
		alignas(16) std::byte                         stackDummy[0x1000]{};
	};
	ScriptCombat g_sc;

	bool InGame(std::uintptr_t a_p) { return a_p >= g_sc.lo && a_p < g_sc.hi; }

	// the quests whose aliases hold a reference (ExtraAliasInstanceArray, 0x80). Its layout is not known for this game
	// version: the words of the extra and the blocks they point to (two levels) are searched for quest forms
	// the aliases holding a reference (ExtraAliasInstanceArray, 0x80): each quest with the alias name, when it can be
	// read (empty if not). The layout is not known for this game version: the words of the extra and the blocks they
	// point to (two levels) are searched for quest forms; the name is a string beside the quest (in the same block, or
	// in a block the neighbouring words point to: the alias)
	struct AliasRef
	{
		std::uint32_t quest = 0;
		std::string   name;
	};
	std::vector<AliasRef> AliasQuests(const RE::TESForm* a_ref)
	{
		std::vector<AliasRef> out;
		const std::uint8_t*   extra = nullptr;
		auto                  find = [&]() {
			void* list = *reinterpret_cast<void* const*>(reinterpret_cast<const std::uint8_t*>(a_ref) + 0xC8);
			if (!list) return;
			using fn_t = void* (*)(void*, std::uint8_t);
			extra = reinterpret_cast<const std::uint8_t*>(reinterpret_cast<fn_t>(kFindExtra.address())(list, 0x80));
		};
		if (!Quiet(find) || !extra) return out;
		auto plausible = [](std::uintptr_t q) { return q >= 0x10000 && q <= 0x7FFFFFFFFFFF && !(q & 7); };
		auto questId = [&](std::uintptr_t q) -> std::uint32_t {
			if (!plausible(q)) return 0;
			std::uint32_t id = 0;
			auto check = [&]() {
				auto* f = reinterpret_cast<RE::TESForm*>(q);
				const auto fid = f->GetFormID();
				if (fid && RE::TESForm::LookupByID(fid) == f && f->GetFormType() == RE::FormType::kQUST) id = fid;
			};
			Quiet(check);
			return id;
		};
		// an identifier-like string (an alias name) held as a BSFixedString in the block's first words
		auto nameIn = [&](std::uintptr_t a_block) -> std::string {
			if (!plausible(a_block)) return {};
			for (std::size_t o = 0; o <= 0x30; o += 8) {
				char buf[48]{};
				auto read = [&]() {
					const char* c = reinterpret_cast<const RE::BSFixedString*>(a_block + o)->c_str();
					if (!c) return;
					for (std::size_t k = 0; k < sizeof(buf) - 1 && c[k]; ++k) buf[k] = c[k];
				};
				if (!Quiet(read)) continue;
				const std::size_t n = std::strlen(buf);
				if (n < 4 || n >= sizeof(buf) - 1) continue;
				bool ok = true;
				for (std::size_t k = 0; k < n; ++k) ok = ok && (std::isalnum(static_cast<unsigned char>(buf[k])) || buf[k] == '_');
				if (ok) return buf;
			}
			return {};
		};
		auto word = [&](const std::uint8_t* a_block, std::ptrdiff_t a_off) -> std::uintptr_t {
			std::uintptr_t q = 0;
			if (a_off < 0) return 0;
			auto peek = [&]() { q = *reinterpret_cast<const std::uintptr_t*>(a_block + a_off); };
			return Quiet(peek) ? q : 0;
		};
		std::function<void(const std::uint8_t*, std::size_t, std::size_t, int)> scan;
		scan = [&](const std::uint8_t* a_block, std::size_t a_from, std::size_t a_size, int a_depth) {
			for (std::size_t off = a_from; off < a_size; off += 8) {
				std::uintptr_t q = 0;
				auto           peek = [&]() { q = *reinterpret_cast<const std::uintptr_t*>(a_block + off); };
				if (!Quiet(peek)) return;
				if (const auto id = questId(q)) {
					std::string name = nameIn(reinterpret_cast<std::uintptr_t>(a_block));
					if (name.empty()) name = nameIn(word(a_block, std::ptrdiff_t(off) + 8));
					if (name.empty()) name = nameIn(word(a_block, std::ptrdiff_t(off) - 8));
					bool dup = false;
					for (const auto& e : out) dup = dup || (e.quest == id && e.name == name);
					if (!dup) out.push_back({ id, name });
					continue;
				}
				if (a_depth >= 2 || !plausible(q)) continue;
				scan(reinterpret_cast<const std::uint8_t*>(q), 0, a_depth == 0 ? 0x80 : 0x30, a_depth + 1);
			}
		};
		scan(extra, 0x18, 0x48, 0);
		return out;
	}

	// a native function of a script type: its object (vtable in the game) names itself at +0x10 / +0x18
	RE::BSScript::NF_util::NativeFunctionBase* FindNative(const char* a_type, const char* a_name)
	{
		if (!g_sc.lo) {
			const auto base = reinterpret_cast<std::uintptr_t>(REX::W32::GetModuleHandleW(nullptr));
			auto       read = [&]() {
				const auto nt = base + *reinterpret_cast<const std::uint32_t*>(base + 0x3C);
				g_sc.lo = base;
				g_sc.hi = base + *reinterpret_cast<const std::uint32_t*>(nt + 0x18 + 0x38);
			};
			if (!base || !Guard("module", 0, read)) return nullptr;
		}
		auto* game = RE::GameVM::GetSingleton();
		auto* vm = game ? game->GetVM() : nullptr;
		if (!vm) return nullptr;
		RE::BSTSmartPointer<RE::BSScript::ObjectTypeInfo> type;
		if (!vm->GetScriptObjectType(RE::BSFixedString(a_type), type) || !type) {
			REX::INFO("combat script: no script type {}", a_type);
			return nullptr;
		}
		// where the type keeps its functions is not known for this game version: the type's own block, and every block
		// it points to (two levels), searched for a function object that names itself
		const auto* self = reinterpret_cast<const std::uint8_t*>(type.get());
		auto isFunction = [&](std::uintptr_t q) -> bool {
			if (q < 0x10000 || q > 0x7FFFFFFFFFFF || (q & 7)) return false;
			bool hit = false;
			auto check = [&]() {
				if (!InGame(*reinterpret_cast<const std::uintptr_t*>(q))) return;
				const char* n = reinterpret_cast<const RE::BSFixedString*>(q + 0x10)->c_str();
				const char* c = reinterpret_cast<const RE::BSFixedString*>(q + 0x18)->c_str();
				hit = n && c && _stricmp(n, a_name) == 0 && _stricmp(c, a_type) == 0;
			};
			return Quiet(check) && hit;
		};
		std::set<std::uintptr_t> seen;
		std::size_t              budget = 400000;  // words looked at, at most (once per game start)
		std::function<RE::BSScript::NF_util::NativeFunctionBase*(const std::uint8_t*, std::size_t, int)> search;
		search = [&](const std::uint8_t* a_block, std::size_t a_size, int a_depth) -> RE::BSScript::NF_util::NativeFunctionBase* {
			if (!seen.insert(reinterpret_cast<std::uintptr_t>(a_block)).second) return nullptr;
			for (std::size_t off = 0; off < a_size && budget; off += 8, --budget) {
				std::uintptr_t q = 0;
				auto           peek = [&]() { q = *reinterpret_cast<const std::uintptr_t*>(a_block + off); };
				if (!Quiet(peek)) break;  // past what can be read
				if (isFunction(q)) {
					auto* f = reinterpret_cast<RE::BSScript::NF_util::NativeFunctionBase*>(q);
					return f->GetIsNative() ? f : nullptr;
				}
				if (a_depth < 2 && q >= 0x10000 && q <= 0x7FFFFFFFFFFF && !(q & 7) && !InGame(q))
					if (auto* f = search(reinterpret_cast<const std::uint8_t*>(q), a_depth == 0 ? 0x2000 : 0x400, a_depth + 1)) return f;
			}
			return nullptr;
		};
		if (auto* f = search(self, 0x100, 0)) return f;
		REX::INFO("combat script: {}.{} not found", a_type, a_name);
		return nullptr;
	}

	// a native script function of SpaceshipReference without arguments, called on a ship; false: not called
	bool CallShipNative(RE::BSScript::NF_util::NativeFunctionBase* a_fn, RE::TESObjectREFR* a_ship, RE::BSScript::Variable& a_result)
	{
		if (!a_fn || g_sc.faults >= 3 || !a_ship) return false;
		bool ok = false;
		auto call = [&]() {
			auto* game = RE::GameVM::GetSingleton();
			auto* vm = game ? game->GetVM() : nullptr;
			auto* vmInt = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!vm || !vmInt) return;
			const auto& handles = vm->GetObjectHandlePolicy();
			const auto  type = static_cast<std::uint32_t>(RE::FormType::kREFR);
			const auto  handle = handles.GetHandleForObject(type, a_ship);
			if (handle == handles.EmptyHandle()) return;
			RE::BSTSmartPointer<RE::BSScript::ObjectTypeInfo> info;
			if (!vm->GetScriptObjectType(RE::BSFixedString("SpaceshipReference"), info) || !info) return;
			RE::BSTSmartPointer<RE::BSScript::Object> object;
			if (!vm->FindBoundObject(handle, "SpaceshipReference", false, object, false) && vm->CreateObject(info->name, object) && object)
				vmInt->BindObject(object, handle, false);
			if (!object) return;
			RE::BSScript::Variable self;
			self = std::move(object);
			self.SetComplexType(info.get());
			// a frame of our own: no arguments to read; its stack is a blank block
			alignas(16) std::byte frame[sizeof(RE::BSScript::StackFrame)]{};
			*reinterpret_cast<void**>(frame) = g_sc.stackDummy;
			ok = a_fn->MarshallAndDispatch(self, *vmInt, 0, a_result, *reinterpret_cast<const RE::BSScript::StackFrame*>(frame));
		};
		if (!Guard("combat script call", a_ship->GetFormID(), call)) {
			if (++g_sc.faults >= 3) REX::INFO("combat script: off after 3 faults");
			return false;
		}
		return ok;
	}

	void FindCombatNatives()
	{
		if (g_sc.searched) return;
		g_sc.searched = true;
		auto find = [&]() {
			g_sc.target = FindNative("SpaceshipReference", "GetCombatTarget");
			g_sc.inCombat = FindNative("SpaceshipReference", "IsInCombat");
		};
		Guard("combat script find", 0, find);
	}

	// an assault alarm on a neutral ship (fl:alarm REFID), with the game's own consequences (bounty, its faction and
	// security turn hostile: as if the player attacked it). Only the people aboard the player's ship are kept out of it:
	// passengers of the target's crime faction (tourists of a passenger mission) would turn on the crew, so they leave
	// that faction first, and their alarm is stopped right after
	std::string CrimeFaction(std::uint32_t a_ship)
	{
		static RE::BSScript::NF_util::NativeFunctionBase* getCrime = nullptr;
		static bool                                       searched = false;
		FindCombatNatives();
		if (!searched) {
			searched = true;
			auto find = [&]() { getCrime = FindNative("SpaceshipReference", "GetCrimeFaction"); };
			Guard("crime find", 0, find);
		}
		auto* ship = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_ship);
		RE::BSScript::Variable r;
		if (!ship || !CallShipNative(getCrime, ship, r)) return "?";
		std::string out = "none";
		auto        read = [&]() {
			if (r.is<RE::BSScript::Object>())
				if (const auto obj = RE::BSScript::get<RE::BSScript::Object>(r)) {
					auto* vm = RE::GameVM::GetSingleton()->GetVM();
					if (auto* f = static_cast<RE::TESForm*>(vm->GetObjectHandlePolicy().GetObjectForHandle(static_cast<std::uint32_t>(RE::FormType::kFACT), obj->GetHandle())))
						out = std::format("{:08X}", f->GetFormID());
					else out = "set";
				}
		};
		Guard("crime read", a_ship, read);
		return out;
	}

	// the owner of a ship as the game's scripts see it (ObjectReference.GetActorOwner / GetActorRefOwner /
	// GetFactionOwner, called without arguments): for the log, to tell the player's ships from one a quest took back
	// (the Prototype Ship stays in SQ_PlayerShip's PlayerShips list after it is handed over)
	struct ShipOwner
	{
		std::string text;       // for the log
		int         mine = -1;  // 1: the player owns it (actor 00000007 or the player 00000014), 0: not, -1: not known
	};
	ShipOwner ShipOwners(RE::TESObjectREFR* a_ship)
	{
		static RE::BSScript::NF_util::NativeFunctionBase *actorOwner = nullptr, *refOwner = nullptr, *factionOwner = nullptr;
		static bool                                       searched = false;
		FindCombatNatives();
		if (!searched) {
			searched = true;
			auto find = [&]() {
				actorOwner = FindNative("ObjectReference", "GetActorOwner");
				refOwner = FindNative("ObjectReference", "GetActorRefOwner");
				factionOwner = FindNative("ObjectReference", "GetFactionOwner");
			};
			Guard("owner find", 0, find);
			REX::INFO("ship owner: GetActorOwner {}, GetActorRefOwner {}, GetFactionOwner {}", actorOwner ? "found" : "not found",
				refOwner ? "found" : "not found", factionOwner ? "found" : "not found");
		}
		auto one = [&](RE::BSScript::NF_util::NativeFunctionBase* a_fn, RE::FormType a_type) -> std::string {
			if (!a_fn) return "-";
			RE::BSScript::Variable r;
			if (!CallShipNative(a_fn, a_ship, r)) return "?";
			std::string out = "none";
			auto        read = [&]() {
				if (r.is<RE::BSScript::Object>())
					if (const auto obj = RE::BSScript::get<RE::BSScript::Object>(r)) {
						auto* vm = RE::GameVM::GetSingleton()->GetVM();
						if (auto* f = static_cast<RE::TESForm*>(vm->GetObjectHandlePolicy().GetObjectForHandle(static_cast<std::uint32_t>(a_type), obj->GetHandle())))
							out = std::format("{:08X}", f->GetFormID());
						else out = "set";
					}
			};
			Guard("owner read", a_ship->GetFormID(), read);
			return out;
		};
		ShipOwner   o;
		const auto  actor = one(actorOwner, RE::FormType::kNPC_), ref = one(refOwner, RE::FormType::kACHR), faction = one(factionOwner, RE::FormType::kFACT);
		o.text = std::format("actor {}, actor ref {}, faction {}", actor, ref, faction);
		auto known = [](const std::string& a_v) { return a_v != "-" && a_v != "?" && a_v != "set"; };
		if (actor == "00000007" || ref == "00000014") o.mine = 1;
		else if (known(actor) && known(ref)) o.mine = 0;
		return o;
	}

	void RunConsole(const std::string& a_line);

	void Isolate(std::uint32_t a_ship)
	{
		auto* ship = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_ship);
		if (!ship) return;
		const std::string crime = CrimeFaction(a_ship);
		const std::string id = std::format("{:08X}", a_ship);
		std::vector<std::uint32_t> aboard;
		if (crime != "none" && crime != "?" && crime != "set") {
			auto* faction = RE::TESForm::LookupByID<RE::TESFaction>(std::uint32_t(std::stoul(crime, nullptr, 16)));
			auto* player = RE::PlayerCharacter::GetSingleton();
			// the actors Fleet Link knows (one pass over all forms), each on its own: walking the cell faulted (0.1.48)
			auto* cell = player ? player->parentCell : nullptr;
			if (faction && cell)
				for (const auto aid : g_actorIds) {
					auto look = [&]() {
						auto* act = RE::TESForm::LookupByID<RE::Actor>(aid);
						if (!act || act == player || act->parentCell != cell || act->IsDead()) return;
						bool crew = false;
						for (auto* f : CrewFactions()) crew = crew || act->IsInFaction(f);
						if (!crew && act->IsInFaction(faction)) aboard.push_back(aid);
					};
					Quiet(look);
				}
		}
		for (const auto p : aboard) {
			auto* act = RE::TESForm::LookupByID<RE::TESObjectREFR>(p);
			REX::INFO("alarm: {:08X} '{}' aboard is of the target's crime faction {}: out of it", p, act ? RefName(act) : std::string(), crime);
			RunConsole(std::format("{:08X}.cf \"Actor.RemoveFromFaction\" {}", p, crime));
		}
		RunConsole(id + ".cf \"SpaceshipReference.SendAssaultAlarm\"");
		REX::INFO("alarm: {} '{}' (crime faction {}), {} aboard kept out", id, RefName(ship), crime, aboard.size());
		if (aboard.empty()) return;
		// whatever reached them anyway: their alarm off, twice (the console's script calls may run a moment later)
		std::thread([aboard]() {
			for (const int ms : { 700, 3000 }) {
				std::this_thread::sleep_for(std::chrono::milliseconds(ms));
				for (const auto p : aboard) RunConsole(std::format("{:08X}.cf \"Actor.StopCombatAlarm\"", p));
			}
		}).detach();
	}

	// a summoned ship's state, for the log: where it is, whether it is landed, shown, loaded
	std::string ShipState(std::uint32_t a_ship, bool* a_disabled = nullptr, bool* a_landed = nullptr, bool* a_loaded = nullptr)
	{
		std::string out = "not found";
		auto        read = [&]() {
			auto* r = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_ship);
			if (!r) return;
			const bool dis = r->IsDisabled(), landed = r->IsSpaceshipLanded();
			if (a_disabled) *a_disabled = dis;
			if (a_landed) *a_landed = landed;
			if (a_loaded) *a_loaded = Loaded(r);
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* own = player ? player->GetSpaceship() : nullptr;
			out = std::format("cell {:08X}{} landed {} docked {} in space {} disabled {} loaded {} where '{}'",
				r->parentCell ? r->parentCell->GetFormID() : 0, own && own->parentCell == r->parentCell ? " (ours)" : "",
				int(landed), int(r->IsSpaceshipDocked()), int(r->IsInSpace(false)), int(dis), int(Loaded(r)), LocationName(r));
		};
		if (!Guard("ship state", a_ship, read)) out = "fault";
		return out;
	}

	// a summon: the ship's state before and after the jump; a ship still hidden then is shown with its AI on (a ship
	// taken into the fleet on the ground did not appear in space, 0.1.51)
	void Arrive(std::uint32_t a_ship)
	{
		REX::INFO("arrive: {:08X} before the jump: {}", a_ship, ShipState(a_ship));
		std::thread([a_ship]() {
			const auto id = std::format("{:08X}", a_ship);
			std::this_thread::sleep_for(std::chrono::milliseconds(2500));
			bool        dis = false, landed = false, loaded = false;
			std::string state;
			{
				std::lock_guard lk(g_lock);
				state = ShipState(a_ship, &dis, &landed, &loaded);
			}
			REX::INFO("arrive: {} after 2500 ms: {}", id, state);
			if (!dis) return;
			REX::INFO("arrive: {} still hidden; shown with its AI on", id);
			RunConsole(id + ".cf \"ObjectReference.Enable\" 0");
			RunConsole(id + ".cf \"SpaceshipReference.EnableAI\" 1 0");
			RunConsole(id + ".cf \"SpaceshipReference.EvaluatePackage\" 1");
		}).detach();
	}

	// the player's home ship as the game sets it (Game.GetPlayerHomeSpaceShip): right after a new one is chosen at a
	// ship technician, before the player has boarded it (player->GetSpaceship() names the ship last flown).
	// Falls back to that ship when the script function cannot be called.
	RE::TESObjectREFR* HomeShip(RE::PlayerCharacter* a_player)
	{
		static RE::BSScript::NF_util::NativeFunctionBase* fn = nullptr;
		static bool                                       searched = false;
		static int                                        faults = 0;
		RE::TESObjectREFR* flown = a_player ? a_player->GetSpaceship() : nullptr;
		if (!searched) {
			searched = true;
			auto find = [&]() { fn = FindNative("Game", "GetPlayerHomeSpaceShip"); };
			Guard("home ship find", 0, find);
			REX::INFO("home ship: Game.GetPlayerHomeSpaceShip {}", fn ? "found" : "not found, the ship last flown counts");
		}
		if (!fn || faults >= 3) return flown;
		RE::TESObjectREFR* home = nullptr;
		bool               ok = false;
		auto call = [&]() {
			auto* vmInt = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			auto* vm = RE::GameVM::GetSingleton() ? RE::GameVM::GetSingleton()->GetVM() : nullptr;
			if (!vmInt || !vm) return;
			RE::BSScript::Variable self, result;  // a global function: no object
			alignas(16) std::byte  frame[sizeof(RE::BSScript::StackFrame)]{};
			*reinterpret_cast<void**>(frame) = g_sc.stackDummy;
			ok = fn->MarshallAndDispatch(self, *vmInt, 0, result, *reinterpret_cast<const RE::BSScript::StackFrame*>(frame));
			if (ok && result.is<RE::BSScript::Object>())
				if (const auto obj = RE::BSScript::get<RE::BSScript::Object>(result)) {
					const auto type = static_cast<std::uint32_t>(RE::FormType::kREFR);
					home = static_cast<RE::TESObjectREFR*>(vm->GetObjectHandlePolicy().GetObjectForHandle(type, obj->GetHandle()));
				}
		};
		if (!Guard("home ship call", 0, call)) {
			if (++faults >= 3) REX::INFO("home ship: script function off after 3 faults");
			return flown;
		}
		static std::uint32_t logged = 0;
		const std::uint32_t  id = home ? home->GetFormID() : 0;
		if (id != logged) {
			logged = id;
			REX::INFO("home ship: the game names {:08X} '{}' (call {}; last flown {:08X})", id, home ? RefName(home) : std::string(), ok ? "ok" : "refused",
				flown ? flown->GetFormID() : 0);
		}
		return home ? home : flown;
	}

	// the ship a ship fights (0: none, or not known)
	std::uint32_t CombatTarget(RE::TESObjectREFR* a_ship)
	{
		FindCombatNatives();
		RE::BSScript::Variable result;
		const bool             ok = CallShipNative(g_sc.target, a_ship, result);
		std::uint32_t          out = 0;
		auto                   read = [&]() {
			if (ok && result.is<RE::BSScript::Object>())
				if (const auto obj = RE::BSScript::get<RE::BSScript::Object>(result)) {
					auto*      vm = RE::GameVM::GetSingleton()->GetVM();
					const auto type = static_cast<std::uint32_t>(RE::FormType::kREFR);
					if (auto* ref = static_cast<RE::TESObjectREFR*>(vm->GetObjectHandlePolicy().GetObjectForHandle(type, obj->GetHandle()))) out = ref->GetFormID();
				}
		};
		Guard("combat script result", a_ship ? a_ship->GetFormID() : 0, read);
		if (g_sc.target && a_ship && g_sc.logged < 30 && (out || g_sc.logged < 5)) {
			++g_sc.logged;
			REX::INFO("combat script: {:08X} '{}' -> {:08X} (call {})", a_ship->GetFormID(), RefName(a_ship), out, ok ? "ok" : "refused");
		}
		return out;
	}

	// whether the ship itself fights (its script: SpaceshipReference.IsInCombat); -1: not known
	int ShipInCombat(RE::TESObjectREFR* a_ship)
	{
		FindCombatNatives();
		RE::BSScript::Variable result;
		if (!CallShipNative(g_sc.inCombat, a_ship, result) || !result.is<bool>()) return -1;
		return RE::BSScript::get<bool>(result) ? 1 : 0;
	}

	void ScanCell(const RE::TESObjectCELL* a_cell)
	{
		auto* map = *reinterpret_cast<std::uint8_t**>(kAllForms.address());
		if (!map || !a_cell) return;
		auto&      sc = g_cellScan;
		const bool fresh = sc.cell != a_cell;
		if (fresh) sc = CellScan{ a_cell };
		auto* lock = reinterpret_cast<RE::BSReadWriteLock*>(map + 0x30);
		lock->LockRead();
		const auto* entries = *reinterpret_cast<const std::uint8_t* const*>(map + 0x10);
		const auto  capacity = std::min<std::uint64_t>(*reinterpret_cast<const std::uint64_t*>(map + 0x18), 1ull << 26);
		if (sc.at >= capacity) {
			sc.done.swap(sc.building);
			sc.building.clear();
			sc.at = 0;
		}
		const std::uint64_t end = fresh ? capacity : std::min(capacity, sc.at + capacity / 8 + 1);
		auto                walk = [&]() {
			for (std::uint64_t i = sc.at; entries && i < end; ++i) {
				const auto* e = entries + i * 0x18;
				if (*reinterpret_cast<const std::int32_t*>(e + 0x10) == -1) continue;
				const auto* form = *reinterpret_cast<const RE::TESForm* const*>(e + 8);
				if (!form || *reinterpret_cast<const std::uint32_t*>(e) != form->GetFormID()) continue;
				const auto type = form->GetFormType();
				if (type != RE::FormType::kREFR && type != RE::FormType::kACHR) continue;
				auto*       ref = const_cast<RE::TESObjectREFR*>(static_cast<const RE::TESObjectREFR*>(form));
				const auto* base = ref->GetBaseObject().get();
				// ships (generic base forms) anywhere count too: in orbit the other ships are not in the cell of ours
				if (ref->parentCell == a_cell || (base && base->GetFormType() == RE::FormType::kGBFM)) sc.building.push_back(form->GetFormID());
			}
		};
		const bool ok = Guard("cell scan", 0, walk);
		lock->UnlockRead();
		sc.at = ok ? end : capacity;
		if (fresh) {
			sc.done.swap(sc.building);
			sc.building.clear();
			sc.at = 0;
		}
	}

	// ---- planets: what the game knows of the planet we orbit (diagnostic, once per space cell) ----
	// The script functions give no planet position (Planet and SpaceshipReference on the CK wiki), so this looks at
	// what the game itself holds: the planet manager's current planet, the planet the ship belongs to, the locations
	// above the ship's, and every kind of reference in the cell, with or without 3D, near or far.
	void LogPlanetProbe(RE::TESObjectREFR* a_ship)
	{
		// once per place, 5 s after arriving (0.1.71 looked at once: the whole orbit sits in one 'GalaxyCell', and
		// the planet's surroundings were not loaded yet)
		static std::uint32_t                         logged = 0, pending = 0;
		static std::chrono::steady_clock::time_point since{};
		if (!a_ship) return;
		std::uint32_t place = 0;
		{
			auto get = [&]() { if (auto* l = a_ship->GetCurrentLocation()) place = l->GetFormID(); };
			Guard("planet place", a_ship->GetFormID(), get);
		}
		const auto now = std::chrono::steady_clock::now();
		if (place == logged) return;
		if (place != pending) {
			pending = place, since = now;
			return;
		}
		if (now - since < std::chrono::seconds(5)) return;
		logged = place;
		const RE::TESObjectCELL* cell = a_ship->parentCell;

		auto formLine = [](std::uint32_t a_id) {
			std::string out = std::format("{:08X}", a_id);
			auto look = [&]() {
				if (auto* f = a_id ? RE::TESForm::LookupByID(a_id) : nullptr) {
					const char* ed = f->GetFormEditorID();
					out += std::format(" '{}' type {:02X} ed '{}'", FormName(f), std::uint32_t(f->GetFormType()), ed ? ed : "");
				}
			};
			Guard("planet form", a_id, look);
			return out;
		};
		{
			const char* ed = nullptr;
			auto        get = [&]() { ed = cell->GetFormEditorID(); };
			Guard("cell name", cell->GetFormID(), get);
			REX::INFO("planet: cell {:08X} '{}'", cell->GetFormID(), ed ? ed : "");
		}
		{
			std::uint32_t current = 0;
			auto          get = [&]() {
				if (auto* m = RE::BGSPlanet::Manager::GetSingleton()) current = m->currentPlanetFormId;
			};
			if (Guard("planet manager", 0, get)) REX::INFO("planet: manager current {}", formLine(current));
		}
		{
			std::int32_t  planet = 0, second = 0;
			std::uint64_t ret = 0;
			auto          get = [&]() { ret = RE::BGSPlanet::ResolvePlanetFromRef(a_ship, &planet, &second); };
			if (Guard("planet of ship", a_ship->GetFormID(), get))
				REX::INFO("planet: of our ship -> {:X}, planet {} second {}", ret, formLine(std::uint32_t(planet)), formLine(std::uint32_t(second)));
		}
		{
			auto walk = [&]() {
				RE::BGSLocation* loc = a_ship->GetCurrentLocation();
				for (int i = 0; loc && i < 6; ++i) {
					const char* ed = loc->GetFormEditorID();
					REX::INFO("planet: location {} {:08X} '{}' ed '{}'", i, loc->GetFormID(), loc->GetFullName() ? loc->GetFullName() : "", ed ? ed : "");
					loc = loc->parentLocation.get();
				}
			};
			Guard("planet locations", a_ship->GetFormID(), walk);
		}
		// every kind of reference in the cell: one line per base form (at most 80), the nearest of each
		struct KindSeen { int n = 0; float dist = -1; std::uint32_t ref = 0; bool has3d = false; float d3[3]{}; };
		std::map<std::uint32_t, KindSeen> kinds;
		float o3[3]{};
		const bool own3d = World3D(a_ship, o3, nullptr);
		const auto origin = a_ship->GetPosition();
		for (const auto* list : { &g_cellScan.done, &g_cellScan.building })
			for (const auto id : *list) {
				auto look = [&]() {
					auto* r = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
					if (!r || r == a_ship || (r->parentCell != cell && !Loaded(r))) return;
					const auto* base = r->GetBaseObject().get();
					const std::uint32_t bid = base ? base->GetFormID() : 0;
					const auto p = r->GetPosition();
					const float dx = p.x - origin.x, dy = p.y - origin.y, dz = p.z - origin.z;
					const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
					KindSeen& k = kinds[bid];
					++k.n;
					if (k.dist < 0 || dist < k.dist) {
						k.dist = dist, k.ref = id;
						float p3[3];
						k.has3d = own3d && World3D(r, p3, nullptr);
						if (k.has3d) k.d3[0] = p3[0] - o3[0], k.d3[1] = p3[1] - o3[1], k.d3[2] = p3[2] - o3[2];
					}
				};
				Guard("planet cell", id, look);
			}
		REX::INFO("planet: {} kinds of reference around, ship at {:.0f} {:.0f} {:.0f}", kinds.size(), origin.x, origin.y, origin.z);
		int lines = 0;
		for (const auto& [bid, k] : kinds) {
			if (++lines > 80) break;
			auto* r = RE::TESForm::LookupByID<RE::TESObjectREFR>(k.ref);
			std::string name;
			auto get = [&]() { if (r) name = RefName(r); };
			Guard("planet name", k.ref, get);
			std::uint32_t refCell = 0;
			auto getCell = [&]() { if (r && r->parentCell) refCell = r->parentCell->GetFormID(); };
			Guard("planet cell of", k.ref, getCell);
			REX::INFO("planet: base {} x{} nearest {:08X} '{}' cell {:08X} at {:.0f}{}", formLine(bid), k.n, k.ref, name, refCell, k.dist,
				k.has3d ? std::format(" (3D {:.0f} {:.0f} {:.0f})", k.d3[0], k.d3[1], k.d3[2]) : std::string(" (no 3D)"));
		}
	}

	// which way the ship's nose points in the 3D's rotation: its second column or its second row. Things that do not
	// move (stations, rocks, markers) drift past opposite to the ship's flight, which runs along its nose; each clear
	// drift is a vote (a target ahead was drawn at the right, 0.1.54)
	struct Axes
	{
		bool                                          rows = true;  // as NiCamera reads its own: rotate[0] ahead
		int                                           votesRows = 0, votesColumns = 0;
		std::map<std::uint32_t, std::array<float, 3>> last;
		const RE::TESObjectCELL*                      cell = nullptr;
	} g_axes;

	void CheckAxes(const std::vector<RE::TESObjectREFR*>& a_refs, RE::TESObjectREFR* a_ship, const float a_o3[3], const float a_rot[9])
	{
		auto& ax = g_axes;
		if (ax.cell != a_ship->parentCell) ax.last.clear(), ax.cell = a_ship->parentCell;
		std::map<std::uint32_t, std::array<float, 3>> now;
		float sum[3]{};
		int   n = 0;
		for (RE::TESObjectREFR* r : a_refs) {
			if (r == a_ship || now.size() >= 300) continue;
			auto look = [&]() {
				if (r->IsActor() || r->IsDisabled()) return;
				const auto* base = r->GetBaseObject().get();
				if (!base || base->GetFormType() == RE::FormType::kGBFM) return;  // ships move on their own
				float p[3];
				if (!World3D(r, p, nullptr)) return;
				const std::array<float, 3> rel{ p[0] - a_o3[0], p[1] - a_o3[1], p[2] - a_o3[2] };
				now[r->GetFormID()] = rel;
				if (const auto it = ax.last.find(r->GetFormID()); it != ax.last.end()) {
					for (int i = 0; i < 3; ++i) sum[i] += rel[i] - it->second[i];
					++n;
				}
			};
			Quiet(look);
		}
		ax.last.swap(now);
		if (n < 3) return;
		const float d[3]{ -sum[0] / n, -sum[1] / n, -sum[2] / n };  // our own move
		const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
		if (len < 15.0f) return;
		const float col[3]{ a_rot[1], a_rot[4], a_rot[7] }, row[3]{ a_rot[3], a_rot[4], a_rot[5] };  // the nose: the second axis
		const float dc = (d[0] * col[0] + d[1] * col[1] + d[2] * col[2]) / len, dr = (d[0] * row[0] + d[1] * row[1] + d[2] * row[2]) / len;
		const float same = col[0] * row[0] + col[1] * row[1] + col[2] * row[2];
		if (same > 0.9f) return;  // flying straight along an axis: both readings agree
		const bool before = ax.rows;
		if (dr > 0.8f && dc < 0.6f) ++ax.votesRows;
		else if (dc > 0.8f && dr < 0.6f) ++ax.votesColumns;
		else return;
		ax.rows = ax.votesRows > ax.votesColumns + 1 ? true : ax.votesColumns > ax.votesRows + 1 ? false : ax.rows;
		static int logged = 0;
		if (logged < 20 || before != ax.rows) {
			++logged;
			REX::INFO("map: nose check: moved {:.0f} along columns {:.2f} rows {:.2f} (votes columns {} rows {}); nose from the {}{}", len, dc, dr,
				ax.votesColumns, ax.votesRows, ax.rows ? "rows" : "columns", before != ax.rows ? " (changed)" : "");
		}
	}

	// the ship the home ship is docked with: the nearest other ship the game runs actors on, within 200 m (docked
	// ships touch; the game does not say which one it is)
	std::uint32_t DockedWith(RE::TESObjectREFR* a_ship)
	{
		std::uint32_t best = 0;
		float         bestD = 200.0f;
		auto*         lists = RE::ProcessLists::GetSingleton();
		if (!lists) return 0;
		const auto o = a_ship->GetPosition();
		for (const auto& h : lists->highActorHandles) {
			const auto ptr = h.get();
			RE::Actor* a = ptr.get();
			if (!a || a->IsDeleted()) continue;
			RE::TESObjectREFR* s = nullptr;
			auto               get = [&]() { s = a->GetSpaceship(); };
			if (!Guard("ship of actor", a->GetFormID(), get) || !s || s == a_ship || s->parentCell != a_ship->parentCell) continue;
			const auto  p = s->GetPosition();
			const float d = std::sqrt((p.x - o.x) * (p.x - o.x) + (p.y - o.y) * (p.y - o.y) + (p.z - o.z) * (p.z - o.z));
			if (d < bestD) bestD = d, best = s->GetFormID();
		}
		static std::uint32_t logged = 1;
		if (best != logged) REX::INFO("docked with {:08X} ({:.0f} m)", best, best ? bestD : 0.0f), logged = best;
		return best;
	}

	bool GameSpace(const Fleet::Config& a_config, bool a_cargo, Fleet::SpaceView& a_out)
	{
		a_out = {};
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !player->parentCell) return false;
		g_shieldAv = a_config.shieldAv;
		a_out.where = LocationName(player);
		RE::TESObjectREFR* ship = HomeShip(player);
		{
			static int logged = -1;
			const int  now = player->IsInCombat() ? 1 : 0;
			if (now != logged) REX::INFO("player in combat (game): {}", now), logged = now;
		}
		if (!ship || !ship->parentCell) {
			a_out.landed = true;  // no ship to fly: crew moves as on the ground
			return true;
		}
		g_home = ship->GetFormID();
		if (const auto w = LocationName(ship); !w.empty()) a_out.where = w;
		{
			// the map is for space; no combat badge on the ground. Landed / docked come from the ship, "in space"
			// from the game's own check (the first test in orbit was taken for landed)
			const bool landed = ship->IsSpaceshipLanded(), docked = ship->IsSpaceshipDocked();
			const bool space = ship->IsInSpace(false), playerSpace = player->IsInSpace(false);
			static std::string logged;
			const std::string  state = std::format("ship {:08X} cell {:08X} landed {} docked {} in space {} (player {}) where '{}' (player '{}')",
				 g_home, ship->parentCell->GetFormID(), int(landed), int(docked), int(space), int(playerSpace), a_out.where, LocationName(player));
			if (state != logged) REX::INFO("{}", state), logged = state;
			a_out.landed = !space && !playerSpace && landed;
			a_out.docked = docked;
			if (docked) a_out.dockedWith = DockedWith(ship);
			if (docked || a_out.landed) return true;
		}
		a_out.inSpace = true;

		auto*      avs = RE::ActorValue::GetSingleton();
		auto*      health = avs ? avs->health : nullptr;
		auto*      shield = ValueInfo(a_config.shieldAv);
		const auto origin = ship->GetPosition();
		const auto angle = ship->GetAngle();
		float      o3[3]{}, rot[9]{};
		const bool own3d = World3D(ship, o3, rot);
		static std::set<std::uint32_t> loggedTypes;

		// what is around: the references of the cell from the form table, plus the ships of the actors the game runs
		std::vector<RE::TESObjectREFR*> refs{ ship };
		std::set<RE::TESObjectREFR*>    seen{ ship };
		ScanCell(ship->parentCell);
		LogPlanetProbe(ship);
		const bool ownLoaded = Loaded(ship);  // else the loaded check does not fit this game version: our cell only
		for (const auto* list : { &g_cellScan.done, &g_cellScan.building })
			for (const auto id : *list)
				if (auto* r = RE::TESForm::LookupByID<RE::TESObjectREFR>(id); r && r->parentCell && !seen.count(r)) {
					// around us: loaded by the game and not disabled ("in space" holds for ships all over the galaxy)
					const bool in = r->parentCell == ship->parentCell || (ownLoaded && Loaded(r) && !r->IsDisabled());
					if (in && seen.insert(r).second) refs.push_back(r);
				}
		if (auto* lists = RE::ProcessLists::GetSingleton())
			for (const auto& h : lists->highActorHandles) {
				const auto ptr = h.get();
				RE::Actor* a = ptr.get();
				if (!a || a == player || a->IsDeleted()) continue;
				RE::TESObjectREFR* s = nullptr;
				auto               get = [&]() { s = a->GetSpaceship(); };
				if (!Guard("ship of actor", a->GetFormID(), get) || !s || !seen.insert(s).second) continue;
				if (s->parentCell != ship->parentCell) continue;
				refs.push_back(s);
			}
		if (own3d) CheckAxes(refs, ship, o3, rot);
		const bool rows = g_axes.rows;
		for (RE::TESObjectREFR* r : refs) {
			const std::uint32_t rid = r->GetFormID();
			Fleet::Contact c;
			bool           keep = false;
			auto           body = [&]() {
			if (r->IsDeleted() || r->IsDisabled()) return;
			float dx, dy, dz;
			float p3[3];
			const bool has3d = own3d && World3D(r, p3, nullptr);
			if (own3d && !has3d && r != ship) return;  // not drawn: not around
			if (has3d) dx = p3[0] - o3[0], dy = p3[1] - o3[1], dz = p3[2] - o3[2];
			else {
				const auto p = r->GetPosition();
				dx = p.x - origin.x, dy = p.y - origin.y, dz = p.z - origin.z;
			}
			const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
			if (r != ship && dist > (has3d ? 500000.0f : 30000.0f)) return;  // beyond any map range (3D: the unit is still to be seen)
			c.id = rid;
			c.name = RefName(r);
			if (own3d) {
				// into the frame of our ship: its 3D's axes, Bethesda's way: the first points right, the second
				// is the nose, the third up (0.1.60 took the first as the nose: ships dead ahead were drawn 90°
				// to the left, so the nose is the second and the first right; first x second = third holds in the
				// log). Columns or rows: see CheckAxes
				const float* a = rot;
				const float  f0 = rows ? a[3] : a[1], f1 = rows ? a[4] : a[4], f2 = rows ? a[5] : a[7];  // nose
				const float  r0 = rows ? a[0] : a[0], r1 = rows ? a[1] : a[3], r2 = rows ? a[2] : a[6];  // right
				const float  u0 = rows ? a[6] : a[2], u1 = rows ? a[7] : a[5], u2 = rows ? a[8] : a[8];  // up
				c.y = dx * f0 + dy * f1 + dz * f2;
				c.x = dx * r0 + dy * r1 + dz * r2;
				c.z = dx * u0 + dy * u1 + dz * u2;
			} else Fleet::ToShipFrame(dx, dy, dz, angle.x, angle.y, angle.z, c.x, c.y, c.z);
			const auto* rbase = r->GetBaseObject().get();
			const bool  shipRef = r->IsActor() || (rbase && rbase->GetFormType() == RE::FormType::kGBFM);  // ships: generic base forms
			if (shipRef) {
				if (RE::Actor* a = AsActor(r); a && a->IsDead()) return;
				c.kind = a_config.IsStationName(c.name) ? Fleet::Kind::kStation : Fleet::Kind::kShip;
				c.hull = Share(r, health);
				c.shield = Share(r, shield);
				if (c.hull == 0) return;  // a wreck
				RE::Actor* pilot = r == ship ? nullptr : r->GetSpaceshipPilot();
				// the ship's fight is its pilot's (the ship itself is no actor)
				RE::Actor* brain = AsActor(r) ? AsActor(r) : pilot;
				if (brain) {
					c.combat = brain->IsInCombat();
					if (brain->currentProcess)
						if (const auto t = brain->currentProcess->target.get()) {
							c.target = t->GetFormID();
							// a pilot aims at a ship's pilot or the player: count it as that ship
							if (auto* ta = AsActor(t.get()))
								if (auto* ts = ta->GetSpaceship(); ts && ts != r) c.target = ts->GetFormID();
						}
				}
				// the game's script function knows the ship's fight (the pilot's process target stays empty)
				if (a_config.combatScript && r != ship) {
					if (const auto t = CombatTarget(r)) c.target = t;
					// in a fight without a ship to name: GetCombatTarget names ships only, and a ship that attacks the
					// player aims at the player (an actor), so the player's ship is its target
					else if (ShipInCombat(r) == 1 && ship) {
						c.combat = true;
						c.target = ship->GetFormID();
						c.targetGuessed = true;
					}
				}
				{
					// for the log: whenever a ship takes up another target (or drops it), at most 300 lines
					static std::map<std::uint32_t, std::uint32_t> lastTarget;
					static int                                    lines = 0;
					auto [lt, added] = lastTarget.try_emplace(rid, 0u);
					if (lt->second != c.target && lines < 300) {
						++lines;
						auto* tr = c.target ? RE::TESForm::LookupByID<RE::TESObjectREFR>(c.target) : nullptr;
						REX::INFO("combat: {:08X} '{}' targets {:08X} '{}' (in combat {}){}", rid, c.name, c.target, tr ? RefName(tr) : std::string(), c.combat ? 1 : 0,
							c.targetGuessed ? " (in a fight, no ship named: the player)" : "");
					}
					lt->second = c.target;
				}
				c.hasPilot = pilot != nullptr;
				if (pilot) c.pilot = RefName(pilot);
				if (r != ship && has3d && g_ownShips.count(rid)) {
					// an escort of the player's around: where it is, whether it moves, who flies it (every 5 s, 3 min)
					struct Seen { float p[3]{}; std::chrono::steady_clock::time_point at{}, last{}; int lines = 0; };
					static std::map<std::uint32_t, Seen> seenShips;
					const auto now = std::chrono::steady_clock::now();
					auto [it, fresh] = seenShips.try_emplace(rid);
					Seen& e = it->second;
					if (fresh || now - e.last > std::chrono::seconds(30)) {
						// (back) around: log from now on, the first line at once
						e.lines = 0;
						e.at = now - std::chrono::seconds(5);
						std::copy(p3, p3 + 3, e.p);
					}
					e.last = now;
					if (now - e.at >= std::chrono::seconds(5) && e.lines < 36) {
						const float mx = p3[0] - e.p[0], my = p3[1] - e.p[1], mz = p3[2] - e.p[2];
						const float secs = std::chrono::duration<float>(now - e.at).count();
						std::uint32_t target = 0;
						if (brain && brain->currentProcess)
							if (const auto t = brain->currentProcess->target.get()) target = t->GetFormID();
						REX::INFO("escort {:08X} '{}': {:.0f} m from us, moved {:.0f} m in {:.0f} s, hull {:.0f}% shield {:.0f}%, pilot {:08X} {}, {} crew aboard, combat {} target {:08X}{}",
							rid, c.name, dist, std::sqrt(mx * mx + my * my + mz * mz), e.lines ? secs : 0.0f, c.hull * 100, c.shield * 100, pilot ? pilot->GetFormID() : 0,
							pilot ? RefName(pilot) : std::string("(none)"), CrewHandles(r).size(), brain ? (brain->IsInCombat() ? 1 : 0) : -1, target,
							AsActor(r) ? " (actor)" : "");
						++e.lines;
						e.at = now;
						std::copy(p3, p3 + 3, e.p);
					}
				}
				if (r == ship) c.side = Fleet::Side::kPlayer, c.x = c.y = c.z = 0;
				else if (IsCrew(pilot)) {
					c.side = Fleet::Side::kFleet;
					g_escorts[c.id] = c.name;
				} else c.side = Fleet::Side::kNeutral;
			} else {
				const auto* base = r->GetBaseObject().get();
				const auto  type = base ? base->GetFormType() : RE::FormType::kNONE;
				if (type != RE::FormType::kCONT) {
					// for the log: what else lies around in space (planets, debris, ...)
					if (loggedTypes.insert(std::uint32_t(type)).second && loggedTypes.size() < 40)
						REX::INFO("map: reference {:08X} '{}' base {:08X} type {:02X} at {:.0f} m not shown", c.id, c.name,
							base ? base->GetFormID() : 0, std::uint32_t(type), dist);
					return;
				}
				if (c.name.empty()) c.name = FormName(const_cast<RE::TESBoundObject*>(base));
				c.kind = Fleet::Kind::kCargo;
				c.side = Fleet::Side::kNeutral;
				if (a_cargo) {
					float mass = 0;
					int   value = 0;
					r->ForEachInventoryItem([&](const RE::BGSInventoryItem& it) {
						int n = 0;
						for (const auto& st : it.stacks) n += int(st.count);
						Fleet::Item item;
						item.name = FormName(it.object);
						item.count = std::max(1, n);
						if (auto* w = starfield_cast<RE::TESWeightForm*>(static_cast<RE::TESForm*>(it.object))) mass += w->weight * float(item.count);
						if (auto* v = starfield_cast<RE::TESValueForm*>(static_cast<RE::TESForm*>(it.object))) value += v->value * item.count;
						if (!item.name.empty()) c.items.push_back(item);
						return RE::BSContainer::ForEachResult::kContinue;
					});
					c.mass = mass;
					c.value = value;
				}
			}
			keep = true;
			};
			if (Guard("map", rid, body) && keep) a_out.contacts.push_back(std::move(c));
		}

		// hostile: attacking us or an escort (and stays so while it is around)
		std::set<std::uint32_t> ours;
		for (const auto& c : a_out.contacts)
			if (c.side == Fleet::Side::kPlayer || c.side == Fleet::Side::kFleet) ours.insert(c.id);
		for (auto& c : a_out.contacts) {
			if (c.side != Fleet::Side::kNeutral || c.kind == Fleet::Kind::kCargo) continue;
			if (c.target && ours.count(c.target)) g_hostile.insert(c.id);
			if (g_hostile.count(c.id)) c.side = Fleet::Side::kEnemy;
			if (c.side == Fleet::Side::kEnemy) a_out.combat = true;
		}
		static std::size_t logged = std::size_t(-1);
		if (logged != a_out.contacts.size()) {
			logged = a_out.contacts.size();
			REX::INFO("map: {} contacts around {:08X} ({})", a_out.contacts.size(), g_home, a_out.where);
		}
		return true;
	}

	// ---- ships and crew ----

	void ScanForms()
	{
		auto*      map = *reinterpret_cast<std::uint8_t**>(kAllForms.address());
		const auto now = std::chrono::steady_clock::now();
		if (!map || (!g_actorIds.empty() && now - g_scanned < std::chrono::minutes(5))) return;
		g_actorIds.clear();
		g_crewRefs.clear();
		g_scanned = now;
		auto* lock = reinterpret_cast<RE::BSReadWriteLock*>(map + 0x30);
		lock->LockRead();
		const auto* entries = *reinterpret_cast<const std::uint8_t* const*>(map + 0x10);
		const auto  capacity = *reinterpret_cast<const std::uint64_t*>(map + 0x18);
		for (std::uint64_t i = 0; entries && i < capacity && i < (1ull << 26); ++i) {
			const auto* e = entries + i * 0x18;
			if (*reinterpret_cast<const std::int32_t*>(e + 0x10) == -1) continue;  // empty slot
			const auto* form = *reinterpret_cast<const RE::TESForm* const*>(e + 8);
			if (!form || *reinterpret_cast<const std::uint32_t*>(e) != form->GetFormID()) continue;
			const auto type = form->GetFormType();
			if (type == RE::FormType::kACHR) g_actorIds.push_back(form->GetFormID());
			if ((type == RE::FormType::kACHR || type == RE::FormType::kREFR) && CrewExtra(form)) g_crewRefs.push_back(form->GetFormID());
		}
		lock->UnlockRead();
		REX::INFO("scan: {} actor references, {} references with a crew list", g_actorIds.size(), g_crewRefs.size());
	}

	void GameShips(std::vector<Fleet::ShipInfo>& a_ships, std::vector<Fleet::CrewMember>& a_crew)
	{
		a_ships.clear();
		a_crew.clear();
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) return;
		if (auto* s = HomeShip(player)) g_home = s->GetFormID();
		ScanForms();

		// the crew: everyone in the crew list of the home ship, an escort or an outpost (as Squad Link and StarPhone Pro
		// Max read them), and the hired crew in the factions (unassigned)
		const auto*                            beacon = RE::TESForm::LookupByID(0x002C60E9);  // the outpost beacon
		std::map<std::uint32_t, RE::Actor*>    crew;
		std::map<std::uint32_t, std::uint32_t> shipOf;   // crew -> ship
		std::map<std::uint32_t, std::string>   placeOf;  // crew -> outpost
		std::vector<std::uint32_t>             shipIds;
		if (g_home) shipIds.push_back(g_home);
		for (const auto& [id, name] : g_escorts)
			if (std::find(shipIds.begin(), shipIds.end(), id) == shipIds.end()) shipIds.push_back(id);
		// the player's other ships: ships (generic base forms) with a crew list, so they can join the active fleet
		// the home ship's owner, once per home ship: when the game names the player as its owner, the owner tells the
		// player's ships (a quest ship handed over, the Prototype Ship, stays in PlayerShips but has no owner)
		static bool homeOwned = false;
		if (static std::uint32_t toldHome = 0; g_home && g_home != toldHome)
			if (auto* hs = RE::TESForm::LookupByID<RE::TESObjectREFR>(g_home)) {
				toldHome = g_home;
				const auto o = ShipOwners(hs);
				homeOwned = o.mine == 1;
				REX::INFO("ship {:08X} '{}' (home): owner {}", g_home, RefName(hs), o.text);
			}
		struct Candidate
		{
			std::uint32_t id = 0;
			bool          inQuest = false, named = false, listed = false;  // in SQ_PlayerShip's aliases; their names read; PlayerShips / HomeShip
			int           mine = -1;  // the owner is the player (1), someone else or no one (0), not known (-1)
		};
		std::vector<Candidate> candidates;
		for (const auto rid : g_crewRefs) {
			auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(rid);
			if (!ref || ref->IsDeleted() || std::find(shipIds.begin(), shipIds.end(), rid) != shipIds.end()) continue;
			const auto* base = ref->GetBaseObject().get();
			if (!base || base->GetFormType() != RE::FormType::kGBFM) continue;
			// the player's ships are in SQ_PlayerShip's aliases (PlayerShips, HomeShip); a ship from a quest or one sold
			// keeps its crew list but is not (decided below, once the aliases can be read on any ship)
			const auto aliases = AliasQuests(ref);
			bool       inQuest = false, named = false, listed = false;
			std::string q;
			for (const auto& a : aliases) {
				q += std::format(" {:08X}{}{}", a.quest, a.name.empty() ? "" : ":", a.name);
				if (a.quest != 0x000174A2u) continue;
				inQuest = true;
				if (!a.name.empty()) named = true;
				if (a.name == "PlayerShips" || a.name == "HomeShip") listed = true;
			}
			static std::set<std::uint32_t> told, toldOwner;
			if (told.insert(rid).second)
				REX::INFO("ship {:08X} '{}': aliases{}{}", rid, RefName(ref), q.empty() ? " none" : q.c_str(), ref->IsDisabled() ? ", disabled" : "");
			// the owner: asked again every 30 s (a ship sold or handed over changes it)
			static std::map<std::uint32_t, std::pair<int, std::uint64_t>> ownerOf;  // ship -> mine, when asked
			const std::uint64_t now = std::uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()) + 1;
			auto&               own = ownerOf[rid];
			if (!own.second || now - own.second > 30000) {
				const auto o = ShipOwners(ref);
				if (!toldOwner.count(rid) || o.mine != own.first) REX::INFO("ship {:08X} '{}': owner {}", rid, RefName(ref), o.text);
				toldOwner.insert(rid);
				own = { o.mine, now };
			}
			candidates.push_back({ rid, inQuest, named, listed, own.first });
		}
		{
			// by alias name once PlayerShips or HomeShip is read on any ship (another alias of it, such as a ship for
			// sale or a quest's ship, is not the player's); else by the quest; else every ship
			bool byName = false, byQuest = false;
			for (const auto& c : candidates) byName = byName || c.listed, byQuest = byQuest || c.inQuest;  // a name that matches: the names are read right
			const bool known = byName || byQuest;
			std::string out;
			for (const auto& c : candidates) {
				const bool owned = !homeOwned || c.mine != 0;  // only when the owner tells (the home ship's is the player)
				if ((byName ? c.listed : byQuest ? c.inQuest : true) && owned) shipIds.push_back(c.id);
				else out += std::format(" {:08X}", c.id);
			}
			static std::string toldOut = "-";
			if (out != toldOut) {
				toldOut = out;
				REX::INFO("ships: {}", known ? (out.empty() ? std::string("every ship is the player's") : "not the player's (left out):" + out)
				                             : std::string("the player's ship list cannot be read; every ship with a crew list counts"));
			}
		}
		auto take = [&](std::uint32_t a_id) -> RE::Actor* {
			auto* a = RE::TESForm::LookupByID<RE::Actor>(a_id);
			if (!a || a == player || a->IsDeleted() || a->IsDead()) return nullptr;
			crew[a_id] = a;
			return a;
		};
		static std::size_t loggedLists = std::size_t(-1);
		const bool         logLists = loggedLists != g_crewRefs.size();
		loggedLists = g_crewRefs.size();
		// the player's ships first (the home ship may be newer than the last scan), then every other list
		std::vector<std::uint32_t> lists = shipIds;
		for (const auto rid : g_crewRefs)
			if (std::find(lists.begin(), lists.end(), rid) == lists.end()) lists.push_back(rid);
		for (const auto rid : lists) {
			auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(rid);
			if (!ref || ref->IsDeleted()) continue;
			const auto* base = ref->GetBaseObject().get();
			const bool  outpost = beacon && base == beacon;
			const bool  ship = std::find(shipIds.begin(), shipIds.end(), rid) != shipIds.end() || ref->IsActor();
			const auto  handles = CrewHandles(ref);
			if (logLists)
				REX::INFO("crew list on {:08X} '{}' (base {:08X} type {:02X}): {} entries{}{}", rid, RefName(ref), base ? base->GetFormID() : 0,
					base ? std::uint32_t(base->GetFormType()) : 0, handles.size(), outpost ? ", outpost" : "", ship ? ", ship" : "");
			if (!outpost && !ship) continue;  // crew for hire in bars and shops
			// a ship of the player's: any other ship holds its own (non player) crew
			if (ship && std::find(shipIds.begin(), shipIds.end(), rid) == shipIds.end()) continue;
			for (const auto h : handles) {
				const auto id = HandleToId(h);
				if (!id || !take(id)) continue;
				if (outpost) placeOf[id] = LocationName(ref);
				else shipOf[id] = rid;
			}
		}
		// ships the player owns that hold their crew but are not around: from the hired crew in the factions
		for (const auto id : g_actorIds) {
			if (crew.count(id)) continue;
			auto* a = RE::TESForm::LookupByID<RE::Actor>(id);
			if (!a || a == player || a->IsDeleted() || a->IsDead()) continue;
			bool in = false;
			for (auto* f : CrewFactions()) in = in || a->IsInFaction(f);
			if (in) crew[id] = a;
		}
		// crew the app has seen before and nothing lists now: dismissed by Fleet Commander (on no ship, no outpost,
		// out of the crew faction), still the player's
		for (const auto id : g_knownCrew)
			if (!crew.count(id)) {
				auto keep = [&]() { take(id); };
				Guard("known crew", id, keep);
			}
		g_crewIds.clear();
		for (const auto& [id, a] : crew) g_crewIds.insert(id);

		g_ownShips.clear();
		for (const auto id : shipIds)
			if (id != g_home) g_ownShips.insert(id);
		auto*        crewAv = ValueInfo("SpaceshipCrewRating");
		auto*        fleeCombat = RE::TESForm::LookupByEditorID<RE::TESGlobal>("FC_GLOB_FleeCombat");
		auto* avs = RE::ActorValue::GetSingleton();
		for (const auto id : shipIds) {
			auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
			if (!ref || ref->IsDeleted()) continue;
			// each ship read on its own: a stored ship far away may fault (the log names the step)
			Fleet::ShipInfo s;
			const char*     step = "name";
			auto            read = [&]() {
			s.id = id;
			s.name = RefName(ref);
			if (s.name.empty() && g_escorts.count(id)) s.name = g_escorts[id];
			if (const auto* b = ref->GetBaseObject().get()) s.base = b->GetFormID();
			s.home = id == g_home;
			s.fleet = s.home || g_escorts.count(id) > 0;
			step = "values";
			{
				s.hull = Share(ref, avs ? avs->health : nullptr);
				s.shield = Share(ref, ValueInfo(g_shieldAv));
				if (crewAv) {
					const float v = ref->GetActorValue(*crewAv), p = ref->GetPermanentActorValue(*crewAv);
					static float loggedV = -2;
					if (s.home && v != loggedV) REX::INFO("home ship: hull {:.2f} shield {:.2f} crew stations {} / {}", s.hull, s.shield, v, p), loggedV = v;
					const float n = std::max(v, p);
					if (n > 0 && n < 64) s.crewMax = int(n);
				}
			}
			step = "pilot";
			if (!s.home) {
				// the seated pilot (ships around); Fleet Commander's own link (FC_KYWD_AssignedPilot) cannot be read here:
				// CommonLibSF has no address for GetLinkedRef in this game version, so the app keeps the pilots it set
				if (RE::Actor* pilot = ref->GetSpaceshipPilot(); pilot && crew.count(pilot->GetFormID())) s.pilot = pilot->GetFormID();
			}
			step = "fleet commander";
			if (!s.home) {
				// Fleet Commander: the follow distance is a step on the ship (FC_AVIF_FollowDistance), the directive a
				// global for the whole fleet (FC_GLOB_FleeCombat)
				if (auto* follow = ValueInfo("FC_AVIF_FollowDistance")) {
					const int step = int(std::lround(ref->GetActorValue(*follow)));
					if (step >= 0 && step < int(std::size(Fleet::kDistances))) s.follow = Fleet::kDistances[step];
				}
				if (fleeCombat) s.directive = Fleet::Directive(std::clamp(int(std::lround(fleeCombat->GetValue())), 0, 2));
			}
			};
			static std::set<std::uint32_t> failed;  // logged once per ship
			if (Guard("ship", id, read)) {
				// where: on its own, a ship whose place cannot be read still shows
				auto where = [&]() { s.where = LocationName(ref); };
				static std::set<std::uint32_t> noWhere;  // a fault once: not read again (the log stays quiet)
				if (!noWhere.count(id) && !Guard("ship where", id, where) && noWhere.insert(id).second)
					REX::ERROR("  (ship {:08X} '{}': step where; not read again)", id, s.name);
				a_ships.push_back(std::move(s));
			} else if (failed.insert(id).second) REX::ERROR("  (ship {:08X} '{}': step {})", id, s.name, step);
		}

		static bool loggedPerks = false;
		for (const auto& [id, a] : crew) {
			Fleet::CrewMember m;
			auto              read = [&]() {
			m.id = id;
			m.name = RefName(a);
			const auto it = shipOf.find(id);
			m.ship = it != shipOf.end() ? it->second : 0;
			if (!m.ship) m.where = placeOf.count(id) ? placeOf[id] : LocationName(a);
			m.outpost = !m.ship && placeOf.count(id) > 0;
			{
				static RE::BGSKeyword* genericKw = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("Crew_CrewTypeGeneric");
				// hired crew: the game's keyword, or a created actor (FFxxxxxx: hired specialists spawned at a bar; 0.1.94
				// showed some without the keyword, and sending them home does nothing: they have no place of their own)
				m.generic = (genericKw && a->HasKeyword(genericKw)) || (id >> 24) == 0xFF;
				m.disabled = a->IsDisabled();
			}
			// where they really are (for the log: crew of a parked ship must not stand on the home ship)
			m.place = std::format("{} ({:08X}{})", LocationName(a), a->parentCell ? a->parentCell->GetFormID() : 0, a->IsDisabled() ? ", disabled" : "");
			// skills: the actor's own perks; generic crew (specialists) carry theirs on the base form (0.1.75 showed
			// them without any)
			// skills from a list of perk ranks (only skills: not the game's helper perks, "Player Weapon Mod Perk", "WIP ...")
			std::string seen;  // for the log: the perk names looked at
			auto parse = [&](const std::vector<const RE::PerkRankData*>& a_ranks) {
				for (const auto* prp : a_ranks) {
					const auto& pr = *prp;
					if (!pr.perk) continue;
					const char* n = pr.perk->GetFullName();
					if (seen.size() < 200) seen += std::format(" '{}':{}", n ? n : "", int(pr.currentRank));
					if (pr.currentRank <= 0 || !n || !*n) continue;
					const std::string_view pn = n;
					if (pn.find("Perk") != std::string_view::npos || pn.find("WIP") != std::string_view::npos) continue;
					Fleet::Skill sk;
					sk.name = n;
					sk.rank = std::clamp(int(pr.currentRank), 1, 4);
					sk.role = Fleet::RoleOf(sk.name);
					m.skills.push_back(sk);
				}
			};
			// the actor's own perks first; the game keeps only some of them while the actor is not loaded (0.1.85: three
			// helper perks, no skill), so without a skill there: the base form, its face NPC chain and its template
			// (generic crew are made from templates); the first that gives skills counts
			std::vector<const RE::PerkRankData*> ranks;
			if (a->perks && a->perks->perkRanks)
				for (const auto& pr : *a->perks->perkRanks) ranks.push_back(&pr);
			parse(ranks);
			std::string tried;
			if (m.skills.empty()) {
				std::vector<RE::TESNPC*> bases;
				if (auto* npc = a->GetNPC()) {
					for (auto* n = npc; n && bases.size() < 6; n = n->faceNPC) bases.push_back(n);
					for (std::size_t i = 0; i < bases.size() && bases.size() < 10; ++i)
						if (auto* t = static_cast<RE::TESActorBaseData*>(bases[i])->baseTemplateForm; t && t->GetFormType() == RE::FormType::kNPC_)
							if (std::find(bases.begin(), bases.end(), static_cast<RE::TESNPC*>(t)) == bases.end()) bases.push_back(static_cast<RE::TESNPC*>(t));
				}
				for (auto* n : bases) {
					if (!m.skills.empty()) break;
					const auto&                          perks = static_cast<RE::BGSPerkRankArray*>(n)->perks;
					std::vector<const RE::PerkRankData*> list;
					for (const auto& pr : perks) list.push_back(&pr);
					tried += std::format(" {:08X}:{}", n->GetFormID(), perks.size());
					parse(list);
				}
			}
			{
				// for the log: crew without any skill, once each, with the forms looked at
				static std::set<std::uint32_t> noSkill;
				if (m.skills.empty() && noSkill.insert(id).second && noSkill.size() <= 20)
					REX::INFO("skills of {:08X} '{}': none found (actor perks {}, bases{}; perks{})", id, m.name,
						a->perks && a->perks->perkRanks ? int(a->perks->perkRanks->size()) : -1, tried.empty() ? std::string(" -") : tried, seen);
			}
			if (!loggedPerks && !m.skills.empty()) {
				loggedPerks = true;
				REX::INFO("skills of {:08X} '{}':", id, m.name);
				for (const auto& sk : m.skills) REX::INFO("  '{}' rank {}", sk.name, sk.rank);
			}
			};
			if (Guard("crew", id, read)) a_crew.push_back(std::move(m));
		}
		static std::size_t logged = std::size_t(-1);
		if (logged != a_ships.size() * 1000 + a_crew.size()) {
			logged = a_ships.size() * 1000 + a_crew.size();
			REX::INFO("ships: {}, crew: {}", a_ships.size(), a_crew.size());
			for (const auto& s : a_ships)
				REX::INFO("  ship {:08X} '{}'{}{} pilot {:08X} crew max {}", s.id, s.name, s.home ? " home" : "", s.fleet ? " fleet" : "", s.pilot, s.crewMax);
			for (const auto& m : a_crew) REX::INFO("  crew {:08X} '{}' on {:08X} {}", m.id, m.name, m.ship, m.where);
		}
	}

	// one worker thread for drawing
	class Worker
	{
	public:
		void Post(Fleet::Job a_job)
		{
			{
				std::lock_guard lk(m_lock);
				m_jobs.push_back(std::move(a_job));
				if (!m_started) {
					m_started = true;
					std::thread([this]() { Run(); }).detach();
				}
			}
			m_cv.notify_one();
		}

	private:
		void Run()
		{
			while (true) {
				Fleet::Job job;
				{
					std::unique_lock lk(m_lock);
					m_cv.wait(lk, [this]() { return !m_jobs.empty(); });
					job = std::move(m_jobs.front());
					m_jobs.pop_front();
				}
				try {
					auto then = job();
					if (then) {
						std::lock_guard lk(g_lock);
						then();
					}
				} catch (const std::exception& e) {
					REX::ERROR("job failed: {}", e.what());
				} catch (...) {
					REX::ERROR("job failed");
				}
			}
		}

		std::mutex              m_lock;
		std::condition_variable m_cv;
		std::deque<Fleet::Job>  m_jobs;
		bool                    m_started = false;
	};

	class PhoneHost : public Fleet::Host
	{
	public:
		void SetPage(const std::string& a_json) override
		{
			if (g_api->SetPage(g_app, a_json.c_str()) != 0) REX::WARN("the phone refused a page (see PhoneTest.log)");
		}

		void SetImage(const std::string& a_name, const Fleet::Image* a_image) override
		{
			if (a_image && !a_image->Empty()) g_api->SetImage(g_app, a_name.c_str(), a_image->rgba.data(), a_image->w, a_image->h);
			else g_api->SetImage(g_app, a_name.c_str(), nullptr, 0, 0);
		}

		bool StoreGet(int a_scope, const std::string& a_key, std::string& a_value) override
		{
			std::string buf(8192, '\0');
			int32_t     n = g_api->StoreGet(g_app, a_scope, a_key.c_str(), buf.data(), uint32_t(buf.size()));
			if (n < 0) return false;
			if (std::size_t(n) >= buf.size()) {
				buf.assign(std::size_t(n) + 1, '\0');
				n = g_api->StoreGet(g_app, a_scope, a_key.c_str(), buf.data(), uint32_t(buf.size()));
				if (n < 0) return false;
			}
			a_value.assign(buf.c_str());
			return true;
		}

		bool StoreSet(int a_scope, const std::string& a_key, const std::string* a_value) override
		{
			return g_api->StoreSet(g_app, a_scope, a_key.c_str(), a_value ? a_value->c_str() : nullptr) == 0;
		}

		bool Space(const Fleet::Config& a_config, bool a_cargo, Fleet::SpaceView& a_out) override { return GameSpace(a_config, a_cargo, a_out); }

		void Ships(std::vector<Fleet::ShipInfo>& a_ships, std::vector<Fleet::CrewMember>& a_crew) override { GameShips(a_ships, a_crew); }

		bool CtrlHeld() override { return WinLang::CtrlHeld(); }

		void Fetch(const std::string& a_key, const std::string& a_tag) override
		{
			if (HAS(Fetch) && g_api->Fetch(g_app, a_key.c_str(), a_tag.c_str()) != 0) REX::WARN("the phone refused Fetch '{}'", a_key);
		}

		void Console(const std::string& a_line) override { RunConsole(a_line); }

		void Rescan() override
		{
			// at most every 30 s (a full pass over the game's forms)
			static std::chrono::steady_clock::time_point last{};
			const auto now = std::chrono::steady_clock::now();
			if (last != std::chrono::steady_clock::time_point{} && now - last < std::chrono::seconds(30)) return;
			last = now;
			g_scanned = {};
			REX::INFO("scan: again at the next look (a ship of the crew roster is gone)");
		}
		bool FormId(const std::string& a_editorId, uint32_t& a_id) override
		{
			const auto* form = RE::TESForm::LookupByEditorID(a_editorId.c_str());
			a_id = form ? form->GetFormID() : 0;
			REX::INFO("form '{}': {:08X}", a_editorId, a_id);
			return a_id != 0;
		}

		uint32_t HomeShipId() override
		{
			uint32_t id = 0;
			auto     get = [&]() {
				if (auto* s = HomeShip(RE::PlayerCharacter::GetSingleton())) id = s->GetFormID();
			};
			Guard("home ship id", 0, get);
			return id;
		}

		bool GlobalValue(const std::string& a_editorId, float& a_v) override
		{
			auto* g = RE::TESForm::LookupByEditorID<RE::TESGlobal>(a_editorId.c_str());
			if (g) a_v = g->GetValue();
			// logged when it changes (it is asked every refresh)
			static std::mutex                    lk;
			static std::map<std::string, float> seen;
			{
				std::lock_guard l(lk);
				const float v = g ? a_v : -12345.0f;
				const auto  it = seen.find(a_editorId);
				if (it == seen.end() || it->second != v) {
					seen[a_editorId] = v;
					REX::INFO("global '{}': {}", a_editorId, g ? std::to_string(a_v) : std::string("not found"));
				}
			}
			return g != nullptr;
		}

		void SetTimer(const std::string& a_tag, uint32_t a_ms, bool a_repeat) override { g_api->SetTimer(g_app, a_tag.c_str(), a_ms, a_repeat ? 1 : 0); }

		void Dialog(const std::string& a_tag, const std::string& a_title, const std::string& a_text, const std::string& a_b0, const std::string& a_b1) override
		{
			g_api->OpenDialog(g_app, a_tag.c_str(), a_title.c_str(), a_text.c_str(), a_b0.empty() ? nullptr : a_b0.c_str(),
				a_b1.empty() ? nullptr : a_b1.c_str());
		}

		void Sound(const std::string& a_name) override { g_api->Sound(g_app, a_name.c_str()); }

		bool PreferGerman() override
		{
			if (HAS(LanguageCode)) {
				const char* code = g_api->LanguageCode();
				if (code && std::string_view(code) == "de") return true;
				if (code && *code) return false;
			}
			return WinLang::GermanWindows();
		}

		void KnownCrew(const std::vector<uint32_t>& a_ids) override { g_knownCrew = a_ids; }

		void Post(Fleet::Job a_job) override { m_worker.Post(std::move(a_job)); }

		void Log(const std::string& a_text) override { REX::INFO("{}", a_text); }

		std::string DataDir() override { return kDataDir; }

		// The canvas page fills the phone's screen under the status bar. Its size follows PhoneTest.ini the way the
		// phone works it out (as in Squad Link; docs/display-masse.md in the project: 636 x 566 on the test phone).
		void CanvasSize(int& a_w, int& a_h) override
		{
			const auto now = std::chrono::steady_clock::now();
			if (m_sizeW > 0 && now < m_sizeUntil) {
				a_w = m_sizeW, a_h = m_sizeH;
				return;
			}
			int   rotate = 0;
			float aspect = 1.0f, inset[4] = { 0, 0, 0, 0 };  // left, top, right, bottom
			if (const auto ini = Fleet::ReadFile(std::filesystem::path(kPhoneIni), 1u << 20)) {
				static constexpr const char* kInsets[4] = { "screen_inset_left=", "screen_inset_top=", "screen_inset_right=", "screen_inset_bottom=" };
				for (auto line : Fleet::Split(*ini, '\n')) {
					line = Fleet::Trim(line);
					if (line.rfind("screen_rotate=", 0) == 0) rotate = std::atoi(line.c_str() + 14);
					else if (line.rfind("screen_aspect=", 0) == 0) aspect = float(std::atof(line.c_str() + 14));
					for (int k = 0; k < 4; ++k) {
						const std::size_t n = std::strlen(kInsets[k]);
						if (line.rfind(kInsets[k], 0) == 0) inset[k] = std::clamp(float(std::atof(line.c_str() + n)), 0.0f, 0.45f);
					}
				}
			}
			aspect = std::clamp(aspect, 0.2f, 5.0f);
			rotate = ((rotate % 360) + 360) % 360 / 90 * 90;
			const bool sideways = rotate == 90 || rotate == 270;
			const int  cw = sideways ? 1332 : 756;
			const int  ch = std::max(16, int(std::lround(float(cw) * aspect)));
			const int  ix = std::clamp(int(float(cw) * inset[0]), 0, cw - 16), iy = std::clamp(int(float(ch) * inset[1]), 0, ch - 16);
			const int  iw = std::max(16, cw - ix - int(float(cw) * inset[2])), ih = std::max(16, ch - iy - int(float(ch) * inset[3]));
			// the status bar: y = H * 0.018, text f = max(14, H * 0.04), its rule at y + f * 1.45, content from rule + 1
			const float H = float(ih);
			const int   statusBottom = int(H * 0.018f) + int(std::max(14.0f, H * 0.04f) * 1.45f) + 1;
			a_w = iw;
			a_h = std::max(16, ih - statusBottom);
			if (a_w != m_sizeW || a_h != m_sizeH) REX::INFO("canvas {} x {} (rotate {}, aspect {:.3f})", a_w, a_h, rotate, aspect);
			m_sizeW = a_w, m_sizeH = a_h;
			m_sizeUntil = now + std::chrono::seconds(2);
		}

	private:
		Worker                                m_worker;
		int                                   m_sizeW = 0, m_sizeH = 0;
		std::chrono::steady_clock::time_point m_sizeUntil{};
	};

	PhoneHost*  g_host = nullptr;
	Fleet::App* g_fleet = nullptr;

	int32_t OnEvent(void*, const StarPhoneEvent* a_ev)
	{
		if (!a_ev || !g_fleet) return 0;
		Fleet::Event ev;
		ev.type = int(a_ev->type);
		ev.target = a_ev->target ? a_ev->target : "";
		ev.key = a_ev->key;
		ev.value = a_ev->value;
		if (a_ev->size >= offsetof(StarPhoneEvent, text) + sizeof(const char*) && a_ev->text) ev.text = a_ev->text;
		std::lock_guard lk(g_lock);
		return g_fleet->OnEvent(ev);
	}

	// a load may bring another character
	class SaveLoadSink : public RE::BSTEventSink<RE::SaveLoadEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::SaveLoadEvent& a_event, RE::BSTEventSource<RE::SaveLoadEvent>*) override
		{
			using Op = RE::SaveLoadEvent::OpType;
			using St = RE::SaveLoadEvent::Status;
			const auto op = a_event.opType;
			const bool load = op == Op::kLoadMostRecent || op == Op::kQuickload || op == Op::kLoad || op == Op::kLoadNamedFile;
			if (load && a_event.status == St::kBegin) {
				std::lock_guard lk(g_lock);
				ResetGame();
				if (g_fleet) g_fleet->OnGameLoad();
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};
	SaveLoadSink g_saveLoadSink;

	void OnMessage(SFSE::MessagingInterface::Message* a_msg)
	{
		if (!a_msg) return;
		if (a_msg->type == SFSE::MessagingInterface::kPostDataLoad) {
			if (auto* src = RE::SaveLoadEvent::GetEventSource()) {
				src->RegisterSink(&g_saveLoadSink);
				REX::INFO("saveload: listening");
			}
			return;
		}
		if (a_msg->type != SFSE::MessagingInterface::kPostLoad) return;
		const auto phone = REX::W32::GetModuleHandleW(L"PhoneTest.dll");
		const auto get = phone ? reinterpret_cast<StarPhone_GetAPI_t>(REX::W32::GetProcAddress(phone, "StarPhone_GetAPI")) : nullptr;
		g_api = get ? get(STARPHONE_API_VERSION) : nullptr;
		if (!g_api || !HAS(Fetch)) {
			REX::WARN("StarPhone Pro Max not found (or too old): no Fleet Link app");
			g_api = nullptr;
			return;
		}

		StarPhoneAppDesc d{};
		d.size = sizeof(d);
		d.id = Fleet::kAppId;
		d.name_zh = "Fleet Link";
		d.name_en = "Fleet Link";
		d.icon = 0xE709;  // Airplane (Segoe Fluent Icons)
		d.drain = 0.06f;
		d.dir = nullptr;
		d.on_event = OnEvent;
		d.flags = STARPHONE_APP_HAS_SETTINGS;
		g_app = g_api->RegisterApp(&d);
		if (g_app < 0) {
			REX::ERROR("the phone did not add the app (too many apps?)");
			return;
		}
		REX::INFO("registered with the phone as app {} (Fleet Link {}, build {})", g_app, Fleet::kVersion, FLEETLINK_BUILD);

		g_host = new PhoneHost();  // lives as long as the game
		std::lock_guard lk(g_lock);
		g_fleet = new Fleet::App(*g_host);
		g_fleet->Start();
	}
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* a_sfse)
{
	SFSE::Init(a_sfse);
	if (const auto* msg = SFSE::GetMessagingInterface(); !msg || !msg->RegisterListener(OnMessage)) {
		REX::ERROR("could not register for SFSE messages");
	}
	return true;
}

// StarPhone Arcade: the SFSE plugin. Gets the StarPhone Pro Max API (include/StarPhoneAPI.h), registers the app and
// connects the phone to it (src/app.h). Test build: finds out how well handheld titles play on the phone.

#include "SFSE/SFSE.h"  // first: it brings what the others need
#include "RE/B/BSFixedString.h"
#include "RE/U/UI.h"

#include "StarPhoneAPI.h"
#include "app.h"
#include "core/util.h"
#include "win/pads.h"
#include "win/speaker.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string_view>

// kernel32 (no <windows.h>: CommonLibSF declares its own Windows types)
extern "C" __declspec(dllimport) unsigned short __stdcall GetUserDefaultUILanguage();

namespace
{
	constexpr const char* kPhoneIni = "Data\\SFSE\\Plugins\\PhoneTest.ini";
	constexpr const char* kFolder = "Data\\SFSE\\Plugins\\StarPhoneArcade";

	const StarPhoneAPI* g_api = nullptr;
	int32_t             g_app = -1;
	Arcade::App*        g_arcade = nullptr;  // lives as long as the game

	bool Has(std::size_t a_offset) { return g_api && g_api->size >= a_offset + sizeof(void*); }
#define HAS(fn) Has(offsetof(StarPhoneAPI, fn))

	class PhoneHost : public Arcade::Phone
	{
	public:
		void SetPage(const std::string& a_json) override
		{
			if (g_api->SetPage(g_app, a_json.c_str()) != 0) REX::WARN("the phone refused a page (see PhoneTest.log)");
		}

		void SetImage(const std::string& a_name, const uint8_t* a_rgba, int a_w, int a_h) override
		{
			if (g_api->SetImage(g_app, a_name.c_str(), a_rgba, a_w, a_h) != 0 && !m_imageFailed) {
				m_imageFailed = true;
				REX::WARN("the phone refused a picture of {} x {}", a_w, a_h);
			}
		}

		bool German() override
		{
			if (HAS(LanguageCode)) {
				const char* code = g_api->LanguageCode();
				if (code && std::string_view(code) == "de") return true;
			}
			return (GetUserDefaultUILanguage() & 0x3FF) == 0x07;  // LANG_GERMAN
		}

		void Log(const std::string& a_text) override { REX::INFO("{}", a_text); }

		// The canvas page fills the phone's screen under the status bar. Its size follows PhoneTest.ini the way the phone
		// works it out (Ui::Render / StatusBar of StarPhone Pro Max), as in the other apps.
		void CanvasSize(int& a_w, int& a_h) override
		{
			int   rotate = 0;
			float aspect = 1.0f, inset[4] = { 0, 0, 0, 0 };  // left, top, right, bottom
			if (const auto ini = Arcade::ReadFile(std::filesystem::path(kPhoneIni), 1u << 20)) {
				static constexpr std::string_view kInsets[4] = { "screen_inset_left=", "screen_inset_top=", "screen_inset_right=", "screen_inset_bottom=" };
				for (auto line : Arcade::Split(*ini, '\n')) {
					line = Arcade::Trim(line);
					if (line.starts_with("screen_rotate=")) rotate = std::atoi(line.c_str() + 14);
					else if (line.starts_with("screen_aspect=")) aspect = float(std::atof(line.c_str() + 14));
					for (int k = 0; k < 4; ++k)
						if (line.starts_with(kInsets[k])) inset[k] = std::clamp(float(std::atof(line.c_str() + kInsets[k].size())), 0.0f, 0.45f);
				}
			}
			aspect = std::clamp(aspect, 0.2f, 5.0f);
			rotate = ((rotate % 360) + 360) % 360 / 90 * 90;
			const int   cw = rotate == 90 || rotate == 270 ? 1332 : 756;
			const int   ch = std::max(16, int(std::lround(float(cw) * aspect)));
			const int   ix = std::clamp(int(float(cw) * inset[0]), 0, cw - 16), iy = std::clamp(int(float(ch) * inset[1]), 0, ch - 16);
			const int   iw = std::max(16, cw - ix - int(float(cw) * inset[2])), ih = std::max(16, ch - iy - int(float(ch) * inset[3]));
			const float H = float(ih);
			const int   statusBottom = int(H * 0.018f) + int(std::max(14.0f, H * 0.04f) * 1.45f) + 1;
			a_w = iw;
			a_h = std::clamp(ih - statusBottom, 16, 2048);
		}

	private:
		bool m_imageFailed = false;
	};

	int32_t OnEvent(void*, const StarPhoneEvent* a_ev)
	{
		if (!a_ev || !g_arcade) return 0;
		Arcade::Event ev;
		ev.type = int(a_ev->type);
		ev.target = a_ev->target ? a_ev->target : "";
		ev.key = a_ev->key;
		return g_arcade->OnEvent(std::move(ev));
	}

	// a menu that takes the controls is over the game: the title waits, as the phone does (GameMenuOpen there)
	bool MenuOpen()
	{
		static const RE::BSFixedString kMenus[] = { "PauseMenu", "Console", "MessageBoxMenu", "LoadingMenu", "MainMenu", "DataMenu",
			"PhotoModeMenu", "DialogueMenu" };
		static std::chrono::steady_clock::time_point next{};
		static bool                                  open = false;
		const auto                                   now = std::chrono::steady_clock::now();
		if (now < next) return open;
		next = now + std::chrono::milliseconds(50);
		open = false;
		if (const auto* ui = RE::UI::GetSingleton())
			for (const auto& m : kMenus) open = open || ui->IsMenuOpen(m);
		return open;
	}

	void OnMessage(SFSE::MessagingInterface::Message* a_msg)
	{
		if (!a_msg || a_msg->type != SFSE::MessagingInterface::kPostLoad) return;
		const auto phone = REX::W32::GetModuleHandleW(L"PhoneTest.dll");
		const auto get = phone ? reinterpret_cast<StarPhone_GetAPI_t>(REX::W32::GetProcAddress(phone, "StarPhone_GetAPI")) : nullptr;
		g_api = get ? get(STARPHONE_API_VERSION) : nullptr;
		if (!g_api || !HAS(SetImage)) {
			REX::WARN("StarPhone Pro Max not found (or too old): no Arcade app");
			g_api = nullptr;
			return;
		}
		REX::INFO("phone API version {}, table {} bytes (this build knows {})", g_api->version, g_api->size, sizeof(StarPhoneAPI));

		StarPhoneAppDesc d{};
		d.size = sizeof(d);
		d.id = Arcade::kAppId;
		d.name_zh = "Arcade";
		d.name_en = "Arcade";
		d.icon = 0xE7FC;  // Game (Segoe Fluent Icons)
		d.drain = 0.2f;
		d.on_event = OnEvent;
		g_app = g_api->RegisterApp(&d);
		if (g_app < 0) {
			REX::ERROR("the phone did not add the app (too many apps?)");
			return;
		}
		REX::INFO("registered with the phone as app {}", g_app);

		std::error_code ec;
		auto*           host = new PhoneHost();
		const auto      log = [host](const std::string& a) { host->Log(a); };
		g_arcade = new Arcade::App(*host, *new Arcade::WinPads(log), *new Arcade::WinSpeaker(log), std::filesystem::absolute(kFolder, ec));
		if (const auto* tasks = SFSE::GetTaskInterface()) tasks->AddPermanentTask([]() { g_arcade->OnGameFrame(MenuOpen()); });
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

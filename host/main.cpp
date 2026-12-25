// NetViewHost: shows a web page nobody sees on the desktop and hands its picture to the phone module.
//
// A process of its own, so that the browser cannot take the game down with it. Started by the plugin
// (src/win/hostlink.cpp) with the name of the shared memory; ends when the plugin says so or its process is gone.
//
// The page lives in a WebView2 without a window of its own (composition hosting). Two ways to get its picture, to
// compare them: Windows.Graphics.Capture of the page's visual, and the browser's screencast (DevTools protocol).
// Pointer and text go in through the DevTools protocol too: that never touches the focus of the game window.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <d3d11.h>
#include <dispatcherqueue.h>
#include <dxgi.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wrl.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <winrt/Windows.UI.Composition.h>

#include <windows.graphics.directx.direct3d11.interop.h>
#include <windows.ui.composition.interop.h>

#include <WebView2.h>
#include <WebView2EnvironmentOptions.h>

#include <nlohmann/json.hpp>
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#if __has_include(<stb_image.h>)
#	include <stb_image.h>
#else
#	include <stb/stb_image.h>
#endif

#include "shared/link.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using nlohmann::json;

namespace wgc = winrt::Windows::Graphics::Capture;
namespace wgd = winrt::Windows::Graphics::DirectX;
namespace wuc = winrt::Windows::UI::Composition;

namespace
{
	constexpr double kScale = 0.75;  // page pixels are smaller than the picture's: more of the page fits

	Link::Shared* g_shared = nullptr;
	HANDLE        g_toHost = nullptr, g_toPlugin = nullptr;
	std::mutex    g_sendLock;  // the capture thread logs too

	std::string Narrow(const wchar_t* a_text)
	{
		if (!a_text) return {};
		const int   n = WideCharToMultiByte(CP_UTF8, 0, a_text, -1, nullptr, 0, nullptr, nullptr);
		std::string out(std::size_t(std::max(1, n)), '\0');
		WideCharToMultiByte(CP_UTF8, 0, a_text, -1, out.data(), n, nullptr, nullptr);
		out.resize(std::strlen(out.c_str()));
		return out;
	}

	std::wstring Wide(const std::string& a_text)
	{
		const int    n = MultiByteToWideChar(CP_UTF8, 0, a_text.c_str(), -1, nullptr, 0);
		std::wstring out(std::size_t(std::max(1, n)), L'\0');
		MultiByteToWideChar(CP_UTF8, 0, a_text.c_str(), -1, out.data(), n);
		out.resize(wcslen(out.c_str()));
		return out;
	}

	std::string Hex(HRESULT a_hr)
	{
		char buf[16];
		std::snprintf(buf, sizeof(buf), "0x%08X", unsigned(a_hr));
		return buf;
	}

	void Send(Link::Msg a_type, const std::string& a_text = {}, int a_a = 0, int a_b = 0)
	{
		std::lock_guard lk(g_sendLock);
		g_shared->toPlugin.Push(uint32_t(a_type), a_a, a_b, a_text);
		SetEvent(g_toPlugin);
	}
	void Log(const std::string& a_text) { Send(Link::Msg::kLog, a_text); }

	int64_t Ticks()
	{
		LARGE_INTEGER t;
		QueryPerformanceCounter(&t);
		return t.QuadPart;
	}
	uint64_t MicrosSince(int64_t a_from)
	{
		static const int64_t freq = []() { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f.QuadPart; }();
		return uint64_t((Ticks() - a_from) * 1000000 / freq);
	}

	// ---- pictures to the plugin ----

	class Publisher
	{
	public:
		// a_fill writes w * h RGBA pixels; one picture at a time
		void Publish(int64_t a_arrived, const std::function<void(uint8_t*)>& a_fill)
		{
			std::lock_guard lk(m_lock);
			a_fill(Link::Pixels(g_shared, m_slot));
			g_shared->slotTime[m_slot] = a_arrived;
			m_slot = g_shared->middle.exchange(m_slot | Link::Shared::kFresh, std::memory_order_acq_rel) & 3u;
			g_shared->pictures.fetch_add(1);
			g_shared->workMicros.fetch_add(MicrosSince(a_arrived));
			SetEvent(g_toPlugin);
		}

	private:
		std::mutex m_lock;
		uint32_t   m_slot = 0;  // the plugin starts with 2, the middle is 1
	};
	Publisher g_publisher;

	// ---- way 1: Windows.Graphics.Capture ----

	class Capture
	{
	public:
		void Start(const wuc::Visual& a_visual)
		{
			if (m_session) return;
			if (!wgc::GraphicsCaptureSession::IsSupported()) throw winrt::hresult_error(E_NOTIMPL, L"Windows.Graphics.Capture is not supported");
			if (!m_device) MakeDevice();
			const winrt::Windows::Graphics::SizeInt32 size{ g_shared->w, g_shared->h };
			const auto item = wgc::GraphicsCaptureItem::CreateFromVisual(a_visual);
			m_pool = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(m_winrtDevice, wgd::DirectXPixelFormat::B8G8R8A8UIntNormalized, 3, size);
			m_session = m_pool.CreateCaptureSession(item);
			SetCadence(m_session);
			m_pool.FrameArrived([this](const wgc::Direct3D11CaptureFramePool& a_pool, const auto&) { OnFrame(a_pool); });
			m_session.StartCapture();
		}

		void Stop()
		{
			if (m_session) m_session.Close();
			if (m_pool) m_pool.Close();
			m_session = nullptr, m_pool = nullptr;
		}

	private:
		void MakeDevice()
		{
			D3D_DRIVER_TYPE used = D3D_DRIVER_TYPE_HARDWARE;
			HRESULT         hr = E_FAIL;
			for (const auto type : { D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP }) {
				used = type;
				hr = D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &m_device, nullptr, &m_context);
				if (SUCCEEDED(hr)) break;
			}
			winrt::check_hresult(hr);
			ComPtr<IDXGIDevice> dxgi;
			winrt::check_hresult(m_device.As(&dxgi));
			ComPtr<IDXGIAdapter> adapter;
			DXGI_ADAPTER_DESC    desc{};
			if (SUCCEEDED(dxgi->GetAdapter(&adapter)) && SUCCEEDED(adapter->GetDesc(&desc)))
				Log("capture device: " + Narrow(desc.Description) + (used == D3D_DRIVER_TYPE_WARP ? " (software)" : ""));
			winrt::com_ptr<::IInspectable> inspectable;
			winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.Get(), inspectable.put()));
			m_winrtDevice = inspectable.as<wgd::Direct3D11::IDirect3DDevice>();

			D3D11_TEXTURE2D_DESC t{};
			t.Width = UINT(g_shared->w), t.Height = UINT(g_shared->h);
			t.MipLevels = t.ArraySize = 1;
			t.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			t.SampleDesc.Count = 1;
			t.Usage = D3D11_USAGE_STAGING;
			t.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			winrt::check_hresult(m_device->CreateTexture2D(&t, nullptr, &m_staging));
		}

		// Windows hands out at most 60 pictures a second by default and drops to 48 on a 144 Hz display: ask for 120.
		// Only newer versions of Windows know the setting.
		template <class T>
		static void SetCadence(const T& a_session)
		{
			if constexpr (requires { a_session.MinUpdateInterval(winrt::Windows::Foundation::TimeSpan{}); }) {
				try {
					a_session.MinUpdateInterval(std::chrono::microseconds(8333));
				} catch (const winrt::hresult_error&) {
					Log("capture: the interval cannot be set on this Windows");
				}
			}
		}

		void OnFrame(const wgc::Direct3D11CaptureFramePool& a_pool)
		{
			std::lock_guard lk(m_lock);
			try {
				wgc::Direct3D11CaptureFrame frame{ nullptr };
				while (auto next = a_pool.TryGetNextFrame()) {  // only the newest
					if (frame) frame.Close();
					frame = next;
				}
				if (!frame) return;
				const int64_t arrived = Ticks();
				ComPtr<ID3D11Texture2D> texture;
				const auto access = frame.Surface().as<Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
				winrt::check_hresult(access->GetInterface(IID_PPV_ARGS(&texture)));
				D3D11_TEXTURE2D_DESC desc{};
				texture->GetDesc(&desc);
				const int       w = std::min(int(desc.Width), g_shared->w), h = std::min(int(desc.Height), g_shared->h);
				const D3D11_BOX box{ 0, 0, 0, UINT(w), UINT(h), 1 };
				m_context->CopySubresourceRegion(m_staging.Get(), 0, 0, 0, 0, texture.Get(), 0, &box);
				D3D11_MAPPED_SUBRESOURCE map{};
				winrt::check_hresult(m_context->Map(m_staging.Get(), 0, D3D11_MAP_READ, 0, &map));
				g_publisher.Publish(arrived, [&](uint8_t* a_out) {
					for (int y = 0; y < h; ++y) {
						const auto* src = reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(map.pData) + std::size_t(y) * map.RowPitch);
						auto*       dst = reinterpret_cast<uint32_t*>(a_out) + std::size_t(y) * std::size_t(g_shared->w);
						for (int x = 0; x < w; ++x) {
							const uint32_t p = src[x];  // BGRA -> RGBA, opaque
							dst[x] = 0xFF000000u | (p & 0x0000FF00u) | ((p >> 16) & 0xFFu) | ((p & 0xFFu) << 16);
						}
					}
				});
				m_context->Unmap(m_staging.Get(), 0);
				frame.Close();
			} catch (const winrt::hresult_error& e) {
				if (!m_failed) Log("capture: a picture failed: " + Hex(e.code()));
				m_failed = true;
			}
		}

		std::mutex                       m_lock;
		ComPtr<ID3D11Device>             m_device;
		ComPtr<ID3D11DeviceContext>      m_context;
		ComPtr<ID3D11Texture2D>          m_staging;
		wgd::Direct3D11::IDirect3DDevice m_winrtDevice{ nullptr };
		wgc::Direct3D11CaptureFramePool  m_pool{ nullptr };
		wgc::GraphicsCaptureSession      m_session{ nullptr };
		bool                             m_failed = false;
	};

	std::vector<uint8_t> FromBase64(const std::string& a_text)
	{
		static const auto table = []() {
			std::vector<int8_t> t(256, -1);
			const char*         abc = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
			for (int i = 0; i < 64; ++i) t[uint8_t(abc[i])] = int8_t(i);
			return t;
		}();
		std::vector<uint8_t> out;
		out.reserve(a_text.size() * 3 / 4);
		uint32_t bits = 0;
		int      n = 0;
		for (const char c : a_text) {
			const int v = table[uint8_t(c)];
			if (v < 0) continue;
			bits = (bits << 6) | uint32_t(v);
			if ((n += 6) >= 8) out.push_back(uint8_t(bits >> (n -= 8)));
		}
		return out;
	}

	// the test picture: moves every time the browser draws, so every picture that arrives is a new one
	constexpr const wchar_t* kTestPage = LR"(<!doctype html><meta charset="utf-8"><style>
body{margin:0;background:#0b1016;overflow:hidden}canvas{display:block}</style><canvas id="c"></canvas><script>
const c=document.getElementById('c'),g=c.getContext('2d');let n=0,t0=0,f=0,r=0;
function draw(t){const d=devicePixelRatio,w=innerWidth,h=innerHeight;
if(c.width!==Math.round(w*d)||c.height!==Math.round(h*d)){c.width=Math.round(w*d);c.height=Math.round(h*d);c.style.width=w+'px';c.style.height=h+'px'}
g.setTransform(d,0,0,d,0,0);g.fillStyle='#0b1016';g.fillRect(0,0,w,h);
const q=['#e8e8e8','#d8c53a','#3ac7d8','#3fc35a','#c84fc0','#c8413a','#3a55c8'];
q.forEach((k,i)=>{g.fillStyle=k;g.fillRect(i*w/7,h*.62,w/7+1,h*.38)});
for(let i=0;i<24;i++){const a=t/900+i*Math.PI/12;g.fillStyle='hsl('+(i*15+t/20)%360+' 80% 60%)';
g.beginPath();g.arc(w/2+Math.cos(a)*h*.2,h*.33+Math.sin(a)*h*.2,h*.022,0,7);g.fill()}
g.fillStyle='#fff';g.fillRect((t/4)%(w+60)-60,h*.56,60,h*.04);
f++;if(t-t0>=1000){r=Math.round(f*1000/(t-t0));f=0;t0=t}
g.textAlign='center';g.font='600 '+h*.09+'px Bahnschrift,Segoe UI';g.fillText(String(++n),w/2,h*.36);
g.font=h*.04+'px Bahnschrift,Segoe UI';g.fillText('NETVIEW TESTBILD  '+r+' / s',w/2,h*.07);requestAnimationFrame(draw)}
requestAnimationFrame(draw)</script>)";

	// tells the module when a text field is clicked (a page may focus one by itself; that does not count)
	constexpr const wchar_t* kPageScript = LR"((()=>{let at=-1e9;
addEventListener('mousedown',e=>{if(e.isTrusted)at=performance.now()},true);
addEventListener('mouseup',e=>{if(!e.isTrusted||performance.now()-at>1500)return;setTimeout(()=>{
let a=document.activeElement;while(a&&a.shadowRoot&&a.shadowRoot.activeElement)a=a.shadowRoot.activeElement;if(!a)return;
const t=(a.type||'text').toLowerCase();
if(a.isContentEditable||a.tagName==='TEXTAREA'||(a.tagName==='INPUT'&&['text','search','url','email','tel','password','number'].includes(t)))
window.chrome.webview.postMessage('input')},60)},true)})())";

	class Page
	{
	public:
		void Start(HWND a_window)
		{
			m_window = a_window;
			wchar_t* version = nullptr;
			if (FAILED(GetAvailableCoreWebView2BrowserVersionString(nullptr, &version)) || !version) {
				Send(Link::Msg::kNoRuntime);
				return;
			}
			Log("WebView2 runtime " + Narrow(version));
			CoTaskMemFree(version);

			auto options = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
			options->put_AdditionalBrowserArguments(
				L"--disable-features=CalculateNativeWinOcclusion --disable-backgrounding-occluded-windows "
				L"--disable-renderer-backgrounding --disable-background-timer-throttling --autoplay-policy=no-user-gesture-required");

			std::wstring profile;
			wchar_t*     local = nullptr;
			if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) profile = std::wstring(local) + L"\\StarPhoneBrowser\\profile";
			CoTaskMemFree(local);

			Check(CreateCoreWebView2EnvironmentWithOptions(nullptr, profile.empty() ? nullptr : profile.c_str(), options.Get(),
				Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([this](HRESULT hr, ICoreWebView2Environment* a_env) -> HRESULT {
					if (!Check(hr, "environment")) return S_OK;
					ComPtr<ICoreWebView2Environment3> env;
					if (!Check(a_env->QueryInterface(IID_PPV_ARGS(&env)), "environment 3")) return S_OK;
					Check(env->CreateCoreWebView2CompositionController(m_window,
						Callback<ICoreWebView2CreateCoreWebView2CompositionControllerCompletedHandler>(
							[this](HRESULT hr2, ICoreWebView2CompositionController* a_controller) -> HRESULT {
								if (Check(hr2, "page")) Setup(a_controller);
								return S_OK;
							}).Get()), "create page");
					return S_OK;
				}).Get()), "create environment");
		}

		void OnCommand(const Link::Packet& a_p)
		{
			switch (Link::Cmd(a_p.type)) {
			case Link::Cmd::kQuit: PostQuitMessage(0); break;
			case Link::Cmd::kOpen: Open(a_p.text); break;
			case Link::Cmd::kMethod:
				if (a_p.a == m_method) break;
				StopPictures();
				m_method = a_p.a;
				StartPictures();
				break;
			case Link::Cmd::kShow: Show(a_p.a != 0); break;
			case Link::Cmd::kMove:
				m_x = a_p.a, m_y = a_p.b;
				Mouse("mouseMoved", m_down ? "left" : "none", 0);
				break;
			case Link::Cmd::kButton:
				m_down = a_p.a != 0;
				Mouse(m_down ? "mousePressed" : "mouseReleased", "left", 0);
				break;
			case Link::Cmd::kWheel: Mouse("mouseWheel", "none", a_p.a); break;
			case Link::Cmd::kText: {
				Call("Input.insertText", json{ { "text", std::string(a_p.text) } });
				json key{ { "type", "keyDown" }, { "key", "Enter" }, { "code", "Enter" }, { "windowsVirtualKeyCode", 13 }, { "text", "\r" } };
				Call("Input.dispatchKeyEvent", key);
				key["type"] = "keyUp";
				key.erase("text");
				Call("Input.dispatchKeyEvent", key);
				break;
			}
			case Link::Cmd::kBack: {
				BOOL can = FALSE;
				if (m_view) m_view->get_CanGoBack(&can);
				if (can) m_view->GoBack();
				else Send(Link::Msg::kLeft);
				break;
			}
			}
		}

		void Close()
		{
			StopPictures();
			if (m_controller) m_controller->Close();
			m_view.Reset(), m_controller.Reset(), m_composition.Reset();
		}

	private:
		bool Check(HRESULT a_hr, const char* a_what)
		{
			if (SUCCEEDED(a_hr)) return true;
			Send(Link::Msg::kFailed, std::string(a_what) + ": " + Hex(a_hr));
			return false;
		}

		void Setup(ICoreWebView2CompositionController* a_controller)
		{
			m_composition = a_controller;
			if (!Check(m_composition.As(&m_controller), "controller") || !Check(m_controller->get_CoreWebView2(&m_view), "view")) return;
			try {
				// the page's visual, in a window far outside the desktop
				m_compositor = wuc::Compositor();
				const auto interop = m_compositor.as<ABI::Windows::UI::Composition::Desktop::ICompositorDesktopInterop>();
				winrt::check_hresult(interop->CreateDesktopWindowTarget(m_window, false,
					reinterpret_cast<ABI::Windows::UI::Composition::Desktop::IDesktopWindowTarget**>(winrt::put_abi(m_target))));
				const winrt::Windows::Foundation::Numerics::float2 size{ float(g_shared->w), float(g_shared->h) };
				m_root = m_compositor.CreateContainerVisual();
				m_root.Size(size);
				m_target.Root(m_root);
				m_pageVisual = m_compositor.CreateContainerVisual();
				m_pageVisual.Size(size);
				m_root.Children().InsertAtTop(m_pageVisual);
				winrt::check_hresult(m_composition->put_RootVisualTarget(reinterpret_cast<IUnknown*>(winrt::get_abi(m_pageVisual))));
			} catch (const winrt::hresult_error& e) {
				Check(e.code(), "visual");
				return;
			}

			ComPtr<ICoreWebView2Controller3> c3;
			if (SUCCEEDED(m_controller.As(&c3))) {
				c3->put_BoundsMode(COREWEBVIEW2_BOUNDS_MODE_USE_RAW_PIXELS);
				c3->put_ShouldDetectMonitorScaleChanges(FALSE);
				c3->put_RasterizationScale(kScale);
			}
			m_controller->put_Bounds(RECT{ 0, 0, g_shared->w, g_shared->h });
			m_controller->put_IsVisible(FALSE);

			ComPtr<ICoreWebView2Settings> settings;
			if (SUCCEEDED(m_view->get_Settings(&settings))) {
				settings->put_AreDefaultContextMenusEnabled(FALSE);
				settings->put_AreDefaultScriptDialogsEnabled(FALSE);
				settings->put_AreDevToolsEnabled(FALSE);
				settings->put_IsStatusBarEnabled(FALSE);
				settings->put_IsZoomControlEnabled(FALSE);
			}
			ComPtr<ICoreWebView2_13>     v13;
			ComPtr<ICoreWebView2Profile> profile;
			if (SUCCEEDED(m_view.As(&v13)) && SUCCEEDED(v13->get_Profile(&profile))) profile->put_PreferredColorScheme(COREWEBVIEW2_PREFERRED_COLOR_SCHEME_DARK);
			Handlers();
			Call("Emulation.setFocusEmulationEnabled", json{ { "enabled", true } });
			m_view->AddScriptToExecuteOnDocumentCreated(kPageScript, nullptr);
			Send(Link::Msg::kReady);
			if (!m_waiting.empty()) Open(std::exchange(m_waiting, {}));
			if (m_shown) Show(true);
		}

		void Handlers()
		{
			EventRegistrationToken token{};
			// a new window opens in the same page
			m_view->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>([](ICoreWebView2* a_view, ICoreWebView2NewWindowRequestedEventArgs* a_args) -> HRESULT {
				wchar_t* uri = nullptr;
				a_args->put_Handled(TRUE);
				if (SUCCEEDED(a_args->get_Uri(&uri)) && uri) a_view->Navigate(uri);
				CoTaskMemFree(uri);
				return S_OK;
			}).Get(), &token);
			// only web pages; nothing that would open another program
			m_view->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>([](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* a_args) -> HRESULT {
				wchar_t* uri = nullptr;
				if (SUCCEEDED(a_args->get_Uri(&uri)) && uri) {
					const std::wstring_view u(uri);
					if (!u.starts_with(L"https://") && !u.starts_with(L"http://") && !u.starts_with(L"about:") && !u.starts_with(L"data:text/html")) a_args->put_Cancel(TRUE);
				}
				CoTaskMemFree(uri);
				return S_OK;
			}).Get(), &token);
			m_view->add_PermissionRequested(Callback<ICoreWebView2PermissionRequestedEventHandler>([](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* a_args) -> HRESULT {
				return a_args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
			}).Get(), &token);
			ComPtr<ICoreWebView2_4> v4;
			if (SUCCEEDED(m_view.As(&v4)))
				v4->add_DownloadStarting(Callback<ICoreWebView2DownloadStartingEventHandler>([](ICoreWebView2*, ICoreWebView2DownloadStartingEventArgs* a_args) -> HRESULT {
					return a_args->put_Cancel(TRUE);
				}).Get(), &token);
			ComPtr<ICoreWebView2_18> v18;
			if (SUCCEEDED(m_view.As(&v18)))
				v18->add_LaunchingExternalUriScheme(Callback<ICoreWebView2LaunchingExternalUriSchemeEventHandler>([](ICoreWebView2*, ICoreWebView2LaunchingExternalUriSchemeEventArgs* a_args) -> HRESULT {
					return a_args->put_Cancel(TRUE);
				}).Get(), &token);
			m_view->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>([](ICoreWebView2* a_view, ICoreWebView2NavigationCompletedEventArgs* a_args) -> HRESULT {
				BOOL                             ok = FALSE;
				COREWEBVIEW2_WEB_ERROR_STATUS    status{};
				wchar_t*                         uri = nullptr;
				a_args->get_IsSuccess(&ok);
				a_args->get_WebErrorStatus(&status);
				a_view->get_Source(&uri);
				std::string where = Narrow(uri);
				CoTaskMemFree(uri);
				Send(Link::Msg::kOpened, where.substr(0, where.find('?')), ok ? 1 : 0, int(status));
				return S_OK;
			}).Get(), &token);
			m_view->add_ProcessFailed(Callback<ICoreWebView2ProcessFailedEventHandler>([](ICoreWebView2* a_view, ICoreWebView2ProcessFailedEventArgs* a_args) -> HRESULT {
				COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
				a_args->get_ProcessFailedKind(&kind);
				Log("a browser process failed, kind " + std::to_string(int(kind)));
				if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED) Send(Link::Msg::kFailed, "browser process ended");
				else if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED) a_view->Reload();
				return S_OK;
			}).Get(), &token);
			m_view->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>([](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* a_args) -> HRESULT {
				wchar_t* text = nullptr;
				if (SUCCEEDED(a_args->TryGetWebMessageAsString(&text)) && text && std::wstring_view(text) == L"input") Send(Link::Msg::kInput);
				CoTaskMemFree(text);
				return S_OK;
			}).Get(), &token);

			ComPtr<ICoreWebView2DevToolsProtocolEventReceiver> cast;
			if (SUCCEEDED(m_view->GetDevToolsProtocolEventReceiver(L"Page.screencastFrame", &cast)))
				cast->add_DevToolsProtocolEventReceived(Callback<ICoreWebView2DevToolsProtocolEventReceivedEventHandler>(
					[this](ICoreWebView2*, ICoreWebView2DevToolsProtocolEventReceivedEventArgs* a_args) -> HRESULT {
						wchar_t* text = nullptr;
						if (SUCCEEDED(a_args->get_ParameterObjectAsJson(&text)) && text) OnCast(Narrow(text));
						CoTaskMemFree(text);
						return S_OK;
					}).Get(), &token);
		}

		void Call(const char* a_method, const json& a_args)
		{
			if (m_view) m_view->CallDevToolsProtocolMethod(Wide(a_method).c_str(), Wide(a_args.dump()).c_str(), nullptr);
		}

		void Mouse(const char* a_type, const char* a_button, int a_wheel)
		{
			json a{ { "type", a_type }, { "x", m_x / kScale }, { "y", m_y / kScale }, { "button", a_button }, { "buttons", m_down ? 1 : 0 } };
			if (std::string_view(a_type) == "mouseWheel") a["deltaX"] = 0, a["deltaY"] = a_wheel / kScale;
			else if (std::string_view(a_button) == "left" && std::string_view(a_type) != "mouseMoved") a["clickCount"] = 1;
			Call("Input.dispatchMouseEvent", a);
		}

		void Open(const std::string& a_address)
		{
			if (!m_view) {
				m_waiting = a_address;
				return;
			}
			if (a_address == "test:") m_view->NavigateToString(kTestPage);
			else m_view->Navigate(Wide(a_address).c_str());
		}

		void Show(bool a_on)
		{
			m_shown = a_on;
			if (!m_view) return;
			if (!a_on) {
				StopPictures();
				m_view->ExecuteScript(L"document.querySelectorAll('video,audio').forEach(m=>m.pause())", nullptr);
			}
			ComPtr<ICoreWebView2_8> v8;
			if (SUCCEEDED(m_view.As(&v8))) v8->put_IsMuted(a_on ? FALSE : TRUE);
			m_controller->put_IsVisible(a_on ? TRUE : FALSE);
			if (a_on) StartPictures();
		}

		void StartPictures()
		{
			if (!m_view || !m_shown || m_running) return;
			if (m_method == Link::kMethodCapture) {
				try {
					m_capture.Start(m_pageVisual);
				} catch (const winrt::hresult_error& e) {
					m_capture.Stop();
					Send(Link::Msg::kMethodFailed, Narrow(e.message().c_str()) + " " + Hex(e.code()), Link::kMethodCapture);
					return;
				}
			} else {
				Call("Page.startScreencast", json{ { "format", "jpeg" }, { "quality", 85 }, { "maxWidth", g_shared->w }, { "maxHeight", g_shared->h }, { "everyNthFrame", 1 } });
			}
			m_running = true;
		}

		void StopPictures()
		{
			if (!m_running) return;
			m_running = false;
			if (m_method == Link::kMethodCapture) m_capture.Stop();
			else Call("Page.stopScreencast", json::object());
		}

		void OnCast(const std::string& a_json)
		{
			const int64_t arrived = Ticks();
			const json    j = json::parse(a_json, nullptr, false);
			if (!j.is_object() || !j.contains("data") || !j.contains("sessionId")) return;
			Call("Page.screencastFrameAck", json{ { "sessionId", j["sessionId"] } });
			if (!m_running || m_method != Link::kMethodCast) return;
			const auto bytes = FromBase64(j["data"].get_ref<const std::string&>());
			int        w = 0, h = 0, n = 0;
			uint8_t*   px = stbi_load_from_memory(bytes.data(), int(bytes.size()), &w, &h, &n, 4);
			if (!px) return;
			if (w != m_castW || h != m_castH) Log("screencast pictures are " + std::to_string(w) + " x " + std::to_string(h));
			m_castW = w, m_castH = h;
			g_publisher.Publish(arrived, [&](uint8_t* a_out) {
				const int W = g_shared->w, H = g_shared->h;
				if (w == W && h == H) {
					std::memcpy(a_out, px, Link::PixelBytes(W, H));
					return;
				}
				// the browser rounds or shrinks the picture: scale it to ours
				auto*       out = reinterpret_cast<uint32_t*>(a_out);
				const auto* in = reinterpret_cast<const uint32_t*>(px);
				for (int y = 0; y < H; ++y)
					for (int x = 0; x < W; ++x) *out++ = in[std::size_t(y * h / H) * std::size_t(w) + std::size_t(x * w / W)];
			});
			stbi_image_free(px);
		}

		HWND                                      m_window = nullptr;
		ComPtr<ICoreWebView2CompositionController> m_composition;
		ComPtr<ICoreWebView2Controller>           m_controller;
		ComPtr<ICoreWebView2>                     m_view;
		wuc::Compositor                           m_compositor{ nullptr };
		wuc::Desktop::DesktopWindowTarget         m_target{ nullptr };
		wuc::ContainerVisual                      m_root{ nullptr }, m_pageVisual{ nullptr };
		Capture                                   m_capture;
		std::string                               m_waiting;
		int                                       m_method = Link::kMethodCapture;
		int                                       m_x = 0, m_y = 0, m_castW = 0, m_castH = 0;
		bool                                      m_down = false, m_shown = false, m_running = false;
	};

	std::wstring Arg(int a_argc, wchar_t** a_argv, const wchar_t* a_name)
	{
		for (int i = 1; i + 1 < a_argc; ++i)
			if (std::wstring_view(a_argv[i]) == a_name) return a_argv[i + 1];
		return {};
	}
}

// exit codes: 2 bad start, 3 no shared memory, 4 Windows part missing
int WINAPI wWinMain(HINSTANCE a_instance, HINSTANCE, PWSTR, int)
{
	int                argc = 0;
	wchar_t**          argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	const std::wstring name = Arg(argc, argv, L"--link");
	const DWORD        parentId = DWORD(_wtoi(Arg(argc, argv, L"--parent").c_str()));
	if (name.empty() || !parentId) return 2;

	const HANDLE map = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name.c_str());
	g_shared = map ? static_cast<Link::Shared*>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, 0)) : nullptr;
	g_toHost = OpenEventW(EVENT_ALL_ACCESS, FALSE, (name + L"-host").c_str());
	g_toPlugin = OpenEventW(EVENT_ALL_ACCESS, FALSE, (name + L"-plugin").c_str());
	const HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, parentId);
	if (!g_shared || !g_toHost || !g_toPlugin || !parent || g_shared->magic != Link::kMagic) return 3;
	g_shared->hostPid.store(GetCurrentProcessId());

	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 4;
	DispatcherQueueOptions                              options{ sizeof(options), DQTYPE_THREAD_CURRENT, DQTAT_COM_NONE };
	winrt::Windows::System::DispatcherQueueController   queue{ nullptr };
	if (FAILED(CreateDispatcherQueueController(options, reinterpret_cast<ABI::Windows::System::IDispatcherQueueController**>(winrt::put_abi(queue))))) {
		Send(Link::Msg::kFailed, "dispatcher queue");
		return 4;
	}

	WNDCLASSW wc{};
	wc.lpfnWndProc = DefWindowProcW;
	wc.hInstance = a_instance;
	wc.lpszClassName = L"StarPhoneNetViewHost";
	RegisterClassW(&wc);
	const HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP, wc.lpszClassName, L"NetView", WS_POPUP, -32000, -32000,
		g_shared->w, g_shared->h, nullptr, nullptr, a_instance, nullptr);
	ShowWindow(window, SW_SHOWNOACTIVATE);

	{
		Page page;
		page.Start(window);
		const HANDLE waits[2] = { g_toHost, parent };
		for (bool run = true; run;) {
			const DWORD r = MsgWaitForMultipleObjectsEx(2, waits, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
			if (r == WAIT_OBJECT_0 + 1 || r == WAIT_FAILED) break;
			Link::Packet p;
			while (g_shared->toHost.Pop(p)) page.OnCommand(p);
			MSG m;
			while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
				if (m.message == WM_QUIT) {
					run = false;
					break;
				}
				TranslateMessage(&m);
				DispatchMessageW(&m);
			}
		}
		page.Close();
	}
	DestroyWindow(window);
	return 0;
}

#include "win/hostlink.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <exdisp.h>
#include <objbase.h>
#include <shlobj.h>
#include <shldisp.h>
#include <wrl/client.h>

#include <algorithm>
#include <filesystem>
#include <new>

namespace NetView
{
	using Microsoft::WRL::ComPtr;

	namespace
	{
		// Has Explorer start the program. Mod Organizer 2 hooks every program the game starts itself, which browsers do
		// not survive well; one started by Explorer is left alone.
		HRESULT StartByExplorer(const std::wstring& a_exe, const std::wstring& a_args)
		{
			const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
			const HRESULT result = [&]() -> HRESULT {
				ComPtr<IShellWindows> windows;
				HRESULT               hr = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows));
				if (FAILED(hr)) return hr;
				VARIANT desktop{}, empty{};
				desktop.vt = VT_I4;
				desktop.lVal = CSIDL_DESKTOP;
				long              hwnd = 0;
				ComPtr<IDispatch> found;
				hr = windows->FindWindowSW(&desktop, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &found);
				if (hr != S_OK) return FAILED(hr) ? hr : E_FAIL;
				ComPtr<IServiceProvider>    services;
				ComPtr<IShellBrowser>       browser;
				ComPtr<IShellView>          view;
				ComPtr<IDispatch>           background, application;
				ComPtr<IShellFolderViewDual> folder;
				ComPtr<IShellDispatch2>     shell;
				if (FAILED(hr = found.As(&services))) return hr;
				if (FAILED(hr = services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser)))) return hr;
				if (FAILED(hr = browser->QueryActiveShellView(&view))) return hr;
				if (FAILED(hr = view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&background)))) return hr;
				if (FAILED(hr = background.As(&folder))) return hr;
				if (FAILED(hr = folder->get_Application(&application))) return hr;
				if (FAILED(hr = application.As(&shell))) return hr;
				const BSTR file = SysAllocString(a_exe.c_str());
				VARIANT    args{}, none{}, show{};
				args.vt = VT_BSTR;
				args.bstrVal = SysAllocString(a_args.c_str());
				show.vt = VT_I4;
				show.lVal = SW_HIDE;
				hr = shell->ShellExecute(file, args, none, none, show);
				SysFreeString(file);
				SysFreeString(args.bstrVal);
				return hr;
			}();
			if (SUCCEEDED(init)) CoUninitialize();
			return result;
		}
	}

	HostLink::HostLink(std::wstring a_exe, std::function<void(const std::string&)> a_log) :
		m_exe(std::move(a_exe)), m_log(std::move(a_log)), m_wake(CreateEventW(nullptr, FALSE, FALSE, nullptr))
	{}

	HostLink::~HostLink()
	{
		Stop();
		CloseHandle(m_wake);
	}

	bool HostLink::Start(int a_w, int a_h)
	{
		Stop();
		m_error.clear();
		m_w = std::clamp(a_w, 16, Link::kMaxSide), m_h = std::clamp(a_h, 16, Link::kMaxSide);
		const std::wstring name = L"Local\\StarPhoneNetView-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++m_run);
		const auto         bytes = Link::TotalBytes(m_w, m_h);
		m_map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, DWORD(bytes), name.c_str());
		void* view = m_map ? MapViewOfFile(m_map, FILE_MAP_ALL_ACCESS, 0, 0, bytes) : nullptr;
		m_toHost = CreateEventW(nullptr, FALSE, FALSE, (name + L"-host").c_str());
		m_toPlugin = CreateEventW(nullptr, FALSE, FALSE, (name + L"-plugin").c_str());
		if (!view || !m_toHost || !m_toPlugin) {
			m_error = "shared memory: error " + std::to_string(GetLastError());
			Stop();
			return false;
		}
		m_shared = new (view) Link::Shared{};
		m_shared->w = m_w, m_shared->h = m_h;
		m_shared->middle.store(1);
		m_shared->magic = Link::kMagic;
		m_slot = 2;
		m_startedAt = GetTickCount64();
		if (!Launch(L"--link " + name + L" --parent " + std::to_wstring(GetCurrentProcessId()))) {
			Stop();
			return false;
		}
		return true;
	}

	bool HostLink::Launch(const std::wstring& a_args)
	{
		if (GetModuleHandleW(L"usvfs_x64.dll")) {
			// under Mod Organizer 2 the file exists only for the game: Explorer needs a real one
			std::error_code ec;
			wchar_t*        local = nullptr;
			SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local);
			const auto folder = std::filesystem::path(local ? local : L".") / L"StarPhoneBrowser";
			CoTaskMemFree(local);
			const auto copy = folder / L"NetViewHost.exe";
			std::filesystem::create_directories(folder, ec);
			std::filesystem::copy_file(m_exe, copy, std::filesystem::copy_options::overwrite_existing, ec);
			if (ec) m_log("host: copy for Explorer: " + std::to_string(ec.value()));
			const HRESULT hr = std::filesystem::exists(copy, ec) ? StartByExplorer(copy.wstring(), a_args) : E_FAIL;
			m_log("host: started by Explorer (Mod Organizer 2): " + std::to_string(hr));
			if (SUCCEEDED(hr)) return true;
		}
		std::wstring        line = L"\"" + m_exe + L"\" " + a_args;
		STARTUPINFOW        si{};
		PROCESS_INFORMATION pi{};
		si.cb = sizeof(si);
		if (!CreateProcessW(m_exe.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
			const DWORD e = GetLastError();
			m_error = e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? "NetViewHost.exe is missing" : "NetViewHost.exe: error " + std::to_string(e);
			return false;
		}
		CloseHandle(pi.hThread);
		m_process = pi.hProcess;
		return true;
	}

	void HostLink::Stop()
	{
		if (m_shared && m_toHost) {
			Send(Link::Cmd::kQuit);
			UnmapViewOfFile(m_shared);
		}
		m_shared = nullptr;
		for (void** h : { &m_map, &m_toHost, &m_toPlugin, &m_process }) {
			if (*h) CloseHandle(*h);
			*h = nullptr;
		}
	}

	bool HostLink::Running()
	{
		if (!m_shared) return false;
		if (!m_process) {
			// started by Explorer: the host writes its process id
			const DWORD pid = m_shared->hostPid.load();
			if (!pid) return GetTickCount64() - m_startedAt < 15000;
			m_process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
			if (!m_process) return false;
		}
		if (WaitForSingleObject(m_process, 0) != WAIT_OBJECT_0) return true;
		DWORD code = 0;
		GetExitCodeProcess(m_process, &code);
		m_error = "NetViewHost.exe ended (" + std::to_string(code) + ")";
		return false;
	}

	void HostLink::Send(Link::Cmd a_cmd, int a_a, int a_b, const std::string& a_text)
	{
		if (!m_shared) return;
		if (!m_shared->toHost.Push(uint32_t(a_cmd), a_a, a_b, a_text)) m_log("host: command lost, it does not answer");
		SetEvent(m_toHost);
	}

	bool HostLink::Take(Link::Packet& a_out) { return m_shared && m_shared->toPlugin.Pop(a_out); }

	const uint8_t* HostLink::Picture(double& a_ageMs)
	{
		if (!m_shared || !(m_shared->middle.load(std::memory_order_acquire) & Link::Shared::kFresh)) return nullptr;
		m_slot = m_shared->middle.exchange(m_slot, std::memory_order_acq_rel) & 3u;
		LARGE_INTEGER now, freq;
		QueryPerformanceCounter(&now);
		QueryPerformanceFrequency(&freq);
		a_ageMs = double(now.QuadPart - m_shared->slotTime[m_slot]) * 1000.0 / double(freq.QuadPart);
		return Link::Pixels(m_shared, m_slot);
	}

	void HostLink::Wait(unsigned a_ms)
	{
		const HANDLE h[2] = { m_wake, m_toPlugin };
		WaitForMultipleObjects(m_toPlugin ? 2 : 1, h, FALSE, a_ms);
	}

	void HostLink::Wake() { SetEvent(m_wake); }
}

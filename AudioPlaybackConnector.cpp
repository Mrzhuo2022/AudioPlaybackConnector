#include "pch.h"
#include "AudioPlaybackConnector.h"
#include "BluetoothReception.h"
#include "I18n.hpp"
#include "Util.hpp"
#include "WindowsStartup.hpp"

using namespace winrt::Windows::Devices::Enumeration;
using winrt::Windows::Media::Audio::AudioPlaybackConnection;
namespace fs = std::filesystem;

namespace
{
constexpr wchar_t WindowClass[] = L"AudioPlaybackConnector";
constexpr UINT TrayConnect = 1;
constexpr UINT TrayPause = 2;
constexpr UINT TrayMixer = 4;
constexpr UINT TraySound = 5;
constexpr UINT TraySettings = 6;
constexpr UINT TrayAutoConnect = 7;
constexpr UINT TrayExit = 8;
constexpr UINT TrayRetrySave = 9;
constexpr UINT TrayWindowsStartup = 10;
HINSTANCE g_hInst;
wil::unique_hicon g_trayIcon;
NOTIFYICONDATAW g_nid = {
	.cbSize = sizeof(g_nid),
	.uID = 1,
	.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP,
	.uCallbackMessage = WM_NOTIFYICON,
	.uVersion = NOTIFYICON_VERSION_4
};
NOTIFYICONIDENTIFIER g_niid = {
	.cbSize = sizeof(g_niid),
	.uID = 1
};
UINT g_taskbarCreated = 0;
bool g_closing = false;
bool g_trayIconRegistered = false;
bool g_trayIconRetryActive = false;
bool g_trayMenuTracking = false;
bool g_trayMenuRefreshPending = false;

void UpdateNotifyIcon(bool refreshAppearance = false);

void RefreshReceptionDisplay()
{
	UpdateNotifyIcon();
	if (g_trayMenuTracking && !g_trayMenuRefreshPending)
		g_trayMenuRefreshPending = EndMenu() != FALSE;
}

void ShowError(const wchar_t* title, const wchar_t* text)
{
	if (FAILED(TaskDialog(nullptr, g_hInst, WindowClass, title, text, TDCBF_OK_BUTTON, TD_ERROR_ICON, nullptr)))
		MessageBoxW(nullptr, text, title, MB_OK | MB_ICONERROR);
}

std::wstring DefaultPlaybackDevice()
{
	try
	{
		auto enumerator = winrt::create_instance<IMMDeviceEnumerator>(__uuidof(MMDeviceEnumerator));
		winrt::com_ptr<IMMDevice> endpoint;
		winrt::check_hresult(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, endpoint.put()));
		winrt::com_ptr<IPropertyStore> properties;
		winrt::check_hresult(endpoint->OpenPropertyStore(STGM_READ, properties.put()));
		wil::unique_prop_variant name;
		winrt::check_hresult(properties->GetValue(PKEY_Device_FriendlyName, &name));
		if (name.vt == VT_LPWSTR && name.pwszVal)
			return name.pwszVal;
	}
	CATCH_LOG();

	return _(L"Unavailable");
}

std::wstring PlaybackOutputText()
{
	return std::wstring(_(L"Default media output")) + L" \u2014 " + DefaultPlaybackDevice();
}

void OpenSettings(HWND window, const wchar_t* uri)
{
	if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
		ShowError(_(L"AudioPlaybackConnector"), _(L"Could not open Windows Settings."));
}

void OpenVolumeMixer(HWND window)
{
	wchar_t directory[MAX_PATH];
	const auto length = GetSystemDirectoryW(directory, ARRAYSIZE(directory));
	if (length > 0 && length < ARRAYSIZE(directory))
	{
		const auto mixer = fs::path(directory) / L"SndVol.exe";
		if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", mixer.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32)
			return;
	}
	ShowError(_(L"AudioPlaybackConnector"), _(L"Could not open Volume Mixer."));
}

std::wstring EscapeMenuText(std::wstring_view text)
{
	std::wstring escaped;
	for (const auto character : text)
	{
		escaped += character;
		if (character == L'&')
			escaped += L'&';
	}
	return escaped;
}

RECT TrayAnchor()
{
	RECT rect{};
	if (FAILED(Shell_NotifyIconGetRect(&g_niid, &rect)))
	{
		POINT cursor{};
		GetCursorPos(&cursor);
		rect = { cursor.x, cursor.y, cursor.x + 1, cursor.y + 1 };
	}
	return rect;
}

constexpr UINT FirstPhoneCommand = 100;

struct TrayMenuItems
{
	wil::unique_hmenu menu{ CreatePopupMenu() };
	std::wstring preferredId;
	const reception::MenuPhone* preferredPhone = nullptr;
	std::vector<const reception::MenuPhone*> alternatives;
	std::vector<reception::MenuPhone> activePhones;

	UINT FirstDisconnectCommand() const
	{
		return FirstPhoneCommand + static_cast<UINT>(alternatives.size());
	}
};

TrayMenuItems BuildTrayMenu(const std::vector<reception::MenuPhone>* phones)
{
	TrayMenuItems items;
	THROW_LAST_ERROR_IF(!items.menu);
	const auto menu = items.menu.get();
	auto state = reception::GetMenuState();
	items.preferredId = std::move(state.preferredId);
	items.activePhones = std::move(state.activePhones);
	const auto discoveredName = items.preferredId.empty() && phones && phones->size() == 1
		? std::wstring_view(phones->front().name) : std::wstring_view{};
	AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, EscapeMenuText(reception::Status(discoveredName)).c_str());
	AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, EscapeMenuText(PlaybackOutputText()).c_str());
	AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

	if (phones)
	{
		items.alternatives.reserve(phones->size());
		for (const auto& phone : *phones)
		{
			if (items.preferredId == phone.id)
				items.preferredPhone = &phone;
			else
				items.alternatives.push_back(&phone);
		}
	}
	if (state.connectAction == reception::ConnectAction::Connect)
		AppendMenuW(menu, MF_STRING, TrayConnect, _(L"Connect phone"));
	else if (state.connectAction == reception::ConnectAction::Reconnect)
		AppendMenuW(menu, MF_STRING, TrayConnect, _(L"Reconnect now"));
	if (items.preferredId.empty() && items.alternatives.empty())
	{
		const auto message = phones ? _(L"No paired phone found") : _(L"Could not list Bluetooth phones");
		AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, message);
	}
	else if (items.alternatives.size() == 1 && items.preferredId.empty())
	{
		AppendMenuW(menu, MF_STRING, FirstPhoneCommand, _(L"Connect phone"));
	}
	else if (!items.alternatives.empty())
	{
		AppendMenuW(menu, MF_STRING | MF_GRAYED, 0,
			items.preferredId.empty() ? _(L"Connect phone") : _(L"Choose another phone"));
		for (UINT index = 0; index < items.alternatives.size(); ++index)
		{
			const auto label = L"    " + EscapeMenuText(items.alternatives[index]->name);
			AppendMenuW(menu, MF_STRING, FirstPhoneCommand + index, label.c_str());
		}
	}

	if (state.paused || state.canPause)
		AppendMenuW(menu, MF_STRING, TrayPause, state.paused ? _(L"Resume reception") : _(L"Pause reception"));

	const auto firstDisconnect = items.FirstDisconnectCommand();
	if (items.activePhones.size() == 1)
	{
		AppendMenuW(menu, MF_STRING, firstDisconnect, _(L"Disconnect phone"));
	}
	else if (!items.activePhones.empty())
	{
		AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, _(L"Disconnect phone"));
		for (UINT index = 0; index < items.activePhones.size(); ++index)
		{
			const auto& name = items.activePhones[index].name;
			const auto label = L"    " + EscapeMenuText(name.empty() ? _(L"Saved phone") : name);
			AppendMenuW(menu, MF_STRING, firstDisconnect + index, label.c_str());
		}
	}

	AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
	AppendMenuW(menu, MF_STRING, TrayMixer, _(L"Volume Mixer"));
	AppendMenuW(menu, MF_STRING, TraySound, _(L"Sound Settings"));
	AppendMenuW(menu, MF_STRING, TraySettings, _(L"Bluetooth Settings"));
	AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
	AppendMenuW(menu, MF_STRING | (startup::IsEnabled() ? MF_CHECKED : MF_UNCHECKED),
		TrayWindowsStartup, _(L"Start with Windows"));
	AppendMenuW(menu, MF_STRING | (state.autoConnect ? MF_CHECKED : MF_UNCHECKED),
		TrayAutoConnect, _(L"Connect phone on startup"));
	if (reception::SettingsSaveFailed())
		AppendMenuW(menu, MF_STRING, TrayRetrySave, _(L"Settings not saved. Retry save"));
	AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
	AppendMenuW(menu, MF_STRING, TrayExit, _(L"Exit"));
	return items;
}

bool HandleTrayMenuSelection(HWND window, UINT command, const TrayMenuItems& items)
{
	const auto firstDisconnect = items.FirstDisconnectCommand();
	if (command >= FirstPhoneCommand && command < firstDisconnect)
	{
		reception::ConnectSelected(*items.alternatives[command - FirstPhoneCommand]);
		return true;
	}
	if (command >= firstDisconnect && command - firstDisconnect < items.activePhones.size())
	{
		reception::Disconnect(items.activePhones[command - firstDisconnect].id);
		return true;
	}

	switch (command)
	{
	case TrayConnect:
		reception::ConnectSaved(items.preferredId, items.preferredPhone);
		return true;
	case TrayPause:
		if (!reception::TogglePause())
			ShowError(WindowClass, _(L"Could not pause phone audio."));
		return true;
	case TrayMixer:
		OpenVolumeMixer(window);
		break;
	case TraySettings:
		OpenSettings(window, L"ms-settings:bluetooth");
		break;
	case TraySound:
		OpenSettings(window, L"ms-settings:sound");
		break;
	case TrayAutoConnect:
		reception::ToggleAutoConnect();
		return true;
	case TrayWindowsStartup:
		if (!startup::SetEnabled(!startup::IsEnabled()))
			ShowError(WindowClass, _(L"Could not change the Windows startup setting."));
		return true;
	case TrayRetrySave:
		reception::RetrySaveSettings();
		return true;
	case TrayExit:
		PostMessageW(window, WM_CLOSE, 0, 0);
		break;
	}
	return false;
}

winrt::fire_and_forget ShowTrayMenu(HWND window)
{
	try
	{
		static bool showing = false;
		if (showing || g_closing)
			co_return;
		showing = true;
		const auto reset = wil::scope_exit([] { showing = false; });

		std::optional<std::vector<reception::MenuPhone>> phones;
		try
		{
			const auto devices = co_await DeviceInformation::FindAllAsync(AudioPlaybackConnection::GetDeviceSelector());
			if (g_closing)
				co_return;
			if (devices)
			{
				std::vector<reception::MenuPhone> discovered;
				discovered.reserve(devices.Size());
				for (const auto& device : devices)
					discovered.push_back({ std::wstring(device.Id()), std::wstring(device.Name()) });
				phones.emplace(std::move(discovered));
			}
		}
		CATCH_LOG();
		if (g_closing)
			co_return;

		const auto anchor = TrayAnchor();
		UINT flags = TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN;
		SetForegroundWindow(window);
		const HWND foreground = GetForegroundWindow();
		while (!g_closing)
		{
			// The rebuilt menu already reflects changes made by its last command.
			if (reception::ConsumeDisplayUpdate())
				UpdateNotifyIcon();
			const auto items = BuildTrayMenu(phones ? &*phones : nullptr);
			g_trayMenuRefreshPending = false;
			g_trayMenuTracking = true;
			const UINT command = TrackPopupMenu(items.menu.get(), flags, anchor.left, anchor.top, 0, window, nullptr);
			g_trayMenuTracking = false;
			PostMessageW(window, WM_NULL, 0, 0);

			if (g_closing)
				co_return;
			const bool keepOpen = command ? HandleTrayMenuSelection(window, command, items) : g_trayMenuRefreshPending;
			const auto currentForeground = GetForegroundWindow();
			if (!keepOpen || (currentForeground != window && currentForeground != foreground))
				co_return;
			// Refreshes and phone actions keep the same tray anchor without replaying the menu animation.
			flags |= TPM_NOANIMATION;
		}
	}
	CATCH_LOG();
}

void UpdateTrayIconAppearance()
{
	static UINT iconDpi = 0;
	static int iconResource = 0;
	const auto taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
	const UINT trayDpi = taskbar ? GetDpiForWindow(taskbar) : 0;
	const UINT dpi = trayDpi ? trayDpi : GetDpiForSystem();
	DWORD lightTheme = 0;
	DWORD size = sizeof(lightTheme);
	RegGetValueW(HKEY_CURRENT_USER, LR"(Software\Microsoft\Windows\CurrentVersion\Themes\Personalize)",
		L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &lightTheme, &size);
	const int resource = lightTheme ? IDI_AUDIOPLAYBACKCONNECTOR : IDI_AUDIOPLAYBACKCONNECTOR_LIGHT;
	if (!g_trayIcon || iconDpi != dpi || iconResource != resource)
	{
		wil::unique_hicon icon;
		if (SUCCEEDED(LoadIconWithScaleDown(g_hInst, MAKEINTRESOURCEW(resource),
			GetSystemMetricsForDpi(SM_CXSMICON, dpi), GetSystemMetricsForDpi(SM_CYSMICON, dpi), icon.put())))
		{
			g_trayIcon = std::move(icon);
			iconDpi = dpi;
			iconResource = resource;
		}
	}
	g_nid.hIcon = g_trayIcon.get();
	if (!g_nid.hIcon)
		g_nid.hIcon = LoadIconW(g_hInst, MAKEINTRESOURCEW(resource));
}

bool PublishTrayIcon() noexcept
{
	if (!g_nid.hIcon)
		return false;
	if (Shell_NotifyIconW(NIM_MODIFY, &g_nid))
		return true;
	if (!Shell_NotifyIconW(NIM_ADD, &g_nid))
		return false;
	g_nid.uVersion = NOTIFYICON_VERSION_4;
	if (!Shell_NotifyIconW(NIM_SETVERSION, &g_nid))
		g_nid.uVersion = 0;
	return true;
}

void CancelTrayIconRetry() noexcept
{
	if (std::exchange(g_trayIconRetryActive, false))
		KillTimer(g_nid.hWnd, TrayIconRetryTimer);
}

void UpdateNotifyIcon(bool refreshAppearance)
{
	if (g_closing || !g_nid.hWnd)
		return;

	const auto status = reception::SettingsSaveFailed() ? _(L"Settings not saved") : reception::Status();
	const auto text = std::wstring(WindowClass) + L" \u2014 " + status;
	wchar_t tip[ARRAYSIZE(g_nid.szTip)];
	wcsncpy_s(tip, text.c_str(), _TRUNCATE);
	if (!refreshAppearance && g_trayIconRegistered && wcscmp(g_nid.szTip, tip) == 0)
		return;

	wcscpy_s(g_nid.szTip, tip);
	if (refreshAppearance || !g_nid.hIcon)
		UpdateTrayIconAppearance();
	g_trayIconRegistered = PublishTrayIcon();
	if (g_trayIconRegistered)
		CancelTrayIconRetry();
	else if (!g_trayIconRetryActive)
	{
		g_trayIconRetryActive = SetTimer(g_nid.hWnd, TrayIconRetryTimer, 2000, nullptr) != 0;
		if (!g_trayIconRetryActive)
			LOG_LAST_ERROR();
	}
}

void Shutdown() noexcept
{
	if (g_closing)
		return;
	g_closing = true;
	if (g_trayMenuTracking)
		EndMenu();
	CancelTrayIconRetry();
	reception::Shutdown();
	Shell_NotifyIconW(NIM_DELETE, &g_nid);
}

LRESULT CALLBACK WndProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
	try
	{
		switch (message)
		{
		case WM_SHOW_TRAY_MENU:
			if (!g_closing)
			{
				UpdateNotifyIcon(true);
				ShowTrayMenu(window);
			}
			return 0;
		case WM_CLOSE:
			if (reception::HasConnections() && MessageBoxW(window,
				_(L"All connections will be closed.\nExit anyway?"), WindowClass, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
				return 0;
			break;
		case WM_DESTROY:
			Shutdown();
			PostQuitMessage(0);
			return 0;
		case WM_ENDSESSION:
			if (wParam)
				Shutdown();
			return 0;
		case WM_DISPLAYCHANGE:
		case WM_DPICHANGED:
		case WM_SETTINGCHANGE:
			UpdateNotifyIcon(true);
			break;
		case WM_NOTIFYICON:
			if (!g_closing)
			{
				switch (LOWORD(lParam))
				{
				case NIN_SELECT:
				case NIN_KEYSELECT:
				case WM_CONTEXTMENU:
					ShowTrayMenu(window);
					break;
				case WM_LBUTTONUP:
				case WM_RBUTTONUP: // Windows sends WM_CONTEXTMENU with the version 4 protocol.
					if (g_nid.uVersion != NOTIFYICON_VERSION_4)
						ShowTrayMenu(window);
					break;
				}
			}
			return 0;
		case WM_CONNECT_ON_STARTUP:
			reception::ConnectOnStartup();
			return 0;
		case WM_PLAYBACK_STATE_CHANGED:
			reception::OnConnectionChanged(wParam);
			return 0;
		case WM_RECEPTION_CHANGED:
			if (reception::ConsumeDisplayUpdate() && !g_closing)
				RefreshReceptionDisplay();
			return 0;
		case WM_TIMER:
			if (wParam == TrayIconRetryTimer)
			{
				if (g_trayIconRetryActive)
					UpdateNotifyIcon();
			}
			else
				reception::OnTimer(wParam);
			return 0;
		default:
			if (g_taskbarCreated && message == g_taskbarCreated)
				UpdateNotifyIcon(true);
			break;
		}
	}
	CATCH_LOG();
	return DefWindowProcW(window, message, wParam, lParam);
}

int Run(HINSTANCE instance)
{
	winrt::init_apartment(winrt::apartment_type::single_threaded);
	const auto apartment = wil::scope_exit([] { winrt::uninit_apartment(); });

	if (!winrt::Windows::Foundation::Metadata::ApiInformation::IsTypePresent(winrt::name_of<AudioPlaybackConnection>()))
	{
		ShowError(_(L"Unsupported Operating System"), _(L"AudioPlaybackConnector is not supported on this operating system version."));
		return EXIT_FAILURE;
	}

	wil::unique_handle mutex(CreateMutexW(nullptr, FALSE, LR"(Local\AudioPlaybackConnector.Tray)"));
	THROW_LAST_ERROR_IF(!mutex);
	if (GetLastError() == ERROR_ALREADY_EXISTS)
	{
		if (const auto existingWindow = FindWindowW(WindowClass, WindowClass))
		{
			DWORD processId = 0;
			GetWindowThreadProcessId(existingWindow, &processId);
			if (processId)
				AllowSetForegroundWindow(processId);
			PostMessageW(existingWindow, WM_SHOW_TRAY_MENU, 0, 0);
		}
		return EXIT_SUCCESS;
	}

	WNDCLASSEXW windowClass = {
		.cbSize = sizeof(windowClass),
		.lpfnWndProc = WndProc,
		.hInstance = instance,
		.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_AUDIOPLAYBACKCONNECTOR)),
		.hCursor = LoadCursorW(nullptr, IDC_ARROW),
		.hbrBackground = GetSysColorBrush(COLOR_BTNFACE),
		.lpszClassName = WindowClass
	};
	THROW_LAST_ERROR_IF(!RegisterClassExW(&windowClass));
	const auto window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED, WindowClass, WindowClass, WS_POPUP,
		0, 0, 1, 1, nullptr, nullptr, instance, nullptr);
	THROW_LAST_ERROR_IF_NULL(window);
	const auto destroyWindow = wil::scope_exit([window] {
		if (IsWindow(window))
			DestroyWindow(window);
	});

	reception::Initialize(window);
	THROW_IF_WIN32_BOOL_FALSE(SetLayeredWindowAttributes(window, 0, 0, LWA_ALPHA));
	ShowWindow(window, SW_SHOWNOACTIVATE);
	g_nid.hWnd = g_niid.hWnd = window;
	g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
	UpdateNotifyIcon();
	PostMessageW(window, WM_CONNECT_ON_STARTUP, 0, 0);

	MSG message{};
	BOOL result;
	while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0)
	{
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
	THROW_LAST_ERROR_IF(result == -1);
	return static_cast<int>(message.wParam);
}
}

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int)
{
	g_hInst = instance;
	try
	{
		LoadTranslateData(instance);
		return Run(instance);
	}
	catch (const winrt::hresult_error& error)
	{
		LOG_CAUGHT_EXCEPTION();
		ShowError(_(L"Could not start AudioPlaybackConnector"), FormatWinrtError(error).c_str());
	}
	catch (...)
	{
		LOG_CAUGHT_EXCEPTION();
		ShowError(_(L"Could not start AudioPlaybackConnector"), _(L"Unknown error"));
	}
	return EXIT_FAILURE;
}

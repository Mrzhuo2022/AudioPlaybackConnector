#pragma once

namespace reception
{
enum class ConnectAction { None, Connect, Reconnect };

struct MenuPhone
{
	std::wstring id;
	std::wstring name;
};

struct MenuState
{
	std::wstring preferredId;
	std::vector<MenuPhone> activePhones;
	ConnectAction connectAction = ConnectAction::None;
	bool canPause = false;
	bool paused = false;
	bool autoConnect = true;
};

void Initialize(HWND window);
void Shutdown() noexcept;
void ConnectOnStartup();
void OnConnectionChanged(UINT_PTR token);
void OnTimer(UINT_PTR timer);
bool ConsumeDisplayUpdate() noexcept;

bool HasConnections() noexcept;
std::wstring Status(std::wstring_view discoveredName = {});
MenuState GetMenuState();
void ConnectSelected(const MenuPhone& phone);
void ConnectSaved(const std::wstring& id, const MenuPhone* discovered);
void Disconnect(const std::wstring& id);
bool TogglePause();
void ToggleAutoConnect();
bool SettingsSaveFailed() noexcept;
void RetrySaveSettings() noexcept;
}

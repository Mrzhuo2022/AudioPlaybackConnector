#include "pch.h"
#include "AudioPlaybackConnector.h"
#include "BluetoothReception.h"
#include "I18n.hpp"
#include "PhoneAudioMute.hpp"
#include "SettingsUtil.hpp"

using namespace winrt::Windows::Devices::Enumeration;
using namespace winrt::Windows::Media::Audio;
using winrt::Windows::Foundation::IAsyncInfo;
namespace fs = std::filesystem;

namespace
{
enum class PlaybackPhase { Opening, Waiting, Connected, Stopping };
enum class AttemptResult { Failed, Retry, Opened };

struct PlaybackSession
{
	std::optional<std::wstring> name;
	AudioPlaybackConnection connection = nullptr;
	IAsyncInfo pendingOperation = nullptr;
	AudioPlaybackConnection::StateChanged_revoker stateChanged;
	UINT_PTR stateToken = 0;
	PlaybackPhase phase = PlaybackPhase::Opening;
	bool started = false;
	bool rememberOnSuccess = false;
	std::optional<bool> restartAfterStop;
	size_t retryStep = 0;
	UINT_PTR retryTimer = 0;
};

constexpr UINT_PTR PhoneMuteTimer = static_cast<UINT_PTR>(-1);
HWND g_hWnd;
bool g_closing = false;
bool g_displayUpdatePending = false;
UINT_PTR g_nextRetryTimer = TrayIconRetryTimer;
UINT_PTR g_nextStateToken = 0;
std::unordered_map<std::wstring, PlaybackSession> g_audioPlaybackConnections;
std::wstring g_lastFailure;
fs::path g_settingsPath;
PlaybackSettings g_settings;
bool g_settingsSaveFailed = false;

bool g_receptionPaused = false;
bool g_phoneAudioMuted = false;
UINT g_phoneMuteInterval = 0;
PhoneAudioMute g_phoneMute;

void RequestConnection(std::wstring id, std::optional<std::wstring> name, bool manual);
bool RefreshPhoneMute();

void RefreshReceptionDisplay() noexcept
{
	if (!g_closing && !g_displayUpdatePending)
		g_displayUpdatePending = PostMessageW(g_hWnd, WM_RECEPTION_CHANGED, 0, 0) != FALSE;
}

void SaveCurrentSettings() noexcept
{
	const bool failed = !SaveSettings(g_settingsPath, g_settings);
	if (std::exchange(g_settingsSaveFailed, failed) != failed)
		RefreshReceptionDisplay();
}

void CloseConnection(PlaybackSession& session) noexcept
{
	session.stateToken = 0;
	session.stateChanged.revoke();
	const auto connection = std::exchange(session.connection, nullptr);
	const auto operation = std::exchange(session.pendingOperation, nullptr);
	session.started = false;
	if (connection)
	{
		try
		{
			connection.Close();
		}
		CATCH_LOG();
	}
	if (operation)
	{
		try
		{
			operation.Cancel();
		}
		CATCH_LOG();
	}
}

void CancelRetry(PlaybackSession& session)
{
	if (const auto timer = std::exchange(session.retryTimer, 0))
		KillTimer(g_hWnd, timer);
}

bool CanDisconnect(const PlaybackSession& session) noexcept
{
	return session.phase != PlaybackPhase::Stopping || session.restartAfterStop.has_value();
}

bool UpdatePhoneMuteTimer() noexcept
{
	const bool monitorMute = !g_closing && g_receptionPaused && std::ranges::any_of(g_audioPlaybackConnections, [](const auto& entry) {
		return entry.second.phase == PlaybackPhase::Connected;
	});
	if (!monitorMute)
		g_phoneAudioMuted = false;
	const bool monitorRestore = !g_closing && g_phoneMute.HasPendingRestores();
	const UINT interval = monitorMute ? 500 : (monitorRestore ? 3000 : 0);
	if (g_phoneMuteInterval == interval)
		return true;

	if (interval)
	{
		if (!SetTimer(g_hWnd, PhoneMuteTimer, interval, nullptr))
		{
			LOG_LAST_ERROR();
			return false;
		}
	}
	else
		KillTimer(g_hWnd, PhoneMuteTimer);
	g_phoneMuteInterval = interval;
	return true;
}

std::wstring_view PhoneName(std::wstring_view id, const PlaybackSession& session) noexcept
{
	if (session.name)
		return *session.name;
	return id == g_settings.preferredDeviceId ? std::wstring_view(g_settings.preferredDeviceName) : std::wstring_view{};
}

std::wstring StatusWithPhone(std::wstring_view status, std::wstring_view name)
{
	std::wstring text(status);
	if (!name.empty())
	{
		text += L" \u2014 ";
		text += name;
	}
	return text;
}

std::wstring ReceptionStatus(std::wstring_view discoveredName = {})
{
	if (!g_receptionPaused && g_phoneMute.HasPendingRestores())
		return _(L"Restoring phone audio");

	const PlaybackSession* current = nullptr;
	std::wstring_view currentId;
	for (const auto& [id, session] : g_audioPlaybackConnections)
	{
		if (!CanDisconnect(session))
			continue;
		if (!current || session.phase == PlaybackPhase::Connected ||
			(session.phase == PlaybackPhase::Opening && current->phase == PlaybackPhase::Waiting))
		{
			current = &session;
			currentId = id;
		}
		if (session.phase == PlaybackPhase::Connected && id == g_settings.preferredDeviceId)
			break;
	}
	if (!current)
	{
		const auto name = g_settings.preferredDeviceName.empty() ? discoveredName : std::wstring_view(g_settings.preferredDeviceName);
		return g_lastFailure.empty() ? StatusWithPhone(_(L"Ready to receive"), name) : g_lastFailure;
	}

	const auto name = PhoneName(currentId, *current);
	if (current->phase == PlaybackPhase::Waiting)
		return StatusWithPhone(_(L"Waiting to reconnect"), name);
	if (current->phase != PlaybackPhase::Connected)
		return StatusWithPhone(_(L"Connecting"), name);
	if (g_receptionPaused)
		return StatusWithPhone(g_phoneAudioMuted ? _(L"Reception paused") : _(L"Waiting for phone audio to mute"), name);
	return StatusWithPhone(_(L"Connected"), name);
}

void MarkConnected(const std::wstring& id, PlaybackSession& session)
{
	CancelRetry(session);
	session.phase = PlaybackPhase::Connected;
	session.retryStep = 0;

	const bool remember = std::exchange(session.rememberOnSuccess, false);
	bool saveName = false;
	if (remember || g_settings.preferredDeviceId == id)
	{
		const auto name = PhoneName(id, session);
		saveName = g_settings.preferredDeviceName != name;
		if (saveName)
			g_settings.preferredDeviceName = name;
	}
	if (remember)
		g_settings.preferredDeviceId = id;
	if (remember || saveName || g_settingsSaveFailed)
		SaveCurrentSettings();

	if (g_receptionPaused || g_phoneMute.HasPendingRestores())
	{
		RefreshPhoneMute();
		UpdatePhoneMuteTimer();
	}
	RefreshReceptionDisplay();
}

void WaitToReconnect(PlaybackSession& session)
{
	constexpr std::array<UINT, 3> delays{ 3000, 10000, 30000 };
	if (!session.retryTimer)
	{
		session.retryTimer = SetTimer(g_hWnd, ++g_nextRetryTimer, delays[session.retryStep], nullptr);
		if (!session.retryTimer)
			LOG_LAST_ERROR();
		else if (session.retryStep + 1 < delays.size())
			++session.retryStep;
	}
	session.phase = PlaybackPhase::Waiting;
	UpdatePhoneMuteTimer();
	RefreshReceptionDisplay();
}

bool IsTemporaryConnectionError(HRESULT error)
{
	switch (error)
	{
	case HRESULT_FROM_WIN32(ERROR_GEN_FAILURE):
	case HRESULT_FROM_WIN32(ERROR_TIMEOUT):
	case HRESULT_FROM_WIN32(ERROR_SEM_TIMEOUT):
	case HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED):
	case HRESULT_FROM_WIN32(ERROR_NOT_FOUND):
	case HRESULT_FROM_WIN32(ERROR_NOT_READY):
	case HRESULT_FROM_WIN32(ERROR_SERVICE_NOT_ACTIVE):
	case HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE):
	case HRESULT_FROM_WIN32(ERROR_BUSY):
	case HRESULT_FROM_WIN32(ERROR_RETRY):
		return true;
	default:
		return false;
	}
}

void FinishAttempt(const std::wstring& id, AttemptResult result, const std::wstring& error) noexcept
{
	try
	{
		const auto it = g_audioPlaybackConnections.find(id);
		if (g_closing || it == g_audioPlaybackConnections.end())
			return;

		auto& session = it->second;
		session.pendingOperation = nullptr;
		if (session.phase == PlaybackPhase::Stopping)
		{
			auto name = std::move(session.name);
			const auto restart = session.restartAfterStop;
			g_audioPlaybackConnections.erase(it);
			if (restart)
				RequestConnection(id, std::move(name), *restart);
			else
				RefreshReceptionDisplay();
			return;
		}

		if (result == AttemptResult::Opened)
		{
			MarkConnected(id, session);
			return;
		}

		if (result == AttemptResult::Retry)
		{
			// A started connection can still accept an incoming connection while the timer waits.
			if (!session.started)
				CloseConnection(session);
			WaitToReconnect(session);
			return;
		}

		auto failed = std::move(session);
		g_audioPlaybackConnections.erase(it);
		g_phoneMute.Restore(id);
		CloseConnection(failed);
		UpdatePhoneMuteTimer();
		g_lastFailure = error.empty() ? _(L"Unknown error") : error;
		RefreshReceptionDisplay();
	}
	CATCH_LOG();
}

PlaybackSession* OpeningSession(const std::wstring& id)
{
	const auto it = g_audioPlaybackConnections.find(id);
	if (g_closing || it == g_audioPlaybackConnections.end() || it->second.phase != PlaybackPhase::Opening)
		return nullptr;
	return &it->second;
}

winrt::fire_and_forget RunConnectionAttempt(std::wstring id)
{
	auto outcome = AttemptResult::Failed;
	std::wstring error;
	const auto finish = wil::scope_exit([&] { FinishAttempt(id, outcome, error); });

	try
	{
		auto session = OpeningSession(id);
		if (!session)
			co_return;

		if (!session->name)
		{
			const auto discovery = DeviceInformation::CreateFromIdAsync(winrt::hstring(id));
			session->pendingOperation = discovery.as<IAsyncInfo>();
			auto device = co_await discovery;
			session = OpeningSession(id);
			if (!session)
				co_return;
			session->pendingOperation = nullptr;
			if (!session->name && device)
				session->name.emplace(device.Name());
			if (!session->name)
			{
				outcome = AttemptResult::Retry;
				co_return;
			}
		}

		if (!session->connection)
		{
			session->connection = AudioPlaybackConnection::TryCreateFromId(winrt::hstring(id));
			if (!session->connection)
			{
				outcome = AttemptResult::Retry;
				co_return;
			}
			session->stateToken = ++g_nextStateToken;
			session->stateChanged = session->connection.StateChanged(winrt::auto_revoke,
				[window = g_hWnd, token = session->stateToken](const auto&, const auto&) {
					PostMessageW(window, WM_PLAYBACK_STATE_CHANGED, token, 0);
				});
		}

		const auto connection = session->connection;
		if (!session->started)
		{
			const auto start = connection.StartAsync();
			session->pendingOperation = start.as<IAsyncInfo>();
			co_await start;
			session = OpeningSession(id);
			if (!session)
				co_return;
			session->pendingOperation = nullptr;
			session->started = true;
		}

		if (connection.State() == AudioPlaybackConnectionState::Opened)
		{
			outcome = AttemptResult::Opened;
			co_return;
		}

		const auto open = connection.OpenAsync();
		session->pendingOperation = open.as<IAsyncInfo>();
		const auto result = co_await open;
		if (!OpeningSession(id))
			co_return;

		if (connection.State() == AudioPlaybackConnectionState::Opened)
		{
			outcome = AttemptResult::Opened;
			co_return;
		}

		using OpenStatus = AudioPlaybackConnectionOpenResultStatus;
		switch (result.Status())
		{
		case OpenStatus::Success: // The link may have dropped before OpenAsync completed.
		case OpenStatus::RequestTimedOut:
			outcome = AttemptResult::Retry;
			break;
		case OpenStatus::DeniedBySystem:
			error = _(L"The operation was denied by the system");
			break;
		case OpenStatus::UnknownFailure:
			if (FAILED(result.ExtendedError()))
				winrt::throw_hresult(result.ExtendedError());
			break;
		}
	}
	catch (const winrt::hresult_error& ex)
	{
		// Manual disconnect and shutdown already closed the connection and requested cancellation.
		auto session = OpeningSession(id);
		if (!session)
			co_return;
		session->pendingOperation = nullptr;
		const bool closed = ex.code() == RO_E_CLOSED;
		if (closed || IsTemporaryConnectionError(ex.code()))
			outcome = AttemptResult::Retry;
		if (closed)
			CloseConnection(*session);
		if (outcome == AttemptResult::Failed)
			error = FormatWinrtError(ex);
		LOG_CAUGHT_EXCEPTION();
	}
	CATCH_LOG();
}

void RequestConnection(std::wstring id, std::optional<std::wstring> name, bool manual)
{
	if (id.empty() || g_closing)
		return;

	auto [it, inserted] = g_audioPlaybackConnections.try_emplace(id);
	auto& session = it->second;
	if (name)
		session.name = std::move(name);
	if (!inserted && session.phase == PlaybackPhase::Stopping)
	{
		const bool wasQueued = session.restartAfterStop.has_value();
		session.restartAfterStop = session.restartAfterStop.value_or(false) || manual;
		if (!wasQueued)
			RefreshReceptionDisplay();
		return;
	}

	session.rememberOnSuccess |= manual;
	if (!inserted && session.phase == PlaybackPhase::Connected)
	{
		if (manual)
			MarkConnected(id, session);
		return;
	}
	if (!inserted && session.phase == PlaybackPhase::Opening)
		return;

	CancelRetry(session);
	if (manual)
		session.retryStep = 0;
	session.phase = PlaybackPhase::Opening;
	g_lastFailure.clear();
	RefreshReceptionDisplay();
	RunConnectionAttempt(std::move(id));
}

void UpdateConnectionState(UINT_PTR token)
{
	if (!token || g_closing)
		return;

	const auto it = std::ranges::find_if(g_audioPlaybackConnections, [token](const auto& entry) {
		return entry.second.stateToken == token;
	});
	if (it == g_audioPlaybackConnections.end())
		return;

	auto& session = it->second;
	if (session.phase != PlaybackPhase::Waiting && session.phase != PlaybackPhase::Connected)
		return;

	try
	{
		const bool opened = session.connection.State() == AudioPlaybackConnectionState::Opened;
		if (opened && session.phase == PlaybackPhase::Waiting)
			MarkConnected(it->first, session);
		else if (!opened && session.phase == PlaybackPhase::Connected)
			WaitToReconnect(session);
	}
	catch (const winrt::hresult_error&)
	{
		LOG_CAUGHT_EXCEPTION();
		CloseConnection(session);
		WaitToReconnect(session);
	}
}

void RetryConnection(UINT_PTR timer)
{
	if (g_closing)
		return;

	for (const auto& [id, session] : g_audioPlaybackConnections)
	{
		if (session.retryTimer == timer && session.phase == PlaybackPhase::Waiting)
		{
			RequestConnection(id, std::nullopt, false);
			return;
		}
	}
}

void StopConnection(const std::wstring& id)
{
	const auto it = g_audioPlaybackConnections.find(id);
	if (it == g_audioPlaybackConnections.end())
		return;

	auto& session = it->second;
	CancelRetry(session);
	g_phoneMute.Restore(id);
	if (session.phase == PlaybackPhase::Opening || session.phase == PlaybackPhase::Stopping)
	{
		// Keep the slot reserved until the async call finishes, even after Close().
		session.phase = PlaybackPhase::Stopping;
		session.rememberOnSuccess = false;
		session.restartAfterStop.reset();
		CloseConnection(session);
	}
	else
	{
		auto stopped = std::move(session);
		g_audioPlaybackConnections.erase(it);
		CloseConnection(stopped);
	}
}

bool RefreshPhoneMute()
{
	const bool wasRestoring = g_phoneMute.HasPendingRestores();
	bool muted = false;
	if (g_receptionPaused || wasRestoring)
	{
		try
		{
			std::vector<PhoneAudioSource> sources;
			if (g_receptionPaused)
			{
				sources.reserve(g_audioPlaybackConnections.size());
				for (const auto& [id, session] : g_audioPlaybackConnections)
				{
					if (session.phase == PlaybackPhase::Connected)
						sources.push_back({ id, std::wstring(PhoneName(id, session)) });
				}
			}
			muted = g_phoneMute.Apply(sources);
		}
		CATCH_LOG();
	}
	const bool muteChanged = std::exchange(g_phoneAudioMuted, muted) != muted;
	if (wasRestoring == g_phoneMute.HasPendingRestores())
		return muteChanged;
	UpdatePhoneMuteTimer();
	return true;
}

bool SetReceptionPaused(bool pause)
{
	g_receptionPaused = pause;
	if (!pause)
		g_phoneMute.Restore();
	if (!UpdatePhoneMuteTimer() && pause && !g_phoneMuteInterval)
	{
		g_receptionPaused = false;
		return false;
	}
	if (pause)
		RefreshPhoneMute();
	RefreshReceptionDisplay();
	return true;
}

}
namespace reception
{
void Initialize(HWND window)
{
	g_hWnd = window;
	g_settingsPath = GetModuleFsPath(nullptr).remove_filename() / SettingsFileName;
	g_settings = LoadSettings(g_settingsPath);
}

void Shutdown() noexcept
{
	if (g_closing)
		return;
	g_closing = true;
	g_receptionPaused = false;
	UpdatePhoneMuteTimer();
	g_phoneMute.Restore();
	if (g_phoneMute.HasPendingRestores())
		RefreshPhoneMute();
	for (auto& [id, session] : g_audioPlaybackConnections)
	{
		CancelRetry(session);
		CloseConnection(session);
	}
	g_audioPlaybackConnections.clear();
}

void ConnectOnStartup()
{
	if (g_settings.autoConnect && !g_settings.preferredDeviceId.empty())
		RequestConnection(g_settings.preferredDeviceId, std::nullopt, false);
}

void OnConnectionChanged(UINT_PTR token)
{
	UpdateConnectionState(token);
}

void OnTimer(UINT_PTR timer)
{
	if (timer == PhoneMuteTimer)
	{
		if (!g_closing && g_phoneMuteInterval && RefreshPhoneMute())
			RefreshReceptionDisplay();
	}
	else
	{
		RetryConnection(timer);
	}
}

bool ConsumeDisplayUpdate() noexcept
{
	return std::exchange(g_displayUpdatePending, false);
}

bool HasConnections() noexcept
{
	return std::ranges::any_of(g_audioPlaybackConnections, [](const auto& entry) {
		return CanDisconnect(entry.second);
	});
}

std::wstring Status(std::wstring_view discoveredName)
{
	return ReceptionStatus(discoveredName);
}

MenuState GetMenuState()
{
	MenuState state;
	state.preferredId = g_settings.preferredDeviceId;
	state.paused = g_receptionPaused;
	state.autoConnect = g_settings.autoConnect;
	for (const auto& [id, session] : g_audioPlaybackConnections)
	{
		state.canPause |= session.phase == PlaybackPhase::Connected;
		if (CanDisconnect(session))
			state.activePhones.push_back({ id, std::wstring(PhoneName(id, session)) });
	}

	if (!state.preferredId.empty())
	{
		const auto saved = g_audioPlaybackConnections.find(state.preferredId);
		if (saved == g_audioPlaybackConnections.end() ||
			(saved->second.phase == PlaybackPhase::Stopping && !saved->second.restartAfterStop))
			state.connectAction = ConnectAction::Connect;
		else if (saved->second.phase == PlaybackPhase::Waiting)
			state.connectAction = ConnectAction::Reconnect;
	}
	return state;
}

void ConnectSelected(const MenuPhone& phone)
{
	RequestConnection(phone.id, phone.name, true);
}

void ConnectSaved(const std::wstring& id, const MenuPhone* discovered)
{
	RequestConnection(id, discovered ? std::optional(discovered->name) : std::nullopt, false);
}

void Disconnect(const std::wstring& id)
{
	StopConnection(id);
	if (g_receptionPaused && !HasConnections())
		SetReceptionPaused(false);
	else
	{
		UpdatePhoneMuteTimer();
		RefreshReceptionDisplay();
	}
}

bool TogglePause()
{
	return SetReceptionPaused(!g_receptionPaused);
}

void ToggleAutoConnect()
{
	g_settings.autoConnect = !g_settings.autoConnect;
	SaveCurrentSettings();
}

bool SettingsSaveFailed() noexcept
{
	return g_settingsSaveFailed;
}

void RetrySaveSettings() noexcept
{
	if (g_settingsSaveFailed)
		SaveCurrentSettings();
}
}

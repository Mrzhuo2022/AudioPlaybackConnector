#pragma once

struct PhoneAudioSource
{
	std::wstring id;
	std::wstring name;
};

class PhoneAudioMute
{
public:
	bool Apply(std::span<const PhoneAudioSource> sources)
	{
		for (auto& saved : m_muted)
		{
			if (saved.restorePending && std::ranges::any_of(sources, [&saved](const auto& source) {
				return source.id == saved.deviceId;
			}))
				saved.restorePending = false;
		}
		TryRestoreSavedControls();
		const bool restoring = HasPendingRestores();
		if (sources.empty() && !restoring)
		{
			ReleaseIdleResources();
			return false;
		}

		const auto servicePid = AudioServiceProcessId();
		if (std::exchange(m_servicePid, servicePid) != servicePid)
			ResetOutputs();
		if (!servicePid)
			return false;

		if (!m_enumerator)
			m_enumerator = winrt::create_instance<IMMDeviceEnumerator>(__uuidof(MMDeviceEnumerator));
		winrt::com_ptr<IMMDeviceCollection> outputs;
		const auto result = m_enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, outputs.put());
		if (FAILED(result))
		{
			ResetOutputs();
			winrt::throw_hresult(result);
		}
		UINT outputCount = 0;
		winrt::check_hresult(outputs->GetCount(&outputCount));

		bool found = false;
		bool mutedAll = true;
		for (auto& output : m_outputs)
			output.active = false;
		for (UINT index = 0; index < outputCount; ++index)
		{
			winrt::com_ptr<IMMDevice> endpoint;
			if (FAILED(outputs->Item(index, endpoint.put())))
				continue;
			auto* output = GetOutputSessions(*endpoint.get(), sources.empty());
			if (!output || !output->manager)
				continue;

			winrt::com_ptr<IAudioSessionEnumerator> sessions;
			int count = 0;
			// Reuse the endpoint manager, but take a fresh snapshot for newly opened audio sessions.
			if (FAILED(output->manager->GetSessionEnumerator(sessions.put())) || FAILED(sessions->GetCount(&count)))
			{
				output->manager = nullptr;
				continue;
			}

			for (int item = 0; item < count; ++item)
			{
				winrt::com_ptr<IAudioSessionControl> control;
				if (FAILED(sessions->GetSession(item, control.put())))
					continue;
				auto details = control.try_as<IAudioSessionControl2>();
				DWORD pid = 0;
				if (!details || details->GetProcessId(&pid) != S_OK || pid != servicePid)
					continue;

				if (restoring)
					RestoreSession(details, output->id);
				if (sources.empty())
					continue;

				wil::unique_cotaskmem_string displayName;
				if (FAILED(control->GetDisplayName(displayName.put())) || !displayName)
					continue;
				const std::wstring_view label(displayName.get());
				constexpr std::wstring_view suffix = L" A2DP SNK)";
				const auto start = label.find(L'(');
				if (!label.ends_with(suffix) || start == std::wstring_view::npos || start >= label.size() - suffix.size())
					continue;

				const auto phoneName = label.substr(start + 1, label.size() - suffix.size() - start - 1);
				const auto receiver = std::ranges::find_if(sources, [phoneName](const auto& source) {
					return source.name == phoneName;
				});
				if (receiver == sources.end())
					continue;

				found = true;
				mutedAll &= MuteSession(details, output->id, receiver->id);
			}
		}
		std::erase_if(m_outputs, [](const auto& output) { return !output.active; });
		if (sources.empty())
			ReleaseIdleResources();
		return found && mutedAll;
	}

	void Restore(std::wstring_view deviceId = {}) noexcept
	{
		for (auto& saved : m_muted)
		{
			if (deviceId.empty() || saved.deviceId == deviceId)
				saved.restorePending = true;
		}
		TryRestoreSavedControls();
		if (deviceId.empty())
			ReleaseIdleResources();
	}

	bool HasPendingRestores() const noexcept
	{
		return std::ranges::any_of(m_muted, &MutedSession::restorePending);
	}

private:
	struct MutedSession
	{
		std::wstring endpointId;
		std::wstring sessionId;
		std::wstring deviceId;
		winrt::com_ptr<ISimpleAudioVolume> volume;
		bool restorePending = false;
	};
	struct OutputSessions
	{
		std::wstring id;
		winrt::com_ptr<IAudioSessionManager2> manager;
		bool active = false;
	};
	std::vector<MutedSession> m_muted;
	std::vector<OutputSessions> m_outputs;
	wil::unique_schandle m_audioService;
	DWORD m_servicePid = 0;
	winrt::com_ptr<IMMDeviceEnumerator> m_enumerator;

	void ResetOutputs() noexcept
	{
		std::vector<OutputSessions>{}.swap(m_outputs);
		m_enumerator = nullptr;
	}

	void ReleaseIdleResources() noexcept
	{
		if (!m_muted.empty())
			return;
		std::vector<MutedSession>{}.swap(m_muted);
		ResetOutputs();
		m_audioService.reset();
		m_servicePid = 0;
	}

	OutputSessions* GetOutputSessions(IMMDevice& endpoint, bool restoreOnly)
	{
		wil::unique_cotaskmem_string id;
		if (FAILED(endpoint.GetId(id.put())) || !id)
			return nullptr;
		const std::wstring_view endpointId(id.get());
		if (restoreOnly && std::ranges::none_of(m_muted, [endpointId](const auto& saved) {
			return saved.restorePending && saved.endpointId == endpointId;
		}))
			return nullptr;
		const auto existing = std::ranges::find_if(m_outputs, [&id](const auto& output) {
			return output.id == id.get();
		});
		auto& output = existing != m_outputs.end()
			? *existing : m_outputs.emplace_back(OutputSessions{ id.get() });
		output.active = true;
		if (!output.manager)
			endpoint.Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, output.manager.put_void());
		return &output;
	}

	DWORD AudioServiceProcessId() noexcept
	{
		if (!m_audioService)
		{
			wil::unique_schandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
			if (!manager)
				return 0;
			m_audioService.reset(OpenServiceW(manager.get(), L"Audiosrv", SERVICE_QUERY_STATUS));
			if (!m_audioService)
				return 0;
		}
		SERVICE_STATUS_PROCESS status{};
		DWORD required = 0;
		if (!QueryServiceStatusEx(m_audioService.get(), SC_STATUS_PROCESS_INFO,
			reinterpret_cast<BYTE*>(&status), sizeof(status), &required))
		{
			m_audioService.reset();
			return 0;
		}
		return status.dwCurrentState == SERVICE_RUNNING ? status.dwProcessId : 0;
	}

	static bool TryUnmute(const winrt::com_ptr<ISimpleAudioVolume>& volume) noexcept
	{
		return volume && SUCCEEDED(volume->SetMute(FALSE, nullptr));
	}

	void TryRestoreSavedControls() noexcept
	{
		std::erase_if(m_muted, [](const auto& saved) {
			return saved.restorePending && TryUnmute(saved.volume);
		});
	}

	auto FindMutedSession(std::wstring_view endpointId, std::wstring_view sessionId) noexcept
	{
		return std::ranges::find_if(m_muted, [=](const auto& saved) {
			return saved.endpointId == endpointId && saved.sessionId == sessionId;
		});
	}

	void RestoreSession(const winrt::com_ptr<IAudioSessionControl2>& details, std::wstring_view endpointId)
	{
		wil::unique_cotaskmem_string sessionId;
		if (FAILED(details->GetSessionIdentifier(sessionId.put())) || !sessionId)
			return;
		const auto saved = FindMutedSession(endpointId, sessionId.get());
		if (saved != m_muted.end() && saved->restorePending && TryUnmute(details.try_as<ISimpleAudioVolume>()))
			m_muted.erase(saved);
	}

	bool MuteSession(const winrt::com_ptr<IAudioSessionControl2>& details, std::wstring_view endpointId, std::wstring_view deviceId)
	{
		const auto volume = details.try_as<ISimpleAudioVolume>();
		BOOL muted = FALSE;
		if (!volume || FAILED(volume->GetMute(&muted)))
			return false;

		// The session identifier survives replacement of an audio session instance on the same endpoint.
		wil::unique_cotaskmem_string sessionId;
		if (FAILED(details->GetSessionIdentifier(sessionId.put())) || !sessionId)
			return muted != FALSE;
		if (const auto saved = FindMutedSession(endpointId, sessionId.get()); saved != m_muted.end())
		{
			saved->volume = volume;
			return muted || SUCCEEDED(volume->SetMute(TRUE, nullptr));
		}
		if (muted)
			return true;

		// Only restore sessions whose mute flag was changed by this app.
		m_muted.push_back({ std::wstring(endpointId), sessionId.get(), std::wstring(deviceId), volume });
		if (SUCCEEDED(volume->SetMute(TRUE, nullptr)))
			return true;
		m_muted.pop_back();
		return false;
	}
};

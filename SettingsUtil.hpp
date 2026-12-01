#pragma once

#include "Util.hpp"

constexpr wchar_t SettingsFileName[] = L"AudioPlaybackConnector.json";

struct PlaybackSettings
{
	bool autoConnect = true;
	std::wstring preferredDeviceId;
	std::wstring preferredDeviceName;
};

inline PlaybackSettings LoadSettings(const std::filesystem::path& path)
{
	using namespace winrt::Windows::Data::Json;
	constexpr DWORD chunkSize = 4096;
	PlaybackSettings settings;
	try
	{
		wil::unique_hfile hFile(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
		if (!hFile && GetLastError() == ERROR_FILE_NOT_FOUND)
			return settings;
		THROW_LAST_ERROR_IF(!hFile);

		std::string string;
		for (;;)
		{
			size_t size = string.size();
			string.resize(size + chunkSize);
			DWORD read = 0;
			THROW_IF_WIN32_BOOL_FALSE(ReadFile(hFile.get(), string.data() + size, chunkSize, &read, nullptr));
			string.resize(size + read);
			if (read == 0)
				break;
		}

		std::string_view payload(string);
		if (payload.starts_with("\xEF\xBB\xBF"))
			payload.remove_prefix(3);
		if (payload.empty())
			return settings;
		const auto jsonObj = JsonObject::Parse(Utf8ToUtf16(payload));
		const auto missing = JsonValue::CreateNullValue();
		const auto preferred = jsonObj.GetNamedValue(L"preferredDeviceId", missing);
		if (preferred.ValueType() == JsonValueType::String)
			settings.preferredDeviceId = preferred.GetString();
		const auto name = jsonObj.GetNamedValue(L"preferredDeviceName", missing);
		if (!settings.preferredDeviceId.empty() && name.ValueType() == JsonValueType::String)
			settings.preferredDeviceName = name.GetString();
		const auto autoConnect = jsonObj.GetNamedValue(L"autoConnect", missing);
		if (autoConnect.ValueType() == JsonValueType::Boolean)
			settings.autoConnect = autoConnect.GetBoolean();
	}
	CATCH_LOG();
	return settings;
}

[[nodiscard]] inline bool SaveSettings(const std::filesystem::path& path, const PlaybackSettings& settings) noexcept
{
	using namespace winrt::Windows::Data::Json;
	try
	{
		JsonObject jsonObj;
		jsonObj.Insert(L"autoConnect", JsonValue::CreateBooleanValue(settings.autoConnect));
		jsonObj.Insert(L"preferredDeviceId", JsonValue::CreateStringValue(settings.preferredDeviceId));
		if (!settings.preferredDeviceName.empty())
			jsonObj.Insert(L"preferredDeviceName", JsonValue::CreateStringValue(settings.preferredDeviceName));

		auto temporaryPath = path;
		temporaryPath += L".tmp";
		wil::unique_hfile hFile(CreateFileW(temporaryPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
		THROW_LAST_ERROR_IF(!hFile);
		auto cleanup = wil::scope_exit([&] {
			hFile.reset();
			DeleteFileW(temporaryPath.c_str());
		});

		std::string utf8 = Utf16ToUtf8(jsonObj.Stringify());
		DWORD written = 0;
		THROW_IF_WIN32_BOOL_FALSE(WriteFile(hFile.get(), utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr));
		THROW_HR_IF(E_FAIL, written != utf8.size());
		hFile.reset();
		THROW_IF_WIN32_BOOL_FALSE(MoveFileExW(temporaryPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH));
		cleanup.release();
		return true;
	}
	CATCH_LOG();
	return false;
}

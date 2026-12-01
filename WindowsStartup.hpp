#pragma once

#include "Util.hpp"

namespace startup
{
inline constexpr wchar_t RunKey[] = LR"(Software\Microsoft\Windows\CurrentVersion\Run)";
inline constexpr wchar_t ValueName[] = L"AudioPlaybackConnector";
inline constexpr size_t MaxCommandLength = 260;

inline std::wstring CommandLine()
{
	return L"\"" + GetModuleFsPath(nullptr).native() + L"\"";
}

inline bool IsEnabled() noexcept
{
	try
	{
		wchar_t registered[MaxCommandLength + 1]{};
		DWORD bytes = sizeof(registered);
		const auto result = RegGetValueW(HKEY_CURRENT_USER, RunKey, ValueName, RRF_RT_REG_SZ,
			nullptr, registered, &bytes);
		if (result == ERROR_SUCCESS)
			return CompareStringOrdinal(registered, -1, CommandLine().c_str(), -1, TRUE) == CSTR_EQUAL;
	}
	CATCH_LOG();
	return false;
}

[[nodiscard]] inline bool SetEnabled(bool enabled) noexcept
{
	try
	{
		if (enabled)
		{
			const auto command = CommandLine();
			THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE), command.size() > MaxCommandLength);
			THROW_IF_WIN32_ERROR(RegSetKeyValueW(HKEY_CURRENT_USER, RunKey, ValueName, REG_SZ,
				command.c_str(), static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t))));
		}
		else
		{
			const auto result = RegDeleteKeyValueW(HKEY_CURRENT_USER, RunKey, ValueName);
			if (result != ERROR_FILE_NOT_FOUND)
				THROW_IF_WIN32_ERROR(result);
		}
		return true;
	}
	CATCH_LOG();
	return false;
}
}

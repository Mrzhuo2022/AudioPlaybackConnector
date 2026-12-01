#include "pch.h"
#include "I18n.hpp"
#include "FnvHash.hpp"

namespace
{
std::unordered_map<uint32_t, const wchar_t*> hashToStrMap;
}

void LoadTranslateData(HINSTANCE instance)
{
	const LANGID language = GetThreadUILanguage();
	if (PRIMARYLANGID(language) != LANG_CHINESE)
		return;

	const auto dialect = SUBLANGID(language);
	const auto resourceLanguage = MAKELANGID(LANG_CHINESE,
		dialect == SUBLANG_CHINESE_SIMPLIFIED || dialect == SUBLANG_CHINESE_SINGAPORE
		? SUBLANG_CHINESE_SIMPLIFIED : SUBLANG_CHINESE_TRADITIONAL);
	const auto resource = FindResourceExW(instance, L"YMO", MAKEINTRESOURCEW(1), static_cast<LANGID>(resourceLanguage));
	if (!resource)
		return;
	const auto size = SizeofResource(instance, resource);
	const auto data = static_cast<const uint8_t*>(LockResource(LoadResource(instance, resource)));
	uint16_t count;
	if (!data || size < sizeof(count))
		return;
	memcpy(&count, data, sizeof(count));

	constexpr size_t entrySize = sizeof(uint32_t) + sizeof(uint16_t);
	const size_t tableEnd = sizeof(count) + count * entrySize;
	if (tableEnd > size)
		return;

	hashToStrMap.reserve(count);
	for (size_t pos = sizeof(count); pos < tableEnd; pos += entrySize)
	{
		uint32_t hash;
		uint16_t offset;
		memcpy(&hash, data + pos, sizeof(hash));
		memcpy(&offset, data + pos + sizeof(hash), sizeof(offset));
		if (offset >= tableEnd && offset + sizeof(wchar_t) <= size && offset % alignof(wchar_t) == 0)
		{
			auto str = reinterpret_cast<const wchar_t*>(data + offset);
			if (wmemchr(str, L'\0', (size - offset) / sizeof(wchar_t)))
				hashToStrMap.emplace(hash, str);
		}
	}
}

const wchar_t* Translate(const wchar_t* str)
{
	const auto hash = fnv1a_32(str, wcslen(str) * sizeof(wchar_t));
	const auto found = hashToStrMap.find(hash);
	return found != hashToStrMap.end() ? found->second : str;
}

const wchar_t* TranslateContext(const wchar_t* str, const wchar_t* ctxtStr)
{
	auto translation = Translate(ctxtStr);
	if (translation == ctxtStr)
		return str;
	return translation;
}

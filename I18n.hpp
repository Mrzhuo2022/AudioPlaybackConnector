#pragma once

void LoadTranslateData(HINSTANCE instance);
const wchar_t* Translate(const wchar_t* str);
const wchar_t* TranslateContext(const wchar_t* str, const wchar_t* context);

#define _(str) Translate(str)
#define C_(ctxt, str) TranslateContext(str, ctxt L"\004" str)

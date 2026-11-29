#pragma once
#include <windows.h>
#include <string>
#include <string_view>

inline constexpr UINT kProgress = WM_APP + 1;
inline constexpr UINT kFinished = WM_APP + 2;
inline constexpr wchar_t kMusicExe[] = L"Яндекс Музыка.exe";

std::wstring MusicPath();
bool IsFile(const std::wstring& path);
const wchar_t* PlayMusic(HWND dialog, const std::wstring& path, std::wstring_view query);

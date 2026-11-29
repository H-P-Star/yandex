#include "music.h"
#include "resource.h"

#include <commctrl.h>
#include <commdlg.h>
#include <process.h>

#include <memory>

namespace {
constexpr wchar_t kSettings[] = L"Software\\MusicQuickPlay";
constexpr wchar_t kPathValue[] = L"YandexMusicPath";
constexpr wchar_t kPrompt[] = L"Введите запрос и нажмите Enter.";
constexpr int kQueryLimit = 240;

struct Job {
    HWND dialog;
    std::wstring path;
    std::wstring query;
};

void SetStatus(HWND dialog, const wchar_t* text) {
    SetDlgItemTextW(dialog, IDC_STATUS, text);
}

unsigned __stdcall SearchWorker(void* data) {
    const std::unique_ptr<Job> job(static_cast<Job*>(data));
    const wchar_t* result;
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(initialized)) {
        try {
            result = PlayMusic(job->dialog, job->path, job->query);
        } catch (...) {
            result = L"Произошла ошибка при обращении к Яндекс Музыке.";
        }
        CoUninitialize();
    } else {
        result = L"Не удалось запустить Windows UI Automation.";
    }
    PostMessageW(job->dialog, kFinished, 0, reinterpret_cast<LPARAM>(result));
    return 0;
}

void StartSearch(HWND dialog, const std::wstring& path) {
    if (!IsWindowEnabled(GetDlgItem(dialog, IDC_PLAY))) {
        return;
    }

    wchar_t input[kQueryLimit + 1]{};
    GetDlgItemTextW(dialog, IDC_QUERY, input, ARRAYSIZE(input));
    const std::wstring_view text(input);
    const auto start = text.find_first_not_of(L" \t\r\n");
    if (start == text.npos) {
        SetStatus(dialog, L"Введите название трека или имя исполнителя.");
        SetFocus(GetDlgItem(dialog, IDC_QUERY));
        return;
    }

    auto job = std::make_unique<Job>(
        Job{dialog, path, std::wstring(text.substr(start, text.find_last_not_of(L" \t\r\n") - start + 1))});
    EnableWindow(GetDlgItem(dialog, IDC_PLAY), FALSE);
    EnableWindow(GetDlgItem(dialog, IDC_PATH), FALSE);
    SetStatus(dialog, L"Открываю Яндекс Музыку…");

    Job* work = job.release();
    const auto thread = _beginthreadex(nullptr, 0, SearchWorker, work, 0, nullptr);
    if (thread) {
        CloseHandle(reinterpret_cast<HANDLE>(thread));
    } else {
        delete work;
        SendMessageW(dialog, kFinished, 0, reinterpret_cast<LPARAM>(L"Не удалось запустить поиск."));
    }
}

void PickMusicPath(HWND dialog, std::wstring& path) {
    std::wstring file(32768, L'\0');
    if (IsFile(path) && path.size() < file.size()) {
        path.copy(file.data(), path.size());
    } else {
        std::wstring_view(kMusicExe).copy(file.data(), ARRAYSIZE(kMusicExe) - 1);
    }

    OPENFILENAMEW picker{};
    picker.lStructSize = sizeof(picker);
    picker.hwndOwner = dialog;
    picker.lpstrTitle = L"Выберите файл Яндекс Музыка.exe";
    picker.lpstrFilter = L"Яндекс Музыка.exe\0Яндекс Музыка.exe\0Приложения (*.exe)\0*.exe\0";
    picker.lpstrFile = file.data();
    picker.nMaxFile = static_cast<DWORD>(file.size());
    picker.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&picker)) {
        return;
    }

    path.assign(file.c_str());
    const auto bytes = static_cast<DWORD>((path.size() + 1) * sizeof(wchar_t));
    const auto saved = RegSetKeyValueW(HKEY_CURRENT_USER, kSettings, kPathValue, REG_SZ, path.c_str(), bytes);
    SetStatus(dialog, saved == ERROR_SUCCESS
        ? L"Путь сохранён. Можно искать трек."
        : L"Путь доступен до закрытия окна. Сохранить его в Windows не удалось.");
}

INT_PTR CALLBACK DialogProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(dialog, DWLP_USER, lParam);
        SendDlgItemMessageW(dialog, IDC_QUERY, EM_SETLIMITTEXT, kQueryLimit, 0);
        SetStatus(dialog, kPrompt);
        return TRUE;
    }

    switch (message) {
        case WM_COMMAND: {
            auto& path = *reinterpret_cast<std::wstring*>(GetWindowLongPtrW(dialog, DWLP_USER));
            switch (LOWORD(wParam)) {
                case IDC_PLAY: StartSearch(dialog, path); return TRUE;
                case IDC_PATH: PickMusicPath(dialog, path); return TRUE;
                case IDCANCEL: EndDialog(dialog, 0); return TRUE;
            }
            break;
        }
        case kFinished:
            EnableWindow(GetDlgItem(dialog, IDC_PLAY), TRUE);
            EnableWindow(GetDlgItem(dialog, IDC_PATH), TRUE);
            if (GetForegroundWindow() == dialog) {
                SendMessageW(dialog, WM_NEXTDLGCTL, reinterpret_cast<WPARAM>(GetDlgItem(dialog, IDC_QUERY)), TRUE);
            }
            [[fallthrough]];
        case kProgress:
            SetStatus(dialog, reinterpret_cast<const wchar_t*>(lParam));
            return TRUE;
    }

    return FALSE;
}
}

std::wstring MusicPath() {
    std::wstring stored(32768, L'\0');
    auto size = static_cast<DWORD>(stored.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_CURRENT_USER, kSettings, kPathValue, RRF_RT_REG_SZ, nullptr, stored.data(), &size)
        == ERROR_SUCCESS && stored.front() != L'\0') {
        return std::wstring(stored.c_str());
    }

    const wchar_t pattern[] = L"%LOCALAPPDATA%\\Programs\\YandexMusic\\Яндекс Музыка.exe";
    const DWORD needed = ExpandEnvironmentStringsW(pattern, nullptr, 0);
    if (needed == 0) {
        return {};
    }
    std::wstring path(needed, L'\0');
    const DWORD written = ExpandEnvironmentStringsW(pattern, path.data(), needed);
    if (written == 0 || written > needed) {
        return {};
    }
    path.resize(written - 1);
    return path;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    auto path = MusicPath();
    return DialogBoxParamW(instance, MAKEINTRESOURCEW(IDD_MAIN), nullptr, DialogProc,
                          reinterpret_cast<LPARAM>(&path)) == -1 ? 1 : 0;
}

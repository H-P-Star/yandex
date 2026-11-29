#include "music.h"

#include <uiautomationclient.h>
#include <wrl/client.h>
#include <shellapi.h>

#include <chrono>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr wchar_t kWindowMissing[] = L"Окно Яндекс Музыки не открылось.";
constexpr wchar_t kSearchMissing[] = L"Поиск в Яндекс Музыке недоступен. Проверьте, что вы вошли в аккаунт.";
constexpr wchar_t kInputFailed[] = L"Не удалось изменить строку поиска в Яндекс Музыке. Откройте её окно и повторите попытку.";

void Progress(HWND dialog, const wchar_t* text) {
    PostMessageW(dialog, kProgress, 0, reinterpret_cast<LPARAM>(text));
}

struct WindowSearch {
    const std::wstring& path;
    HWND window = nullptr;
    long long largestArea = 0;
};

BOOL CALLBACK FindMusicWindow(HWND window, LPARAM parameter) {
    if (!IsWindowVisible(window) || GetWindow(window, GW_OWNER)) {
        return TRUE;
    }

    auto& search = *reinterpret_cast<WindowSearch*>(parameter);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) {
        return TRUE;
    }
    wchar_t image[32768];
    DWORD length = ARRAYSIZE(image);
    const bool matches = QueryFullProcessImageNameW(process, 0, image, &length)
        && CompareStringOrdinal(image, static_cast<int>(length), search.path.c_str(), -1, TRUE) == CSTR_EQUAL;
    CloseHandle(process);
    if (!matches) {
        return TRUE;
    }

    WINDOWPLACEMENT position{};
    position.length = sizeof(position);
    if (GetWindowPlacement(window, &position)) {
        const RECT rect = position.rcNormalPosition;
        const auto area = static_cast<long long>(rect.right - rect.left) * (rect.bottom - rect.top);
        if (area > search.largestArea) {
            search.window = window;
            search.largestArea = area;
        }
    }
    return TRUE;
}

HWND MusicWindow(const std::wstring& path) {
    WindowSearch search{path};
    EnumWindows(FindMusicWindow, reinterpret_cast<LPARAM>(&search));
    return search.window;
}

void Activate(HWND dialog, HWND window) {
    const bool requestedFocus = GetForegroundWindow() == dialog;
    if (IsIconic(window)) {
        ShowWindowAsync(window, requestedFocus ? SW_RESTORE : SW_SHOWNOACTIVATE);
    }
    if (requestedFocus) {
        SetForegroundWindow(window);
    }
}

template<typename Interface>
ComPtr<Interface> Pattern(IUIAutomationElement* element, PATTERNID id) {
    ComPtr<Interface> pattern;
    element->GetCurrentPatternAs(id, __uuidof(Interface),
                                 reinterpret_cast<void**>(pattern.GetAddressOf()));
    return pattern;
}

bool Invoke(IUIAutomationElement* element) {
    if (auto action = Pattern<IUIAutomationInvokePattern>(element, UIA_InvokePatternId)) {
        return SUCCEEDED(action->Invoke());
    }
    if (auto action = Pattern<IUIAutomationLegacyIAccessiblePattern>(
            element, UIA_LegacyIAccessiblePatternId)) {
        return SUCCEEDED(action->DoDefaultAction());
    }
    return false;
}

bool SelectTab(IUIAutomationElement* element) {
    if (auto selection = Pattern<IUIAutomationSelectionItemPattern>(
            element, UIA_SelectionItemPatternId)) {
        return SUCCEEDED(selection->Select());
    }
    return Invoke(element);
}

std::wstring StringProperty(IUIAutomationElement* element, PROPERTYID property, bool cached = true) {
    VARIANT value{};
    std::wstring result;
    if (SUCCEEDED(cached ? element->GetCachedPropertyValue(property, &value)
                         : element->GetCurrentPropertyValue(property, &value))
        && value.vt == VT_BSTR && value.bstrVal) {
        result.assign(value.bstrVal, SysStringLen(value.bstrVal));
    }
    VariantClear(&value);
    return result;
}

std::wstring Lower(std::wstring value) {
    if (!value.empty()) {
        CharLowerBuffW(value.data(), static_cast<DWORD>(value.size()));
    }
    return value;
}

bool Contains(std::wstring_view value, std::wstring_view part) {
    return value.find(part) != value.npos;
}

bool SearchFieldName(std::wstring_view label) {
    return label == L"поиск" || label == L"search" || label == L"поиск по музыке"
        || label == L"поиск по яндекс музыке"
        || (Contains(label, L"трек") && Contains(label, L"исполнител"))
        || (Contains(label, L"track") && Contains(label, L"artist"));
}

bool PlayLabel(std::wstring_view label) {
    return label == L"play" || label == L"playback" || label == L"play button"
        || label == L"воспроизведение" || label == L"слушать" || label == L"играть"
        || label == L"включить" || label == L"кнопка воспроизведения"
        || label == L"воспроизвести" || label.starts_with(L"play track")
        || label.starts_with(L"воспроизвести трек")
        || label.starts_with(L"включить трек") || label.starts_with(L"слушать трек");
}

bool PauseLabel(std::wstring_view label) {
    return label == L"pause" || label == L"пауза" || label == L"кнопка паузы"
        || label.starts_with(L"приостановить") || label.starts_with(L"кнопка воспроизведения, пауза");
}

struct Node {
    ComPtr<IUIAutomationElement> element;
    int parent = -1;
    int end = 0;
    CONTROLTYPEID type = 0;
    bool visible = false;
    bool enabled = false;
    std::wstring name;
    std::wstring role;
    std::wstring css;
    std::wstring value;
    std::wstring legacyValue;
};
using Tree = std::vector<Node>;

void AppendTree(Tree& tree, ComPtr<IUIAutomationElement> element, int parent, int depth) {
    const auto index = static_cast<int>(tree.size());
    Node node;
    node.element = element;
    node.parent = parent;
    element->get_CachedControlType(&node.type);
    BOOL offscreen = TRUE;
    BOOL enabled = FALSE;
    element->get_CachedIsOffscreen(&offscreen);
    element->get_CachedIsEnabled(&enabled);
    node.visible = !offscreen;
    node.enabled = enabled != FALSE;
    node.name = Lower(StringProperty(element.Get(), UIA_NamePropertyId));
    node.role = StringProperty(element.Get(), UIA_AriaRolePropertyId);
    node.css = Lower(StringProperty(element.Get(), UIA_ClassNamePropertyId));
    if (node.type == UIA_EditControlTypeId || node.type == UIA_HyperlinkControlTypeId
        || node.role == L"searchbox") {
        node.value = StringProperty(element.Get(), UIA_ValueValuePropertyId);
        node.legacyValue = StringProperty(element.Get(), UIA_LegacyIAccessibleValuePropertyId);
    }
    tree.push_back(std::move(node));

    ComPtr<IUIAutomationElementArray> children;
    if (depth < 60 && SUCCEEDED(element->GetCachedChildren(&children)) && children) {
        int count = 0;
        children->get_Length(&count);
        for (int i = 0; i < count; ++i) {
            ComPtr<IUIAutomationElement> child;
            if (SUCCEEDED(children->GetElement(i, &child)) && child) {
                AppendTree(tree, std::move(child), index, depth + 1);
            }
        }
    }
    tree[index].end = static_cast<int>(tree.size());
}

Tree Snapshot(IUIAutomationElement* window, IUIAutomationCacheRequest* cache) {
    Tree tree;
    ComPtr<IUIAutomationElement> snapshot;
    if (SUCCEEDED(window->BuildUpdatedCache(cache, &snapshot)) && snapshot) {
        AppendTree(tree, std::move(snapshot), -1, 0);
    }
    return tree;
}

bool IsEdit(const Node& node) {
    return node.enabled && (node.type == UIA_EditControlTypeId || node.role == L"searchbox");
}

bool IsClearSearch(const Node& node) {
    return node.type == UIA_ButtonControlTypeId && node.enabled
        && (node.name == L"очистить поиск" || node.name == L"clear search");
}

int SearchBox(const Tree& tree, IUIAutomation* automation, IUIAutomationElement* previousField,
              bool openedSearch) {
    for (int index = 0; index < static_cast<int>(tree.size()); ++index) {
        const auto& node = tree[index];
        if (IsEdit(node)
            && (node.role == L"searchbox" || SearchFieldName(node.name)
                || Contains(node.css, L"searchinput") || Contains(node.css, L"searchform"))) {
            return index;
        }
    }

    int onlyEdit = -1;
    bool multipleEdits = false;
    bool clearSearch = false;
    for (int index = 0; index < static_cast<int>(tree.size()); ++index) {
        const auto& node = tree[index];
        clearSearch = clearSearch || IsClearSearch(node);
        if (!IsEdit(node)) {
            continue;
        }
        BOOL same = FALSE;
        if (previousField
            && SUCCEEDED(automation->CompareElements(node.element.Get(), previousField, &same)) && same) {
            return index;
        }
        multipleEdits = onlyEdit >= 0;
        onlyEdit = index;
    }
    return (openedSearch || clearSearch) && !multipleEdits ? onlyEdit : -1;
}

IUIAutomationElement* SearchLink(const Tree& tree) {
    for (const auto& node : tree) {
        if (node.visible && node.enabled && (node.name == L"поиск" || node.name == L"search")
            && (node.type == UIA_HyperlinkControlTypeId || node.type == UIA_ButtonControlTypeId
                || node.type == UIA_TabItemControlTypeId)) {
            return node.element.Get();
        }
    }
    return nullptr;
}

int SearchRegion(const Tree& tree, int field) {
    int document = 0;
    for (int index = field; index >= 0; index = tree[index].parent) {
        if (tree[index].role == L"main" || tree[index].name == L"основная часть"
            || tree[index].name == L"main content") {
            return index;
        }
        if (tree[index].type == UIA_DocumentControlTypeId) {
            document = index;
        }
    }
    return document;
}

bool IsTracksTab(const Node& node) {
    return node.visible && node.enabled && (node.name == L"треки" || node.name == L"tracks")
        && (node.type == UIA_TabItemControlTypeId || node.type == UIA_RadioButtonControlTypeId
            || node.type == UIA_ButtonControlTypeId || node.type == UIA_HyperlinkControlTypeId);
}

bool IsResultTab(const Node& node) {
    return IsTracksTab(node) || (node.visible && (node.type == UIA_TabItemControlTypeId
                                || node.type == UIA_RadioButtonControlTypeId)
        && (node.name == L"топ" || node.name == L"top" || node.name == L"все" || node.name == L"all"));
}

bool NoResults(const Node& node) {
    return node.visible && (node.name.starts_with(L"ничего не найдено") || node.name == L"нет результатов"
        || node.name == L"nothing found" || node.name == L"no results found"
        || node.name.starts_with(L"по вашему запросу ничего не найдено")
        || node.name.starts_with(L"по вашему запросу ничего не нашлось"));
}

bool IsTrack(const Node& node) {
    return (node.type == UIA_HyperlinkControlTypeId
            && (Contains(node.value, L"/track/") || Contains(node.legacyValue, L"/track/")
                || node.name.starts_with(L"трек ") || node.name.starts_with(L"track ")))
        || (node.type == UIA_ImageControlTypeId
            && (node.name.starts_with(L"трек ") || node.name.starts_with(L"track ")))
        || Contains(node.css, L"commontrack") || Contains(node.css, L"trackrow")
        || Contains(node.css, L"trackitem");
}

bool PlayerControls(const Tree& tree, int index, int region) {
    for (; index > region; index = tree[index].parent) {
        const auto& node = tree[index];
        if (node.role == L"contentinfo" || node.role == L"footer"
            || Contains(node.css, L"playerbar") || Contains(node.css, L"playercontrols")
            || node.name == L"плеер" || node.name == L"player") {
            return true;
        }
    }
    return false;
}

bool InTrackRow(const Tree& tree, int button, int region, int tabsEnd) {
    for (int parent = tree[button].parent; parent > region && parent >= tabsEnd; parent = tree[parent].parent) {
        const auto& row = tree[parent];
        if (row.end - parent > 60) {
            break;
        }
        int controls = 0;
        bool track = false;
        for (int index = parent; index < row.end; ++index) {
            const auto& node = tree[index];
            track = track || IsTrack(node);
            if (node.type == UIA_ButtonControlTypeId && (PlayLabel(node.name) || PauseLabel(node.name))) {
                ++controls;
            }
        }
        if (controls > 1) {
            break;
        }
        if (track) {
            return true;
        }
    }
    return false;
}

int TrackButton(const Tree& tree, int region, int tabsEnd) {
    for (int index = tabsEnd; index < tree[region].end; ++index) {
        const auto& node = tree[index];
        if (node.type == UIA_ButtonControlTypeId && node.enabled
            && (PlayLabel(node.name) || PauseLabel(node.name))
            && !PlayerControls(tree, index, region)
            && ((node.name.starts_with(L"play track") || node.name.starts_with(L"воспроизвести трек"))
                || InTrackRow(tree, index, region, tabsEnd))) {
            return index;
        }
    }
    return -1;
}

bool SetSearchText(IUIAutomationElement* field, const wchar_t* text) {
    if (auto value = Pattern<IUIAutomationValuePattern>(field, UIA_ValuePatternId)) {
        if (BSTR buffer = SysAllocString(text)) {
            const HRESULT result = value->SetValue(buffer);
            SysFreeString(buffer);
            if (SUCCEEDED(result)) {
                return true;
            }
        }
    }
    if (auto legacy = Pattern<IUIAutomationLegacyIAccessiblePattern>(
            field, UIA_LegacyIAccessiblePatternId)) {
        return SUCCEEDED(legacy->SetValue(text));
    }
    return false;
}

bool EnterText(HWND window, IUIAutomation* automation, IUIAutomationElement* field, std::wstring_view text) {
    if (GetForegroundWindow() != window || FAILED(field->SetFocus())) {
        return false;
    }

    const auto deadline = Clock::now() + 700ms;
    do {
        if (GetForegroundWindow() != window) {
            return false;
        }

        ComPtr<IUIAutomationElement> focused;
        BOOL same = FALSE;
        if (SUCCEEDED(automation->GetFocusedElement(&focused)) && focused) {
            automation->CompareElements(field, focused.Get(), &same);
        }
        if (same && !(GetAsyncKeyState(VK_CONTROL) & 0x8000) && !(GetAsyncKeyState(VK_MENU) & 0x8000)
            && !(GetAsyncKeyState(VK_SHIFT) & 0x8000) && !(GetAsyncKeyState(VK_LWIN) & 0x8000)
            && !(GetAsyncKeyState(VK_RWIN) & 0x8000)) {
            std::vector<INPUT> keys;
            const auto key = [&keys](WORD code, DWORD flags = 0, WORD scan = 0) {
                INPUT input{};
                input.type = INPUT_KEYBOARD;
                input.ki.wVk = code;
                input.ki.wScan = scan;
                input.ki.dwFlags = flags;
                keys.push_back(input);
            };
            key(VK_CONTROL);
            key('A');
            key('A', KEYEVENTF_KEYUP);
            key(VK_CONTROL, KEYEVENTF_KEYUP);
            if (text.empty()) {
                key(VK_BACK);
                key(VK_BACK, KEYEVENTF_KEYUP);
            } else {
                for (const wchar_t character : text) {
                    key(0, KEYEVENTF_UNICODE, character);
                    key(0, KEYEVENTF_UNICODE | KEYEVENTF_KEYUP, character);
                }
            }
            const auto count = static_cast<UINT>(keys.size());
            return GetForegroundWindow() == window && SendInput(count, keys.data(), sizeof(INPUT)) == count;
        }
        Sleep(25);
    } while (Clock::now() < deadline);
    return false;
}

std::wstring_view FieldValue(const Node& field) {
    return field.value.empty() ? field.legacyValue : field.value;
}

struct SearchResults {
    int start = -1;
    int tracksTab = -1;
    bool empty = false;
};

SearchResults InspectResults(const Tree& tree, int field, int region) {
    SearchResults results;
    for (int index = field + 1; index < tree[region].end; ++index) {
        const auto& node = tree[index];
        if (IsResultTab(node)) {
            results.start = node.end;
            if (results.tracksTab < 0 && IsTracksTab(node)) {
                results.tracksTab = index;
            }
        } else if (results.start < 0 && (node.name == L"лучшие результаты"
                   || node.name == L"best results" || node.name == L"top results")) {
            results.start = index + 1;
        }
        results.empty = results.empty || NoResults(node);
    }
    return results;
}

ComPtr<IUIAutomationCacheRequest> CreateCache(IUIAutomation* automation) {
    ComPtr<IUIAutomationCacheRequest> cache;
    ComPtr<IUIAutomationCondition> raw;
    if (FAILED(automation->CreateCacheRequest(&cache))
        || FAILED(automation->get_RawViewCondition(&raw))
        || FAILED(cache->put_TreeFilter(raw.Get()))
        || FAILED(cache->put_TreeScope(static_cast<TreeScope>(TreeScope_Element | TreeScope_Descendants)))) {
        return {};
    }
    for (PROPERTYID property : {UIA_ControlTypePropertyId, UIA_IsOffscreenPropertyId,
                                UIA_IsEnabledPropertyId, UIA_NamePropertyId,
                                UIA_AriaRolePropertyId, UIA_ClassNamePropertyId,
                                UIA_ValueValuePropertyId, UIA_LegacyIAccessibleValuePropertyId}) {
        if (FAILED(cache->AddProperty(property))) {
            return {};
        }
    }
    return cache;
}

const wchar_t* StartTrack(const Tree& tree, int button) {
    auto* element = tree[button].element.Get();
    if (PauseLabel(tree[button].name)) {
        return L"Этот трек уже воспроизводится.";
    }
    if (!Invoke(element)) {
        return L"Трек найден. Не удалось нажать кнопку воспроизведения в Яндекс Музыке.";
    }

    const auto deadline = Clock::now() + 2200ms;
    do {
        if (PauseLabel(Lower(StringProperty(element, UIA_NamePropertyId, false)))) {
            return L"Яндекс Музыка начала воспроизведение.";
        }
        Sleep(125);
    } while (Clock::now() < deadline);
    return L"Нажата кнопка воспроизведения. Проверьте плеер Яндекс Музыки.";
}
}

bool IsFile(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

const wchar_t* PlayMusic(HWND dialog, const std::wstring& path, std::wstring_view query) {
    if (!IsFile(path)) {
        return L"Яндекс Музыка не найдена. Укажите путь к её EXE в этом окне.";
    }

    HWND window = MusicWindow(path);
    if (!window) {
        const HINSTANCE launched = ShellExecuteW(dialog, L"open", path.c_str(),
                                                 L"--force-renderer-accessibility", nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(launched) <= 32) {
            return L"Не удалось запустить Яндекс Музыку по указанному пути.";
        }

        const auto deadline = Clock::now() + 15s;
        while (!window && Clock::now() < deadline) {
            Sleep(100);
            window = MusicWindow(path);
        }
        if (!window) {
            return kWindowMissing;
        }
    }
    Activate(dialog, window);
    Progress(dialog, L"Открываю поиск в Яндекс Музыке…");

    ComPtr<IUIAutomation> automation;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(automation.GetAddressOf())))) {
        return L"Windows UI Automation недоступна.";
    }
    auto cache = CreateCache(automation.Get());
    ComPtr<IUIAutomationElement> root;
    if (!cache || FAILED(automation->ElementFromHandle(window, &root)) || !root) {
        return L"Не удалось прочитать окно Яндекс Музыки.";
    }

    enum class Phase { Locate, Clear, Submit, Results };
    Phase phase = Phase::Locate;
    ComPtr<IUIAutomationElement> knownField;
    auto navigationRetry = Clock::time_point{};
    auto inputRetry = Clock::time_point{};
    const std::wstring requested(query);
    bool usedKeyboard = false;
    bool openedTracks = false;
    Clock::time_point filtersReady{};
    auto deadline = Clock::now() + 12s;
    while (Clock::now() < deadline) {
        if (!IsWindow(window)) {
            return L"Окно Яндекс Музыки закрылось.";
        }

        Tree tree = Snapshot(root.Get(), cache.Get());
        const int field = SearchBox(tree, automation.Get(), knownField.Get(),
                                    navigationRetry != Clock::time_point{});
        if (field < 0) {
            if (phase == Phase::Locate && Clock::now() >= navigationRetry) {
                if (auto* link = SearchLink(tree)) {
                    if (Invoke(link)) {
                        navigationRetry = Clock::now() + 2s;
                    }
                }
            }
            Sleep(100);
            continue;
        }

        knownField = tree[field].element;
        const auto value = FieldValue(tree[field]);
        const int region = SearchRegion(tree, field);
        const auto results = InspectResults(tree, field, region);
        const int button = results.start >= 0 ? TrackButton(tree, region, results.start) : -1;
        const auto write = [&](const wchar_t* text) {
            usedKeyboard = !SetSearchText(knownField.Get(), text);
            inputRetry = Clock::now() + 650ms;
            return !usedKeyboard || EnterText(window, automation.Get(), knownField.Get(), text);
        };

        if (phase == Phase::Locate) {
            if (value == query) {
                phase = Phase::Results;
            } else {
                phase = Phase::Clear;
                if (!value.empty() && !write(L"")) {
                    return kInputFailed;
                }
            }
        }

        // Result filters may remain mounted after the old list has been removed.
        if (phase == Phase::Clear && value.empty() && button < 0 && !results.empty) {
            if (!write(requested.c_str())) {
                return kInputFailed;
            }
            phase = Phase::Submit;
            deadline = Clock::now() + 12s;
            Progress(dialog, L"Ищу трек…");
        } else if (phase == Phase::Submit && value == query) {
            phase = Phase::Results;
        } else if ((phase == Phase::Clear && !value.empty()) || phase == Phase::Submit) {
            if (!usedKeyboard && Clock::now() >= inputRetry && GetForegroundWindow() == window) {
                usedKeyboard = true;
                if (!EnterText(window, automation.Get(), knownField.Get(),
                               phase == Phase::Clear ? std::wstring_view{} : query)) {
                    return kInputFailed;
                }
            }
        }

        if (phase == Phase::Results) {
            if (value != query) {
                return L"Запрос в Яндекс Музыке изменился. Отправьте его снова.";
            }
            if (button >= 0) {
                return StartTrack(tree, button);
            }
            if (results.empty) {
                return L"По этому запросу Яндекс Музыка не нашла треков.";
            }
            if (results.tracksTab >= 0 && !openedTracks) {
                if (filtersReady == Clock::time_point{}) {
                    filtersReady = Clock::now();
                } else if (Clock::now() - filtersReady >= 500ms) {
                    openedTracks = SelectTab(tree[results.tracksTab].element.Get());
                }
            }
        }

        Sleep(110);
    }
    switch (phase) {
        case Phase::Locate: return kSearchMissing;
        case Phase::Clear: return L"Яндекс Музыка не очистила предыдущую выдачу. Повторите запрос.";
        case Phase::Submit: return kInputFailed;
        case Phase::Results: return L"Не удалось найти кнопку нужного трека. Проверьте результаты в Яндекс Музыке.";
    }
    return kSearchMissing;
}

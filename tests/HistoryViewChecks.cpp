#include <Windows.h>
#include <CommCtrl.h>
#include <CommDlg.h>
#include <shellapi.h>
#include <ShlObj.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <exception>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Inspect lifecycle and row mappings without exposing test APIs in the plugin.
#define private public
#include "../ProcessTrafficPlugin/TrafficDetailWindow.h"
#undef private

namespace
{
DWORD uiThread = GetCurrentThreadId();
HANDLE iconGate = CreateEventW(nullptr, TRUE, FALSE, nullptr);
std::atomic<unsigned> shellCalls{}, uiShellCalls{}, iconsCreated{}, iconsDestroyed{};
bool realIcons = false;
bool testProgramMenu = false;
UINT programMenuState = 0;
UINT testCopyCommand{};
std::wstring copyMenuLabel, copiedRowText;
std::wstring selectedProgramPath;
std::wstring openedParentPath;
std::wstring locationPrompt;
bool locationCalledOnUi{};
bool acceptParent{ true };
size_t selectedPathChars{};
HANDLE locationGate = CreateEventW(nullptr, TRUE, TRUE, nullptr);

DWORD widgetBackground{}, widgetInk{};
int widgetProbeY{-1};
bool widgetProbeHasInk{};
RECT widgetHeaderProbe[3]{};
int widgetHeaderMid[3]{};
POINT widgetButtonProbe{ -1, -1 };
DWORD widgetButtonFill{};
std::wstring selectedWidgetSkin;
BOOL WINAPI InspectWidgetFrame(HWND hwnd, HDC screen, POINT* destination, SIZE* size, HDC source,
    POINT* origin, COLORREF color, BLENDFUNCTION* blend, DWORD flags);

BOOL WINAPI TestTrackPopupMenu(HMENU menu, UINT flags, int x, int y, int reserved, HWND owner, const RECT* rect)
{
    if (testCopyCommand)
    {
        wchar_t text[96]{};
        GetMenuStringW(menu, testCopyCommand, text, ARRAYSIZE(text), MF_BYCOMMAND);
        copyMenuLabel = text;
        return text[0] ? testCopyCommand : 0;
    }
    if (!testProgramMenu) return TrackPopupMenu(menu, flags, x, y, reserved, owner, rect);
    programMenuState = GetMenuState(menu, 1, MF_BYCOMMAND);
    return (programMenuState & (MF_DISABLED | MF_GRAYED)) ? 0 : 1;
}

BOOL WINAPI TestOpenClipboard(HWND owner) { return testCopyCommand ? TRUE : OpenClipboard(owner); }
BOOL WINAPI TestEmptyClipboard() { return testCopyCommand ? TRUE : EmptyClipboard(); }
BOOL WINAPI TestCloseClipboard() { return testCopyCommand ? TRUE : CloseClipboard(); }

HANDLE WINAPI TestSetClipboardData(UINT format, HANDLE memory)
{
    if (!testCopyCommand) return SetClipboardData(format, memory);
    if (format != CF_UNICODETEXT) return nullptr;
    const auto* text = static_cast<const wchar_t*>(GlobalLock(memory));
    if (!text) return nullptr;
    copiedRowText = text;
    GlobalUnlock(memory);
    GlobalFree(memory);
    return reinterpret_cast<HANDLE>(TRUE);
}

HRESULT WINAPI TestOpenFolderAndSelectItems(PCIDLIST_ABSOLUTE item, UINT count, PCUITEMID_CHILD_ARRAY children, DWORD flags)
{
    if (!testProgramMenu) return SHOpenFolderAndSelectItems(item, count, children, flags);
    locationCalledOnUi = GetCurrentThreadId() == uiThread;
    WaitForSingleObject(locationGate, 3000);
    wchar_t path[MAX_PATH]{};
    if (count != 0 || !SHGetPathFromIDListW(item, path)) return E_FAIL;
    selectedProgramPath = path;
    return S_OK;
}

BOOL WINAPI TestShellExecuteExW(SHELLEXECUTEINFOW* info)
{
    if (!testProgramMenu) return ShellExecuteExW(info);
    openedParentPath = info->lpFile;
    return TRUE;
}

int WINAPI TestMessageBoxW(HWND owner, LPCWSTR text, LPCWSTR caption, UINT type)
{
    if (!testProgramMenu) return MessageBoxW(owner, text, caption, type);
    return IDOK;
}

DWORD_PTR WINAPI TestShellIcon(LPCWSTR path, DWORD attributes, SHFILEINFOW* info, UINT size, UINT flags)
{
    if (realIcons) return SHGetFileInfoW(path, attributes, info, size, flags);
    if ((flags & SHGFI_USEFILEATTRIBUTES) == 0)
    {
        ++shellCalls;
        if (GetCurrentThreadId() == uiThread) ++uiShellCalls;
        else WaitForSingleObject(iconGate, 5000);
    }
    info->hIcon = CopyIcon(LoadIconW(nullptr, IDI_APPLICATION));
    if (info->hIcon) ++iconsCreated;
    return info->hIcon != nullptr;
}

BOOL WINAPI TestDestroyIcon(HICON icon)
{
    if (!realIcons && icon) ++iconsDestroyed;
    return DestroyIcon(icon);
}

BOOL WINAPI TestGetOpenFileNameW(OPENFILENAMEW* file)
{
    if (selectedWidgetSkin.empty()) return FALSE;
    return wcscpy_s(file->lpstrFile, file->nMaxFile, selectedWidgetSkin.c_str()) == 0;
}
}

#define SHGetFileInfoW TestShellIcon
#define DestroyIcon TestDestroyIcon
#define TrackPopupMenu TestTrackPopupMenu
#define OpenClipboard TestOpenClipboard
#define EmptyClipboard TestEmptyClipboard
#define CloseClipboard TestCloseClipboard
#define SetClipboardData TestSetClipboardData
#define SHOpenFolderAndSelectItems TestOpenFolderAndSelectItems
#define ShellExecuteExW TestShellExecuteExW
#define MessageBoxW TestMessageBoxW
#define UpdateLayeredWindow InspectWidgetFrame
#define GetOpenFileNameW TestGetOpenFileNameW
#include "../ProcessTrafficPlugin/TrafficDetailWindow.cpp"
#undef GetOpenFileNameW
#undef UpdateLayeredWindow
#undef MessageBoxW
#undef ShellExecuteExW
#undef SHOpenFolderAndSelectItems
#undef TrackPopupMenu
#undef SetClipboardData
#undef CloseClipboard
#undef EmptyClipboard
#undef OpenClipboard
#undef DestroyIcon
#undef SHGetFileInfoW

namespace
{
BOOL WINAPI InspectWidgetFrame(HWND hwnd, HDC screen, POINT* destination, SIZE* size, HDC source,
    POINT* origin, COLORREF color, BLENDFUNCTION* blend, DWORD flags)
{
    widgetBackground = widgetInk = 0;
    widgetProbeHasInk = false;
    DIBSECTION section{};
    if (GetObjectW(GetCurrentObject(source, OBJ_BITMAP), sizeof(section), &section) == sizeof(section) && section.dsBm.bmBits)
    {
        const auto* pixels = static_cast<const DWORD*>(section.dsBm.bmBits);
        constexpr DWORD ink = 0xff000000 | (kInk >> 16) | (kInk & 0xff00) | ((kInk & 0xff) << 16);
        widgetBackground = pixels[size->cx + 1];
        if (widgetButtonProbe.x >= 0 && widgetButtonProbe.y >= 0 &&
            widgetButtonProbe.x < size->cx && widgetButtonProbe.y < size->cy)
            widgetButtonFill = pixels[widgetButtonProbe.y * size->cx + widgetButtonProbe.x];
        if (widgetProbeY >= 0 && widgetProbeY < size->cy)
        {
            const auto* row = pixels + widgetProbeY * size->cx;
            widgetProbeHasInk = std::any_of(row, row + size->cx,
                [](DWORD pixel) { return (pixel >> 24) > (widgetBackground >> 24); });
        }
        for (int i = 0; i < 3; ++i)
        {
            const auto& box = widgetHeaderProbe[i];
            LONG left = box.right, right = box.left - 1;
            for (LONG y = box.top; y < box.bottom; ++y)
                for (LONG x = box.left; x < box.right; ++x)
                    if (pixels[y * size->cx + x] != widgetBackground)
                    {
                        left = (std::min)(left, x);
                        right = (std::max)(right, x);
                    }
            widgetHeaderMid[i] = left <= right ? (left + right + 1) / 2 : -1;
        }
        for (int i = 0; i < size->cx * size->cy; ++i)
            if (pixels[i] == ink)
            {
                widgetInk = pixels[i];
                break;
            }
    }
    return UpdateLayeredWindow(hwnd, screen, destination, size, source, origin, color, blend, flags);
}

void Check(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

template<class Predicate>
void PumpUntil(Predicate done, ULONGLONG timeout_ms = 15000)
{
    const auto deadline = GetTickCount64() + timeout_ms;
    while (!done() && GetTickCount64() < deadline)
    {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        Sleep(1);
    }
    Check(done(), "Timed out waiting for icon results");
}

HWND CreateHiddenWindow(CTrafficDetailWindow& view)
{
    view.EnsureWindowClassRegistered();
    view.EnsureCommonControlsInitialized();
    HWND hwnd = CreateWindowExW(kDetailWindowExStyle, kWindowClassName, L"History view checks", kDetailWindowStyle,
        0, 0, 900, 740, nullptr, nullptr, GetModuleHandleW(nullptr), &view);
    Check(hwnd != nullptr, "Could not create hidden test window");
    KillTimer(hwnd, kRefreshTimerId);
    return hwnd;
}

void CaptureWindow(HWND hwnd, const std::filesystem::path& path);

std::wstring MakeWidgetSkin(const std::filesystem::path& directory)
{
    std::filesystem::create_directories(directory);
    const auto path = directory / L"\u80cc\u666f.bmp";
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER bitmap{ sizeof(bitmap) };
    const unsigned char pixels[]{ 0, 64, 255, 255, 32, 0, 255, 32, 0, 0, 64, 255,
        0, 64, 255, 255, 32, 0, 255, 32, 0, 0, 64, 255 };
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(bitmap);
    file.bfSize = file.bfOffBits + sizeof(pixels);
    bitmap.biWidth = 4;
    bitmap.biHeight = 2;
    bitmap.biPlanes = 1;
    bitmap.biBitCount = 24;
    bitmap.biSizeImage = sizeof(pixels);
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char*>(&file), sizeof(file));
    output.write(reinterpret_cast<const char*>(&bitmap), sizeof(bitmap));
    output.write(reinterpret_cast<const char*>(pixels), sizeof(pixels));
    output.close();
    Check(static_cast<bool>(output), "Could not write the widget skin fixture");
    return path.wstring();
}

void CheckTooltipOptions(CProcNetPlugin& plugin, const std::filesystem::path& fixture)
{
    using Language = CHistoryTrafficStore::DisplayLanguage;
    plugin.m_historyStore.Initialize(fixture.wstring());
    selectedWidgetSkin = MakeWidgetSkin(fixture);
    Check(!LoadWidgetBackground(selectedWidgetSkin, 1, 1).empty(), "The native picker could not validate a supported image");
    plugin.m_networkStore.Initialize(fixture.wstring());
    plugin.m_networkCollector.Observe({ { L"options-adapter", L"Adapter fixture", 1, 0, 0, true, true } }, 1, 1000);
    plugin.m_detailWindow = std::make_unique<CTrafficDetailWindow>(plugin);
    auto& view = *plugin.m_detailWindow;
    const auto owner = CreateHiddenWindow(view);
    RECT area{}, live{}, total{}, options_button{}, pause{};
    GetClientRect(owner, &area);
    GetWindowRect(view.m_liveViewButton, &live);
    GetWindowRect(view.m_toggleViewButton, &total);
    GetWindowRect(view.m_optionsButton, &options_button);
    GetWindowRect(view.m_pauseRefreshButton, &pause);
    POINT left{ live.left, live.top }, right{ pause.right, pause.top };
    ScreenToClient(owner, &left); ScreenToClient(owner, &right);
    Check(left.x == kMargin && right.x == area.right - kMargin && live.right < total.left &&
        total.right < options_button.left && options_button.right < pause.left, "The toolbar groups are not in the requested order");
    ITMPlugin& host_entry = plugin;
    const std::wstring initial_text = host_entry.GetTooltipInfo();
    Check(initial_text.compare(0, 3, L"\u00a0\n\u00a0") == 0 && initial_text.find(L"3. ") != std::wstring::npos &&
        initial_text.find(L"4. ") == std::wstring::npos, "Default tooltip did not include the indented heading and three rows");

    static bool numeric_layout_ok{}, steps_ok{}, pid_default_on{}, widget_options_ok{};
    const auto edit = [](HWND owner, bool accept) {
        const auto handler = accept ? +[](HWND hwnd, UINT, UINT_PTR timer, DWORD) {
            const auto dialog = GetLastActivePopup(hwnd);
            const auto rows = GetDlgItem(dialog, kOptionsRowsId);
            if (!rows) return;
            KillTimer(hwnd, timer);
            SetDlgItemInt(dialog, kOptionsRowsId, 9, FALSE);
            const auto font = SendMessageW(rows, WM_GETFONT, 0, 0);
            const auto dc = GetDC(rows);
            const auto old = SelectObject(dc, reinterpret_cast<HFONT>(font));
            TEXTMETRICW metrics{};
            GetTextMetricsW(dc, &metrics);
            SelectObject(dc, old);
            ReleaseDC(rows, dc);
            RECT client{}, format{}, frame{};
            GetClientRect(rows, &client);
            GetWindowRect(rows, &frame);
            SendMessageW(rows, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&format));
            numeric_layout_ok = font && font == SendDlgItemMessageW(dialog, kOptionsLanguageId, WM_GETFONT, 0, 0) &&
                (GetWindowLongPtrW(rows, GWL_STYLE) & (ES_CENTER | ES_RIGHT)) == ES_LEFT && format.left <= 5 &&
                format.right <= client.right - 3 && frame.right - frame.left == client.right + 2 &&
                std::abs(format.top * 2 + metrics.tmHeight - client.bottom) <= 2;
            if (!numeric_layout_ok) std::cerr << "Rows edit: font " << font << " vs "
                << SendDlgItemMessageW(dialog, kOptionsLanguageId, WM_GETFONT, 0, 0) << ", text height "
                << metrics.tmHeight << ", format " << format.left << ',' << format.top << ',' << format.right << ','
                << format.bottom << ", client height " << client.bottom << '\n';
            const auto spinner = GetDlgItem(dialog, kOptionsRowsSpinnerId);
            RECT stepper{};
            GetClientRect(spinner, &stepper);
            const auto click_step = [&](int y) {
                const auto pt = MAKELPARAM(stepper.right / 2, y);
                SendMessageW(spinner, WM_LBUTTONDOWN, MK_LBUTTON, pt);
                SendMessageW(spinner, WM_LBUTTONUP, 0, pt);
                return ReadTooltipRows(dialog);
            };
            steps_ok = click_step(stepper.bottom / 4) == 10 && click_step(stepper.bottom * 3 / 4) == 9;
            CaptureWindow(dialog, std::filesystem::path(L"build") / L"plugin-options.bmp");
            RECT area{};
            GetWindowRect(rows, &area);
            const auto point = MAKELPARAM(area.left + 2, area.top + 2);
            for (const int delta : { WHEEL_DELTA, WHEEL_DELTA, -WHEEL_DELTA })
                SendMessageW(rows, WM_MOUSEWHEEL, MAKEWPARAM(0, delta), point);
            ComboBox_SetCurSel(GetDlgItem(dialog, kOptionsLanguageId), static_cast<int>(Language::Chinese));
            Button_SetCheck(GetDlgItem(dialog, kOptionsOriginalNamesId), BST_CHECKED);
            Button_SetCheck(GetDlgItem(dialog, kOptionsShowTooltipId), BST_UNCHECKED);
            Button_SetCheck(GetDlgItem(dialog, kOptionsKeepLogsId), BST_CHECKED);
            pid_default_on = Button_GetCheck(GetDlgItem(dialog, kHidePidCheckId)) == BST_CHECKED;
            const auto widget = GetDlgItem(dialog, kOptionsShowWidgetId);
            const auto slider = GetDlgItem(dialog, kTransparencySliderId);
            DWORD_PTR chrome{};
            widget_options_ok = widget && slider && Button_GetCheck(widget) == BST_CHECKED && IsWindowVisible(slider) &&
                SendMessageW(slider, TBM_GETRANGEMAX, 0, 0) == 100 &&
                GetWindowSubclass(slider, InputChromeProc, 2, &chrome) && chrome == TrackChrome;
            LONG previous_top = 0;
            for (const auto id : { kOptionsLanguageId, kAdapterComboId, kOptionsOriginalNamesId, kHidePidCheckId,
                kOptionsRowsId, kOptionsShowTooltipId, kOptionsShowWidgetId, kTransparencySliderId, kWidgetSkinBrowseId, kOptionsKeepLogsId, IDOK })
            {
                RECT control{};
                widget_options_ok = widget_options_ok && GetWindowRect(GetDlgItem(dialog, id), &control) &&
                    (previous_top == 0 || control.top > previous_top);
                previous_top = control.top;
            }
            SendMessageW(slider, TBM_SETPOS, TRUE, 35);
            SendMessageW(slider, WM_KEYDOWN, VK_RIGHT, 0);
            widget_options_ok = widget_options_ok && SendMessageW(slider, TBM_GETPOS, 0, 0) == 36;
            SendMessageW(slider, WM_KEYDOWN, VK_LEFT, 0);
            SendMessageW(dialog, WM_HSCROLL, TB_THUMBPOSITION, reinterpret_cast<LPARAM>(slider));
            wchar_t percent[8]{};
            GetDlgItemTextW(dialog, kTransparencyValueId, percent, ARRAYSIZE(percent));
            SendMessageW(dialog, WM_COMMAND, kWidgetSkinBrowseId, 0);
            wchar_t skin_name[32]{};
            GetDlgItemTextW(dialog, kWidgetSkinNameId, skin_name, ARRAYSIZE(skin_name));
            widget_options_ok = widget_options_ok && std::wstring_view(skin_name) == L"\u80cc\u666f.bmp" &&
                IsWindowEnabled(GetDlgItem(dialog, kWidgetSkinResetId));
            Button_SetCheck(widget, BST_UNCHECKED);
            SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(kOptionsShowWidgetId, BN_CLICKED), reinterpret_cast<LPARAM>(widget));
            widget_options_ok = widget_options_ok && !IsWindowVisible(slider) && !IsWindowVisible(GetDlgItem(dialog, kWidgetSkinBrowseId)) &&
                std::wstring_view(percent) == L"35%";
            Button_SetCheck(GetDlgItem(dialog, kHidePidCheckId), BST_UNCHECKED);
            ComboBox_SetCurSel(GetDlgItem(dialog, kAdapterComboId), 1);
            PostMessageW(dialog, WM_COMMAND, IDOK, 0);
        } : +[](HWND hwnd, UINT, UINT_PTR timer, DWORD) {
            const auto dialog = GetLastActivePopup(hwnd);
            const auto rows = GetDlgItem(dialog, kOptionsRowsId);
            if (!rows) return;
            KillTimer(hwnd, timer);
            SetDlgItemInt(dialog, kOptionsRowsId, 20, FALSE);
            Button_SetCheck(GetDlgItem(dialog, kOptionsShowTooltipId), BST_CHECKED);
            Button_SetCheck(GetDlgItem(dialog, kOptionsKeepLogsId), BST_UNCHECKED);
            Button_SetCheck(GetDlgItem(dialog, kHidePidCheckId), BST_CHECKED);
            ComboBox_SetCurSel(GetDlgItem(dialog, kAdapterComboId), 0);
            SendMessageW(dialog, WM_COMMAND, kWidgetSkinResetId, 0);
            PostMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
        };
        Check(SetTimer(owner, 5, 10, handler) != 0, "Cannot drive options dialog");
    };
    edit(owner, true);
    Check(host_entry.ShowOptionsDialog(owner) == ITMPlugin::OR_OPTION_CHANGED, "Host options entry did not save");
    Check(numeric_layout_ok, "Rows field did not match the language font or align left and vertically centered");
    Check(steps_ok, "Styled native stepper did not keep its up/down clicks");
    Check(widget_options_ok, "Widget transparency was not shown only when enabled, or the percent did not track the slider");
    Check(pid_default_on && plugin.GetNetworkSnapshot().preferredId == L"options-adapter",
        "Anonymous PID hiding did not default on, or adapter choice did not save");
    edit(owner, false);
    SendMessageW(owner, WM_COMMAND, MAKEWPARAM(kOptionsButtonId, BN_CLICKED), reinterpret_cast<LPARAM>(view.m_optionsButton));
    const CHistoryTrafficStore::DisplayOptions expected{ Language::Chinese, 10, true, false, true, false, false, true, 35, selectedWidgetSkin };
    selectedWidgetSkin.clear();
    Check(plugin.GetDisplayOptions() == expected && view.GetSelectedLanguage() == Language::Chinese && !*host_entry.GetTooltipInfo(),
        "Details options cancellation did not preserve settings from the host entry");
    CHistoryTrafficStore reopened;
    reopened.Initialize(fixture.wstring());
    Check(reopened.GetDisplayOptions() == expected,
        "Tooltip rows or language did not survive reopening state");
    Check(plugin.GetNetworkSnapshot().preferredId == L"options-adapter" &&
        !GetDlgItem(owner, kAdapterComboId) && !GetDlgItem(owner, kHidePidCheckId),
        "Cancel changed the adapter or the main view still has the moved controls");
    plugin.m_networkCollector.SelectAdapter(L"");

    const auto tooltip = CreateWindowExW(0, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP,
        0, 0, 0, 0, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(tooltip != nullptr, "Native tooltip did not open");
    SendMessageW(tooltip, TTM_SETMAXTIPWIDTH, 0, 600);
    TOOLINFOW tool{ TTTOOLINFOW_V2_SIZE };
    tool.uFlags = TTF_TRACK | TTF_ABSOLUTE;
    tool.hwnd = owner;
    tool.uId = 1;
    GetClientRect(owner, &tool.rect);
    wchar_t tooltip_seed[] = L"Traffic";
    tool.lpszText = tooltip_seed;
    Check(SendMessageW(tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool)) != FALSE,
        "Cannot register native tooltip text");
    const auto measure = [&](std::wstring text, int rows) {
        Check(std::count(text.begin(), text.end(), L'\n') == rows + 1 && text.find(L"ETW") == std::wstring::npos,
            "The tooltip did not reserve the configured number of ranking rows");
        text.insert(0, L"Host statistics\r\n");
        tool.lpszText = text.data();
        SendMessageW(tooltip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
        SendMessageW(tooltip, TTM_TRACKPOSITION, 0, MAKELPARAM(50, 50));
        SendMessageW(tooltip, TTM_TRACKACTIVATE, TRUE, reinterpret_cast<LPARAM>(&tool));
        RECT bounds{};
        Check(GetWindowRect(tooltip, &bounds) && bounds.right > bounds.left && bounds.bottom > bounds.top,
            "Native tooltip did not measure the text");
        SendMessageW(tooltip, TTM_TRACKACTIVATE, FALSE, reinterpret_cast<LPARAM>(&tool));
        return std::pair{ bounds.right - bounds.left, bounds.bottom - bounds.top };
    };
    std::vector<CHybridTrafficCollector::AppSnapshot> sample(3);
    sample[0].name = L"a&b.exe"; sample[0].rxPerSec = 1; sample[0].txPerSec = 999;
    sample[1].name = L"\u6d4b\u8bd5" + std::wstring(100, L'W'); sample[1].txPerSec = UINT64_MAX;
    sample[2].name = L"verge-mihomo.exe"; sample[2].rxPerSec = 448; sample[2].txPerSec = 380;
    auto full_ranking = sample;
    full_ranking.resize(20);
    for (size_t i = sample.size(); i < full_ranking.size(); ++i)
    {
        full_ranking[i].name = L"other.exe";
        full_ranking[i].rxPerSec = 4096 + i;
    }
    const auto dc = GetDC(tooltip);
    const auto old_font = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(tooltip, WM_GETFONT, 0, 0)));
    const auto right_edge = [&](std::wstring_view line, const std::wstring& field) {
        const auto start = line.find(field);
        Check(start != std::wstring_view::npos, "Missing tooltip column value");
        RECT extent{};
        DrawTextW(dc, line.data(), static_cast<int>(start + field.size()), &extent, DT_SINGLELINE | DT_CALCRECT);
        return extent.right;
    };
    for (const auto language : { Language::English, Language::Chinese })
    {
        for (const int rows : { 3, 10, 20 })
        {
            Check(plugin.m_historyStore.SetDisplayOptions({ language, rows, true }), "Cannot save test row count");
            plugin.m_collector.m_snapshot.clear();
            const auto initial = measure(host_entry.GetTooltipInfo(), rows);
            plugin.m_collector.m_snapshot = rows == 20 ? full_ranking : sample;
            const std::wstring text = host_entry.GetTooltipInfo();
            if (rows == 20)
                Check(text.find(L"20. verge-mihomo.exe") != std::wstring::npos,
                    "The application name was truncated at a two-digit rank");
            const auto active = measure(text, rows);
            if (active != initial) std::cerr << "Tooltip " << initial.first << 'x' << initial.second << " -> "
                << active.first << 'x' << active.second << '\n';
            Check(active == initial, "Native tooltip resized when ranking contents changed");
            const size_t heading = text.find(L'\n') + 1;
            const std::wstring_view header(text.data() + heading, text.find(L'\n', heading) - heading);
            Check(header.front() == L'\u00a0' && header.back() == L'\u00a0', "Tooltip heading has uneven outer padding");
            const auto name = text.find(sample[2].name);
            Check(name != std::wstring::npos, "The tooltip did not display the full process name");
            const auto start = text.rfind(L'\n', name) + 1;
            const std::wstring_view row(text.data() + start, text.find(L'\n', name) - start);
            const auto down = language == Language::English ? L"Download" : L"\u4e0b\u8f7d";
            const auto up = language == Language::English ? L"Upload" : L"\u4e0a\u4f20";
            const auto download = Utils::FormatRate(sample[2].rxPerSec);
            const auto upload = Utils::FormatRate(sample[2].txPerSec);
            const int down_right = right_edge(row, download);
            const int up_right = right_edge(row, upload);
            Check(std::abs(right_edge(header, down) - down_right) <= 2 &&
                std::abs(right_edge(header, up) - up_right) <= 2,
                "Tooltip values do not align with the download/upload headers");
            if (language == Language::Chinese)
            {
                const int space = right_edge(L"\u00a0", L"\u00a0");
                const int rate = right_edge(L"0000.00 WB/s", L"0000.00 WB/s");
                const int up_width = right_edge(upload, upload);
                const int new_up_gap = up_right - down_right - up_width;
                Check(4 * new_up_gap <= 3 * (rate + 2 * space - up_width),
                    "Widening the name column increased the space between the rate columns");
            }
        }
    }
    SelectObject(dc, old_font);
    ReleaseDC(tooltip, dc);
    plugin.m_collector.m_snapshot.clear();
    DestroyWindow(tooltip);
    DestroyWindow(owner);
    plugin.m_detailWindow.reset();
    std::cout << "PASS: host/detail options, durable preferences and stable native tooltip dimensions" << std::endl;
}

void CheckWidget(CProcNetPlugin& plugin, const std::filesystem::path& fixture)
{
    plugin.m_historyStore.Initialize(fixture.wstring());
    plugin.m_historyInitialized = true;
    plugin.m_collectorStarted = true; // Exercise UI behavior without starting live collectors.
    plugin.m_collector.m_snapshot.resize(1);
    plugin.m_collector.m_snapshot.front().name = L"verge-mihomo.exe";
    const std::uint64_t rate = 1033011;
    plugin.m_collector.m_snapshot.front().rxPerSec = rate;
    plugin.m_collector.m_snapshot.front().txPerSec = rate;
    ITMPlugin& entry = plugin;
    const std::wstring tooltip = entry.GetTooltipInfo();
    Check(!tooltip.empty() && entry.GetCommandCount() >= 2, "Widget cannot be enabled from the host menu");
    Check(plugin.GetDisplayOptions().showWidget && plugin.GetDisplayOptions().widgetTopmost &&
        plugin.GetDisplayOptions().widgetTransparency == 0, "Fresh preferences did not enable an opaque pinned widget");
    Check(plugin.SaveWidgetOptions(true, true, nullptr), "Could not show widget with fresh defaults");
    Check(plugin.m_detailWindow != nullptr, "Widget creation did not initialize the window controller");
    auto& view = *plugin.m_detailWindow;
    const auto hwnd = view.m_widget;
    Check(view.IsWidgetVisible() && !*entry.GetTooltipInfo(), "Widget did not replace the plugin ranking in the host tooltip");
    const auto pin = GetDlgItem(hwnd, kWidgetPinId), close = GetDlgItem(hwnd, kWidgetCloseId), open = GetDlgItem(hwnd, kWidgetOpenId);
    const auto transparent = GetDlgItem(hwnd, kWidgetTransparencyId);
    const auto settings = GetDlgItem(hwnd, kWidgetOptionsId);
    RECT bounds{}, button{}, pin_rect{}, settings_rect{};
    GetWindowRect(hwnd, &bounds);
    GetWindowRect(open, &button);
    GetWindowRect(pin, &pin_rect);
    GetWindowRect(settings, &settings_rect);
    const bool valid_title = std::abs(button.left + button.right - bounds.left - bounds.right) <= 1 &&
        close && transparent && settings && settings_rect.left == pin_rect.right && settings_rect.top == pin_rect.top &&
        (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST);
    if (!valid_title)
        std::cerr << "Widget x=" << bounds.left << ".." << bounds.right << ", open x=" << button.left << ".." << button.right <<
            ", pin right/top=" << pin_rect.right << '/' << pin_rect.top << ", settings left/top=" << settings_rect.left << '/' <<
            settings_rect.top << ", controls=" << (!!close && !!transparent && !!settings) <<
            ", topmost=" << !!(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) << '\n';
    Check(valid_title, "Widget did not default to pinned with a centered details button and both title tools");
    const auto dc = GetDC(hwnd);
    const auto old_font = SelectObject(dc, view.m_font);
    SIZE name_width{}, rate_width{};
    const std::wstring name = L"20. verge-mihomo.exe", speed = Utils::FormatRate(rate);
    GetTextExtentPoint32W(dc, name.c_str(), static_cast<int>(name.size()), &name_width);
    GetTextExtentPoint32W(dc, speed.c_str(), static_cast<int>(speed.size()), &rate_width);
    const bool bold_ready = view.m_widgetBoldFont != nullptr;
    SIZE bold_rate{};
    SelectObject(dc, view.m_widgetBoldFont);
    const int old_bold_name = TextWidth(dc, name);
    const int bold_name = TextWidth(dc, L"verge-mihomo.exe");
    GetTextExtentPoint32W(dc, speed.c_str(), static_cast<int>(speed.size()), &bold_rate);
    const int network_width = TextWidth(dc, WidgetNetworkLabel(view.GetSelectedLanguage(), false));
    const int previous_rate = TextWidth(dc, L"1024.00 MB/s") + 8;
    const int previous_upload = previous_rate - (std::min)(8, previous_rate / 8);
    const int previous_name = (std::max)(old_bold_name + 4, 2 * network_width - 8);
    const int name_lane = previous_name - (previous_name - (std::max)(bold_name, static_cast<int>(name_width.cx))) / 4;
    const int previous_width = (std::max)(name_lane + previous_rate + previous_upload + 16,
        2 * (network_width + static_cast<int>(bold_rate.cx) + 12));
    SelectObject(dc, old_font);
    ReleaseDC(hwnd, dc);
    const auto width = bounds.right - bounds.left;
    const int program_width = width - 16 - 2 * view.m_widgetRateWidth;
    Check(speed == L"1008.8 KB/s" && program_width >= name_width.cx && view.m_widgetRateWidth - 2 >= rate_width.cx &&
        width < previous_width && view.m_widgetRateWidth < previous_upload,
        "The compact widget clipped the requested process name or sample speed");
    Check(bold_ready && program_width >= bold_name && view.m_widgetRateWidth - 2 >= bold_rate.cx,
        "The fixed geometry did not make room for the larger font");
    const auto region = CreateRectRgn(0, 0, 0, 0);
    Check(GetWindowRgn(hwnd, region) == COMPLEXREGION && !PtInRegion(region, 0, 0) && PtInRegion(region, width / 2, 0),
        "Widget corners were not rounded");
    DeleteObject(region);
    const auto widget_hit = [&](int y) {
        return SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM((bounds.left + bounds.right) / 2, bounds.top + y));
    };
    Check(widget_hit(12) == HTCAPTION && widget_hit(view.m_widgetRow + 9) == HTCAPTION &&
        widget_hit(view.m_widgetRow + 10) == HTCLIENT && widget_hit(4 * view.m_widgetRow + 12) == HTCLIENT &&
        SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(pin_rect.left + 4, pin_rect.top + 4)) == HTCLIENT,
        "Only the widget's title strip should drag, leaving its controls and body interactive");
    const int columns[] = { 8, 8 + program_width, 8 + program_width + view.m_widgetRateWidth, static_cast<int>(width) - 8 };
    widgetHeaderProbe[0] = { 72, 7, width - 72, 7 + view.m_widgetRow };
    Check(view.PresentWidget() && std::abs(widgetHeaderMid[0] - width / 2) <= 2,
        "The widget title was not centered across the full window");
    widgetHeaderProbe[0] = {};
    widgetButtonProbe = { button.left + 8, button.top + 8 };
    ScreenToClient(hwnd, &widgetButtonProbe);
    for (int i = 0; i < 3; ++i)
        widgetHeaderProbe[i] = { columns[i], 2 * view.m_widgetRow + 10, columns[i + 1], 3 * view.m_widgetRow + 9 };
    Check(view.PresentWidget() && widgetBackground >> 24 == 255 && widgetInk >> 24 == 255,
        "The opaque widget did not send a fully visible background and text to Windows");
    const auto button_red = (widgetButtonFill >> 16) & 255;
    Check(button_red >= 190 && button_red + 18 <= ((widgetBackground >> 16) & 255),
        "The details button fill was not both light and distinct from the panel");
    widgetButtonProbe = { -1, -1 };
    for (int i = 0; i < 3; ++i)
    {
        Check(std::abs(widgetHeaderMid[i] - (columns[i] + columns[i + 1]) / 2) <= 3,
            "A widget heading was not centered in its column");
        widgetHeaderProbe[i] = {};
    }
    for (const int y : { 3 * view.m_widgetRow + 10, 4 * view.m_widgetRow + 10 })
    {
        for (int i = 1; i < 3; ++i)
            widgetHeaderProbe[i] = { columns[i], y, columns[i + 1], y + view.m_widgetRow };
        Check(view.PresentWidget(), "Could not draw the widget data rows");
        for (int i = 1; i < 3; ++i)
        {
            Check(std::abs(widgetHeaderMid[i] - (columns[i] + columns[i + 1]) / 2) <= 3,
                "A widget rate or placeholder did not line up with its heading");
            widgetHeaderProbe[i] = {};
        }
    }
    const auto ink = widgetInk;
    const auto click = [hwnd](HWND control) {
        SetActiveWindow(hwnd);
        RECT client{};
        GetClientRect(control, &client);
        const auto point = MAKELPARAM(client.right / 2, client.bottom / 2);
        SendMessageW(control, WM_LBUTTONDOWN, MK_LBUTTON, point);
        SendMessageW(control, WM_LBUTTONUP, 0, point);
    };
    const auto check_no_border = [&](HWND control) {
        SendMessageW(control, WM_MOUSELEAVE, 0, 0);
        RECT target{};
        GetWindowRect(control, &target);
        widgetButtonProbe = { target.left + 4, target.top + 2 };
        ScreenToClient(hwnd, &widgetButtonProbe);
        Check(view.PresentWidget() && widgetButtonFill == widgetBackground, "A widget toggle kept its outline after clicking");
        widgetButtonProbe = { -1, -1 };
    };
    check_no_border(pin);
    click(pin);
    Check(!(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) && !plugin.GetDisplayOptions().widgetTopmost,
        "The pin button did not turn off always-on-top");
    check_no_border(pin);
    click(open);
    Check(IsWindowVisible(view.m_hwnd), "The widget could not open the details window");
    DestroyWindow(view.m_hwnd);
    const auto unchanged = [&] {
        RECT current{};
        GetWindowRect(hwnd, &current);
        return EqualRect(&current, &bounds) != FALSE;
    };
    Check(plugin.SaveWidgetOptions(true, false, hwnd, 35), "Could not apply a selected transparency level");
    Check(view.PresentWidget() && !IsWindowVisible(open) && unchanged(),
        "Partial transparency resized the widget or left the details button visible");
    Check(widgetBackground >> 24 == 166 && widgetInk == ink, "Partial transparency reduced the opacity of the text");
    click(transparent);
    Check(IsWindowVisible(open) && !view.m_widgetTransparency && plugin.GetDisplayOptions().widgetTransparency == 0,
        "The transparency button did not bring back the opaque layout");
    click(transparent);
    Check(view.m_widgetTransparency == 100 && plugin.GetDisplayOptions().widgetTransparency == 100 && unchanged(),
        "The transparency button did not switch straight to 100% without changing geometry");
    check_no_border(transparent);
    click(transparent);
    Check(!view.m_widgetTransparency && unchanged(), "The transparency button did not switch directly from 100% to 0%");
    Check(plugin.SaveWidgetOptions(true, true, hwnd, 50) && unchanged(), "Applying 50% resized the widget");
    const auto behind = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"BUTTON", L"Widget hit target", WS_POPUP,
        bounds.left, bounds.top, width, bounds.bottom - bounds.top, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(behind && SetWindowPos(behind, hwnd, 0, 0, 0, 0, SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE),
        "Could not place a test window behind the widget");
    const POINT body_at{ bounds.left + width / 2, bounds.top + 3 * view.m_widgetRow + 13 };
    Check(!view.m_widgetBody && WindowFromPoint(body_at) == hwnd, "Exactly 50% incorrectly passed mouse input through");
    const auto network_row = [&](bool visible) {
        widgetHeaderProbe[0] = { 8, view.m_widgetRow + 10, width / 2, 2 * view.m_widgetRow + 10 };
        widgetHeaderProbe[1] = { width / 2, view.m_widgetRow + 10, width - 8, 2 * view.m_widgetRow + 10 };
        const bool drawn = view.PresentWidget();
        const auto download = widgetHeaderMid[0], upload = widgetHeaderMid[1];
        widgetHeaderProbe[0] = widgetHeaderProbe[1] = {};
        Check(drawn && (download >= 0) == visible && (upload >= 0) == visible,
            "The widget did not show both network rates only up to 50% transparency");
    };
    network_row(true);
    bool placeholders = false;
    const int empty_row = 4 * view.m_widgetRow + 10;
    for (widgetProbeY = empty_row; widgetProbeY < empty_row + view.m_widgetRow && !placeholders; ++widgetProbeY)
    {
        Check(view.PresentWidget(), "Could not draw the partial transparency frame");
        placeholders = widgetProbeHasInk;
    }
    Check(placeholders, "Partial transparency unexpectedly removed the placeholder row");
    Check(plugin.SaveWidgetOptions(true, true, hwnd, 51) && unchanged(), "Crossing 50% resized the widget");
    network_row(false);
    const auto body = view.m_widgetBody;
    const POINT title_at{ body_at.x, bounds.top + 12 };
    Check(body && IsWindowVisible(body) && WindowFromPoint(title_at) == hwnd && WindowFromPoint(body_at) == behind,
        "Pinned high transparency did not pass body input through while preserving the title");
    RECT body_bounds{};
    const auto move_widget = [&](LONG left) {
        Check(SetWindowPos(hwnd, nullptr, left, bounds.top, 0, 0, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSIZE) &&
            GetWindowRect(body, &body_bounds) && body_bounds.left == left && body_bounds.top == bounds.top,
            "The click-through body did not follow the draggable title");
    };
    move_widget(bounds.left - 16);
    move_widget(bounds.left);
    Check(plugin.SaveWidgetOptions(true, true, hwnd, 100) && view.PresentWidget() && unchanged(),
        "The fully transparent background could not be displayed");
    Check(WindowFromPoint(body_at) == behind, "Fully transparent ranking text blocked the window behind it");
    Check(widgetBackground >> 24 == 1 && widgetInk == ink, "The composed 100% frame hid text along with its background");
    network_row(false);
    Check(widget_hit(12) == HTCAPTION && widget_hit(4 * view.m_widgetRow + 12) == HTCLIENT,
        "Transparency changed the widget's drag region");
    for (widgetProbeY = empty_row; widgetProbeY < empty_row + view.m_widgetRow; ++widgetProbeY)
        Check(view.PresentWidget() && !widgetProbeHasInk, "The 100% frame drew placeholder dashes in an unused row");
    widgetProbeY = -1;
    LOGFONTW regular{}, bold{};
    Check(GetObjectW(view.m_font, sizeof(regular), &regular) == sizeof(regular) &&
        GetObjectW(view.m_widgetBoldFont, sizeof(bold), &bold) == sizeof(bold) && bold.lfWeight == FW_BOLD &&
        std::abs(bold.lfHeight) > std::abs(regular.lfHeight), "The high transparency font was not larger and bold");
    DWORD opaque[]{ 0x000000, 0xffffff }, clear[]{ 0x000000, 0xffffff };
    CompositeWidgetPixels(opaque, 2, kInk, kCanvas, 255);
    CompositeWidgetPixels(clear, 2, kInk, kCanvas, 1);
    Check(opaque[0] >> 24 == 255 && clear[0] >> 24 == 1 && opaque[1] == clear[1] && clear[1] >> 24 == 255,
        "Changing the card background opacity changed the text opacity");
    RECT clear_bounds{}, close_bounds{};
    GetWindowRect(hwnd, &clear_bounds);
    GetWindowRect(close, &close_bounds);
    const POINT close_at{ (close_bounds.left + close_bounds.right) / 2, (close_bounds.top + close_bounds.bottom) / 2 };
    Check(WindowFromPoint(close_at) == close && SendMessageW(hwnd, WM_NCHITTEST, 0,
        MAKELPARAM((clear_bounds.left + clear_bounds.right) / 2, clear_bounds.top + 5)) == HTCAPTION,
        "The close button or drag surface stopped responding at 100% transparency");
    Check(WindowFromPoint({ (settings_rect.left + settings_rect.right) / 2, (settings_rect.top + settings_rect.bottom) / 2 }) == settings,
        "The settings button was not clickable in click-through mode");
    static bool widget_options_opened{}, widget_preview_ok{}, commit_preview{};
    selectedWidgetSkin = MakeWidgetSkin(fixture / L"preview");
    const auto check_preview = [&](bool accept) {
        widget_options_opened = widget_preview_ok = false;
        commit_preview = accept;
        Check(SetTimer(hwnd, 5, 10, +[](HWND owner, UINT, UINT_PTR timer, DWORD) {
            const auto dialog = GetLastActivePopup(owner);
            const auto slider = GetDlgItem(dialog, kTransparencySliderId);
            if (!slider) return;
            KillTimer(owner, timer);
            widget_options_opened = true;
            auto& options = *reinterpret_cast<OptionsDialogData*>(GetWindowLongPtrW(dialog, DWLP_USER));
            SendMessageW(slider, TBM_SETPOS, TRUE, 50);
            SendMessageW(dialog, WM_HSCROLL, MAKEWPARAM(TB_THUMBTRACK, 50), reinterpret_cast<LPARAM>(slider));
            const bool preview_drag = options.preview && options.preview->m_widgetTransparency == 50 &&
                !options.preview->m_widgetBody && widgetBackground >> 24 == 128;
            const auto default_background = widgetBackground;
            SendMessageW(dialog, WM_COMMAND, kWidgetSkinBrowseId, 0);
            const bool image_visible = options.preview && !options.preview->m_widgetSkin.empty() && widgetBackground != default_background;
            SendMessageW(dialog, WM_COMMAND, kWidgetSkinResetId, 0);
            const bool defaults_visible = options.preview && options.preview->m_widgetSkin.empty() && widgetBackground == default_background;
            SendMessageW(dialog, WM_COMMAND, kWidgetSkinBrowseId, 0);
            SendMessageW(slider, WM_KEYDOWN, VK_RIGHT, 0);
            wchar_t label[8]{};
            GetDlgItemTextW(dialog, kTransparencyValueId, label, ARRAYSIZE(label));
            const auto saved = options.plugin.GetDisplayOptions();
            widget_preview_ok = preview_drag && image_visible && defaults_visible && std::wstring_view(label) == L"51%" &&
                options.preview->m_widgetTransparency == 51 && options.preview->m_widgetBody && widgetBackground >> 24 == 125 &&
                !options.preview->m_widgetSkin.empty() && saved.widgetTransparency == 100 && saved.widgetBackground.empty();
            if (commit_preview) PostMessageW(dialog, WM_COMMAND, IDOK, 0);
            else PostMessageW(dialog, WM_CLOSE, 0, 0);
        }) != 0, "Could not monitor the widget options dialog");
        click(settings);
        KillTimer(hwnd, 5);
        Check(widget_options_opened && !view.m_hwnd && widget_preview_ok,
            "The skin or transparency controls did not update the real widget before saving");
        const int expected = accept ? 51 : 100;
        const auto expected_skin = accept ? selectedWidgetSkin : std::wstring{};
        CHistoryTrafficStore persisted;
        persisted.Initialize(fixture.wstring());
        const auto saved = persisted.GetDisplayOptions();
        Check(view.m_widgetTransparency == expected && view.m_widgetSkinPath == expected_skin &&
            saved.widgetTransparency == expected && saved.widgetBackground == expected_skin,
            "Closing did not restore both previews or OK did not save them");
    };
    check_preview(false);
    check_preview(true);
    selectedWidgetSkin.clear();
    auto default_skin = plugin.GetDisplayOptions();
    default_skin.widgetBackground.clear();
    Check(plugin.m_historyStore.SetDisplayOptions(default_skin), "Cannot reset the widget preview test fixture");
    Check(plugin.SaveWidgetOptions(true, false, hwnd, 100) && !view.m_widgetBody && !IsWindow(body),
        "Unpinning did not turn off click-through");
    SetWindowPos(behind, hwnd, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
    Check(WindowFromPoint(body_at) == hwnd, "An unpinned transparent widget still passed input through");
    DestroyWindow(behind);
    click(transparent);
    auto options = plugin.GetDisplayOptions();
    options.rows = 20;
    Check(plugin.m_historyStore.SetDisplayOptions(options), "Could not save shared ranking count");
    view.SetWidgetVisible(true);
    RECT expanded{};
    GetWindowRect(hwnd, &expanded);
    Check(expanded.bottom - expanded.top > bounds.bottom - bounds.top, "The widget did not use the shared row count");
    Check(view.PresentWidget(), "Could not render the default widget background");
    const auto default_background = widgetBackground;
    const auto skin = MakeWidgetSkin(fixture);
    Check(LoadWidgetBackground(skin, UINT_MAX, 2).empty() && LoadWidgetBackground(skin, 8192, 8192).empty(),
        "Oversized widget dimensions should be rejected before decoding");
    const auto full = LoadWidgetBackground(skin, 4, 2);
    const auto square = LoadWidgetBackground(skin, 2, 2);
    Check(full.size() == 8 && square.size() == 4 && full[0] != full[1] &&
        std::all_of(square.begin(), square.end(), [&](DWORD pixel) { return pixel == full[1]; }),
        "The widget background stretched instead of taking a centered aspect-ratio crop");
    options.widgetBackground = skin;
    Check(plugin.m_historyStore.SetDisplayOptions(options), "Could not persist the widget background path");
    view.SetWidgetVisible(true);
    Check(view.PresentWidget() && widgetBackground != default_background && widgetInk == ink &&
        view.m_widgetSkin.size() == static_cast<size_t>(expanded.right - expanded.left) * (expanded.bottom - expanded.top),
        "A chosen background did not render beneath fully opaque text at widget size");
    Check(plugin.SaveWidgetOptions(true, true, hwnd, 100) && view.PresentWidget() && view.m_widgetBody &&
        widgetBackground >> 24 == 1 && widgetInk == ink, "The skin interfered with full transparency or click-through");
    Check(plugin.SaveWidgetOptions(true, false, hwnd, 0), "Could not switch back from transparent skin mode");
    view.SetWidgetVisible(false);
    std::filesystem::remove(skin);
    view.SetWidgetVisible(true);
    Check(view.PresentWidget() && view.m_widgetSkin.empty() && widgetBackground == default_background,
        "An unavailable background did not fall back to the default style");
    click(close);
    Check(!view.IsWidgetVisible() && !plugin.GetDisplayOptions().showWidget &&
        std::count_if(tooltip.begin(), tooltip.end(), [](wchar_t ch) { return ch == L'\n'; }) == 4 &&
        std::wstring_view(entry.GetTooltipInfo()).find(L"20. ") != std::wstring_view::npos,
        "Hiding the widget did not restore the tooltip using the same row count");
    CHistoryTrafficStore reopened;
    reopened.Initialize(fixture.wstring());
    Check(reopened.GetDisplayOptions() == plugin.GetDisplayOptions(), "Widget visibility or pin state did not persist");
    options = plugin.GetDisplayOptions();
    options.showTooltip = false;
    Check(plugin.m_historyStore.SetDisplayOptions(options), "Could not turn off the tooltip for the visibility test");
    entry.OnPluginCommand(1, nullptr, nullptr);
    click(close);
    Check(!*entry.GetTooltipInfo(), "Closing the widget enabled a previously disabled tooltip");
    plugin.m_detailWindow.reset();
    plugin.m_collector.m_snapshot.clear();
    plugin.m_historyInitialized = false;
    plugin.m_collectorStarted = false;
    std::cout << "PASS: default widget, compact geometry, rounded corners, opacity and controls, shared rows and host tooltip restoration" << std::endl;
}

int RowIcon(HWND list, int row)
{
    LVITEMW item{};
    item.mask = LVIF_IMAGE;
    item.iItem = row;
    Check(ListView_GetItem(list, &item) != FALSE, "Missing test row");
    return item.iImage;
}

void CheckAsyncIcons(CProcNetPlugin& plugin)
{
    CTrafficDetailWindow view(plugin);
    HWND hwnd = CreateHiddenWindow(view);
    view.EnsureListItemCount(2);
    const auto first = L"C:\\first.exe", second = L"C:\\second.exe", late = L"C:\\late.exe", reopened = L"C:\\reopened.exe";
    view.m_rowIconKeys = { second, first };
    const auto before = shellCalls.load();
    for (int i = 0; i < 5000; ++i)
        Check(view.GetIconIndex(L"PID" + std::to_wstring(i), L"") == view.m_defaultIconIndex,
            "Anonymous PID must use the default icon");
    Check(shellCalls == before && view.m_appAppearance.empty(), "PID lookup must not queue shell work");
    view.GetIconIndex(L"first.exe", first);
    view.GetIconIndex(L"first.exe", first);
    view.GetIconIndex(L"second.exe", second);
    Check(uiShellCalls == 0, "Shell icon extraction ran on the UI thread");
    SetEvent(iconGate);
    PumpUntil([&] {
        return view.m_appAppearance.at(first).iconIndex != view.m_defaultIconIndex &&
            view.m_appAppearance.at(second).iconIndex != view.m_defaultIconIndex;
    });
    Check(shellCalls - before == 2, "Duplicate icon requests were not coalesced");
    Check(RowIcon(view.m_list, 0) == view.m_appAppearance.at(second).iconIndex &&
        RowIcon(view.m_list, 1) == view.m_appAppearance.at(first).iconIndex, "Sorted rows received wrong icons");

    ResetEvent(iconGate);
    view.GetIconIndex(L"late.exe", late);
    view.EnsureListItemCount(1);
    view.m_rowIconKeys = { first };
    SetEvent(iconGate);
    PumpUntil([&] { return view.m_appAppearance.at(late).iconIndex != view.m_defaultIconIndex; });
    Check(RowIcon(view.m_list, 0) == view.m_appAppearance.at(first).iconIndex, "Stale result changed a replaced row");

    view.ApplyQuickRange(kYearRangeButtonId);
    const auto selected = view.GetSelectedRange();
    const auto preferred = plugin.GetPreferredRange();
    Check(selected.start.wMonth == 1 && selected.start.wDay == 1 && selected.start.wHour == 0 &&
        selected.start.wMinute == 0 && preferred.start.wMonth == 1 && preferred.start.wDay == 1 &&
        preferred.end.wDay == selected.end.wDay, "Picker notifications overwrote a quick range");

    ResetEvent(iconGate);
    for (int i = 0; i < 100; ++i)
        view.GetIconIndex(L"closing" + std::to_wstring(i) + L".exe", L"C:\\test.exe" + std::to_wstring(i));
    SetEvent(iconGate);
    DestroyWindow(hwnd);
    Check(!view.m_iconWorker.joinable() && view.m_iconResults.empty() && view.m_iconRequests.empty(),
        "Window destruction left icon work running");
    Check(iconsCreated == iconsDestroyed, "Owned HICON handles leaked");
    hwnd = CreateHiddenWindow(view);
    view.GetIconIndex(L"reopened.exe", reopened);
    PumpUntil([&] { return view.m_appAppearance.at(reopened).iconIndex != view.m_defaultIconIndex; });
    DestroyWindow(hwnd);
    Check(iconsCreated == iconsDestroyed, "Reopening leaked icon handles");
    std::cout << "PASS: nonblocking icons, PID skip, deduplication, stale rows, quick ranges, close/reopen, HICON ownership" << std::endl;
}

void CheckAppAppearance(CProcNetPlugin& plugin, const std::filesystem::path& fixture)
{
    std::filesystem::create_directories(fixture);
    const auto root = std::filesystem::absolute(fixture);
    wchar_t windows[MAX_PATH]{};
    Check(GetWindowsDirectoryW(windows, ARRAYSIZE(windows)) > 0, "Cannot locate Windows Explorer");
    const std::wstring exe = (std::filesystem::path(windows) / L"explorer.exe").wstring();
    const auto description = ReadAppDisplayName(exe, {});
    Check(!description.empty() && description != L"explorer.exe", "Cannot read actual executable description");
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Check(SUCCEEDED(com), "Cannot initialize shortcut fixture");
    IShellLinkW* link{};
    IPersistFile* file{};
    Check(SUCCEEDED(CoCreateInstance(__uuidof(ShellLink), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) &&
        SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file))), "Cannot create test shell link");
    Check(SUCCEEDED(link->SetPath(exe.c_str())) && SUCCEEDED(file->Save((root / L"Preferred app name.lnk").c_str(), TRUE)),
        "Cannot save test shortcut");
    ShortcutNames names;
    unsigned remaining = 32;
    ReadShortcutNames(root.wstring(), *link, *file, names, remaining, 1);
    file->Release();
    link->Release();
    CoUninitialize();
    Check(ReadAppDisplayName(exe, names) == L"Preferred app name", "Exact-target shortcut did not take precedence");
    Check(ReadAppDisplayName((root / L"explorer.exe").wstring(), names).empty(), "A missing same-name executable borrowed the shortcut");

    realIcons = true;
    CTrafficDetailWindow view(plugin);
    std::vector<CProcNetPlugin::AppTrafficEntry> apps(1);
    apps[0].exeName = L"explorer.exe";
    apps[0].exePath = exe;
    view.ApplyTooltipNames(apps, 5);
    PumpUntil([&] {
        view.ApplyLoadedIcons();
        const auto& appearance = view.m_appAppearance.at(exe);
        return !appearance.name.empty() && appearance.iconIndex != view.m_defaultIconIndex;
    });
    const auto raw = apps[0].exeName;
    Check(view.DisplayName(apps[0], true) == raw && view.DisplayName(apps[0], false) != raw,
        "Raw-name mode did not select the original executable name");
    view.ApplyTooltipNames(apps, 5);
    Check(apps[0].exeName != raw, "A tooltip before opening details did not resolve the executable name");
    const auto owner = CreateHiddenWindow(view);
    Check(ListView_GetImageList(view.m_list, LVSIL_SMALL) == view.m_smallImageList, "Headless icon cache was not attached when opening details");
    view.EnsureListItemCount(1);
    view.m_rowIconKeys = { exe };
    RECT program_cell{};
    Check(ListView_GetSubItemRect(view.m_list, 0, 1, LVIR_BOUNDS, &program_cell) != FALSE, "Cannot locate program cell");
    NMITEMACTIVATE click{};
    click.hdr = { view.m_list, kListId, NM_RCLICK };
    click.ptAction = { program_cell.left + 4, (program_cell.top + program_cell.bottom) / 2 };
    testProgramMenu = true;
    ResetEvent(locationGate);
    const auto start = GetTickCount64();
    SendMessageW(owner, WM_NOTIFY, kListId, reinterpret_cast<LPARAM>(&click));
    SetEvent(locationGate);
    Check(GetTickCount64() - start < 2000 && view.m_programLocation != nullptr, "Explorer selection blocked the details window");
    PumpUntil([&] { return !view.m_programLocation; });
    Check(_wcsicmp(selectedProgramPath.c_str(), exe.c_str()) == 0, "Program menu did not select the exact executable in Explorer");
    Check(!locationCalledOnUi, "Explorer selection ran on the UI thread");

    const auto capturePrompt = [owner] {
        selectedPathChars = 0;
        locationPrompt.clear();
        Check(SetTimer(owner, 9, 15, [](HWND hwnd, UINT, UINT_PTR id, DWORD) {
            const auto dialog = GetLastActivePopup(hwnd);
            const auto edit = GetDlgItem(dialog, kDetailsTextId);
            if (!edit) return;
            KillTimer(hwnd, id);
            wchar_t text[2048]{};
            GetWindowTextW(edit, text, ARRAYSIZE(text));
            locationPrompt = text;
            DWORD first{}, end{};
            SendMessageW(edit, EM_GETSEL, reinterpret_cast<WPARAM>(&first), reinterpret_cast<LPARAM>(&end));
            if (first == 0 && (GetWindowLongPtrW(edit, GWL_STYLE) & ES_READONLY)) selectedPathChars = end;
            PostMessageW(dialog, WM_COMMAND, acceptParent ? IDYES : IDOK, 0);
        }) != 0, "Cannot drive location warning dialog");
    };
    acceptParent = false;
    capturePrompt();
    ResetEvent(locationGate);
    SendMessageW(owner, WM_NOTIFY, kListId, reinterpret_cast<LPARAM>(&click));
    const auto slow = view.m_programLocation;
    Check(slow != nullptr, "Could not start slow Explorer selection");
    PumpUntil([&] { return !view.m_programLocation; }, 2000);
    Check(GetTickCount64() >= slow->deadline && locationPrompt.find(exe + L"\r\n") == 0 &&
        selectedPathChars == exe.size() && !slow->finishedAt.load(),
        "The window did not warn after one second while Explorer was still blocked");
    SetEvent(locationGate);
    PumpUntil([&] { return slow->finishedAt.load() != 0; });
    Check(openedParentPath.empty(), "Dismissing the timeout unexpectedly opened the parent");
    acceptParent = true;

    const auto program_folder = root / L"program folder";
    std::filesystem::create_directory(program_folder);
    const auto missing = (program_folder / L"uninstalled.exe").wstring();
    view.m_appAppearance.at(exe).path = missing;
    capturePrompt();
    selectedProgramPath.clear();
    SendMessageW(owner, WM_NOTIFY, kListId, reinterpret_cast<LPARAM>(&click));
    PumpUntil([&] { return !view.m_programLocation; }, 2000);
    Check(selectedProgramPath.empty() && locationPrompt.find(missing + L"\r\n") == 0 &&
        selectedPathChars == missing.size() && openedParentPath == root.wstring(),
        "Missing executable did not show a copyable original path and open the parent folder");
    view.m_rowIconKeys[0] = L"unresolved.exe";
    selectedProgramPath.clear();
    SendMessageW(owner, WM_NOTIFY, kListId, reinterpret_cast<LPARAM>(&click));
    Check((programMenuState & MF_GRAYED) != 0 && selectedProgramPath.empty(), "Unknown program path did not disable file location");
    testProgramMenu = false;
    DestroyWindow(owner);
    realIcons = false;
    std::cout << "PASS: actual Windows icon and description, shortcut priority, raw names, tooltip-first cache and program location menu" << std::endl;
}

void CheckSummaries(const std::filesystem::path& fixture)
{
    const auto root = fixture / L"app_traffic_history";
    std::filesystem::create_directories(root);
    std::ofstream(root / L"apps.tsv") << "version\t4\napp\t1\tcheck.exe\n";
    const int daysInMonth[] = { 31, 29, 31 };
    for (int month = 1; month <= 3; ++month)
    {
        const auto directory = root / L"2024" / (L"0" + std::to_wstring(month));
        std::filesystem::create_directories(directory);
        for (int day = 1; day <= daysInMonth[month - 1]; ++day)
        {
            wchar_t name[32]{};
            swprintf_s(name, L"2024-%02d-%02d.tsv", month, day);
            std::ofstream(directory / name) << "12:00\t1\ta\tb\n";
        }
    }
    // A year containing summaries only must still participate in quarter rebuilding.
    for (int month = 10; month <= 12; ++month)
    {
        const auto directory = root / L"2023" / std::to_wstring(month);
        std::filesystem::create_directories(directory);
        std::ofstream output(directory / (L"2023-" + std::to_wstring(month) + L".month.tsv"));
        output << "version\t1\ntype\tmonth\nstart\t2023-" << month << "-01\nend\t2023-" << month
            << (month == 11 ? "-30" : "-31") << "\ncomplete\t1\nsource_count\t1\nsource_generation\t1\n"
            << "app\t1\ta\tb\ntotal\ta\tb\n";
    }
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    CHistoryTrafficStore::DateTimeRange quarter{};
    quarter.start.wYear = quarter.end.wYear = 2024;
    quarter.start.wMonth = 1;
    quarter.start.wDay = 1;
    quarter.end.wMonth = 3;
    quarter.end.wDay = 31;
    quarter.end.wHour = 23;
    quarter.end.wMinute = 59;
    const auto checkTotal = [&](const CHistoryTrafficStore::DateTimeRange& range, unsigned days) {
        const auto apps = store.GetRangeAppTotals(range);
        Check(apps.size() == 1 && apps[0].appName == L"check.exe" && apps[0].rxTotalBytes == 10ULL * days &&
            apps[0].txTotalBytes == 11ULL * days, "Summary query changed traffic totals");
    };
    checkTotal(quarter, 91);
    Check(std::filesystem::exists(root / L"2024" / L"2024-Q1.quarter.tsv"), "Quarter summary was not generated");
    auto older = quarter;
    older.start.wYear = older.end.wYear = 2023;
    older.start.wMonth = 10;
    older.end.wMonth = 12;
    checkTotal(older, 3);
    Check(std::filesystem::exists(root / L"2023" / L"2023-Q4.quarter.tsv"), "Summary-only year was skipped");

    auto day = quarter;
    day.end.wMonth = 1;
    day.end.wDay = 1;
    std::ofstream(root / L"2024" / L"2024-Q1.quarter.tsv", std::ios::trunc) << "corrupted\n";
    checkTotal(day, 1);
    checkTotal(quarter, 91);
    std::ofstream(root / L"2024" / L"01" / L"2024-01-01.day.tsv", std::ios::trunc) << "corrupted\n";
    checkTotal(day, 1);
    std::cout << "PASS: leap-quarter totals, summary-only years, corrupt-quarter fallback, corrupt-day fallback" << std::endl;
}

void CaptureWindow(HWND hwnd, const std::filesystem::path& path)
{
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN | RDW_FRAME);
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
    {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    RECT bounds{};
    GetWindowRect(hwnd, &bounds);
    const int width = bounds.right - bounds.left;
    const int height = bounds.bottom - bounds.top;
    HDC screen = GetDC(nullptr);
    HDC memory = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height);
    HGDIOBJ old = SelectObject(memory, bitmap);
    Check(PrintWindow(hwnd, memory, 0) != FALSE, "Could not render test window");
    SelectObject(memory, old);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    std::vector<unsigned char> pixels(static_cast<size_t>(width) * height * 4);
    Check(GetDIBits(memory, bitmap, 0, height, pixels.data(), &info, DIB_RGB_COLORS) != 0, "Could not capture test pixels");
    std::unordered_set<unsigned> colors;
    for (size_t i = 0; i < pixels.size(); i += 4)
        colors.insert(static_cast<unsigned>(pixels[i]) | static_cast<unsigned>(pixels[i + 1]) << 8 | static_cast<unsigned>(pixels[i + 2]) << 16);
    Check(colors.size() >= 8, "Window capture is blank");
    BITMAPFILEHEADER header{};
    header.bfType = 0x4d42;
    header.bfOffBits = sizeof(header) + sizeof(info.bmiHeader);
    header.bfSize = header.bfOffBits + static_cast<DWORD>(pixels.size());
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char*>(&header), sizeof(header));
    output.write(reinterpret_cast<const char*>(&info.bmiHeader), sizeof(info.bmiHeader));
    output.write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
    DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
}

void CheckSummaryBorder(CTrafficDetailWindow& view)
{
    RECT area{};
    GetClientRect(view.m_summary, &area);
    const auto dc = GetDC(view.m_summary);
    const auto memory = CreateCompatibleDC(dc);
    const auto bitmap = CreateCompatibleBitmap(dc, area.right, area.bottom);
    Check(memory && bitmap, "Cannot create summary border test surface");
    const auto old_bitmap = SelectObject(memory, bitmap);
    DRAWITEMSTRUCT item{};
    item.hDC = memory;
    item.rcItem = area;
    view.HandleMessage(view.m_hwnd, WM_DRAWITEM, kSummaryId, reinterpret_cast<LPARAM>(&item));
    bool valid = true;
    const auto border = view.m_highContrast ? GetSysColor(COLOR_WINDOWTEXT) : kLine;
    const auto background = view.m_highContrast ? GetSysColor(COLOR_WINDOW) : kCanvas;
    for (int x = 0; x < area.right; ++x)
    {
        valid &= GetPixel(memory, x, 0) == border && GetPixel(memory, x, area.bottom - 1) == background;
    }
    for (int y = 1; y < area.bottom - 1; ++y)
    {
        valid &= GetPixel(memory, 0, y) == background && GetPixel(memory, area.right - 1, y) == background;
    }
    SelectObject(memory, old_bitmap);
    DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(view.m_summary, dc);
    Check(valid, "Summary should have one separating rule and no outer frame");
}

void CheckCompactSummary(CTrafficDetailWindow& view)
{
    HDC dc = GetDC(view.m_summary);
    const auto old_font = SelectObject(dc, view.m_font);
    const auto language = view.GetSelectedLanguage();
    RECT area{};
    GetClientRect(view.m_summary, &area);
    const auto layout = SummaryLayout(area, dc, view.m_lineHeight, language);
    Check((GetWindowLongW(view.m_summary, GWL_EXSTYLE) & (WS_EX_CLIENTEDGE | WS_EX_STATICEDGE | WS_EX_DLGMODALFRAME)) == 0 &&
        (GetWindowLongW(view.m_summary, GWL_STYLE) & WS_BORDER) == 0,
        "The summary still has a native inset or thick border");
    Check(area.bottom < (std::max)(216, view.m_lineHeight * 10 + 56),
        "The summary did not return vertical space to the list");
    RECT list{}, summary{};
    GetWindowRect(view.m_list, &list); GetWindowRect(view.m_summary, &summary);
    Check(list.bottom + kSummaryGap == summary.top, "The list/summary separation changed unexpectedly");
    const int values_left = layout.left + layout.labelWidth, values_width = layout.right - values_left;
    RECT value_cell{ values_left + 2, layout.top + layout.rowHeight * 2,
        values_left + values_width / 4 - 2, layout.top + layout.rowHeight * 2 + layout.dataHeight };
    RECT short_value = value_cell;
    DrawTextW(dc, L"1024.00 MB", -1, &short_value, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
    if (short_value.right <= value_cell.right)
        Check(layout.dataHeight <= view.m_lineHeight * 2 + 4, "Single-line values reserve excessive blank space");
    for (const auto value : { 1048575ULL, 1073741823ULL, 1099511627775ULL, 1ULL << 50, UINT64_MAX })
    {
        const auto text = Utils::FormatBytes(value);
        auto measured = value_cell;
        DrawTextW(dc, text.c_str(), -1, &measured, DT_CALCRECT | DT_WORDBREAK | DT_CENTER | DT_NOPREFIX);
        Check(measured.right <= value_cell.right && measured.bottom <= value_cell.bottom,
            "A formatted byte value does not fit a table cell");
    }
    const auto total = [](const CHistoryTrafficStore::TrafficAmount& amount) { return Utils::FormatBytes(amount.rxBytes + amount.txBytes); };
    const std::wstring texts[] = {
        GetLocalizedText(language, { L"Process range total: ", L"\u8fdb\u7a0b\u533a\u95f4\u603b\u91cf: " }) + total(view.m_totals.processRange),
        GetLocalizedText(language, { L"All-time total: ", L"\u7d2f\u8ba1\u603b\u91cf: " }) + total(view.m_totals.processAll),
        GetLocalizedText(language, { L"Network range total: ", L"\u7f51\u5361\u533a\u95f4\u603b\u91cf: " }) + total(view.m_totals.networkRange),
        GetLocalizedText(language, { L"All-time total: ", L"\u7d2f\u8ba1\u603b\u91cf: " }) + total(view.m_totals.networkAll)
    };
    for (int i = 0; i < 4; ++i)
    {
        const int half = (layout.right - layout.left) / 2;
        const int top = layout.top + layout.rowHeight * 2 + layout.dataHeight * (2 + i / 2) + kTotalsGap;
        const RECT cell{ layout.left + (i % 2) * half, top, layout.left + (i % 2 + 1) * half - 4,
            top + layout.dataHeight };
        auto measured = cell;
        DrawTextW(dc, texts[i].c_str(), -1, &measured, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        Check(measured.bottom <= cell.bottom && cell.bottom <= area.bottom,
            "A compact total wraps beyond its available height");
    }
    SelectObject(dc, old_font);
    ReleaseDC(view.m_summary, dc);
    CheckSummaryBorder(view);
}

std::wstring SummaryContents(HWND hwnd)
{
    GETTEXTLENGTHEX length{ GTL_PRECISE | GTL_NUMCHARS, 1200 };
    std::wstring text(static_cast<size_t>(SendMessageW(hwnd, EM_GETTEXTLENGTHEX,
        reinterpret_cast<WPARAM>(&length), 0)) + 1, L'\0');
    GETTEXTEX read{};
    read.cb = static_cast<DWORD>(text.size() * sizeof(wchar_t)); read.flags = GT_RAWTEXT; read.codepage = 1200;
    text.resize(static_cast<size_t>(SendMessageW(hwnd, EM_GETTEXTEX, reinterpret_cast<WPARAM>(&read),
        reinterpret_cast<LPARAM>(text.data()))));
    return text;
}

void CheckSelectableSummary(CTrafficDetailWindow& view)
{
    const auto hwnd = view.m_summaryContent;
    Check(hwnd && (GetWindowLongW(hwnd, GWL_STYLE) & ES_READONLY), "Summary text is not a native read-only control");
    const auto text = SummaryContents(hwnd);
    const auto language = view.GetSelectedLanguage();
    const auto network = text.find(GetLocalizedText(language, { L"Network", L"网卡" }));
    const auto process = text.find(GetLocalizedText(language, { L"Process", L"进程" }));
    const auto process_total = text.find(GetLocalizedText(language, { L"Process range total:", L"进程区间总量:" }));
    const auto network_total = text.find(GetLocalizedText(language, { L"Network range total:", L"网卡区间总量:" }));
    Check(network < process && process < process_total && process_total < network_total && network_total < text.size(),
        "Selectable summary lost text or reordered the footer incorrectly");
    const auto position = [&](size_t at) {
        POINT point{};
        SendMessageW(hwnd, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&point), static_cast<LPARAM>(at));
        return point;
    };
    const auto network_point = position(network), process_point = position(process);
    const auto process_total_point = position(process_total), network_total_point = position(network_total);
    Check(std::abs((network_total_point.y - process_total_point.y) - (process_point.y - network_point.y)) <= 1,
        "Native footer line spacing differs from the network/process rows");
    RECT area{};
    GetClientRect(hwnd, &area);
    if (network_total_point.y < 0 || network_total_point.y + view.m_lineHeight > area.bottom)
    {
        CaptureWindow(view.m_hwnd, L"build/summary-copy-debug.bmp");
        std::wcerr << L"summary height=" << area.bottom << L" footer=" << network_total_point.y
            << L" line=" << view.m_lineHeight << L" network=" << network_point.y << L" process=" << process_point.y
            << L" processTotal=" << process_total_point.y << L" text=" << text << std::endl;
    }
    Check(network_total_point.y >= 0 && network_total_point.y + view.m_lineHeight <= area.bottom,
        "Native summary footer is clipped below the panel");
    const auto end = process_total + 8;
    SendMessageW(hwnd, EM_SETSEL, process_total, static_cast<LPARAM>(end));
    wchar_t selected[32]{};
    Check(SendMessageW(hwnd, EM_GETSELTEXT, 0, reinterpret_cast<LPARAM>(selected)) == 8 &&
        std::wstring(selected) == text.substr(process_total, 8), "Selected summary text cannot be read/copied exactly");
    const auto totals = view.m_totals;
    view.m_totals.networkRange.rxBytes += 1024;
    view.UpdateSummaryContent();
    Check(SummaryContents(hwnd) == text, "A live update replaced text during selection");
    SendMessageW(hwnd, WM_CHAR, L'x', 0);
    Check(SummaryContents(hwnd) == text, "The read-only summary accepted edits");
    SendMessageW(hwnd, WM_KILLFOCUS, 0, 0);
    view.UpdateSummaryContent();
    Check(SummaryContents(hwnd) != text, "Summary did not resume updating after selection lost focus");
    view.m_totals = totals;
    view.UpdateSummaryContent();
}

HWND detailsParent{};
HWND detailsOptions{};
std::exception_ptr detailsError;
bool detailsInspected{};
bool detailsDiagnostic{};
ULONGLONG detailsDeadline{};
std::wstring detailsExpected;

void CALLBACK InspectDetails(HWND, UINT, UINT_PTR timer, DWORD)
{
    if (detailsOptions && (detailsInspected || detailsError))
    {
        if (IsWindowEnabled(detailsOptions))
        {
            KillTimer(nullptr, timer);
            PostMessageW(detailsOptions, WM_COMMAND, IDCANCEL, 0);
        }
        return;
    }
    const bool finding_options = detailsDiagnostic && !detailsOptions;
    struct { int child; HWND window; } found{ finding_options ? kDiagnosticsId : kDetailsTextId, nullptr };
    EnumThreadWindows(GetCurrentThreadId(), [](HWND wnd, LPARAM ref) -> BOOL {
        auto& state = *reinterpret_cast<decltype(found)*>(ref);
        if (!IsWindowVisible(wnd) || !GetDlgItem(wnd, state.child)) return TRUE;
        state.window = wnd;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&found));
    const auto dialog = found.window;
    if (!dialog)
    {
        if (GetTickCount64() < detailsDeadline) return;
        detailsError = std::make_exception_ptr(std::runtime_error("Could not locate the modal diagnostics/details window"));
        KillTimer(nullptr, timer);
        EnumThreadWindows(GetCurrentThreadId(), [](HWND wnd, LPARAM) -> BOOL {
            wchar_t name[16]{};
            GetClassNameW(wnd, name, ARRAYSIZE(name));
            if (wcscmp(name, L"#32770") == 0) PostMessageW(wnd, WM_CLOSE, 0, 0);
            return TRUE;
        }, 0);
        return;
    }
    if (finding_options)
    {
        detailsOptions = dialog;
        PostMessageW(dialog, WM_COMMAND, kDiagnosticsId, 0);
        return;
    }
    const auto edit = GetDlgItem(dialog, kDetailsTextId);
    KillTimer(nullptr, timer);
    try
    {
        Check(edit && (GetWindowLongW(edit, GWL_STYLE) & ES_READONLY) &&
            (GetWindowLongW(edit, GWL_STYLE) & WS_VSCROLL), "Details is not a scrollable read-only view");
        std::wstring text(GetWindowTextLengthW(edit) + 1, L'\0');
        GetWindowTextW(edit, text.data(), static_cast<int>(text.size()));
        text.resize(wcslen(text.c_str()));
        Check(text == detailsExpected, "Details did not preserve every original summary field");
        SetWindowPos(dialog, nullptr, 0, 0, 500, 320, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        RECT edit_rect{}, button_rect{}, area{};
        GetWindowRect(edit, &edit_rect); GetWindowRect(GetDlgItem(dialog, IDOK), &button_rect);
        GetClientRect(dialog, &area);
        MapWindowPoints(nullptr, dialog, reinterpret_cast<POINT*>(&edit_rect), 2);
        MapWindowPoints(nullptr, dialog, reinterpret_cast<POINT*>(&button_rect), 2);
        Check(edit_rect.bottom < button_rect.top && button_rect.right <= area.right && button_rect.bottom <= area.bottom,
            "Details controls overlap after resize");
        CaptureWindow(dialog, std::filesystem::path(L"build") / (detailsDiagnostic ?
            (detailsExpected.find(L"Ledger:") == std::wstring::npos ? L"traffic-diagnostics-zh.bmp" : L"traffic-diagnostics-en.bmp") :
            (detailsExpected.find(L"Start:") == std::wstring::npos ? L"traffic-details-zh.bmp" : L"traffic-details-en.bmp")));
        detailsInspected = true;
    }
    catch (...) { detailsError = std::current_exception(); }
    PostMessageW(dialog, WM_COMMAND, IDOK, 0);
    if (detailsOptions) SetTimer(nullptr, 0, 10, InspectDetails);
}

void CheckDetails(CTrafficDetailWindow& view, bool diagnostics = false)
{
    detailsParent = view.m_hwnd;
    detailsOptions = nullptr;
    detailsDiagnostic = diagnostics;
    detailsExpected = diagnostics ? view.m_plugin.BuildDiagnosticsText(view.GetSelectedLanguage()) : view.BuildDetailsText();
    detailsDeadline = GetTickCount64() + 5000;
    detailsError = nullptr;
    detailsInspected = false;
    const auto timer = SetTimer(nullptr, 0, 10, InspectDetails);
    Check(timer != 0, "Cannot inspect modal details dialog");
    Check(!GetDlgItem(view.m_hwnd, kDiagnosticsId), "Diagnostics was still visible on the main toolbar");
    view.HandleCommand(diagnostics ? kOptionsButtonId : kDetailsId, BN_CLICKED);
    KillTimer(nullptr, timer);
    if (detailsError) std::rethrow_exception(detailsError);
    Check(detailsInspected && IsWindowEnabled(view.m_hwnd), "Details did not close and restore the parent window");
}

void CheckNetworkView(CProcNetPlugin& plugin, const std::filesystem::path& fixture)
{
    plugin.m_networkStore.Initialize(fixture.wstring());
    std::vector<CHistoryTrafficStore::AppTotalEntry> applications;
    for (int i = 0; i < 40; ++i)
        applications.push_back({ L"test-" + std::to_wstring(i) + L".exe", L"C:\\Windows\\System32\\notepad.exe",
            static_cast<std::uint64_t>(i + 1) * 8192, static_cast<std::uint64_t>(i + 1) * 1024 });
    plugin.m_historyStore.Update(applications);
    // A historical baseline exercises TB display without inflating today's rows.
    plugin.m_historyStore.GetAllTimeTotal();
    plugin.m_historyStore.m_cachedAllTimeTotal = { 3ULL << 40, 2ULL << 40 };
    plugin.m_historyStore.m_allTimeCacheValid = true;
    const auto now = CNetworkTrafficCollector::UtcNowMs();
    Check(plugin.m_networkStore.Add({ now - 86401000, now - 86400000, 3ULL << 30, 2ULL << 30, L"A", false }),
        "Cannot seed an older network cumulative baseline");
    CNetworkTrafficCollector::Adapter adapter{ L"A", L"Ethernet (test adapter)", 1, 100000, 200000, true, true };
    plugin.m_networkCollector.Observe({ adapter }, 1000, now - 1000);
    adapter.rxBytes += 8192; adapter.txBytes += 1024;
    const auto interval = plugin.m_networkCollector.Observe({ adapter }, 2000, now);
    Check(interval && plugin.m_networkStore.Add(*interval), "Cannot seed independent network samples");
    const auto live_text = plugin.BuildLiveNetworkText(CHistoryTrafficStore::DisplayLanguage::English);
    Check(live_text.find(L"Network status:") == std::wstring::npos && live_text.find(L"Download:") != std::wstring::npos,
        "An active adapter still displayed the redundant status line");
    CTrafficDetailWindow view(plugin);
    HWND hwnd = CreateHiddenWindow(view);
    view.ToggleView();
    const auto total_button = view.m_toggleViewButton;
    SendMessageW(hwnd, WM_CHANGEUISTATE, MAKEWPARAM(UIS_CLEAR, UISF_HIDEFOCUS), 0);
    SendMessageW(total_button, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(18, 12));
    SendMessageW(total_button, WM_LBUTTONUP, 0, MAKELPARAM(18, 12));
    RECT toolbar_area{};
    GetClientRect(total_button, &toolbar_area);
    const auto window_dc = GetDC(hwnd);
    const auto toolbar_dc = CreateCompatibleDC(window_dc);
    const auto toolbar_bitmap = CreateCompatibleBitmap(window_dc, toolbar_area.right, toolbar_area.bottom);
    ReleaseDC(hwnd, window_dc);
    const auto toolbar_previous = SelectObject(toolbar_dc, toolbar_bitmap);
    const auto draws_outline = [&](UINT state) {
        DRAWITEMSTRUCT item{ ODT_BUTTON, kToggleViewButtonId, 0, ODA_DRAWENTIRE, state, total_button, toolbar_dc, toolbar_area };
        SendMessageW(hwnd, WM_DRAWITEM, kToggleViewButtonId, reinterpret_cast<LPARAM>(&item));
        const auto surface = GetPixel(toolbar_dc, 18, 6);
        for (int x = 18; x < 30; ++x)
            if (GetPixel(toolbar_dc, x, 5) != surface) return true;
        return false;
    };
    const bool mouse_hides_focus = !draws_outline(ODS_FOCUS);
    SendMessageW(hwnd, WM_CHANGEUISTATE, MAKEWPARAM(UIS_CLEAR, UISF_HIDEFOCUS), 0);
    const bool keyboard_shows_focus = draws_outline(ODS_FOCUS) && !draws_outline(ODS_FOCUS | ODS_NOFOCUSRECT);
    SelectObject(toolbar_dc, toolbar_previous);
    DeleteObject(toolbar_bitmap);
    DeleteDC(toolbar_dc);
    Check(mouse_hides_focus && keyboard_shows_focus, "Command focus was not hidden for clicks and retained for keyboard navigation");
    SYSTEMTIME local{};
    GetLocalTime(&local);
    const auto initial_range = view.GetSelectedRange();
    Check(!view.IsRefreshPaused() && view.m_followQuickRangeId == kDayRangeButtonId &&
        initial_range.start.wYear == local.wYear && initial_range.start.wMonth == local.wMonth &&
        initial_range.start.wDay == local.wDay && initial_range.start.wHour == 0 && initial_range.start.wMinute == 0 &&
        initial_range.end.wHour == local.wHour && initial_range.end.wMinute == local.wMinute && !GetDlgItem(hwnd, 1020),
        "First history view did not continuously refresh from today's midnight without a follow checkbox");
    const auto click = [&](int id, HWND control) {
        SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), reinterpret_cast<LPARAM>(control));
    };
    click(kPauseRefreshButtonId, view.m_pauseRefreshButton);
    Check(view.IsRefreshPaused(), "The toolbar did not pause history");
    click(kDayRangeButtonId, view.m_dayRangeButton);
    Check(view.IsRefreshPaused(), "Choosing a quick range implicitly resumed a paused view");
    click(kPauseRefreshButtonId, view.m_pauseRefreshButton);
    Check(!view.IsRefreshPaused(), "The toolbar did not resume history");
    const auto shown = [](HWND control) { return (GetWindowLongPtrW(control, GWL_STYLE) & WS_VISIBLE) != 0; };
    const auto footer = [&] {
        SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(kSummaryToggleId, BN_CLICKED), reinterpret_cast<LPARAM>(view.m_summaryToggle));
    };
    RECT collapsed_list{}, collapsed_button{}, expanded_list{}, collapsed_details{}, collapsed_export{};
    GetWindowRect(view.m_list, &collapsed_list);
    GetWindowRect(view.m_summaryToggle, &collapsed_button);
    GetWindowRect(view.m_detailsButton, &collapsed_details);
    GetWindowRect(view.m_exportButton, &collapsed_export);
    Check(shown(view.m_summaryToggle) && !shown(view.m_summary) && shown(view.m_detailsButton) &&
        shown(view.m_exportButton) && collapsed_list.left == collapsed_button.left && collapsed_list.bottom < collapsed_button.top &&
        collapsed_button.top == collapsed_details.top && collapsed_details.top == collapsed_export.top &&
        collapsed_details.right < collapsed_export.left && collapsed_export.right == collapsed_list.right,
        "The collapsed footer did not show its controls along the bottom edge");
    CaptureWindow(hwnd, L"build/network-history-collapsed.bmp");
    footer();
    GetWindowRect(view.m_list, &expanded_list);
    RECT expanded_details{}, expanded_export{};
    GetWindowRect(view.m_detailsButton, &expanded_details);
    GetWindowRect(view.m_exportButton, &expanded_export);
    Check(shown(view.m_summary) && shown(view.m_detailsButton) && shown(view.m_exportButton) &&
        expanded_list.bottom < collapsed_list.bottom && EqualRect(&collapsed_details, &expanded_details) &&
        EqualRect(&collapsed_export, &expanded_export), "Expanding the footer moved or hid a bottom button");
    footer();
    Check(!shown(view.m_summary) && shown(view.m_detailsButton) && shown(view.m_exportButton),
        "Collapsing again did not hide just the summary table");
    footer();
    for (const auto language : { CHistoryTrafficStore::DisplayLanguage::Chinese, CHistoryTrafficStore::DisplayLanguage::English })
    {
        plugin.SetPreferredLanguage(language);
        view.RefreshView();
        const auto summary = plugin.BuildTotalsText(view.GetSelectedRange(), language);
        Check(summary.find(language == CHistoryTrafficStore::DisplayLanguage::English ? L"Network range" : L"\u7f51\u5361\u533a\u95f4") != std::wstring::npos &&
            summary.find(language == CHistoryTrafficStore::DisplayLanguage::English ? L"Process range" : L"\u8fdb\u7a0b\u533a\u95f4") != std::wstring::npos,
            "Network and process totals are not distinguished");
        for (const auto size : { std::pair{ 900, 680 }, std::pair{ 900, 740 }, std::pair{ 1200, 740 } })
        {
            SetWindowPos(hwnd, nullptr, 0, 0, size.first, size.second, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            RECT client{};
            GetClientRect(hwnd, &client);
            RECT list{};
            GetWindowRect(view.m_list, &list);
            MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&list), 2);
            for (const auto& row : { std::vector<HWND>{ view.m_startLabel, view.m_startDatePicker, view.m_startTimePicker,
                    view.m_dayRangeButton, view.m_weekRangeButton, view.m_monthRangeButton, view.m_yearRangeButton },
                std::vector<HWND>{ view.m_endLabel, view.m_endDatePicker, view.m_endTimePicker } })
            {
                int previous = 0;
                for (const auto control : row)
                {
                    RECT bounds{};
                    GetWindowRect(control, &bounds);
                    MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&bounds), 2);
                    Check(bounds.left >= previous && bounds.right <= client.right &&
                        bounds.top >= 0 && bounds.bottom < list.top,
                        "The date/quick-range controls overlap or extend outside the toolbar");
                    previous = bounds.right;
                }
            }
            const auto details = view.BuildDetailsText();
            Check(details.find(summary) != std::wstring::npos &&
                details.find(language == CHistoryTrafficStore::DisplayLanguage::English ? L"Start:" : L"\u5f00\u59cb\u65f6\u95f4:") != std::wstring::npos,
                "Details lost the original summary or selected time range");
            Check(view.m_totals.networkRange.rxBytes == 8192 && view.m_totals.networkRange.txBytes == 1024 &&
                view.m_totals.processRange.rxBytes == plugin.m_historyStore.GetRangeTotal(view.GetSelectedRange()).rxBytes,
                "Compact cells differ from the original source totals");
            RECT details_button{}, export_button{}, day{}, start{}, end{}, summary_area{}, collapse{}, label{}, date{};
            GetWindowRect(view.m_detailsButton, &details_button);
            GetWindowRect(view.m_exportButton, &export_button);
            GetWindowRect(view.m_dayRangeButton, &day);
            GetWindowRect(view.m_startTimePicker, &start);
            GetWindowRect(view.m_endTimePicker, &end);
            GetWindowRect(view.m_summary, &summary_area);
            GetWindowRect(view.m_summaryToggle, &collapse);
            GetWindowRect(view.m_startLabel, &label);
            GetWindowRect(view.m_startDatePicker, &date);
            const auto dc = GetDC(hwnd);
            const auto font = SelectObject(dc, view.m_font);
            const auto sample = GetLocalizedText(language, { L"Start: ", L"\u5f00\u59cb\u65f6\u95f4:\u3000" });
            SIZE label_width{};
            GetTextExtentPoint32W(dc, sample, static_cast<int>(wcslen(sample)), &label_width);
            SelectObject(dc, font);
            ReleaseDC(hwnd, dc);
            Check(date.left - label.left == label_width.cx, "The start/end controls did not use a one-character label gap");
            MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&summary_area), 2);
            Check(day.left > start.right && start.left == end.left && day.top == start.top && start.bottom < end.top,
                "Quick ranges did not line up with the start and end rows");
            Check(summary_area.left == kMargin, "The process/network summary was not left aligned");
            POINT collapse_left{ collapse.left, collapse.top };
            ScreenToClient(hwnd, &collapse_left);
            Check(details_button.top == export_button.top && export_button.left - details_button.right == 8 &&
                details_button.top > end.bottom && collapse.top == details_button.top && collapse_left.x == kMargin + 8 &&
                ChildWindowFromPointEx(hwnd, { collapse_left.x + 10, collapse_left.y + 10 }, CWP_SKIPINVISIBLE) == view.m_summaryToggle,
                "The collapse button was not clickable at the lower left of the summary");
            CheckCompactSummary(view);
            CheckSelectableSummary(view);
        }
        SendMessageW(hwnd, WM_ENTERSIZEMOVE, 0, 0);
        Check(view.m_sizing, "Drag/resize did not suspend the view timer");
        SetWindowPos(hwnd, nullptr, 24, 12, 1110, 720, SWP_NOZORDER | SWP_NOACTIVATE);
        SetWindowPos(hwnd, nullptr, 16, 12, 940, 705, SWP_NOZORDER | SWP_NOACTIVATE);
        SetWindowPos(hwnd, nullptr, 0, 0, 900, 740, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        SendMessageW(hwnd, WM_EXITSIZEMOVE, 0, 0);
        Check(!view.m_sizing && (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_DLGMODALFRAME),
            "Drag/resize did not restore refreshing or the icon-free title frame");
        const auto top = ListView_GetTopIndex(view.m_list);
        SendMessageW(view.m_list, WM_VSCROLL, SB_PAGEDOWN, 0);
        Check(ListView_GetTopIndex(view.m_list) > top, "Styled scrollbar did not scroll the native list");
        SendMessageW(view.m_list, WM_VSCROLL, SB_TOP, 0);
        CaptureWindow(hwnd, std::filesystem::path(L"build") /
            (language == CHistoryTrafficStore::DisplayLanguage::English ? L"network-history-en.bmp" : L"network-history-zh.bmp"));
        if (language == CHistoryTrafficStore::DisplayLanguage::Chinese)
        {
            const int width = ListView_GetColumnWidth(view.m_list, 1);
            ListView_SetColumnWidth(view.m_list, 1, width + 240);
            SCROLLBARINFO horizontal{ sizeof(horizontal) }, vertical{ sizeof(vertical) };
            Check(GetScrollBarInfo(view.m_list, OBJID_HSCROLL, &horizontal) && GetScrollBarInfo(view.m_list, OBJID_VSCROLL, &vertical),
                "The native scrollbars were not available for painting");
            CaptureWindow(hwnd, std::filesystem::path(L"build") / L"scroll-chrome.bmp");
            for (const auto hit : { HTVSCROLL, HTHSCROLL })
            {
                const auto& bar = (hit == HTVSCROLL ? vertical : horizontal).rcScrollBar;
                Check(SendMessageW(view.m_list, WM_SETCURSOR, reinterpret_cast<WPARAM>(view.m_list),
                    MAKELPARAM(hit, WM_NCMOUSEMOVE)) == TRUE, "Hover was passed to native scrollbar drawing");
                SendMessageW(view.m_list, WM_NCMOUSEMOVE, hit, MAKELPARAM((bar.left + bar.right) / 2, (bar.top + bar.bottom) / 2));
                CaptureWindow(hwnd, std::filesystem::path(L"build") /
                    (hit == HTVSCROLL ? L"scroll-chrome-vertical-hover.bmp" : L"scroll-chrome-horizontal-hover.bmp"));
                SendMessageW(view.m_list, WM_NCMOUSELEAVE, 0, 0);
            }
            for (const bool along_x : { false, true })
            {
                const int kind = along_x ? SB_HORZ : SB_VERT;
                const auto& thumb = along_x ? horizontal : vertical;
                const auto& track = thumb.rcScrollBar;
                const int center = (thumb.xyThumbTop + thumb.xyThumbBottom) / 2;
                POINT press{ along_x ? track.left + center : (track.left + track.right) / 2,
                    along_x ? (track.top + track.bottom) / 2 : track.top + center };
                SCROLLINFO position{ sizeof(position), SIF_POS };
                GetScrollInfo(view.m_list, kind, &position);
                const int initial = position.nPos;
                SendMessageW(view.m_list, WM_NCLBUTTONDOWN, along_x ? HTHSCROLL : HTVSCROLL, MAKELPARAM(press.x, press.y));
                Check(GetCapture() == view.m_list && scrollDrag.window == view.m_list, "Native drag still owns the scrollbar thumb");
                POINT target{ along_x ? track.right : press.x, along_x ? press.y : track.bottom };
                ScreenToClient(view.m_list, &target);
                SendMessageW(view.m_list, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(target.x, target.y));
                GetScrollInfo(view.m_list, kind, &position);
                Check(position.nPos > initial, "The styled thumb did not move while dragging");
                RECT list_bounds{};
                GetWindowRect(view.m_list, &list_bounds);
                const auto scroll_dc = GetWindowDC(view.m_list);
                const auto color = GetPixel(scroll_dc, track.left - list_bounds.left + 2, track.top - list_bounds.top + 2);
                ReleaseDC(view.m_list, scroll_dc);
                Check(color == kCanvas || color == CLR_INVALID, "The scrollbar reverted to an unstyled background during drag");
                SendMessageW(view.m_list, WM_LBUTTONUP, 0, MAKELPARAM(target.x, target.y));
                Check(GetCapture() != view.m_list && !scrollDrag.window, "Scrollbar failed to release after dragging");
                SendMessageW(view.m_list, along_x ? WM_HSCROLL : WM_VSCROLL, along_x ? SB_LEFT : SB_TOP, 0);
            }
            ListView_SetColumnWidth(view.m_list, 1, width);
        }
        CheckDetails(view);
        CheckDetails(view, true);

        const auto original_font = view.m_font;
        const auto original_height = view.m_lineHeight;
        view.m_font = CreateFontW(-20, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        Check(view.m_font != nullptr, "Cannot create larger text test font");
        HDC dc = GetDC(hwnd);
        const auto previous = SelectObject(dc, view.m_font);
        TEXTMETRICW metrics{};
        GetTextMetricsW(dc, &metrics);
        view.m_lineHeight = metrics.tmHeight;
        SelectObject(dc, previous); ReleaseDC(hwnd, dc);
        view.SetAllControlFonts();
        view.ResizeChildren(884, 641);
        CheckCompactSummary(view);
        CheckSelectableSummary(view);
        CaptureWindow(hwnd, std::filesystem::path(L"build") /
            (language == CHistoryTrafficStore::DisplayLanguage::English ? L"network-history-large-en.bmp" : L"network-history-large-zh.bmp"));
        const auto large_font = view.m_font;
        view.m_font = original_font; view.m_lineHeight = original_height;
        view.SetAllControlFonts();
        DeleteObject(large_font);
        RECT restored{}; GetClientRect(hwnd, &restored);
        view.ResizeChildren(restored.right, restored.bottom);
    }
    SYSTEMTIME selected{};
    DateTime_GetSystemtime(view.m_endTimePicker, &selected);
    selected.wMinute = static_cast<WORD>((selected.wMinute + 59) % 60);
    DateTime_SetSystemtime(view.m_endTimePicker, GDT_VALID, &selected);
    NMHDR changed{ view.m_endTimePicker, kEndTimePickerId, DTN_DATETIMECHANGE };
    SendMessageW(hwnd, WM_NOTIFY, kEndTimePickerId, reinterpret_cast<LPARAM>(&changed));
    Check(view.IsRefreshPaused(), "Editing time did not pause history");
    const auto manual = view.GetSelectedRange();
    view.HandleRefreshTimer(kRefreshTimerId);
    Check(view.GetSelectedRange().end.wMinute == manual.end.wMinute, "Timer changed a fixed history range");
    SetFocus(nullptr);
    click(kPauseRefreshButtonId, view.m_pauseRefreshButton);
    Check(ListView_GetItemCount(view.m_list) >= 31, "Following did not restore current-minute process rows");
    ListView_EnsureVisible(view.m_list, 30, FALSE);
    ListView_SetItemState(view.m_list, 30, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    const auto top = ListView_GetTopIndex(view.m_list);
    view.HandleRefreshTimer(kRefreshTimerId);
    SYSTEMTIME current{};
    GetLocalTime(&current);
    Check(view.GetSelectedRange().end.wMinute == current.wMinute, "Following did not advance the end time");
    Check(ListView_GetTopIndex(view.m_list) == top && ListView_GetNextItem(view.m_list, -1, LVNI_SELECTED) == 30,
        "Live history refresh lost scrolling or selection");
    view.ToggleView();
    CheckSummaryBorder(view);
    CaptureWindow(hwnd, L"build/network-realtime-en.bmp");
    Check(!plugin.SetNetworkAdapter(L"bad\tidentifier"), "Invalid adapter identifier was accepted");
    Check(plugin.SetNetworkAdapter(L"A") && plugin.GetNetworkSnapshot().preferredId == L"A", "Fixed adapter selection did not persist");
    Check(plugin.SetNetworkAdapter(L"") && plugin.GetNetworkSnapshot().preferredId.empty(), "Automatic adapter selection did not persist");
    DestroyWindow(hwnd);
    std::cout << "PASS: bilingual footer order/spacing, exact native selection ranges, read-only text, stable selection during refresh, compact layouts, larger fonts and rendered screenshots" << std::endl;
}
void CheckAdapterSwitchFailure(CProcNetPlugin& plugin, const std::filesystem::path& fixture)
{
    Check(plugin.m_networkStore.Initialize(fixture.wstring()) && plugin.SetNetworkAdapter(L"A"), "Cannot initialize switch fixture");
    const std::uint64_t base = 13359081600000ULL;
    Check(plugin.m_networkStore.Add({ base, base + 1000, 1234, 5678, L"A", false }), "Cannot seed switch history");
    const auto root = fixture / L"network_traffic_history";
    const auto settings = root / L"adapter.txt";
    std::wstring previous = L"A";
    for (const auto& entry : { std::pair{ L"pending.tsv.tmp", L"B" }, std::pair{ L"adapter.txt.tmp", L"C" } })
    {
        const auto locked = CreateFileW((root / entry.first).c_str(), GENERIC_READ, 0, nullptr,
            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(locked != INVALID_HANDLE_VALUE, "Cannot lock adapter switch fixture");
        try
        {
            Check(!plugin.SetNetworkAdapter(entry.second) && !plugin.m_networkStore.Healthy() &&
                plugin.GetNetworkSnapshot().preferredId == previous && plugin.m_networkStore.GetPreferredAdapter() == previous,
                "Failed history/preference save reported successful selection or changed the adapter");
            std::ifstream input(settings, std::ios::binary);
            std::string saved;
            std::getline(input, saved);
            Check(saved.size() == previous.size() && std::equal(saved.begin(), saved.end(), previous.begin()),
                "Failed switch changed the persisted preference");
        }
        catch (...) { CloseHandle(locked); throw; }
        CloseHandle(locked);
        Check(plugin.SetNetworkAdapter(entry.second) && plugin.GetNetworkSnapshot().preferredId == entry.second &&
            plugin.m_networkStore.Healthy(),
            "Adapter switch did not recover after unlocking history/settings");
        previous = entry.second;
    }
    CNetworkTrafficStore recovered;
    Check(recovered.Initialize(fixture.wstring()) && recovered.GetAllTimeTotal().rxBytes == 1234 &&
        recovered.GetAllTimeTotal().txBytes == 5678 && recovered.GetPreferredAdapter() == L"C",
        "Adapter switch retries lost/replayed history or failed to persist the final preference");
    std::cout << "PASS: failed history/preference writes reject adapter switches without partial selection or repeated bytes\n";
}

void CheckSorting(CProcNetPlugin& plugin)
{
    CTrafficDetailWindow view(plugin);
    std::vector<CProcNetPlugin::AppTrafficEntry> entries(3);
    entries[0].exeName = L"z.exe"; entries[0].rxTotalBytes = 90; entries[0].txTotalBytes = 10;
    entries[1].exeName = L"a.exe"; entries[1].rxTotalBytes = 20; entries[1].txTotalBytes = 100;
    entries[2].exeName = L"b.exe"; entries[2].rxTotalBytes = 10; entries[2].txTotalBytes = 20;
    view.m_viewMode = CTrafficDetailWindow::ViewMode::Total;
    view.m_sortDirection = CTrafficDetailWindow::SortDirection::Descending;
    view.m_sortColumn = 2; view.SortApps(entries);
    Check(entries[0].exeName == L"z.exe", "Historical download sorting regressed");
    view.m_sortColumn = 3; view.SortApps(entries);
    Check(entries[0].exeName == L"a.exe", "Historical upload sorting regressed");
    view.m_sortColumn = 4; view.SortApps(entries);
    Check(entries[0].exeName == L"a.exe", "Historical total sorting regressed");
    view.m_sortColumn = 1; view.m_sortDirection = CTrafficDetailWindow::SortDirection::Ascending; view.SortApps(entries);
    Check(entries[0].exeName == L"a.exe" && entries[2].exeName == L"z.exe", "Program-name sorting regressed");
    entries[0].rxBytesPerSec = 1; entries[0].txBytesPerSec = 9;
    entries[1].rxBytesPerSec = 8; entries[1].txBytesPerSec = 2;
    view.m_viewMode = CTrafficDetailWindow::ViewMode::Realtime;
    view.m_sortDirection = CTrafficDetailWindow::SortDirection::Descending;
    view.m_sortColumn = 2; view.SortApps(entries);
    Check(entries[0].exeName == L"b.exe", "Live download-speed sorting regressed");
    view.m_sortColumn = 3; view.SortApps(entries);
    Check(entries[0].exeName == L"a.exe", "Live upload-speed sorting regressed");
    std::cout << "PASS: program names, both live speeds, both history directions and total sorting\n";
}

void CheckStartupLog(CProcNetPlugin& plugin, const std::filesystem::path& fixture)
{
    CProcNetPlugin::StartupLogWindow clock;
    Check(clock.ShouldWrite(1000, true, false), "Automatic logging was not enabled at startup");
    for (std::uint64_t t = 2000; t <= 20000; t += 1000) clock.ShouldWrite(t, true, false);
    clock.ShouldWrite(21000, false, false);
    for (std::uint64_t t = 22000; t <= 51000; t += 1000) clock.ShouldWrite(t, true, false);
    Check(!clock.finished && !clock.ShouldWrite(52000, true, false) && clock.finished,
        "An unstable interval did not restart the 30-second stability window");
    Check(clock.ShouldWrite(53000, true, true) && !clock.ShouldWrite(54000, true, true) &&
        clock.ShouldWrite(58000, true, true) && !clock.ShouldWrite(59000, true, false),
        "Persistent logging did not override or restore automatic stopping");

    CProcNetPlugin::StartupLogWindow suspended;
    suspended.ShouldWrite(1000, true, false);
    suspended.ShouldWrite(41000, true, false);
    Check(!suspended.finished, "Suspended sampling counted toward continuous stability");
    plugin.m_historyStore.Initialize(fixture.wstring());
    plugin.m_networkStore.Initialize(fixture.wstring());
    plugin.m_historyInitialized = true;
    const auto log = fixture / L"traffic_diagnostics.log";
    const auto previous = fixture / L"traffic_diagnostics.log.old";
    std::ofstream(log) << std::string(2048, 'x');
    std::ofstream(previous) << "previous host run";
    plugin.m_collector.m_commitSink(plugin.m_collector.m_commitContext);
    const auto initial = std::filesystem::file_size(log);
    Check(initial > 0 && initial < 1024 && !std::filesystem::exists(previous),
        "Startup logging did not replace the previous run's log and rotation file");
    plugin.m_startupLog.finished = true;
    plugin.m_collector.m_commitSink(plugin.m_collector.m_commitContext);
    Check(std::filesystem::file_size(log) == initial, "Automatic stopping still wrote log output");
    auto options = plugin.GetDisplayOptions();
    options.keepLogs = true;
    Check(plugin.m_historyStore.SetDisplayOptions(options), "Could not persist continuous logging");
    plugin.m_collector.m_commitSink(plugin.m_collector.m_commitContext);
    Check(std::filesystem::file_size(log) > initial, "Enabling continued logging did not resume writes");
    std::filesystem::resize_file(log, 512 * 1024);
    plugin.m_startupLog.lastWrite = 0;
    plugin.m_collector.m_commitSink(plugin.m_collector.m_commitContext);
    Check(std::filesystem::file_size(log) < 1024 &&
        std::filesystem::file_size(fixture / L"traffic_diagnostics.log.old") == 512 * 1024,
        "A full diagnostics log did not rotate to a bounded previous log");
    plugin.m_historyInitialized = false;
    plugin.m_startupLog = {};
    std::cout << "PASS: startup log, continuous stability timer, manual override and bounded file logging\n";
}

void CheckLiveIpRows(CProcNetPlugin& plugin)
{
    CTrafficDetailWindow view(plugin);
    std::vector<CHybridTrafficCollector::AppSnapshot> apps(2);
    apps[0].identity = L"alpha";
    apps[0].name = L"alpha.exe";
    apps[0].rxPerSec = 500;
    apps[1].identity = L"beta";
    apps[1].name = L"beta.exe";
    apps[1].rxPerSec = 10;
    plugin.m_collector.m_snapshot = apps;
    auto remotes = std::make_shared<CHybridTrafficCollector::RemoteRates>();
    (*remotes)[L"alpha"] = {
        { { 203, 0, 113, 2 }, 200, 3, 4 }, { { 0x20, 0x01, 0x0d, 0xb8 }, 300, 0, 6 }
    };
    plugin.m_collector.m_snapshotRemotes = remotes;
    const auto owner = CreateHiddenWindow(view);
    view.m_viewMode = CTrafficDetailWindow::ViewMode::Realtime;
    view.RefreshView();
    const auto cell = [&](int row, int column) {
        wchar_t text[128]{};
        ListView_GetItemText(view.m_list, row, column, text, ARRAYSIZE(text));
        return std::wstring(text);
    };
    Check(ListView_GetItemCount(view.m_list) == 2 && cell(0, 0) == L"\u25b8",
        "Realtime program rows did not include an expansion arrow");
    RECT row{};
    Check(ListView_GetItemRect(view.m_list, 0, &row, LVIR_BOUNDS) &&
        row.bottom - row.top == (std::max)(kAppIconSize + 8, 2 * (std::max)(20, view.m_lineHeight + 6)),
        "Process rows did not leave room for the larger icon");
    int icon_width{}, icon_height{};
    Check(ImageList_GetIconSize(view.m_smallImageList, &icon_width, &icon_height) &&
        icon_width == 42 && icon_height == 42 && ListView_GetColumnWidth(view.m_list, 0) >= kExpansionHitWidth + icon_width + 10,
        "Process icons were not doubled or did not fit alongside the expansion control");
    plugin.m_collector.m_snapshot = { apps[1] };
    plugin.m_collector.m_snapshotRemotes.reset();
    NMITEMACTIVATE click{};
    click.hdr = { view.m_list, kListId, NM_CLICK };
    click.iItem = 0;
    click.ptAction.x = kExpansionHitWidth + 5;
    SendMessageW(owner, WM_NOTIFY, kListId, reinterpret_cast<LPARAM>(&click));
    Check(!view.m_refreshPaused, "Clicking the icon instead of the arrow expanded the row");
    click.ptAction.x = kExpansionHitWidth / 2;
    SendMessageW(owner, WM_NOTIFY, kListId, reinterpret_cast<LPARAM>(&click));
    Check(view.m_refreshPaused && view.m_ipAutoPaused && ListView_GetItemCount(view.m_list) == 4 && cell(0, 0) == L"\u25be" &&
        cell(1, 1) == L"2001:db8::" && cell(2, 1) == L"203.0.113.2" &&
        cell(2, 2) == Utils::FormatRate(200) && cell(2, 3) == Utils::FormatRate(3) &&
        view.m_rowIconKeys[1].empty() && view.m_rowAppIds[2].empty(), "IP rows were misaligned or treated as applications");
    const int app_height = row.bottom - row.top;
    Check(view.m_compactIpList &&
        SendMessageW(view.m_compactIpList, LB_GETITEMHEIGHT, 0, 0) == app_height &&
        SendMessageW(view.m_compactIpList, LB_GETITEMHEIGHT, 1, 0) == MulDiv(app_height, 2, 3) &&
        SendMessageW(view.m_compactIpList, LB_GETITEMHEIGHT, 3, 0) == app_height,
        "IP expansion did not shorten only the child rows by one third");
    CaptureWindow(owner, std::filesystem::path(L"build") / L"network-live-ip.bmp");
    apps[1].rxPerSec = 900;
    plugin.m_collector.m_snapshot = apps;
    view.HandleRefreshTimer(kRefreshTimerId);
    view.RefreshView();
    Check(cell(0, 1) == L"alpha.exe" && cell(0, 0) == L"\u25be" &&
        cell(2, 1) == L"203.0.113.2", "Expansion was refreshed despite the automatic pause");
    click.iItem = 0;
    SendMessageW(view.m_compactIpList, WM_LBUTTONUP, 0, MAKELPARAM(kExpansionHitWidth / 2, app_height / 2));
    Check(!view.m_refreshPaused && ListView_GetItemCount(view.m_list) == 2 && cell(0, 0) == L"\u25b8",
        "IP rows did not collapse and restore live refreshing");
    view.RefreshView();
    Check(cell(0, 1) == L"beta.exe", "Collapse did not allow the next frame to take over");
    view.ToggleRefreshPaused();
    SendMessageW(owner, WM_NOTIFY, kListId, reinterpret_cast<LPARAM>(&click));
    SendMessageW(owner, WM_NOTIFY, kListId, reinterpret_cast<LPARAM>(&click));
    Check(view.m_refreshPaused && !view.m_ipAutoPaused, "Collapse cleared a manual pause");
    view.ToggleRefreshPaused();
    view.ToggleView();
    LVCOLUMNW total{};
    total.mask = LVCF_FMT;
    for (int i = 1; i <= 4; ++i)
        Check(ListView_GetColumn(view.m_list, i, &total) && (total.fmt & LVCFMT_JUSTIFYMASK) == LVCFMT_CENTER,
            "A historical traffic column was not centered");
    SendMessageW(owner, WM_COMMAND, MAKEWPARAM(kToggleViewButtonId, BN_CLICKED), 0);
    Check(view.m_viewMode == CTrafficDetailWindow::ViewMode::Total, "Clicking the active view switched away");
    SendMessageW(owner, WM_COMMAND, MAKEWPARAM(kLiveViewButtonId, BN_CLICKED), 0);
    Check(view.m_viewMode == CTrafficDetailWindow::ViewMode::Realtime && ListView_GetItemCount(view.m_list) == 2,
        "The realtime view control did not restore the live table");
    for (int mode = 0; mode < 2; ++mode)
    {
        ListView_SetColumnWidth(view.m_list, 1, 220);
        NMHEADERW drag{};
        drag.hdr = { ListView_GetHeader(view.m_list), 0, HDN_ENDTRACKW };
        drag.iItem = 1;
        SendMessageW(owner, WM_NOTIFY, 0, reinterpret_cast<LPARAM>(&drag));
        SendMessageW(owner, kFitColumnsMessage, 0, 0);
        SetWindowPos(owner, nullptr, 0, 0, 1080, 740, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        RECT client{};
        GetClientRect(view.m_list, &client);
        int occupied = 0;
        for (int i = 0; i < Header_GetItemCount(drag.hdr.hwndFrom); ++i) occupied += ListView_GetColumnWidth(view.m_list, i);
        Check(occupied == client.right && ListView_GetColumnWidth(view.m_list, 1) == 220,
            "Dragging a column left a pale gap or overrode the manually sized column");
        view.ToggleView();
    }
    DestroyWindow(owner);
    plugin.m_collector.m_snapshot.clear();
    plugin.m_collector.m_snapshotRemotes.reset();
    std::cout << "PASS: realtime IP arrows, IPv4/IPv6 children, sorting and centered totals\n";
}

void CheckRetainedIpRows(CProcNetPlugin& plugin, const std::filesystem::path& fixture)
{
    auto& store = plugin.m_historyStore;
    store.Initialize(fixture.wstring());
    const std::wstring alpha = L"path:c:\\apps\\alpha.exe", beta = L"path:c:\\other\\alpha.exe";
    Check(store.Update({ { L"alpha.exe", L"C:\\apps\\alpha.exe", 700, 300, alpha },
        { L"alpha.exe", L"C:\\other\\alpha.exe", 70, 30, beta } }) && store.Checkpoint(true),
        "Could not seed process history for two same-name executables");
    const auto root = fixture / L"ip_traffic_history";
    std::filesystem::create_directories(root);
    const auto expired = root / L"2000-01-01.1.tsv";
    const auto keep = root / L"notes.tsv";
    const auto expired_day = root / L"2000" / L"01" / L"01";
    std::filesystem::create_directories(expired_day);
    std::ofstream(expired_day / L"00-00.tsv") << "old minute data\n";
    std::ofstream(expired_day / L"notes.tsv") << "unrelated fixture\n";
    std::ofstream(expired) << "old IP data\n";
    std::ofstream(keep) << "unrelated fixture\n";
    SYSTEMTIME minute{};
    GetLocalTime(&minute);
    minute.wHour = 12; minute.wMinute = 0;
    minute.wSecond = minute.wMilliseconds = 0;
    const CHistoryTrafficStore::DateTimeRange range{ minute, minute };
    const auto date = Utils::FormatDate(minute);
    const auto daily = root / date.substr(0, 4) / date.substr(5, 2) / date.substr(8, 2);
    const auto first_minute = daily / L"12-00.tsv";
    const Traffic::RemoteAmounts bytes{
        { alpha, { { { 203, 0, 113, 2 }, 100, 7, 4 }, { { 0x20, 1, 0x0d, 0xb8 }, 60, 1, 6 } } },
        { beta, { { { 203, 0, 113, 2 }, 20, 2, 4 } } }
    };
    store.UpdateIpHistory(bytes, minute);
    store.UpdateIpHistory(bytes, minute);
    Check(std::filesystem::exists(expired) && std::filesystem::exists(keep) &&
        !std::filesystem::exists(expired_day / L"00-00.tsv") && std::filesystem::exists(expired_day / L"notes.tsv"),
        "IP expiry touched a flat legacy file or failed to remove an expired minute");
    const auto totals = store.GetIpTotals(range, alpha);
    Check(totals.size() == 2 && totals.at(L"203.0.113.2").rxBytes == 200 && totals.at(L"2001:db8::").txBytes == 2 &&
        store.GetIpTotals(range, beta).at(L"203.0.113.2").rxBytes == 40, "Current-minute IP bytes crossed application identity or were re-scaled");
    Check(std::filesystem::exists(first_minute), "First IP sample was not persisted");
    store.GetIpTotals(range, alpha);
    auto next = minute;
    next.wMinute = 1;
    store.UpdateIpHistory(bytes, next);
    Check(std::filesystem::exists(first_minute) &&
        std::distance(std::filesystem::directory_iterator(daily), std::filesystem::directory_iterator()) == 2,
        "Multiple applications did not share the completed minute file");
    Check(store.GetIpTotals(range, alpha).at(L"203.0.113.2").rxBytes == 200 &&
        store.GetIpTotals({ minute, next }, alpha).at(L"203.0.113.2").rxBytes == 300,
        "Following history lost or counted the same IP bytes twice after a minute rolled over");
    std::string record;
    {
        std::ifstream simulated(first_minute);
        std::getline(simulated, record);
    }
    const auto tab = record.find('\t');
    Check(tab != std::string::npos, "The minute file did not include the application key");
    std::ofstream(root / (date + L"." + std::wstring(record.begin(), record.begin() + tab) + L".tsv")) <<
        "11:59\t192.0.2.2\tc\t1\n";
    CHistoryTrafficStore reopened;
    reopened.Initialize(fixture.wstring());
    reopened.GetPreferredRange();
    const auto persisted = reopened.GetIpTotals(range, alpha);
    Check(persisted.at(L"203.0.113.2").rxBytes == 200 &&
        reopened.GetIpTotals({ next, next }, alpha).at(L"203.0.113.2").rxBytes == 100 && reopened.GetAllTimeTotal().rxBytes == 770,
        "Reopening did not preserve completed and open IP minutes independently of overall traffic");
    auto former = minute;
    former.wHour = 11; former.wMinute = 59;
    Check(reopened.GetIpTotals({ former, former }, alpha).empty(),
        "An old flat IP file was still included in queries");
    Check(Utils::IsProtectedHistoryPath(fixture.wstring(), (root / L"example.tsv").wstring()), "Export could overwrite IP history");

    SYSTEMTIME today{};
    GetLocalTime(&today);
    today.wHour = today.wMinute = today.wSecond = today.wMilliseconds = 0;
    auto end = minute;
    end.wHour = 23; end.wMinute = 59;
    store.SetPreferredRange({ today, end });
    CTrafficDetailWindow view(plugin);
    const auto owner = CreateHiddenWindow(view);
    view.m_totalRangeInitialized = true;
    view.m_totalRefreshPaused = true;
    view.ToggleView();
    view.m_totalRefreshPaused = false;
    Check(view.m_rowAppIds.size() == 2 && view.m_rowAppIds.front() == alpha && view.ToggleIpDetails(0),
        "Historical app rows did not have an IP expansion");
    wchar_t address[64]{}, traffic[64]{};
    ListView_GetItemText(view.m_list, 1, 1, address, ARRAYSIZE(address));
    ListView_GetItemText(view.m_list, 1, 4, traffic, ARRAYSIZE(traffic));
    Check(!view.m_ipAutoPaused && !view.IsRefreshPaused() && ListView_GetItemCount(view.m_list) == 4 &&
        std::wstring_view(address) == L"203.0.113.2" && std::wstring_view(traffic) == Utils::FormatBytes(321),
        "Historical IP child row did not show totals for the selected application");
    RECT child{};
    Check(SendMessageW(view.m_compactIpList, LB_GETITEMRECT, 1, reinterpret_cast<LPARAM>(&child)) != LB_ERR,
        "Cannot locate the expanded IP row");
    POINT child_position{ 0, (child.top + child.bottom) / 2 };
    ClientToScreen(view.m_compactIpList, &child_position);
    const auto header = ListView_GetHeader(view.m_list);
    const auto verifyCopy = [&](int column, UINT choice, const wchar_t* label, const std::wstring& value) {
        RECT cell{};
        Header_GetItemRect(header, column, &cell);
        POINT point{ (cell.left + cell.right) / 2, 0 };
        ClientToScreen(header, &point);
        copyMenuLabel.clear();
        copiedRowText.clear();
        testCopyCommand = choice;
        SendMessageW(view.m_compactIpList, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(view.m_compactIpList),
            MAKELPARAM(point.x, child_position.y));
        testCopyCommand = 0;
        Check(copyMenuLabel == label && copiedRowText == value, "Context menu did not copy the field that was clicked");
    };
    verifyCopy(1, 2, L"Copy IP address", L"203.0.113.2");
    verifyCopy(2, 2, L"Copy download", Utils::FormatBytes(300));
    verifyCopy(3, 2, L"Copy upload", Utils::FormatBytes(21));
    verifyCopy(4, 2, L"Copy total", Utils::FormatBytes(321));
    verifyCopy(4, 3, L"Copy row", L"203.0.113.2\t" + Utils::FormatBytes(300) + L"\t" +
        Utils::FormatBytes(21) + L"\t" + Utils::FormatBytes(321));
    RECT report{}, client{}, clip{};
    GetWindowRect(view.m_list, &report);
    MapWindowPoints(nullptr, owner, reinterpret_cast<POINT*>(&report), 2);
    MoveWindow(view.m_list, report.left, report.top, report.right - report.left, 130, TRUE);
    view.LayoutCompactIpRows();
    GetClientRect(view.m_list, &client);
    SCROLLINFO scroll{ sizeof(scroll), SIF_PAGE | SIF_RANGE };
    Check(GetWindowRgnBox(view.m_list, &clip) == SIMPLEREGION && clip.right == client.right &&
        GetScrollInfo(view.m_compactIpList, SB_VERT, &scroll) && scroll.nMax + 1 > static_cast<int>(scroll.nPage),
        "Expanded rows did not hide the redundant report scrollbar while keeping the compact list scrollable");
    Check(view.ToggleIpDetails(0) && !view.m_ipAutoPaused && ListView_GetItemCount(view.m_list) == 2,
        "Historical IP collapse did not restore the app-only table");
    Check(GetWindowRgnBox(view.m_list, &clip) == ERROR, "Collapsing IP rows did not restore the report scrollbar");
    DestroyWindow(owner);
    std::cout << "PASS: retained IP bytes, rollover, expiry, restart, per-app isolation and historical expansion" << std::endl;
}

void CheckWindowPlacement(CProcNetPlugin& plugin, const std::filesystem::path& fixture)
{
    const auto reload = [&] {
        plugin.m_historyStore.Initialize((fixture / L"unloaded").wstring());
        plugin.m_historyStore.Initialize(fixture.wstring());
    };
    reload();
    MONITORINFO monitor{ sizeof(monitor) };
    Check(GetMonitorInfoW(MonitorFromPoint(POINT{}, MONITOR_DEFAULTTOPRIMARY), &monitor), "No monitor for window placement test");
    const auto& work = monitor.rcWork;
    const POINT origin{ work.left + 30, work.top + 48 };
    RECT moved{};
    {
        CTrafficDetailWindow view(plugin);
        view.Show(nullptr);
        MoveWindow(view.m_hwnd, work.left + 20, work.top + 24, 980, 700, TRUE);
        SendMessageW(view.m_hwnd, WM_EXITSIZEMOVE, 0, 0);
        GetWindowRect(view.m_hwnd, &moved);
        view.HandleCommand(kToggleViewButtonId, BN_CLICKED);
        view.HandleCommand(kWeekRangeButtonId, BN_CLICKED);
        view.HandleCommand(kSummaryToggleId, BN_CLICKED);
        view.SetWidgetVisible(true);
        SetWindowPos(view.m_widget, nullptr, origin.x, origin.y, 0, 0, SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
        SendMessageW(view.m_widget, WM_EXITSIZEMOVE, 0, 0);
    }
    reload();
    SYSTEMTIME paused_end{};
    {
        CTrafficDetailWindow reopened(plugin);
        reopened.Show(nullptr);
        RECT actual{};
        GetWindowRect(reopened.m_hwnd, &actual);
        Check(EqualRect(&moved, &actual) && reopened.m_viewMode == CTrafficDetailWindow::ViewMode::Total &&
            reopened.m_totalSummaryExpanded && !reopened.IsRefreshPaused() && reopened.m_followQuickRangeId == kWeekRangeButtonId,
            "Restart did not restore the detail window bounds, page, summary and follow mode");
        reopened.SetWidgetVisible(true);
        GetWindowRect(reopened.m_widget, &actual);
        Check(actual.left == origin.x && actual.top == origin.y, "Restart did not restore the widget's dragged position");
        reopened.HandleCommand(kPauseRefreshButtonId, BN_CLICKED);
        paused_end = reopened.GetSelectedRange().end;
        ShowWindow(reopened.m_hwnd, SW_MAXIMIZE);
        Check(IsZoomed(reopened.m_hwnd), "Cannot maximize the detail window");
        SendMessageW(reopened.m_hwnd, WM_CLOSE, 0, 0);
        reopened.Show(nullptr);
        Check(IsZoomed(reopened.m_hwnd), "Closing and reopening details reset its maximized state");
    }
    reload();
    CTrafficDetailWindow maximized(plugin);
    maximized.Show(nullptr);
    Check(IsZoomed(maximized.m_hwnd) && maximized.IsRefreshPaused() &&
        Utils::FormatDateTime(maximized.GetSelectedRange().end, false) == Utils::FormatDateTime(paused_end, false),
        "Restart did not restore maximize, pause and the unchanged end time");
    ShowWindow(maximized.m_hwnd, SW_RESTORE);
    RECT normal{};
    GetWindowRect(maximized.m_hwnd, &normal);
    Check(EqualRect(&moved, &normal), "Restoring from maximized lost the normal detail bounds");
    plugin.SetSavedPlacement(true, { { 32760, 32760, 32761, 32761 } });
    const auto file = (fixture / L"app_traffic_state.tsv").wstring();
    maximized.SetWidgetVisible(true);
    GetWindowRect(maximized.m_widget, &normal);
    GetMonitorInfoW(MonitorFromWindow(maximized.m_widget, MONITOR_DEFAULTTONEAREST), &monitor);
    Check(normal.left >= work.left && normal.top >= work.top && normal.right <= work.right && normal.bottom <= work.bottom,
        "Widget did not return to a visible monitor after its old display became unavailable");
    Check(Utils::IsProtectedHistoryPath(fixture.wstring(), file), "Export may overwrite window preferences");
    const auto legacy = fixture / L"legacy-placement";
    std::filesystem::create_directories(legacy);
    const auto ini = legacy / L"traffic_ui.ini";
    POINT old_widget{ -250, 200 };
    CHistoryTrafficStore::WindowPlacement old_detail{ { -450, 20, 500, 760 }, LayoutTotal | LayoutFollow, kYearRangeButtonId };
    Check(WritePrivateProfileStructW(L"Layout", L"Widget", &old_widget, sizeof(old_widget), ini.c_str()) &&
        WritePrivateProfileStructW(L"Layout", L"Details", &old_detail, sizeof(old_detail), ini.c_str()),
        "Cannot create a legacy placement file");
    CHistoryTrafficStore migration;
    migration.Initialize(legacy.wstring());
    Check(migration.GetSavedPlacement(true).normal.left == old_widget.x && !std::filesystem::exists(ini),
        "The legacy layout was not migrated and retired");
    CHistoryTrafficStore durable;
    durable.Initialize(legacy.wstring());
    const auto saved = durable.GetSavedPlacement(false);
    Check(EqualRect(&saved.normal, &old_detail.normal) && saved.flags == old_detail.flags &&
        saved.quickRange == old_detail.quickRange && durable.GetSavedPlacement(true).normal.left == old_widget.x,
        "Migration did not preserve both placements in the TSV across a reload");
    std::cout << "PASS: window state TSV, legacy migration, maximize, refresh mode and disconnected monitor" << std::endl;
}

void CheckUnicodeState(const std::filesystem::path& fixture)
{
    CHistoryTrafficStore store;
    store.Initialize(fixture.wstring());
    SYSTEMTIME now{};
    GetLocalTime(&now);
    CHistoryTrafficStore::DateTimeRange range{ now, now };
    store.SetPreferredRange(range);
    store.SetPreferredLanguage(CHistoryTrafficStore::DisplayLanguage::Chinese);
    CHistoryTrafficStore::AppTotalEntry app{ L"\u6d4b\u8bd5.exe", L"C:\\\u7a0b\u5e8f\\\u6d4b\u8bd5.exe", 123, 456 };
    store.Update({ app });
    CHistoryTrafficStore reopened;
    reopened.Initialize(fixture.wstring());
    const auto apps = reopened.GetRangeAppTotals(range);
    Check(reopened.GetPreferredLanguage() == CHistoryTrafficStore::DisplayLanguage::Chinese && apps.size() == 1 &&
        apps[0].appName == app.appName && apps[0].exePath == app.exePath && apps[0].rxTotalBytes == 123 && apps[0].txTotalBytes == 456,
        "UTF-8 state/checkpoint round trip changed process names, paths or totals");
    std::cout << "PASS: UTF-8 process state/checkpoint and byte totals after parser cleanup" << std::endl;
}
void CheckIntegerFormatting()
{
    const std::pair<std::uint64_t, const wchar_t*> values[] = {
        { 0, L"0 B" }, { 1023, L"1023 B" }, { 1024, L"1.0 KB" }, { 1280, L"1.2 KB" },
        { 1792, L"1.8 KB" }, { 1048575, L"1024.0 KB" }, { 1048576, L"1.00 MB" },
        { 1179648, L"1.12 MB" }, { 1441792, L"1.38 MB" }, { 1073741824ULL, L"1.00 GB" },
        { 1207959552ULL, L"1.12 GB" }, { 1ULL << 40, L"1.00 TB" }, { 1ULL << 50, L"1.00 PB" },
        { 1ULL << 60, L"1.00 EB" }, { (1ULL << 60) + (1ULL << 57), L"1.12 EB" },
        { (1ULL << 60) + (3ULL << 57), L"1.38 EB" }, { UINT64_MAX, L"16.00 EB" }
    };
    for (const auto& value : values)
    {
        Check(Utils::FormatBytes(value.first) == value.second, "Integer byte formatter changed a unit or nearest-even tie");
        Check(Utils::FormatRate(value.first) == std::wstring(value.second) + L"/s", "Rate units differ from byte units");
    }
    Check(Utils::FormatPercent(0, 0) == L"0.00%" && Utils::FormatPercent(1, 3) == L"33.33%" &&
        Utils::FormatPercent(2, 3) == L"66.67%" && Utils::FormatPercent(1, 20000) == L"0.00%" &&
        Utils::FormatPercent(3, 20000) == L"0.02%" && Utils::FormatPercent(UINT64_MAX, UINT64_MAX) == L"100.00%" &&
        Utils::FormatPercent(UINT64_MAX, UINT64_MAX / 2) == L"200.00%" && Utils::FormatPercent(UINT64_MAX, 1) == L"n/a",
        "Coverage formatter rounded incorrectly, overflowed, or masked coverage above 100 percent");
    std::cout << "PASS: integer byte/rate units, nearest-even ties, full-width counters and overflow-safe coverage formatting\n";
}
void CheckPausedCheckpoint(CProcNetPlugin& plugin, const std::filesystem::path& fixture)
{
    CHistoryTrafficStore::DateTimeRange verificationRange;
    GetLocalTime(&verificationRange.start);
    verificationRange.start.wHour = verificationRange.start.wMinute = 0;
    plugin.m_historyStore.Initialize(fixture.wstring());
    plugin.m_historyStore.GetAllTimeTotal();
    plugin.m_networkStore.Initialize(fixture.wstring());
    plugin.m_networkCollector.SelectAdapter(L"");
    plugin.m_historyInitialized = true;
    CTrafficDetailWindow view(plugin);
    const auto window = CreateHiddenWindow(view);
    view.ToggleRefreshPaused();
    Check(view.m_refreshPaused, "UI did not pause");
    plugin.m_collector.Start();
    const auto stop = [&] { plugin.m_collector.Stop(); DestroyWindow(window); };
    try
    {
        Traffic::NetworkEvent event;
        event.key.pid = 4294967293u; event.key.family = 4; event.key.protocol = 17;
        event.timestamp = Traffic::FileTimeNow(); event.bytes = 1234;
        plugin.m_collector.m_etw.m_eventSink(plugin.m_collector.m_etw.m_eventContext, event);
        PumpUntil([&] {
            std::lock_guard<std::mutex> lock(plugin.m_historyMutex);
            return plugin.m_historyStore.GetAllTimeTotal().rxBytes >= 1234;
        }, 5000);
        const auto checkpoint = fixture / L"app_traffic_history/current.tmp";
        Check(std::filesystem::exists(checkpoint), "Paused UI did not checkpoint without host callbacks");
        const auto original = std::filesystem::last_write_time(checkpoint);
        ULONGLONG originalTick{};
        {
            std::lock_guard<std::mutex> lock(plugin.m_historyMutex);
            originalTick = plugin.m_historyStore.m_lastCheckpointTick;
        }
        event.timestamp = Traffic::FileTimeNow(); event.send = true; event.bytes = 5678;
        plugin.m_collector.m_etw.m_eventSink(plugin.m_collector.m_etw.m_eventContext, event);
        ULONGLONG previousTick = originalTick, maximumGap{};
        PumpUntil([&] {
            std::lock_guard<std::mutex> lock(plugin.m_historyMutex);
            const auto tick = plugin.m_historyStore.m_lastCheckpointTick;
            if (tick > previousTick) { maximumGap = (std::max)(maximumGap, tick - previousTick); previousTick = tick; }
            return plugin.m_historyStore.GetAllTimeTotal().txBytes >= 5678 &&
                !plugin.m_historyStore.m_checkpointDirty && std::filesystem::last_write_time(checkpoint) != original;
        }, 4000);
        {
            std::lock_guard<std::mutex> lock(plugin.m_historyMutex);
            Check(maximumGap <= 4000, "Completed collection ticks left process history uncheckpointed");
            std::cout << "checkpoint_gap_ms=" << maximumGap << '\n';
        }
        stop();
        CHistoryTrafficStore reopened;
        reopened.Initialize(fixture.wstring());
        // A deliberately paused UI range can end in the previous minute/day.
        // Verify persisted collection with an explicit range through test end.
        GetLocalTime(&verificationRange.end);
        const auto apps = reopened.GetRangeAppTotals(verificationRange);
        const auto target = std::find_if(apps.begin(), apps.end(), [](const auto& app) { return app.appName == L"PID4294967293"; });
        Check(target != apps.end() && target->rxTotalBytes == 1234 && target->txTotalBytes == 5678,
            "Paused/no-host checkpoint did not recover exact increments");
    }
    catch (...) { stop(); throw; }
    std::cout << "PASS: paused UI and no host calls retain exact traffic with independently refreshed durable checkpoints\n";
}

void CheckCheckpointRetry(CProcNetPlugin& plugin, const std::filesystem::path& fixture)
{
    plugin.m_historyStore.Initialize(fixture.wstring());
    plugin.m_historyStore.GetAllTimeTotal();
    plugin.m_networkStore.Initialize(fixture.wstring());
    plugin.m_networkCollector.SelectAdapter(L"UnavailableTestAdapter");
    plugin.m_collector.m_pending.clear();
    plugin.m_collector.m_inflight = {};
    std::filesystem::create_directories(fixture / L"app_traffic_history");
    auto processLock = CreateFileW((fixture / L"app_traffic_history/current.tmp.new").c_str(),
        GENERIC_READ, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    auto networkLock = CreateFileW((fixture / L"network_traffic_history/pending.tsv.tmp").c_str(),
        GENERIC_READ, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    const auto unlock = [&] {
        if (processLock != INVALID_HANDLE_VALUE) { CloseHandle(processLock); processLock = INVALID_HANDLE_VALUE; }
        if (networkLock != INVALID_HANDLE_VALUE) { CloseHandle(networkLock); networkLock = INVALID_HANDLE_VALUE; }
    };
    try
    {
        Check(processLock != INVALID_HANDLE_VALUE && networkLock != INVALID_HANDLE_VALUE, "Cannot lock checkpoint fixtures");
        CHybridTrafficCollector::Delta delta;
        delta.name = L"checkpoint-fixture.exe"; delta.rx = 1234; delta.tx = 5678;
        plugin.m_collector.m_pending[{ delta.identity, delta.source }] = delta;
        const std::uint64_t base = 13359081600000ULL; // Fixed UTC minute, separate from live samples.
        plugin.m_networkStore.Add({ base, base + 1000, 4321, 8765, L"Fixture", false });
        const auto recordId = plugin.m_networkStore.m_current->id;
        for (int i = 0; i < 3; ++i) plugin.m_collector.m_commitSink(plugin.m_collector.m_commitContext);
        Check(!plugin.m_historyStore.IsWriteHealthy() && !plugin.m_networkStore.Healthy() &&
            !plugin.m_collector.PeekPending().sequence && plugin.m_historyStore.m_checkpointDirty,
            "Failed checkpoint did not retain RAM ownership or report write failure");
        unlock();
        for (int i = 0; i < 3; ++i) plugin.m_collector.m_commitSink(plugin.m_collector.m_commitContext);
        const auto process = plugin.m_historyStore.GetAllTimeTotal();
        const auto network = plugin.m_networkStore.GetRangeUtc(base, base + 1000);
        Check(!plugin.m_historyStore.m_checkpointDirty && plugin.m_historyStore.IsWriteHealthy() &&
            plugin.m_networkStore.Healthy() && !plugin.m_networkStore.m_dirty &&
            process.rxBytes == 1234 && process.txBytes == 5678 &&
            network.amount.rxBytes == 4321 && network.amount.txBytes == 8765 &&
            plugin.m_networkStore.m_current && plugin.m_networkStore.m_current->id == recordId &&
            plugin.m_networkStore.m_pending.empty(), "Idle tick retry lost/replayed bytes or split the open minute");
    }
    catch (...) { unlock(); throw; }
    std::cout << "PASS: locked process/adapter checkpoints retry on idle ticks without reapplying deltas or splitting minutes\n";
}

void CheckpointExitChild(CProcNetPlugin& plugin, const std::filesystem::path& fixture, bool abrupt)
{
    plugin.m_historyStore.Initialize(fixture.wstring());
    CHistoryTrafficStore::AppTotalEntry first;
    first.appName = L"PID4294967293"; first.rxTotalBytes = 1234;
    Check(plugin.m_historyStore.Update({ first }) && plugin.m_historyStore.Checkpoint(true), "Cannot prime process checkpoint");
    SYSTEMTIME now{};
    GetLocalTime(&now);
    plugin.m_historyStore.UpdateIpHistory({ { L"crash-test", { { { 203, 0, 113, 9 }, 42, 7, 4 } } } }, now);
    plugin.m_networkStore.Initialize(fixture.wstring());
    plugin.m_networkCollector.SelectAdapter(L"UnavailableTestAdapter");
    const std::uint64_t base = 13359081600000ULL;
    Check(plugin.m_networkStore.Add({ base, base + 1000, 100, 10, L"Fixture", false }) &&
        plugin.m_networkStore.Flush(), "Cannot prime adapter checkpoint");
    Check(plugin.m_networkStore.Add({ base + 1000, base + 2000, 200, 20, L"Fixture", false }), "Cannot add pending adapter delta");
    plugin.m_historyInitialized = true;
    plugin.DataRequired(); // The only host callback; all later work must run independently.
    Traffic::NetworkEvent event;
    event.key.pid = 4294967293u; event.key.family = 4; event.key.protocol = 17;
    event.timestamp = Traffic::FileTimeNow(); event.send = true; event.bytes = 5678;
    plugin.m_collector.m_etw.m_eventSink(plugin.m_collector.m_etw.m_eventContext, event);
    PumpUntil([&] {
        std::lock_guard<std::mutex> lock(plugin.m_historyMutex);
        return plugin.m_historyStore.GetAllTimeTotal().txBytes >= 5678 &&
            !plugin.m_historyStore.m_checkpointDirty && !plugin.m_historyStore.m_stateDirty &&
            !plugin.m_networkStore.m_dirty;
    }, 4000);
    std::ofstream(fixture / L"ready") << "completed tick persisted\n";
    if (abrupt) Sleep(INFINITE);
    // Deliberately no Stop(), final checkpoint or plugin destructor.
}

void CheckExitRecovery(const std::filesystem::path& fixture)
{
    wchar_t executable[MAX_PATH]{};
    Check(GetModuleFileNameW(nullptr, executable, MAX_PATH) != 0, "Cannot locate child test executable");
    for (const bool abrupt : { false, true })
    {
        const auto root = std::filesystem::absolute(fixture / (abrupt ? L"terminated" : L"normal-exit"));
        auto command = L"\"" + std::wstring(executable) + L"\" --checkpoint-child \"" + root.wstring() +
            (abrupt ? L"\" abrupt" : L"\" normal");
        STARTUPINFOW startup{ sizeof(startup) };
        PROCESS_INFORMATION child{};
        Check(CreateProcessW(executable, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
            &startup, &child) != FALSE, "Cannot start checkpoint child");
        CloseHandle(child.hThread);
        try
        {
            const auto deadline = GetTickCount64() + 10000;
            while (!std::filesystem::exists(root / L"ready") && GetTickCount64() < deadline &&
                WaitForSingleObject(child.hProcess, 25) == WAIT_TIMEOUT) {}
            Check(std::filesystem::exists(root / L"ready"), "Child did not persist a completed independent tick");
            if (abrupt) Check(TerminateProcess(child.hProcess, 97) != FALSE, "Cannot terminate checkpoint child");
            Check(WaitForSingleObject(child.hProcess, 5000) == WAIT_OBJECT_0, "Checkpoint child did not exit");
            DWORD result{};
            Check(GetExitCodeProcess(child.hProcess, &result) && result == (abrupt ? 97u : 0u), "Checkpoint child failed");
        }
        catch (...) { TerminateProcess(child.hProcess, 98); WaitForSingleObject(child.hProcess, 5000); CloseHandle(child.hProcess); throw; }
        CloseHandle(child.hProcess);
        CHistoryTrafficStore process;
        process.Initialize(root.wstring());
        CHistoryTrafficStore::DateTimeRange range;
        GetLocalTime(&range.start); range.start.wHour = range.start.wMinute = 0;
        GetLocalTime(&range.end);
        const auto apps = process.GetRangeAppTotals(range);
        CHistoryTrafficStore::TrafficAmount target{};
        for (const auto& app : apps)
            if (app.appName == L"PID4294967293") { target.rxBytes += app.rxTotalBytes; target.txBytes += app.txTotalBytes; }
        Check(target.rxBytes == 1234 && target.txBytes == 5678,
            "Process checkpoint did not survive exit without a destructor exactly once");
        Check(process.GetIpTotals(range, L"crash-test").at(L"203.0.113.9").rxBytes == 42,
            "Current IP minute did not survive exit without a destructor exactly once");
        CNetworkTrafficStore network;
        network.Initialize(root.wstring());
        const auto total = network.GetAllTimeTotal();
        Check(total.rxBytes == 300 && total.txBytes == 30 && network.Healthy(),
            "Adapter checkpoint did not survive exit without a destructor exactly once");
    }
    std::cout << "PASS: normal process exit and TerminateProcess recover both completed checkpoints without plugin destruction\n";
}
}

int wmain(int argc, wchar_t** argv)
{
    try
    {
        auto& plugin = CProcNetPlugin::Instance();
        if (argc == 4 && std::wstring(argv[1]) == L"--checkpoint-child")
        {
            CheckpointExitChild(plugin, argv[2], std::wstring(argv[3]) == L"abrupt");
            return 0;
        }
        const bool ui_only = argc == 2 && std::wstring(argv[1]) == L"--ui-only";
        if (argc == 2 && !ui_only)
        {
            realIcons = true;
            plugin.m_historyStore.Initialize(argv[1]);
            auto init = GetTickCount64();
            plugin.GetPreferredRange();
            std::cout << "initialize_ms=" << GetTickCount64() - init << std::endl;
            CTrafficDetailWindow view(plugin);
            HWND hwnd = CreateHiddenWindow(view);
            const auto start = GetTickCount64();
            view.ToggleView();
            std::cout << "history_switch_ms=" << GetTickCount64() - start << " visible_rows="
                << ListView_GetItemCount(view.m_list) << std::endl;
            PumpUntil([&] {
                std::lock_guard<std::mutex> lock(view.m_iconMutex);
                return view.m_iconRequests.empty() && view.m_iconResults.empty();
            }, 60000);
            std::cout << "background_icons_ms=" << GetTickCount64() - start << std::endl;
            DestroyWindow(hwnd);
        }
        else
        {
            const auto fixture = std::filesystem::absolute(L"build") / (L"history-view-checks-" + std::to_wstring(GetTickCount64()));
            CheckTooltipOptions(plugin, fixture / L"tooltip-options");
            CheckWidget(plugin, fixture / L"widget");
            plugin.m_historyStore.Initialize(fixture.wstring());
            CheckAsyncIcons(plugin);
            CheckAppAppearance(plugin, fixture / L"app-appearance");
            CheckSorting(plugin);
            CheckLiveIpRows(plugin);
            CheckStartupLog(plugin, fixture / L"diagnostic-log");
            CheckSummaries(fixture / L"summaries");
            CheckNetworkView(plugin, fixture);
            CheckRetainedIpRows(plugin, fixture / L"retained-ip");
            CheckWindowPlacement(plugin, fixture / L"window-placement");
            CheckAdapterSwitchFailure(plugin, fixture / L"adapter-switch");
            CheckUnicodeState(fixture / L"unicode");
            CheckIntegerFormatting();
            if (!ui_only)
            {
                CheckPausedCheckpoint(plugin, fixture / L"paused-checkpoint");
                CheckCheckpointRetry(plugin, fixture / L"checkpoint-retry");
                CheckExitRecovery(fixture / L"exit-recovery");
            }
        }
        CloseHandle(iconGate);
        return 0;
    }
    catch (const std::exception& error)
    {
        SetEvent(iconGate);
        std::cerr << error.what() << std::endl;
        return 1;
    }
}

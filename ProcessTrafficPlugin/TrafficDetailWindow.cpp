#include "TrafficDetailWindow.h"

#include "ProcessFinder.h"
#include "ProcNetPlugin.h"
#include "Utils.h"

#include <Windows.h>
#include <Windowsx.h>
#include <CommCtrl.h>
#include <CommDlg.h>
#include <Shellapi.h>
#include <ShlObj.h>
#include <winver.h>
#include <objbase.h>
#include <Richedit.h>
#include <uxtheme.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cwctype>
#include <cwchar>
#include <filesystem>
#include <process.h>
#include <vector>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "version.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace
{
constexpr wchar_t kWindowClassName[] = L"TMProcessTrafficDetailWindow";
constexpr wchar_t kWidgetClassName[] = L"TMProcessTrafficWidget";
constexpr DWORD kDetailWindowExStyle = WS_EX_APPWINDOW | WS_EX_DLGMODALFRAME;
constexpr DWORD kDetailWindowStyle = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
enum LayoutFlag : DWORD { LayoutTotal = 1, LayoutSummary = 2, LayoutFollow = 4, LayoutPause = 8, LayoutMaximized = 16, LayoutRange = 32 };
constexpr UINT_PTR kRefreshTimerId = 1;
constexpr UINT_PTR kProgramLocationTimerId = 2;
constexpr UINT kIconsReadyMessage = WM_APP + 1;
constexpr UINT kOptionsChangedMessage = WM_APP + 2;
constexpr UINT kFitColumnsMessage = WM_APP + 4;
constexpr int kToggleViewButtonId = 1001;
constexpr int kPauseRefreshButtonId = 1002;
constexpr int kOptionsButtonId = 1007;
constexpr int kLiveViewButtonId = 1008;
constexpr int kOptionsLanguageId = 1101;
constexpr int kOptionsRowsId = 1102;
constexpr int kOptionsOriginalNamesId = 1103;
constexpr int kOptionsRowsSpinnerId = 1104;
constexpr int kOptionsShowTooltipId = 1105;
constexpr int kOptionsKeepLogsId = 1106;
constexpr int kOptionsShowWidgetId = 1107;
constexpr int kTransparencyLabelId = 1108;
constexpr int kTransparencySliderId = 1109;
constexpr int kTransparencyValueId = 1110;
constexpr int kWidgetSkinLabelId = 1111;
constexpr int kWidgetSkinNameId = 1112;
constexpr int kWidgetSkinBrowseId = 1113;
constexpr int kWidgetSkinResetId = 1114;
constexpr int kWidgetPinId = 1150;
constexpr int kWidgetCloseId = 1151;
constexpr int kWidgetOpenId = 1152;
constexpr int kWidgetTransparencyId = 1153;
constexpr int kWidgetOptionsId = 1154;
constexpr int kWidgetControls[]{ kWidgetPinId, kWidgetOptionsId, kWidgetTransparencyId, kWidgetCloseId, kWidgetOpenId };
constexpr int kStartLabelId = 1005;
constexpr int kStartDatePickerId = 1006;
constexpr int kStartTimePickerId = 1011;
constexpr int kEndLabelId = 1009;
constexpr int kEndDatePickerId = 1010;
constexpr int kEndTimePickerId = 1012;
constexpr int kHidePidCheckId = 1016;
constexpr int kDayRangeButtonId = 1013;
constexpr int kMonthRangeButtonId = 1014;
constexpr int kYearRangeButtonId = 1015;
constexpr int kWeekRangeButtonId = 1017;
constexpr int kExportButtonId = 1018;
constexpr int kAdapterComboId = 1019;
constexpr int kDiagnosticsId = 1021;
constexpr int kDetailsId = 1022;
constexpr int kDetailsTextId = 1023;
constexpr int kSummaryId = 1003;
constexpr int kSummaryTextId = 1024;
constexpr int kListId = 1004;
constexpr int kCompactIpListId = 1025;
constexpr int kSummaryToggleId = 1026;
constexpr int kMargin = 16;
constexpr int kButtonWidth = 144;
constexpr int kButtonHeight = 33;
constexpr int kOptionsButtonWidth = 112;
constexpr int kViewButtonWidth = 132;
constexpr int kRangeDateWidth = 144;
constexpr int kRangeTimeWidth = 90;
constexpr int kSummaryWidth = 568;
constexpr int kSummaryHeight = 132;
constexpr int kQuickButtonWidth = 62;
constexpr int kTopAreaHeight = 64;
constexpr int kDateTimePickerHeight = 29;
constexpr int kLabelHeight = 20;
constexpr int kListInitialHeight = 500;
constexpr int kAppIconSize = 42;
constexpr int kExpansionHitWidth = 24;
constexpr int kAppIconColumnWidth = kExpansionHitWidth + kAppIconSize + 10;
constexpr int kSummaryGap = 12;
constexpr int kTotalsGap = 9;

constexpr COLORREF kCanvas = RGB(246, 248, 251);
constexpr COLORREF kPaper = RGB(255, 255, 255);
constexpr COLORREF kHeader = RGB(237, 242, 247);
constexpr COLORREF kLine = RGB(209, 218, 227);
constexpr COLORREF kInk = RGB(22, 35, 48);
constexpr COLORREF kMuted = RGB(65, 81, 98);

int WidgetRowHeight(int line) { return (std::max)(20, line + 5); }
int WidgetFixedHeight(int row) { return 4 * row + 36; }

bool SetWidgetShape(HWND hwnd, int width, int height, int split = 0, bool body = false)
{
    const auto shape = CreateRoundRectRgn(0, 0, width + 1, height + 1, 12, 12);
    if (!shape) return false;
    if (split)
    {
        const auto title = CreateRectRgn(0, 0, width + 1, split);
        const bool clipped = title && CombineRgn(shape, shape, title, body ? RGN_DIFF : RGN_AND) != ERROR;
        if (title) DeleteObject(title);
        if (!clipped) { DeleteObject(shape); return false; }
    }
    if (SetWindowRgn(hwnd, shape, TRUE)) return true;
    DeleteObject(shape);
    return false;
}

struct RangeControlsLayout
{
    int top, height, row, label, button, date, time;
};

int ViewToolbarHeight(int line)
{
    return kTopAreaHeight + (std::max)(0, line + 12 - kButtonHeight);
}

RangeControlsLayout RangeLayout(int width, int line, int label = 0)
{
    const int date = (std::max)(124, line * 4 + 48);
    const int time = (std::max)(72, line * 2 + 32);
    const int available = (width - 2 * kMargin - label - date - time - 50) / 4;
    const int button = std::clamp(available, 36, (std::max)(kQuickButtonWidth, line * 3 + 8));
    const int row = (std::max)(kDateTimePickerHeight, line + 8);
    return { ViewToolbarHeight(line), 2 * row + 19, row, label, button, date, time };
}

int SummaryWidth(int width)
{
    return (std::max)(kSummaryWidth, width - 2 * kMargin - 252);
}

bool HighContrast()
{
    HIGHCONTRASTW mode{ sizeof(mode) };
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(mode), &mode, 0) && (mode.dwFlags & HCF_HIGHCONTRASTON);
}

COLORREF MixColor(COLORREF a, COLORREF b, unsigned percent)
{
    const auto mix = [percent](unsigned x, unsigned y) { return (x * (100 - percent) + y * percent) / 100; };
    return RGB(mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)), mix(GetBValue(a), GetBValue(b)));
}

__declspec(noinline) void FillColor(HDC dc, const RECT& rect, COLORREF color)
{
    const auto previous = SetDCBrushColor(dc, color);
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    SetDCBrushColor(dc, previous);
}

__declspec(noinline) void Chevron(HDC dc, const RECT& area, bool horizontal, bool reverse, COLORREF color)
{
    const int x = (area.left + area.right) / 2, y = (area.top + area.bottom) / 2;
    const int d = reverse ? -1 : 1;
    POINT points[3];
    if (horizontal)
    {
        points[0] = { x - 2 * d, y - 3 }; points[1] = { x + d, y }; points[2] = { x - 2 * d, y + 3 };
    }
    else
    {
        points[0] = { x - 3, y - 2 * d }; points[1] = { x, y + d }; points[2] = { x + 3, y - 2 * d };
    }
    const auto pen = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCPenColor(dc, color);
    Polyline(dc, points, ARRAYSIZE(points));
    SelectObject(dc, pen);
}

__declspec(noinline) void Outline(HDC dc, const RECT& rect, COLORREF color)
{
    const auto saved = SetDCBrushColor(dc, color);
    FrameRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    SetDCBrushColor(dc, saved);
}

void PaintScrollChrome(HWND hwnd, HDC target = nullptr)
{
    if (!(GetWindowLongPtrW(hwnd, GWL_STYLE) & (WS_HSCROLL | WS_VSCROLL)) || HighContrast()) return;
    RECT window{};
    GetWindowRect(hwnd, &window);
    const auto dc = target ? target : GetWindowDC(hwnd);
    if (!dc) return;
    for (const LONG id : { OBJID_VSCROLL, OBJID_HSCROLL })
    {
        SCROLLBARINFO info{ sizeof(info) };
        if (!GetScrollBarInfo(hwnd, id, &info) || (info.rgstate[0] & (STATE_SYSTEM_INVISIBLE | STATE_SYSTEM_OFFSCREEN))) continue;
        auto bar = info.rcScrollBar;
        OffsetRect(&bar, -window.left, -window.top);
        if (IsRectEmpty(&bar)) continue;
        FillColor(dc, bar, kCanvas);
        const bool horizontal = id == OBJID_HSCROLL;
        auto first = bar, last = bar, thumb = bar;
        if (horizontal)
        {
            first.right = first.left + info.dxyLineButton;
            last.left = last.right - info.dxyLineButton;
            thumb.left = bar.left + info.xyThumbTop; thumb.right = bar.left + info.xyThumbBottom;
            InflateRect(&thumb, -1, -4);
        }
        else
        {
            first.bottom = first.top + info.dxyLineButton;
            last.top = last.bottom - info.dxyLineButton;
            thumb.top = bar.top + info.xyThumbTop; thumb.bottom = bar.top + info.xyThumbBottom;
            InflateRect(&thumb, -4, -1);
        }
        Chevron(dc, first, horizontal, true, kMuted);
        Chevron(dc, last, horizontal, false, kMuted);
        if (IsRectEmpty(&thumb) || (info.rgstate[3] & (STATE_SYSTEM_INVISIBLE | STATE_SYSTEM_UNAVAILABLE))) continue;
        const auto pen = SelectObject(dc, GetStockObject(NULL_PEN));
        const auto brush = SelectObject(dc, GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc, info.rgstate[3] & STATE_SYSTEM_PRESSED ? kMuted : RGB(143, 159, 173));
        RoundRect(dc, thumb.left, thumb.top, thumb.right, thumb.bottom, 8, 8);
        SelectObject(dc, brush);
        SelectObject(dc, pen);
    }
    if (!target) ReleaseDC(hwnd, dc);
}

struct ScrollDrag
{
    HWND window{};
    int bar{}, grab{};
} scrollDrag;

LRESULT CALLBACK ScrollChromeProc(HWND hwnd, UINT message, WPARAM w_param, LPARAM l_param, UINT_PTR, DWORD_PTR report)
{
    const auto hit = message == WM_SETCURSOR ? LOWORD(l_param) : static_cast<WORD>(w_param);
    const bool begin = message == WM_NCLBUTTONDOWN && (hit == HTVSCROLL || hit == HTHSCROLL) && !HighContrast();
    if (begin || (message == WM_MOUSEMOVE && scrollDrag.window == hwnd))
    {
        const bool horizontal = begin ? hit == HTHSCROLL : scrollDrag.bar == SB_HORZ;
        const int bar = horizontal ? SB_HORZ : SB_VERT;
        SCROLLBARINFO thumb{ sizeof(thumb) };
        if (GetScrollBarInfo(hwnd, horizontal ? OBJID_HSCROLL : OBJID_VSCROLL, &thumb))
        {
            POINT pointer{ GET_X_LPARAM(l_param), GET_Y_LPARAM(l_param) };
            if (!begin) ClientToScreen(hwnd, &pointer);
            const int origin = horizontal ? thumb.rcScrollBar.left : thumb.rcScrollBar.top;
            const int point = (horizontal ? pointer.x : pointer.y) - origin;
            if (begin)
            {
                if (!(thumb.rgstate[3] & (STATE_SYSTEM_UNAVAILABLE | STATE_SYSTEM_INVISIBLE)) &&
                    point >= thumb.xyThumbTop && point < thumb.xyThumbBottom)
                {
                    // Keep Windows out of its native modal thumb tracking loop.
                    SetCapture(hwnd);
                    scrollDrag = { hwnd, bar, point - thumb.xyThumbTop };
                    return 0;
                }
            }
            else
            {
                SCROLLINFO info{ sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS };
                const int travel = (horizontal ? thumb.rcScrollBar.right : thumb.rcScrollBar.bottom) - origin -
                    2 * thumb.dxyLineButton - (thumb.xyThumbBottom - thumb.xyThumbTop);
                if (travel > 0 && GetScrollInfo(hwnd, bar, &info))
                {
                    const auto span = (std::max)(0, info.nMax - info.nMin - (info.nPage ? static_cast<int>(info.nPage) - 1 : 0));
                    const auto pixels = std::clamp(point - thumb.dxyLineButton - scrollDrag.grab, 0, travel);
                    const int pos = info.nMin + static_cast<int>((static_cast<int64_t>(pixels) * span + travel / 2) / travel);
                    const int delta = pos - info.nPos;
                    if (delta && report)
                    {
                        RECT item{};
                        if (horizontal || ListView_GetItemRect(hwnd, 0, &item, LVIR_BOUNDS))
                            ListView_Scroll(hwnd, horizontal ? delta : 0, horizontal ? 0 : delta * (item.bottom - item.top));
                    }
                    else if (delta)
                        SendMessageW(hwnd, horizontal ? WM_HSCROLL : WM_VSCROLL, MAKEWPARAM(SB_THUMBPOSITION, pos), 0);
                }
            }
        }
        if (!begin) return 0;
    }
    if (scrollDrag.window == hwnd && (message == WM_LBUTTONUP || message == WM_CANCELMODE || message == WM_CAPTURECHANGED))
    {
        scrollDrag.window = nullptr;
        if (message != WM_CAPTURECHANGED) ReleaseCapture();
        if (message == WM_LBUTTONUP) return 0;
    }
    if ((message == WM_NCMOUSEMOVE || message == WM_SETCURSOR) && (hit == HTVSCROLL || hit == HTHSCROLL) && !HighContrast())
    {
        // Native hover animation can repaint the scrollbar after the subclass returns.
        if (message == WM_SETCURSOR)
        {
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            return TRUE;
        }
        TRACKMOUSEEVENT leave{ sizeof(leave), TME_LEAVE | TME_NONCLIENT, hwnd };
        TrackMouseEvent(&leave);
        PaintScrollChrome(hwnd);
        return 0;
    }
    const auto result = DefSubclassProc(hwnd, message, w_param, l_param);
    if (message == WM_PRINT && (l_param & PRF_NONCLIENT)) PaintScrollChrome(hwnd, reinterpret_cast<HDC>(w_param));
    if (message == WM_PAINT || message == WM_NCPAINT || message == WM_VSCROLL || message == WM_HSCROLL ||
        message == WM_MOUSELEAVE || message == WM_NCMOUSELEAVE || message == WM_NCACTIVATE || message == WM_TIMER ||
        message == WM_NCLBUTTONDOWN || message == WM_NCMOUSEMOVE || message == WM_MOUSEWHEEL ||
        message == WM_MOUSEHWHEEL || message == WM_KEYDOWN || message == LVM_SCROLL) PaintScrollChrome(hwnd);
    return result;
}

enum InputChrome : DWORD_PTR { PickerChrome, ComboChrome, NumberChrome, SpinChrome, TrackChrome };

void PaintInputChrome(HWND hwnd, HDC dc, InputChrome type)
{
    RECT area{};
    GetClientRect(hwnd, &area);
    const auto focus = GetFocus();
    const bool focused = focus == hwnd || (focus && IsChild(hwnd, focus));
    const auto border = focused ? GetSysColor(COLOR_HIGHLIGHT) : kLine;
    if (type == TrackChrome)
    {
        RECT thumb{};
        SendMessageW(hwnd, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
        const int x = (thumb.left + thumb.right) / 2, y = (thumb.top + thumb.bottom) / 2;
        FillColor(dc, area, GetSysColor(COLOR_BTNFACE));
        FillColor(dc, { 8, y - 1, area.right - 8, y + 2 }, kLine);
        FillColor(dc, { x - 4, y - 6, x + 4, y + 7 }, kMuted);
        if (focused) Outline(dc, area, border);
        return;
    }
    if (type == SpinChrome)
    {
        FillColor(dc, area, kHeader);
        const auto middle = (area.top + area.bottom) / 2;
        Chevron(dc, { area.left, area.top, area.right, middle }, false, true, kMuted);
        Chevron(dc, { area.left, middle, area.right, area.bottom }, false, false, kMuted);
        FillColor(dc, { area.left, middle, area.right, middle + 1 }, kLine);
    }
    else if (type != NumberChrome)
    {
        RECT arrow{};
        if (type == PickerChrome)
        {
            DATETIMEPICKERINFO picker{ sizeof(picker) };
            DateTime_GetDateTimePickerInfo(hwnd, &picker);
            if (!picker.hwndUD && !(picker.stateButton & STATE_SYSTEM_INVISIBLE)) arrow = picker.rcButton;
        }
        else
        {
            COMBOBOXINFO combo{ sizeof(combo) };
            if (GetComboBoxInfo(hwnd, &combo)) arrow = combo.rcButton;
        }
        RECT visible{};
        if (IntersectRect(&visible, &arrow, &area))
        {
            FillColor(dc, visible, kHeader);
            FillColor(dc, { visible.left, visible.top, visible.left + 1, visible.bottom }, kLine);
            Chevron(dc, visible, false, false, kMuted);
        }
    }
    Outline(dc, area, border);
}

LRESULT CALLBACK InputChromeProc(HWND hwnd, UINT message, WPARAM w_param, LPARAM l_param, UINT_PTR, DWORD_PTR raw)
{
    const auto type = static_cast<InputChrome>(raw);
    if (type == NumberChrome)
    {
        const auto result = DefSubclassProc(hwnd, message, w_param, l_param);
        if (message == WM_NCCALCSIZE && l_param)
        {
            // The edit's caret and selection cannot paint into the reserved border.
            auto& client = *reinterpret_cast<RECT*>(l_param);
            if (client.right - client.left > 2 && client.bottom - client.top > 2) InflateRect(&client, -1, -1);
        }
        else if (message == WM_NCPAINT || (message == WM_PRINT && (l_param & PRF_NONCLIENT)))
        {
            const bool print = message == WM_PRINT;
            const auto dc = print ? reinterpret_cast<HDC>(w_param) : GetWindowDC(hwnd);
            if (dc)
            {
                RECT border{};
                GetWindowRect(hwnd, &border);
                OffsetRect(&border, -border.left, -border.top);
                Outline(dc, border, GetFocus() == hwnd ? GetSysColor(COLOR_HIGHLIGHT) :
                    HighContrast() ? GetSysColor(COLOR_WINDOWTEXT) : kLine);
                if (!print) ReleaseDC(hwnd, dc);
            }
        }
        else if (message == WM_SETFOCUS || message == WM_KILLFOCUS)
            RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
        return result;
    }
    if ((message == WM_PAINT || message == WM_PRINTCLIENT) && !HighContrast())
    {
        if (type == SpinChrome || type == TrackChrome)
        {
            PAINTSTRUCT paint{};
            const auto dc = message == WM_PAINT ? BeginPaint(hwnd, &paint) : reinterpret_cast<HDC>(w_param);
            PaintInputChrome(hwnd, dc, type);
            if (message == WM_PAINT) EndPaint(hwnd, &paint);
            return 0;
        }
        const auto result = DefSubclassProc(hwnd, message, w_param, l_param);
        const auto dc = message == WM_PAINT ? GetDC(hwnd) : reinterpret_cast<HDC>(w_param);
        if (dc) PaintInputChrome(hwnd, dc, type);
        if (message == WM_PAINT && dc) ReleaseDC(hwnd, dc);
        return result;
    }
    if (message == WM_SETFOCUS || message == WM_KILLFOCUS) InvalidateRect(hwnd, nullptr, FALSE);
    return DefSubclassProc(hwnd, message, w_param, l_param);
}

void StyleInput(HWND hwnd, InputChrome type)
{
    if (!hwnd) return;
    SetWindowSubclass(hwnd, InputChromeProc, 2, type);
    if (type == NumberChrome)
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    else if (type == ComboChrome)
    {
        COMBOBOXINFO combo{ sizeof(combo) };
        if (GetComboBoxInfo(hwnd, &combo) && combo.hwndList) SetWindowSubclass(combo.hwndList, ScrollChromeProc, 2, 0);
    }
    else if (type == PickerChrome)
    {
        DATETIMEPICKERINFO picker{ sizeof(picker) };
        DateTime_GetDateTimePickerInfo(hwnd, &picker);
        if (picker.hwndUD) StyleInput(picker.hwndUD, SpinChrome);
    }
}

LRESULT CALLBACK CommandHoverProc(HWND hwnd, UINT message, WPARAM w_param, LPARAM l_param, UINT_PTR id, DWORD_PTR hot)
{
    if (message == WM_MOUSEMOVE && !hot)
    {
        TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, hwnd };
        TrackMouseEvent(&track);
        SetWindowSubclass(hwnd, CommandHoverProc, id, 1);
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    else if (message == WM_MOUSELEAVE)
    {
        SetWindowSubclass(hwnd, CommandHoverProc, id, 0);
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    else if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK)
    {
        SendMessageW(GetParent(hwnd), WM_CHANGEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEFOCUS), 0);
    }
    return DefSubclassProc(hwnd, message, w_param, l_param);
}

LRESULT CALLBACK TableHeaderProc(HWND hwnd, UINT message, WPARAM w_param, LPARAM l_param, UINT_PTR, DWORD_PTR)
{
    if (message == WM_NOTIFY && l_param)
    {
        const auto* header = reinterpret_cast<const NMHDR*>(l_param);
        if (header->code == NM_CUSTOMDRAW && header->hwndFrom == ListView_GetHeader(hwnd))
            return SendMessageW(GetParent(hwnd), WM_NOTIFY, w_param, l_param);
    }
    const auto result = DefSubclassProc(hwnd, message, w_param, l_param);
    if (message == WM_HSCROLL || message == LVM_SCROLL)
    {
        const auto compact = GetDlgItem(GetParent(hwnd), kCompactIpListId);
        if (compact && IsWindowVisible(compact)) InvalidateRect(compact, nullptr, TRUE);
    }
    return result;
}

void DrawCommand(const DRAWITEMSTRUCT& item, COLORREF accent, bool high_contrast, bool active, bool primary,
    HFONT font, HFONT symbol_font, wchar_t symbol)
{
    DWORD_PTR hot{};
    GetWindowSubclass(item.hwndItem, CommandHoverProc, 1, &hot);
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
    const bool disabled = (item.itemState & ODS_DISABLED) != 0;
    RECT bounds = item.rcItem;
    const auto background = high_contrast ? GetSysColor(COLOR_WINDOW) : kCanvas;
    FillColor(item.hDC, bounds, background);
    InflateRect(&bounds, -1, -1);
    const auto selected = high_contrast ? GetSysColor(COLOR_HIGHLIGHT) : MixColor(accent, kInk, 68);
    COLORREF surface = high_contrast ? GetSysColor(COLOR_BTNFACE) : kPaper;
    COLORREF ink = high_contrast ? GetSysColor(COLOR_BTNTEXT) : kInk;
    COLORREF edge = high_contrast ? GetSysColor(COLOR_WINDOWTEXT) : kLine;
    if (disabled) ink = GetSysColor(COLOR_GRAYTEXT);
    else if (primary || (high_contrast && (active || pressed)))
    {
        surface = !high_contrast && (hot || pressed) ? MixColor(selected, RGB(0, 0, 0), 13) : selected;
        ink = high_contrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : kPaper;
        edge = surface;
    }
    else if (active || hot || pressed)
    {
        surface = MixColor(surface, selected, pressed ? 22 : active ? 13 : 7);
        edge = active || pressed ? MixColor(kLine, selected, 40) : edge;
    }
    const auto brush = SelectObject(item.hDC, GetStockObject(DC_BRUSH));
    const auto pen = SelectObject(item.hDC, GetStockObject(DC_PEN));
    SetDCBrushColor(item.hDC, surface);
    SetDCPenColor(item.hDC, edge);
    RoundRect(item.hDC, bounds.left, bounds.top, bounds.right, bounds.bottom, 9, 9);
    SelectObject(item.hDC, pen);
    SelectObject(item.hDC, brush);

    wchar_t text[96]{};
    GetWindowTextW(item.hwndItem, text, ARRAYSIZE(text));
    const auto previous = SelectObject(item.hDC, font ? font : GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(item.hDC, TRANSPARENT);
    SetTextColor(item.hDC, ink);
    InflateRect(&bounds, -8, -2);
    if (symbol && symbol_font)
    {
        SIZE size{};
        GetTextExtentPoint32W(item.hDC, text, static_cast<int>(wcslen(text)), &size);
        if (!text[0])
        {
            SelectObject(item.hDC, symbol_font);
            DrawTextW(item.hDC, &symbol, 1, &bounds, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        }
        else if (size.cx + 23 <= bounds.right - bounds.left)
        {
            auto glyph = bounds;
            glyph.left += (bounds.right - bounds.left - size.cx - 22) / 2;
            glyph.right = glyph.left + 16;
            SelectObject(item.hDC, symbol_font);
            DrawTextW(item.hDC, &symbol, 1, &glyph, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
            SelectObject(item.hDC, font ? font : GetStockObject(DEFAULT_GUI_FONT));
            bounds.left = glyph.right + 6;
            bounds.right = bounds.left + size.cx + 1;
        }
    }
    DrawTextW(item.hDC, text, -1, &bounds, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(item.hDC, previous);
    if ((item.itemState & (ODS_FOCUS | ODS_NOFOCUSRECT)) == ODS_FOCUS &&
        !(SendMessageW(item.hwndItem, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS))
    {
        auto focus = item.rcItem;
        InflateRect(&focus, -5, -5);
        DrawFocusRect(item.hDC, &focus);
    }
}

struct LocalizedText
{
    const wchar_t* english;
    const wchar_t* chinese;
};

struct ColumnDefinition
{
    LocalizedText title;
    int format;
};

void AddColumn(HWND list, int index, int width, const wchar_t* title, int format = LVCFMT_LEFT)
{
    LVCOLUMNW column{};
    column.mask = LVCF_FMT | LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    column.fmt = format;
    column.pszText = const_cast<LPWSTR>(title);
    column.cx = width;
    column.iSubItem = index;
    ListView_InsertColumn(list, index, &column);
}

bool IsEnglish(CHistoryTrafficStore::DisplayLanguage language)
{
    return language == CHistoryTrafficStore::DisplayLanguage::English;
}

const wchar_t* GetLocalizedText(CHistoryTrafficStore::DisplayLanguage language, const LocalizedText& text)
{
    return IsEnglish(language) ? text.english : text.chinese;
}

const wchar_t* WidgetNetworkLabel(CHistoryTrafficStore::DisplayLanguage language, bool upload)
{
    return GetLocalizedText(language, upload ? LocalizedText{ L"\u2191 Upload ", L"\u2191 网卡上传 " } :
        LocalizedText{ L"\u2193 Download ", L"\u2193 网卡下载 " });
}

__declspec(noinline) int TextWidth(HDC dc, std::wstring_view text)
{
    SIZE size{};
    GetTextExtentPoint32W(dc, text.data(), static_cast<int>(text.size()), &size);
    return size.cx;
}

void CompositeWidgetPixels(DWORD* pixels, int count, COLORREF ink, COLORREF canvas, unsigned opacity, const DWORD* skin = nullptr)
{
    const auto bgr = [](COLORREF c) { return (c >> 16) | (c & 0xff00) | ((c & 0xff) << 16); };
    const auto foreground = bgr(ink), solid = bgr(canvas);
    for (int i = 0; i < count; ++i)
    {
        const auto mask = ((pixels[i] & 255) + ((pixels[i] >> 8) & 255) + ((pixels[i] >> 16) & 255)) / 3;
        const auto background = (255 - mask) * opacity / 255;
        const auto surface = skin ? skin[i] : solid;
        // Red and blue fit in separate 16-bit lanes until the final division.
        const auto rb = (foreground & 0xff00ff) * mask + (surface & 0xff00ff) * background + 0x800080;
        const auto green = (((foreground >> 8) & 255) * mask + ((surface >> 8) & 255) * background + 127) / 255;
        pixels[i] = ((mask + background) << 24) | ((rb + ((rb >> 8) & 0xff00ff)) >> 8 & 0xff00ff) | (green << 8);
    }
}

const wchar_t* GetLocalizedText(bool english, const LocalizedText& text)
{
    return english ? text.english : text.chinese;
}

const std::wstring& AppearanceKey(const std::wstring& name, const std::wstring& path)
{
    return path.empty() ? name : path;
}

bool IsLocalDrivePath(std::wstring_view path)
{
    if (path.substr(0, 4) == L"\\\\?\\") path.remove_prefix(4);
    if (path.size() < 3 || path[1] != L':' || path[2] != L'\\') return false;
    const wchar_t root[] = { path[0], L':', L'\\', L'\0' };
    const UINT type = GetDriveTypeW(root);
    return type > DRIVE_NO_ROOT_DIR && type != DRIVE_REMOTE;
}

std::vector<DWORD> LoadWidgetBackground(const std::wstring& path, UINT width, UINT height)
{
    constexpr uint64_t max_pixels = 40000000;
    const auto pixels = static_cast<uint64_t>(width) * height;
    if (!pixels || pixels > max_pixels || !IsLocalDrivePath(path)) return {};
    struct Apartment
    {
        HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ~Apartment() { if (SUCCEEDED(result)) CoUninitialize(); }
    } apartment;
    if (FAILED(apartment.result) && apartment.result != RPC_E_CHANGED_MODE) return {};

    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapClipper> clipper;
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> colors;
    UINT source_width{}, source_height{};
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&source_width, &source_height)) ||
        !source_width || !source_height || static_cast<uint64_t>(source_width) * source_height > max_pixels) return {};

    const auto crop_width = std::clamp(static_cast<uint64_t>(source_height) * width / height, uint64_t{1}, static_cast<uint64_t>(source_width));
    const auto crop_height = std::clamp(static_cast<uint64_t>(source_width) * height / width, uint64_t{1}, static_cast<uint64_t>(source_height));
    const WICRect crop{ static_cast<INT>((source_width - crop_width) / 2), static_cast<INT>((source_height - crop_height) / 2),
        static_cast<INT>(crop_width), static_cast<INT>(crop_height) };
    if (FAILED(factory->CreateFormatConverter(&colors)) || FAILED(colors->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA,
            WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) ||
        FAILED(factory->CreateBitmapClipper(&clipper)) || FAILED(clipper->Initialize(colors.Get(), &crop)) ||
        FAILED(factory->CreateBitmapScaler(&scaler)) || FAILED(scaler->Initialize(clipper.Get(), width, height, WICBitmapInterpolationModeFant))) return {};
    std::vector<DWORD> image(static_cast<size_t>(pixels));
    if (FAILED(scaler->CopyPixels(nullptr, width * sizeof(DWORD), static_cast<UINT>(image.size() * sizeof(DWORD)),
        reinterpret_cast<BYTE*>(image.data())))) return {};
    const DWORD canvas = (kCanvas >> 16) | (kCanvas & 0xff00) | ((kCanvas & 255) << 16);
    for (auto& pixel : image)
    {
        // Keep dark ranking text readable on both light and dark pictures.
        const DWORD weight = (pixel >> 24) * 45 / 100;
        DWORD softened{};
        for (int shift = 0; shift < 24; shift += 8)
            softened |= ((((pixel >> shift) & 255) * weight + ((canvas >> shift) & 255) * (255 - weight)) / 255) << shift;
        pixel = softened;
    }
    return image;
}

using ShortcutNames = std::vector<std::pair<std::wstring, std::wstring>>;

void ReadShortcutNames(const std::wstring& folder, IShellLinkW& link, IPersistFile& file,
    ShortcutNames& names, unsigned& remaining, unsigned depth)
{
    WIN32_FIND_DATAW entry{};
    const auto search = FindFirstFileW((folder + L"\\*").c_str(), &entry);
    if (search == INVALID_HANDLE_VALUE) return;
    do
    {
        if (!remaining) break;
        --remaining;
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        const std::wstring name = entry.cFileName;
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            if (depth && name != L"." && name != L"..")
                ReadShortcutNames(folder + L"\\" + name, link, file, names, remaining, depth - 1);
            continue;
        }
        if (name.size() <= 4 || _wcsicmp(name.c_str() + name.size() - 4, L".lnk") != 0 ||
            FAILED(file.Load((folder + L"\\" + name).c_str(), STGM_READ))) continue;

        wchar_t raw[MAX_PATH]{}, path[MAX_PATH]{}, args[2]{};
        // Read the saved target only. Resolution may contact a remote location.
        if (link.GetArguments(args, ARRAYSIZE(args)) != S_OK || *args ||
            link.GetPath(raw, ARRAYSIZE(raw), nullptr, SLGP_RAWPATH) != S_OK) continue;
        const auto length = ExpandEnvironmentStringsW(raw, path, ARRAYSIZE(path));
        if (length > 1 && length <= ARRAYSIZE(path) && IsLocalDrivePath(path))
            names.emplace_back(path, name.substr(0, name.size() - 4));
    } while (FindNextFileW(search, &entry));
    FindClose(search);
}

ShortcutNames LoadShortcutNames()
{
    ShortcutNames names;
    IShellLinkW* link{};
    if (FAILED(CoCreateInstance(__uuidof(ShellLink), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) return names;
    IPersistFile* file{};
    if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file))))
    {
        unsigned remaining = 4096;
        for (const int id : { CSIDL_DESKTOPDIRECTORY, CSIDL_PROGRAMS, CSIDL_COMMON_DESKTOPDIRECTORY, CSIDL_COMMON_PROGRAMS })
        {
            wchar_t folder[MAX_PATH]{};
            if (SUCCEEDED(SHGetFolderPathW(nullptr, id, nullptr, SHGFP_TYPE_CURRENT, folder)) && IsLocalDrivePath(folder))
                ReadShortcutNames(folder, *link, *file, names, remaining, 8);
        }
        file->Release();
    }
    link->Release();
    return names;
}

std::wstring ReadAppDisplayName(const std::wstring& path, const ShortcutNames& shortcuts)
{
    if (!IsLocalDrivePath(path)) return {};
    const auto attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) return {};
    for (const auto& name : shortcuts)
        if (_wcsicmp(name.first.c_str(), path.c_str()) == 0) return name.second;

    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), nullptr);
    if (!size || size > 1024 * 1024) return {};
    std::vector<unsigned char> version(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, version.data())) return {};
    void* translations{};
    UINT bytes{};
    const bool translated = VerQueryValueW(version.data(), L"\\VarFileInfo\\Translation", &translations, &bytes) && bytes >= 4;
    const auto* words = static_cast<const WORD*>(translations);
    for (const auto* field : { L"FileDescription", L"ProductName" })
    {
        const UINT count = translated ? bytes / 4 : 0;
        for (UINT i = 0; i <= count; ++i)
        {
            wchar_t query[64]{};
            wsprintfW(query, L"\\StringFileInfo\\%04x%04x\\%s", i < count ? words[2 * i] : 0x0409,
                i < count ? words[2 * i + 1] : 0x04b0, field);
            void* value{};
            UINT length{};
            if (!VerQueryValueW(version.data(), query, &value, &length) || length <= 1) continue;
            std::wstring name(static_cast<const wchar_t*>(value), (std::min)(length - 1, 160u));
            for (auto& ch : name) if (ch < L' ') ch = L' ';
            const auto first = name.find_first_not_of(L' ');
            if (first != std::wstring::npos) return name.substr(first, name.find_last_not_of(L' ') - first + 1);
        }
    }
    return {};
}

std::vector<std::wstring> BuildRealtimeRow(const CProcNetPlugin::AppTrafficEntry& app, const std::wstring& display_name)
{
    std::vector<std::wstring> columns;
    columns.reserve(3);
    columns.push_back(display_name);
    columns.push_back(Utils::FormatRate(app.rxBytesPerSec));
    columns.push_back(Utils::FormatRate(app.txBytesPerSec));
    return columns;
}

std::vector<std::wstring> BuildTotalRow(const CProcNetPlugin::AppTrafficEntry& app, const std::wstring& display_name)
{
    std::vector<std::wstring> columns;
    columns.reserve(4);
    columns.push_back(display_name);
    columns.push_back(Utils::FormatBytes(app.rxTotalBytes));
    columns.push_back(Utils::FormatBytes(app.txTotalBytes));
    columns.push_back(Utils::FormatBytes(app.rxTotalBytes + app.txTotalBytes));
    return columns;
}

void MoveControlIfPresent(HWND control, int x, int y, int width, int height)
{
    if (!control) return;
    RECT old{};
    GetWindowRect(control, &old);
    MapWindowPoints(nullptr, GetParent(control), reinterpret_cast<POINT*>(&old), 2);
    if (old.left != x || old.top != y || old.right - old.left != width || old.bottom - old.top != height)
        MoveWindow(control, x, y, width, height, TRUE);
}

HWND CreateChildWindow(
    const wchar_t* class_name,
    const wchar_t* text,
    DWORD style,
    int x,
    int y,
    int width,
    int height,
    HWND parent,
    int control_id)
{
    return CreateWindowW(
        class_name,
        text,
        style,
        x,
        y,
        width,
        height,
        parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(control_id)),
        GetModuleHandleW(nullptr),
        nullptr);
}

HWND CreateDateTimePickerControl(HWND parent, int control_id, DWORD style, int x, int y, int width)
{
    const auto picker = CreateWindowExW(
        0,
        DATETIMEPICK_CLASSW,
        L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | style,
        x,
        y,
        width,
        kDateTimePickerHeight,
        parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(control_id)),
        GetModuleHandleW(nullptr),
        nullptr);
    StyleInput(picker, PickerChrome);
    return picker;
}

void SetPickerTimeIfPresent(HWND picker, const SYSTEMTIME& time)
{
    if (picker != nullptr)
    {
        DateTime_SetSystemtime(picker, GDT_VALID, &time);
    }
}

void ApplyDateFromPicker(HWND picker, SYSTEMTIME& target)
{
    if (picker == nullptr)
    {
        return;
    }

    SYSTEMTIME value{};
    DateTime_GetSystemtime(picker, &value);
    target.wYear = value.wYear;
    target.wMonth = value.wMonth;
    target.wDay = value.wDay;
}

void ApplyTimeFromPicker(HWND picker, SYSTEMTIME& target)
{
    if (picker == nullptr)
    {
        return;
    }

    SYSTEMTIME value{};
    DateTime_GetSystemtime(picker, &value);
    target.wHour = value.wHour;
    target.wMinute = value.wMinute;
}

bool IsRangeControlId(UINT_PTR control_id)
{
    return control_id == kStartDatePickerId ||
        control_id == kStartTimePickerId ||
        control_id == kEndDatePickerId ||
        control_id == kEndTimePickerId;
}

bool IsAnonymousPidName(const std::wstring& name)
{
    if (name.size() <= 3 || name.rfind(L"PID", 0) != 0)
    {
        return false;
    }

    for (size_t i = 3; i < name.size(); ++i)
    {
        if (!std::iswdigit(name[i]))
        {
            return false;
        }
    }
    return true;
}

void MoveSystemTimeBackDays(SYSTEMTIME& time, unsigned int days)
{
    FILETIME file_time{};
    if (days == 0 || SystemTimeToFileTime(&time, &file_time) == FALSE)
    {
        return;
    }

    ULARGE_INTEGER value{};
    value.LowPart = file_time.dwLowDateTime;
    value.HighPart = file_time.dwHighDateTime;
    value.QuadPart -= static_cast<ULONGLONG>(days) * 24ULL * 60ULL * 60ULL * 10000000ULL;
    file_time.dwLowDateTime = value.LowPart;
    file_time.dwHighDateTime = value.HighPart;
    FileTimeToSystemTime(&file_time, &time);
}

const std::array<ColumnDefinition, 4> kRealtimeColumns{ {
    { { L" ", L" " }, LVCFMT_CENTER },
    { { L"Program", L"程序" }, LVCFMT_CENTER },
    { { L"Download", L"实时下载" }, LVCFMT_CENTER },
    { { L"Upload", L"实时上传" }, LVCFMT_CENTER },
} };

const std::array<ColumnDefinition, 5> kTotalColumns{ {
    { { L" ", L" " }, LVCFMT_CENTER },
    { { L"Program", L"程序" }, LVCFMT_CENTER },
    { { L"Download", L"下载" }, LVCFMT_CENTER },
    { { L"Upload", L"上传" }, LVCFMT_CENTER },
    { { L"Total", L"总流量" }, LVCFMT_CENTER },
} };

LocalizedText GetWindowTitle(bool realtime_view)
{
    return realtime_view
        ? LocalizedText{ L"Real-Time Traffic", L"实时流量统计" }
        : LocalizedText{ L"Process And Network History", L"进程与网卡流量统计" };
}

LocalizedText GetPauseButtonText(bool refresh_paused)
{
    return refresh_paused
        ? LocalizedText{ L"Resume", L"继续刷新" }
        : LocalizedText{ L"Pause", L"暂停刷新" };
}

std::wstring BuildExportFileName(const CHistoryTrafficStore::DateTimeRange& range)
{
    const bool same_day = range.start.wYear == range.end.wYear &&
        range.start.wMonth == range.end.wMonth &&
        range.start.wDay == range.end.wDay;
    auto name = Utils::FormatDate(range.start);
    if (!same_day) name += L"_" + Utils::FormatDate(range.end);
    return name + L".tsv";
}

struct SummaryTableLayout
{
    int left{}, right{}, top{}, labelWidth{}, rowHeight{}, dataHeight{}, height{};
};

SummaryTableLayout SummaryLayout(RECT area, HDC dc, int line_height, CHistoryTrafficStore::DisplayLanguage language)
{
    const int original_top = area.top;
    InflateRect(&area, -6, -6);
    SIZE network_size{}, process_size{};
    const auto network_label = GetLocalizedText(language, { L"Network", L"网卡" });
    const auto process_label = GetLocalizedText(language, { L"Process", L"进程" });
    GetTextExtentPoint32W(dc, network_label, static_cast<int>(wcslen(network_label)), &network_size);
    GetTextExtentPoint32W(dc, process_label, static_cast<int>(wcslen(process_label)), &process_size);
    const int label_width = (std::max)(network_size.cx, process_size.cx) + 8;
    const int width = area.right - area.left;
    const int half = width / 2, row_height = line_height + 2;
    const int values_left = area.left + label_width;
    const int values_width = area.right - values_left;
    int data_height = line_height + 4;
    // Reserve wrapping space only when the current font needs it for a byte value.
    for (const auto text : { L"1024.00 KB", L"1024.00 MB", L"1024.00 GB", L"1024.00 TB", L"1024.00 PB", L"1024.00 EB" })
    {
        RECT measured{ 0, 0, values_width / 4 - 4, 0 };
        DrawTextW(dc, text, -1, &measured, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        data_height = (std::max)(data_height, static_cast<int>(measured.bottom) + 4);
    }
    for (const auto label : { LocalizedText{ L"Process range total: ", L"进程区间总量: " },
        LocalizedText{ L"Network range total: ", L"网卡区间总量: " }, LocalizedText{ L"All-time total: ", L"累计总量: " } })
    {
        wchar_t text[64];
        const auto caption = GetLocalizedText(language, label);
        const auto length = wcslen(caption);
        std::copy_n(caption, length, text);
        std::copy_n(L"1024.00 MB", 11, text + length);
        RECT measured{ 0, 0, half - 4, 0 };
        DrawTextW(dc, text, -1, &measured, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        data_height = (std::max)(data_height, static_cast<int>(measured.bottom) + 4);
    }
    const int content_height = row_height * 2 + data_height * 4 + kTotalsGap;
    const int group_top = area.top + (std::max)(0, (static_cast<int>(area.bottom - area.top) - content_height) / 2);
    return { area.left, area.right, group_top, label_width, row_height, data_height,
        content_height + static_cast<int>(area.top) - original_top + 6 };
}

struct DetailsDialogData
{
    std::wstring text;
    HFONT font{};
    CHistoryTrafficStore::DisplayLanguage language{};
    const wchar_t* title{};
    const wchar_t* action{};
    size_t selection{};
};

INT_PTR ShowTextDialog(HWND parent, const DetailsDialogData& data);

struct OptionsDialogData
{
    const CProcNetPlugin& plugin;
    CHistoryTrafficStore::DisplayLanguage language;
    CHistoryTrafficStore::DisplayOptions& options;
    std::wstring& adapter;
    CTrafficDetailWindow* preview{};
    std::vector<std::wstring> adapterIds;
    std::wstring skin;
    int wheelDelta{};
};

int ReadTooltipRows(HWND dialog)
{
    wchar_t text[4]{};
    const int length = GetDlgItemTextW(dialog, kOptionsRowsId, text, ARRAYSIZE(text));
    if (length > 2) return 0;
    int rows = 0;
    for (int i = 0; i < length; ++i)
    {
        if (text[i] < L'0' || text[i] > L'9') return 0;
        rows = rows * 10 + text[i] - L'0';
    }
    return rows;
}

LRESULT CALLBACK RowsWheelProc(HWND hwnd, UINT message, WPARAM w_param, LPARAM l_param, UINT_PTR, DWORD_PTR)
{
    if (message == WM_MOUSEWHEEL) return SendMessageW(GetParent(hwnd), message, w_param, l_param);
    return DefSubclassProc(hwnd, message, w_param, l_param);
}

void ShowWidgetOptions(HWND dialog, bool visible)
{
    for (const int id : { kTransparencyLabelId, kTransparencySliderId, kTransparencyValueId,
        kWidgetSkinLabelId, kWidgetSkinNameId, kWidgetSkinBrowseId, kWidgetSkinResetId })
        ShowWindow(GetDlgItem(dialog, id), visible ? SW_SHOW : SW_HIDE);
}

void UpdateWidgetSkinOptions(HWND dialog, const OptionsDialogData& data)
{
    const auto name = data.skin.empty() ? GetLocalizedText(data.language, { L"Default", L"默认" }) :
        data.skin.c_str() + (data.skin.find_last_of(L"\\/") + 1);
    SetDlgItemTextW(dialog, kWidgetSkinNameId, name);
    EnableWindow(GetDlgItem(dialog, kWidgetSkinResetId), !data.skin.empty());
}

void PickWidgetSkin(HWND owner, OptionsDialogData& data)
{
    std::wstring path(32768, L'\0');
    OPENFILENAMEW file{ sizeof(file) };
    file.hwndOwner = owner;
    file.lpstrFilter = GetLocalizedText(data.language, { L"Images (*.png;*.jpg;*.jpeg;*.bmp)\0*.png;*.jpg;*.jpeg;*.bmp\0",
        L"图片 (*.png;*.jpg;*.jpeg;*.bmp)\0*.png;*.jpg;*.jpeg;*.bmp\0" });
    file.lpstrFile = path.data();
    file.nMaxFile = static_cast<DWORD>(path.size());
    file.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&file)) return;
    path.resize(wcslen(path.c_str()));
    const bool loaded = data.preview ? data.preview->PreviewWidgetBackground(path) : !LoadWidgetBackground(path, 1, 1).empty();
    if (!loaded)
    {
        MessageBoxW(owner, GetLocalizedText(data.language, { L"Could not read this image. Choose a supported local image under 40 megapixels.",
            L"无法读取此图片。请选择支持的本地图片，且不超过 4000 万像素。" }),
            GetLocalizedText(data.language, { L"Background image", L"背景图片" }), MB_OK | MB_ICONWARNING);
        return;
    }
    data.skin = std::move(path);
    UpdateWidgetSkinOptions(owner, data);
}

void UpdateTransparencyValue(HWND dialog, CTrafficDetailWindow* preview = nullptr)
{
    const auto value = static_cast<int>(SendDlgItemMessageW(dialog, kTransparencySliderId, TBM_GETPOS, 0, 0));
    auto label = std::to_wstring(value);
    label.push_back(L'%');
    SetDlgItemTextW(dialog, kTransparencyValueId, label.c_str());
    if (preview) preview->PreviewWidgetTransparency(value);
}

INT_PTR CALLBACK OptionsDialogProc(HWND hwnd, UINT message, WPARAM w_param, LPARAM l_param)
{
    constexpr int minimum = CHistoryTrafficStore::kMinTooltipRows;
    constexpr int maximum = CHistoryTrafficStore::kMaxTooltipRows;
    if (message == WM_INITDIALOG)
    {
        auto& data = *reinterpret_cast<OptionsDialogData*>(l_param);
        SetWindowLongPtrW(hwnd, DWLP_USER, l_param);
        const auto localized = [&](const LocalizedText& text) { return GetLocalizedText(data.language, text); };
        const auto add_control = [&](const wchar_t* type, const wchar_t* text, DWORD style, int id, RECT area) {
            MapDialogRect(hwnd, &area);
            const auto control = CreateChildWindow(type, text, WS_CHILD | WS_VISIBLE | style,
                area.left, area.top, area.right - area.left, area.bottom - area.top, hwnd, id);
            SendMessageW(control, WM_SETFONT, SendMessageW(hwnd, WM_GETFONT, 0, 0), FALSE);
            return control;
        };
        SetWindowTextW(hwnd, localized({ L"Plugin Options", L"插件选项" }));
        add_control(L"STATIC", localized({ L"Language", L"语言" }), 0, -1, { 10, 13, 100, 27 });
        add_control(L"STATIC", localized({ L"Network adapter", L"采集网卡" }), 0, -1, { 10, 34, 100, 48 });
        const DWORD combo_style = WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL;
        const auto language = add_control(L"COMBOBOX", L"", combo_style, kOptionsLanguageId, { 105, 10, 238, 138 });
        const auto adapter = add_control(L"COMBOBOX", L"", combo_style, kAdapterComboId, { 105, 31, 238, 160 });
        const auto snapshot = data.plugin.GetNetworkSnapshot();
        auto automatic = std::wstring(localized({ L"Automatic", L"自动选择" }));
        if (!snapshot.activeName.empty() && data.adapter.empty()) automatic += L" (" + snapshot.activeName + L")";
        ComboBox_AddString(adapter, automatic.c_str());
        data.adapterIds.emplace_back();
        int selected = data.adapter.empty() ? 0 : -1;
        for (const auto& item : snapshot.adapters)
        {
            if (item.id == data.adapter) selected = static_cast<int>(data.adapterIds.size());
            data.adapterIds.push_back(item.id);
            ComboBox_AddString(adapter, (item.name + localized(item.connected
                ? LocalizedText{ L" [connected]", L" [已连接]" } : LocalizedText{ L" [disconnected]", L" [未连接]" })).c_str());
        }
        if (selected < 0)
        {
            selected = static_cast<int>(data.adapterIds.size());
            data.adapterIds.push_back(data.adapter);
            ComboBox_AddString(adapter, localized({ L"Selected adapter unavailable", L"已选网卡不可用" }));
        }
        ComboBox_SetCurSel(adapter, selected);
        SendMessageW(adapter, CB_SETDROPPEDWIDTH, 320, 0);
        add_control(L"STATIC", L"", SS_ETCHEDHORZ, -1, { 10, 51, 238, 52 });
        const auto names = add_control(L"BUTTON", localized({ L"Show original process names", L"显示原始进程名" }),
            WS_TABSTOP | BS_AUTOCHECKBOX, kOptionsOriginalNamesId, { 10, 57, 238, 72 });
        Button_SetCheck(names, data.options.originalNames ? BST_CHECKED : BST_UNCHECKED);
        const auto hide = add_control(L"BUTTON", localized({ L"Hide anonymous PIDs", L"隐藏匿名 PID 项" }),
            WS_TABSTOP | BS_AUTOCHECKBOX, kHidePidCheckId, { 10, 74, 238, 89 });
        Button_SetCheck(hide, data.options.hideAnonymousPids ? BST_CHECKED : BST_UNCHECKED);
        StyleInput(adapter, ComboChrome);
        add_control(L"STATIC", localized({ L"Ranking rows (3-20)", L"显示行数（3-20）" }), 0, -1, { 10, 99, 100, 113 });
        const auto rows = add_control(L"EDIT", L"", WS_TABSTOP | ES_NUMBER | ES_MULTILINE | ES_AUTOHSCROLL,
            kOptionsRowsId, { 105, 96, 238, 112 });
        SendMessageW(rows, EM_SETLIMITTEXT, 2, 0);
        const auto spinner = add_control(UPDOWN_CLASSW, L"", UDS_ALIGNRIGHT | UDS_SETBUDDYINT | UDS_ARROWKEYS,
            kOptionsRowsSpinnerId, { 228, 96, 238, 112 });
        SendMessageW(spinner, UDM_SETBUDDY, reinterpret_cast<WPARAM>(rows), 0);
        SendMessageW(spinner, UDM_SETRANGE32, minimum, maximum);
        SendMessageW(spinner, UDM_SETPOS32, 0, data.options.rows);
        const auto font = SendMessageW(language, WM_GETFONT, 0, 0);
        SendMessageW(rows, WM_SETFONT, font, FALSE);
        StyleInput(rows, NumberChrome);
        const auto dc = GetDC(rows);
        const auto saved = SelectObject(dc, reinterpret_cast<HFONT>(font));
        TEXTMETRICW metrics{};
        GetTextMetricsW(dc, &metrics);
        SelectObject(dc, saved);
        ReleaseDC(rows, dc);
        RECT edit_area{};
        GetClientRect(rows, &edit_area);
        edit_area.top = (std::max)(0L, (edit_area.bottom - metrics.tmHeight) / 2);
        edit_area.left = 4;
        edit_area.right -= 4;
        SendMessageW(rows, EM_SETRECTNP, 0, reinterpret_cast<LPARAM>(&edit_area));
        SetWindowSubclass(rows, RowsWheelProc, 1, 0);
        SetWindowSubclass(spinner, RowsWheelProc, 1, 0);
        StyleInput(language, ComboChrome);
        StyleInput(spinner, SpinChrome);
        ComboBox_AddString(language, L"English");
        ComboBox_AddString(language, L"中文");
        ComboBox_AddString(language, localized({ L"Follow TrafficMonitor", L"跟随 TrafficMonitor" }));
        ComboBox_SetCurSel(language, static_cast<int>(data.options.language));
        const auto show = add_control(L"BUTTON", localized({ L"Show hover traffic ranking", L"显示悬浮流量排行" }),
            WS_TABSTOP | BS_AUTOCHECKBOX, kOptionsShowTooltipId, { 10, 117, 238, 132 });
        Button_SetCheck(show, data.options.showTooltip ? BST_CHECKED : BST_UNCHECKED);
        const auto widget = add_control(L"BUTTON", localized({ L"Show traffic widget", L"开启流量小组件" }),
            WS_TABSTOP | BS_AUTOCHECKBOX, kOptionsShowWidgetId, { 10, 134, 238, 149 });
        Button_SetCheck(widget, data.options.showWidget ? BST_CHECKED : BST_UNCHECKED);
        add_control(L"STATIC", localized({ L"Transparency", L"透明度" }), SS_CENTERIMAGE, kTransparencyLabelId, { 19, 150, 100, 169 });
        const auto slider = add_control(TRACKBAR_CLASSW, L"", WS_TABSTOP | TBS_NOTICKS,
            kTransparencySliderId, { 105, 150, 207, 169 });
        add_control(L"STATIC", L"", SS_RIGHT | SS_CENTERIMAGE, kTransparencyValueId, { 210, 150, 238, 169 });
        SendMessageW(slider, TBM_SETRANGEMAX, FALSE, CHistoryTrafficStore::kMaxWidgetTransparency);
        SendMessageW(slider, TBM_SETPOS, TRUE, data.options.widgetTransparency);
        StyleInput(slider, TrackChrome);
        UpdateTransparencyValue(hwnd);
        add_control(L"STATIC", localized({ L"Background image", L"背景图片" }), SS_CENTERIMAGE, kWidgetSkinLabelId, { 19, 173, 100, 192 });
        add_control(L"STATIC", L"", SS_ENDELLIPSIS | SS_CENTERIMAGE | SS_NOPREFIX, kWidgetSkinNameId, { 105, 173, 164, 192 });
        add_control(L"BUTTON", localized({ L"Browse...", L"浏览..." }), WS_TABSTOP, kWidgetSkinBrowseId, { 166, 173, 207, 192 });
        add_control(L"BUTTON", localized({ L"Reset", L"默认" }), WS_TABSTOP, kWidgetSkinResetId, { 210, 173, 238, 192 });
        UpdateWidgetSkinOptions(hwnd, data);
        ShowWidgetOptions(hwnd, data.options.showWidget);
        add_control(L"STATIC", L"", SS_ETCHEDHORZ, -1, { 10, 197, 238, 198 });
        const auto logging = add_control(L"BUTTON", localized({ L"Persistent logging", L"持续日志" }),
            WS_TABSTOP | BS_AUTOCHECKBOX, kOptionsKeepLogsId, { 10, 203, 238, 218 });
        Button_SetCheck(logging, data.options.keepLogs ? BST_CHECKED : BST_UNCHECKED);
        add_control(L"BUTTON", localized({ L"Diagnostics", L"诊断" }), WS_TABSTOP, kDiagnosticsId, { 10, 223, 75, 241 });
        add_control(L"BUTTON", localized({ L"OK", L"确定" }), WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK, { 128, 223, 180, 241 });
        add_control(L"BUTTON", localized({ L"Cancel", L"取消" }), WS_TABSTOP, IDCANCEL, { 186, 223, 238, 241 });
        SendMessageW(hwnd, DM_SETDEFID, IDOK, 0);
        return TRUE;
    }
    auto* data = reinterpret_cast<OptionsDialogData*>(GetWindowLongPtrW(hwnd, DWLP_USER));
    if (message == WM_COMMAND && LOWORD(w_param) == kOptionsShowWidgetId)
    {
        ShowWidgetOptions(hwnd, Button_GetCheck(GetDlgItem(hwnd, kOptionsShowWidgetId)) == BST_CHECKED);
        return TRUE;
    }
    if (message == WM_COMMAND && data)
    {
        if (LOWORD(w_param) == kWidgetSkinBrowseId) { PickWidgetSkin(hwnd, *data); return TRUE; }
        if (LOWORD(w_param) == kWidgetSkinResetId)
        {
            data->skin.clear();
            if (data->preview) data->preview->PreviewWidgetBackground(data->skin);
            UpdateWidgetSkinOptions(hwnd, *data);
            return TRUE;
        }
    }
    if (message == WM_HSCROLL && data && l_param == reinterpret_cast<LPARAM>(GetDlgItem(hwnd, kTransparencySliderId)))
    {
        UpdateTransparencyValue(hwnd, data->preview);
        return TRUE;
    }
    if (message == WM_COMMAND && LOWORD(w_param) == kDiagnosticsId && data)
    {
        ShowTextDialog(hwnd, { data->plugin.BuildDiagnosticsText(data->language),
            reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0)), data->language,
            GetLocalizedText(data->language, { L"Diagnostics", L"诊断" }) });
        return TRUE;
    }
    if (message == WM_MOUSEWHEEL && data)
    {
        const POINT point{ GET_X_LPARAM(l_param), GET_Y_LPARAM(l_param) };
        const auto spinner = GetDlgItem(hwnd, kOptionsRowsSpinnerId);
        RECT edit_area{}, spinner_area{};
        GetWindowRect(GetDlgItem(hwnd, kOptionsRowsId), &edit_area);
        GetWindowRect(spinner, &spinner_area);
        if (PtInRect(&edit_area, point) || PtInRect(&spinner_area, point))
        {
            data->wheelDelta += GET_WHEEL_DELTA_WPARAM(w_param);
            const int steps = data->wheelDelta / WHEEL_DELTA;
            if (steps)
            {
                const int rows = ReadTooltipRows(hwnd);
                SendMessageW(spinner, UDM_SETPOS32, 0, std::clamp((rows ? rows : data->options.rows) + steps, minimum, maximum));
                data->wheelDelta %= WHEEL_DELTA;
            }
            return TRUE;
        }
    }
    if (message == WM_COMMAND && LOWORD(w_param) == IDOK)
    {
        const int language = ComboBox_GetCurSel(GetDlgItem(hwnd, kOptionsLanguageId));
        const int rows = ReadTooltipRows(hwnd);
        if (data && (rows < minimum || rows > maximum))
        {
            MessageBoxW(hwnd, GetLocalizedText(data->language, { L"Enter a whole number from 3 to 20.", L"请输入 3 到 20 之间的整数。" }),
                GetLocalizedText(data->language, { L"Plugin Options", L"插件选项" }), MB_OK | MB_ICONWARNING);
            const auto edit = GetDlgItem(hwnd, kOptionsRowsId);
            SetFocus(edit);
            SendMessageW(edit, EM_SETSEL, 0, -1);
        }
        else if (data && language != CB_ERR)
        {
            data->options = { static_cast<CHistoryTrafficStore::DisplayLanguage>(language), rows,
                Button_GetCheck(GetDlgItem(hwnd, kOptionsOriginalNamesId)) == BST_CHECKED,
                Button_GetCheck(GetDlgItem(hwnd, kOptionsShowTooltipId)) == BST_CHECKED,
                Button_GetCheck(GetDlgItem(hwnd, kOptionsKeepLogsId)) == BST_CHECKED,
                Button_GetCheck(GetDlgItem(hwnd, kHidePidCheckId)) == BST_CHECKED,
                Button_GetCheck(GetDlgItem(hwnd, kOptionsShowWidgetId)) == BST_CHECKED, data->options.widgetTopmost,
                static_cast<int>(SendDlgItemMessageW(hwnd, kTransparencySliderId, TBM_GETPOS, 0, 0)), std::move(data->skin) };
            const int selected = ComboBox_GetCurSel(GetDlgItem(hwnd, kAdapterComboId));
            if (selected >= 0 && static_cast<size_t>(selected) < data->adapterIds.size()) data->adapter = data->adapterIds[selected];
            EndDialog(hwnd, IDOK);
        }
        return TRUE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(w_param) == IDCANCEL))
    {
        EndDialog(hwnd, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

void LayoutDetailsDialog(HWND hwnd)
{
    RECT area{};
    GetClientRect(hwnd, &area);
    MoveControlIfPresent(GetDlgItem(hwnd, kDetailsTextId), 10, 10, area.right - 20, area.bottom - 58);
    MoveControlIfPresent(GetDlgItem(hwnd, IDOK), area.right - 110, area.bottom - 38, 100, 28);
    MoveControlIfPresent(GetDlgItem(hwnd, IDYES), area.right - 290, area.bottom - 38, 170, 28);
}

INT_PTR CALLBACK DetailsDialogProc(HWND hwnd, UINT message, WPARAM w_param, LPARAM l_param)
{
    if (message == WM_INITDIALOG)
    {
        const auto& data = *reinterpret_cast<DetailsDialogData*>(l_param);
        SetWindowTextW(hwnd, data.title);
        const auto edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", data.text.c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
            0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kDetailsTextId)), GetModuleHandleW(nullptr), nullptr);
        SetWindowSubclass(edit, ScrollChromeProc, 2, 0);
        const auto close = CreateChildWindow(L"BUTTON", GetLocalizedText(data.language, { L"Close", L"关闭" }),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 0, 0, 0, hwnd, IDOK);
        SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(data.font), TRUE);
        SendMessageW(close, WM_SETFONT, reinterpret_cast<WPARAM>(data.font), TRUE);
        if (data.action)
        {
            const auto action = CreateChildWindow(L"BUTTON", data.action, WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                0, 0, 0, 0, hwnd, IDYES);
            SendMessageW(action, WM_SETFONT, reinterpret_cast<WPARAM>(data.font), TRUE);
        }
        LayoutDetailsDialog(hwnd);
        SetFocus(edit);
        SendMessageW(edit, EM_SETSEL, 0, static_cast<LPARAM>(data.selection));
        return FALSE;
    }
    if (message == WM_SIZE) { LayoutDetailsDialog(hwnd); return TRUE; }
    if (message == WM_GETMINMAXINFO)
    {
        reinterpret_cast<MINMAXINFO*>(l_param)->ptMinTrackSize = { 400, 260 };
        return TRUE;
    }
    if (message == WM_CTLCOLORSTATIC && reinterpret_cast<HWND>(l_param) == GetDlgItem(hwnd, kDetailsTextId))
    {
        SetTextColor(reinterpret_cast<HDC>(w_param), GetSysColor(COLOR_WINDOWTEXT));
        SetBkColor(reinterpret_cast<HDC>(w_param), GetSysColor(COLOR_WINDOW));
        return reinterpret_cast<INT_PTR>(GetSysColorBrush(COLOR_WINDOW));
    }
    if (message == WM_COMMAND && LOWORD(w_param) == IDYES)
    {
        EndDialog(hwnd, IDYES);
        return TRUE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && (LOWORD(w_param) == IDOK || LOWORD(w_param) == IDCANCEL)))
    {
        EndDialog(hwnd, IDOK);
        return TRUE;
    }
    return FALSE;
}

INT_PTR ShowTextDialog(HWND parent, const DetailsDialogData& data)
{
    struct { DLGTEMPLATE dialog; WORD menu{}, windowClass{}, title{}; } definition{};
    definition.dialog.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | DS_MODALFRAME | DS_CENTER;
    definition.dialog.cx = 340;
    definition.dialog.cy = data.selection ? 123 : 240;
    const auto answer = DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &definition.dialog, parent,
        DetailsDialogProc, reinterpret_cast<LPARAM>(&data));
    return answer != -1 ? answer : MessageBoxW(parent, data.text.c_str(), data.title,
        data.action ? MB_YESNO | MB_DEFBUTTON2 : MB_OK);
}
}

CTrafficDetailWindow::CTrafficDetailWindow(CProcNetPlugin& plugin)
    : m_plugin(plugin),
      m_hwnd(nullptr),
      m_list(nullptr),
      m_toggleViewButton(nullptr),
      m_pauseRefreshButton(nullptr),
      m_startLabel(nullptr),
      m_startDatePicker(nullptr),
      m_startTimePicker(nullptr),
      m_endLabel(nullptr),
      m_endDatePicker(nullptr),
      m_endTimePicker(nullptr),
      m_exportButton(nullptr),
      m_dayRangeButton(nullptr),
      m_weekRangeButton(nullptr),
      m_monthRangeButton(nullptr),
      m_yearRangeButton(nullptr),
      m_summary(nullptr),
      m_smallImageList(nullptr),
      m_viewMode(ViewMode::Realtime),
      m_lastBuiltView(ViewMode::Realtime),
      m_lastBuiltLanguage(CHistoryTrafficStore::DisplayLanguage::English),
      m_refreshPaused(false),
      m_hideAnonymousPidItems(true),
      m_sortColumn(-1),
      m_sortDirection(SortDirection::None),
      m_realtimeColumnWidths{ kAppIconColumnWidth, 340, 160, 160 },
      m_totalColumnWidths{ kAppIconColumnWidth, 310, 140, 140, 140 },
      m_defaultIconIndex(-1)
{
    NONCLIENTMETRICSW metrics{ sizeof(metrics) };
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0))
    {
        m_font = CreateFontIndirectW(&metrics.lfMessageFont);
        metrics.lfMessageFont.lfWeight = FW_SEMIBOLD;
        m_headerFont = CreateFontIndirectW(&metrics.lfMessageFont);
    }
    m_symbolFont = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe MDL2 Assets");
    if (m_font)
    {
        const auto dc = GetDC(nullptr);
        const auto old = SelectObject(dc, m_font);
        TEXTMETRICW text{};
        if (GetTextMetricsW(dc, &text)) m_lineHeight = text.tmHeight;
        SelectObject(dc, old);
        ReleaseDC(nullptr, dc);
    }
}

CTrafficDetailWindow::~CTrafficDetailWindow()
{
    StopIconWorker();
    if (m_widget) DestroyWindow(m_widget);
    if (m_hwnd && IsWindow(m_hwnd)) DestroyWindow(m_hwnd);
    if (m_smallImageList) ImageList_Destroy(m_smallImageList);
    if (m_font) DeleteObject(m_font);
    if (m_headerFont) DeleteObject(m_headerFont);
    if (m_symbolFont) DeleteObject(m_symbolFont);
    if (m_widgetBoldFont) DeleteObject(m_widgetBoldFont);
    if (m_canvasBrush) DeleteObject(m_canvasBrush);
}

void CTrafficDetailWindow::Show(HWND parent)
{
    CreateOrActivate(parent);
}

void CTrafficDetailWindow::RefreshOptions()
{
    if (m_hwnd) PostMessageW(m_hwnd, kOptionsChangedMessage, 0, 0);
}

void CTrafficDetailWindow::PreviewWidgetTransparency(int value)
{
    if (m_widgetTransparency == value || !IsWidgetVisible()) return;
    m_widgetTransparency = value;
    ShowWindow(GetDlgItem(m_widget, kWidgetOpenId), value ? SW_HIDE : SW_SHOWNA);
    SetWidgetPassThrough(value > 50 && (GetWindowLongPtrW(m_widget, GWL_EXSTYLE) & WS_EX_TOPMOST));
    RedrawWindow(m_widget, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
}

bool CTrafficDetailWindow::UpdateWidgetSkin(const std::wstring& path, SIZE size, bool keepPreviousOnError)
{
    if (!keepPreviousOnError && m_widgetSkinPath == path && m_widgetSkinSize.cx == size.cx && m_widgetSkinSize.cy == size.cy)
        return path.empty() || !m_widgetSkin.empty();
    auto image = LoadWidgetBackground(path, size.cx, size.cy);
    const bool valid = path.empty() || !image.empty();
    if (valid || !keepPreviousOnError)
    {
        m_widgetSkin = std::move(image);
        m_widgetSkinPath = path;
        m_widgetSkinSize = size;
    }
    return valid;
}

bool CTrafficDetailWindow::PreviewWidgetBackground(const std::wstring& path, bool keepPreviousOnError)
{
    RECT area{};
    if (!IsWidgetVisible() || !GetClientRect(m_widget, &area))
        return !keepPreviousOnError || path.empty() || !LoadWidgetBackground(path, 1, 1).empty();
    const bool valid = UpdateWidgetSkin(path, { area.right, area.bottom }, keepPreviousOnError);
    if (valid || !keepPreviousOnError) RedrawWindow(m_widget, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
    return valid;
}

void CTrafficDetailWindow::RestoreWidgetPreview(const CHistoryTrafficStore::DisplayOptions& options)
{
    if (m_widgetSkinPath != options.widgetBackground) PreviewWidgetBackground(options.widgetBackground, false);
    PreviewWidgetTransparency(options.widgetTransparency);
}

void CTrafficDetailWindow::SetWidgetVisible(bool visible)
{
    if (!visible)
    {
        if (m_widget)
        {
            KillTimer(m_widget, kRefreshTimerId);
            ShowWindow(m_widget, SW_HIDE);
            SetWidgetPassThrough(false);
        }
        m_widgetSkinPath.clear();
        std::vector<DWORD>().swap(m_widgetSkin);
        return;
    }

    POINT cursor{};
    GetCursorPos(&cursor);
    const auto bounds = m_widget ? RECT{} : m_plugin.GetSavedPlacement(true).normal;
    const POINT saved{ bounds.left, bounds.top };
    const bool has_saved = !IsRectEmpty(&bounds);
    MONITORINFO monitor{ sizeof(monitor) };
    const auto display = m_widget ? MonitorFromWindow(m_widget, MONITOR_DEFAULTTONEAREST) :
        MonitorFromPoint(has_saved ? saved : cursor, MONITOR_DEFAULTTONEAREST);
    if (!GetMonitorInfoW(display, &monitor)) return;
    const auto& work = monitor.rcWork;
    const auto options = m_plugin.GetDisplayOptions();
    m_widgetTransparency = options.widgetTransparency;
    const auto language = GetSelectedLanguage();
    const auto dc = GetDC(nullptr);
    const auto regular = m_font ? m_font : GetStockObject(DEFAULT_GUI_FONT);
    if (!m_widgetBoldFont)
    {
        LOGFONTW style{};
        if (GetObjectW(regular, sizeof(style), &style))
        {
            const int point = MulDiv(1, GetDeviceCaps(dc, LOGPIXELSY), 72);
            style.lfHeight += style.lfHeight < 0 ? -point : point;
            style.lfWeight = FW_BOLD;
            m_widgetBoldFont = CreateFontIndirectW(&style);
        }
    }
    const auto font = SelectObject(dc, m_widgetBoldFont ? m_widgetBoldFont : regular);
    TEXTMETRICW metrics{};
    m_widgetRow = WidgetRowHeight(GetTextMetricsW(dc, &metrics) ? metrics.tmHeight : m_lineHeight);
    const int previous_name_width = TextWidth(dc, L"20. verge-mihomo.exe");
    const int bold_name_width = TextWidth(dc, L"verge-mihomo.exe");
    const int speed_width = TextWidth(dc, L"1024.00 MB/s");
    const int compact_speed = TextWidth(dc, L"999.99 MB/s");
    const int character_width = TextWidth(dc, L"\u6c49");
    const int network_width = TextWidth(dc, WidgetNetworkLabel(language, false));
    SelectObject(dc, regular);
    const int name_width = (std::max)(bold_name_width, TextWidth(dc, L"20. verge-mihomo.exe"));
    SelectObject(dc, font);
    ReleaseDC(nullptr, dc);
    const int row = m_widgetRow;
    m_widgetRateWidth = (std::max)(compact_speed + 2, speed_width + 8 - character_width);
    const int previous_name_lane = (std::max)(previous_name_width + 4, 2 * network_width - 8);
    const int name_lane = previous_name_lane - (previous_name_lane - name_width) / 4;
    const int compact_width = name_lane + 2 * m_widgetRateWidth + 16;
    const int width = (std::min)(static_cast<int>(work.right - work.left),
        (std::max)(compact_width, 2 * (network_width + compact_speed + 12)));
    const int fixed = WidgetFixedHeight(row);
    const int height = (std::min)(static_cast<int>(work.bottom - work.top), options.rows * row + fixed);
    UpdateWidgetSkin(options.widgetBackground, { width, height }, false);
    const auto title = GetLocalizedText(language, { L"Traffic widget", L"流量小组件" });
    if (!m_widget)
    {
        EnsureCommonControlsInitialized();
        WNDCLASSW window{};
        window.lpfnWndProc = WidgetWndProc;
        window.hInstance = GetModuleHandleW(nullptr);
        window.lpszClassName = kWidgetClassName;
        window.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassW(&window);
        const DWORD style = WS_EX_TOOLWINDOW | WS_EX_LAYERED | (options.widgetTopmost ? WS_EX_TOPMOST : 0);
        m_widget = CreateWindowExW(style, kWidgetClassName, title, WS_POPUP | WS_CLIPCHILDREN,
            std::clamp(has_saved ? saved.x : work.right - width - 16, work.left, work.right - width),
            std::clamp(has_saved ? saved.y : work.top + 16, work.top, work.bottom - height), width, height,
            nullptr, nullptr, window.hInstance, this);
        if (!m_widget) return;
    }
    RECT position{};
    GetWindowRect(m_widget, &position);
    m_widgetFirstRow = (std::min)(m_widgetFirstRow, (std::max)(0, options.rows - (height - fixed) / row));
    SetWindowTextW(m_widget, title);
    const auto open = GetDlgItem(m_widget, kWidgetOpenId);
    SetWindowTextIfPresent(open, GetLocalizedText(language, { L"Open traffic details", L"打开主界面" }));
    ShowWindow(open, m_widgetTransparency ? SW_HIDE : SW_SHOWNA);
    const UINT layout = position.right - position.left == width && position.bottom - position.top == height ? SWP_NOSIZE : 0;
    SetWindowPos(m_widget, options.widgetTopmost ? HWND_TOPMOST : HWND_NOTOPMOST,
        std::clamp(position.left, work.left, work.right - width),
        std::clamp(position.top, work.top, work.bottom - height), width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW | layout);
    SetWidgetPassThrough(options.widgetTopmost && m_widgetTransparency > 50);
    SetTimer(m_widget, kRefreshTimerId, 1000, nullptr);
    RedrawWindow(m_widget, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
}

void CTrafficDetailWindow::SetWidgetPassThrough(bool enabled)
{
    if (enabled == (m_widgetBody != nullptr)) return;
    RECT bounds{};
    GetWindowRect(m_widget, &bounds);
    const int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    if (enabled)
    {
        // A separate layered body can pass input across processes without affecting the title.
        const auto body = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
            L"STATIC", L"", WS_POPUP | WS_VISIBLE, bounds.left, bounds.top, width, height,
            m_widget, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!body) return;
        const int split = m_widgetRow + 10;
        if (SetWidgetShape(body, width, height, split, true) && SetWidgetShape(m_widget, width, height, split))
        {
            m_widgetBody = body;
            return;
        }
        DestroyWindow(body);
    }
    else
    {
        DestroyWindow(m_widgetBody);
        m_widgetBody = nullptr;
    }
    SetWidgetShape(m_widget, width, height);
}

void CTrafficDetailWindow::PaintWidget(HDC dc, RECT area)
{
    const auto options = m_plugin.GetDisplayOptions();
    const auto language = GetSelectedLanguage();
    const int row = m_widgetRow, first = 3 * row + 10;
    const int left = 8, right = area.right - left, up = right - m_widgetRateWidth, down = up - m_widgetRateWidth;
    FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    const bool compact = m_widgetTransparency > 50;
    const bool bold = compact && m_widgetBoldFont;
    const auto regular = bold ? m_widgetBoldFont : m_font ? m_font : GetStockObject(DEFAULT_GUI_FONT);
    const auto old = SelectObject(dc, regular);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    const auto text = [&](std::wstring_view label, int x, int y, int end, UINT align) {
        RECT target{ x, y, end, y + row };
        DrawTextW(dc, label.data(), static_cast<int>(label.size()), &target, align | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    };
    if (!bold && m_headerFont) SelectObject(dc, m_headerFont);
    text(GetLocalizedText(language, { L"Traffic widget", L"流量小组件" }), 72, 7, area.right - 72, DT_CENTER);
    text(GetLocalizedText(language, { L"Program", L"程序" }), left, first - row, down, DT_CENTER);
    text(GetLocalizedText(language, { L"Download", L"下载" }), down, first - row, up, DT_CENTER);
    text(GetLocalizedText(language, { L"Upload", L"上传" }), up, first - row, right, DT_CENTER);
    if (m_widgetTransparency != CHistoryTrafficStore::kMaxWidgetTransparency)
        FillColor(dc, { left, first - 1, right, first }, RGB(38, 38, 38));
    SelectObject(dc, regular);
    if (!compact)
    {
        const auto network = m_plugin.GetNetworkSnapshot();
        const int mid = area.right / 2;
        for (bool upload : { false, true })
        {
            const std::wstring_view label = WidgetNetworkLabel(language, upload);
            const auto speed = Utils::FormatRate(upload ? network.txPerSec : network.rxPerSec);
            const int prefix = TextWidth(dc, label), end = upload ? right : mid - 2;
            const int x = upload ? (std::max)(mid + 2, end - prefix - TextWidth(dc, speed)) : left;
            text(label, x, first - 2 * row, x + prefix, DT_LEFT);
            text(speed, x + prefix, first - 2 * row, end, DT_LEFT);
        }
    }
    const auto rates = [&](int y, std::wstring_view rx, std::wstring_view tx) {
        text(rx, down + 1, y, up - 1, DT_CENTER);
        text(tx, up + 1, y, right - 1, DT_CENTER);
    };
    auto apps = m_plugin.BuildAllApps();
    if (!options.originalNames) ApplyTooltipNames(apps, options.rows);
    const int visible = (static_cast<int>(area.bottom) - WidgetFixedHeight(row)) / row;
    const bool clear = m_widgetTransparency == CHistoryTrafficStore::kMaxWidgetTransparency;
    const int rows = clear ? (std::min)(options.rows, static_cast<int>(apps.size())) : options.rows;
    m_widgetFirstRow = (std::min)(m_widgetFirstRow, (std::max)(0, rows - visible));
    const int count = (std::min)(rows - m_widgetFirstRow, visible);
    for (int i = 0; i < count; ++i)
    {
        const int rank = i + m_widgetFirstRow, y = first + i * row;
        const auto* app = static_cast<size_t>(rank) < apps.size() ? &apps[rank] : nullptr;
        int x = left;
        if (!m_widgetTransparency)
        {
            const int number = rank + 1;
            const wchar_t digits[]{ static_cast<wchar_t>(L'0' + number / 10), static_cast<wchar_t>(L'0' + number % 10), L'.', L' ' };
            const int start = number < 10 ? 1 : 0;
            const std::wstring_view rank_label(digits + start, 4 - start);
            x += TextWidth(dc, rank_label);
            text(rank_label, left, y, x, DT_LEFT);
        }
        text(app ? std::wstring_view(app->exeName) : std::wstring_view(L"\u2014"), x, y, down, DT_LEFT);
        if (app) rates(y, Utils::FormatRate(app->rxBytesPerSec), Utils::FormatRate(app->txBytesPerSec));
        else rates(y, L"\u2014", L"\u2014");
    }
    const bool pinned = (GetWindowLongPtrW(m_widget, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    for (const int id : kWidgetControls)
    {
        const auto control = GetDlgItem(m_widget, id);
        if (!IsWindowVisible(control)) continue;
        RECT button{};
        GetWindowRect(control, &button);
        MapWindowPoints(nullptr, m_widget, reinterpret_cast<POINT*>(&button), 2);
        const bool open = id == kWidgetOpenId, pin = id == kWidgetPinId, settings = id == kWidgetOptionsId;
        const wchar_t glyph[]{ pin ? (pinned ? L'\ue718' : L'\ue77a') : settings ? L'\ue713' :
            id == kWidgetTransparencyId ? (m_widgetTransparency ? L'\u25cb' : L'\u25d0') : L'\u00d7', L'\0' };
        const auto label = open ? GetLocalizedText(language, { L"Open traffic details", L"打开主界面" }) : glyph;
        SelectObject(dc, (pin || settings) && m_symbolFont ? m_symbolFont : regular);
        DWORD_PTR hot{};
        GetWindowSubclass(control, CommandHoverProc, 1, &hot);
        const bool keyboard_focus = GetFocus() == control && !(SendMessageW(control, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS);
        if (open)
            FillColor(dc, button, hot || keyboard_focus ? RGB(44, 44, 44) : RGB(32, 32, 32));
        else if (hot || keyboard_focus)
            FillColor(dc, button, RGB(24, 24, 24));
        DrawTextW(dc, label, -1, &button, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    SelectObject(dc, old);
}

bool CTrafficDetailWindow::PresentWidget()
{
    RECT area{};
    if (!GetClientRect(m_widget, &area) || IsRectEmpty(&area)) return false;
    const auto dc = CreateCompatibleDC(nullptr);
    if (!dc) return false;
    bool displayed = false;
    BITMAPINFO bitmap{};
    bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmap.bmiHeader.biWidth = area.right;
    bitmap.bmiHeader.biHeight = -area.bottom;
    bitmap.bmiHeader.biPlanes = 1;
    bitmap.bmiHeader.biBitCount = 32;
    void* data{};
    if (const auto surface = CreateDIBSection(dc, &bitmap, DIB_RGB_COLORS, &data, nullptr, 0))
    {
        const auto saved = SelectObject(dc, surface);
        PaintWidget(dc, area);
        GdiFlush();
        auto* pixels = static_cast<DWORD*>(data);
        const bool contrast = HighContrast();
        // Win32 treats zero-alpha pixels as click-through; retain an imperceptible hit surface.
        const unsigned opacity = (std::max)(1, 255 - (contrast ? 0 : m_widgetTransparency * 255 / 100));
        const auto skin = !contrast && m_widgetTransparency < 100 && m_widgetSkinSize.cx == area.right &&
            m_widgetSkinSize.cy == area.bottom && !m_widgetSkin.empty() ? m_widgetSkin.data() : nullptr;
        CompositeWidgetPixels(pixels, area.right * area.bottom, contrast ? GetSysColor(COLOR_WINDOWTEXT) : kInk,
            contrast ? GetSysColor(COLOR_WINDOW) : kCanvas, opacity, skin);
        SIZE size{ area.right, area.bottom };
        POINT source{};
        BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        displayed = UpdateLayeredWindow(m_widget, nullptr, nullptr, &size, dc, &source, 0, &blend, ULW_ALPHA) != FALSE;
        if (m_widgetBody && !UpdateLayeredWindow(m_widgetBody, nullptr, nullptr, &size, dc, &source, 0, &blend, ULW_ALPHA))
            SetWidgetPassThrough(false);
        SelectObject(dc, saved);
        DeleteObject(surface);
    }
    DeleteDC(dc);
    return displayed;
}

LRESULT CALLBACK CTrafficDetailWindow::WidgetWndProc(HWND hwnd, UINT message, WPARAM w_param, LPARAM l_param)
{
    if (message == WM_NCCREATE)
    {
        const auto data = reinterpret_cast<CREATESTRUCTW*>(l_param);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(data->lpCreateParams));
    }
    auto* view = reinterpret_cast<CTrafficDetailWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!view) return DefWindowProcW(hwnd, message, w_param, l_param);
    const int row = view->m_widgetRow;
    switch (message)
    {
    case WM_CREATE:
    {
        const auto tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP,
            0, 0, 0, 0, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        const auto language = view->GetSelectedLanguage();
        TOOLINFOW tool{ TTTOOLINFOW_V2_SIZE, TTF_IDISHWND | TTF_SUBCLASS, hwnd };
        for (const int id : kWidgetControls)
        {
            const auto child = CreateChildWindow(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0, hwnd, id);
            SetWindowSubclass(child, CommandHoverProc, 1, 0);
            if (id == kWidgetOpenId) break;
            tool.uId = reinterpret_cast<UINT_PTR>(child);
            tool.lpszText = const_cast<wchar_t*>(GetLocalizedText(language, id == kWidgetPinId ? LocalizedText{ L"Always on top", L"置顶" } :
                id == kWidgetOptionsId ? LocalizedText{ L"Options", L"选项" } :
                id == kWidgetCloseId ? LocalizedText{ L"Close", L"关闭" } : LocalizedText{ L"Transparency", L"透明模式" }));
            SetWindowTextW(child, tool.lpszText);
            SendMessageW(tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        }
        return 0;
    }
    case WM_SIZE:
    {
        const int width = LOWORD(l_param), height = HIWORD(l_param);
        const int split = view->m_widgetBody ? row + 10 : 0;
        SetWidgetShape(hwnd, width, height, split);
        if (split) SetWidgetShape(view->m_widgetBody, width, height, split, true);
        MoveControlIfPresent(GetDlgItem(hwnd, kWidgetPinId), 8, 4, 34, row + 6);
        MoveControlIfPresent(GetDlgItem(hwnd, kWidgetOptionsId), 42, 4, 28, row + 6);
        MoveControlIfPresent(GetDlgItem(hwnd, kWidgetTransparencyId), width - 67, 4, 28, row + 6);
        MoveControlIfPresent(GetDlgItem(hwnd, kWidgetCloseId), width - 35, 4, 28, row + 6);
        MoveControlIfPresent(GetDlgItem(hwnd, kWidgetOpenId), (width - 164) / 2, height - row - 14, 164, row + 6);
        return 0;
    }
    case WM_MOVE:
        if (view->m_widgetBody) SetWindowPos(view->m_widgetBody, nullptr, GET_X_LPARAM(l_param), GET_Y_LPARAM(l_param),
            0, 0, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSIZE);
        return 0;
    case WM_NCHITTEST:
    {
        const auto hit = DefWindowProcW(hwnd, message, w_param, l_param);
        if (hit != HTCLIENT) return hit;
        POINT point{ GET_X_LPARAM(l_param), GET_Y_LPARAM(l_param) };
        ScreenToClient(hwnd, &point);
        return point.y < row + 10 && ChildWindowFromPointEx(hwnd, point, CWP_SKIPINVISIBLE) == hwnd
            ? HTCAPTION : HTCLIENT;
    }
    case WM_ERASEBKGND:
        return TRUE;
    case WM_EXITSIZEMOVE:
    {
        CHistoryTrafficStore::WindowPlacement placement{};
        if (GetWindowRect(hwnd, &placement.normal)) view->m_plugin.SetSavedPlacement(true, placement);
        return 0;
    }
    case WM_PAINT:
        ValidateRect(hwnd, nullptr);
        view->PresentWidget();
        return 0;
    case WM_DRAWITEM:
        InvalidateRect(hwnd, nullptr, FALSE);
        return TRUE;
    case WM_TIMER:
        if (w_param == kRefreshTimerId) InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_MOUSEWHEEL:
    {
        RECT area{};
        GetClientRect(hwnd, &area);
        const int max_first = (std::max)(0, view->m_plugin.GetDisplayOptions().rows -
            (static_cast<int>(area.bottom) - WidgetFixedHeight(row)) / row);
        view->m_widgetFirstRow = std::clamp(view->m_widgetFirstRow - GET_WHEEL_DELTA_WPARAM(w_param) / WHEEL_DELTA, 0, max_first);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_COMMAND:
        if (HIWORD(w_param) != BN_CLICKED) break;
        if (LOWORD(w_param) == kWidgetOpenId) { view->Show(nullptr); return 0; }
        if (LOWORD(w_param) == kWidgetOptionsId) { view->m_plugin.ShowOptionsDialog(hwnd); return 0; }
        if (LOWORD(w_param) != kWidgetCloseId && LOWORD(w_param) != kWidgetPinId && LOWORD(w_param) != kWidgetTransparencyId) break;
        [[fallthrough]];
    case WM_CLOSE:
    {
        const int id = message == WM_CLOSE ? kWidgetCloseId : LOWORD(w_param);
        const auto options = view->m_plugin.GetDisplayOptions();
        view->m_plugin.SaveWidgetOptions(id != kWidgetCloseId, options.widgetTopmost != (id == kWidgetPinId), hwnd,
            id != kWidgetTransparencyId ? -1 : view->m_widgetTransparency ? 0 : CHistoryTrafficStore::kMaxWidgetTransparency);
        return 0;
    }
    case WM_DESTROY:
        view->m_widget = nullptr;
        view->m_widgetBody = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, message, w_param, l_param);
}

bool CTrafficDetailWindow::EditOptions(HWND parent, const CProcNetPlugin& plugin,
    CHistoryTrafficStore::DisplayLanguage language, CHistoryTrafficStore::DisplayOptions& options,
    std::wstring& adapter, CTrafficDetailWindow* preview)
{
    const INITCOMMONCONTROLSEX controls{ sizeof(controls), ICC_UPDOWN_CLASS | ICC_BAR_CLASSES };
    InitCommonControlsEx(&controls);
    OptionsDialogData data{ plugin, language, options, adapter, preview, {}, options.widgetBackground };
    struct alignas(DWORD)
    {
        DLGTEMPLATE dialog{};
        WORD menu{}, windowClass{}, title{}, pointSize{ 9 };
        wchar_t font[13]{ L"Segoe UI" };
    } definition;
    definition.dialog.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER | DS_SETFONT;
    definition.dialog.cx = 248;
    definition.dialog.cy = 251;
    if (DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &definition.dialog, parent,
        OptionsDialogProc, reinterpret_cast<LPARAM>(&data)) == IDOK) return true;
    if (preview) preview->RestoreWidgetPreview(options);
    return false;
}

void CTrafficDetailWindow::EnsureWindowClassRegistered()
{
    static bool registered = false;
    if (registered)
    {
        return;
    }

    WNDCLASSW window_class{};
    window_class.lpfnWndProc = &CTrafficDetailWindow::StaticWndProc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = kWindowClassName;
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    RegisterClassW(&window_class);
    registered = true;
}

void CTrafficDetailWindow::EnsureCommonControlsInitialized()
{
    static bool initialized = false;
    if (initialized)
    {
        return;
    }

    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_DATE_CLASSES;
    InitCommonControlsEx(&icc);
    initialized = true;
}

void CTrafficDetailWindow::EnsureImageList()
{
    if (m_smallImageList) return;
    m_smallImageList = ImageList_Create(kAppIconSize, kAppIconSize, ILC_COLOR32 | ILC_MASK, 16, 16);
    m_defaultIconIndex = AddIconToImageList(LoadDefaultExeIcon());
}

void CTrafficDetailWindow::CreateOrActivate(HWND parent)
{
    EnsureWindowClassRegistered();
    EnsureCommonControlsInitialized();

    const bool existing = m_hwnd && IsWindow(m_hwnd);
    if (!existing)
    {
        m_hwnd = CreateWindowExW(kDetailWindowExStyle, kWindowClassName, L"实时流量统计", kDetailWindowStyle,
            CW_USEDEFAULT, CW_USEDEFAULT, 900, 740, parent, nullptr, GetModuleHandleW(nullptr), this);
        if (!m_hwnd) return;
    }
    const int show = m_detailMaximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
    ShowWindow(m_hwnd, show);
    // The first ShowWindow can inherit a hidden startup state from the host.
    if (!IsWindowVisible(m_hwnd)) ShowWindow(m_hwnd, show);
    if (!existing) return;
    SetForegroundWindow(m_hwnd);
    ApplyAppearance();
    RefreshView();
}

__declspec(noinline) void CTrafficDetailWindow::SaveDetailPlacement() const
{
    WINDOWPLACEMENT placement{ sizeof(placement) };
    if (!GetWindowPlacement(m_hwnd, &placement)) return;
    CHistoryTrafficStore::WindowPlacement settings{ placement.rcNormalPosition, 0, m_followQuickRangeId };
    if (m_viewMode == ViewMode::Total) settings.flags |= LayoutTotal;
    if (m_totalSummaryExpanded) settings.flags |= LayoutSummary;
    if (m_totalRangeInitialized)
    {
        settings.flags |= LayoutRange;
        if (!m_totalRefreshPaused) settings.flags |= LayoutFollow;
    }
    if (m_refreshPaused && !m_ipAutoPaused) settings.flags |= LayoutPause;
    if (m_detailMaximized) settings.flags |= LayoutMaximized;
    m_plugin.SetSavedPlacement(false, settings);
}

void CTrafficDetailWindow::CreateChildControls(HWND hwnd)
{
    const auto command = [hwnd](int id) {
        const auto button = CreateChildWindow(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 0, 0, hwnd, id);
        SetWindowSubclass(button, CommandHoverProc, 1, 0);
        return button;
    };
    m_liveViewButton = command(kLiveViewButtonId);
    m_toggleViewButton = command(kToggleViewButtonId);
    m_optionsButton = command(kOptionsButtonId);
    m_pauseRefreshButton = command(kPauseRefreshButtonId);
    m_startLabel = CreateChildWindow(L"STATIC", L"", WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd, kStartLabelId);
    m_startDatePicker = CreateDateTimePickerControl(hwnd, kStartDatePickerId, DTS_SHORTDATECENTURYFORMAT, 0, 0, kRangeDateWidth);
    m_startTimePicker = CreateDateTimePickerControl(hwnd, kStartTimePickerId, DTS_TIMEFORMAT | DTS_UPDOWN, 0, 0, kRangeTimeWidth);
    m_endLabel = CreateChildWindow(L"STATIC", L"", WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd, kEndLabelId);
    m_endDatePicker = CreateDateTimePickerControl(hwnd, kEndDatePickerId, DTS_SHORTDATECENTURYFORMAT, 0, 0, kRangeDateWidth);
    m_endTimePicker = CreateDateTimePickerControl(hwnd, kEndTimePickerId, DTS_TIMEFORMAT | DTS_UPDOWN, 0, 0, kRangeTimeWidth);
    m_dayRangeButton = command(kDayRangeButtonId);
    m_weekRangeButton = command(kWeekRangeButtonId);
    m_monthRangeButton = command(kMonthRangeButtonId);
    m_yearRangeButton = command(kYearRangeButtonId);

    m_list = CreateWindowExW(0, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_OWNERDRAWFIXED,
        kMargin, kTopAreaHeight, 860, kListInitialHeight, hwnd,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kListId)), GetModuleHandleW(nullptr), nullptr);
    ListView_SetExtendedListViewStyle(m_list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_HEADERDRAGDROP);
    SetWindowSubclass(m_list, TableHeaderProc, 1, 0);
    SetWindowSubclass(m_list, ScrollChromeProc, 2, 1);
    EnsureImageList();
    ListView_SetImageList(m_list, m_smallImageList, LVSIL_SMALL);
    m_detailsButton = command(kDetailsId);
    m_exportButton = command(kExportButtonId);
    m_summaryToggle = command(kSummaryToggleId);

    m_summary = CreateWindowExW(0, L"STATIC", L"",
        WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | SS_OWNERDRAW,
        kMargin, 450, 280, kSummaryHeight, hwnd,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kSummaryId)), GetModuleHandleW(nullptr), nullptr);
    static const auto rich_edit = LoadLibraryExW(L"Msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    m_summaryContent = CreateWindowExW(0, rich_edit ? MSFTEDIT_CLASS : L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_MULTILINE | ES_READONLY,
        6, 6, 268, kSummaryHeight - 12, m_summary,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kSummaryTextId)), GetModuleHandleW(nullptr), nullptr);
    SetWindowSubclass(m_summaryContent, SummarySubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
    SendMessageW(m_summaryContent, EM_SETEDITSTYLE, SES_HIDEGRIDLINES, SES_HIDEGRIDLINES);
    SetWindowPos(m_summaryToggle, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    ApplyCurrentRangeToControls();
    ApplyRangeControls();
    SetAllControlFonts();
}

void CTrafficDetailWindow::SetAllControlFonts() const
{
    const auto font = reinterpret_cast<WPARAM>(m_font ? m_font : reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT)));
    const HWND controls[] = {
        m_toggleViewButton, m_liveViewButton, m_optionsButton, m_pauseRefreshButton,
        m_startLabel, m_startDatePicker, m_startTimePicker, m_endLabel, m_endDatePicker,
        m_endTimePicker, m_exportButton, m_dayRangeButton, m_weekRangeButton,
        m_monthRangeButton, m_yearRangeButton, m_list, m_summary,
        m_detailsButton, m_summaryToggle, m_summaryContent
    };

    for (HWND control : controls)
    {
        if (control != nullptr)
        {
            SendMessageW(control, WM_SETFONT, font, TRUE);
        }
    }
    if (m_list) SendMessageW(ListView_GetHeader(m_list), WM_SETFONT, reinterpret_cast<WPARAM>(m_headerFont), TRUE);
}

void CTrafficDetailWindow::ApplyAppearance()
{
    m_highContrast = HighContrast();
    m_accent = m_plugin.GetUiAccent();
    const auto canvas = m_highContrast ? GetSysColor(COLOR_WINDOW) : kCanvas;
    const auto surface = m_highContrast ? GetSysColor(COLOR_WINDOW) : kPaper;
    if (m_canvasBrush) DeleteObject(m_canvasBrush);
    m_canvasBrush = CreateSolidBrush(canvas);
    if (m_list)
    {
        SetWindowTheme(m_list, m_highContrast ? nullptr : L"", nullptr);
        ListView_SetBkColor(m_list, surface);
        ListView_SetTextBkColor(m_list, surface);
        ListView_SetTextColor(m_list, m_highContrast ? GetSysColor(COLOR_WINDOWTEXT) : kInk);
    }
    if (m_summaryContent) SendMessageW(m_summaryContent, EM_SETBKGNDCOLOR, 0, canvas);
    RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

LRESULT CTrafficDetailWindow::DrawTable(NMHDR* header) const
{
    if (m_highContrast) return CDRF_DODEFAULT;
    auto& draw = *reinterpret_cast<NMCUSTOMDRAW*>(header);
    if (draw.dwDrawStage == CDDS_PREPAINT)
    {
        FillColor(draw.hdc, draw.rc, kHeader);
        return CDRF_NOTIFYITEMDRAW;
    }
    if (draw.dwDrawStage != CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
    const int index = static_cast<int>(draw.dwItemSpec);
    auto bounds = draw.rc;
    const bool sorted = index > 0 && index == m_sortColumn;
    FillColor(draw.hdc, bounds, sorted || (draw.uItemState & CDIS_HOT) ? MixColor(kHeader, m_accent, 9) : kHeader);
    FillColor(draw.hdc, { bounds.left, bounds.bottom - 1, bounds.right, bounds.bottom }, sorted ? m_accent : kLine);
    if (index > 0) FillColor(draw.hdc, { bounds.right - 1, bounds.top + 4, bounds.right, bounds.bottom - 4 }, kLine);
    wchar_t title[96]{};
    HDITEMW column{};
    column.mask = HDI_TEXT | HDI_FORMAT;
    column.pszText = title;
    column.cchTextMax = ARRAYSIZE(title);
    Header_GetItem(header->hwndFrom, index, &column);
    const auto font = SelectObject(draw.hdc, m_headerFont ? m_headerFont : GetStockObject(DEFAULT_GUI_FONT));
    SetTextColor(draw.hdc, sorted ? kInk : kMuted);
    SetBkMode(draw.hdc, TRANSPARENT);
    InflateRect(&bounds, -7, 0);
    DrawTextW(draw.hdc, title, -1, &bounds, DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX |
        DT_CENTER);
    SelectObject(draw.hdc, font);
    return CDRF_SKIPDEFAULT;
}

void CTrafficDetailWindow::DrawProgramRow(const DRAWITEMSTRUCT& item) const
{
    if (!m_list || item.itemID == static_cast<UINT>(-1)) return;
    const int row_index = static_cast<int>(item.itemID);
    const bool selected = (item.itemState & ODS_SELECTED) != 0;
    const bool child = item.itemID < m_rowIconKeys.size() && m_rowIconKeys[item.itemID].empty();
    RECT row = item.rcItem, client{};
    const auto body = item.hwndItem ? item.hwndItem : m_list;
    GetClientRect(body, &client);
    row.left = client.left;
    row.right = client.right;
    const auto surface = m_highContrast ? GetSysColor(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW) :
        selected ? MixColor(kPaper, m_accent, 17) : child ? kHeader : kPaper;
    const auto ink = m_highContrast ? GetSysColor(selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT) :
        child ? kMuted : kInk;
    const auto dc = item.hDC;
    FillColor(dc, row, surface);
    FillColor(dc, { row.left, row.bottom - 1, row.right, row.bottom }, m_highContrast ? GetSysColor(COLOR_WINDOWTEXT) : kLine);
    const auto previous = SelectObject(dc, m_font ? m_font : GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, ink);
    const auto header = ListView_GetHeader(m_list);
    const int count = Header_GetItemCount(header);
    for (int column = 0; column < count; ++column)
    {
        RECT bounds{};
        if (!Header_GetItemRect(header, column, &bounds)) continue;
        MapWindowPoints(header, body, reinterpret_cast<POINT*>(&bounds), 2);
        if (bounds.left >= row.right || bounds.right <= row.left) continue;
        bounds.top = row.top; bounds.bottom = row.bottom - 1;
        bounds.left += 7; bounds.right -= 7;
        if (column == 0)
        {
            const int left = bounds.left - 7;
            if (item.itemID < m_rowAppIds.size() && !m_rowAppIds[item.itemID].empty())
            {
                const bool open = m_rowAppIds[item.itemID] == m_expandedApp;
                Chevron(dc, { left, row.top, left + kExpansionHitWidth, row.bottom }, !open, false, ink);
            }
            bounds.left = left + kExpansionHitWidth + 3;
            LVITEMW program{};
            program.mask = LVIF_IMAGE;
            program.iItem = row_index;
            if (ListView_GetItem(m_list, &program) && program.iImage >= 0)
            {
                const int saved = SaveDC(dc);
                if (saved) IntersectClipRect(dc, bounds.left, bounds.top, bounds.right + 5, bounds.bottom);
                ImageList_Draw(m_smallImageList, program.iImage, dc, bounds.left,
                    row.top + (row.bottom - row.top - kAppIconSize) / 2, ILD_TRANSPARENT);
                if (saved) RestoreDC(dc, saved);
            }
            continue;
        }
        if (bounds.right <= bounds.left) continue;
        wchar_t text[512]{};
        ListView_GetItemText(m_list, row_index, column, text, ARRAYSIZE(text));
        DrawTextW(dc, text, -1, &bounds, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS | DT_CENTER);
    }
    SelectObject(dc, previous);
    if (item.itemState & ODS_FOCUS)
    {
        InflateRect(&row, -2, -2);
        DrawFocusRect(dc, &row);
    }
}

void CTrafficDetailWindow::RefreshView(bool updateControlText)
{
    if (m_list == nullptr)
    {
        return;
    }

    const int top_index = ListView_GetTopIndex(m_list);
    const int selected_index = ListView_GetNextItem(m_list, -1, LVNI_SELECTED);

    RECT top_item_rect{};
    bool has_top_rect = false;
    if (top_index >= 0)
    {
        has_top_rect = ListView_GetItemRect(m_list, top_index, &top_item_rect, LVIR_BOUNDS) != FALSE;
    }

    SendMessageW(m_list, WM_SETREDRAW, FALSE, 0);

    const auto options = m_plugin.GetDisplayOptions();
    m_originalNames = options.originalNames;
    m_hideAnonymousPidItems = options.hideAnonymousPids;
    const auto language = GetSelectedLanguage();
    if (updateControlText || language != m_lastBuiltLanguage)
    {
        ApplyLanguageTexts(language);
        UpdateWindowTitle();
        UpdateButtonText();
    }
    EnsureColumnsForCurrentView(language);
    UpdateViewSpecificControls();

    const int item_count = ListView_GetItemCount(m_list);
    if (selected_index >= 0 && selected_index < item_count)
    {
        ListView_SetItemState(m_list, selected_index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }

    if (top_index >= 0 && top_index < item_count)
    {
        ListView_EnsureVisible(m_list, top_index, FALSE);

        if (has_top_rect)
        {
            RECT restored_top_item_rect{};
            if (ListView_GetItemRect(m_list, top_index, &restored_top_item_rect, LVIR_BOUNDS) != FALSE)
            {
                const int delta_y = restored_top_item_rect.top - top_item_rect.top;
                if (delta_y != 0)
                {
                    ListView_Scroll(m_list, 0, delta_y);
                }
            }
        }
    }

    SendMessageW(m_list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(m_list, nullptr, TRUE);
    UpdateWindow(m_list);

    RECT rect{};
    GetClientRect(m_hwnd, &rect);
    ResizeChildren(rect.right - rect.left, rect.bottom - rect.top);
}

void CTrafficDetailWindow::ToggleView()
{
    SaveCurrentColumnWidths();
    if (m_ipAutoPaused) m_refreshPaused = m_ipAutoPaused = false;
    m_expandedApp.clear();
    m_liveFrameValid = false;
    m_liveFrame.clear();
    m_liveRemotes.reset();
    m_viewMode = (m_viewMode == ViewMode::Realtime) ? ViewMode::Total : ViewMode::Realtime;
    if (m_viewMode == ViewMode::Total) RestoreTotalRange();
    m_sortColumn = -1;
    m_sortDirection = SortDirection::None;
    RefreshView();
}

void CTrafficDetailWindow::ToggleRefreshPaused()
{
    if (m_viewMode == ViewMode::Total)
    {
        m_totalRefreshPaused = !m_totalRefreshPaused;
        UpdateFollowRange();
        RefreshView();
        return;
    }
    m_ipAutoPaused = false;
    m_refreshPaused = !m_refreshPaused;
    if (m_refreshPaused) UpdateButtonText();
    else RefreshView();
}

bool CTrafficDetailWindow::IsRefreshPaused() const
{
    return m_viewMode == ViewMode::Total ? m_totalRefreshPaused : m_refreshPaused;
}

void CTrafficDetailWindow::ExportSelectedRange()
{
    const auto language = GetSelectedLanguage();
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) return;
    AppendMenuW(menu, MF_STRING, 1, GetLocalizedText(language, { L"Process history", L"进程历史记录" }));
    AppendMenuW(menu, MF_STRING, 2, GetLocalizedText(language, { L"Network history", L"网卡历史记录" }));
    RECT button{};
    GetWindowRect(m_exportButton, &button);
    const auto choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN,
        button.left, button.bottom, 0, m_hwnd, nullptr);
    DestroyMenu(menu);
    if (choice == 0) return;
    const auto range = GetSelectedRange();
    auto default_name = BuildExportFileName(range);
    if (choice == 2) default_name = L"network_" + default_name;
    std::vector<wchar_t> path_buffer(32768, L'\0');
    std::copy(default_name.begin(), default_name.end(), path_buffer.begin());

    const wchar_t filter[] = L"TSV files (*.tsv)\0*.tsv\0All files (*.*)\0*.*\0\0";
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = m_hwnd;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = path_buffer.data();
    dialog.nMaxFile = static_cast<DWORD>(path_buffer.size());
    dialog.lpstrDefExt = L"tsv";
    dialog.Flags = OFN_EXPLORER | OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (GetSaveFileNameW(&dialog) == FALSE)
    {
        return;
    }

    SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    std::wstring error_message;
    const bool exported = m_plugin.ExportHistory(range, path_buffer.data(), error_message, choice == 2);
    SetCursor(LoadCursorW(nullptr, IDC_ARROW));

    if (exported)
    {
        std::wstring message = GetLocalizedText(language, { L"Export completed:\r\n", L"导出完成：\r\n" });
        message += path_buffer.data();
        MessageBoxW(m_hwnd, message.c_str(), GetLocalizedText(language, { L"Export", L"导出" }), MB_OK | MB_ICONINFORMATION);
        return;
    }

    std::wstring message = GetLocalizedText(language, { L"Export failed.", L"导出失败。" });
    if (!error_message.empty())
    {
        message += L"\r\n";
        message += error_message;
    }
    MessageBoxW(m_hwnd, message.c_str(), GetLocalizedText(language, { L"Export", L"导出" }), MB_OK | MB_ICONERROR);
}

std::wstring CTrafficDetailWindow::BuildDetailsText() const
{
    const auto language = GetSelectedLanguage();
    const auto range = GetSelectedRange();
    std::wstring text = GetLocalizedText(language, { L"Start: ", L"开始时间: " });
    text += Utils::FormatDateTime(range.start) + L"\r\n";
    text += GetLocalizedText(language, { L"End: ", L"结束时间: " });
    text += Utils::FormatDateTime(range.end) + L"\r\n";
    const auto adapter = m_plugin.GetNetworkSnapshot();
    text += GetLocalizedText(language, { L"Adapter: ", L"采集网卡: " });
    text += (adapter.activeName.empty() ? GetLocalizedText(language, { L"Unavailable", L"不可用" }) : adapter.activeName) + L"\r\n";
    return text + L"\r\n" + m_summaryText;
}

void CTrafficDetailWindow::ShowDetails()
{
    ShowText(BuildDetailsText(), GetLocalizedText(GetSelectedLanguage(), { L"Traffic Details", L"流量详细信息" }));
}

INT_PTR CTrafficDetailWindow::ShowText(const std::wstring& text, const wchar_t* title, const wchar_t* action, size_t selection)
{
    // A fixed snapshot lets selection/copying coexist with background collection.
    return ShowTextDialog(m_hwnd, { text, m_font, GetSelectedLanguage(), title, action, selection });
}

void CTrafficDetailWindow::UpdateSummaryContent() const
{
    if (!m_summaryContent || (m_viewMode == ViewMode::Total && !m_totalSummaryExpanded)) return;
    // This fixed-size panel stays well below EM_GETSEL's 64K character limit.
    const auto selection = SendMessageW(m_summaryContent, EM_GETSEL, 0, 0);
    if (LOWORD(selection) != HIWORD(selection) || GetCapture() == m_summaryContent) return;
    const auto language = GetSelectedLanguage();
    RECT area{};
    GetClientRect(m_summary, &area);
    const auto dc = GetDC(m_summary);
    const auto old_font = SelectObject(dc, m_font ? m_font : GetStockObject(DEFAULT_GUI_FONT));
    const auto layout = SummaryLayout(area, dc, m_lineHeight, language);
    const int dpi_x = GetDeviceCaps(dc, LOGPIXELSX), dpi_y = GetDeviceCaps(dc, LOGPIXELSY);
    SelectObject(dc, old_font); ReleaseDC(m_summary, dc);
    const int top = m_viewMode == ViewMode::Total ? layout.top : 6;
    MoveControlIfPresent(m_summaryContent, 6, top, area.right - 12, area.bottom - top - 6);
    RECT text_area{ 0, 0, area.right - 12, area.bottom - top - 6 };
    SendMessageW(m_summaryContent, EM_SETRECT, 0, reinterpret_cast<LPARAM>(&text_area));
    if (m_viewMode == ViewMode::Realtime || !SendMessageW(m_summaryContent, EM_GETTEXTMODE, 0, 0))
    {
        SetWindowTextIfPresent(m_summaryContent, m_summaryText.c_str());
        return;
    }
    std::vector<std::wstring> text(35);
    const auto cell = [&](int row, int column) -> std::wstring& { return text[row * 5 + column]; };
    cell(0, 1) = GetLocalizedText(language, { L"Range", L"区间" });
    cell(0, 2) = GetLocalizedText(language, { L"All-Time", L"累计" });
    cell(2, 0) = GetLocalizedText(language, { L"Network", L"网卡" });
    cell(3, 0) = GetLocalizedText(language, { L"Process", L"进程" });
    const LocalizedText download{ L"Down", L"下载" };
    const LocalizedText upload{ L"Up", L"上传" };
    const auto bytes = [](std::uint64_t value, bool available) { return available ? Utils::FormatBytes(value) : L"n/a"; };
    const CHistoryTrafficStore::TrafficAmount amounts[][2] = {
        { m_totals.networkRange, m_totals.networkAll }, { m_totals.processRange, m_totals.processAll }
    };
    for (int i = 0; i < 2; ++i)
    {
        for (int column = 0; column < 4; ++column)
        {
            cell(1, column + 1) = GetLocalizedText(language, column % 2 ? upload : download);
            const auto& amount = amounts[i][column / 2];
            const bool available = i ? (column >= 2 ? m_totals.processAllAvailable : m_totals.processAvailable) :
                (column >= 2 ? m_totals.networkAllAvailable : m_totals.networkAvailable);
            cell(i + 2, column + 1) = bytes(column % 2 ? amount.txBytes : amount.rxBytes, available);
        }
        const auto& range = amounts[1 - i][0];
        const auto& all = amounts[1 - i][1];
        cell(i + 5, 0) = GetLocalizedText(language, i ? LocalizedText{ L"Network range total: ", L"网卡区间总量: " } :
            LocalizedText{ L"Process range total: ", L"进程区间总量: " }) +
            bytes(range.rxBytes + range.txBytes, i ? m_totals.networkAvailable : m_totals.processAvailable);
        cell(i + 5, 1) = GetLocalizedText(language, { L"All-time total: ", L"累计总量: " }) +
            bytes(all.rxBytes + all.txBytes, i ? m_totals.networkAllAvailable : m_totals.processAllAvailable);
    }
    const int values_left = layout.left + layout.labelWidth, values_width = layout.right - values_left;
    const int groups[] = { values_left, values_left + values_width / 2, layout.right };
    const int columns[] = { values_left, values_left + values_width / 4, values_left + values_width / 2,
        values_left + values_width * 3 / 4, layout.right };
    const int totals[] = { (layout.left + layout.right) / 2, layout.right };
    SendMessageW(m_summaryContent, WM_SETREDRAW, FALSE, 0);
    SetWindowTextW(m_summaryContent, L"");
    // Native table cells preserve alignment, wrapping and cross-cell selection.
    for (int row = 0; row < 7; ++row)
    {
        const int count = row == 0 ? 3 : row < 4 ? 5 : row == 4 ? 1 : 2;
        const auto right = row == 0 ? groups : row < 4 ? columns : row == 4 ? totals + 1 : totals;
        const int height = row < 2 ? layout.rowHeight : row == 4 ? kTotalsGap : layout.dataHeight;
        TABLEROWPARMS format{};
        format.cbRow = sizeof(format); format.cbCell = sizeof(TABLECELLPARMS);
        format.cRow = 1; format.cCell = static_cast<BYTE>(count); format.cpStartRow = -1;
        format.dyHeight = -MulDiv(height, 1440, dpi_y);
        TABLECELLPARMS cells[5]{};
        int left = 6;
        for (int column = 0; column < count; ++column)
        {
            auto& format_cell = cells[column];
            format_cell.dxWidth = MulDiv(right[column] - left, 1440, dpi_x); format_cell.nVertAlign = 1;
            format_cell.crBackPat = m_highContrast ? GetSysColor(COLOR_WINDOW) : row == 0 ? kHeader : kCanvas;
            left = right[column];
        }
        SendMessageW(m_summaryContent, EM_SETSEL, static_cast<WPARAM>(-1), -1);
        const UINT insertion = LOWORD(SendMessageW(m_summaryContent, EM_GETSEL, 0, 0)) + 2;
        SendMessageW(m_summaryContent, EM_INSERTTABLE, reinterpret_cast<WPARAM>(&format), reinterpret_cast<LPARAM>(cells));
        SendMessageW(m_summaryContent, EM_SETSEL, insertion, insertion);
        for (int column = 0; column < count; ++column)
        {
            PARAFORMAT2 paragraph{};
            paragraph.cbSize = sizeof(paragraph); paragraph.dwMask = PFM_ALIGNMENT | PFM_SPACEBEFORE | PFM_SPACEAFTER;
            paragraph.wAlignment = (row < 4 && column) || row >= 5 ? PFA_CENTER : PFA_LEFT;
            SendMessageW(m_summaryContent, EM_SETPARAFORMAT, 0, reinterpret_cast<LPARAM>(&paragraph));
            CHARFORMATW style{};
            style.cbSize = sizeof(style);
            style.dwMask = CFM_COLOR | CFM_BOLD;
            style.dwEffects = row == 0 || row >= 5 ? CFE_BOLD : 0;
            style.crTextColor = m_highContrast ? GetSysColor(COLOR_WINDOWTEXT) : (row == 1 ? kMuted : kInk);
            SendMessageW(m_summaryContent, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&style));
            SendMessageW(m_summaryContent, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(cell(row, column).c_str()));
            const UINT position = HIWORD(SendMessageW(m_summaryContent, EM_GETSEL, 0, 0)) + 1;
            SendMessageW(m_summaryContent, EM_SETSEL, position, position);
        }
    }
    SendMessageW(m_summaryContent, EM_SETSEL, 0, 0);
    POINT origin{};
    SendMessageW(m_summaryContent, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&origin));
    SendMessageW(m_summaryContent, EM_EMPTYUNDOBUFFER, 0, 0);
    SendMessageW(m_summaryContent, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(m_summaryContent, nullptr, TRUE);
}

void CTrafficDetailWindow::ApplyLanguageTexts(CHistoryTrafficStore::DisplayLanguage language)
{
    SetWindowTextIfPresent(m_optionsButton, GetLocalizedText(language, { L"Options", L"选项" }));
    SetWindowTextIfPresent(m_liveViewButton, GetLocalizedText(language, { L"Real-time", L"实时流量" }));
    SetWindowTextIfPresent(m_toggleViewButton, GetLocalizedText(language, { L"Total traffic", L"总流量" }));
    SetWindowTextIfPresent(m_startLabel, GetLocalizedText(language, { L"Start:", L"开始时间:" }));
    SetWindowTextIfPresent(m_endLabel, GetLocalizedText(language, { L"End:", L"结束时间:" }));
    SetWindowTextIfPresent(m_exportButton, GetLocalizedText(language, { L"Export", L"导出" }));
    SetWindowTextIfPresent(m_detailsButton, GetLocalizedText(language, { L"Details", L"详细信息" }));
    SetWindowTextIfPresent(m_summaryToggle, m_totalSummaryExpanded ? L"" :
        GetLocalizedText(language, { L"Show traffic totals", L"展示总统计流量" }));
    SetWindowTextIfPresent(m_dayRangeButton, GetLocalizedText(language, { L"Day", L"日" }));
    SetWindowTextIfPresent(m_weekRangeButton, GetLocalizedText(language, { L"Week", L"周" }));
    SetWindowTextIfPresent(m_monthRangeButton, GetLocalizedText(language, { L"Month", L"月" }));
    SetWindowTextIfPresent(m_yearRangeButton, GetLocalizedText(language, { L"Year", L"年" }));
}

void CTrafficDetailWindow::RestoreTotalRange()
{
    if (m_totalRangeInitialized) UpdateFollowRange();
    else ApplyQuickRange(kDayRangeButtonId);
}

void CTrafficDetailWindow::UpdateFollowRange()
{
    if (m_totalRefreshPaused) return;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    auto range = GetSelectedRange();
    if (range.end.wYear == now.wYear && range.end.wMonth == now.wMonth && range.end.wDay == now.wDay &&
        range.end.wHour == now.wHour && range.end.wMinute == now.wMinute) return;
    if (m_followQuickRangeId != 0) ApplyQuickRange(m_followQuickRangeId);
    else
    {
        range.end = now;
        range.end.wSecond = range.end.wMilliseconds = 0;
        m_plugin.SetPreferredRange(range);
        ApplyCurrentRangeToControls();
    }
}

void CTrafficDetailWindow::ApplyQuickRange(int button_id)
{
    SYSTEMTIME now{};
    GetLocalTime(&now);

    CHistoryTrafficStore::DateTimeRange range{};
    range.start = now;
    range.end = now;
    range.start.wSecond = 0;
    range.start.wMilliseconds = 0;
    range.end.wSecond = 0;
    range.end.wMilliseconds = 0;

    if (button_id == kDayRangeButtonId)
    {
        range.start.wHour = 0;
        range.start.wMinute = 0;
    }
    else if (button_id == kWeekRangeButtonId)
    {
        const unsigned int days_since_monday = (static_cast<unsigned int>(now.wDayOfWeek) + 6U) % 7U;
        MoveSystemTimeBackDays(range.start, days_since_monday);
        range.start.wHour = 0;
        range.start.wMinute = 0;
    }
    else if (button_id == kMonthRangeButtonId)
    {
        range.start.wDay = 1;
        range.start.wHour = 0;
        range.start.wMinute = 0;
    }
    else if (button_id == kYearRangeButtonId)
    {
        range.start.wMonth = 1;
        range.start.wDay = 1;
        range.start.wHour = 0;
        range.start.wMinute = 0;
    }
    else
    {
        return;
    }

    m_plugin.SetPreferredRange(range);
    m_totalRangeInitialized = true;
    m_followQuickRangeId = button_id;
    ApplyCurrentRangeToControls();
}

void CTrafficDetailWindow::ApplyCurrentRangeToControls()
{
    const auto range = m_plugin.GetPreferredRange();
    m_settingRangeControls = true;
    SetPickerTimeIfPresent(m_startDatePicker, range.start);
    SetPickerTimeIfPresent(m_startTimePicker, range.start);
    SetPickerTimeIfPresent(m_endDatePicker, range.end);
    SetPickerTimeIfPresent(m_endTimePicker, range.end);
    m_settingRangeControls = false;
}

void CTrafficDetailWindow::ShowTotalViewControls(bool show)
{
    const int command = show ? SW_SHOW : SW_HIDE;
    const HWND controls[] = {
        m_startLabel, m_startDatePicker, m_startTimePicker, m_endLabel,
        m_endDatePicker, m_endTimePicker, m_dayRangeButton, m_weekRangeButton,
        m_monthRangeButton, m_yearRangeButton, m_summaryToggle, m_detailsButton, m_exportButton
    };

    for (HWND control : controls)
    {
        if (control != nullptr)
        {
            ShowWindow(control, command);
        }
    }
}

void CTrafficDetailWindow::ShowPauseRefreshButton(bool show)
{
    if (m_pauseRefreshButton != nullptr)
    {
        ShowWindow(m_pauseRefreshButton, show ? SW_SHOW : SW_HIDE);
    }
}

void CTrafficDetailWindow::UpdateViewSpecificControls()
{
    if (m_viewMode == ViewMode::Realtime)
    {
        FillRealtimeView();
        m_summaryText = m_plugin.BuildLiveNetworkText(GetSelectedLanguage());
        SetWindowTextIfPresent(m_summary, m_summaryText.c_str());
        InvalidateRect(m_summary, nullptr, FALSE);
        ShowWindow(m_summary, SW_SHOW);
        ShowTotalViewControls(false);
        ShowPauseRefreshButton(true);
        return;
    }

    FillTotalView();
    if (m_totalSummaryExpanded)
    {
        m_summaryText = m_plugin.BuildTotalsText(GetSelectedRange(), GetSelectedLanguage(), &m_totals);
        SetWindowTextIfPresent(m_summary, m_summaryText.c_str());
        InvalidateRect(m_summary, nullptr, FALSE);
    }
    ShowWindow(m_summary, m_totalSummaryExpanded ? SW_SHOW : SW_HIDE);
    ShowTotalViewControls(true);
    ShowPauseRefreshButton(true);
}

void CTrafficDetailWindow::UpdateWindowTitle()
{
    SetWindowTextIfPresent(m_hwnd, GetLocalizedText(GetSelectedLanguage(), GetWindowTitle(m_viewMode == ViewMode::Realtime)));
}

void CTrafficDetailWindow::UpdateButtonText()
{
    const auto language = GetSelectedLanguage();
    SetWindowTextIfPresent(m_pauseRefreshButton, GetLocalizedText(language, GetPauseButtonText(IsRefreshPaused())));
    InvalidateRect(m_liveViewButton, nullptr, FALSE);
    InvalidateRect(m_toggleViewButton, nullptr, FALSE);
    for (const auto button : { m_dayRangeButton, m_weekRangeButton, m_monthRangeButton, m_yearRangeButton })
        InvalidateRect(button, nullptr, FALSE);
}

void CTrafficDetailWindow::ApplyRangeControls()
{
    if (m_startDatePicker != nullptr)
    {
        DateTime_SetFormat(m_startDatePicker, L"yyyy-MM-dd");
    }
    if (m_startTimePicker != nullptr)
    {
        DateTime_SetFormat(m_startTimePicker, L"HH:mm");
    }
    if (m_endDatePicker != nullptr)
    {
        DateTime_SetFormat(m_endDatePicker, L"yyyy-MM-dd");
    }
    if (m_endTimePicker != nullptr)
    {
        DateTime_SetFormat(m_endTimePicker, L"HH:mm");
    }
}

void CTrafficDetailWindow::EnsureColumnsForCurrentView(CHistoryTrafficStore::DisplayLanguage language)
{
    if (m_lastBuiltView == m_viewMode &&
        m_lastBuiltLanguage == language &&
        Header_GetItemCount(ListView_GetHeader(m_list)) > 0)
    {
        return;
    }

    RebuildColumnsForView(m_viewMode);
    m_lastBuiltView = m_viewMode;
    m_lastBuiltLanguage = language;
}

void CTrafficDetailWindow::RebuildColumnsForView(ViewMode view_mode)
{
    const auto language = GetSelectedLanguage();
    while (Header_GetItemCount(ListView_GetHeader(m_list)) > 0)
    {
        ListView_DeleteColumn(m_list, 0);
    }

    if (view_mode == ViewMode::Realtime)
    {
        for (size_t i = 0; i < kRealtimeColumns.size(); ++i)
        {
            const auto title = GetColumnTitleText(static_cast<int>(i), GetLocalizedText(language, kRealtimeColumns[i].title));
            AddColumn(
                m_list,
                static_cast<int>(i),
                m_realtimeColumnWidths[i],
                title.c_str(),
                kRealtimeColumns[i].format);
        }
    }
    else
    {
        for (size_t i = 0; i < kTotalColumns.size(); ++i)
        {
            const auto title = GetColumnTitleText(static_cast<int>(i), GetLocalizedText(language, kTotalColumns[i].title));
            AddColumn(
                m_list,
                static_cast<int>(i),
                m_totalColumnWidths[i],
                title.c_str(),
                kTotalColumns[i].format);
        }
    }
}

std::wstring CTrafficDetailWindow::GetColumnTitleText(int column_index, const wchar_t* base_title) const
{
    std::wstring title = base_title != nullptr ? base_title : L"";
    if (column_index <= 0 || m_sortColumn != column_index)
    {
        return title;
    }

    if (m_sortDirection == SortDirection::Ascending)
    {
        title += L" ↑";
    }
    else if (m_sortDirection == SortDirection::Descending)
    {
        title += L" ↓";
    }
    return title;
}

void CTrafficDetailWindow::SaveCurrentColumnWidths()
{
    if (m_list == nullptr)
    {
        return;
    }

    const int count = Header_GetItemCount(ListView_GetHeader(m_list));
    if (m_viewMode == ViewMode::Realtime && count == static_cast<int>(m_realtimeColumnWidths.size()))
    {
        for (int i = 0; i < count; ++i)
        {
            m_realtimeColumnWidths[static_cast<size_t>(i)] = ListView_GetColumnWidth(m_list, i);
        }
    }
    else if (m_viewMode == ViewMode::Total && count == static_cast<int>(m_totalColumnWidths.size()))
    {
        for (int i = 0; i < count; ++i)
        {
            m_totalColumnWidths[static_cast<size_t>(i)] = ListView_GetColumnWidth(m_list, i);
        }
    }
}

void CTrafficDetailWindow::FillRealtimeView()
{
    if (!m_liveFrameValid || !m_refreshPaused)
    {
        m_liveFrame = m_plugin.BuildAllApps(&m_liveRemotes);
        m_liveFrameValid = true;
    }
    CHistoryTrafficStore::IpTotals remotes;
    if (!m_expandedApp.empty() && m_liveRemotes)
    {
        const auto ip = m_liveRemotes->find(m_expandedApp);
        if (ip != m_liveRemotes->end())
            for (const auto& value : ip->second) remotes.emplace(Utils::FormatRemoteAddress(value), CHistoryTrafficStore::TrafficAmount{ value.rx, value.tx });
    }
    SortApps(m_liveFrame);
    FillAppRows(m_liveFrame, remotes);
}

void CTrafficDetailWindow::FillAppRows(const std::vector<CProcNetPlugin::AppTrafficEntry>& apps,
    const CHistoryTrafficStore::IpTotals& remotes)
{
    const bool realtime = m_viewMode == ViewMode::Realtime;
    const bool expanded = !m_expandedApp.empty() && std::any_of(apps.begin(), apps.end(), [&](const auto& app) {
        return app.identity == m_expandedApp;
    });
    const auto count = apps.size() + (expanded ? (std::max)(remotes.size(), size_t{ 1 }) : 0);
    EnsureListItemCount(static_cast<int>(count));
    m_rowIconKeys.resize(count);
    m_rowAppIds.resize(count);
    int row = 0;
    for (const auto& app : apps)
    {
        const bool open = expanded && app.identity == m_expandedApp;
        m_rowIconKeys[row] = AppearanceKey(app.exeName, app.exePath);
        m_rowAppIds[row] = app.identity;
        const auto& title = DisplayName(app, m_originalNames);
        UpsertListRow(row, GetIconIndex(app.exeName, app.exePath),
            realtime ? BuildRealtimeRow(app, title) : BuildTotalRow(app, title));
        if (!app.identity.empty()) SetListText(row, 0, open ? L"\u25be" : L"\u25b8");
        ++row;
        if (!open) continue;
        const auto language = GetSelectedLanguage();
        const auto child = [&](const std::vector<std::wstring>& cells) {
            m_rowIconKeys[row].clear();
            m_rowAppIds[row].clear();
            UpsertListRow(row++, I_IMAGENONE, cells);
        };
        if (remotes.empty())
            child({ GetLocalizedText(language, realtime ? LocalizedText{ L"No remote IP in this sample", L"本次采样无远端 IP" } :
                LocalizedText{ L"No IP records in range (30-day retention)", L"所选时段无 IP 记录（仅保留 30 天）" }), L"", L"", L"" });
        else
        {
            std::vector<const CHistoryTrafficStore::IpTotals::value_type*> ordered;
            for (const auto& value : remotes) ordered.push_back(&value);
            std::sort(ordered.begin(), ordered.end(), [](const auto* left, const auto* right) {
                if (left->first == L"*" || right->first == L"*") return right->first == L"*" && left->first != L"*";
                const auto l = left->second.rxBytes + left->second.txBytes, r = right->second.rxBytes + right->second.txBytes;
                return l == r ? left->first < right->first : l > r;
            });
            const auto format = realtime ? Utils::FormatRate : Utils::FormatBytes;
            for (const auto* rate : ordered)
            {
                const auto& amount = rate->second;
                const auto address = rate->first == L"*" ? GetLocalizedText(language, { L"Other IP addresses", L"其他 IP 地址" }) : rate->first.c_str();
                child({ address, format(amount.rxBytes), format(amount.txBytes), realtime ? L"" : Utils::FormatBytes(amount.rxBytes + amount.txBytes) });
            }
        }
    }
    SyncCompactIpRows(expanded);
}

void CTrafficDetailWindow::LayoutCompactIpRows()
{
    if (!m_compactIpList || !(GetWindowLongPtrW(m_compactIpList, GWL_STYLE) & WS_VISIBLE)) return;
    RECT body{}, header{}, list{};
    GetClientRect(m_list, &body);
    MapWindowPoints(m_list, m_hwnd, reinterpret_cast<POINT*>(&body), 2);
    GetWindowRect(ListView_GetHeader(m_list), &header);
    MapWindowPoints(nullptr, m_hwnd, reinterpret_cast<POINT*>(&header), 2);
    GetWindowRect(m_list, &list);
    MapWindowPoints(nullptr, m_hwnd, reinterpret_cast<POINT*>(&list), 2);
    MoveControlIfPresent(m_compactIpList, list.left, header.bottom, list.right - list.left,
        (std::max)(0L, body.bottom - header.bottom));

    // The compact list owns vertical scrolling; the report still owns the header and horizontal scrolling.
    RECT clip{ 0, 0, body.right - list.left, list.bottom - list.top }, previous{};
    const auto clipped = GetWindowRgnBox(m_list, &previous) != ERROR;
    if (body.right < list.right && (!clipped || !EqualRect(&clip, &previous)))
    {
        if (const auto region = CreateRectRgnIndirect(&clip))
            if (!SetWindowRgn(m_list, region, TRUE)) DeleteObject(region);
    }
    else if (body.right >= list.right && clipped) SetWindowRgn(m_list, nullptr, TRUE);
}

void CTrafficDetailWindow::SyncCompactIpRows(bool expanded)
{
    const bool shown = m_compactIpList && (GetWindowLongPtrW(m_compactIpList, GWL_STYLE) & WS_VISIBLE);
    if (!expanded)
    {
        if (shown)
        {
            const auto restored = GetFocus() == m_compactIpList;
            const int top = static_cast<int>(SendMessageW(m_compactIpList, LB_GETTOPINDEX, 0, 0));
            ShowWindow(m_compactIpList, SW_HIDE);
            SetWindowRgn(m_list, nullptr, TRUE);
            SendMessageW(m_compactIpList, LB_RESETCONTENT, 0, 0);
            if (m_viewMode == ViewMode::Realtime) ListView_EnsureVisible(m_list, top, FALSE);
            if (restored) SetFocus(m_list);
            InvalidateRect(m_list, nullptr, TRUE);
        }
        return;
    }

    // Only the expanded view needs variable row heights. The report control
    // still owns the header, column widths and horizontal scrolling.
    if (!m_compactIpList)
    {
        m_compactIpList = CreateChildWindow(L"LISTBOX", L"",
            WS_CHILD | WS_CLIPSIBLINGS | WS_TABSTOP | WS_VSCROLL |
            LBS_OWNERDRAWVARIABLE | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT | LBS_NOTIFY,
            0, 0, 0, 0, m_hwnd, kCompactIpListId);
        if (!m_compactIpList) return;
        SetWindowSubclass(m_compactIpList, CompactIpListProc, 1, reinterpret_cast<DWORD_PTR>(this));
        SetWindowSubclass(m_compactIpList, ScrollChromeProc, 2, 0);
    }
    const int top = shown ? static_cast<int>(SendMessageW(m_compactIpList, LB_GETTOPINDEX, 0, 0)) : ListView_GetTopIndex(m_list);
    const int selected = shown ? static_cast<int>(SendMessageW(m_compactIpList, LB_GETCURSEL, 0, 0)) :
        ListView_GetNextItem(m_list, -1, LVNI_SELECTED);
    SendMessageW(m_compactIpList, WM_SETREDRAW, FALSE, 0);
    SendMessageW(m_compactIpList, LB_RESETCONTENT, 0, 0);
    const int count = ListView_GetItemCount(m_list);
    for (int i = 0; i < count; ++i)
    {
        wchar_t label[512]{};
        ListView_GetItemText(m_list, i, 1, label, ARRAYSIZE(label));
        SendMessageW(m_compactIpList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
    }
    if (selected >= 0 && selected < count) SendMessageW(m_compactIpList, LB_SETCURSEL, selected, 0);
    if (top >= 0 && top < count) SendMessageW(m_compactIpList, LB_SETTOPINDEX, top, 0);
    SendMessageW(m_compactIpList, WM_SETREDRAW, TRUE, 0);
    SetWindowPos(m_compactIpList, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOACTIVATE);
    LayoutCompactIpRows();
    if (!shown && GetFocus() == m_list) SetFocus(m_compactIpList);
    RedrawWindow(m_compactIpList, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME);
}

bool CTrafficDetailWindow::IsExpansionArrow(HWND body, int x) const
{
    const auto columns = ListView_GetHeader(m_list);
    RECT icon{};
    if (!Header_GetItemRect(columns, 0, &icon)) return false;
    MapWindowPoints(columns, body, reinterpret_cast<POINT*>(&icon), 2);
    return x >= icon.left && x < (std::min)(icon.right, icon.left + kExpansionHitWidth);
}

LRESULT CALLBACK CTrafficDetailWindow::CompactIpListProc(HWND hwnd, UINT message, WPARAM w_param, LPARAM l_param,
    UINT_PTR, DWORD_PTR context)
{
    auto& view = *reinterpret_cast<CTrafficDetailWindow*>(context);
    if (message == WM_KEYDOWN && w_param == VK_SPACE)
    {
        if (view.ToggleIpDetails(static_cast<int>(SendMessageW(hwnd, LB_GETCURSEL, 0, 0)))) return 0;
    }
    else if (message == WM_LBUTTONUP && view.IsExpansionArrow(hwnd, GET_X_LPARAM(l_param)))
    {
        const auto hit = SendMessageW(hwnd, LB_ITEMFROMPOINT, 0, l_param);
        const auto result = DefSubclassProc(hwnd, message, w_param, l_param);
        if (!HIWORD(hit)) view.ToggleIpDetails(LOWORD(hit));
        return result;
    }
    else if (message == WM_CONTEXTMENU)
    {
        POINT point{ GET_X_LPARAM(l_param), GET_Y_LPARAM(l_param) };
        int row;
        if (l_param == -1)
        {
            row = static_cast<int>(SendMessageW(hwnd, LB_GETCURSEL, 0, 0));
            RECT bounds{};
            if (row == LB_ERR || SendMessageW(hwnd, LB_GETITEMRECT, row, reinterpret_cast<LPARAM>(&bounds)) == LB_ERR) return 0;
            point = { bounds.left, bounds.bottom };
            ClientToScreen(hwnd, &point);
        }
        else
        {
            auto client = point;
            ScreenToClient(hwnd, &client);
            const auto hit = SendMessageW(hwnd, LB_ITEMFROMPOINT, 0, MAKELPARAM(client.x, client.y));
            if (HIWORD(hit)) return 0;
            row = LOWORD(hit);
        }
        view.ShowRowMenu(row, point);
        return 0;
    }
    return DefSubclassProc(hwnd, message, w_param, l_param);
}

bool CTrafficDetailWindow::ToggleIpDetails(int row)
{
    if (row < 0 || static_cast<size_t>(row) >= m_rowAppIds.size() ||
        m_rowAppIds[row].empty()) return false;
    const bool collapse = m_expandedApp == m_rowAppIds[row];
    m_expandedApp = collapse ? std::wstring{} : m_rowAppIds[row];
    if (m_viewMode == ViewMode::Realtime && !collapse && !m_refreshPaused) m_refreshPaused = m_ipAutoPaused = true;
    if (m_viewMode == ViewMode::Realtime) FillRealtimeView();
    else FillTotalView();
    if (collapse && m_ipAutoPaused) m_refreshPaused = m_ipAutoPaused = false;
    UpdateButtonText();
    return true;
}

void CTrafficDetailWindow::FillTotalView()
{
    const auto range = GetSelectedRange();
    auto apps = m_plugin.BuildHistoryApps(range);
    if (m_hideAnonymousPidItems)
    {
        apps.erase(std::remove_if(apps.begin(), apps.end(), [](const CProcNetPlugin::AppTrafficEntry& app) {
            return IsAnonymousPidName(app.exeName);
        }), apps.end());
    }
    SortApps(apps);

    FillAppRows(apps, m_plugin.BuildHistoryIps(range, m_expandedApp));
}

void CTrafficDetailWindow::EnsureListItemCount(int item_count)
{
    const int current_count = ListView_GetItemCount(m_list);
    if (current_count < item_count)
    {
        for (int i = current_count; i < item_count; ++i)
        {
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = i;
            item.pszText = const_cast<LPWSTR>(L"");
            ListView_InsertItem(m_list, &item);
        }
    }
    else if (current_count > item_count)
    {
        for (int i = current_count - 1; i >= item_count; --i)
        {
            ListView_DeleteItem(m_list, i);
        }
    }
}

void CTrafficDetailWindow::UpsertListRow(int row, int image_index, const std::vector<std::wstring>& columns)
{
    if (row < 0 || columns.empty())
    {
        return;
    }

    LVITEMW item{};
    item.mask = LVIF_IMAGE;
    item.iItem = row;
    item.iSubItem = 0;
    item.iImage = image_index >= 0 || image_index == I_IMAGENONE ? image_index : m_defaultIconIndex;
    ListView_SetItem(m_list, &item);
    SetListText(row, 0, L"");

    SetListText(row, 1, columns[0].c_str());
    for (size_t column = 1; column < columns.size(); ++column)
    {
        SetListText(row, static_cast<int>(column + 1), columns[column].c_str());
    }
}

int CTrafficDetailWindow::GetIconIndex(const std::wstring& exe_name, const std::wstring& exe_path)
{
    EnsureImageList();
    if (IsAnonymousPidName(exe_name) || (exe_name.empty() && exe_path.empty()))
    {
        return m_defaultIconIndex;
    }

    const auto& cache_key = AppearanceKey(exe_name, exe_path);
    const auto [it, added] = m_appAppearance.try_emplace(cache_key, AppAppearance{ m_defaultIconIndex, {}, exe_path });
    auto& appearance = it->second;
    if (!added && (!appearance.retryAt || GetTickCount64() < appearance.retryAt)) return appearance.iconIndex;

    if (!m_iconWorker.joinable())
    {
        m_stopIconWorker = false;
        m_iconWorker = std::thread(&CTrafficDetailWindow::LoadIconsInBackground, this);
    }
    appearance.retryAt = 0;
    {
        std::lock_guard<std::mutex> lock(m_iconMutex);
        m_iconRequests.push_back({ cache_key, exe_name, exe_path });
    }
    m_iconWake.notify_one();
    return appearance.iconIndex;
}

const std::wstring& CTrafficDetailWindow::DisplayName(const CProcNetPlugin::AppTrafficEntry& app, bool original) const
{
    if (!original)
    {
        const auto it = m_appAppearance.find(AppearanceKey(app.exeName, app.exePath));
        if (it != m_appAppearance.end() && !it->second.name.empty()) return it->second.name;
    }
    return app.exeName;
}

void CTrafficDetailWindow::ApplyTooltipNames(std::vector<CProcNetPlugin::AppTrafficEntry>& apps, int rows)
{
    ApplyLoadedIcons();
    const auto count = (std::min)(apps.size(), static_cast<size_t>(rows));
    for (size_t i = 0; i < count; ++i)
    {
        auto& app = apps[i];
        GetIconIndex(app.exeName, app.exePath);
        app.exeName = DisplayName(app, false);
    }
}

void CTrafficDetailWindow::LoadIconsInBackground()
{
    const HRESULT com_result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::vector<CProcessFinder::ProcessEntry> processes;
    ULONGLONG process_cache_tick = 0;
    ShortcutNames shortcuts;
    bool shortcuts_loaded = false;
    for (;;)
    {
        IconRequest request;
        {
            std::unique_lock<std::mutex> lock(m_iconMutex);
            m_iconWake.wait(lock, [this] { return m_stopIconWorker || !m_iconRequests.empty(); });
            if (m_stopIconWorker)
            {
                break;
            }
            request = std::move(m_iconRequests.front());
            m_iconRequests.pop_front();
        }

        if (request.path.empty() && !request.name.empty())
        {
            const auto now = GetTickCount64();
            if (process_cache_tick == 0 || now - process_cache_tick >= 5000)
            {
                processes = CProcessFinder::EnumerateProcesses();
                process_cache_tick = now;
            }
            for (const auto& process : processes)
            {
                if (process.exePath.empty() || _wcsicmp(process.exeName.c_str(), request.name.c_str()) != 0) continue;
                if (!request.path.empty() && _wcsicmp(process.exePath.c_str(), request.path.c_str()) != 0)
                { request.path.clear(); break; }
                request.path = process.exePath;
            }
        }

        const auto icon = LoadSmallExeIcon(request.path);
        if (!shortcuts_loaded && IsLocalDrivePath(request.path))
        {
            shortcuts = LoadShortcutNames();
            shortcuts_loaded = true;
        }
        auto title = ReadAppDisplayName(request.path, shortcuts);
        {
            std::lock_guard<std::mutex> lock(m_iconMutex);
            if (m_stopIconWorker)
            {
                if (icon != nullptr) DestroyIcon(icon);
                break;
            }
            const bool notify = m_iconResults.empty();
            m_iconResults.push_back({ std::move(request.key), icon, std::move(title), std::move(request.path) });
            if (notify && m_iconTarget) PostMessageW(m_iconTarget, kIconsReadyMessage, 0, 0);
        }
    }
    if (SUCCEEDED(com_result)) CoUninitialize();
}

void CTrafficDetailWindow::ApplyLoadedIcons()
{
    std::deque<IconResult> results;
    {
        std::lock_guard<std::mutex> lock(m_iconMutex);
        results.swap(m_iconResults);
    }
    if (results.empty()) return;

    for (auto& result : results)
    {
        auto& appearance = m_appAppearance.at(result.key);
        if (result.icon != nullptr)
        {
            const int index = AddIconToImageList(result.icon);
            if (index >= 0) appearance.iconIndex = index;
        }
        else appearance.retryAt = GetTickCount64() + 30000;
        if (!result.name.empty()) appearance.name = std::move(result.name);
        if (!result.path.empty()) appearance.path = std::move(result.path);
    }
    if (!m_list) return;
    // Rows may have been sorted, filtered, or replaced while an icon was loading.
    for (size_t row = 0; row < m_rowIconKeys.size(); ++row)
    {
        const auto it = m_appAppearance.find(m_rowIconKeys[row]);
        if (it == m_appAppearance.end()) continue;
        LVITEMW item{};
        item.mask = LVIF_IMAGE;
        item.iItem = static_cast<int>(row);
        if (ListView_GetItem(m_list, &item) && item.iImage != it->second.iconIndex)
        {
            item.iImage = it->second.iconIndex;
            ListView_SetItem(m_list, &item);
        }
        if (!m_originalNames && !it->second.name.empty()) SetListText(static_cast<int>(row), 1, it->second.name.c_str());
    }
    if (m_compactIpList && IsWindowVisible(m_compactIpList)) InvalidateRect(m_compactIpList, nullptr, FALSE);
}

void CTrafficDetailWindow::StopIconWorker()
{
    {
        std::lock_guard<std::mutex> lock(m_iconMutex);
        m_stopIconWorker = true;
        m_iconTarget = nullptr;
        m_iconRequests.clear();
    }
    m_iconWake.notify_one();
    if (m_iconWorker.joinable()) m_iconWorker.join();
    for (const auto& result : m_iconResults)
    {
        if (result.icon != nullptr) DestroyIcon(result.icon);
    }
    m_iconResults.clear();
}

int CTrafficDetailWindow::AddIconToImageList(HICON icon)
{
    if (icon == nullptr)
    {
        return -1;
    }

    const int image_index = m_smallImageList != nullptr ? ImageList_AddIcon(m_smallImageList, icon) : -1;
    DestroyIcon(icon);
    return image_index;
}

HICON CTrafficDetailWindow::LoadSmallExeIcon(const std::wstring& exe_path) const
{
    if (!IsLocalDrivePath(exe_path)) return nullptr;

    IShellItemImageFactory* factory{};
    if (SUCCEEDED(SHCreateItemFromParsingName(exe_path.c_str(), nullptr, IID_PPV_ARGS(&factory))))
    {
        HBITMAP bitmap{};
        const auto status = factory->GetImage({ kAppIconSize, kAppIconSize }, SIIGBF_ICONONLY, &bitmap);
        factory->Release();
        if (SUCCEEDED(status) && bitmap)
        {
            BITMAP dimensions{};
            GetObjectW(bitmap, sizeof(dimensions), &dimensions);
            const auto mask = CreateBitmap(dimensions.bmWidth, dimensions.bmHeight, 1, 1, nullptr);
            ICONINFO image{ TRUE, 0, 0, mask, bitmap };
            const auto icon = mask ? CreateIconIndirect(&image) : nullptr;
            DeleteObject(mask);
            DeleteObject(bitmap);
            if (icon) return icon;
        }
    }

    HICON embedded{};
    if (ExtractIconExW(exe_path.c_str(), 0, &embedded, nullptr, 1) == 1 && embedded) return embedded;
    SHFILEINFOW file_info{};
    if (SHGetFileInfoW(exe_path.c_str(), FILE_ATTRIBUTE_NORMAL, &file_info, sizeof(file_info),
        SHGFI_ICON | SHGFI_LARGEICON) == 0)
    {
        return nullptr;
    }

    return file_info.hIcon;
}

HICON CTrafficDetailWindow::LoadDefaultExeIcon() const
{
    SHFILEINFOW file_info{};
    if (SHGetFileInfoW(L".exe", FILE_ATTRIBUTE_NORMAL, &file_info, sizeof(file_info),
        SHGFI_USEFILEATTRIBUTES | SHGFI_ICON | SHGFI_LARGEICON) == 0)
    {
        return nullptr;
    }

    return file_info.hIcon;
}

struct CTrafficDetailWindow::LayoutBatch
{
    HDWP pending{ BeginDeferWindowPos(20) };
    bool changed{};

    void Move(HWND control, int x, int y, int width, int height)
    {
        if (!control) return;
        RECT old{};
        GetWindowRect(control, &old);
        MapWindowPoints(nullptr, GetParent(control), reinterpret_cast<POINT*>(&old), 2);
        if (old.left == x && old.top == y && old.right - old.left == width && old.bottom - old.top == height)
            return;
        changed = true;
        constexpr UINT flags = SWP_NOREDRAW | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS;
        if (pending) pending = DeferWindowPos(pending, control, nullptr, x, y, width, height, flags);
        if (!pending) SetWindowPos(control, nullptr, x, y, width, height, flags);
    }

    ~LayoutBatch() { if (pending) EndDeferWindowPos(pending); }
};

void CTrafficDetailWindow::ResizeChildren(int width, int height)
{
    if (!m_list) return;
    bool changed;
    {
        LayoutBatch moves;
        LayoutTopControls(width, moves);
        if (m_viewMode == ViewMode::Total) LayoutRangeControls(width, moves);
        LayoutBottomControls(width, height, moves);
        LayoutListControl(width, height, moves);
        changed = moves.changed;
    }
    FitTableColumns();
    UpdateSummaryContent();
    LayoutCompactIpRows();
    if (changed) RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

void CTrafficDetailWindow::ClearList()
{
    ListView_DeleteAllItems(m_list);
}

void CTrafficDetailWindow::SetListText(int row, int column, const wchar_t* text)
{
    ListView_SetItemText(m_list, row, column, const_cast<LPWSTR>(text));
}

void CTrafficDetailWindow::SetWindowTextIfPresent(HWND control, const wchar_t* text) const
{
    if (control != nullptr)
    {
        SetWindowTextW(control, text);
    }
}

void CTrafficDetailWindow::UpdateSortState(int clicked_column)
{
    if (clicked_column <= 0)
    {
        return;
    }

    const bool text_column = clicked_column == 1;
    const bool total_column_in_total_view = (m_viewMode == ViewMode::Total && clicked_column == 4);

    if (m_sortColumn != clicked_column)
    {
        m_sortColumn = clicked_column;
        if (text_column)
        {
            m_sortDirection = SortDirection::Ascending;
        }
        else if (total_column_in_total_view)
        {
            m_sortDirection = SortDirection::Ascending;
        }
        else
        {
            m_sortDirection = SortDirection::Descending;
        }
        return;
    }

    switch (m_sortDirection)
    {
    case SortDirection::None:
        m_sortDirection = text_column ? SortDirection::Ascending : SortDirection::Descending;
        break;
    case SortDirection::Ascending:
        if (text_column)
        {
            m_sortDirection = SortDirection::Descending;
        }
        else if (total_column_in_total_view)
        {
            m_sortDirection = SortDirection::None;
            m_sortColumn = -1;
        }
        else
        {
            m_sortDirection = SortDirection::None;
            m_sortColumn = -1;
        }
        break;
    case SortDirection::Descending:
        if (text_column)
        {
            m_sortDirection = SortDirection::None;
            m_sortColumn = -1;
        }
        else
        {
            m_sortDirection = SortDirection::Ascending;
        }
        break;
    }
}

void CTrafficDetailWindow::SortApps(std::vector<CProcNetPlugin::AppTrafficEntry>& apps) const
{
    if (m_sortDirection == SortDirection::None || m_sortColumn <= 0)
    {
        if (m_viewMode == ViewMode::Total)
        {
            std::sort(apps.begin(), apps.end(), [](const CProcNetPlugin::AppTrafficEntry& left, const CProcNetPlugin::AppTrafficEntry& right) {
                return (left.rxTotalBytes + left.txTotalBytes) > (right.rxTotalBytes + right.txTotalBytes);
            });
        }
        return;
    }

    const bool ascending = m_sortDirection == SortDirection::Ascending;
    std::sort(apps.begin(), apps.end(), [this, ascending](const CProcNetPlugin::AppTrafficEntry& left, const CProcNetPlugin::AppTrafficEntry& right) {
        int compare_result = 0;
        if (m_sortColumn == 1)
        {
            compare_result = CompareText(DisplayName(left, m_originalNames), DisplayName(right, m_originalNames));
        }
        else if (m_viewMode == ViewMode::Realtime)
        {
            const auto left_value = (m_sortColumn == 2) ? left.rxBytesPerSec : left.txBytesPerSec;
            const auto right_value = (m_sortColumn == 2) ? right.rxBytesPerSec : right.txBytesPerSec;
            compare_result = left_value < right_value ? -1 : (left_value > right_value ? 1 : 0);
        }
        else
        {
            std::uint64_t left_value = 0;
            std::uint64_t right_value = 0;
            if (m_sortColumn == 2)
            {
                left_value = left.rxTotalBytes;
                right_value = right.rxTotalBytes;
            }
            else if (m_sortColumn == 3)
            {
                left_value = left.txTotalBytes;
                right_value = right.txTotalBytes;
            }
            else
            {
                left_value = left.rxTotalBytes + left.txTotalBytes;
                right_value = right.rxTotalBytes + right.txTotalBytes;
            }
            compare_result = left_value < right_value ? -1 : (left_value > right_value ? 1 : 0);
        }

        if (compare_result == 0)
        {
            compare_result = CompareText(left.exeName, right.exeName);
        }
        return ascending ? (compare_result < 0) : (compare_result > 0);
    });
}

int CTrafficDetailWindow::CompareText(const std::wstring& left, const std::wstring& right)
{
    return _wcsicmp(left.c_str(), right.c_str());
}

void CTrafficDetailWindow::LayoutTopControls(int width, LayoutBatch& moves)
{
    const int right = width - kMargin;
    const int button_height = (std::max)(kButtonHeight, m_lineHeight + 12);
    moves.Move(m_liveViewButton, kMargin, kMargin, kViewButtonWidth, button_height);
    moves.Move(m_toggleViewButton, kMargin + kViewButtonWidth + 4, kMargin, kViewButtonWidth, button_height);
    moves.Move(m_optionsButton, right - kButtonWidth - kOptionsButtonWidth - 8, kMargin, kOptionsButtonWidth, button_height);
    moves.Move(m_pauseRefreshButton, right - kButtonWidth, kMargin, kButtonWidth, button_height);
}

void CTrafficDetailWindow::LayoutRangeControls(int width, LayoutBatch& moves)
{
    const auto dc = GetDC(m_hwnd);
    const auto previous = SelectObject(dc, m_font ? m_font : GetStockObject(DEFAULT_GUI_FONT));
    const auto label_sample = GetLocalizedText(GetSelectedLanguage(), { L"Start: ", L"开始时间:\u3000" });
    const int label_width = TextWidth(dc, label_sample);
    SelectObject(dc, previous);
    ReleaseDC(m_hwnd, dc);
    const auto layout = RangeLayout(width, m_lineHeight, label_width);
    const int label_height = (std::max)(kLabelHeight, m_lineHeight + 4);
    const int second_row = layout.top + layout.row + 7;
    const auto date_time = [&](int y, HWND label, HWND date, HWND time) {
        const int x = kMargin + layout.label;
        moves.Move(label, kMargin, y + (layout.row - label_height) / 2, layout.label, label_height);
        moves.Move(date, x, y, layout.date, layout.row);
        moves.Move(time, x + layout.date + 8, y, layout.time, layout.row);
    };
    date_time(layout.top, m_startLabel, m_startDatePicker, m_startTimePicker);
    date_time(second_row, m_endLabel, m_endDatePicker, m_endTimePicker);
    const auto quick = { m_dayRangeButton, m_weekRangeButton, m_monthRangeButton, m_yearRangeButton };
    const int right_group = kMargin + layout.label + layout.date + layout.time + 28;
    int x = right_group;
    for (const auto button : quick)
    {
        moves.Move(button, x, layout.top, layout.button, layout.row);
        x += layout.button + 4;
    }
}

int CTrafficDetailWindow::GetSummaryHeight(int width) const
{
    if (m_viewMode == ViewMode::Realtime)
        return m_summaryText.find(L'\n') == std::wstring::npos
            ? (std::max)(36, m_lineHeight * 2 + 8)
            : (std::max)(54, m_lineHeight * 3 + 8);
    if (!m_totalSummaryExpanded) return (std::max)(kButtonHeight, m_lineHeight + 12);

    const auto dc = GetDC(m_hwnd);
    const auto old_font = SelectObject(dc, m_font ? m_font : GetStockObject(DEFAULT_GUI_FONT));
    const auto layout = SummaryLayout({ 0, 0, SummaryWidth(width), 0 }, dc, m_lineHeight, GetSelectedLanguage());
    SelectObject(dc, old_font);
    ReleaseDC(m_hwnd, dc);
    return (std::max)(kSummaryHeight, layout.height);
}

void CTrafficDetailWindow::LayoutBottomControls(int width, int height, LayoutBatch& moves)
{
    const int summary_height = GetSummaryHeight(width);
    const int top = height - kMargin - summary_height;
    const int content_width = width - 2 * kMargin;
    const bool realtime = m_viewMode == ViewMode::Realtime;
    if (realtime || m_totalSummaryExpanded)
        moves.Move(m_summary, kMargin, top, realtime ? content_width : SummaryWidth(width), summary_height);
    if (realtime) return;
    const int right = width - kMargin;
    const int button_height = (std::max)(kButtonHeight, m_lineHeight + 12);
    const int y = height - kMargin - button_height;
    moves.Move(m_summaryToggle, kMargin + (m_totalSummaryExpanded ? 8 : 0), y,
        m_totalSummaryExpanded ? 28 : 176, button_height);
    moves.Move(m_detailsButton, right - 232, y, 112, button_height);
    moves.Move(m_exportButton, right - 112, y, 112, button_height);
}

void CTrafficDetailWindow::LayoutListControl(int width, int height, LayoutBatch& moves)
{
    const bool realtime = m_viewMode == ViewMode::Realtime;
    const int list_width = width - kMargin * 2;
    const auto layout = RangeLayout(width, m_lineHeight);
    const int top = layout.top + (realtime ? 0 : layout.height);
    moves.Move(m_list, kMargin, top, list_width,
        (std::max)(0, height - top - GetSummaryHeight(width) - kMargin - kSummaryGap));
}

void CTrafficDetailWindow::FitTableColumns()
{
    if (!m_list) return;
    const int stretch = m_viewMode == ViewMode::Realtime ? m_realtimeStretchColumn : m_totalStretchColumn;
    const int count = Header_GetItemCount(ListView_GetHeader(m_list));
    if (stretch >= count) return;
    RECT client{};
    GetClientRect(m_list, &client);
    int remaining = client.right - client.left;
    for (int i = 0; i < count; ++i)
        if (i != stretch) remaining -= ListView_GetColumnWidth(m_list, i);
    const int target = (std::max)(stretch == 1 ? 180 : 112, remaining);
    if (ListView_GetColumnWidth(m_list, stretch) != target)
        ListView_SetColumnWidth(m_list, stretch, target);
}

bool CTrafficDetailWindow::IsInteractiveControlActive() const
{
    return m_programMenuOpen ||
        (m_compactIpList && GetCapture() == m_compactIpList) ||
        GetFocus() == m_startDatePicker ||
        GetFocus() == m_startTimePicker ||
        GetFocus() == m_endDatePicker ||
        GetFocus() == m_endTimePicker;
}

namespace
{
void CopyRowText(HWND owner, const std::wstring& text)
{
    const auto size = (text.size() + 1) * sizeof(wchar_t);
    auto memory = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!memory) return;
    if (auto* destination = static_cast<wchar_t*>(GlobalLock(memory)))
    {
        std::copy_n(text.c_str(), text.size() + 1, destination);
        GlobalUnlock(memory);
        if (OpenClipboard(owner))
        {
            if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory)) memory = nullptr;
            CloseClipboard();
        }
    }
    if (memory) GlobalFree(memory);
}
}

void CTrafficDetailWindow::ShowRowMenu(int row, POINT screen)
{
    if (row < 0 || static_cast<size_t>(row) >= m_rowIconKeys.size()) return;
    const bool ip = m_rowIconKeys[row].empty();
    const bool copyable = !m_expandedApp.empty();
    if (ip && !copyable) return;
    const auto entry = m_appAppearance.find(m_rowIconKeys[row]);
    const auto path = entry == m_appAppearance.end() ? std::wstring{} : entry->second.path;
    const auto language = GetSelectedLanguage();
    const auto header = ListView_GetHeader(m_list);
    const int columns = Header_GetItemCount(header);
    int column = 1;
    auto point = screen;
    ScreenToClient(header, &point);
    for (int i = 1; i < columns; ++i)
    {
        RECT bounds{};
        if (Header_GetItemRect(header, i, &bounds) && point.x >= bounds.left && point.x < bounds.right) { column = i; break; }
    }
    const auto read = [&](int index) {
        wchar_t text[512]{};
        ListView_GetItemText(m_list, row, index, text, ARRAYSIZE(text));
        return std::wstring(text);
    };
    const auto value = copyable ? read(column) : std::wstring{};
    const auto menu = CreatePopupMenu();
    if (!menu) return;
    const bool has_location = !ip && !m_programLocation && IsLocalDrivePath(path);
    if (!ip)
        AppendMenuW(menu, MF_STRING | (has_location ? MF_ENABLED : MF_GRAYED), 1,
            GetLocalizedText(language, { L"Open file location", L"打开程序所在位置" }));
    if (copyable)
    {
        constexpr LocalizedText labels[] = {
            { L"Copy program name", L"复制程序名" }, { L"Copy download", L"复制下载" },
            { L"Copy upload", L"复制上传" }, { L"Copy total", L"复制总流量" }
        };
        const auto label = column == 1 && ip ? LocalizedText{ L"Copy IP address", L"复制 IP 地址" } : labels[column - 1];
        AppendMenuW(menu, MF_STRING | (value.empty() ? MF_GRAYED : MF_ENABLED), 2, GetLocalizedText(language, label));
        AppendMenuW(menu, MF_STRING, 3, GetLocalizedText(language, { L"Copy row", L"复制整行" }));
    }
    m_programMenuOpen = true;
    const auto command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
        screen.x, screen.y, 0, m_hwnd, nullptr);
    m_programMenuOpen = false;
    DestroyMenu(menu);
    if (command == 1 && has_location) OpenProgramLocation(path, false);
    if (command == 2 && !value.empty()) CopyRowText(m_hwnd, value);
    if (command == 3)
    {
        auto line = read(1);
        for (int i = 2; i < columns; ++i)
        {
            line += L'\t';
            line += read(i);
        }
        CopyRowText(m_hwnd, line);
    }
}

struct CTrafficDetailWindow::ProgramLocationResult
{
    std::wstring path;
    std::wstring parent;
    ULONGLONG deadline{};
    bool directory{};
    bool opened{};
    bool parentMissing{};
    std::atomic<ULONGLONG> finishedAt{};

    static unsigned __stdcall Run(void* context)
    {
        const auto argument = static_cast<std::shared_ptr<ProgramLocationResult>*>(context);
        auto result = std::move(*argument);
        delete argument;
        const auto path = result->path.c_str();
        const auto attributes = GetFileAttributesW(path);
        if (GetTickCount64() < result->deadline && attributes != INVALID_FILE_ATTRIBUTES &&
            result->directory == !!(attributes & FILE_ATTRIBUTE_DIRECTORY) &&
            SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        {
            if (result->directory)
            {
                SHELLEXECUTEINFOW execution{ sizeof(execution), SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC };
                execution.lpFile = path;
                execution.nShow = SW_SHOWNORMAL;
                result->opened = GetTickCount64() < result->deadline && ShellExecuteExW(&execution) != FALSE;
            }
            else
            {
                PIDLIST_ABSOLUTE item{};
                if (SUCCEEDED(SHParseDisplayName(path, nullptr, &item, 0, nullptr)) && GetTickCount64() < result->deadline)
                    result->opened = SUCCEEDED(SHOpenFolderAndSelectItems(item, 0, nullptr, 0));
                CoTaskMemFree(item);
            }
            CoUninitialize();
        }
        if (!result->opened && !result->parent.empty() && GetTickCount64() < result->deadline)
        {
            const auto flags = GetFileAttributesW(result->parent.c_str());
            result->parentMissing = flags == INVALID_FILE_ATTRIBUTES || !(flags & FILE_ATTRIBUTE_DIRECTORY);
        }
        result->finishedAt.store(GetTickCount64(), std::memory_order_release);
        return 0;
    }
};

void CTrafficDetailWindow::OpenProgramLocation(std::wstring path, bool directory)
{
    const auto result = std::make_shared<ProgramLocationResult>();
    result->path = std::move(path);
    result->directory = directory;
    if (!directory)
    {
        const auto folder = std::filesystem::path(result->path).parent_path();
        if (folder.has_relative_path()) result->parent = folder.parent_path().native();
    }
    result->deadline = GetTickCount64() + 1000;
    m_programLocation = result;
    const bool watching = SetTimer(m_hwnd, kProgramLocationTimerId, 50, nullptr) != 0;
    auto* argument = new std::shared_ptr<ProgramLocationResult>(result);
    const auto worker = watching ? _beginthreadex(nullptr, 0, ProgramLocationResult::Run, argument, 0, nullptr) : 0;
    if (worker) CloseHandle(reinterpret_cast<HANDLE>(worker));
    else
    {
        delete argument;
        result->finishedAt.store(GetTickCount64(), std::memory_order_release);
        CheckProgramLocation();
    }
}

void CTrafficDetailWindow::CheckProgramLocation()
{
    if (!m_programLocation) return;
    const auto finished = m_programLocation->finishedAt.load(std::memory_order_acquire);
    if (!finished && GetTickCount64() < m_programLocation->deadline) return;
    KillTimer(m_hwnd, kProgramLocationTimerId);
    auto result = std::move(m_programLocation);
    if (finished && finished <= result->deadline && result->opened) return;
    const auto language = GetSelectedLanguage();
    const auto title = GetLocalizedText(language, { L"Open file location", L"打开程序所在位置" });
    std::wstring prompt = result->path + L"\r\n\r\n";
    prompt += GetLocalizedText(language, { L"The location could not be opened.", L"无法打开该位置。" });
    const bool offer_parent = !result->parent.empty() && (!finished || !result->parentMissing);
    if (offer_parent)
        prompt += GetLocalizedText(language, { L"\r\nParent folder: ", L"\r\n上一级目录：" }) + result->parent;
    const auto action = offer_parent ? GetLocalizedText(language, { L"Yes, open parent", L"是，打开上一级" }) : nullptr;
    const auto answer = ShowText(prompt, title, action, result->path.size());
    if (answer == IDYES && m_hwnd) OpenProgramLocation(result->parent, true);
}

CHistoryTrafficStore::DateTimeRange CTrafficDetailWindow::GetSelectedRange() const
{
    auto range = m_plugin.GetPreferredRange();
    ApplyDateFromPicker(m_startDatePicker, range.start);
    ApplyTimeFromPicker(m_startTimePicker, range.start);
    ApplyDateFromPicker(m_endDatePicker, range.end);
    ApplyTimeFromPicker(m_endTimePicker, range.end);
    range.start.wSecond = 0;
    range.start.wMilliseconds = 0;
    range.end.wSecond = 0;
    range.end.wMilliseconds = 0;
    return range;
}

CHistoryTrafficStore::DisplayLanguage CTrafficDetailWindow::GetSelectedLanguage() const
{
    return m_plugin.GetPreferredLanguage();
}

bool CTrafficDetailWindow::HandleCommand(WORD command_id, WORD notify_code)
{
    TMPluginDetail::IgnoreUnused(notify_code);

    if (command_id == kToggleViewButtonId || command_id == kLiveViewButtonId)
    {
        if ((command_id == kLiveViewButtonId) != (m_viewMode == ViewMode::Realtime))
        {
            ToggleView();
            SaveDetailPlacement();
        }
        return true;
    }
    if (command_id == kPauseRefreshButtonId)
    {
        ToggleRefreshPaused();
        SaveDetailPlacement();
        return true;
    }
    if (command_id == kDetailsId)
    {
        ShowDetails();
        return true;
    }
    if (command_id == kSummaryToggleId)
    {
        m_totalSummaryExpanded = !m_totalSummaryExpanded;
        RefreshView();
        SaveDetailPlacement();
        return true;
    }
    if (command_id == kDayRangeButtonId || command_id == kWeekRangeButtonId ||
        command_id == kMonthRangeButtonId || command_id == kYearRangeButtonId)
    {
        ApplyQuickRange(command_id);
        RefreshView();
        SaveDetailPlacement();
        return true;
    }
    if (command_id == kOptionsButtonId && notify_code == BN_CLICKED)
    {
        m_plugin.ShowOptionsDialog(m_hwnd);
        return true;
    }
    if (command_id == kExportButtonId)
    {
        ExportSelectedRange();
        return true;
    }

    return false;
}

bool CTrafficDetailWindow::HandleNotify(NMHDR* header)
{
    if (header == nullptr)
    {
        return false;
    }

    if (IsRangeControlId(header->idFrom) && header->code == DTN_DATETIMECHANGE)
    {
        if (m_settingRangeControls) return true;
        m_totalRefreshPaused = true;
        m_followQuickRangeId = 0;
        m_plugin.SetPreferredRange(GetSelectedRange());
        RefreshView();
        SaveDetailPlacement();
        return true;
    }

    if (m_list != nullptr &&
        header->hwndFrom == ListView_GetHeader(m_list) &&
        (header->code == HDN_ENDTRACKW || header->code == HDN_DIVIDERDBLCLICKW))
    {
        const auto* sized = reinterpret_cast<const NMHEADERW*>(header);
        auto& stretch = m_viewMode == ViewMode::Realtime ? m_realtimeStretchColumn : m_totalStretchColumn;
        if (sized->iItem == stretch)
            stretch = stretch == 1 ? Header_GetItemCount(header->hwndFrom) - 1 : 1;
        PostMessageW(m_hwnd, kFitColumnsMessage, 0, 0);
        return false;
    }

    if (header->idFrom == kListId && header->code == LVN_COLUMNCLICK)
    {
        const auto* info = reinterpret_cast<NMLISTVIEW*>(header);
        UpdateSortState(info->iSubItem);
        RefreshView();
        return true;
    }
    if (header->idFrom == kListId && header->code == NM_CLICK)
    {
        const auto* item = reinterpret_cast<const NMITEMACTIVATE*>(header);
        if (item->iSubItem == 0 && IsExpansionArrow(m_list, item->ptAction.x)) return ToggleIpDetails(item->iItem);
    }
    if (header->idFrom == kListId && header->code == LVN_KEYDOWN &&
        reinterpret_cast<const NMLVKEYDOWN*>(header)->wVKey == VK_SPACE)
        return ToggleIpDetails(ListView_GetNextItem(m_list, -1, LVNI_FOCUSED));
    if (header->idFrom == kListId && header->code == NM_RCLICK)
    {
        LVHITTESTINFO hit{};
        hit.pt = reinterpret_cast<const NMITEMACTIVATE*>(header)->ptAction;
        const int row = ListView_SubItemHitTest(m_list, &hit);
        ClientToScreen(m_list, &hit.pt);
        ShowRowMenu(row, hit.pt);
        return true;
    }

    return false;
}

bool CTrafficDetailWindow::HandleRefreshTimer(WPARAM timer_id)
{
    if (timer_id != kRefreshTimerId || IsRefreshPaused() || m_sizing)
    {
        return timer_id == kRefreshTimerId;
    }

    if (IsInteractiveControlActive())
    {
        return true;
    }

    if (m_viewMode == ViewMode::Total) UpdateFollowRange();
    RefreshView(false);
    return true;
}

void CTrafficDetailWindow::OnWindowCreated(HWND hwnd)
{
    {
        std::lock_guard<std::mutex> lock(m_iconMutex);
        m_iconTarget = hwnd;
    }
    ApplyLoadedIcons();
    CreateChildControls(hwnd);
    const auto settings = m_plugin.GetSavedPlacement(false);
    if (!IsRectEmpty(&settings.normal))
    {
        WINDOWPLACEMENT placement{ sizeof(placement) };
        placement.showCmd = SW_HIDE;
        placement.rcNormalPosition = settings.normal;
        SetWindowPlacement(hwnd, &placement);
        m_viewMode = settings.flags & LayoutTotal ? ViewMode::Total : ViewMode::Realtime;
        m_totalSummaryExpanded = (settings.flags & LayoutSummary) != 0;
        m_refreshPaused = (settings.flags & LayoutPause) != 0;
        m_detailMaximized = (settings.flags & LayoutMaximized) != 0;
        m_followQuickRangeId = settings.quickRange;
        m_totalRangeInitialized = (settings.flags & (LayoutRange | LayoutTotal | LayoutFollow | LayoutSummary)) || settings.quickRange;
        m_totalRefreshPaused = m_totalRangeInitialized && !(settings.flags & LayoutFollow);
        if (m_viewMode == ViewMode::Total) RestoreTotalRange();
    }
    ApplyAppearance();
    SetTimer(hwnd, kRefreshTimerId, 1000, nullptr);
    RefreshView();
}

void CTrafficDetailWindow::OnWindowDestroyed(HWND hwnd)
{
    KillTimer(hwnd, kRefreshTimerId);
    KillTimer(hwnd, kProgramLocationTimerId);
    m_programLocation.reset();
    StopIconWorker();
    if (m_smallImageList != nullptr)
    {
        ImageList_Destroy(m_smallImageList);
        m_smallImageList = nullptr;
    }
    m_appAppearance.clear();
    m_rowIconKeys.clear();
    m_rowAppIds.clear();
    m_expandedApp.clear();
    m_liveFrame.clear();
    m_liveRemotes.reset();
    m_liveFrameValid = false;
    if (m_ipAutoPaused) m_refreshPaused = m_ipAutoPaused = false;
    m_defaultIconIndex = -1;
    ResetControlHandles();
}

void CTrafficDetailWindow::HideWindow()
{
    SaveCurrentColumnWidths();
    SaveDetailPlacement();
    ShowWindow(m_hwnd, SW_HIDE);
}

void CTrafficDetailWindow::ResetControlHandles()
{
    m_hwnd = m_list = m_toggleViewButton = m_liveViewButton = m_optionsButton = nullptr;
    m_compactIpList = nullptr;
    m_pauseRefreshButton = m_startLabel = m_startDatePicker = m_startTimePicker = nullptr;
    m_endLabel = m_endDatePicker = m_endTimePicker = m_exportButton = nullptr;
    m_dayRangeButton = m_weekRangeButton = nullptr;
    m_monthRangeButton = m_yearRangeButton = m_summary = nullptr;
    m_summaryContent = nullptr;
    m_detailsButton = m_summaryToggle = nullptr;
}

LRESULT CTrafficDetailWindow::HandleMessage(HWND hwnd, UINT message, WPARAM w_param, LPARAM l_param)
{
    switch (message)
    {
    case WM_MEASUREITEM:
        if ((w_param == kListId || w_param == kCompactIpListId) && l_param)
        {
            auto& item = *reinterpret_cast<MEASUREITEMSTRUCT*>(l_param);
            item.itemHeight = (std::max)(kAppIconSize + 8, 2 * (std::max)(20, m_lineHeight + 6));
            if (w_param == kCompactIpListId && item.itemID < m_rowIconKeys.size() && m_rowIconKeys[item.itemID].empty())
                item.itemHeight = MulDiv(item.itemHeight, 2, 3);
            return TRUE;
        }
        break;
    case WM_ERASEBKGND:
        if (m_canvasBrush)
        {
            RECT area{};
            GetClientRect(hwnd, &area);
            FillRect(reinterpret_cast<HDC>(w_param), &area, m_canvasBrush);
            return TRUE;
        }
        break;
    case WM_DRAWITEM:
        if (l_param)
        {
            const auto& item = *reinterpret_cast<DRAWITEMSTRUCT*>(l_param);
            if ((w_param == kListId && item.CtlType == ODT_LISTVIEW) ||
                (w_param == kCompactIpListId && item.CtlType == ODT_LISTBOX))
            {
                DrawProgramRow(item);
                return TRUE;
            }
            if (w_param == kSummaryId)
            {
                FillColor(item.hDC, item.rcItem, m_highContrast ? GetSysColor(COLOR_WINDOW) : kCanvas);
                auto rule = item.rcItem;
                rule.bottom = rule.top + 1;
                FillColor(item.hDC, rule, m_highContrast ? GetSysColor(COLOR_WINDOWTEXT) : kLine);
                return TRUE;
            }
            if (item.CtlType == ODT_BUTTON)
            {
                const bool view_active = w_param == (m_viewMode == ViewMode::Realtime ? kLiveViewButtonId : kToggleViewButtonId);
                const bool quick_active = m_followQuickRangeId && w_param == static_cast<WPARAM>(m_followQuickRangeId);
                const wchar_t glyph = w_param == kOptionsButtonId ? L'\ue713' :
                    w_param == kPauseRefreshButtonId ? (IsRefreshPaused() ? L'\ue768' : L'\ue769') :
                    w_param == kExportButtonId ? L'\ue896' : w_param == kSummaryToggleId && m_totalSummaryExpanded ? L'\ue70d' : 0;
                DrawCommand(item, m_accent, m_highContrast, view_active || quick_active, w_param == kExportButtonId,
                    m_font, m_symbolFont, glyph);
                return TRUE;
            }
        }
        break;
    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE:
    case WM_SETTINGCHANGE:
        if (m_list)
        {
            ApplyAppearance();
            UpdateSummaryContent();
        }
        break;
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(l_param)->ptMinTrackSize = { 900, 680 };
        return 0;
    case kIconsReadyMessage:
        ApplyLoadedIcons();
        return 0;
    case kOptionsChangedMessage:
        RefreshView();
        return 0;
    case kFitColumnsMessage:
        FitTableColumns();
        SaveCurrentColumnWidths();
        LayoutCompactIpRows();
        if (m_compactIpList) InvalidateRect(m_compactIpList, nullptr, TRUE);
        return 0;
    case WM_CREATE:
        OnWindowCreated(hwnd);
        return 0;
    case WM_SIZE:
        if (w_param != SIZE_MINIMIZED) ResizeChildren(LOWORD(l_param), HIWORD(l_param));
        if ((w_param == SIZE_MAXIMIZED || w_param == SIZE_RESTORED) && IsWindowVisible(hwnd) &&
            m_detailMaximized != (w_param == SIZE_MAXIMIZED))
        {
            m_detailMaximized = w_param == SIZE_MAXIMIZED;
            SaveDetailPlacement();
        }
        return 0;
    case WM_ENTERSIZEMOVE:
        m_sizing = true;
        return 0;
    case WM_EXITSIZEMOVE:
        m_sizing = false;
        SaveDetailPlacement();
        RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        return 0;
    case WM_TIMER:
        if (w_param == kProgramLocationTimerId)
        {
            CheckProgramLocation();
            return 0;
        }
        if (HandleRefreshTimer(w_param))
        {
            return 0;
        }
        break;
    case WM_COMMAND:
        if (HandleCommand(LOWORD(w_param), HIWORD(w_param)))
        {
            return 0;
        }
        break;
    case WM_CONTEXTMENU:
        if (reinterpret_cast<HWND>(w_param) == m_list && l_param == -1)
        {
            const int row = ListView_GetNextItem(m_list, -1, LVNI_SELECTED);
            RECT bounds{};
            if (row >= 0 && ListView_GetItemRect(m_list, row, &bounds, LVIR_LABEL))
            {
                POINT screen{ bounds.left, bounds.bottom };
                ClientToScreen(m_list, &screen);
                ShowRowMenu(row, screen);
            }
            return 0;
        }
        break;
    case WM_NOTIFY:
        {
            auto* header = reinterpret_cast<NMHDR*>(l_param);
            if (header && header->hwndFrom == m_list && header->code == LVN_GETEMPTYMARKUP)
            {
                auto& empty = *reinterpret_cast<NMLVEMPTYMARKUP*>(header);
                empty.dwFlags = EMF_CENTERED;
                const auto caption = m_viewMode == ViewMode::Realtime
                    ? LocalizedText{ L"No active traffic", L"暂无实时流量" }
                    : LocalizedText{ L"No traffic in this range", L"所选时段没有流量记录" };
                wcscpy_s(empty.szMarkup, GetLocalizedText(GetSelectedLanguage(), caption));
                return TRUE;
            }
            if (header && m_list && header->code == NM_CUSTOMDRAW &&
                header->hwndFrom == ListView_GetHeader(m_list)) return DrawTable(header);
            if (HandleNotify(header)) return 0;
        }
        break;
    case WM_CTLCOLORBTN:
    case WM_CTLCOLORSTATIC:
        if (m_canvasBrush)
        {
            const auto dc = reinterpret_cast<HDC>(w_param);
            SetTextColor(dc, m_highContrast ? GetSysColor(COLOR_WINDOWTEXT) : kMuted);
            SetBkColor(dc, m_highContrast ? GetSysColor(COLOR_WINDOW) : kCanvas);
            return reinterpret_cast<LRESULT>(m_canvasBrush);
        }
        break;
    case WM_CLOSE:
        TMPluginDetail::IgnoreUnused(hwnd);
        HideWindow();
        return 0;
    case WM_DESTROY:
        OnWindowDestroyed(hwnd);
        return 0;
    default:
        break;
    }

    return DefWindowProcW(hwnd, message, w_param, l_param);
}

LRESULT CALLBACK CTrafficDetailWindow::StaticWndProc(HWND hwnd, UINT message, WPARAM w_param, LPARAM l_param)
{
    CTrafficDetailWindow* self = nullptr;
    if (message == WM_NCCREATE)
    {
        auto* create_struct = reinterpret_cast<CREATESTRUCTW*>(l_param);
        self = static_cast<CTrafficDetailWindow*>(create_struct->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    }
    else
    {
        self = reinterpret_cast<CTrafficDetailWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self != nullptr)
    {
        return self->HandleMessage(hwnd, message, w_param, l_param);
    }

    return DefWindowProcW(hwnd, message, w_param, l_param);
}

LRESULT CALLBACK CTrafficDetailWindow::SummarySubclassProc(HWND hwnd, UINT message, WPARAM w_param, LPARAM l_param,
    UINT_PTR subclass_id, DWORD_PTR reference)
{
    if (message == WM_CONTEXTMENU)
    {
        auto& view = *reinterpret_cast<CTrafficDetailWindow*>(reference);
        const auto language = view.GetSelectedLanguage();
        SetFocus(hwnd);
        const auto selection = SendMessageW(hwnd, EM_GETSEL, 0, 0);
        const auto menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING | (LOWORD(selection) == HIWORD(selection) ? MF_GRAYED : 0), 1,
            GetLocalizedText(language, { L"Copy", L"复制" }));
        AppendMenuW(menu, MF_STRING, 2, GetLocalizedText(language, { L"Select All", L"全选" }));
        POINT point{ GET_X_LPARAM(l_param), GET_Y_LPARAM(l_param) };
        if (point.x == -1 && point.y == -1) { point = { 10, 10 }; ClientToScreen(hwnd, &point); }
        view.m_programMenuOpen = true;
        const auto command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, hwnd, nullptr);
        view.m_programMenuOpen = false;
        DestroyMenu(menu);
        if (command == 1)
        {
            SendMessageW(hwnd, EM_SETSEL, LOWORD(selection), HIWORD(selection));
            SendMessageW(hwnd, WM_COPY, 0, 0);
        }
        if (command == 2) SendMessageW(hwnd, EM_SETSEL, 0, -1);
        if (GetFocus() != hwnd) SendMessageW(hwnd, EM_SETSEL, 0, 0);
        return 0;
    }
    if (message == WM_KILLFOCUS) SendMessageW(hwnd, EM_SETSEL, 0, 0);
    if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, SummarySubclassProc, subclass_id);
    return DefSubclassProc(hwnd, message, w_param, l_param);
}

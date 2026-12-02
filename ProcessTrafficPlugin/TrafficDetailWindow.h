#pragma once

#include <Windows.h>
#include <CommCtrl.h>

#include <string>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "HistoryTrafficStore.h"
#include "ProcNetPlugin.h"

class CTrafficDetailWindow
{
public:
    explicit CTrafficDetailWindow(CProcNetPlugin& plugin);
    ~CTrafficDetailWindow();
    void Show(HWND parent);
    void RefreshOptions();
    void SetWidgetVisible(bool visible);
    void PreviewWidgetTransparency(int value);
    bool PreviewWidgetBackground(const std::wstring& path, bool keepPreviousOnError = true);
    void RestoreWidgetPreview(const CHistoryTrafficStore::DisplayOptions& options);
    bool IsWidgetVisible() const { return m_widget && IsWindowVisible(m_widget); }
    static bool EditOptions(HWND parent, const CProcNetPlugin& plugin,
        CHistoryTrafficStore::DisplayLanguage language, CHistoryTrafficStore::DisplayOptions& options,
        std::wstring& adapter, CTrafficDetailWindow* preview);
    void ApplyTooltipNames(std::vector<CProcNetPlugin::AppTrafficEntry>& apps, int rows);

private:
    enum class ViewMode
    {
        Realtime,
        Total
    };

    enum class SortDirection
    {
        None,
        Ascending,
        Descending
    };

    void EnsureWindowClassRegistered();
    void CreateOrActivate(HWND parent);
    void EnsureCommonControlsInitialized();
    void CreateChildControls(HWND hwnd);
    void SaveDetailPlacement() const;
    void SetAllControlFonts() const;
    void RefreshView(bool updateControlText = true);
    void ToggleView();
    void ToggleRefreshPaused();
    bool IsRefreshPaused() const;
    void ExportSelectedRange();
    void ShowDetails();
    INT_PTR ShowText(const std::wstring& text, const wchar_t* title, const wchar_t* action = nullptr, size_t selection = 0);
    std::wstring BuildDetailsText() const;
    void UpdateSummaryContent() const;
    void ApplyLanguageTexts(CHistoryTrafficStore::DisplayLanguage language);
    void UpdateFollowRange();
    void RestoreTotalRange();
    void ApplyQuickRange(int button_id);
    void ApplyCurrentRangeToControls();
    void ShowTotalViewControls(bool show);
    void ShowPauseRefreshButton(bool show);
    void UpdateViewSpecificControls();
    void UpdateWindowTitle();
    void UpdateButtonText();
    void EnsureColumnsForCurrentView(CHistoryTrafficStore::DisplayLanguage language);
    void RebuildColumnsForView(ViewMode view_mode);
    std::wstring GetColumnTitleText(int column_index, const wchar_t* base_title) const;
    void SaveCurrentColumnWidths();
    void FillRealtimeView();
    void FillTotalView();
    void FillAppRows(const std::vector<CProcNetPlugin::AppTrafficEntry>& apps, const CHistoryTrafficStore::IpTotals& remotes);
    bool ToggleIpDetails(int row);
    bool IsExpansionArrow(HWND body, int x) const;
    void SyncCompactIpRows(bool expanded);
    void LayoutCompactIpRows();
    void EnsureListItemCount(int item_count);
    void UpsertListRow(int row, int image_index, const std::vector<std::wstring>& columns);
    void EnsureImageList();
    int GetIconIndex(const std::wstring& exe_name, const std::wstring& exe_path);
    void LoadIconsInBackground();
    void ApplyLoadedIcons();
    const std::wstring& DisplayName(const CProcNetPlugin::AppTrafficEntry& app, bool original) const;
    void StopIconWorker();
    int AddIconToImageList(HICON icon);
    HICON LoadSmallExeIcon(const std::wstring& exe_path) const;
    HICON LoadDefaultExeIcon() const;
    void ApplyRangeControls();
    void ResizeChildren(int width, int height);
    int GetSummaryHeight(int width) const;
    struct LayoutBatch;
    void LayoutTopControls(int width, LayoutBatch& moves);
    void LayoutRangeControls(int width, LayoutBatch& moves);
    void LayoutBottomControls(int width, int height, LayoutBatch& moves);
    void LayoutListControl(int width, int height, LayoutBatch& moves);
    void FitTableColumns();
    void ApplyAppearance();
    LRESULT DrawTable(NMHDR* header) const;
    void DrawProgramRow(const DRAWITEMSTRUCT& item) const;
    void PaintWidget(HDC dc, RECT area);
    bool PresentWidget();
    bool UpdateWidgetSkin(const std::wstring& path, SIZE size, bool keepPreviousOnError);
    void SetWidgetPassThrough(bool enabled);
    void ClearList();
    void SetListText(int row, int column, const wchar_t* text);
    void SetWindowTextIfPresent(HWND control, const wchar_t* text) const;
    void UpdateSortState(int clicked_column);
    void SortApps(std::vector<CProcNetPlugin::AppTrafficEntry>& apps) const;
    static int CompareText(const std::wstring& left, const std::wstring& right);
    bool IsInteractiveControlActive() const;
    void ShowRowMenu(int row, POINT screen);
    void OpenProgramLocation(std::wstring path, bool directory);
    void CheckProgramLocation();
    CHistoryTrafficStore::DateTimeRange GetSelectedRange() const;
    CHistoryTrafficStore::DisplayLanguage GetSelectedLanguage() const;
    bool HandleCommand(WORD command_id, WORD notify_code);
    bool HandleNotify(NMHDR* header);
    bool HandleRefreshTimer(WPARAM timer_id);
    void OnWindowCreated(HWND hwnd);
    void OnWindowDestroyed(HWND hwnd);
    void HideWindow();
    void ResetControlHandles();
    LRESULT HandleMessage(HWND hwnd, UINT message, WPARAM w_param, LPARAM l_param);

    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT message, WPARAM w_param, LPARAM l_param);
    static LRESULT CALLBACK WidgetWndProc(HWND hwnd, UINT message, WPARAM w_param, LPARAM l_param);
    static LRESULT CALLBACK CompactIpListProc(HWND hwnd, UINT message, WPARAM w_param, LPARAM l_param, UINT_PTR, DWORD_PTR);
    static LRESULT CALLBACK SummarySubclassProc(HWND hwnd, UINT message, WPARAM w_param, LPARAM l_param,
        UINT_PTR subclass_id, DWORD_PTR reference);

private:
    CProcNetPlugin& m_plugin;
    HWND m_hwnd;
    HWND m_widget{};
    HWND m_widgetBody{};
    int m_widgetFirstRow{};
    int m_widgetRateWidth{};
    int m_widgetRow{};
    int m_widgetTransparency{};
    SIZE m_widgetSkinSize{};
    std::wstring m_widgetSkinPath;
    std::vector<DWORD> m_widgetSkin;
    HFONT m_widgetBoldFont{};
    HWND m_list;
    HWND m_compactIpList{};
    HWND m_toggleViewButton;
    HWND m_liveViewButton{};
    HWND m_optionsButton{};
    HWND m_pauseRefreshButton;
    HWND m_startLabel;
    HWND m_startDatePicker;
    HWND m_startTimePicker;
    HWND m_endLabel;
    HWND m_endDatePicker;
    HWND m_endTimePicker;
    HWND m_exportButton;
    HWND m_detailsButton{};
    HWND m_summaryToggle{};
    bool m_totalSummaryExpanded{};
    bool m_detailMaximized{};
    HWND m_dayRangeButton;
    HWND m_weekRangeButton;
    HWND m_monthRangeButton;
    HWND m_yearRangeButton;
    HWND m_summary;
    HWND m_summaryContent{};
    bool m_totalRangeInitialized{};
    bool m_totalRefreshPaused{};
    HFONT m_font{};
    HFONT m_headerFont{};
    HFONT m_symbolFont{};
    HBRUSH m_canvasBrush{};
    COLORREF m_accent{};
    bool m_highContrast{};
    int m_lineHeight{ 13 };
    CProcNetPlugin::TotalsSummary m_totals{};
    std::wstring m_summaryText;
    int m_followQuickRangeId{};
    HIMAGELIST m_smallImageList;
    ViewMode m_viewMode;
    ViewMode m_lastBuiltView;
    CHistoryTrafficStore::DisplayLanguage m_lastBuiltLanguage;
    bool m_refreshPaused;
    bool m_ipAutoPaused{}, m_liveFrameValid{}, m_sizing{};
    bool m_hideAnonymousPidItems;
    int m_sortColumn;
    SortDirection m_sortDirection;
    std::vector<int> m_realtimeColumnWidths;
    std::vector<int> m_totalColumnWidths;
    int m_realtimeStretchColumn{ 1 }, m_totalStretchColumn{ 1 };
    struct AppAppearance
    {
        int iconIndex;
        std::wstring name;
        std::wstring path;
        ULONGLONG retryAt{};
    };
    std::unordered_map<std::wstring, AppAppearance> m_appAppearance;
    bool m_originalNames{};
    bool m_programMenuOpen{};
    struct ProgramLocationResult;
    std::shared_ptr<ProgramLocationResult> m_programLocation;
    int m_defaultIconIndex;
    bool m_settingRangeControls{ false };
    struct IconRequest
    {
        std::wstring key;
        std::wstring name;
        std::wstring path;
    };
    struct IconResult
    {
        std::wstring key;
        HICON icon{};
        std::wstring name;
        std::wstring path;
    };
    std::vector<std::wstring> m_rowIconKeys;
    std::vector<std::wstring> m_rowAppIds;
    std::wstring m_expandedApp;
    std::vector<CProcNetPlugin::AppTrafficEntry> m_liveFrame;
    CHybridTrafficCollector::RemoteSnapshot m_liveRemotes;
    std::thread m_iconWorker;
    std::mutex m_iconMutex;
    std::condition_variable m_iconWake;
    HWND m_iconTarget{};
    std::deque<IconRequest> m_iconRequests;
    std::deque<IconResult> m_iconResults;
    bool m_stopIconWorker{ false };
};

// Every private symbol traytray_shell.dll resolves from the symbol cache, per image. Single source of truth:
// the hook code references these constants, and `shelldev bundle` trims full caches to exactly these names
// (symbols/ at the repo root), so the bundled caches cannot drift from the code.
// Names are the undecorated form written by the cache builders (UNDNAME_NO_PTR64, " __ptr64" removed);
// comparison collapses runs of spaces and trims.
#pragma once

#include <cstddef>

namespace tt::symbols {

// ---- taskbar.dll (explorer, all required: one drifted symbol refuses the whole explorer side)
inline constexpr wchar_t kCTaskBandSiteVftable[] = LR"(const CTaskBand::`vftable'{for `ITaskListWndSite'})";
inline constexpr wchar_t kCSecondaryTaskBandSiteVftable[] = LR"(const CSecondaryTaskBand::`vftable'{for `ITaskListWndSite'})";
inline constexpr wchar_t kCTaskBandGetTaskbarHost[] =
    LR"(public: virtual class std::shared_ptr<class TaskbarHost> __cdecl CTaskBand::GetTaskbarHost(void)const )";
inline constexpr wchar_t kCSecondaryTaskBandGetTaskbarHost[] =
    LR"(public: virtual class std::shared_ptr<class TaskbarHost> __cdecl CSecondaryTaskBand::GetTaskbarHost(void)const )";
inline constexpr wchar_t kTaskbarHostFrameHeight[] = LR"(public: int __cdecl TaskbarHost::FrameHeight(void)const )";
inline constexpr wchar_t kRefCountBaseDecref[] = LR"(public: void __cdecl std::_Ref_count_base::_Decref(void))";
inline constexpr wchar_t kTrayUIStartTaskbar[] = LR"(public: virtual void __cdecl TrayUI::StartTaskbar(void))";
inline constexpr wchar_t kTrayUISetStuckMonitor[] = LR"(public: long __cdecl TrayUI::_SetStuckMonitor(struct HMONITOR__ *))";
inline constexpr wchar_t kCSecondaryTrayGetTrayWindow[] = LR"(public: virtual struct HWND__ * __cdecl CSecondaryTray::GetTrayWindow(void))";
inline constexpr wchar_t kCSecondaryTrayInitModelAndHost[] =
    LR"(public: virtual void __cdecl CSecondaryTray::InitModelAndHost(struct winrt::WindowsUdk::UI::Shell::TaskbarModel))";

// ---- SystemTray.dll (Taskbar.View.dll before 2604.x; explorer, all optional: a drifted one loses only that fix)
inline constexpr wchar_t kGetInvocationPointRelativeToScreen[] =
    LR"(private: struct winrt::Windows::Foundation::Point __cdecl winrt::SystemTray::implementation::NotificationAreaIconsDataModel::GetInvocationPointRelativeToScreen(struct winrt::Windows::Foundation::Point const &))";
inline constexpr wchar_t kGetIconBoundsRelativeToScreen[] =
    LR"(private: struct winrt::Windows::Foundation::Rect __cdecl winrt::SystemTray::implementation::NotificationAreaIconsDataModel::GetIconBoundsRelativeToScreen(struct winrt::Windows::Foundation::Rect const &))";
inline constexpr wchar_t kGetScreenRectFromXamlElement[] =
    LR"(struct tagRECT __cdecl GetScreenRectFromXamlElement(struct winrt::Windows::UI::Xaml::FrameworkElement,struct HWND__ *))";
inline constexpr wchar_t kDragDropScreenRectForElement[] =
    LR"(private: struct tagRECT __cdecl winrt::SystemTray::implementation::DragDropManager::ScreenRectForElement(struct winrt::Windows::UI::Xaml::FrameworkElement const &,struct HWND__ *))";
inline constexpr wchar_t kDragDropElementPointToScreenPoint[] =
    LR"(private: struct tagPOINT __cdecl winrt::SystemTray::implementation::DragDropManager::ElementPointToScreenPoint(struct winrt::SystemTray::implementation::NotifyIconView const &,struct HWND__ *,struct winrt::Windows::UI::Xaml::Input::PointerRoutedEventArgs const &))";
inline constexpr wchar_t kDragDropHitTestChevron[] =
    LR"(private: bool __cdecl winrt::SystemTray::implementation::DragDropManager::HitTestChevron(struct tagPOINT))";

// ---- ControlCenter.dll (ShellHost, all required for Quick Settings)
inline constexpr wchar_t kGetPrimaryMonitorRect[] = L"struct tagRECT __cdecl ControlCenterUtilities::GetPrimaryMonitorRect(void)";
inline constexpr wchar_t kGetPrimaryMonitorWorkArea[] =
    L"struct tagRECT __cdecl ControlCenterUtilities::GetPrimaryMonitorWorkArea(void)";
inline constexpr wchar_t kGetPrimaryMonitorDPI[] = L"unsigned int __cdecl ControlCenterUtilities::GetPrimaryMonitorDPI(void)";
inline constexpr wchar_t kShowAndPositionWindow[] =
    L"private: void __cdecl winrt::ControlCenter::ControlCenterApplication::ShowAndPositionWindow(void)";

struct Required {
    const wchar_t* name;
    bool optional;
};

inline constexpr Required kTaskbarDll[] = {
    {kCTaskBandSiteVftable, false},        {kCSecondaryTaskBandSiteVftable, false}, {kCTaskBandGetTaskbarHost, false},
    {kCSecondaryTaskBandGetTaskbarHost, false}, {kTaskbarHostFrameHeight, false},     {kRefCountBaseDecref, false},
    {kTrayUIStartTaskbar, false},          {kTrayUISetStuckMonitor, false},         {kCSecondaryTrayGetTrayWindow, false},
    {kCSecondaryTrayInitModelAndHost, false},
};

inline constexpr Required kSystemTrayDll[] = {
    {kGetInvocationPointRelativeToScreen, true}, {kGetIconBoundsRelativeToScreen, true},
    {kGetScreenRectFromXamlElement, true},       {kDragDropScreenRectForElement, true},
    {kDragDropElementPointToScreenPoint, true},  {kDragDropHitTestChevron, true},
};

inline constexpr Required kControlCenterDll[] = {
    {kGetPrimaryMonitorRect, false},
    {kGetPrimaryMonitorWorkArea, false},
    {kGetPrimaryMonitorDPI, false},
    {kShowAndPositionWindow, false},
};

// Images whose caches the controller prepares (src/controller/symbols.cpp SymbolImages) and what the DLL needs
// from each. explorer.exe/ShellHost.exe need nothing today: their bundled caches are empty files, which only tell
// the controller there is nothing to resolve.
struct ImageSymbols {
    const wchar_t* image;  // lowercase file name, as in the cache file name
    const Required* names;
    size_t count;
};

inline constexpr ImageSymbols kImages[] = {
    {L"taskbar.dll", kTaskbarDll, sizeof(kTaskbarDll) / sizeof(kTaskbarDll[0])},
    {L"systemtray.dll", kSystemTrayDll, sizeof(kSystemTrayDll) / sizeof(kSystemTrayDll[0])},
    {L"taskbar.view.dll", kSystemTrayDll, sizeof(kSystemTrayDll) / sizeof(kSystemTrayDll[0])},
    {L"controlcenter.dll", kControlCenterDll, sizeof(kControlCenterDll) / sizeof(kControlCenterDll[0])},
    {L"explorer.exe", nullptr, 0},
    {L"shellhost.exe", nullptr, 0},
};

}  // namespace tt::symbols

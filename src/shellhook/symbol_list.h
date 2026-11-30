// Every private symbol traytray_shell.dll resolves from the symbol cache, per image. Single source of truth:
// the hook code references these constants, and `shelldev bundle` trims full caches to exactly these names
// (symbols/ at the repo root), so the bundled caches cannot drift from the code.
// Names are the undecorated form written by the cache builders (UNDNAME_NO_PTR64, " __ptr64" removed);
// comparison collapses runs of spaces and trims.
#pragma once

#include <cstddef>

namespace tt::symbols {

// ---- taskbar.dll, tray copy (explorer, all required: one drifted symbol refuses the whole explorer side)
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

// ---- taskbar.dll, "pins on every taskbar" (pins_mod.cpp). Its own group: a drifted name turns only that feature off.
inline constexpr wchar_t kCTaskGroupGetAppID[] = LR"(public: virtual unsigned short const * __cdecl CTaskGroup::GetAppID(void))";
inline constexpr wchar_t kCTaskGroupGetFlags[] = LR"(public: virtual unsigned long __cdecl CTaskGroup::GetFlags(void)const )";
inline constexpr wchar_t kCTaskGroupGetShortcutIDList[] =
    LR"(public: virtual struct _ITEMIDLIST_ABSOLUTE const * __cdecl CTaskGroup::GetShortcutIDList(void))";
inline constexpr wchar_t kCTaskGroupGetItemFromWindow[] =
    LR"(public: virtual long __cdecl CTaskGroup::GetItemFromWindow(struct HWND__ *,struct ITaskItem * *))";
inline constexpr wchar_t kCTaskGroupVftable[] = LR"(const CTaskGroup::`vftable'{for `ITaskGroup'})";
inline constexpr wchar_t kCTaskListWndTaskCreated[] =
    LR"(public: virtual long __cdecl CTaskListWnd::TaskCreated(struct ITaskGroup *,struct ITaskItem *))";
inline constexpr wchar_t kCTaskListWndTaskCreatedInternal[] =
    LR"(protected: long __cdecl CTaskListWnd::_TaskCreated(struct ITaskGroup *,struct ITaskItem *,int))";
inline constexpr wchar_t kCTaskListWndTaskInclusionChanged[] =
    LR"(public: virtual long __cdecl CTaskListWnd::TaskInclusionChanged(struct ITaskGroup *,struct ITaskItem *))";
inline constexpr wchar_t kCTaskListWndTaskDestroyed[] =
    LR"(public: virtual long __cdecl CTaskListWnd::TaskDestroyed(struct ITaskGroup *,struct ITaskItem *))";
inline constexpr wchar_t kCTaskListWndGetMonitor[] = LR"(public: virtual struct HMONITOR__ * __cdecl CTaskListWnd::GetMonitor(void))";
inline constexpr wchar_t kCTaskListWndIsTaskAllowed[] = LR"(public: virtual bool __cdecl CTaskListWnd::IsTaskAllowed(struct ITaskItem *))";
inline constexpr wchar_t kCTaskListWndGetTBGroupFromGroup[] =
    LR"(protected: struct ITaskBtnGroup * __cdecl CTaskListWnd::_GetTBGroupFromGroup(struct ITaskGroup *,int *))";
inline constexpr wchar_t kCTaskListWndGetButtonGroupCount[] = LR"(public: virtual int __cdecl CTaskListWnd::GetButtonGroupCount(void))";
inline constexpr wchar_t kCTaskListWndVftableUI[] = LR"(const CTaskListWnd::`vftable'{for `ITaskListUI'})";
inline constexpr wchar_t kCTaskListWndVftableWnd[] = LR"(const CTaskListWnd::`vftable'{for `CImpWndProc'})";
inline constexpr wchar_t kCTaskListWndVftableSite[] = LR"(const CTaskListWnd::`vftable'{for `ITaskListSite'})";
inline constexpr wchar_t kCTaskListWndVftableDrop[] = LR"(const CTaskListWnd::`vftable'{for `IDropTarget'})";
inline constexpr wchar_t kCTaskListWndVftableCapture[] = LR"(const CTaskListWnd::`vftable'{for `IStateCapture'})";
inline constexpr wchar_t kCTaskListWndVftableObject[] = LR"(const CTaskListWnd::`vftable'{for `IObjectWithSite'})";
inline constexpr wchar_t kCTaskListWndVftableUnknown[] = LR"(const CTaskListWnd::`vftable'{for `CTaskUnknown'})";
inline constexpr wchar_t kCTaskBtnGroupGetNumItems[] = LR"(public: virtual int __cdecl CTaskBtnGroup::GetNumItems(void))";
inline constexpr wchar_t kCTaskBtnGroupGetTaskItem[] = LR"(public: virtual struct ITaskItem * __cdecl CTaskBtnGroup::GetTaskItem(int))";
inline constexpr wchar_t kCWindowTaskItemGetWindow[] = LR"(public: virtual struct HWND__ * __cdecl CWindowTaskItem::GetWindow(void))";
inline constexpr wchar_t kCWindowTaskItemVftable[] = LR"(const CWindowTaskItem::`vftable'{for `ITaskItem'})";
inline constexpr wchar_t kCImmersiveTaskItemGetWindow[] = LR"(public: virtual struct HWND__ * __cdecl CImmersiveTaskItem::GetWindow(void))";
inline constexpr wchar_t kCImmersiveTaskItemVftable[] = LR"(const CImmersiveTaskItem::`vftable'{for `ITaskItem'})";
inline constexpr wchar_t kCTaskBandLaunch[] =
    LR"(public: virtual long __cdecl CTaskBand::Launch(struct ITaskGroup *,struct tagPOINT const &,enum LaunchFromTaskbarOptions))";
inline constexpr wchar_t kCTaskBandHandleMonitorChanged[] = LR"(protected: void __cdecl CTaskBand::_HandleMonitorChanged(struct HWND__ *))";
// separate pins per taskbar (jump list, pin events)
inline constexpr wchar_t kCTaskGroupUpdateFlags[] = LR"(public: virtual long __cdecl CTaskGroup::UpdateFlags(unsigned long,unsigned long))";
inline constexpr wchar_t kCTaskListWndShowJumpView[] =
    LR"(public: virtual long __cdecl CTaskListWnd::ShowJumpView(struct ITaskGroup *,struct ITaskItem *,bool))";
inline constexpr wchar_t kCTaskBandEnumPinnedItems[] = LR"(protected: long __cdecl CTaskBand::_EnumPinnedItems(bool,bool,bool))";
inline constexpr wchar_t kCTaskListWndSetRelativeTaskOrder[] =
    LR"(public: virtual void __cdecl CTaskListWnd::SetRelativeTaskOrder(struct ITaskGroup *,int))";
inline constexpr wchar_t kCTaskListWndHandleTaskGroupPinned[] =
    LR"(public: virtual void __cdecl CTaskListWnd::HandleTaskGroupPinned(struct ITaskGroup *))";
inline constexpr wchar_t kCTaskListWndHandleTaskGroupUnpinned[] =
    LR"(public: virtual void __cdecl CTaskListWnd::HandleTaskGroupUnpinned(struct ITaskGroup *))";
inline constexpr wchar_t kCTaskBandInsertPinnedItem[] =
    LR"(public: virtual long __cdecl CTaskBand::InsertPinnedItem(struct ITaskListUI *,struct IDataObject *,struct ITaskGroup *,int))";
// button order per taskbar
inline constexpr wchar_t kCTaskGroupGetVisualOrder[] = LR"(public: virtual int __cdecl CTaskGroup::GetVisualOrder(void))";
inline constexpr wchar_t kCTaskListWndUpdateVisualTaskOrder[] =
    LR"(public: virtual void __cdecl CTaskListWnd::UpdateVisualTaskOrder(struct ITaskGroup *,int))";
inline constexpr wchar_t kCTaskListWndCreateTBGroup[] =
    LR"(protected: struct ITaskBtnGroup * __cdecl CTaskListWnd::_CreateTBGroup(struct ITaskGroup *,int))";
inline constexpr wchar_t kCTaskListWndPersistVisualOrder[] = LR"(protected: void __cdecl CTaskListWnd::_PersistVisualOrder(void))";

// ---- Taskbar.View.dll (explorer, pins: drag a pin to another taskbar, label fix; all optional)
inline constexpr wchar_t kTaskListButtonDragStarted[] =
    LR"(private: void __cdecl winrt::Taskbar::implementation::TaskListButton::OnDragStartedGesture(struct winrt::Windows::Foundation::Point))";
inline constexpr wchar_t kTaskListButtonDragCompleted[] =
    LR"(private: void __cdecl winrt::Taskbar::implementation::TaskListButton::OnDragCompletedGesture(void))";
inline constexpr wchar_t kTaskListButtonGetPositionInSet[] =
    LR"(public: int __cdecl winrt::Taskbar::implementation::TaskListButton::GetPositionInSet(void))";
inline constexpr wchar_t kTaskListButtonHasLabel[] = LR"(public: void __cdecl winrt::Taskbar::implementation::TaskListButton::HasLabel(bool))";
inline constexpr wchar_t kTaskListButtonPrepared[] = LR"(public: void __cdecl winrt::Taskbar::implementation::TaskListButton::Prepared(bool))";

// ---- twinui.pcshell.dll (sihost.exe and explorer, separate pins: unpin from one taskbar only; all optional)
inline constexpr wchar_t kCPinnedListGetAppIDForPinnedItem[] =
    LR"(public: virtual long __cdecl CPinnedList::GetAppIDForPinnedItem(struct _ITEMIDLIST const __unaligned *,unsigned short * *))";
inline constexpr wchar_t kCPinnedListModify[] =
    LR"(public: virtual long __cdecl CPinnedList::Modify(struct _ITEMIDLIST const __unaligned *,struct _ITEMIDLIST const __unaligned *,enum PINNEDLISTMODIFYCALLER))";
inline constexpr wchar_t kPinManagerPinItemFromTrustedCaller[] =
    LR"(public: virtual long __cdecl winrt::Windows::Internal::Shell::implementation::PinManager::PinItemFromTrustedCaller(struct _ITEMIDLIST const __unaligned *,enum PINNEDLISTMODIFYCALLER))";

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
    // Pins on every taskbar: optional for the bundle (the DLL turns only that feature off when one is missing).
    {kCTaskGroupGetAppID, true},           {kCTaskGroupGetFlags, true},             {kCTaskGroupGetShortcutIDList, true},
    {kCTaskGroupGetItemFromWindow, true},  {kCTaskGroupVftable, true},              {kCTaskListWndTaskCreated, true},
    {kCTaskListWndTaskCreatedInternal, true}, {kCTaskListWndTaskInclusionChanged, true}, {kCTaskListWndTaskDestroyed, true},
    {kCTaskListWndGetMonitor, true},       {kCTaskListWndIsTaskAllowed, true},      {kCTaskListWndGetTBGroupFromGroup, true},
    {kCTaskListWndGetButtonGroupCount, true}, {kCTaskListWndVftableUI, true},       {kCTaskListWndVftableWnd, true},
    {kCTaskListWndVftableSite, true},      {kCTaskListWndVftableDrop, true},        {kCTaskListWndVftableCapture, true},
    {kCTaskListWndVftableObject, true},    {kCTaskListWndVftableUnknown, true},     {kCTaskBtnGroupGetNumItems, true},
    {kCTaskBtnGroupGetTaskItem, true},     {kCWindowTaskItemGetWindow, true},       {kCWindowTaskItemVftable, true},
    {kCImmersiveTaskItemGetWindow, true},  {kCImmersiveTaskItemVftable, true},      {kCTaskBandLaunch, true},
    {kCTaskBandHandleMonitorChanged, true},
    {kCTaskGroupUpdateFlags, true},        {kCTaskListWndShowJumpView, true},       {kCTaskBandEnumPinnedItems, true},
    {kCTaskListWndSetRelativeTaskOrder, true}, {kCTaskListWndHandleTaskGroupPinned, true},
    {kCTaskListWndHandleTaskGroupUnpinned, true}, {kCTaskBandInsertPinnedItem, true}, {kCTaskGroupGetVisualOrder, true},
    {kCTaskListWndUpdateVisualTaskOrder, true}, {kCTaskListWndCreateTBGroup, true}, {kCTaskListWndPersistVisualOrder, true},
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

// Taskbar.View.dll: the SystemTray names (builds before 2604.x) plus the task button names used by the pins feature.
inline constexpr Required kTaskbarViewDll[] = {
    {kGetInvocationPointRelativeToScreen, true}, {kGetIconBoundsRelativeToScreen, true},
    {kGetScreenRectFromXamlElement, true},       {kDragDropScreenRectForElement, true},
    {kDragDropElementPointToScreenPoint, true},  {kDragDropHitTestChevron, true},
    {kTaskListButtonDragStarted, true},          {kTaskListButtonDragCompleted, true},
    {kTaskListButtonGetPositionInSet, true},     {kTaskListButtonHasLabel, true},
    {kTaskListButtonPrepared, true},
};

inline constexpr Required kTwinuiPcshellDll[] = {
    {kCPinnedListGetAppIDForPinnedItem, true},
    {kCPinnedListModify, true},
    {kPinManagerPinItemFromTrustedCaller, true},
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
    {L"taskbar.view.dll", kTaskbarViewDll, sizeof(kTaskbarViewDll) / sizeof(kTaskbarViewDll[0])},
    {L"controlcenter.dll", kControlCenterDll, sizeof(kControlCenterDll) / sizeof(kControlCenterDll[0])},
    {L"twinui.pcshell.dll", kTwinuiPcshellDll, sizeof(kTwinuiPcshellDll) / sizeof(kTwinuiPcshellDll[0])},
    {L"explorer.exe", nullptr, 0},
    {L"shellhost.exe", nullptr, 0},
};

}  // namespace tt::symbols

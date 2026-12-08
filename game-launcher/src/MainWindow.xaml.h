#pragma once
#include "MainWindow.g.h"
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include "LauncherCore.h"
#include "NativeCore.h"
#include "Session.h"
#include "UpdateSupport.h"
namespace winrt::GameLauncher::implementation {
struct MainWindow:MainWindowT<MainWindow>{
    MainWindow();
    void OnLoaded(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnAddClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnRenameClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnDeleteClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnGameBrowse(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnLaunchBrowse(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnLaunchClear(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnArgumentsLostFocus(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnShadeToggled(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnWaitToggled(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnInjectorBrowse(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnUseLocal(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnInstallShade(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnResourceClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnLogsClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnStartClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnSourceChanged(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnTestUpdatesToggled(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnCheckClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnDataClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnCancelClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnAccountAddClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnAccountUpdateClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnAccountRenameClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnAccountDeleteClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnAccountSwitchClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnAccountRestoreClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnAccountRefreshClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnAccountSelectionChanged(IInspectable const&,Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const&);
    void OnFpsRepairClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnFpsToggleChanged(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnFpsNumberChanged(IInspectable const&,Microsoft::UI::Xaml::Controls::NumberBoxValueChangedEventArgs const&);
    void OnFpsSliderChanged(IInspectable const&,Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const&);
private:
    bool trayAdded{},exitRequested{};
    UINT taskbarCreated{};
    void InitTray();
    void RemoveTray() noexcept;
    void RestoreWindow();
    void TrayMenu();
    void SaveWindowPlacement() noexcept;
    void RestoreWindowPlacement() noexcept;
    static LRESULT CALLBACK TraySubclass(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);
    gas::AppCore m_core;
    gas::CurrentState m_currentState;
    gas::RegistrySnapshot m_lastRenderedSnapshot{};
    bool m_haveRenderedSnapshot{},m_initialized{},m_rebuildingAccounts{},m_settlementRunning{},m_settlementFailed{},m_operationBusy{},m_gameWasRunning{};
    int m_selectedIndex{-1};
    ULONGLONG m_accountNextProbe{};
    bool m_fpsControlsReady{},m_syncingFpsControls{},m_fpsEnabled{},m_fpsComponentInstalled{},m_componentsChecked{},m_appExiting{},m_fpsRestartPending{},m_fpsConfigWriteFailed{},m_fpsWorkerLaunchFailed{};
    int m_fpsTarget{120};
    HANDLE m_fpsWorkerProcess{};
    std::filesystem::path m_fpsConfigPath,m_fpsStatusPath;
    bool IsGenshin(gas::Session const*) const;
    void InitializeAccounts();
    void AccountTick();
    void RefreshAccountLayout();
    void RefreshUi(bool rebuildAccounts=true,bool showRefreshStatus=false);
    gas::CurrentState ClassifyProbe(gas::CurrentProbe const&,bool);
    static bool IdentitySnapshotEquals(gas::RegistrySnapshot const&,gas::RegistrySnapshot const&) noexcept;
    Microsoft::UI::Xaml::Controls::ListViewItem BuildAccountItem(int);
    void RebuildAccounts();
    void UpdateButtonStates();
    bool IsInteractionBlocked() const;
    bool BackupCredential(gas::AccountProfile const&);
    void RemoveCredentialBackup(gas::AccountProfile const&) noexcept;
    winrt::fire_and_forget SettleAndReconcileAsync(bool);
    winrt::fire_and_forget AddCurrentAsync();
    winrt::fire_and_forget UpdateSelectedAsync();
    winrt::fire_and_forget RenameSelectedAsync();
    winrt::fire_and_forget DeleteSelectedAsync();
    winrt::fire_and_forget SwitchSelectedAsync(bool);
    winrt::fire_and_forget RestoreAsync();
    winrt::Windows::Foundation::IAsyncOperation<bool> LaunchConfiguredGameAsync();
    winrt::Windows::Foundation::IAsyncOperation<winrt::hstring> PromptTextAsync(std::wstring const&,std::wstring const&,std::wstring const&,std::wstring const&);
    winrt::Windows::Foundation::IAsyncOperation<bool> ConfirmAsync(std::wstring const&,std::wstring const&,std::wstring const&);
    winrt::Windows::Foundation::IAsyncAction ShowMessageAsync(std::wstring const&,std::wstring const&);
    void SetStatus(std::wstring const&);
    void InitializeFpsControls();
    void SaveFpsSettings();
    void UpdateFpsInputs();
    void EnsureFpsWorkerRunning();
    void RefreshFpsStatus();
    void SetFpsStatus(std::wstring const&);
    void CloseFpsWorkerHandle();
    void DisableUnavailableFps();
    void RefreshLaunchSettingsUi();
    winrt::fire_and_forget RepairFpsAsync();
    HWND WindowHandle() {return Hwnd();}
    std::filesystem::path root;
    gas::Preferences prefs;
    std::vector<std::unique_ptr<gas::Session>> sessions;
    gas::Session* current{};
    Microsoft::UI::Dispatching::DispatcherQueueTimer timer{nullptr},updateTimer{nullptr};
    std::shared_ptr<gas::updates::DownloadControl> control;
    std::optional<gas::updates::Package> latestShade;
    bool initialized{},syncing{},dialogOpen{},checking{},installing{},closing{},handoff{};
    HWND Hwnd();
    std::wstring Browse();
    void Open(std::filesystem::path const&);
    void StorePrefs();
    void AddSession(gas::Profile);
    bool Conflict(gas::Session const&)const;
    void RebuildNav();
    void MoveProfile(std::wstring const&,std::wstring const&,bool);
    void BeginProfileDrag(std::wstring const&,Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const&);
    void TrackProfileDrag();
    void EndProfileDrag();
    void RefreshStatusBar();
    Microsoft::UI::Dispatching::DispatcherQueueTimer profileDragTimer{nullptr};
    std::wstring draggedId,credentialStatus,globalStatus;
    POINT dragStartScreen{};
    Windows::Foundation::Point dragStartRoot{};
    bool profileDragging{};
    void Select(gas::Session*);
    void ShowSettings();
    void RefreshFields();
    void RefreshState();
    void RefreshSource();
    std::wstring offered;
    void SaveArguments();
    bool Save(gas::Profile);
    void Tick();
    bool RunningOrLaunching()const;
    void SetProgress(std::wstring const&,double);
    void FinishProgress();
    gas::updates::Progress Reporter(std::shared_ptr<gas::updates::DownloadControl> const&);
    winrt::Windows::Foundation::IAsyncOperation<bool> Dialog(std::wstring const&,std::wstring const&,std::wstring const& action={});
    winrt::fire_and_forget EditAsync(bool);
    winrt::fire_and_forget DeleteAsync();
    winrt::fire_and_forget CheckAsync(bool);
    winrt::fire_and_forget UpdateAsync(gas::updates::Package);
    winrt::fire_and_forget InstallAsync();
};
}
namespace winrt::GameLauncher::factory_implementation{
struct MainWindow:MainWindowT<MainWindow,implementation::MainWindow>{};
}

#pragma once
#include "MainWindow.g.h"
#include "NativeCore.h"

namespace winrt::GenshinAccountSwitcher::implementation
{
    struct MainWindow : MainWindowT<MainWindow>
    {
        MainWindow();
        void RestoreFromTray();

        void OnWindowActivated(IInspectable const&, Microsoft::UI::Xaml::WindowActivatedEventArgs const&);
        void OnRootLoaded(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnRefreshClick(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnAccountSelectionChanged(IInspectable const&, Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const&);
        void OnAddClick(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnUpdateClick(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnRenameClick(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnDeleteClick(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnSwitchClick(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnSwitchLaunchClick(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnFpsToggleChanged(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnFpsNumberChanged(IInspectable const&, Microsoft::UI::Xaml::Controls::NumberBoxValueChangedEventArgs const&);
        void OnFpsSliderChanged(IInspectable const&, Microsoft::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const&);
        void OnRestoreClick(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnSelectGamePathClick(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnReShadeToggleChanged(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnReShadeAutoWaitChanged(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnOpenReShadeDirectoryClick(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnComponentDownloadClick(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnCheckUpdateClick(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnDownloadSourceClick(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnCancelDownloadClick(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnReShadeUpdateClick(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnOpenDataDirectoryClick(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
        void OnOpenLogClick(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);

    private:
        struct AccountVisual
        {
            Microsoft::UI::Xaml::Controls::ListViewItem item{ nullptr };
            Microsoft::UI::Xaml::Controls::Border card{ nullptr };
            Microsoft::UI::Xaml::Controls::Border badge{ nullptr };
            Microsoft::UI::Xaml::Controls::TextBlock badgeText{ nullptr };
        };

        gas::AppCore m_core;
        gas::CurrentState m_currentState;
        gas::RegistrySnapshot m_lastRenderedSnapshot{};
        bool m_haveRenderedSnapshot{ false };
        std::vector<AccountVisual> m_visuals;
        int m_selectedIndex{ -1 };
        bool m_initialized{ false };
        bool m_firstActivation{ true };
        bool m_rebuildingAccounts{ false };
        bool m_gameWasRunning{ false };
        bool m_settlementRunning{ false };
        bool m_settlementFailed{ false };
        bool m_lastObservedGameRunning{ false };
        bool m_launchPending{ false };
        ULONGLONG m_launchPendingDeadline{ 0 };
        bool m_operationBusy{ false };
        int m_runtimePollTicks{ 0 };
        bool m_fpsControlsReady{ false };
        bool m_syncingFpsControls{ false };
        bool m_fpsEnabled{ false };
        bool m_refreshingReShade{ false };
        bool m_localReShadeInstalled{ false };
        bool m_reShadeAutoWait{ false };
        bool m_reShadeEnabled{ false };
        bool m_reShadeStarting{ false };
        bool m_reShadeRetryBlocked{ false };
        bool m_reShadeSawGame{ false };
        winrt::handle m_reShadeProcess;
        winrt::handle m_reShadeJob;
        std::wstring m_reShadeError;
        Microsoft::UI::Dispatching::DispatcherQueueTimer m_reShadeTimer{ nullptr };
        bool m_fpsComponentInstalled{ false };
        bool m_updateChecking{ false };
        bool m_preferGitCode{ false };
        std::shared_ptr<gas::updates::DownloadControl> m_downloadControl;
        ULONGLONG m_nextCleanup{ 0 };
        bool m_componentsChecked{ false };
        std::wstring m_fpsIntegrityIssue, m_shadeIntegrityIssue;
        std::optional<gas::updates::Package> m_managerLatest, m_shadeLatest;
        std::wstring m_lastOfferedManager;
        Microsoft::UI::Dispatching::DispatcherQueueTimer m_updateTimer{ nullptr };
        int m_fpsTarget{ 120 };
        bool m_fpsWorkerLaunchFailed{ false };
        bool m_fpsRestartPending{ false };
        bool m_fpsConfigWriteFailed{ false };
        std::wstring m_fpsStatus;
        HANDLE m_fpsWorkerProcess{ nullptr };
        std::filesystem::path m_fpsConfigPath;
        std::filesystem::path m_fpsStatusPath;
        Microsoft::UI::Dispatching::DispatcherQueueTimer m_monitorTimer{ nullptr };

        bool m_enhancementsInitialized{ false };
        bool m_settingUnifiedStatus{ false };
        std::int64_t m_statusTextCallbackToken{ 0 };
        ULONGLONG m_statusOverrideUntil{ 0 };
        HANDLE m_trackedGameProcess{ nullptr };
        HANDLE m_gameExitWait{ nullptr };
        DWORD m_trackedGamePid{ 0 };
        Microsoft::UI::Dispatching::DispatcherQueueTimer m_processDiscoveryTimer{ nullptr };
        Microsoft::UI::Dispatching::DispatcherQueueTimer m_statusTimer{ nullptr };
        HWND m_trayWindow{ nullptr };
        UINT m_taskbarCreatedMessage{ 0 };
        bool m_trayIconAdded{ false };
        bool m_trayHidden{ false };
        bool m_trayMenuVisible{ false };
        bool m_trayMenuOpening{ false };
        int m_trayMenuCheckedIndex{ -2 };
        bool m_appExiting{ false };
        Microsoft::UI::Xaml::Window m_trayMenuWindow{ nullptr };
        Microsoft::UI::Xaml::Controls::MenuFlyoutItem m_trayMenuLaunchItem{ nullptr };
        std::vector<Microsoft::UI::Xaml::Controls::MenuFlyoutItem> m_trayMenuAccountItems;
        Microsoft::UI::Dispatching::DispatcherQueueTimer m_trayMenuDismissTimer{ nullptr };
        bool m_mainRevealPending{ false };
        int m_mainRevealFrames{ 0 };
        winrt::event_token m_mainRenderingToken{};
        Microsoft::UI::Dispatching::DispatcherQueueTimer m_mainRevealFallback{ nullptr };

        void RefreshUi(bool rebuildAccounts = true, bool showRefreshStatus = false);
        gas::CurrentState ClassifyProbe(gas::CurrentProbe const& probe, bool gameRunning);
        void RebuildAccounts();
        AccountVisual BuildAccountVisual(int index);
        void UpdateAccountVisuals();
        void UpdateButtonStates();
        bool IsInteractionBlocked() const;
        winrt::fire_and_forget LaunchGameFromUi();
        winrt::Windows::Foundation::IAsyncOperation<bool> LaunchConfiguredGameAsync();
        winrt::fire_and_forget InstallComponentAsync(bool fps, bool update = false);
        winrt::fire_and_forget CheckUpdatesAsync(bool manual);
        winrt::fire_and_forget UpdateManagerAsync(gas::updates::Package package);
        void SetComponentProgress(std::wstring const& status, double fraction);
        bool ShadeUpdateAvailable() const;
        bool ManagerUpdateAvailable() const;
        void RefreshLaunchSettingsUi();
        void DisableUnavailableFps();
        void DisableUnavailableReShade();
        winrt::Windows::Foundation::IAsyncOperation<bool> EnsureReShadeReadyAsync();
        winrt::fire_and_forget ArmReShadeAsync();
        void OnReShadeTick(Microsoft::UI::Dispatching::DispatcherQueueTimer const&, IInspectable const&);
        void StopReShadeWait() noexcept;
        void InitializeFpsControls();
        void SaveFpsSettings();
        void UpdateFpsInputs();
        void EnsureFpsWorkerRunning();
        void RefreshFpsStatus();
        void SetFpsStatus(std::wstring const& text);
        void CloseFpsWorkerHandle();
        void SetStatus(std::wstring const& text);
        void StartMonitoring();
        void OnMonitorTick(Microsoft::UI::Dispatching::DispatcherQueueTimer const&, IInspectable const&);
        HWND WindowHandle() const;
        std::wstring ChooseGameExecutable();
        void OpenPath(std::filesystem::path const& path);
        bool BackupCredential(gas::AccountProfile const& account);
        void RemoveCredentialBackup(gas::AccountProfile const& account) noexcept;
        static bool IdentitySnapshotEquals(gas::RegistrySnapshot const& a, gas::RegistrySnapshot const& b) noexcept;

        void ConfigureFixedWindow();
        void RememberWindowPosition() noexcept;
        bool m_installingComponent{ false };
        void ApplyWindowIcon();
        void StartEnhancedMonitoring();
        void DiscoverCurrentSessionGame();
        void TrackGameProcess(DWORD pid);
        void ReleaseTrackedGameProcess();
        void OnTrackedGameExited();
        void OnProcessDiscoveryTick(Microsoft::UI::Dispatching::DispatcherQueueTimer const&, IInspectable const&);
        void OnStatusTimerTick(Microsoft::UI::Dispatching::DispatcherQueueTimer const&, IInspectable const&);
        void OnStatusTextPropertyChanged(Microsoft::UI::Xaml::DependencyObject const&, Microsoft::UI::Xaml::DependencyProperty const&);
        void RefreshUnifiedStatus(bool force = false);
        std::wstring BuildBaseStatusText() const;
        void SetUnifiedStatusText(std::wstring const& text);
        bool InitializeTray();
        void AddTrayIcon();
        void RemoveTrayIcon();
        void HideToTray();
        void FinishMainRestore();
        void ShowTrayMenu();
        void HideTrayMenu();
        void BuildTrayMenu();
        void RefreshTrayMenuState();
        void OnTrayCommand(UINT command);
        static DWORD FindCurrentSessionGameProcessId();
        static VOID CALLBACK GameExitWaitCallback(PVOID context, BOOLEAN timedOut);
        static LRESULT CALLBACK WindowSubclassProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR referenceData);
        static LRESULT CALLBACK TrayPopupSubclassProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR referenceData);

        winrt::fire_and_forget SettleAndReconcileAsync(bool initialPass);
        winrt::fire_and_forget AddCurrentAsync();
        winrt::fire_and_forget UpdateSelectedAsync();
        winrt::fire_and_forget RenameSelectedAsync();
        winrt::fire_and_forget DeleteSelectedAsync();
        winrt::fire_and_forget SwitchSelectedAsync(bool launchAfter);
        winrt::fire_and_forget RestoreAsync();
        void ShowMessage(std::wstring const& title, std::wstring const& message);

        winrt::Windows::Foundation::IAsyncOperation<winrt::hstring> PromptTextAsync(
            std::wstring const& title,
            std::wstring const& message,
            std::wstring const& initial = L"",
            std::wstring const& placeholder = L"");
        winrt::Windows::Foundation::IAsyncOperation<bool> ConfirmAsync(
            std::wstring const& title,
            std::wstring const& message,
            std::wstring const& primary = L"确定");
        winrt::Windows::Foundation::IAsyncAction ShowMessageAsync(
            std::wstring const& title,
            std::wstring const& message);
    };
}

namespace winrt::GenshinAccountSwitcher::factory_implementation
{
    struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow>
    {
    };
}

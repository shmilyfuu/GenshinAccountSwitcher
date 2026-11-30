#include "pch.h"
#include "MainWindow.xaml.h"
#include "StartupDiagnostics.h"
#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif

#include <microsoft.ui.xaml.window.h>
#include <dwmapi.h>
#include <commdlg.h>
#include <shellapi.h>
#include <system_error>

#pragma comment(lib, "Dwmapi.lib")
#pragma comment(lib, "Comdlg32.lib")
#pragma comment(lib, "Shell32.lib")

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Media;
using namespace Windows::UI;

namespace
{
    SolidColorBrush MakeBrush(uint8_t a, uint8_t r, uint8_t g, uint8_t b)
    {
        return SolidColorBrush(Color{ a, r, g, b });
    }

    constexpr double kUidColumnWidth = 92.0;
    constexpr double kStatusColumnWidth = 64.0;

    Brush ThemeBrush(wchar_t const* key, Brush const& fallback)
    {
        try
        {
            auto candidate = Application::Current().Resources().TryLookup(box_value(key));
            if (auto brush = candidate.try_as<Brush>()) return brush;
        }
        catch (...) {}
        return fallback;
    }

    Thickness MakeThickness(double l, double t, double r, double b)
    {
        return Thickness{ l, t, r, b };
    }

    hstring H(std::wstring const& value) { return hstring(value); }

    std::wstring Trim(std::wstring value)
    {
        auto first = value.find_first_not_of(L" \t\r\n");
        if (first == std::wstring::npos) return {};
        auto last = value.find_last_not_of(L" \t\r\n");
        return value.substr(first, last - first + 1);
    }

    std::wstring GuidFileStem(GUID const& id)
    {
        wchar_t buffer[64]{};
        if (StringFromGUID2(id, buffer, static_cast<int>(std::size(buffer))) <= 0) return {};
        std::wstring text(buffer);
        if (text.size() >= 2 && text.front() == L'{' && text.back() == L'}')
            text = text.substr(1, text.size() - 2);
        return text;
    }
}

namespace winrt::GenshinAccountSwitcher::implementation
{
    MainWindow::MainWindow()
    {
        gas::diagnostics::TraceStartup("MainWindow.ctor.begin");
        gas::diagnostics::TraceStartup("MainWindow.xaml-initialize.begin");
        try
        {
            InitializeComponent();
            gas::diagnostics::TraceStartup("MainWindow.xaml-initialize.complete");
        }
        catch (...)
        {
            gas::diagnostics::TraceCurrentException("MainWindow.xaml-initialize.exception");
            throw;
        }
        Title(L"原神账号切换器");
        AppSubtitleText().Text(H(std::wstring(L"本地账号管理 ") + gas::kAppVersion));

        if (auto hwnd = WindowHandle())
        {
            BOOL dark = TRUE;
            DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        }

        try
        {
            gas::diagnostics::TraceStartup("MainWindow.core-initialize.begin");
            m_core.Initialize();
            m_preferGitCode=m_core.PreferGitCode();
            GitHubSourceItem().IsChecked(!m_preferGitCode);
            GitCodeSourceItem().IsChecked(m_preferGitCode);
            gas::diagnostics::TraceStartup("MainWindow.core-initialize.complete");
            m_initialized = true;
            RefreshLaunchSettingsUi();
            m_gameWasRunning = m_core.IsGameRunning();
            m_lastObservedGameRunning = m_gameWasRunning;
            gas::diagnostics::TraceStartup("MainWindow.refresh-ui.begin");
            RefreshUi(true, false);
            gas::diagnostics::TraceStartup("MainWindow.refresh-ui.complete");
            gas::diagnostics::TraceStartup("MainWindow.start-monitoring.begin");
            StartMonitoring();
            gas::diagnostics::TraceStartup("MainWindow.start-monitoring.complete");
            gas::diagnostics::TraceStartup("MainWindow.ctor.complete");
        }
        catch (...)
        {
            gas::diagnostics::TraceCurrentException("MainWindow.ctor.core-exception");
            m_initialized = false;
            CurrentAccountText().Text(L"初始化失败");
            CurrentUidText().Text(L"UID —");
            CredentialStateText().Text(L"");
            CredentialStateText().Visibility(Visibility::Collapsed);
            AddButton().Visibility(Visibility::Collapsed);
            SetStatus(L"程序目录不可写，或本地数据无法读取。请把程序移动到普通可写目录后重试。");
            UpdateButtonStates();
        }
    }

    HWND MainWindow::WindowHandle() const
    {
        HWND hwnd{};
        Microsoft::UI::Xaml::Window window = *this;
        window.as<::IWindowNative>()->get_WindowHandle(&hwnd);
        return hwnd;
    }

    void MainWindow::OnWindowActivated(IInspectable const&, WindowActivatedEventArgs const& args)
    {
        gas::diagnostics::TraceStartup("Window.activated-event.enter");
        if (args.WindowActivationState() == WindowActivationState::Deactivated) return;
        if (!m_initialized) return;
        if (!m_operationBusy && !m_launchPending) RefreshLaunchSettingsUi();

        if (m_firstActivation)
        {
            gas::diagnostics::TraceStartup("Window.first-activation.begin");
            m_firstActivation = false;
            // Window activation follows the first XAML layout. Bind FPS controls
            // on the dispatcher afterwards so their initial value changes cannot
            // run inside window construction or XAML prewarming.
            gas::diagnostics::TraceStartup("Window.fps-dispatch-queue.begin");
            DispatcherQueue().TryEnqueue([this]()
            {
                gas::diagnostics::TraceStartup("Window.fps-dispatch-callback.begin");
                if (m_appExiting || m_fpsControlsReady) return;
                try
                {
                    // The existing main window prewarm happens before Activate().
                    // Realize FPS control templates only after the window is active.
                    gas::diagnostics::TraceStartup("Fps.panel-visible.begin");
                    FpsControlsPanel().Visibility(Visibility::Visible);
                    gas::diagnostics::TraceStartup("Fps.panel-visible.complete");

                    InitializeFpsControls();
                    gas::diagnostics::TraceStartup("Window.fps-dispatch-callback.complete");
                }
                catch (...)
                {
                    gas::diagnostics::TraceCurrentException("Window.fps-dispatch-callback.exception");
                    m_fpsEnabled = false;
                    SetFpsStatus(L"帧率设置初始化失败");
                }
            });
            gas::diagnostics::TraceStartup("Window.fps-dispatch-queue.complete");
            if (!m_gameWasRunning)
            {
                gas::diagnostics::TraceStartup("Window.initial-settlement.request");
                SettleAndReconcileAsync(true);
            }
            CheckUpdatesAsync(false);
            gas::diagnostics::TraceStartup("Window.first-activation.complete");
            return;
        }

        // A window activation should not repaint unchanged account rows.
        // Compare the current registry identity with the last displayed one.
        // Actual game exits and account operations already refresh explicitly.
        if (!m_settlementRunning && m_haveRenderedSnapshot)
        {
            try
            {
                auto probe = m_core.ProbeCurrent();
                if (!IdentitySnapshotEquals(probe.snapshot, m_lastRenderedSnapshot))
                    RefreshUi(false, false);
            }
            catch (...) {}
        }
    }

    void MainWindow::OnRefreshClick(IInspectable const&, RoutedEventArgs const&)
    {
        if (!m_initialized) return;
        if (m_core.IsGameRunning()) RefreshUi(false, true);
        else SettleAndReconcileAsync(false);
    }

    void MainWindow::SetStatus(std::wstring const& text)
    {
        StatusText().Text(H(text));
        StatusText().Visibility(text.empty() ? Visibility::Collapsed : Visibility::Visible);
    }

    bool MainWindow::IdentitySnapshotEquals(gas::RegistrySnapshot const& a, gas::RegistrySnapshot const& b) noexcept
    {
        return a.adl.ContentEquals(b.adl) && a.lastUid.ContentEquals(b.lastUid);
    }

    gas::CurrentState MainWindow::ClassifyProbe(gas::CurrentProbe const& probe, bool gameRunning)
    {
        gas::CurrentState state;
        state.uid = probe.uid;
        state.hasAdl = probe.snapshot.adl.exists && !probe.snapshot.adl.data.empty();
        state.gameRunning = gameRunning;

        // UID is the account identity key. A credential blob without a valid UID is
        // deliberately left unassigned so stale ADL data cannot claim an account.
        if (!state.hasAdl || probe.uid.empty())
            return state;

        auto const& accounts = m_core.Accounts();
        if (probe.exactAccountIndex >= 0 && probe.exactAccountIndex < static_cast<int>(accounts.size()))
        {
            auto const& exact = accounts[static_cast<size_t>(probe.exactAccountIndex)];
            if (exact.uid != probe.uid)
            {
                state.matchKind = gas::CurrentMatchKind::Inconsistent;
                return state;
            }
            state.accountIndex = probe.exactAccountIndex;
            state.matchKind = gas::CurrentMatchKind::ExactCredential;
            return state;
        }

        if (probe.uidMatches.size() == 1)
        {
            state.accountIndex = probe.uidMatches.front();
            state.matchKind = gas::CurrentMatchKind::UniqueUidCredentialChanged;
        }
        else if (probe.uidMatches.size() > 1)
        {
            state.matchKind = gas::CurrentMatchKind::AmbiguousUid;
        }
        return state;
    }

    void MainWindow::RefreshUi(bool rebuildAccounts, bool showRefreshStatus)
    {
        if (!m_initialized) return;
        try
        {
            auto probe = m_core.ProbeCurrent();
            m_lastRenderedSnapshot = probe.snapshot;
            m_haveRenderedSnapshot = true;
            bool running = m_core.IsGameRunning();
            m_currentState = ClassifyProbe(probe, running);
            auto const& accounts = m_core.Accounts();

            CurrentUidText().Text(m_currentState.uid.empty() ? L"UID —" : H(L"UID " + m_currentState.uid));
            CredentialStateText().Text(L"");
            CredentialStateText().Visibility(Visibility::Collapsed);

            switch (m_currentState.matchKind)
            {
            case gas::CurrentMatchKind::ExactCredential:
                if (m_currentState.accountIndex >= 0)
                    CurrentAccountText().Text(H(accounts[static_cast<size_t>(m_currentState.accountIndex)].name));
                break;

            case gas::CurrentMatchKind::UniqueUidCredentialChanged:
                if (m_currentState.accountIndex >= 0)
                    CurrentAccountText().Text(H(accounts[static_cast<size_t>(m_currentState.accountIndex)].name));
                CredentialStateText().Text(running
                    ? L"登录信息已变化，游戏退出后将自动同步"
                    : L"登录信息已变化，正在等待自动同步");
                CredentialStateText().Visibility(Visibility::Visible);
                break;

            case gas::CurrentMatchKind::AmbiguousUid:
                CurrentAccountText().Text(L"UID 已保存（存在多条记录）");
                CredentialStateText().Text(L"无法自动判断对应记录，请在更多操作中手动处理");
                CredentialStateText().Visibility(Visibility::Visible);
                break;

            case gas::CurrentMatchKind::Inconsistent:
                CurrentAccountText().Text(L"登录状态正在变化…");
                CredentialStateText().Text(L"UID 与登录凭据暂时不一致，程序不会自动写入");
                CredentialStateText().Visibility(Visibility::Visible);
                break;

            default:
                if (m_currentState.hasAdl)
                    CurrentAccountText().Text(m_currentState.uid.empty() ? L"未确认账号" : L"未保存账号");
                else
                    CurrentAccountText().Text(L"未检测到登录态");
                break;
            }

            bool showAdd = m_currentState.hasAdl &&
                (m_currentState.matchKind == gas::CurrentMatchKind::None);
            AddButton().Visibility(showAdd ? Visibility::Visible : Visibility::Collapsed);

            AccountCountText().Text(H(std::to_wstring(accounts.size()) + L" 个"));
            if (m_selectedIndex >= static_cast<int>(accounts.size())) m_selectedIndex = -1;
            if (m_selectedIndex < 0 && m_currentState.accountIndex >= 0)
                m_selectedIndex = m_currentState.accountIndex;

            if (rebuildAccounts) RebuildAccounts();
            else UpdateAccountVisuals();

            UpdateButtonStates();
            if (showRefreshStatus) SetStatus(L"状态已刷新。");
        }
        catch (...)
        {
            SetStatus(L"刷新失败：无法读取当前注册表或本地账号数据。");
        }
    }

    MainWindow::AccountVisual MainWindow::BuildAccountVisual(int index)
    {
        auto const& account = m_core.Accounts().at(static_cast<size_t>(index));
        AccountVisual v;
        v.item = ListViewItem();
        v.item.HorizontalContentAlignment(HorizontalAlignment::Stretch);
        v.item.MinHeight(48);
        v.item.Padding(Thickness{ 0, 0, 0, 0 });

        v.card = Border();
        v.card.CornerRadius(CornerRadius{ 4, 4, 4, 4 });
        v.card.BorderThickness(Thickness{ 0 });
        v.card.Padding(MakeThickness(16, 0, 16, 0));
        v.card.Background(MakeBrush(0x00, 0, 0, 0));

        Grid row;
        row.Height(48);
        row.ColumnSpacing(16);
        ColumnDefinition c0; c0.Width(GridLength{ 1, GridUnitType::Star });
        ColumnDefinition c1; c1.Width(GridLength{ kUidColumnWidth, GridUnitType::Pixel });
        ColumnDefinition c2; c2.Width(GridLength{ kStatusColumnWidth, GridUnitType::Pixel });
        row.ColumnDefinitions().Append(c0);
        row.ColumnDefinitions().Append(c1);
        row.ColumnDefinitions().Append(c2);

        TextBlock name;
        name.Text(H(account.name));
        name.FontSize(14);
        name.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
        name.VerticalAlignment(VerticalAlignment::Center);
        name.HorizontalAlignment(HorizontalAlignment::Left);
        name.TextTrimming(TextTrimming::CharacterEllipsis);
        row.Children().Append(name);

        TextBlock uid;
        uid.Text(H(L"UID " + account.uid));
        uid.FontSize(12);
        uid.Opacity(0.62);
        uid.VerticalAlignment(VerticalAlignment::Center);
        uid.HorizontalAlignment(HorizontalAlignment::Right);
        uid.TextAlignment(TextAlignment::Right);
        uid.TextTrimming(TextTrimming::None);
        Grid::SetColumn(uid, 1);
        row.Children().Append(uid);

        v.badge = Border();
        v.badge.CornerRadius(CornerRadius{ 4, 4, 4, 4 });
        v.badge.Padding(MakeThickness(6, 2, 6, 2));
        v.badge.Margin(Thickness{ 0, 0, 0, 0 });
        v.badge.Background(ThemeBrush(L"SubtleFillColorSecondaryBrush", MakeBrush(0xFF, 0x32, 0x32, 0x32)));
        v.badge.HorizontalAlignment(HorizontalAlignment::Right);
        v.badge.VerticalAlignment(VerticalAlignment::Center);
        v.badge.Visibility(Visibility::Collapsed);

        v.badgeText = TextBlock();
        v.badgeText.FontSize(11);
        v.badgeText.Opacity(1.0);
        v.badgeText.Foreground(ThemeBrush(L"AccentTextFillColorPrimaryBrush", MakeBrush(0xFF, 0x60, 0xCD, 0xFF)));
        v.badgeText.Text(L"当前账号");
        v.badge.Child(v.badgeText);
        Grid::SetColumn(v.badge, 2);
        row.Children().Append(v.badge);

        v.card.Child(row);
        v.item.Content(v.card);
        return v;
    }

    void MainWindow::RebuildAccounts()
    {
        m_rebuildingAccounts = true;
        AccountsList().Items().Clear();
        m_visuals.clear();

        for (int i = 0; i < static_cast<int>(m_core.Accounts().size()); ++i)
        {
            auto visual = BuildAccountVisual(i);
            AccountsList().Items().Append(visual.item);
            m_visuals.push_back(std::move(visual));
        }

        AccountsList().SelectedIndex(m_selectedIndex);
        m_rebuildingAccounts = false;
        UpdateAccountVisuals();
    }

    void MainWindow::UpdateAccountVisuals()
    {
        for (int i = 0; i < static_cast<int>(m_visuals.size()); ++i)
        {
            auto& visual = m_visuals[static_cast<size_t>(i)];
            bool current = i == m_currentState.accountIndex &&
                (m_currentState.matchKind == gas::CurrentMatchKind::ExactCredential ||
                 m_currentState.matchKind == gas::CurrentMatchKind::UniqueUidCredentialChanged);

            visual.badge.Visibility(current ? Visibility::Visible : Visibility::Collapsed);
        }
    }

    void MainWindow::OnAccountSelectionChanged(IInspectable const&, SelectionChangedEventArgs const&)
    {
        if (m_rebuildingAccounts) return;
        m_selectedIndex = AccountsList().SelectedIndex();
        UpdateAccountVisuals();
        UpdateButtonStates();
    }

    bool MainWindow::IsInteractionBlocked() const
    {
        return m_settlementRunning || m_settlementFailed || m_operationBusy ||
            m_launchPending || m_reShadeStarting || !m_componentsChecked || m_core.IsGameRunning();
    }

    void MainWindow::UpdateButtonStates()
    {
        bool selected = m_initialized && m_selectedIndex >= 0 &&
            m_selectedIndex < static_cast<int>(m_core.Accounts().size());
        bool allowed = m_initialized && !IsInteractionBlocked();

        SwitchButton().IsEnabled(selected && allowed);
        SwitchLaunchButton().IsEnabled(allowed);
        GamePathBrowseButton().IsEnabled(allowed);
        ReShadeToggle().IsEnabled(allowed && m_localReShadeInstalled);
        ReShadeAutoWaitToggle().IsEnabled(allowed && m_reShadeEnabled && m_localReShadeInstalled);
        ReShadeManageButton().IsEnabled(m_initialized);
        ReShadeDownloadButton().IsEnabled(allowed && !m_updateChecking);
        FpsDownloadButton().IsEnabled(allowed && !m_updateChecking);
        ReShadeUpdateButton().IsEnabled(allowed && !m_updateChecking && ShadeUpdateAvailable());
        CheckUpdateMenuItem().IsEnabled(m_initialized && !m_updateChecking && !m_installingComponent && !m_operationBusy && !m_appExiting);
        const bool sourceAllowed=m_initialized && !m_updateChecking && !m_installingComponent && !m_operationBusy && !m_appExiting;
        GitHubSourceItem().IsEnabled(sourceAllowed);
        GitCodeSourceItem().IsEnabled(sourceAllowed);
        CheckUpdateMenuItem().Text(ManagerUpdateAvailable() ? L"检查更新（发现新版本）" : L"检查更新");
        if (m_fpsControlsReady)
        {
            FpsToggle().IsEnabled(!m_operationBusy && m_componentsChecked && m_fpsComponentInstalled);
            FpsNumber().IsEnabled(!m_operationBusy && m_componentsChecked && m_fpsEnabled && m_fpsComponentInstalled);
            FpsSlider().IsEnabled(!m_operationBusy && m_componentsChecked && m_fpsEnabled && m_fpsComponentInstalled);
        }
        UpdateMenuItem().IsEnabled(selected && allowed);
        RenameMenuItem().IsEnabled(selected && !m_operationBusy && !m_settlementRunning);
        DeleteMenuItem().IsEnabled(selected && !m_operationBusy && !m_settlementRunning);
        RestoreMenuItem().IsEnabled(allowed && m_core.RecoveryExists());
        AddButton().IsEnabled(allowed);
        if (m_trayMenuVisible) RefreshTrayMenuState();
    }

    void MainWindow::StartMonitoring()
    {
        auto queue = DispatcherQueue();
        if (!queue) return;
        m_monitorTimer = queue.CreateTimer();
        m_monitorTimer.Interval(std::chrono::milliseconds(1000));
        m_monitorTimer.IsRepeating(true);
        m_monitorTimer.Tick({ this, &MainWindow::OnMonitorTick });
        m_monitorTimer.Start();
        m_reShadeTimer = queue.CreateTimer();
        m_reShadeTimer.Interval(std::chrono::milliseconds(500));
        m_reShadeTimer.IsRepeating(true);
        m_reShadeTimer.Tick({ this, &MainWindow::OnReShadeTick });
        m_reShadeTimer.Start();
        m_updateTimer = queue.CreateTimer();
        m_updateTimer.Interval(std::chrono::hours(1));
        m_updateTimer.IsRepeating(true);
        m_updateTimer.Tick([this](auto const&, auto const&) { if (!m_operationBusy) CheckUpdatesAsync(false); });
        m_updateTimer.Start();
    }

    void MainWindow::OnMonitorTick(Microsoft::UI::Dispatching::DispatcherQueueTimer const&, IInspectable const&)
    {
        if (!m_initialized) return;
        if(!m_operationBusy&&!m_installingComponent&&GetTickCount64()>=m_nextCleanup)
        {
            m_nextCleanup=GetTickCount64()+30000;
            gas::updates::CleanupFinishedUpdates(m_core.BaseDirectory());
        }

        bool running{};
        try { running = m_core.IsGameRunning(); }
        catch (...) { return; }

        if (running)
        {
            m_lastObservedGameRunning = true;
            m_launchPending = false;
            if (!m_gameWasRunning)
            {
                m_gameWasRunning = true;
                m_runtimePollTicks = 0;
                RefreshUi(false, false);
            }
        }
        else
        {
            if (m_gameWasRunning || m_lastObservedGameRunning)
            {
                m_gameWasRunning = false;
                m_lastObservedGameRunning = false;
                m_runtimePollTicks = 0;
                SettleAndReconcileAsync(false);
            }
            if (m_launchPending && GetTickCount64() >= m_launchPendingDeadline)
                m_launchPending = false;
        }
        UpdateButtonStates();
    }

    bool MainWindow::BackupCredential(gas::AccountProfile const& account)
    {
        try
        {
            auto stem = GuidFileStem(account.id);
            if (stem.empty()) return false;
            auto accountsDir = m_core.DataDirectory() / L"accounts";
            auto source = accountsDir / (stem + L".dat");
            auto previousDir = accountsDir / L"previous";
            auto destination = previousDir / (stem + L".dat");

            std::error_code ec;
            std::filesystem::create_directories(previousDir, ec);
            if (ec || !std::filesystem::exists(source)) return false;
            std::filesystem::copy_file(source, destination,
                std::filesystem::copy_options::overwrite_existing, ec);
            return !ec;
        }
        catch (...) { return false; }
    }

    void MainWindow::RemoveCredentialBackup(gas::AccountProfile const& account) noexcept
    {
        try
        {
            auto stem = GuidFileStem(account.id);
            if (stem.empty()) return;
            std::error_code ec;
            std::filesystem::remove(m_core.DataDirectory() / L"accounts" / L"previous" / (stem + L".dat"), ec);
        }
        catch (...) {}
    }

    fire_and_forget MainWindow::SettleAndReconcileAsync(bool initialPass)
    {
        auto lifetime = get_strong();
        if (m_settlementRunning) co_return;
        m_settlementRunning = true;
        m_settlementFailed = false;
        UpdateButtonStates();

        struct ResetFlag
        {
            MainWindow* owner;
            ~ResetFlag()
            {
                owner->m_settlementRunning = false;
                owner->UpdateButtonStates();
            }
        } reset{ this };

        try
        {
            apartment_context uiContext;
            co_await resume_after(std::chrono::milliseconds(initialPass ? 150 : 450));
            co_await uiContext;

            if (m_core.IsGameRunning()) co_return;

            std::optional<gas::CurrentProbe> previous;
            std::optional<gas::CurrentProbe> settled;

            for (int i = 0; i < 10; ++i)
            {
                auto probe = m_core.ProbeCurrent();
                auto state = ClassifyProbe(probe, false);

                if (state.matchKind != gas::CurrentMatchKind::Inconsistent && previous &&
                    previous->uid == probe.uid &&
                    IdentitySnapshotEquals(previous->snapshot, probe.snapshot))
                {
                    settled = std::move(probe);
                    break;
                }

                previous = std::move(probe);
                co_await resume_after(std::chrono::milliseconds(200));
                co_await uiContext;
                if (m_core.IsGameRunning()) co_return;
            }

            if (!settled)
            {
                m_settlementFailed = true;
                RefreshUi(false, false);
                SetStatus(L"登录状态仍在变化，本次未自动更新。可稍后使用“更多 → 刷新状态”。");
                co_return;
            }

            auto finalState = ClassifyProbe(*settled, false);
            if (finalState.matchKind == gas::CurrentMatchKind::UniqueUidCredentialChanged &&
                finalState.accountIndex >= 0)
            {
                auto account = m_core.Accounts()[static_cast<size_t>(finalState.accountIndex)];
                if (!BackupCredential(account))
                {
                    m_settlementFailed = true;
                    RefreshUi(false, false);
                    SetStatus(L"无法创建上一版登录凭据备份，本次未自动更新。");
                    co_return;
                }

                auto result = m_core.UpdateAccount(finalState.accountIndex, settled->snapshot);
                RefreshUi(false, false);
                if (result.success)
                    SetStatus(L"“" + account.name + L"”的登录信息已自动更新。");
                else
                {
                    m_settlementFailed = true;
                    SetStatus(L"自动更新登录信息失败，已保留上一版凭据。");
                }
                co_return;
            }

            RefreshUi(false, false);
            if (finalState.matchKind == gas::CurrentMatchKind::AmbiguousUid)
                SetStatus(L"当前 UID 对应多条已保存记录，本次未自动更新。");
            else if (finalState.matchKind == gas::CurrentMatchKind::Inconsistent)
            {
                m_settlementFailed = true;
                SetStatus(L"UID 与登录凭据不一致，本次未自动处理。");
            }
            else if (finalState.matchKind == gas::CurrentMatchKind::None && finalState.hasAdl && !finalState.uid.empty())
                SetStatus(L"检测到未保存账号，可在当前账号区域添加。");
            else if (!initialPass && finalState.matchKind == gas::CurrentMatchKind::ExactCredential)
                SetStatus(L"账号状态已同步。");
            else if (!initialPass && finalState.uid.empty())
                SetStatus(L"未检测到可确认的当前 UID，本次未自动处理。");
            else if (initialPass)
                SetStatus(L"");
        }
        catch (...)
        {
            m_settlementFailed = true;
            RefreshUi(false, false);
            SetStatus(L"自动同步登录状态时发生异常，本次未修改已保存账号。");
        }
    }

    void MainWindow::OnAddClick(IInspectable const&, RoutedEventArgs const&) { AddCurrentAsync(); }
    void MainWindow::OnUpdateClick(IInspectable const&, RoutedEventArgs const&) { UpdateSelectedAsync(); }
    void MainWindow::OnRenameClick(IInspectable const&, RoutedEventArgs const&) { RenameSelectedAsync(); }
    void MainWindow::OnDeleteClick(IInspectable const&, RoutedEventArgs const&) { DeleteSelectedAsync(); }
    void MainWindow::OnSwitchClick(IInspectable const&, RoutedEventArgs const&) { SwitchSelectedAsync(false); }
    void MainWindow::OnSwitchLaunchClick(IInspectable const&, RoutedEventArgs const&)
    {
        LaunchGameFromUi();
    }

    fire_and_forget MainWindow::LaunchGameFromUi()
    {
        auto lifetime = get_strong();
        if (!m_initialized || IsInteractionBlocked()) co_return;
        m_operationBusy = true;
        UpdateButtonStates();
        struct BusyGuard
        {
            MainWindow* window;
            ~BusyGuard() { window->m_operationBusy = false; window->UpdateButtonStates(); }
        } busy{ this };
        co_await LaunchConfiguredGameAsync();
    }

    winrt::Windows::Foundation::IAsyncOperation<bool> MainWindow::LaunchConfiguredGameAsync()
    {
        auto lifetime = get_strong();
        std::wstring failure;
        try
        {
            const auto gamePath = m_core.ResolveGameExecutable();
            if (gamePath.empty())
            {
                if (m_trayHidden) RestoreFromTray();
                co_await ShowMessageAsync(L"启动失败", L"没有找到 YuanShen.exe，请先手动指定游戏路径。");
                co_return false;
            }
            EnsureFpsWorkerRunning();
            auto local = m_core.GetLocalReShadeSettings();
            bool shellLaunch = false;
            if (local.enabled)
            {
                if (!m_core.LocalReShadeInstalled())
                {
                    if (m_trayHidden) RestoreFromTray();
                    co_await ShowMessageAsync(L"ReShade 框架不完整", L"框架目录：\n" + m_core.LocalReShadeDirectory().wstring() +
                        L"\n\n缺少文件：\n" + m_core.LocalReShadeMissingFiles());
                    co_return false;
                }
                SetStatus(L"正在确认 ReShade 就绪状态…");
                shellLaunch = co_await EnsureReShadeReadyAsync();
                if (!shellLaunch)
                {
                    if (m_trayHidden) RestoreFromTray();
                    if (!(co_await ConfirmAsync(L"ReShade 启动失败",
                        m_reShadeError + L"\n\n是否继续启动原神？", L"继续启动")))
                    {
                        StopReShadeWait();
                        SetStatus(L"已取消游戏启动。");
                        co_return false;
                    }
                }
            }
            m_launchPending = true;
            m_launchPendingDeadline = GetTickCount64() + 20000;
            UpdateButtonStates();
            winrt::handle gameProcess;
            auto launch = m_core.LaunchGame(gamePath, gameProcess, shellLaunch);
            if (launch.success)
            {
                SetStatus(L"已发出游戏启动请求，正在确认运行状态…");
                winrt::apartment_context ui;
                co_await winrt::resume_background();
                auto verified = m_core.VerifyGameLaunch(gameProcess.get(), shellLaunch);
                co_await ui;
                if (verified.success)
                {
                    SetStatus(L"已启动原神。");
                    co_return true;
                }
                failure = verified.message;
            }
            else
                failure = launch.message;
        }
        catch (...)
        {
            failure = L"启动原神时发生异常。";
        }
        StopReShadeWait();
        m_launchPending = false;
        if (m_trayHidden) RestoreFromTray();
        UpdateButtonStates();
        co_await ShowMessageAsync(L"启动失败", failure);
        co_return false;
    }
    void MainWindow::OnRestoreClick(IInspectable const&, RoutedEventArgs const&) { RestoreAsync(); }

    fire_and_forget MainWindow::AddCurrentAsync()
    {
        auto lifetime = get_strong();
        std::wstring failure;
        try
        {
            if (m_core.IsGameRunning())
            {
                co_await ShowMessageAsync(L"无法添加", L"原神正在运行。请完全退出游戏后再保存当前登录态。");
                co_return;
            }

            auto probe = m_core.ProbeCurrent();
            auto state = ClassifyProbe(probe, false);
            if (state.matchKind == gas::CurrentMatchKind::Inconsistent)
            {
                co_await ShowMessageAsync(L"登录状态尚未确认", L"当前 UID 与登录凭据暂时不一致，请稍后刷新后再添加。");
                co_return;
            }
            if (!probe.snapshot.adl.exists || probe.snapshot.adl.data.empty())
            {
                co_await ShowMessageAsync(L"无法添加", L"当前注册表中没有可用的原神登录态。");
                co_return;
            }
            if (state.matchKind == gas::CurrentMatchKind::ExactCredential && probe.exactAccountIndex >= 0)
            {
                m_selectedIndex = probe.exactAccountIndex;
                RefreshUi(true, false);
                co_await ShowMessageAsync(L"已经保存", L"当前登录态已经精确匹配一个已保存账号。");
                co_return;
            }

            std::wstring uid = probe.uid;
            if (uid.empty())
            {
                auto input = co_await PromptTextAsync(
                    L"输入 UID",
                    L"当前注册表没有可解析的 UID。请输入这个账号的 UID，仅用于本工具账号标识：",
                    L"", L"例如：123456789");
                uid = Trim(input.c_str());
                if (!gas::AppCore::IsNumericUid(uid))
                {
                    if (!uid.empty()) co_await ShowMessageAsync(L"UID 无效", L"UID 需要由 6–12 位数字组成。");
                    co_return;
                }

                if (probe.exactAccountIndex >= 0 &&
                    probe.exactAccountIndex < static_cast<int>(m_core.Accounts().size()) &&
                    m_core.Accounts()[static_cast<size_t>(probe.exactAccountIndex)].uid == uid)
                {
                    m_selectedIndex = probe.exactAccountIndex;
                    RefreshUi(true, false);
                    co_await ShowMessageAsync(L"已经保存", L"当前登录凭据与该 UID 的已保存账号完全一致。");
                    co_return;
                }
            }

            std::vector<int> uidMatches = probe.uidMatches;
            if (probe.uid.empty())
            {
                uidMatches.clear();
                for (int i = 0; i < static_cast<int>(m_core.Accounts().size()); ++i)
                {
                    if (m_core.Accounts()[static_cast<size_t>(i)].uid == uid)
                        uidMatches.push_back(i);
                }
            }

            if (uidMatches.size() == 1)
            {
                int existingIndex = uidMatches.front();
                auto existing = m_core.Accounts()[static_cast<size_t>(existingIndex)];
                ContentDialog dialog;
                dialog.XamlRoot(RootGrid().XamlRoot());
                dialog.Title(box_value(L"检测到相同 UID"));
                TextBlock text;
                text.Text(H(L"UID " + uid + L" 已保存为“" + existing.name +
                    L"”，当前登录凭据与保存快照不同。\n\n可以更新现有记录，也可以另存一条新记录。"));
                text.TextWrapping(TextWrapping::Wrap);
                dialog.Content(text);
                dialog.PrimaryButtonText(L"更新现有记录");
                dialog.SecondaryButtonText(L"另存一条");
                dialog.CloseButtonText(L"取消");
                auto choice = co_await dialog.ShowAsync();
                if (choice == ContentDialogResult::Primary)
                {
                    if (!BackupCredential(existing))
                    {
                        co_await ShowMessageAsync(L"更新失败", L"无法创建上一版登录凭据备份，已停止更新。");
                        co_return;
                    }
                    auto result = m_core.UpdateAccount(existingIndex, probe.snapshot);
                    m_selectedIndex = existingIndex;
                    RefreshUi(true, false);
                    co_await ShowMessageAsync(result.success ? L"更新完成" : L"更新失败", result.message);
                    co_return;
                }
                if (choice != ContentDialogResult::Secondary) co_return;
            }
            else if (uidMatches.size() > 1 &&
                !(co_await ConfirmAsync(
                    L"存在多条相同 UID 记录",
                    L"当前 UID 在已保存账号中有多条记录。继续后会把当前登录态另存为新记录。",
                    L"继续另存")))
            {
                co_return;
            }

            auto nameInput = co_await PromptTextAsync(
                L"添加当前账号",
                L"当前 UID：" + uid + L"\n请输入账号昵称：",
                L"", L"例如：主账号");
            auto name = Trim(nameInput.c_str());
            if (name.empty()) co_return;

            m_selectedIndex = m_core.SaveNewAccount(name, uid, probe.snapshot);
            RefreshUi(true, false);
            SetStatus(L"账号已添加。");
        }
        catch (...)
        {
            failure = L"保存当前账号时发生异常。请确认游戏已经完全退出，并检查程序目录写入权限。";
        }
        if (!failure.empty()) co_await ShowMessageAsync(L"添加失败", failure);
    }

    fire_and_forget MainWindow::UpdateSelectedAsync()
    {
        auto lifetime = get_strong();
        if (m_selectedIndex < 0 || m_selectedIndex >= static_cast<int>(m_core.Accounts().size())) co_return;
        if (m_core.IsGameRunning())
        {
            co_await ShowMessageAsync(L"无法更新", L"原神正在运行。登录信息会在游戏退出后自动同步；如需手动更新，请先完全退出游戏。");
            co_return;
        }

        auto account = m_core.Accounts()[static_cast<size_t>(m_selectedIndex)];
        if (!(co_await ConfirmAsync(
            L"更新登录态",
            L"确定用当前注册表登录态更新“" + account.name + L"”吗？\nUID：" + account.uid,
            L"更新"))) co_return;

        std::wstring failure;
        try
        {
            auto probe = m_core.ProbeCurrent();
            auto state = ClassifyProbe(probe, false);
            if (state.matchKind == gas::CurrentMatchKind::Inconsistent)
            {
                co_await ShowMessageAsync(L"更新失败", L"当前 UID 与登录凭据不一致，已停止更新。");
                co_return;
            }
            if (!BackupCredential(account))
            {
                co_await ShowMessageAsync(L"更新失败", L"无法创建上一版登录凭据备份，已停止更新。");
                co_return;
            }
            auto result = m_core.UpdateAccount(m_selectedIndex, probe.snapshot);
            RefreshUi(true, false);
            co_await ShowMessageAsync(result.success ? L"更新完成" : L"更新失败", result.message);
        }
        catch (...)
        {
            failure = L"无法读取当前注册表登录态。";
        }
        if (!failure.empty()) co_await ShowMessageAsync(L"更新失败", failure);
    }

    fire_and_forget MainWindow::RenameSelectedAsync()
    {
        auto lifetime = get_strong();
        if (m_selectedIndex < 0 || m_selectedIndex >= static_cast<int>(m_core.Accounts().size())) co_return;
        auto oldName = m_core.Accounts()[static_cast<size_t>(m_selectedIndex)].name;
        auto input = co_await PromptTextAsync(L"重命名账号", L"请输入新的账号昵称：", oldName, L"");
        auto name = Trim(input.c_str());
        if (name.empty() || name == oldName) co_return;
        auto result = m_core.RenameAccount(m_selectedIndex, name);
        RefreshUi(true, false);
        co_await ShowMessageAsync(result.success ? L"重命名完成" : L"重命名失败", result.message);
    }

    fire_and_forget MainWindow::DeleteSelectedAsync()
    {
        auto lifetime = get_strong();
        if (m_selectedIndex < 0 || m_selectedIndex >= static_cast<int>(m_core.Accounts().size())) co_return;
        auto account = m_core.Accounts()[static_cast<size_t>(m_selectedIndex)];
        if (!(co_await ConfirmAsync(
            L"删除账号",
            L"确定删除“" + account.name + L"”吗？\n\n只会删除本工具保存的本地快照。",
            L"删除"))) co_return;

        auto result = m_core.DeleteAccount(m_selectedIndex);
        if (result.success) RemoveCredentialBackup(account);
        m_selectedIndex = -1;
        RefreshUi(true, false);
        co_await ShowMessageAsync(result.success ? L"删除完成" : L"删除失败", result.message);
    }

    fire_and_forget MainWindow::SwitchSelectedAsync(bool launchAfter)
    {
        auto lifetime = get_strong();
        if (m_selectedIndex < 0 || m_selectedIndex >= static_cast<int>(m_core.Accounts().size())) co_return;
        if (IsInteractionBlocked())
        {
            if (m_trayHidden) RestoreFromTray();
            co_await ShowMessageAsync(L"无法切换", L"游戏运行中、账号状态同步中或已有操作正在进行。");
            co_return;
        }
        m_operationBusy = true;
        UpdateButtonStates();
        struct BusyGuard
        {
            MainWindow* window;
            ~BusyGuard() { window->m_operationBusy = false; window->UpdateButtonStates(); }
        } busy{ this };

        int targetIndex = m_selectedIndex;
        auto account = m_core.Accounts()[static_cast<size_t>(targetIndex)];
        gas::RegistrySnapshot before{};
        bool haveBefore = false;
        try
        {
            before = m_core.ProbeCurrent().snapshot;
            haveBefore = true;
        }
        catch (...) {}

        auto result = m_core.SwitchAccount(targetIndex);
        if (!result.success)
        {
            std::wstring rollbackText;
            if (haveBefore)
            {
                try
                {
                    auto after = m_core.ProbeCurrent().snapshot;
                    if (!IdentitySnapshotEquals(before, after))
                    {
                        auto rollback = m_core.RestoreLastSnapshot();
                        rollbackText = rollback.success
                            ? L"\n\n检测到注册表发生部分变化，已自动恢复切换前状态。"
                            : L"\n\n检测到注册表发生部分变化，自动恢复失败。可在“更多”中再次尝试恢复。";
                    }
                }
                catch (...) {}
            }
            RefreshUi(true, false);
            if (m_trayHidden) RestoreFromTray();
            co_await ShowMessageAsync(L"切换失败", result.message + rollbackText);
            co_return;
        }

        RefreshUi(true, false);
        if (!launchAfter)
        {
            SetStatus(L"已切换到“" + account.name + L"”。");
            co_return;
        }

        auto verifyProbe = m_core.ProbeCurrent();
        auto verifyState = ClassifyProbe(verifyProbe, false);
        if (verifyState.accountIndex != targetIndex || verifyState.matchKind != gas::CurrentMatchKind::ExactCredential)
        {
            co_await ShowMessageAsync(L"状态复核失败", L"注册表写入完成后没有精确匹配目标账号，因此没有启动游戏。");
            co_return;
        }

        if (co_await LaunchConfiguredGameAsync())
            SetStatus(L"已切换并启动“" + account.name + L"”。");
    }

    fire_and_forget MainWindow::RestoreAsync()
    {
        auto lifetime = get_strong();
        if (!(co_await ConfirmAsync(
            L"恢复上一次状态",
            L"确定恢复最近一次账号切换前保存的注册表快照吗？该功能主要用于切换异常后的人工恢复。",
            L"恢复"))) co_return;

        auto result = m_core.RestoreLastSnapshot();
        RefreshUi(true, false);
        co_await ShowMessageAsync(result.success ? L"恢复完成" : L"恢复失败", result.message);
    }

    void MainWindow::OnSelectGamePathClick(IInspectable const&, RoutedEventArgs const&)
    {
        auto path = ChooseGameExecutable();
        if (path.empty()) return;
        auto result = m_core.SetManualGameExecutable(path);
        if (result.success) RefreshLaunchSettingsUi();
        SetStatus(result.success ? L"原神路径已保存。" : result.message);
        if (!result.success) ShowMessage(L"路径无效", result.message);
    }

    void MainWindow::RefreshLaunchSettingsUi()
    {
        if (!m_initialized) return;
        m_refreshingReShade = true;
        try
        {
            const auto path = m_core.ResolveGameExecutable();
            GamePathText().Text(H(path.empty() ? std::wstring{} : std::filesystem::path(path).parent_path().wstring()));
            GamePathStatus().Text(path.empty() ? L"尚未识别游戏" : L"已识别 YuanShen.exe");
            GameDirectorySummary().Text(path.empty() ? L"未识别" : L"已识别");
            if (path.empty()) GameDirectoryExpander().IsExpanded(true);

            const auto fpsMissing = m_core.FpsMissingFiles();
            m_fpsComponentInstalled = fpsMissing.empty() && m_fpsIntegrityIssue.empty();
            if (!m_fpsComponentInstalled) DisableUnavailableFps();
            FpsComponentText().Text(H(m_fpsComponentInstalled ? L"组件已安装" : fpsMissing.empty() ? m_fpsIntegrityIssue : L"缺少文件：\n" + fpsMissing));
            FpsDownloadButton().Content(box_value(m_fpsComponentInstalled ? L"重新下载" : L"下载 / 修复"));
            const auto missing = m_core.LocalReShadeMissingFiles();
            m_localReShadeInstalled = missing.empty() && m_shadeIntegrityIssue.empty();
            ReShadeDownloadButton().Content(box_value(m_localReShadeInstalled ? L"重新下载" : L"下载 / 修复"));
            m_reShadeEnabled = m_core.LocalReShadeEnabled();
            m_reShadeAutoWait = m_core.LocalReShadeAutoWait();
            if (!m_localReShadeInstalled) DisableUnavailableReShade();
            ReShadeToggle().IsOn(m_reShadeEnabled);
            ReShadeAutoWaitToggle().IsOn(m_reShadeEnabled && m_reShadeAutoWait);
            ReShadeToggleStateText().Text(m_reShadeEnabled ? L"已启用" : L"已关闭");
            ReShadeAutoWaitStateText().Text(m_reShadeEnabled && m_reShadeAutoWait ? L"已启用" : L"已关闭");
            auto version = m_localReShadeInstalled ? m_core.LocalReShadeVersion() : std::wstring{};
            if (!m_localReShadeInstalled)
                ReShadeVersionText().Text(H(missing.empty() ? m_shadeIntegrityIssue : L"OpenHoYoShade · 缺少文件：\n" + missing));
            else
            {
                auto installed = m_core.LocalReShadeRelease();
                ReShadeVersionText().Text(H(L"已安装：" + (installed.empty() ? std::wstring(L"发行版本未记录") : installed) +
                    (version.empty() ? std::wstring{} : L" · ReShade " + version)));
            }
        }
        catch (...)
        {
            m_localReShadeInstalled = false;
            DisableUnavailableReShade();
            ReShadeToggle().IsOn(false);
            ReShadeAutoWaitToggle().IsOn(false);
            ReShadeToggleStateText().Text(L"已关闭");
            ReShadeAutoWaitStateText().Text(L"已关闭");
            ReShadeVersionText().Text(L"无法读取框架状态");
        }
        m_refreshingReShade = false;
        UpdateButtonStates();
    }

    void MainWindow::DisableUnavailableReShade()
    {
        // Persist both settings as a single transaction when the component is unavailable.
        if (m_reShadeEnabled || m_reShadeAutoWait)
        {
            auto result=m_core.SetLocalReShadeEnabled(false, true);
            if (!result.success) SetStatus(result.message);
        }
        m_reShadeEnabled=false;
        m_reShadeAutoWait=false;
        StopReShadeWait();
    }

    void MainWindow::OnReShadeToggleChanged(IInspectable const&, RoutedEventArgs const&)
    {
        if (!m_initialized || m_refreshingReShade) return;
        if (!m_localReShadeInstalled || !m_componentsChecked) { RefreshLaunchSettingsUi(); return; }
        auto result = m_core.SetLocalReShadeEnabled(ReShadeToggle().IsOn());
        m_reShadeRetryBlocked = false;
        if (result.success && !ReShadeToggle().IsOn()) StopReShadeWait();
        RefreshLaunchSettingsUi();
        SetStatus(result.message);
        if (!result.success) ShowMessage(L"ReShade 设置", result.message);
    }

    void MainWindow::StopReShadeWait() noexcept
    {
        if (!m_reShadeProcess) { m_reShadeJob.close(); return; }
        try
        {
            if (m_core.IsGameRunning())
            {
                // Keep ownership while the injector finishes. On app exit give it time to finish.
                if (!m_appExiting) return;
                WaitForSingleObject(m_reShadeProcess.get(),2000);
            }
            m_core.StopCompanion(m_reShadeProcess);
        }
        catch (...) { m_reShadeProcess.close(); }
        m_reShadeJob.close();
    }

    winrt::Windows::Foundation::IAsyncOperation<bool> MainWindow::EnsureReShadeReadyAsync()
    {
        auto lifetime = get_strong();
        if (m_reShadeStarting || m_appExiting)
        {
            m_reShadeError = L"ReShade 正在初始化。";
            co_return false;
        }
        if (m_core.IsGameRunning())
        {
            m_reShadeError = L"原神已运行，请退出游戏后重试。";
            co_return false;
        }
        if (m_reShadeProcess && WaitForSingleObject(m_reShadeProcess.get(), 0) == WAIT_TIMEOUT)
            co_return true;
        m_reShadeProcess.close();
        m_reShadeJob.close();
        m_reShadeRetryBlocked = false;
        m_reShadeStarting = true;
        m_reShadeError.clear();
        UpdateButtonStates();
        winrt::handle process, job;
        DWORD exitCode{};
        gas::OperationResult result;
        try
        {
            auto local = m_core.GetLocalReShadeSettings();
            if (!local.enabled || !m_localReShadeInstalled || !m_core.LocalReShadeInstalled())
            {
                result = gas::OperationResult::Fail(L"ReShade 未启用或框架不完整。");
                if(local.enabled && !m_core.LocalReShadeInstalled()) exitCode=1001;
            }
            else
            {
                winrt::apartment_context ui;
                co_await winrt::resume_background();
                result = m_core.StartCompanion(local, process, job, exitCode);
                co_await ui;
            }
        }
        catch (...) { result = gas::OperationResult::Fail(L"ReShade 初始化失败。"); }
        m_reShadeStarting = false;
        if(exitCode==1001)
        {
            m_shadeIntegrityIssue=result.message;
            RefreshLaunchSettingsUi();
            m_reShadeError=result.message;
            SetStatus(m_reShadeError);
            co_return false;
        }
        if (!m_reShadeEnabled || !m_localReShadeInstalled)
        {
            if (process && m_core.IsGameRunning())
            {
                m_reShadeProcess=std::move(process);
                m_reShadeJob=std::move(job);
            }
            else if (process) m_core.StopCompanion(process);
            m_reShadeError=L"ReShade 已关闭或组件不完整。";
            UpdateButtonStates();
            co_return false;
        }
        if (!result.success || !process)
        {
            if (process) m_core.StopCompanion(process);
            m_reShadeRetryBlocked = true;
            m_reShadeError = result.message.empty() ? L"未取得注入器进程。" : result.message;
            SetStatus(L"ReShade 等待失败：" + m_reShadeError);
            UpdateButtonStates();
            co_return false;
        }
        m_reShadeProcess = std::move(process);
        m_reShadeJob = std::move(job);
        UpdateButtonStates();
        co_return true;
    }

    fire_and_forget MainWindow::ArmReShadeAsync()
    {
        auto lifetime = get_strong();
        try { co_await EnsureReShadeReadyAsync(); }
        catch (...)
        {
            m_reShadeStarting = false;
            m_reShadeRetryBlocked = true;
            SetStatus(L"ReShade 自动等待失败，请重新启用。");
            UpdateButtonStates();
        }
    }

    void MainWindow::OnReShadeTick(Microsoft::UI::Dispatching::DispatcherQueueTimer const&, IInspectable const&)
    {
        if (!m_initialized || m_appExiting || m_reShadeStarting) return;
        try
        {
            if (m_localReShadeInstalled && !m_operationBusy && !m_core.LocalReShadeMissingFiles().empty())
                RefreshLaunchSettingsUi();
            const bool running = m_core.IsGameRunning();
            const bool automatic = m_reShadeEnabled && m_reShadeAutoWait;
            if (running)
            {
                m_reShadeSawGame = true;
                if (m_reShadeProcess && WaitForSingleObject(m_reShadeProcess.get(), 0) != WAIT_TIMEOUT)
                {
                    m_reShadeProcess.close();
                    m_reShadeJob.close();
                }
                return;
            }
            if (m_reShadeSawGame)
            {
                m_reShadeSawGame = false;
                m_reShadeRetryBlocked = false;
                StopReShadeWait();
            }
            if (m_reShadeProcess)
            {
                if (WaitForSingleObject(m_reShadeProcess.get(), 0) == WAIT_TIMEOUT)
                    return;
                if (m_launchPending || m_operationBusy) return;
                m_reShadeProcess.close();
                m_reShadeJob.close();
                m_reShadeRetryBlocked = true;
                SetStatus(L"ReShade 等待进程已退出，请重新启用自动注入。");
            }
            if (!automatic || !m_componentsChecked || m_reShadeRetryBlocked || !m_localReShadeInstalled) return;
            if (m_operationBusy || m_launchPending || m_settlementRunning || m_settlementFailed) return;
            if (m_core.ResolveGameExecutable().empty()) return;
            ArmReShadeAsync();
        }
        catch (...)
        {
            m_reShadeRetryBlocked = true;
            SetStatus(L"ReShade 自动等待异常，请重新启用。");
        }
    }

    void MainWindow::OnReShadeAutoWaitChanged(IInspectable const&, RoutedEventArgs const&)
    {
        if (!m_initialized || m_refreshingReShade) return;
        if (!m_localReShadeInstalled || !m_componentsChecked || !m_reShadeEnabled) { RefreshLaunchSettingsUi(); return; }
        const bool enabled = ReShadeAutoWaitToggle().IsOn();
        auto result = m_core.SetLocalReShadeAutoWait(enabled);
        if (result.success)
        {
            m_reShadeRetryBlocked = false;
            if (!enabled) StopReShadeWait();
        }
        RefreshLaunchSettingsUi();
        SetStatus(result.message);
        if (!result.success) ShowMessage(L"ReShade 设置", result.message);
    }

    void MainWindow::OnOpenReShadeDirectoryClick(IInspectable const& sender, RoutedEventArgs const&)
    {
        if (!m_initialized) return;
        try
        {
            const auto key = unbox_value<hstring>(sender.as<MenuFlyoutItem>().Tag());
            auto path = m_core.LocalReShadeDirectory();
            if (key == L"Addons") path /= L"reshade-shaders\\Addons";
            else if (key == L"Shaders") path /= L"reshade-shaders\\Shaders";
            else if (key == L"Textures") path /= L"reshade-shaders\\Textures";
            else if (key == L"Presets") path /= L"Presets";
            else if (key != L"Root") return;
            std::filesystem::create_directories(path);
            OpenPath(path);
        }
        catch (...)
        {
            SetStatus(L"无法打开 ReShade 资源目录。");
        }
    }

    void MainWindow::OnComponentDownloadClick(IInspectable const& sender, RoutedEventArgs const&)
    {
        auto key = unbox_value<hstring>(sender.as<Button>().Tag());
        InstallComponentAsync(key == L"FPS");
    }

    fire_and_forget MainWindow::InstallComponentAsync(bool fps, bool update)
    {
        auto lifetime = get_strong();
        if (!m_initialized || IsInteractionBlocked() || m_updateChecking) co_return;
        if (fps && m_fpsEnabled && m_fpsWorkerProcess && WaitForSingleObject(m_fpsWorkerProcess, 0) == WAIT_TIMEOUT)
        {
            co_await ShowMessageAsync(L"帧率组件正在运行", L"请关闭帧率解锁后安装组件。");
            co_return;
        }
        m_operationBusy = true;
        UpdateButtonStates();
        struct BusyGuard
        {
            MainWindow* owner;
            ~BusyGuard()
            {
                owner->m_installingComponent = false;
                owner->m_downloadControl.reset();
                owner->CancelDownloadButton().Visibility(Visibility::Collapsed);
                owner->m_operationBusy = false;
                owner->ComponentProgress().Visibility(Visibility::Collapsed);
                owner->RefreshLaunchSettingsUi();
            }
        } busy{ this };
        auto name = std::wstring(fps ? L"帧率组件" : L"OpenHoYoShade");
        std::wstring tag;
        if (!fps)
        {
            if (update)
            {
                if (!ShadeUpdateAvailable()) co_return;
                tag = m_shadeLatest->tag;
            }
            else
            {
                tag = m_core.LocalReShadeRelease();
                if (tag.empty() && m_shadeLatest) tag = m_shadeLatest->tag;
            }
            name += tag.empty() ? L" 最新可用版本" : L" " + tag;
        }
        if (!(co_await ConfirmAsync(L"安装组件", L"下载并安装 " + name + L"？", L"安装"))) co_return;
        if (m_core.IsGameRunning()) { SetStatus(L"请退出原神后安装组件。"); co_return; }
        m_installingComponent = true;
        if (fps && m_fpsWorkerProcess)
        {
            SetComponentProgress(L"正在等待帧率后台退出…",-1);
            const auto deadline = GetTickCount64() + 8000;
            winrt::apartment_context waitUi;
            while (m_fpsWorkerProcess && WaitForSingleObject(m_fpsWorkerProcess, 0) == WAIT_TIMEOUT && GetTickCount64() < deadline)
            {
                co_await winrt::resume_after(std::chrono::milliseconds(150));
                co_await waitUi;
                if (m_core.IsGameRunning()) co_return;
            }
            if (m_fpsWorkerProcess)
            {
                if (WaitForSingleObject(m_fpsWorkerProcess, 0) != WAIT_OBJECT_0)
                {
                    ComponentProgress().Visibility(Visibility::Collapsed);
                    co_await ShowMessageAsync(L"帧率后台仍在运行", L"请确认帧率开关已关闭、设置保存成功且游戏已退出。");
                    co_return;
                }
                CloseFpsWorkerHandle();
            }
        }
        if (!fps) { StopReShadeWait(); m_reShadeRetryBlocked = false; }
        auto control=std::make_shared<gas::updates::DownloadControl>();
        m_downloadControl=control;
        const bool preferGitCode=m_preferGitCode;
        ComponentProgress().Visibility(Visibility::Visible);
        SetComponentProgress(L"正在准备组件…",-1);
        auto queue = DispatcherQueue();
        auto weak = get_weak();
        winrt::apartment_context ui;
        co_await winrt::resume_background();
        auto result = m_core.InstallComponent(fps, tag, [queue, weak, control](std::wstring const& status, double fraction)
        {
            queue.TryEnqueue([weak, status, fraction, control]()
            {
                if (auto self = weak.get();self&&self->m_downloadControl==control) self->SetComponentProgress(status,fraction);
            });
        },preferGitCode,control.get());
        co_await ui;
        m_installingComponent = false;
        m_downloadControl.reset();
        CancelDownloadButton().Visibility(Visibility::Collapsed);
        ComponentProgress().Visibility(Visibility::Collapsed);
        SetStatus(result.message);
        if (control->Cancelled()) co_return;
        if (!result.success) co_await ShowMessageAsync(L"组件安装失败", result.message);
        else
        {
            if (fps) m_fpsIntegrityIssue.clear(); else m_shadeIntegrityIssue.clear();
            RefreshLaunchSettingsUi();
            if (fps && m_fpsEnabled) EnsureFpsWorkerRunning();
        }
    }

    void MainWindow::SetComponentProgress(std::wstring const& status,double fraction)
    {
        ComponentProgress().Visibility(Visibility::Visible);
        const bool cancellable=m_downloadControl&&m_downloadControl->CanCancel();
        CancelDownloadButton().Visibility(cancellable?Visibility::Visible:Visibility::Collapsed);
        if(m_downloadControl&&m_downloadControl->Cancelled())
        {
            ComponentProgressText().Text(L"正在取消下载并清理临时文件…");
            ComponentProgressBar().IsIndeterminate(true);
            return;
        }
        ComponentProgressText().Text(H(status+(fraction<0?std::wstring{}:L" · "+std::to_wstring(static_cast<int>(fraction*100))+L"%")));
        ComponentProgressBar().IsIndeterminate(fraction<0);
        if(fraction>=0)ComponentProgressBar().Value(fraction*100);
    }

    bool MainWindow::ManagerUpdateAvailable() const
    {
        return m_managerLatest && gas::updates::CompareVersions(m_managerLatest->tag,gas::kAppVersion)>0;
    }

    bool MainWindow::ShadeUpdateAvailable() const
    {
        if(!m_shadeLatest||!m_localReShadeInstalled)return false;
        auto local=m_core.LocalReShadeRelease();
        return local.empty()||gas::updates::CompareVersions(m_shadeLatest->tag,local)>0;
    }

    void MainWindow::OnDownloadSourceClick(IInspectable const&, RoutedEventArgs const&)
    {
        if(m_updateChecking||m_installingComponent||m_operationBusy||m_appExiting)return;
        const bool selected=GitCodeSourceItem().IsChecked();
        if(selected==m_preferGitCode)return;
        auto result=m_core.SetPreferGitCode(selected);
        if(result.success)
        {
            m_preferGitCode=selected;
            m_managerLatest.reset();
            m_shadeLatest.reset();
            m_lastOfferedManager.clear();
            ReShadeLatestText().Text(L"请检查当前来源的可用版本");
        }
        GitHubSourceItem().IsChecked(!m_preferGitCode);
        GitCodeSourceItem().IsChecked(m_preferGitCode);
        UpdateButtonStates();
        SetStatus(result.message);
    }

    void MainWindow::OnCancelDownloadClick(IInspectable const&, RoutedEventArgs const&)
    {
        if(!m_downloadControl||!m_downloadControl->Cancel())return;
        if(m_updateChecking)
        {
            // The network worker owns its cancellation token until its current call returns.
            // Discard all results and progress from this cancelled check immediately.
            m_downloadControl.reset();
            m_updateChecking=false;
            CancelDownloadButton().Visibility(Visibility::Collapsed);
            ComponentProgress().Visibility(Visibility::Collapsed);
            SetStatus(L"已取消更新检查");
            UpdateButtonStates();
            return;
        }
        SetComponentProgress(L"正在取消下载并清理临时文件…",-1);
    }

    void MainWindow::OnCheckUpdateClick(IInspectable const&, RoutedEventArgs const&)
    {
        CheckUpdatesAsync(true);
    }

    void MainWindow::OnReShadeUpdateClick(IInspectable const&, RoutedEventArgs const&)
    {
        InstallComponentAsync(false,true);
    }

    fire_and_forget MainWindow::CheckUpdatesAsync(bool manual)
    {
        auto lifetime=get_strong();
        if(!m_initialized||m_updateChecking||m_installingComponent||m_operationBusy||m_appExiting)co_return;
        m_updateChecking=true;
        UpdateButtonStates();
        SetComponentProgress(L"正在检查本地组件…",-1);
        winrt::apartment_context ui;
        std::pair<std::wstring,std::wstring> local;
        bool localOk=false;
        co_await winrt::resume_background();
        try{local=m_core.VerifyInstalledComponents();localOk=true;}catch(...){}
        co_await ui;
        if(m_appExiting)co_return;
        if(localOk)
        {
            m_fpsIntegrityIssue=local.first;
            m_shadeIntegrityIssue=local.second;
        }
        else
        {
            m_fpsIntegrityIssue=L"帧率组件校验失败";
            m_shadeIntegrityIssue=L"OpenHoYoShade 校验失败";
        }
        m_componentsChecked=true;
        RefreshLaunchSettingsUi();
        if(m_fpsControlsReady&&m_fpsEnabled)EnsureFpsWorkerRunning();
        auto control=std::make_shared<gas::updates::DownloadControl>();
        m_downloadControl=control;
        SetComponentProgress(L"正在检查软件及组件更新…",-1);
        std::optional<gas::updates::Package> app,shade;
        bool appOk=false,shadeOk=false;
        const bool preferGitCode=m_preferGitCode;
        std::wstring appError,shadeError;
        auto queue=DispatcherQueue();
        auto weak=get_weak();
        auto progress=[queue,weak,control](std::wstring const& status,double fraction){
            queue.TryEnqueue([weak,status,fraction,control]{if(auto self=weak.get();self&&self->m_downloadControl==control&&!control->Cancelled())self->SetComponentProgress(status,fraction);});
        };
        co_await winrt::resume_background();
        try
        {
            const bool preview=std::wstring(gas::kAppVersion).find(L"-test.")!=std::wstring::npos;
            app=gas::updates::FindPackage(gas::updates::Kind::Manager,{},preview,progress,preferGitCode,control.get());
            appOk=app.has_value();
        }catch(std::exception const& e){appError=winrt::to_hstring(e.what()).c_str();}
        catch(...){appError=L"版本查询异常";}
        if(!control->Cancelled())try
        {
            shade=gas::updates::FindPackage(gas::updates::Kind::Shade,{},false,progress,preferGitCode,control.get());
            shadeOk=shade.has_value();
        }catch(std::exception const& e){shadeError=winrt::to_hstring(e.what()).c_str();}
        catch(...){shadeError=L"版本查询异常";}
        co_await ui;
        if(m_appExiting||m_downloadControl!=control||control->Cancelled())co_return;
        m_downloadControl.reset();
        m_updateChecking=false;
        CancelDownloadButton().Visibility(Visibility::Collapsed);
        ComponentProgress().Visibility(Visibility::Collapsed);
        if(appOk)m_managerLatest=std::move(app);
        else m_managerLatest.reset();
        if(shadeOk)m_shadeLatest=std::move(shade);
        else m_shadeLatest.reset();
        if(m_shadeLatest)
        {
            auto installed=m_core.LocalReShadeRelease();
            std::wstring info=L"可用版本："+m_shadeLatest->tag;
            if(!installed.empty()&&gas::updates::CompareVersions(m_shadeLatest->tag,installed)<=0)
                info+=L" · 已是最新版本";
            ReShadeLatestText().Text(H(info));
        }
        else ReShadeLatestText().Text(H(L"暂时无法获取可用版本：" + shadeError));
        UpdateButtonStates();
        const bool newer=ManagerUpdateAvailable();
        std::wstring info=appOk?(newer?L"管理器发现新版本："+m_managerLatest->tag:L"管理器已是最新版本"):L"管理器版本检测失败："+appError;
        if(appOk)info+=m_managerLatest->mirror?L"（GitCode）":L"（GitHub）";
        if(shadeOk)info+=L"\nOpenHoYoShade 可用版本："+m_shadeLatest->tag+(m_shadeLatest->mirror?L"（GitCode）":L"（GitHub）");
        else info+=L"\nOpenHoYoShade 版本检测失败："+shadeError;
        if(!m_fpsComponentInstalled)info+=L"\n帧率组件需要下载或修复";
        if(!m_localReShadeInstalled)info+=L"\nOpenHoYoShade 需要下载或修复";
        if(newer&&!m_trayHidden&&!IsInteractionBlocked()&&(manual||m_lastOfferedManager!=m_managerLatest->tag))
        {
            auto package=*m_managerLatest;
            m_lastOfferedManager=package.tag;
            if(co_await ConfirmAsync(L"发现新版本",L"当前版本："+std::wstring(gas::kAppVersion)+L"\n可用版本："+package.tag+L"\n\n更新完成后将重新启动管理器。",L"更新"))
                UpdateManagerAsync(package);
        }
        else if(manual)
            co_await ShowMessageAsync(L"检查更新",info+(newer?L"\n请退出游戏后再次检查更新以安装。":L""));
        else if(newer)SetStatus(L"发现管理器新版本："+m_managerLatest->tag);
    }

    fire_and_forget MainWindow::UpdateManagerAsync(gas::updates::Package package)
    {
        auto lifetime=get_strong();
        if(m_updateChecking||IsInteractionBlocked()||m_appExiting)co_return;
        m_operationBusy=true;m_installingComponent=true;
        UpdateButtonStates();
        StopReShadeWait();
        auto control=std::make_shared<gas::updates::DownloadControl>();
        m_downloadControl=control;
        SetComponentProgress(L"正在准备更新…",-1);
        auto queue=DispatcherQueue();
        auto weak=get_weak();
        const DWORD fpsPid=m_fpsWorkerProcess?GetProcessId(m_fpsWorkerProcess):0;
        auto root=m_core.BaseDirectory();
        bool prepared=false;
        std::wstring error;
        winrt::apartment_context ui;
        co_await winrt::resume_background();
        try
        {
            prepared=gas::updates::PrepareManagerUpdate(package,root,fpsPid,[queue,weak,control](std::wstring const& status,double fraction){
                queue.TryEnqueue([weak,status,fraction,control]{if(auto self=weak.get();self&&self->m_downloadControl==control)self->SetComponentProgress(status,fraction);});
            },control.get());
        }
        catch(std::exception const& e){error=winrt::to_hstring(e.what()).c_str();}
        catch(...){error=L"update-error";}
        co_await ui;
        m_installingComponent=false;
        m_downloadControl.reset();
        CancelDownloadButton().Visibility(Visibility::Collapsed);
        if(prepared)
        {
            SetComponentProgress(L"正在交接安装程序…",1);
            PostMessageW(WindowHandle(),WM_CLOSE,0,0);
            co_return;
        }
        m_operationBusy=false;
        ComponentProgress().Visibility(Visibility::Collapsed);
        m_reShadeRetryBlocked=false;
        UpdateButtonStates();
        if(control->Cancelled()){SetStatus(L"下载已取消。");co_return;}
        co_await ShowMessageAsync(L"更新失败",L"更新未完成："+error);
    }

    void MainWindow::OnOpenDataDirectoryClick(IInspectable const&, RoutedEventArgs const&)
    {
        OpenPath(m_core.DataDirectory());
    }

    void MainWindow::OnOpenLogClick(IInspectable const&, RoutedEventArgs const&)
    {
        OpenPath(m_core.LogFile());
    }

    void MainWindow::OpenPath(std::filesystem::path const& path)
    {
        if (path.empty()) return;
        auto text = path.wstring();
        auto result = reinterpret_cast<INT_PTR>(ShellExecuteW(WindowHandle(), L"open", text.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
        if (result <= 32) SetStatus(L"无法打开指定路径。");
    }

    std::wstring MainWindow::ChooseGameExecutable()
    {
        wchar_t fileBuffer[32768] = L"YuanShen.exe";
        static wchar_t filter[] = L"原神国服 (YuanShen.exe)\0YuanShen.exe\0可执行文件 (*.exe)\0*.exe\0\0";
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = WindowHandle();
        dialog.lpstrFilter = filter;
        dialog.lpstrFile = fileBuffer;
        dialog.nMaxFile = static_cast<DWORD>(std::size(fileBuffer));
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
        if (!GetOpenFileNameW(&dialog)) return {};
        return fileBuffer;
    }

    winrt::Windows::Foundation::IAsyncOperation<hstring> MainWindow::PromptTextAsync(
        std::wstring const& title,
        std::wstring const& message,
        std::wstring const& initial,
        std::wstring const& placeholder)
    {
        StackPanel panel;
        panel.Spacing(10);
        TextBlock description;
        description.Text(H(message));
        description.TextWrapping(TextWrapping::Wrap);
        panel.Children().Append(description);
        TextBox input;
        input.Text(H(initial));
        input.PlaceholderText(H(placeholder));
        panel.Children().Append(input);

        ContentDialog dialog;
        dialog.XamlRoot(RootGrid().XamlRoot());
        dialog.Title(box_value(H(title)));
        dialog.Content(panel);
        dialog.PrimaryButtonText(L"确定");
        dialog.CloseButtonText(L"取消");
        dialog.DefaultButton(ContentDialogButton::Primary);
        auto result = co_await dialog.ShowAsync();
        if (result != ContentDialogResult::Primary) co_return hstring{};
        co_return input.Text();
    }

    winrt::Windows::Foundation::IAsyncOperation<bool> MainWindow::ConfirmAsync(
        std::wstring const& title,
        std::wstring const& message,
        std::wstring const& primary)
    {
        ContentDialog dialog;
        dialog.XamlRoot(RootGrid().XamlRoot());
        dialog.Title(box_value(H(title)));
        TextBlock text;
        text.Text(H(message));
        text.TextWrapping(TextWrapping::Wrap);
        dialog.Content(text);
        dialog.PrimaryButtonText(H(primary));
        dialog.CloseButtonText(L"取消");
        dialog.DefaultButton(ContentDialogButton::Primary);
        auto result = co_await dialog.ShowAsync();
        co_return result == ContentDialogResult::Primary;
    }

    winrt::Windows::Foundation::IAsyncAction MainWindow::ShowMessageAsync(
        std::wstring const& title,
        std::wstring const& message)
    {
        ContentDialog dialog;
        dialog.XamlRoot(RootGrid().XamlRoot());
        dialog.Title(box_value(H(title)));
        TextBlock text;
        text.Text(H(message));
        text.TextWrapping(TextWrapping::Wrap);
        dialog.Content(text);
        dialog.CloseButtonText(L"确定");
        co_await dialog.ShowAsync();
    }

    void MainWindow::ShowMessage(std::wstring const& title, std::wstring const& message)
    {
        auto action = ShowMessageAsync(title, message);
        (void)action;
    }
}

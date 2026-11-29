#include "pch.h"
#include "MainWindow.xaml.h"
#include "StartupDiagnostics.h"
#include "resource.h"

#include <winrt/Microsoft.UI.Interop.h>
#include <tlhelp32.h>
#include <cmath>
#include <algorithm>

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Media;
using namespace Windows::UI;

namespace
{
    constexpr ULONGLONG kTransientStatusMilliseconds = 6000;

}

namespace winrt::GenshinAccountSwitcher::implementation
{
    void MainWindow::OnRootLoaded(IInspectable const&, RoutedEventArgs const&)
    {
        gas::diagnostics::TraceStartup("RootLoaded.enter");
        if (m_enhancementsInitialized)
        {
            gas::diagnostics::TraceStartup("RootLoaded.already-initialized");
            return;
        }
        m_enhancementsInitialized = true;

        try
        {
            Title(L"原神账号管理");
            gas::diagnostics::TraceStartup("RootLoaded.configure-window.begin");
            ConfigureFixedWindow();
            gas::diagnostics::TraceStartup("RootLoaded.configure-window.complete");
            gas::diagnostics::TraceStartup("RootLoaded.apply-icon.begin");
            ApplyWindowIcon();
            gas::diagnostics::TraceStartup("RootLoaded.apply-icon.complete");
            gas::diagnostics::TraceStartup("RootLoaded.initialize-tray.begin");
            InitializeTray();
            gas::diagnostics::TraceStartup("RootLoaded.initialize-tray.complete");

            if (m_monitorTimer)
            {
                m_monitorTimer.Stop();
            }

            gas::diagnostics::TraceStartup("RootLoaded.status-callback.begin");
            m_statusTextCallbackToken = StatusText().RegisterPropertyChangedCallback(
                TextBlock::TextProperty(),
                { this, &MainWindow::OnStatusTextPropertyChanged });
            gas::diagnostics::TraceStartup("RootLoaded.status-callback.complete");

            gas::diagnostics::TraceStartup("RootLoaded.enhanced-monitoring.begin");
            StartEnhancedMonitoring();
            gas::diagnostics::TraceStartup("RootLoaded.enhanced-monitoring.complete");
            gas::diagnostics::TraceStartup("RootLoaded.refresh-status.begin");
            RefreshUnifiedStatus(true);
            gas::diagnostics::TraceStartup("RootLoaded.refresh-status.complete");
            gas::diagnostics::TraceStartup("RootLoaded.complete");
        }
        catch (...)
        {
            gas::diagnostics::TraceCurrentException("RootLoaded.exception");
            if (m_monitorTimer && !m_monitorTimer.IsRunning())
            {
                m_monitorTimer.Start();
            }
            StatusText().Text(L"界面增强初始化失败，已回退到基础监测模式。");
            StatusText().Visibility(Visibility::Visible);
        }
    }

    void MainWindow::ConfigureFixedWindow()
    {
        auto hwnd = WindowHandle();
        if (!hwnd) return;

        auto style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        style &= ~(static_cast<LONG_PTR>(WS_THICKFRAME) | static_cast<LONG_PTR>(WS_MAXIMIZEBOX));
        SetWindowLongPtrW(hwnd, GWL_STYLE, style);

        if (auto menu = GetSystemMenu(hwnd, FALSE))
        {
            EnableMenuItem(menu, SC_MAXIMIZE, MF_BYCOMMAND | MF_GRAYED);
            DrawMenuBar(hwnd);
        }

        UINT dpi = GetDpiForWindow(hwnd);
        double scale = static_cast<double>(dpi) / 96.0;
        RECT rect{
            0,
            0,
            static_cast<LONG>(std::lround(780.0 * scale)),
            static_cast<LONG>(std::lround(760.0 * scale))
        };

        auto exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if (AdjustWindowRectExForDpi(
            &rect,
            static_cast<DWORD>(style),
            FALSE,
            static_cast<DWORD>(exStyle),
            dpi))
        {
            const auto width = rect.right - rect.left;
            const auto height = rect.bottom - rect.top;
            auto saved = m_core.LoadWindowPosition();
            RECT current{};
            GetWindowRect(hwnd, &current);
            POINT position = saved.value_or(POINT{ current.left, current.top });
            RECT requested{ position.x, position.y, position.x + width, position.y + height };
            MONITORINFO monitor{ sizeof(MONITORINFO) };
            if (GetMonitorInfoW(MonitorFromRect(&requested, MONITOR_DEFAULTTONEAREST), &monitor))
            {
                const auto& work = monitor.rcWork;
                position.x = std::clamp(position.x, work.left, (std::max)(work.left, work.right - width));
                position.y = std::clamp(position.y, work.top, (std::max)(work.top, work.bottom - height));
            }
            SetWindowPos(hwnd, nullptr, position.x, position.y, width, height,
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
    }

    void MainWindow::RememberWindowPosition() noexcept
    {
        try
        {
            auto hwnd = WindowHandle();
            if (!m_initialized || !hwnd || m_trayHidden || IsIconic(hwnd) || !IsWindowVisible(hwnd))
                return;
            RECT rect{};
            if (GetWindowRect(hwnd, &rect))
                m_core.SaveWindowPosition(POINT{ rect.left, rect.top });
        }
        catch (...) {}
    }

    void MainWindow::ApplyWindowIcon()
    {
        auto hwnd = WindowHandle();
        if (!hwnd) return;

        auto instance = GetModuleHandleW(nullptr);
        UINT dpi = GetDpiForWindow(hwnd);
        int smallCx = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
        int smallCy = GetSystemMetricsForDpi(SM_CYSMICON, dpi);
        int bigCx = GetSystemMetricsForDpi(SM_CXICON, dpi);
        int bigCy = GetSystemMetricsForDpi(SM_CYICON, dpi);

        auto smallIcon = reinterpret_cast<HICON>(LoadImageW(
            instance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
            smallCx, smallCy, LR_DEFAULTCOLOR | LR_SHARED));
        auto bigIcon = reinterpret_cast<HICON>(LoadImageW(
            instance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
            bigCx, bigCy, LR_DEFAULTCOLOR | LR_SHARED));

        if (bigIcon)
        {
            try
            {
                auto windowId = Microsoft::UI::GetWindowIdFromWindow(hwnd);
                auto appWindow = Microsoft::UI::Windowing::AppWindow::GetFromWindowId(windowId);
                auto iconId = Microsoft::UI::GetIconIdFromIcon(bigIcon);
                appWindow.SetIcon(iconId);
            }
            catch (...) {}
        }

        // Also update the underlying HWND. With a valid embedded multi-size ICO this keeps
        // the classic window icon and WinUI AppWindow icon consistent across shell surfaces.
        if (smallIcon) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
        if (bigIcon) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(bigIcon));
    }

    DWORD MainWindow::FindCurrentSessionGameProcessId()
    {
        DWORD currentSession{};
        if (!ProcessIdToSessionId(GetCurrentProcessId(), &currentSession)) return 0;

        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) return 0;

        DWORD resultPid = 0;
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        if (Process32FirstW(snapshot, &entry))
        {
            do
            {
                if (_wcsicmp(entry.szExeFile, L"YuanShen.exe") != 0) continue;
                DWORD session{};
                if (ProcessIdToSessionId(entry.th32ProcessID, &session) && session == currentSession)
                {
                    resultPid = entry.th32ProcessID;
                    break;
                }
            } while (Process32NextW(snapshot, &entry));
        }

        CloseHandle(snapshot);
        return resultPid;
    }

    void MainWindow::StartEnhancedMonitoring()
    {
        auto queue = DispatcherQueue();
        if (!queue) return;

        ReleaseTrackedGameProcess();
        m_gameWasRunning = m_core.IsGameRunning();
        m_lastObservedGameRunning = m_gameWasRunning;

        m_processDiscoveryTimer = queue.CreateTimer();
        m_processDiscoveryTimer.Interval(std::chrono::milliseconds(2000));
        m_processDiscoveryTimer.IsRepeating(true);
        m_processDiscoveryTimer.Tick({ this, &MainWindow::OnProcessDiscoveryTick });
        m_processDiscoveryTimer.Start();

        m_statusTimer = queue.CreateTimer();
        m_statusTimer.Interval(std::chrono::milliseconds(500));
        m_statusTimer.IsRepeating(true);
        m_statusTimer.Tick({ this, &MainWindow::OnStatusTimerTick });
        m_statusTimer.Start();

        DiscoverCurrentSessionGame();
    }

    void MainWindow::OnProcessDiscoveryTick(Microsoft::UI::Dispatching::DispatcherQueueTimer const&, IInspectable const&)
    {
        DiscoverCurrentSessionGame();
    }

    void MainWindow::DiscoverCurrentSessionGame()
    {
        if (m_trackedGameProcess) return;
        DWORD pid = FindCurrentSessionGameProcessId();
        if (pid == 0)
        {
            m_gameWasRunning = m_core.IsGameRunning();
            return;
        }
        TrackGameProcess(pid);
    }

    void MainWindow::TrackGameProcess(DWORD pid)
    {
        if (pid == 0 || m_trackedGameProcess) return;

        HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process) return;

        m_trackedGameProcess = process;
        m_trackedGamePid = pid;
        m_gameWasRunning = true;
        m_lastObservedGameRunning = true;
        m_launchPending = false;
        RefreshUi(false, false);
        UpdateButtonStates();
        RefreshUnifiedStatus(true);
    }

    void MainWindow::ReleaseTrackedGameProcess()
    {
        m_gameExitWait = nullptr;
        if (m_trackedGameProcess)
        {
            CloseHandle(m_trackedGameProcess);
            m_trackedGameProcess = nullptr;
        }
        m_trackedGamePid = 0;
    }

    void MainWindow::OnTrackedGameExited()
    {
        ReleaseTrackedGameProcess();
        // Another YuanShen process may still be running; do not settle early.
        if (m_core.IsGameRunning())
        {
            m_gameWasRunning = true;
            m_lastObservedGameRunning = true;
            DiscoverCurrentSessionGame();
            UpdateButtonStates();
            RefreshUnifiedStatus(true);
            return;
        }
        m_gameWasRunning = false;
        m_lastObservedGameRunning = false;
        SetStatus(L"游戏已退出，正在同步账号状态…");
        SettleAndReconcileAsync(false);
        UpdateButtonStates();
    }

    void MainWindow::OnStatusTextPropertyChanged(DependencyObject const&, DependencyProperty const&)
    {
        if (m_settingUnifiedStatus) return;
        auto text = StatusText().Text();
        StatusText().Visibility(Visibility::Visible);
        m_statusOverrideUntil = text.empty()
            ? 0
            : GetTickCount64() + kTransientStatusMilliseconds;
    }

    void MainWindow::OnStatusTimerTick(Microsoft::UI::Dispatching::DispatcherQueueTimer const&, IInspectable const&)
    {
        if (m_trackedGameProcess)
        {
            DWORD waitResult = WaitForSingleObject(m_trackedGameProcess, 0);
            if (waitResult == WAIT_OBJECT_0)
            {
                OnTrackedGameExited();
                return;
            }
            if (waitResult == WAIT_FAILED)
            {
                ReleaseTrackedGameProcess();
                m_gameWasRunning = false;
            }
        }

        bool running = m_core.IsGameRunning();
        if (running)
        {
            m_lastObservedGameRunning = true;
            m_gameWasRunning = true;
            m_launchPending = false;
        }
        else if (m_lastObservedGameRunning)
        {
            m_lastObservedGameRunning = false;
            m_gameWasRunning = false;
            SetStatus(L"游戏已退出，正在同步账号状态…");
            SettleAndReconcileAsync(false);
        }
        if (!running && m_launchPending && GetTickCount64() >= m_launchPendingDeadline)
        {
            m_launchPending = false;
            SetStatus(L"未检测到游戏进程，请确认游戏是否成功启动。");
        }
        UpdateButtonStates();
        RefreshFpsStatus();
        // The running/synchronizing state must supersede transient status text.
        RefreshUnifiedStatus(running || m_settlementRunning);
    }

    void MainWindow::SetFpsStatus(std::wstring const& text)
    {
        if (m_fpsStatus == text) return;
        m_fpsStatus = text;
        RefreshUnifiedStatus(false);
    }

    void MainWindow::RefreshUnifiedStatus(bool force)
    {
        if (!m_initialized)
        {
            StatusText().Visibility(Visibility::Visible);
            return;
        }

        if (!force && m_statusOverrideUntil != 0 && GetTickCount64() < m_statusOverrideUntil)
        {
            StatusText().Visibility(Visibility::Visible);
            return;
        }

        m_statusOverrideUntil = 0;
        auto status = BuildBaseStatusText();
        if (!m_fpsStatus.empty() &&
            (status == L"游戏未运行" ||
             status == L"游戏运行中" ||
             status == L"游戏正在运行，请完全退出后再切换账号。"))
        {
            status = m_fpsStatus;
        }
        SetUnifiedStatusText(status);
    }

    std::wstring MainWindow::BuildBaseStatusText() const
    {
        if (m_core.IsGameRunning()) return L"游戏正在运行，请完全退出后再切换账号。";
        if (m_launchPending) return L"正在启动游戏，等待检测到游戏进程…";
        if (m_settlementRunning) return L"游戏已退出，正在同步账号状态…";
        if (m_settlementFailed) return L"登录态同步未完成，请使用“更多 → 刷新状态”重试。";
        switch (m_currentState.matchKind)
        {
        case gas::CurrentMatchKind::UniqueUidCredentialChanged:
            return m_gameWasRunning
                ? L"登录信息已变化，游戏退出后将自动同步。"
                : L"登录信息已变化，正在等待自动同步。";
        case gas::CurrentMatchKind::AmbiguousUid:
            return L"当前 UID 对应多条已保存记录，无法自动判断对应记录。";
        case gas::CurrentMatchKind::Inconsistent:
            return L"UID 与登录凭据暂时不一致，本次不会自动写入。";
        case gas::CurrentMatchKind::None:
            if (m_currentState.hasAdl && !m_currentState.uid.empty())
                return L"检测到未保存账号，可在当前账号区域添加。";
            break;
        default:
            break;
        }

        return m_gameWasRunning ? L"游戏运行中" : L"游戏未运行";
    }

    void MainWindow::SetUnifiedStatusText(std::wstring const& text)
    {
        m_settingUnifiedStatus = true;
        StatusText().Text(hstring(text));
        StatusText().Visibility(Visibility::Visible);
        m_settingUnifiedStatus = false;
    }
}

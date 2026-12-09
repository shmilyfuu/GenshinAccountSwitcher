#include "pch.h"
#include "MainWindow.xaml.h"
#include "StartupDiagnostics.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>


using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Controls::Primitives;

namespace winrt::GameLauncher::implementation
{
    void MainWindow::InitializeFpsControls()
    {
        gas::diagnostics::TraceStartup("Fps.initialize.begin");
        m_fpsConfigPath = m_core.DataDirectory() / L"fps-settings.json";
        m_fpsStatusPath = m_core.DataDirectory() / L"fps-worker-status.json";

        gas::diagnostics::TraceStartup("Fps.config-read.begin");
        try
        {
            std::ifstream stream(m_fpsConfigPath, std::ios::binary);
            if (stream)
            {
                std::string bytes(std::istreambuf_iterator<char>{stream}, {});
                auto config = Windows::Data::Json::JsonObject::Parse(winrt::to_hstring(bytes));
                m_fpsEnabled = config.GetNamedBoolean(L"enabled", false);
                m_fpsTarget = std::clamp(
                    static_cast<int>(std::lround(config.GetNamedNumber(L"fps", 120.0))),
                    1, 1000);
            }
        }
        catch (...)
        {
            gas::diagnostics::TraceCurrentException("Fps.config-read.exception");
            m_fpsEnabled = false;
            m_fpsTarget = 120;
        }
        gas::diagnostics::TraceStartup("Fps.config-read.complete");
        if (!m_fpsComponentInstalled) DisableUnavailableFps();

        gas::diagnostics::TraceStartup("Fps.inputs-set.begin");
        UpdateFpsInputs();
        gas::diagnostics::TraceStartup("Fps.inputs-set.complete");

        // Attach handlers only after applying the saved values to the live
        // controls. Their first change notifications are initialization work.
        gas::diagnostics::TraceStartup("Fps.handlers-register.begin");
        FpsToggle().Toggled({ this, &MainWindow::OnFpsToggleChanged });
        FpsNumber().ValueChanged({ this, &MainWindow::OnFpsNumberChanged });
        FpsSlider().ValueChanged({ this, &MainWindow::OnFpsSliderChanged });
        gas::diagnostics::TraceStartup("Fps.handlers-register.complete");

        m_fpsControlsReady = true;
        UpdateButtonStates();
        if (m_fpsEnabled)
        {
            gas::diagnostics::TraceStartup("Fps.worker-launch.begin");
            EnsureFpsWorkerRunning();
            gas::diagnostics::TraceStartup("Fps.worker-launch.complete");
        }
        gas::diagnostics::TraceStartup("Fps.status-refresh.begin");
        RefreshFpsStatus();
        gas::diagnostics::TraceStartup("Fps.status-refresh.complete");
        gas::diagnostics::TraceStartup("Fps.initialize.complete");
    }

    void MainWindow::SaveFpsSettings()
    {
        m_fpsConfigWriteFailed = false;
        try
        {
            using namespace Windows::Data::Json;
            JsonObject object;
            object.Insert(L"enabled", JsonValue::CreateBooleanValue(m_fpsEnabled));
            object.Insert(L"fps", JsonValue::CreateNumberValue(static_cast<double>(m_fpsTarget)));
            auto bytes = winrt::to_string(object.Stringify());
            auto temporary = m_fpsConfigPath;
            temporary += L".tmp";

            {
                std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
                stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
                stream.flush();
                if (!stream) throw std::runtime_error("fps-config-write");
            }

            if (!MoveFileExW(temporary.c_str(), m_fpsConfigPath.c_str(),
                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                throw std::runtime_error("fps-config-replace");
        }
        catch (...)
        {
            m_fpsConfigWriteFailed = true;
        }
    }

    void MainWindow::DisableUnavailableFps()
    {
        if (m_fpsEnabled)
        {
            m_fpsEnabled=false;
            m_fpsRestartPending=false;
            SaveFpsSettings();
        }
        if (m_fpsControlsReady) UpdateFpsInputs();
    }

    void MainWindow::UpdateFpsInputs()
    {
        m_syncingFpsControls = true;
        FpsToggle().IsOn(m_fpsEnabled);
        FpsToggleStateText().Text(winrt::hstring(L"目标帧率 "+std::to_wstring(m_fpsTarget)+L" FPS"));
        FpsNumber().Value(static_cast<double>(m_fpsTarget));
        FpsSlider().Value(static_cast<double>(m_fpsTarget));
        FpsNumber().IsEnabled(m_componentsChecked && m_fpsEnabled && m_fpsComponentInstalled && !m_operationBusy);
        FpsSlider().IsEnabled(m_componentsChecked && m_fpsEnabled && m_fpsComponentInstalled && !m_operationBusy);
        m_syncingFpsControls = false;
    }

    void MainWindow::OnFpsToggleChanged(IInspectable const&, RoutedEventArgs const&)
    {
        if (!m_fpsControlsReady || m_syncingFpsControls) return;
        if (!m_componentsChecked || !m_fpsComponentInstalled)
        {
            DisableUnavailableFps();
            UpdateFpsInputs();
            return;
        }
        m_fpsEnabled = FpsToggle().IsOn();
        m_fpsRetryCount=0;m_fpsRetryAt=0;
        UpdateFpsInputs();
        SaveFpsSettings();
        if (!m_fpsEnabled && m_fpsWorkerProcess) m_fpsRestartPending = true;
        if (m_fpsEnabled && !m_fpsConfigWriteFailed) EnsureFpsWorkerRunning();
        RefreshFpsStatus();
    }

    void MainWindow::OnFpsNumberChanged(IInspectable const&, NumberBoxValueChangedEventArgs const& args)
    {
        if (!m_fpsControlsReady || m_syncingFpsControls || !std::isfinite(args.NewValue()))
            return;
        const auto value = std::clamp(static_cast<int>(std::lround(args.NewValue())), 1, 1000);
        if (value == m_fpsTarget) return;
        m_fpsTarget = value;
        UpdateFpsInputs();
        SaveFpsSettings();
        RefreshFpsStatus();
    }

    void MainWindow::OnFpsSliderChanged(IInspectable const&, RangeBaseValueChangedEventArgs const& args)
    {
        if (!m_fpsControlsReady || m_syncingFpsControls || !std::isfinite(args.NewValue()))
            return;
        const auto value = std::clamp(static_cast<int>(std::lround(args.NewValue())), 1, 1000);
        if (value == m_fpsTarget) return;
        m_fpsTarget = value;
        UpdateFpsInputs();
        SaveFpsSettings();
        RefreshFpsStatus();
    }

    void MainWindow::CloseFpsWorkerHandle()
    {
        if (!m_fpsWorkerProcess) return;
        CloseHandle(m_fpsWorkerProcess);
        m_fpsWorkerProcess = nullptr;
        if(m_fpsStopEvent){CloseHandle(m_fpsStopEvent);m_fpsStopEvent=nullptr;}
    }

    void MainWindow::StopFpsWorker(){
        if(!m_fpsWorkerProcess)return;
        if(m_fpsStopEvent)SetEvent(m_fpsStopEvent);
        if(WaitForSingleObject(m_fpsWorkerProcess,3000)==WAIT_TIMEOUT){
            TerminateProcess(m_fpsWorkerProcess,ERROR_CANCELLED);
            WaitForSingleObject(m_fpsWorkerProcess,1000);
        }
        CloseFpsWorkerHandle();
    }

    void MainWindow::EnsureFpsWorkerRunning()
    {
        if (!m_fpsEnabled || m_appExiting || !m_componentsChecked) return;
        if (m_fpsWorkerProcess)
        {
            if (WaitForSingleObject(m_fpsWorkerProcess, 0) == WAIT_TIMEOUT)
                return;
            CloseFpsWorkerHandle();
        }

        m_fpsRestartPending = false;
        auto executable = m_core.BaseDirectory() / L"app" / L"fps-worker" / L"GenshinFpsWorker.exe";
        if (!m_fpsComponentInstalled || !m_core.FpsMissingFiles().empty())
        {
            m_fpsWorkerLaunchFailed = true;
            return;
        }

        std::error_code ec;
        std::filesystem::remove(m_fpsStatusPath, ec);

        auto eventName=L"Local\\GenshinAccountSwitcher.FpsStop."+std::to_wstring(GetCurrentProcessId());
        m_fpsStopEvent=CreateEventW(nullptr,TRUE,FALSE,eventName.c_str());
        if(!m_fpsStopEvent){m_fpsWorkerLaunchFailed=true;return;}
        ResetEvent(m_fpsStopEvent);
        const auto arguments = L"--parent " + std::to_wstring(GetCurrentProcessId());
        const auto workingDirectory = executable.parent_path().wstring();

        std::wstring command = L"\"" + executable.wstring() + L"\" " + arguments;
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESHOWWINDOW;
        startup.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION process{};
        gas::diagnostics::TraceStartup("Fps.worker-create.begin");
        const BOOL created = CreateProcessW(executable.c_str(), command.data(),
            nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
            workingDirectory.c_str(), &startup, &process);
        if (!created)
        {
            const auto error = GetLastError();
            m_fpsWorkerLaunchFailed = true;
            CloseHandle(m_fpsStopEvent);m_fpsStopEvent=nullptr;
            gas::diagnostics::TraceHresult("Fps.worker-create.failed",
                HRESULT_FROM_WIN32(error), L"CreateProcessW failed");
            return;
        }

        m_fpsWorkerLaunchFailed = false;
        m_fpsRetryAt=0;
        CloseHandle(process.hThread);
        m_fpsWorkerProcess = process.hProcess;
        gas::diagnostics::TraceStartup("Fps.worker-create.complete");
    }

    void MainWindow::RefreshFpsStatus()
    {
        if (!m_fpsControlsReady) return;

        if (m_fpsWorkerProcess && WaitForSingleObject(m_fpsWorkerProcess, 0) == WAIT_OBJECT_0)
        {
            CloseFpsWorkerHandle();
            if(m_fpsEnabled&&m_fpsRetryCount<3)m_fpsRetryAt=GetTickCount64()+2000*(m_fpsRetryCount+1);
        }
        if(!m_fpsWorkerProcess&&m_fpsEnabled&&!m_operationBusy&&!m_fpsConfigWriteFailed&&!m_core.IsGameRunning(false)&&m_fpsRetryCount<3&&
           (m_fpsRestartPending||(m_fpsRetryAt&&GetTickCount64()>=m_fpsRetryAt))){
            ++m_fpsRetryCount;m_fpsRetryAt=GetTickCount64()+2000*(m_fpsRetryCount+1);
            EnsureFpsWorkerRunning();
        }

        if (m_fpsConfigWriteFailed)
        {
            SetFpsStatus(L"帧率设置保存失败，请检查数据目录权限");
            return;
        }

        if (m_fpsComponentInstalled && !m_operationBusy && !m_core.FpsMissingFiles().empty())
            RefreshLaunchSettingsUi();
        if (!m_fpsComponentInstalled)
        {
            DisableUnavailableFps();
            SetFpsStatus(L"帧率组件文件不完整，请下载修复");
            return;
        }
        if (!m_fpsEnabled)
        {
            SetFpsStatus(m_fpsWorkerProcess
                ? (m_core.IsGameRunning() ? L"已关闭，当前游戏退出后生效" : L"正在关闭帧率后台…")
                : L"帧率解锁已关闭");
            return;
        }

        if (m_fpsWorkerLaunchFailed)
        {
            SetFpsStatus(L"帧率后台启动失败，可关闭开关后重试");
            return;
        }

        if (!m_fpsWorkerProcess)
        {
            SetFpsStatus(L"帧率后台尚未启动");
            return;
        }

        if (WaitForSingleObject(m_fpsWorkerProcess, 0) != WAIT_TIMEOUT)
        {
            SetFpsStatus(L"帧率后台已退出，可关闭开关后重试");
            return;
        }

        std::wstring status = L"帧率后台启动中…";
        try
        {
            std::ifstream stream(m_fpsStatusPath, std::ios::binary);
            if (stream)
            {
                std::string bytes(std::istreambuf_iterator<char>{stream}, {});
                auto result = Windows::Data::Json::JsonObject::Parse(winrt::to_hstring(bytes));
                auto state = result.GetNamedString(L"state", L"");
                if (state == L"waiting") status = L"帧率后台已就绪，等待原神启动";
                else if (state == L"connecting") status = L"正在连接原神帧率模块…";
                else if (state == L"active")
                    status = L"帧率解锁已连接 · " + std::to_wstring(m_fpsTarget) + L" FPS";
                else if (state == L"conflict") status = L"检测到其他帧率解锁器，请先退出";
                else if (state == L"error") status = L"帧率模块连接失败，请检查游戏版本";
            }
        }
        catch (...) {}
        SetFpsStatus(status);
    }
}

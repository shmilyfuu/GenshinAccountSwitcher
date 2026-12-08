#include "pch.h"
#include "App.xaml.h"
#include "MainWindow.xaml.h"
#include "UpdateSupport.h"
#include <microsoft.ui.xaml.window.h>
#include <dwmapi.h>
#include <winrt/Microsoft.UI.Interop.h>
#include "WindowIcon.h"
#include "StartupDiagnostics.h"
#pragma comment(lib,"Dwmapi.lib")
namespace winrt::GameLauncher::implementation
{
    App::App(){InitializeComponent();}
    winrt::fire_and_forget App::OnLaunched(Microsoft::UI::Xaml::LaunchActivatedEventArgs const&)
    {
        if(gas::updates::IsApplyInvocation()){gas::updates::RunApplyWindow(m_window);co_return;}
        using Microsoft::Windows::AppLifecycle::AppInstance;
        auto instance=AppInstance::FindOrRegisterForKey(L"shmilyfuu.GameLauncher");
        if(!instance.IsCurrent()){
            AllowSetForegroundWindow(instance.ProcessId());
            co_await instance.RedirectActivationToAsync(AppInstance::GetCurrent().GetActivatedEventArgs());
            ::ExitProcess(0);
        }
        m_dispatcher=Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread();
        m_redirectedToken=instance.Activated({this,&App::OnRedirectedActivation});
        gas::diagnostics::TraceStartup("App.main-window.create.begin");
        try{
        m_window=winrt::make<MainWindow>();
        m_window.Title(L"游戏启动管理器");
        HWND hwnd{};m_window.as<::IWindowNative>()->get_WindowHandle(&hwnd);
        BOOL dark=TRUE;DwmSetWindowAttribute(hwnd,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof(dark));
        BOOL cloak=TRUE;
        const auto cloakResult=DwmSetWindowAttribute(hwnd,DWMWA_CLOAK,&cloak,sizeof(cloak));
        if(FAILED(cloakResult))gas::diagnostics::TraceHresult("App.main-window.cloak",cloakResult,L"DWM cloak unavailable");
        const auto dpi=GetDpiForWindow(hwnd);
        m_window.AppWindow().Resize({MulDiv(760,dpi,96),MulDiv(640,dpi,96)});
        MainWindow::RestoreStartupPlacement(hwnd);
        gas::diagnostics::TraceStartup("App.main-window.activate.begin");
        gas::ShowAppWindow(m_window);
        gas::diagnostics::TraceStartup("App.main-window.activate.complete");
        }catch(...){gas::diagnostics::TraceCurrentException("App.main-window.exception");throw;}
    }
    void App::OnRedirectedActivation(IInspectable const&,Microsoft::Windows::AppLifecycle::AppActivationArguments const&)
    {
        if(m_dispatcher)m_dispatcher.TryEnqueue([this]{
            if(!m_window)return;
            HWND hwnd{};m_window.as<::IWindowNative>()->get_WindowHandle(&hwnd);
            ShowWindow(hwnd,SW_RESTORE);SetForegroundWindow(hwnd);m_window.Activate();
        });
    }
}

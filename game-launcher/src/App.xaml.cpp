#include "pch.h"
#include "App.xaml.h"
#include "MainWindow.xaml.h"
#include "UpdateSupport.h"
#include <microsoft.ui.xaml.window.h>
#include <dwmapi.h>
#include <winrt/Microsoft.UI.Interop.h>
#include "resource.h"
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
        m_window=winrt::make<MainWindow>();
        m_window.Title(L"游戏启动管理器");
        HWND hwnd{};m_window.as<::IWindowNative>()->get_WindowHandle(&hwnd);
        BOOL dark=TRUE;DwmSetWindowAttribute(hwnd,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof(dark));
        const auto dpi=GetDpiForWindow(hwnd);
        m_window.AppWindow().Resize({MulDiv(1000,dpi,96),MulDiv(720,dpi,96)});
        auto instanceHandle=GetModuleHandleW(nullptr);
        auto smallIcon=reinterpret_cast<HICON>(LoadImageW(instanceHandle,MAKEINTRESOURCEW(IDI_APP_ICON),IMAGE_ICON,
            GetSystemMetricsForDpi(SM_CXSMICON,dpi),GetSystemMetricsForDpi(SM_CYSMICON,dpi),LR_DEFAULTCOLOR|LR_SHARED));
        auto bigIcon=reinterpret_cast<HICON>(LoadImageW(instanceHandle,MAKEINTRESOURCEW(IDI_APP_ICON),IMAGE_ICON,
            GetSystemMetricsForDpi(SM_CXICON,dpi),GetSystemMetricsForDpi(SM_CYICON,dpi),LR_DEFAULTCOLOR|LR_SHARED));
        if(bigIcon)try{m_window.AppWindow().SetIcon(Microsoft::UI::GetIconIdFromIcon(bigIcon));}catch(...){}
        if(smallIcon)SendMessageW(hwnd,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(smallIcon));
        if(bigIcon)SendMessageW(hwnd,WM_SETICON,ICON_BIG,reinterpret_cast<LPARAM>(bigIcon));
        m_window.Activate();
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

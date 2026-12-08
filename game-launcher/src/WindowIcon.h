#pragma once
#include <microsoft.ui.xaml.window.h>
#include <winrt/Microsoft.UI.Interop.h>
#include "resource.h"

namespace gas
{
    inline void ShowAppWindow(winrt::Microsoft::UI::Xaml::Window const& window)
    {
        HWND hwnd{};
        window.as<::IWindowNative>()->get_WindowHandle(&hwnd);
        if(hwnd)
        {
            const auto dpi=GetDpiForWindow(hwnd);
            auto instanceHandle=GetModuleHandleW(nullptr);
            auto smallIcon=reinterpret_cast<HICON>(LoadImageW(instanceHandle,MAKEINTRESOURCEW(IDI_APP_ICON),IMAGE_ICON,
                GetSystemMetricsForDpi(SM_CXSMICON,dpi),GetSystemMetricsForDpi(SM_CYSMICON,dpi),LR_DEFAULTCOLOR|LR_SHARED));
            auto bigIcon=reinterpret_cast<HICON>(LoadImageW(instanceHandle,MAKEINTRESOURCEW(IDI_APP_ICON),IMAGE_ICON,
                GetSystemMetricsForDpi(SM_CXICON,dpi),GetSystemMetricsForDpi(SM_CYICON,dpi),LR_DEFAULTCOLOR|LR_SHARED));
            if(bigIcon)try{window.AppWindow().SetIcon(winrt::Microsoft::UI::GetIconIdFromIcon(bigIcon));}catch(...){}
            if(smallIcon)SendMessageW(hwnd,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(smallIcon));
            if(bigIcon)SendMessageW(hwnd,WM_SETICON,ICON_BIG,reinterpret_cast<LPARAM>(bigIcon));
        }
        window.Activate();
    }
}

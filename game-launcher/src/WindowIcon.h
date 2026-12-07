#pragma once
#include <winrt/Microsoft.UI.Interop.h>
#include "resource.h"

namespace gas
{
    inline void SetWindowIcon(winrt::Microsoft::UI::Xaml::Window const& window,HWND hwnd)
    {
        if(!hwnd)return;
        const auto dpi=GetDpiForWindow(hwnd);
        auto module=GetModuleHandleW(nullptr);
        auto small=reinterpret_cast<HICON>(LoadImageW(module,MAKEINTRESOURCEW(IDI_APP_ICON),IMAGE_ICON,
            GetSystemMetricsForDpi(SM_CXSMICON,dpi),GetSystemMetricsForDpi(SM_CYSMICON,dpi),LR_DEFAULTCOLOR|LR_SHARED));
        auto big=reinterpret_cast<HICON>(LoadImageW(module,MAKEINTRESOURCEW(IDI_APP_ICON),IMAGE_ICON,
            GetSystemMetricsForDpi(SM_CXICON,dpi),GetSystemMetricsForDpi(SM_CYICON,dpi),LR_DEFAULTCOLOR|LR_SHARED));
        if(big)try{window.AppWindow().SetIcon(winrt::Microsoft::UI::GetIconIdFromIcon(big));}catch(...){}
        if(small)SendMessageW(hwnd,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(small));
        if(big)SendMessageW(hwnd,WM_SETICON,ICON_BIG,reinterpret_cast<LPARAM>(big));
    }
}

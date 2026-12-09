#include "pch.h"
#include "MainWindow.xaml.h"
#include <commctrl.h>
#include <shellapi.h>
#include <fstream>
#include <iterator>
#include <algorithm>
#include "resource.h"
#pragma comment(lib,"Comctl32.lib")
#pragma comment(lib,"Shell32.lib")
using namespace winrt;
using namespace Windows::Data::Json;
namespace winrt::GameLauncher::implementation {
namespace {constexpr UINT TrayMessage=WM_APP+41;constexpr UINT TrayId=1;constexpr UINT_PTR SubclassId=41;}
int MainWindow::MinimumWindowWidth(HWND hwnd,bool paneOpen,UINT dpi) noexcept{
    constexpr int contentWidth=400;
    const int clientWidth=MulDiv(contentWidth+static_cast<int>(paneOpen?gas::kExpandedPaneWidth:gas::kCompactPaneWidth),dpi,96);
    RECT rect{0,0,clientWidth,0};
    if(AdjustWindowRectExForDpi(&rect,static_cast<DWORD>(GetWindowLongPtrW(hwnd,GWL_STYLE)),FALSE,
        static_cast<DWORD>(GetWindowLongPtrW(hwnd,GWL_EXSTYLE)),dpi))
        return rect.right-rect.left;
    return clientWidth;
}
void MainWindow::ResizeForNavigationPane(bool previous,bool opened){
    auto hwnd=Hwnd();
    RECT rect{};if(previous==opened||IsZoomed(hwnd)||IsIconic(hwnd)||!GetWindowRect(hwnd,&rect))return;
    const auto dpi=GetDpiForWindow(hwnd);
    const auto paneWidth=[dpi](bool open){return MulDiv(static_cast<int>(open?gas::kExpandedPaneWidth:gas::kCompactPaneWidth),dpi,96);};
    const int original=rect.right-rect.left;
    int width=(std::max)(MinimumWindowWidth(hwnd,opened,dpi),original+paneWidth(opened)-paneWidth(previous));
    int x=rect.left;
    MONITORINFO info{sizeof(info)};
    if(GetMonitorInfoW(MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST),&info)){
        width=(std::min)(width,static_cast<int>(info.rcWork.right-info.rcWork.left));
        x=std::clamp(x,static_cast<int>(info.rcWork.left),static_cast<int>(info.rcWork.right-width));
    }
    SetWindowPos(hwnd,nullptr,x,rect.top,width,rect.bottom-rect.top,SWP_NOZORDER|SWP_NOACTIVATE);
}
void MainWindow::ApplySizeLock(){
    auto presenter=AppWindow().Presenter().try_as<Microsoft::UI::Windowing::OverlappedPresenter>();
    if(presenter){
        if(prefs.sizeLocked&&IsZoomed(Hwnd()))presenter.Restore();
        presenter.IsResizable(!prefs.sizeLocked);
        presenter.IsMaximizable(!prefs.sizeLocked);
    }
    SizeLockButton().IsChecked(box_value(prefs.sizeLocked).as<Windows::Foundation::IReference<bool>>());
    SizeLockIcon().Glyph(prefs.sizeLocked?L"\uE72E":L"\uE785");
    Microsoft::UI::Xaml::Controls::ToolTipService::SetToolTip(SizeLockButton(),box_value(prefs.sizeLocked?L"解锁窗口大小":L"锁定窗口大小"));
}
void MainWindow::OnSizeLockClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&){
    if(!initialized||closing||handoff)return;
    auto checked=SizeLockButton().IsChecked();
    prefs.sizeLocked=checked&&checked.Value();
    ApplySizeLock();StorePrefs();SaveWindowPlacement();
}
void MainWindow::InitTray(){
    auto hwnd=Hwnd();
    taskbarCreated=RegisterWindowMessageW(L"TaskbarCreated");
    SetWindowSubclass(hwnd,TraySubclass,SubclassId,reinterpret_cast<DWORD_PTR>(this));
    NOTIFYICONDATAW n{};n.cbSize=sizeof(n);n.hWnd=hwnd;n.uID=TrayId;n.uFlags=NIF_ICON|NIF_MESSAGE|NIF_TIP;
    n.uCallbackMessage=TrayMessage;n.hIcon=reinterpret_cast<HICON>(SendMessageW(hwnd,WM_GETICON,ICON_SMALL,0));
    if(!n.hIcon)n.hIcon=LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDI_APP_ICON));
    wcscpy_s(n.szTip,L"游戏启动管理器");
    trayAdded=Shell_NotifyIconW(NIM_ADD,&n)!=FALSE;
}
void MainWindow::RemoveTray() noexcept{
    try{NOTIFYICONDATAW n{};n.cbSize=sizeof(n);n.hWnd=Hwnd();n.uID=TrayId;Shell_NotifyIconW(NIM_DELETE,&n);trayAdded=false;}catch(...){}
}
void MainWindow::RestoreWindow(){
    auto hwnd=Hwnd();ShowWindow(hwnd,SW_RESTORE);SetForegroundWindow(hwnd);Activate();
}
void MainWindow::TrayMenu(){
    auto menu=CreatePopupMenu();if(!menu)return;
    struct Guard{HMENU h;~Guard(){DestroyMenu(h);}} guard{menu};
    AppendMenuW(menu,MF_STRING,1,L"显示主窗口");
    auto gameMenu=CreatePopupMenu(),accountMenu=CreatePopupMenu();
    const bool locked=closing||installing||dialogOpen||m_operationBusy||m_settlementRunning;
    if(gameMenu){
        for(size_t i=0;i<sessions.size()&&i<1000;++i){
            auto const& s=sessions[i];auto text=s->profile.name+L" · "+s->status;
            bool available=!locked&&(s->stage==gas::Stage::Idle||s->stage==gas::Stage::Armed)&&gas::ValidExe(s->profile.game)&&!gas::TargetRunning(s->profile.game);
            if(IsGenshin(s.get()))available=available&&!IsInteractionBlocked();
            AppendMenuW(gameMenu,MF_STRING|(available?MF_ENABLED:MF_GRAYED),100+static_cast<UINT>(i),text.c_str());
        }
        AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(gameMenu),L"启动游戏");
    }
    if(accountMenu){
        for(size_t i=0;i<m_core.Accounts().size()&&i<1000;++i){
            auto const& a=m_core.Accounts()[i];auto text=a.name+L" · UID "+a.uid;
            UINT flags=MF_STRING;
            if(IsInteractionBlocked())flags|=MF_GRAYED;
            if(static_cast<int>(i)==m_currentState.accountIndex)flags|=MF_CHECKED|MF_GRAYED;
            AppendMenuW(accountMenu,flags,2000+static_cast<UINT>(i),text.c_str());
        }
        AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(accountMenu),L"原神账号");
    }
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);AppendMenuW(menu,MF_STRING|(locked?MF_GRAYED:MF_ENABLED),2,L"退出");
    POINT pos{};GetCursorPos(&pos);auto hwnd=Hwnd();SetForegroundWindow(hwnd);
    auto cmd=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON|TPM_NONOTIFY,pos.x,pos.y,0,hwnd,nullptr);
    PostMessageW(hwnd,WM_NULL,0,0);
    if(cmd==1){RestoreWindow();return;}
    if(cmd==2&&!locked){exitRequested=true;PostMessageW(hwnd,WM_CLOSE,0,0);return;}
    if(locked||closing||installing||dialogOpen||m_operationBusy)return;
    if(cmd>=100&&cmd<1100&&cmd-100<sessions.size()){
        Select(sessions[cmd-100].get());RestoreWindow();OnStartClick(nullptr,nullptr);return;
    }
    if(cmd>=2000&&cmd<3000&&cmd-2000<m_core.Accounts().size()&&!IsInteractionBlocked()){
        auto it=std::find_if(sessions.begin(),sessions.end(),[this](auto const& s){return IsGenshin(s.get());});
        if(it!=sessions.end()){Select(it->get());RestoreWindow();SwitchAccountAsync(static_cast<int>(cmd-2000));}
    }
}
LRESULT CALLBACK MainWindow::TraySubclass(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data){
    auto self=reinterpret_cast<MainWindow*>(data);
    try{
        if(msg==TrayMessage){
            if(lp==WM_LBUTTONDBLCLK){self->RestoreWindow();return 0;}
            if(lp==WM_RBUTTONUP){self->TrayMenu();return 0;}
        }
        if(msg==self->taskbarCreated&&self->taskbarCreated){self->InitTray();return 0;}
        if(msg==WM_SYSCOMMAND&&self->prefs.sizeLocked&&((wp&0xfff0)==SC_SIZE||(wp&0xfff0)==SC_MAXIMIZE))return 0;
        if(msg==WM_EXITSIZEMOVE)self->SaveWindowPlacement();
        if(msg==WM_GETMINMAXINFO){
            auto result=DefSubclassProc(hwnd,msg,wp,lp);auto mm=reinterpret_cast<MINMAXINFO*>(lp);auto dpi=GetDpiForWindow(hwnd);
            mm->ptMinTrackSize.x=MinimumWindowWidth(hwnd,self->Navigation().IsPaneOpen(),dpi);mm->ptMinTrackSize.y=MulDiv(560,dpi,96);return result;
        }
        if(msg==WM_NCDESTROY){self->RemoveTray();RemoveWindowSubclass(hwnd,TraySubclass,id);}
    }catch(...){}
    return DefSubclassProc(hwnd,msg,wp,lp);
}
void MainWindow::SaveWindowPlacement() noexcept{
    try{
        RECT r{};auto hwnd=Hwnd();if(IsIconic(hwnd)||IsZoomed(hwnd)||!GetWindowRect(hwnd,&r))return;
        JsonObject j;j.Insert(L"x",JsonValue::CreateNumberValue(r.left));j.Insert(L"y",JsonValue::CreateNumberValue(r.top));
        j.Insert(L"width",JsonValue::CreateNumberValue(r.right-r.left));j.Insert(L"height",JsonValue::CreateNumberValue(r.bottom-r.top));
        auto path=gas::Data(root)/L"unified-window.json";auto tmp=path;tmp+=L".tmp";gas::updates::RejectReparsePath(tmp);gas::updates::RejectReparsePath(path);
        auto bytes=winrt::to_string(j.Stringify());std::ofstream f(tmp,std::ios::binary|std::ios::trunc);f.write(bytes.data(),bytes.size());f.close();if(f)MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
    }catch(...){}
}
void MainWindow::RestoreStartupPlacement(HWND hwnd) noexcept{
    try{
        auto path=gas::Data(gas::Root())/L"unified-window.json";gas::updates::RejectReparsePath(path);std::ifstream f(path,std::ios::binary);if(!f)return;
        std::string bytes((std::istreambuf_iterator<char>(f)),{});auto j=JsonObject::Parse(winrt::to_hstring(bytes));
        auto dpi=GetDpiForWindow(hwnd);const auto paneOpen=gas::LoadPreferences(gas::Root()).paneOpen;int x=(int)j.GetNamedNumber(L"x"),y=(int)j.GetNamedNumber(L"y"),w=std::clamp((int)j.GetNamedNumber(L"width"),MinimumWindowWidth(hwnd,paneOpen,dpi),8192),h=std::clamp((int)j.GetNamedNumber(L"height"),MulDiv(560,dpi,96),8192);
        RECT r{x,y,x+w,y+h};auto monitor=MonitorFromRect(&r,MONITOR_DEFAULTTONULL);if(!monitor)return;
        MONITORINFO mi{};mi.cbSize=sizeof(mi);if(!GetMonitorInfoW(monitor,&mi))return;
        w=std::min(w,static_cast<int>(mi.rcWork.right-mi.rcWork.left));h=std::min(h,static_cast<int>(mi.rcWork.bottom-mi.rcWork.top));
        x=std::clamp(x,static_cast<int>(mi.rcWork.left),static_cast<int>(mi.rcWork.right-w));y=std::clamp(y,static_cast<int>(mi.rcWork.top),static_cast<int>(mi.rcWork.bottom-h));
        SetWindowPos(hwnd,nullptr,x,y,w,h,SWP_NOZORDER|SWP_NOACTIVATE);
    }catch(...){}
}
}

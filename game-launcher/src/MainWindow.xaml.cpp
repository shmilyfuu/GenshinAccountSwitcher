#include "pch.h"
#include "MainWindow.xaml.h"
#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif
#include "component.h"
#include <microsoft.ui.xaml.window.h>
#include <commdlg.h>
#include <shellapi.h>
#include <wincodec.h>
#include <robuffer.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <algorithm>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Input.h>
#include <cmath>
#include <objbase.h>
#pragma comment(lib,"Comdlg32.lib")
#pragma comment(lib,"Shell32.lib")
#pragma comment(lib,"Windowscodecs.lib")
#pragma comment(lib,"Ole32.lib")
using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
namespace fs=std::filesystem;
namespace {
std::wstring W(hstring const& s){return s.c_str();}
hstring H(std::wstring const& s){return hstring(s);}
Visibility ToVisibility(bool v){return v?Visibility::Visible:Visibility::Collapsed;}
std::wstring Error(){
    try{throw;}catch(hresult_error const& e){return W(e.message());}catch(std::exception const& e){return W(to_hstring(e.what()));}catch(...){return L"未知错误";}
}
IconElement ExeIcon(fs::path const& path){
    SHFILEINFOW info{};
    if(!SHGetFileInfoW(path.c_str(),0,&info,sizeof(info),SHGFI_ICON|SHGFI_SMALLICON)||!info.hIcon)return SymbolIcon(Symbol::Play);
    struct IconGuard{HICON h;~IconGuard(){DestroyIcon(h);}} guard{info.hIcon};
    try{
        com_ptr<IWICImagingFactory> factory;check_hresult(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(factory.put())));
        com_ptr<IWICBitmap> source;check_hresult(factory->CreateBitmapFromHICON(info.hIcon,source.put()));
        com_ptr<IWICFormatConverter> converter;check_hresult(factory->CreateFormatConverter(converter.put()));
        check_hresult(converter->Initialize(source.get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
        UINT width{},height{};check_hresult(converter->GetSize(&width,&height));if(!width||!height||width>256||height>256)return SymbolIcon(Symbol::Play);
        Media::Imaging::WriteableBitmap bitmap((int)width,(int)height);
        auto access=bitmap.PixelBuffer().as<::Windows::Storage::Streams::IBufferByteAccess>();BYTE* pixels{};
        check_hresult(access->Buffer(&pixels));check_hresult(converter->CopyPixels(nullptr,width*4,width*height*4,pixels));bitmap.Invalidate();
        ImageIcon icon;icon.Source(bitmap);return icon;
    }catch(...){return SymbolIcon(Symbol::Play);}
}
}
namespace winrt::GameLauncher::implementation {
MainWindow::MainWindow(){InitializeComponent();}
HWND MainWindow::Hwnd(){HWND h{};Microsoft::UI::Xaml::Window window=*this;window.as<::IWindowNative>()->get_WindowHandle(&h);return h;}
void MainWindow::OnLoaded(IInspectable const&,RoutedEventArgs const&){
    if(initialized)return;initialized=true;syncing=true;
    try{
        root=gas::Root();gas::updates::CleanupFinishedUpdates(root);prefs=gas::LoadPreferences(root);
        std::wstring warnings;for(auto& p:gas::LoadProfiles(root,warnings)){if(p.frameworkName.empty()&&!gas::TargetRunning(p.game))try{auto migrated=p;gas::SaveProfile(root,migrated);p=std::move(migrated);if(p.shade&&shade::missing(gas::Injector(root,p).parent_path()).empty())try{gas::Log(root,p,gas::PrepareIni(root,p));}catch(...){gas::Log(root,p,L"ReShade.ini 检查失败："+Error());}}catch(...){warnings+=p.name+L" 框架目录迁移失败；";}AddSession(std::move(p));}
        auto rank=[&](auto const& s){return std::find(prefs.order.begin(),prefs.order.end(),s->profile.id)-prefs.order.begin();};
        std::stable_sort(sessions.begin(),sessions.end(),[&](auto const& a,auto const& b){return rank(a)<rank(b);});
        RestoreWindow();
        gas::updates::CleanupLegacyFiles(root);
        Navigation().IsPaneOpen(prefs.paneOpen);RefreshSource();TestUpdates().IsOn(prefs.allowTestUpdates);AppVersion().Text(gas::kAppVersion);
        Navigation().ItemInvoked([this](auto const&,NavigationViewItemInvokedEventArgs const& e){
            if(syncing||closing||dialogOpen||installing||profileDragging)return;
            SaveArguments();
            if(e.IsSettingsInvoked()){ShowSettings();return;}
            auto item=e.InvokedItemContainer().try_as<NavigationViewItem>();
            if(!item)return;
            if(item==AddItem()){EditAsync(false);return;}
            auto tag=unbox_value_or<hstring>(item.Tag(),hstring{});if(tag.empty())return;
            for(auto& s:sessions)if(s->profile.id==W(tag)){Select(s.get());return;}
        });
        Navigation().PaneOpened([this](auto const&,auto const&){if(!syncing){prefs.paneOpen=true;StorePrefs();}});
        Navigation().PaneClosed([this](auto const&,auto const&){if(!syncing){prefs.paneOpen=false;StorePrefs();}});
        profileDragTimer=DispatcherQueue().CreateTimer();
        profileDragTimer.Interval(std::chrono::milliseconds(16));profileDragTimer.IsRepeating(true);
        profileDragTimer.Tick([this](auto const&,auto const&){TrackProfileDrag();});
        RebuildNav();gas::Session* initial=nullptr;
        for(auto& s:sessions)if(s->profile.id==prefs.selected)initial=s.get();
        if(!initial&&!sessions.empty())initial=sessions.front().get();Select(initial);
        syncing=false;
        auto queue=DispatcherQueue();timer=queue.CreateTimer();timer.Interval(std::chrono::milliseconds(250));timer.IsRepeating(true);
        timer.Tick([this](auto const&,auto const&){Tick();});timer.Start();
        updateTimer=queue.CreateTimer();updateTimer.Interval(std::chrono::hours(1));updateTimer.IsRepeating(true);
        updateTimer.Tick([this](auto const&,auto const&){CheckAsync(false);});updateTimer.Start();
        AppWindow().Closing([this](auto const&,auto const& e){if(installing&&!handoff){e.Cancel(true);return;}EndProfileDrag();SaveWindow();closing=true;if(control&&control->CanCancel())control->Cancel();if(timer)timer.Stop();if(updateTimer)updateTimer.Stop();for(auto& s:sessions)s->stop();});
        if(!warnings.empty())SetProgress(warnings,-1);
        CheckAsync(false);
    }catch(...){syncing=false;SetProgress(L"加载配置失败："+Error(),-1);}
}
std::wstring MainWindow::Browse(){
    wchar_t b[32768]{};OPENFILENAMEW o{};o.lStructSize=sizeof(o);o.hwndOwner=Hwnd();o.lpstrFile=b;o.nMaxFile=32768;
    o.lpstrFilter=L"可执行程序 (*.exe)\0*.exe\0\0";o.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_EXPLORER;
    return GetOpenFileNameW(&o)?std::wstring(b):std::wstring{};
}
void MainWindow::Open(fs::path const& p){if(p.empty())return;auto r=reinterpret_cast<INT_PTR>(ShellExecuteW(Hwnd(),L"open",p.c_str(),nullptr,nullptr,SW_SHOWNORMAL));if(r<=32)StatusText().Text(L"无法打开指定路径");}
void MainWindow::StorePrefs(){try{prefs.order.clear();for(auto const& s:sessions)prefs.order.push_back(s->profile.id);gas::SavePreferences(root,prefs);}catch(...){SetProgress(L"保存软件设置失败："+Error(),-1);}}
void MainWindow::AddSession(gas::Profile p){
    auto s=std::make_unique<gas::Session>(root,std::move(p));
    s->conflict=[this](gas::Session const& v){return Conflict(v);};
    sessions.push_back(std::move(s));
}
bool MainWindow::Conflict(gas::Session const& s)const{
    for(auto const& other:sessions){
        if(other.get()==&s||!other->busy())continue;
        auto a=fs::path(s.profile.game).filename().wstring(),b=fs::path(other->profile.game).filename().wstring();
        if(!a.empty()&&gas::SameName(a,b))return true;
        if(s.profile.shade&&other->profile.shade&&gas::SameName(gas::Injector(root,s.profile).parent_path().lexically_normal().wstring(),gas::Injector(root,other->profile).parent_path().lexically_normal().wstring()))return true;
    }
    return false;
}
void MainWindow::RestoreWindow(){
    if(prefs.windowWidth<320||prefs.windowHeight<240)return;
    HWND hwnd=Hwnd();if(!hwnd)return;
    RECT rect{prefs.windowX,prefs.windowY,prefs.windowX+prefs.windowWidth,prefs.windowY+prefs.windowHeight};
    auto monitor=MonitorFromRect(&rect,MONITOR_DEFAULTTONEAREST);MONITORINFO mi{sizeof(mi)};
    if(!GetMonitorInfoW(monitor,&mi))return;
    auto work=mi.rcWork;int width=(std::min)(prefs.windowWidth,static_cast<int>(work.right-work.left));
    int height=(std::min)(prefs.windowHeight,static_cast<int>(work.bottom-work.top));
    int x=std::clamp(prefs.windowX,static_cast<int>(work.left),static_cast<int>(work.right)-width);
    int y=std::clamp(prefs.windowY,static_cast<int>(work.top),static_cast<int>(work.bottom)-height);
    SetWindowPos(hwnd,nullptr,x,y,width,height,SWP_NOZORDER|SWP_NOACTIVATE);
    if(prefs.maximized)ShowWindow(hwnd,SW_MAXIMIZE);
}
void MainWindow::SaveWindow(){
    HWND hwnd=Hwnd();WINDOWPLACEMENT p{};p.length=sizeof(p);
    if(hwnd&&GetWindowPlacement(hwnd,&p)){
        auto rect=p.rcNormalPosition;
        MONITORINFO mi{sizeof(mi)};if(GetMonitorInfoW(MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST),&mi)){
            OffsetRect(&rect,mi.rcWork.left-mi.rcMonitor.left,mi.rcWork.top-mi.rcMonitor.top);
        }
        prefs.windowX=rect.left;prefs.windowY=rect.top;prefs.windowWidth=rect.right-rect.left;prefs.windowHeight=rect.bottom-rect.top;
        prefs.maximized=p.showCmd==SW_SHOWMAXIMIZED||(p.showCmd==SW_SHOWMINIMIZED&&(p.flags&WPF_RESTORETOMAXIMIZED));
        StorePrefs();
    }
}
void MainWindow::MoveProfile(std::wstring const& from,std::wstring const& to,bool after){
    if(from==to||closing||installing||dialogOpen)return;
    auto a=std::find_if(sessions.begin(),sessions.end(),[&](auto const& s){return s->profile.id==from;});
    auto b=std::find_if(sessions.begin(),sessions.end(),[&](auto const& s){return s->profile.id==to;});
    if(a==sessions.end()||b==sessions.end())return;
    auto moving=std::move(*a);sessions.erase(a);
    b=std::find_if(sessions.begin(),sessions.end(),[&](auto const& s){return s->profile.id==to;});
    if(after)++b;
    sessions.insert(b,std::move(moving));
    auto wasSyncing=syncing;syncing=true;RebuildNav();syncing=wasSyncing;StorePrefs();
}
void MainWindow::BeginProfileDrag(std::wstring const& id,Input::PointerRoutedEventArgs const& e){
    if(closing||installing||dialogOpen||!profileDragTimer||sessions.size()<2)return;
    if(e.Pointer().PointerDeviceType()!=Microsoft::UI::Input::PointerDeviceType::Mouse)return;
    auto point=e.GetCurrentPoint(Root());
    if(!point.Properties().IsLeftButtonPressed())return;
    EndProfileDrag();
    if(!GetCursorPos(&dragStartScreen))return;
    draggedId=id;dragStartRoot=point.Position();profileDragTimer.Start();
}
void MainWindow::EndProfileDrag(){
    if(profileDragTimer)profileDragTimer.Stop();
    if(!draggedId.empty()){
        for(auto const& v:Navigation().MenuItems())if(auto item=v.try_as<NavigationViewItem>();item&&unbox_value_or<hstring>(item.Tag(),hstring{})==H(draggedId))item.Opacity(1);
    }
    DropIndicator().Visibility(Visibility::Collapsed);
    profileDragging=false;draggedId.clear();
}
void MainWindow::TrackProfileDrag(){
    if(draggedId.empty()||closing||installing||dialogOpen||GetForegroundWindow()!=Hwnd()||(GetAsyncKeyState(VK_ESCAPE)&0x8000)){
        EndProfileDrag();return;
    }
    POINT cursor{};if(!GetCursorPos(&cursor)){EndProfileDrag();return;}
    const bool pressed=(GetAsyncKeyState(VK_LBUTTON)&0x8000)!=0;
    const double scale=Root().XamlRoot().RasterizationScale();
    if(scale<=0){EndProfileDrag();return;}
    const double dx=(cursor.x-dragStartScreen.x)/scale,dy=(cursor.y-dragStartScreen.y)/scale;
    if(!profileDragging&&std::max(std::abs(dx),std::abs(dy))>=6){
        profileDragging=true;
        for(auto const& v:Navigation().MenuItems())if(auto item=v.try_as<NavigationViewItem>();item&&unbox_value_or<hstring>(item.Tag(),hstring{})==H(draggedId))item.Opacity(0.55);
    }
    std::wstring targetId;bool after=false;
    DropIndicator().Visibility(Visibility::Collapsed);
    if(profileDragging){
        const double px=dragStartRoot.X+dx,py=dragStartRoot.Y+dy;
        for(auto const& v:Navigation().MenuItems()){
            auto item=v.try_as<NavigationViewItem>();if(!item||item.ActualHeight()<=0||item.ActualWidth()<=0)continue;
            auto id=W(unbox_value_or<hstring>(item.Tag(),hstring{}));if(id.empty()||id==draggedId)continue;
            auto pos=item.TransformToVisual(Root()).TransformPoint(Windows::Foundation::Point{0,0});
            const double pane=Navigation().IsPaneOpen()?Navigation().OpenPaneLength():Navigation().CompactPaneLength();
            const double width=(std::min)(item.ActualWidth(),pane);
            if(px<pos.X||px>=pos.X+width||py<pos.Y||py>=pos.Y+item.ActualHeight())continue;
            targetId=id;after=py>=pos.Y+item.ActualHeight()/2;
            DropIndicator().Width((std::max)(1.0,width-8));
            Canvas::SetLeft(DropIndicator(),pos.X+4);Canvas::SetTop(DropIndicator(),pos.Y+(after?item.ActualHeight()-2:0));
            DropIndicator().Visibility(Visibility::Visible);break;
        }
    }
    if(!pressed){
        const auto from=draggedId;
        EndProfileDrag();
        if(!targetId.empty())MoveProfile(from,targetId,after);
    }
}
void MainWindow::RebuildNav(){
    EndProfileDrag();
    auto items=Navigation().MenuItems();items.Clear();
    for(auto const& s:sessions){
        NavigationViewItem item;item.Content(box_value(H(s->profile.name)));item.Tag(box_value(H(s->profile.id)));item.Icon(ExeIcon(s->profile.game));
        auto id=s->profile.id;
        item.AddHandler(UIElement::PointerPressedEvent(),winrt::box_value(Input::PointerEventHandler([this,id](auto const&,Input::PointerRoutedEventArgs const& e){BeginProfileDrag(id,e);})),true);
        items.Append(item);
        ToolTipService::SetToolTip(item,box_value(H(s->profile.name)));
        if(s.get()==current)Navigation().SelectedItem(item);
    }
}
void MainWindow::Select(gas::Session* s){
    current=s;syncing=true;
    EmptyPage().Visibility(ToVisibility(!s));ProfilePage().Visibility(ToVisibility(s!=nullptr));SettingsPage().Visibility(Visibility::Collapsed);
    if(s){
        prefs.selected=s->profile.id;
        for(auto const& v:Navigation().MenuItems())if(auto item=v.try_as<NavigationViewItem>();item&&unbox_value_or<hstring>(item.Tag(),hstring{})==H(s->profile.id)){Navigation().SelectedItem(item);break;}
        RefreshFields();
    }else{prefs.selected.clear();Navigation().SelectedItem(nullptr);}
    syncing=false;StorePrefs();RefreshState();
}
void MainWindow::ShowSettings(){current=nullptr;EmptyPage().Visibility(Visibility::Collapsed);ProfilePage().Visibility(Visibility::Collapsed);SettingsPage().Visibility(Visibility::Visible);}
void MainWindow::RefreshFields(){
    if(!current)return;bool before=syncing;syncing=true;auto const& p=current->profile;
    ProfileTitle().Text(H(p.name));GamePath().Text(H(p.game));LaunchPath().Text(H(p.launch));Arguments().Text(H(p.args));
    InjectorPath().Text(H(gas::Injector(root,p).wstring()));ShadeEnabled().IsOn(p.shade);AutoWait().IsOn(p.autoWait);
    auto dir=gas::Injector(root,p).parent_path();auto ver=shade::version(dir);
    ShadeVersion().Text(H(shade::missing(dir).empty()?(p.injector.empty()?L"本地框架 · ReShade ":L"外部框架 · ReShade ")+ver:L"框架未安装或文件缺失"));
    auto rel=shade::release(dir);auto missing=shade::missing(dir);
    LocalVersion().Text(H(missing.empty()?(rel.empty()?L"当前框架 · ReShade "+ver:L"当前 OpenHoYoShade "+rel):L"当前框架缺少："+missing));
    syncing=before;
}
void MainWindow::RefreshState(){
    CheckButton().IsEnabled(!checking&&!installing&&!dialogOpen);DownloadSource().IsEnabled(!checking&&!installing&&!dialogOpen);TestUpdates().IsEnabled(!checking&&!installing&&!dialogOpen);
    Navigation().IsEnabled(!installing);
    if(!current)return;auto& s=*current;
    bool editable=!s.busy()&&!installing&&!dialogOpen;
    for(auto const& c:{GameBrowse(),LaunchBrowse(),LaunchClear(),InjectorBrowse(),UseLocal(),InstallShade(),ProfileMenu()})c.IsEnabled(editable);
    InstallShade().IsEnabled(editable&&!checking);
    Arguments().IsEnabled(editable);ShadeEnabled().IsEnabled(editable);AutoWait().IsEnabled(s.profile.shade&&!installing&&!dialogOpen);
    StartButton().IsEnabled(!installing&&!dialogOpen&&s.stage!=gas::Stage::Running);
    StartButton().Content(box_value(s.stage==gas::Stage::Running?L"游戏运行中":s.stage==gas::Stage::Ready||s.stage==gas::Stage::Game?L"取消等待":L"启动游戏"));
    if(StatusText().Text()!=H(s.status)){StatusText().Text(H(s.status));ToolTipService::SetToolTip(StatusText(),box_value(H(s.status)));}
}
bool MainWindow::Save(gas::Profile p){
    if(!current)return false;
    try{bool changed=p.game!=current->profile.game||p.injector!=current->profile.injector||(p.shade&&!current->profile.shade);gas::SaveProfile(root,p);current->profile=std::move(p);current->changeAuto();if(changed&&!current->busy()&&shade::missing(gas::Injector(root,current->profile).parent_path()).empty())try{current->status=gas::PrepareIni(root,current->profile);}catch(...){current->status=L"ReShade.ini 检查失败："+Error();gas::Log(root,current->profile,current->status);}RefreshFields();RefreshState();return true;}
    catch(...){current->status=L"保存配置失败："+Error();RefreshFields();RefreshState();return false;}
}
void MainWindow::SaveArguments(){if(!syncing&&current&&!current->busy()&&!installing&&W(Arguments().Text())!=current->profile.args){auto p=current->profile;p.args=W(Arguments().Text());Save(std::move(p));}}
void MainWindow::OnArgumentsLostFocus(IInspectable const&,RoutedEventArgs const&){SaveArguments();}
void MainWindow::OnGameBrowse(IInspectable const&,RoutedEventArgs const&){if(!current||current->busy())return;auto path=Browse();if(path.empty())return;auto p=current->profile;if(!gas::SameName(fs::path(p.game).stem().wstring(),fs::path(path).stem().wstring()))p.frameworkName.clear();p.game=path;if(Save(std::move(p)))RebuildNav();}
void MainWindow::OnLaunchBrowse(IInspectable const&,RoutedEventArgs const&){if(!current||current->busy())return;auto path=Browse();if(path.empty())return;auto p=current->profile;p.launch=path;Save(std::move(p));}
void MainWindow::OnLaunchClear(IInspectable const&,RoutedEventArgs const&){if(current&&!current->busy()){auto p=current->profile;p.launch.clear();Save(std::move(p));}}
void MainWindow::OnInjectorBrowse(IInspectable const&,RoutedEventArgs const&){if(!current||current->busy())return;auto path=Browse();if(path.empty())return;if(!gas::SameName(fs::path(path).filename().wstring(),L"inject.exe")){current->status=L"请选择 OpenHoYoShade 的 inject.exe";RefreshState();return;}auto p=current->profile;p.injector=path;Save(std::move(p));}
void MainWindow::OnUseLocal(IInspectable const&,RoutedEventArgs const&){if(current&&!current->busy()){auto p=current->profile;p.injector.clear();Save(std::move(p));}}
void MainWindow::OnShadeToggled(IInspectable const&,RoutedEventArgs const&){if(!syncing&&current&&!current->busy()){auto p=current->profile;p.shade=ShadeEnabled().IsOn();Save(std::move(p));}}
void MainWindow::OnWaitToggled(IInspectable const&,RoutedEventArgs const&){if(!syncing&&current){auto p=current->profile;p.autoWait=AutoWait().IsOn();Save(std::move(p));}}
void MainWindow::OnStartClick(IInspectable const&,RoutedEventArgs const&){if(!current||installing)return;SaveArguments();current->begin();RefreshState();}
void MainWindow::OnLogsClick(IInspectable const&,RoutedEventArgs const&){if(current){auto p=gas::Data(root)/L"logs"/(current->profile.id+L".log");gas::Log(root,current->profile,L"查看日志");Open(p);}}
void MainWindow::OnDataClick(IInspectable const&,RoutedEventArgs const&){Open(gas::Data(root));}
void MainWindow::OnResourceClick(IInspectable const& sender,RoutedEventArgs const&){if(current){auto tag=unbox_value_or<hstring>(sender.as<MenuFlyoutItem>().Tag(),hstring{});Open(gas::Injector(root,current->profile).parent_path()/W(tag));}}
void MainWindow::OnAddClick(IInspectable const&,RoutedEventArgs const&){EditAsync(false);}
void MainWindow::OnRenameClick(IInspectable const&,RoutedEventArgs const&){EditAsync(true);}
void MainWindow::OnDeleteClick(IInspectable const&,RoutedEventArgs const&){DeleteAsync();}
winrt::Windows::Foundation::IAsyncOperation<bool> MainWindow::Dialog(std::wstring const& title,std::wstring const& body,std::wstring const& action){
    if(dialogOpen||closing)co_return false;
    dialogOpen=true;RefreshState();ContentDialog d;d.XamlRoot(Root().XamlRoot());d.Title(box_value(H(title)));
    TextBlock t;t.Text(H(body));t.TextWrapping(TextWrapping::Wrap);d.Content(t);
    d.CloseButtonText(action.empty()?L"关闭":L"取消");if(!action.empty()){d.PrimaryButtonText(H(action));d.DefaultButton(ContentDialogButton::Primary);}
    ContentDialogResult result=ContentDialogResult::None;try{result=co_await d.ShowAsync();}catch(...){}
    dialogOpen=false;RefreshState();co_return result==ContentDialogResult::Primary;
}
fire_and_forget MainWindow::EditAsync(bool rename){
    auto self=get_strong();if(dialogOpen||installing||closing||(rename&&(!current||current->busy())))co_return;
    auto target=current;SaveArguments();dialogOpen=true;RefreshState();
    TextBox name;name.Header(box_value(L"配置名称"));name.PlaceholderText(L"输入名称");if(rename)name.Text(H(target->profile.name));
    TextBox path;path.Header(box_value(L"游戏程序"));path.IsReadOnly(true);path.PlaceholderText(L"选择游戏本体");
    Button browse;browse.Content(box_value(L"浏览…"));browse.Click([this,path](auto const&,auto const&){auto p=Browse();if(!p.empty())path.Text(H(p));});
    StackPanel panel;panel.Spacing(12);panel.Children().Append(name);if(!rename){panel.Children().Append(path);panel.Children().Append(browse);}
    ContentDialog d;d.XamlRoot(Root().XamlRoot());d.Title(box_value(rename?L"重命名配置":L"添加配置"));d.Content(panel);d.PrimaryButtonText(rename?L"保存":L"添加");d.CloseButtonText(L"取消");d.DefaultButton(ContentDialogButton::Primary);
    auto valid=[name,path,d,rename]{d.IsPrimaryButtonEnabled(gas::ValidName(W(name.Text()))&&(rename||gas::ValidExe(W(path.Text()))));};
    auto nameToken=name.TextChanged([valid](auto const&,auto const&){valid();});auto pathToken=path.TextChanged([valid](auto const&,auto const&){valid();});valid();
    ContentDialogResult result=ContentDialogResult::None;try{result=co_await d.ShowAsync();}catch(...){}
    name.TextChanged(nameToken);path.TextChanged(pathToken);dialogOpen=false;std::wstring error;
    if(result==ContentDialogResult::Primary&&!closing){
        try{
            if(rename&&target){auto p=target->profile;p.name=W(name.Text());gas::SaveProfile(root,p);target->profile=std::move(p);RebuildNav();Select(target);}
            else{gas::Profile p;p.id=gas::NewId();p.name=W(name.Text());p.game=W(path.Text());gas::SaveProfile(root,p);AddSession(std::move(p));RebuildNav();Select(sessions.back().get());}
        }catch(...){error=Error();}
    }
    RefreshState();if(!error.empty())co_await Dialog(L"保存失败",error);
}
fire_and_forget MainWindow::DeleteAsync(){
    auto self=get_strong();if(!current||current->busy()||installing||dialogOpen)co_return;
    auto target=current;auto id=target->profile.id;if(!(co_await Dialog(L"删除配置",L"删除 "+target->profile.name+L" 的配置文件？",L"删除")))co_return;
    if(closing||target->busy())co_return;std::wstring error;
    try{
        if(!fs::remove(target->profile.file))throw std::runtime_error("delete-config");
        current=nullptr;sessions.erase(std::remove_if(sessions.begin(),sessions.end(),[&](auto const& s){return s->profile.id==id;}),sessions.end());RebuildNav();Select(sessions.empty()?nullptr:sessions.front().get());
    }catch(...){error=Error();}
    if(!error.empty())co_await Dialog(L"删除失败",error);
}
void MainWindow::Tick(){
    if(closing||installing)return;
    for(auto& s:sessions){
        if(dialogOpen&&s->stage==gas::Stage::Idle)continue;
        try{s->tick();}catch(...){s->stop();s->status=L"运行状态异常："+Error();}
    }
    RefreshState();
}
bool MainWindow::RunningOrLaunching()const{
    for(auto const& s:sessions)if(s->stage==gas::Stage::Running||s->stage==gas::Stage::Game||gas::TargetRunning(s->profile.game))return true;
    return false;
}
void MainWindow::SetProgress(std::wstring const& s,double v){
    ProgressText().Text(H(s));
    ToolTipService::SetToolTip(ProgressText(),box_value(H(s)));
    const bool active=bool(control),determinate=active&&v>=0,spinning=active&&!determinate;
    StatusSpinner().Visibility(ToVisibility(spinning));StatusSpinner().IsActive(spinning);
    Progress().Visibility(ToVisibility(determinate));ProgressPercent().Visibility(ToVisibility(determinate));
    if(determinate){
        const auto percent=std::clamp(v,0.0,1.0)*100;
        Progress().Value(percent);ProgressPercent().Text(H(std::to_wstring(static_cast<int>(std::lround(percent)))+L"%"));
    }
    const bool cancellable=active&&control->CanCancel();
    CancelButton().Visibility(ToVisibility(cancellable));CancelButton().IsEnabled(cancellable);
}
void MainWindow::FinishProgress(){control.reset();SetProgress(L"就绪",0);Progress().Value(0);ProgressPercent().Text(L"");ToolTipService::SetToolTip(ProgressText(),nullptr);RefreshState();}
gas::updates::Progress MainWindow::Reporter(std::shared_ptr<gas::updates::DownloadControl> const& c){
    auto queue=DispatcherQueue();auto weak=get_weak();return [queue,weak,c](std::wstring const& s,double v){queue.TryEnqueue([weak,c,s,v]{if(auto self=weak.get();self&&!self->closing&&self->control==c)self->SetProgress(s,v);});};
}
void MainWindow::OnCancelClick(IInspectable const&,RoutedEventArgs const&){if(control&&control->Cancel())SetProgress(L"正在取消…",-1);}
void MainWindow::OnCheckClick(IInspectable const&,RoutedEventArgs const&){CheckAsync(true);}
void MainWindow::RefreshSource(){const bool cnb=prefs.updateSource==gas::UpdateSource::CNB;DownloadSource().Content(box_value(cnb?L"CNB":L"GitHub"));GitHubSource().IsChecked(!cnb);CNBSource().IsChecked(cnb);}
void MainWindow::OnSourceChanged(IInspectable const& sender,RoutedEventArgs const&){if(initialized&&!syncing&&!checking&&!installing&&!closing){auto tag=unbox_value_or<hstring>(sender.as<RadioMenuFlyoutItem>().Tag(),hstring{});prefs.updateSource=tag==L"CNB"?gas::UpdateSource::CNB:gas::UpdateSource::GitHub;offered.clear();StorePrefs();}RefreshSource();}
void MainWindow::OnTestUpdatesToggled(IInspectable const&,RoutedEventArgs const&){if(initialized&&!syncing&&!checking&&!installing&&!closing){prefs.allowTestUpdates=TestUpdates().IsOn();offered.clear();StorePrefs();}}
fire_and_forget MainWindow::CheckAsync(bool manual){
    auto self=get_strong();if(!initialized||checking||installing||closing||dialogOpen)co_return;
    checking=true;auto c=std::make_shared<gas::updates::DownloadControl>();control=c;SetProgress(L"正在检查更新…",-1);RefreshState();
    auto report=Reporter(c);auto source=prefs.updateSource;const bool allowTest=prefs.allowTestUpdates;std::optional<gas::updates::Package> app,shadePkg;std::wstring appError,shadeError;
    apartment_context ui;co_await resume_background();
    try{app=gas::updates::FindPackage(gas::updates::Kind::Manager,{},allowTest,report,source,c.get());}catch(...){appError=Error();}
    if(!c->Cancelled())try{shadePkg=gas::updates::FindPackage(gas::updates::Kind::Shade,{},false,report,source,c.get());}catch(...){shadeError=Error();}
    co_await ui;checking=false;FinishProgress();if(closing||c->Cancelled())co_return;
    if(shadePkg)latestShade=shadePkg;
    bool newer=app&&gas::updates::CompareVersions(app->tag,gas::kAppVersion)>0;
    std::wstring message=app?(newer?L"可用版本："+app->tag:L"管理器已是最新版本"):(appError.empty()?(allowTest?L"当前来源暂无可用版本":L"当前来源暂无正式版"):L"管理器版本检查失败："+appError);
    message+=shadePkg?L"\nOpenHoYoShade 可用版本："+shadePkg->tag:L"\nOpenHoYoShade 版本检查失败："+shadeError;
    if(newer&&!RunningOrLaunching()&&!dialogOpen&&(manual||offered!=app->tag)){
        offered=app->tag;if(co_await Dialog(L"发现新版本",L"当前版本："+std::wstring(gas::kAppVersion)+L"\n"+message+L"\n更新完成后将重新启动管理器。",L"更新"))UpdateAsync(*app);
    }else if(manual){if(newer)message+=L"\n请退出游戏后更新。";co_await Dialog(L"检查更新",message);}
}
fire_and_forget MainWindow::UpdateAsync(gas::updates::Package package){
    auto self=get_strong();if(installing||checking||closing||RunningOrLaunching())co_return;
    installing=true;for(auto& s:sessions)s->stop();auto c=std::make_shared<gas::updates::DownloadControl>();control=c;
    auto report=Reporter(c);auto r=root;SetProgress(L"正在准备更新…",-1);RefreshState();
    bool prepared=false;std::wstring error;apartment_context ui;co_await resume_background();
    try{prepared=gas::updates::PrepareManagerUpdate(package,r,0,report,c.get());}catch(...){error=Error();}
    co_await ui;installing=false;
    if(prepared){handoff=true;SetProgress(L"正在交接安装程序…",1);PostMessageW(Hwnd(),WM_CLOSE,0,0);co_return;}
    for(auto& s:sessions)s->changeAuto();FinishProgress();if(!c->Cancelled()&&!closing)co_await Dialog(L"更新失败",error);
}
void MainWindow::OnInstallShade(IInspectable const&,RoutedEventArgs const&){InstallAsync();}
fire_and_forget MainWindow::InstallAsync(){
    auto self=get_strong();if(!current||current->busy()||installing||checking||dialogOpen||closing)co_return;
    auto target=current;if(gas::TargetRunning(target->profile.game))co_return;
    for(auto const& other:sessions){
        if(other.get()==target)continue;
        if(gas::SameName(gas::Injector(root,other->profile).parent_path().lexically_normal().wstring(),gas::Injector(root,target->profile).parent_path().lexically_normal().wstring())&&(other->busy()||gas::TargetRunning(other->profile.game))){
            co_await Dialog(L"框架正在使用",L"请结束使用该框架的游戏或等待任务后重试。");co_return;
        }
    }
    SaveArguments();
    if(!target->profile.injector.empty()&&!(co_await Dialog(L"维护当前框架",L"安装目标："+gas::Injector(root,target->profile).parent_path().wstring(),L"继续")))co_return;
    if(closing||target->busy()||gas::TargetRunning(target->profile.game))co_return;
    installing=true;target->stop();
    auto c=std::make_shared<gas::updates::DownloadControl>();control=c;auto report=Reporter(c);auto r=root;auto dir=gas::Injector(root,target->profile).parent_path();auto source=prefs.updateSource;
    SetProgress(L"正在获取 OpenHoYoShade…",-1);RefreshState();
    shade::Result result{false,L"下载失败"};apartment_context ui;co_await resume_background();
    try{auto p=gas::updates::FindPackage(gas::updates::Kind::Shade,{},false,report,source,c.get());if(p)result=shade::install(r,dir,*p,report,c.get());}catch(...){result.detail=Error();}
    co_await ui;installing=false;FinishProgress();
    if(result.ok){try{target->status=gas::PrepareIni(root,target->profile);result.detail+=L"\n"+target->status;}catch(...){target->status=L"ReShade.ini 检查失败："+Error();result.detail+=L"\n"+target->status;gas::Log(root,target->profile,target->status);}}
    target->changeAuto();RefreshFields();RefreshState();if(!c->Cancelled()&&!closing)co_await Dialog(result.ok?L"安装完成":L"安装失败",result.detail);
}
}

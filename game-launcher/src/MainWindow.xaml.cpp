#include "pch.h"
#include "MainWindow.xaml.h"
#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif
#include "component.h"
#include "StartupDiagnostics.h"
#include <dwmapi.h>
#include <microsoft.ui.xaml.window.h>
#include <commdlg.h>
#include <shellapi.h>
#include <wincodec.h>
#include <robuffer.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Input.h>
#include <algorithm>
#include <cmath>
#include <array>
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
struct IconResource { HICON icon{}; };
UINT ReadIconWord(BYTE const* p) noexcept {return static_cast<UINT>(p[0])|(static_cast<UINT>(p[1])<<8);}
BOOL CALLBACK ReadPrimaryIcon(HMODULE module,LPCWSTR,LPWSTR name,LONG_PTR context) noexcept{
    auto& result=*reinterpret_cast<IconResource*>(context);
    auto group=FindResourceW(module,name,RT_GROUP_ICON);
    if(!group)return TRUE;
    const auto bytes=SizeofResource(module,group);
    auto data=static_cast<BYTE const*>(LockResource(LoadResource(module,group)));
    if(!data||bytes<6||ReadIconWord(data)!=0||ReadIconWord(data+2)!=1)return TRUE;
    const auto count=ReadIconWord(data+4);
    if(!count||count>(bytes-6)/14)return TRUE;
    UINT bestScore{},bestId{},bestWidth{},bestHeight{};
    for(UINT i=0;i<count;++i){
        const auto entry=data+6+i*14;
        const UINT width=entry[0]?entry[0]:256,height=entry[1]?entry[1]:256;
        const UINT score=width*height*64+(std::min)(ReadIconWord(entry+6),63u);
        if(score>bestScore){bestScore=score;bestWidth=width;bestHeight=height;bestId=ReadIconWord(entry+12);}
    }
    auto resource=FindResourceW(module,MAKEINTRESOURCEW(bestId),RT_ICON);
    if(!resource)return TRUE;
    const auto length=SizeofResource(module,resource);
    auto image=static_cast<BYTE*>(LockResource(LoadResource(module,resource)));
    if(!image||!length)return TRUE;
    result.icon=CreateIconFromResourceEx(image,length,TRUE,0x00030000,bestWidth,bestHeight,LR_DEFAULTCOLOR);
    return result.icon?FALSE:TRUE;
}
HICON ReadExeIcon(fs::path const& path) noexcept{
    auto module=LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_AS_DATAFILE|LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if(module){
        IconResource result;
        EnumResourceNamesW(module,RT_GROUP_ICON,ReadPrimaryIcon,reinterpret_cast<LONG_PTR>(&result));
        FreeLibrary(module);
        if(result.icon)return result.icon;
    }
    return nullptr;
}
IconElement ExeIcon(fs::path const& path){
    auto handle=ReadExeIcon(path);
    bool embedded=handle!=nullptr;
    if(!handle){
        SHFILEINFOW info{};
        if(SHGetFileInfoW(path.c_str(),0,&info,sizeof(info),SHGFI_ICON|SHGFI_LARGEICON))handle=info.hIcon;
    }
    if(!handle){gas::diagnostics::TraceStartup("GameIcon.unavailable");return SymbolIcon(Symbol::Play);}
    struct IconGuard{HICON h;~IconGuard(){DestroyIcon(h);}} guard{handle};
    try{
        com_ptr<IWICImagingFactory> factory;check_hresult(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(factory.put())));
        com_ptr<IWICBitmap> source;check_hresult(factory->CreateBitmapFromHICON(handle,source.put()));
        com_ptr<IWICFormatConverter> converter;check_hresult(factory->CreateFormatConverter(converter.put()));
        check_hresult(converter->Initialize(source.get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
        UINT width{},height{};check_hresult(converter->GetSize(&width,&height));
        if(!width||!height||width>256||height>256)return SymbolIcon(Symbol::Play);
        Media::Imaging::WriteableBitmap bitmap(static_cast<int>(width),static_cast<int>(height));
        auto access=bitmap.PixelBuffer().as<::Windows::Storage::Streams::IBufferByteAccess>();BYTE* pixels{};
        check_hresult(access->Buffer(&pixels));check_hresult(converter->CopyPixels(nullptr,width*4,width*height*4,pixels));
        const double radius=(std::min)(width,height)/6.0;
        for(UINT y=0;y<height;++y)for(UINT x=0;x<width;++x){
            const double dx=(std::max)(0.0,std::abs(x+0.5-width/2.0)-(width/2.0-radius));
            const double dy=(std::max)(0.0,std::abs(y+0.5-height/2.0)-(height/2.0-radius));
            const double coverage=std::clamp(radius+0.5-std::hypot(dx,dy),0.0,1.0);
            auto pixel=pixels+(y*width+x)*4;
            for(unsigned channel=0;channel<4;++channel)pixel[channel]=static_cast<BYTE>(std::lround(pixel[channel]*coverage));
        }
        bitmap.Invalidate();
        const auto stage=std::string(embedded?"GameIcon.resource.":"GameIcon.shell.")+std::to_string(width)+"x"+std::to_string(height);
        gas::diagnostics::TraceStartup(stage.c_str());
        ImageIcon icon;icon.Width(gas::kGameIconSize);icon.Height(gas::kGameIconSize);
        icon.HorizontalAlignment(HorizontalAlignment::Center);icon.VerticalAlignment(VerticalAlignment::Center);
        icon.Source(bitmap);return icon;
    }catch(...){gas::diagnostics::TraceCurrentException("GameIcon.exception");return SymbolIcon(Symbol::Play);}
}
}
namespace winrt::GameLauncher::implementation {
MainWindow::MainWindow(){
    InitializeComponent();
    ExtendsContentIntoTitleBar(true);
    SetTitleBar(AppTitleBar());
    AppWindow().TitleBar().PreferredHeightOption(Microsoft::UI::Windowing::TitleBarHeightOption::Standard);
    // The native caption area is measured in physical pixels. Keep its width
    // reserved in XAML and update the interactive rectangle after layout.
    AppTitleBar().LayoutUpdated([this,last=Windows::Graphics::RectInt32{},valid=false](auto const&,auto const&) mutable {
        auto root=Root().XamlRoot();
        if(!root)return;
        const auto scale=root.RasterizationScale();
        if(scale<=0)return;
        auto titleBar=AppWindow().TitleBar();
        const double inset=titleBar.RightInset()/scale;
        if(inset>0&&std::abs(CaptionButtonInset().Width().Value-inset)>0.01){
            CaptionButtonInset().Width(GridLength{inset,GridUnitType::Pixel});
            return;
        }
        const double buttonWidth=SizeLockButton().ActualWidth();
        const double buttonHeight=SizeLockButton().ActualHeight();
        if(buttonWidth<=0||buttonHeight<=0)return;
        auto bounds=SizeLockButton().TransformToVisual(Root()).TransformBounds(
            Windows::Foundation::Rect{0,0,static_cast<float>(buttonWidth),static_cast<float>(buttonHeight)});
        Windows::Graphics::RectInt32 rect{
            static_cast<int32_t>(std::lround(bounds.X*scale)),
            static_cast<int32_t>(std::lround(bounds.Y*scale)),
            static_cast<int32_t>(std::lround(bounds.Width*scale)),
            static_cast<int32_t>(std::lround(bounds.Height*scale))};
        if(valid&&rect.X==last.X&&rect.Y==last.Y&&rect.Width==last.Width&&rect.Height==last.Height)return;
        std::array<Windows::Graphics::RectInt32,1> regions{rect};
        Microsoft::UI::Input::InputNonClientPointerSource::GetForWindowId(AppWindow().Id())
            .SetRegionRects(Microsoft::UI::Input::NonClientRegionKind::Passthrough,regions);
        last=rect;valid=true;
    });
    Navigation().OpenPaneLength(gas::kExpandedPaneWidth);
    Navigation().CompactPaneLength(gas::kCompactPaneWidth);
    auto resources=Navigation().Resources();
    resources.Insert(box_value(L"NavigationViewItemOnLeftMinHeight"),box_value(gas::kNavigationItemHeight));
    AddItem().MinHeight(gas::kNavigationItemHeight);
    auto bindContentWidth=[](ScrollViewer const& scroll,StackPanel const& content){
        auto resize=[content](auto const& sender,auto const&){
            auto viewer=sender.template as<ScrollViewer>();
            const double width=(std::max)(0.0,viewer.ActualWidth()-44.0);
            if(width>0&&content.Width()!=width)content.Width(width);
        };
        scroll.SizeChanged(resize);
        scroll.Loaded(resize);
    };
    bindContentWidth(ProfileScroll(),ProfileScrollContent());
    bindContentWidth(SettingsScroll(),SettingsScrollContent());
    AccountsList().SizeChanged([this](auto const&,auto const&){UpdateAccountGridLayout();});
    AccountsList().Loaded([this](auto const&,auto const&){UpdateAccountGridLayout();});
}
HWND MainWindow::Hwnd(){HWND h{};Microsoft::UI::Xaml::Window window=*this;window.as<::IWindowNative>()->get_WindowHandle(&h);return h;}
void MainWindow::OnLoaded(IInspectable const&,RoutedEventArgs const&){
    if(initialized)return;initialized=true;syncing=true;
    gas::diagnostics::TraceStartup("MainWindow.loaded.begin");
    bool loaded=false;
    try{
        root=gas::Root();
        const bool layoutMigrated=gas::MigrateComponentLayout(root);
        gas::updates::CleanupFinishedUpdates(root);
        std::wstring warnings;prefs=gas::LoadPreferences(root,&warnings);for(auto& p:gas::LoadProfiles(root,warnings)){if(p.frameworkName.empty()&&!gas::TargetRunning(p.game))try{auto migrated=p;gas::SaveProfile(root,migrated);p=std::move(migrated);if(p.shade&&shade::missing(gas::Injector(root,p).parent_path()).empty())try{gas::Log(root,p,gas::PrepareIni(root,p));}catch(...){gas::Log(root,p,L"ReShade.ini 检查失败："+Error());}}catch(...){warnings+=p.name+L" 框架目录迁移失败；";}if(layoutMigrated&&p.shade&&gas::ValidExe(p.game)&&!gas::TargetRunning(p.game)&&shade::missing(gas::Injector(root,p).parent_path()).empty())try{gas::Log(root,p,gas::PrepareIni(root,p));}catch(...){warnings+=p.name+L" ReShade 路径检查失败；";}
        AddSession(std::move(p));}
        InitializeAccounts();
        auto rank=[&](auto const& s){return std::find(prefs.order.begin(),prefs.order.end(),s->profile.id)-prefs.order.begin();};
        std::stable_sort(sessions.begin(),sessions.end(),[&](auto const& a,auto const& b){return rank(a)<rank(b);});
        Navigation().IsPaneOpen(prefs.paneOpen);RefreshCloseBehavior();RefreshSource();TestUpdates().IsOn(prefs.allowTestUpdates);AppVersion().Text(gas::kAppVersion);
        Navigation().ItemInvoked([this](auto const&,NavigationViewItemInvokedEventArgs const& e){
            if(syncing||closing||dialogOpen||installing||m_operationBusy||profileDragging)return;
            SaveArguments();
            if(e.IsSettingsInvoked()){ShowSettings();return;}
            auto item=e.InvokedItemContainer().try_as<NavigationViewItem>();
            if(!item)return;
            if(item==AddItem()){EditAsync(false);return;}
            auto tag=unbox_value_or<hstring>(item.Tag(),hstring{});if(tag.empty())return;
            for(auto& s:sessions)if(s->profile.id==W(tag)){Select(s.get());return;}
        });
        Navigation().RegisterPropertyChangedCallback(NavigationView::IsPaneOpenProperty(),[this](auto const&,auto const&){
            if(closing)return;
            const bool opened=Navigation().IsPaneOpen();
            const bool previous=prefs.paneOpen;
            if(opened==previous)return;
            prefs.paneOpen=opened;
            ResizeForNavigationPane(previous,opened);
            SaveWindowPlacement();
            StorePrefs();
        });
        InitTray();ApplySizeLock();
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
        AppWindow().Closing([this](auto const&,auto const& e){
            if(closing)return;
            if((installing||m_operationBusy||m_settlementRunning||dialogOpen||closePromptPending)&&!handoff){e.Cancel(true);return;}
            EndProfileDrag();SaveWindowPlacement();
            if(!exitRequested&&!handoff){
                if(prefs.closeBehavior==gas::CloseBehavior::Tray&&trayAdded){e.Cancel(true);ShowWindow(Hwnd(),SW_HIDE);return;}
                if(prefs.closeBehavior==gas::CloseBehavior::Ask||prefs.closeBehavior==gas::CloseBehavior::Tray){
                    e.Cancel(true);closePromptPending=true;dialogOpen=true;
                    auto weak=get_weak();
                    if(!DispatcherQueue().TryEnqueue([weak]{if(auto self=weak.get())self->PromptCloseAsync();})){
                        closePromptPending=false;dialogOpen=false;
                    }
                    return;
                }
            }
            RemoveTray();closing=true;m_appExiting=true;StopFpsWorker();
            if(control&&control->CanCancel())control->Cancel();
            if(timer)timer.Stop();if(updateTimer)updateTimer.Stop();
            for(auto& s:sessions)s->stop();
        });
        if(!warnings.empty())SetProgress(warnings,-1);
        loaded=true;
        gas::updates::CleanupManagerDownloads(root);
        gas::diagnostics::TraceStartup("MainWindow.loaded.complete");
    }catch(...){gas::diagnostics::TraceCurrentException("MainWindow.loaded.exception");syncing=false;SetProgress(L"加载配置失败："+Error(),-1);}
    ScheduleStartupReveal(loaded);
}
void MainWindow::ScheduleStartupReveal(bool checkUpdates){
    startupRevealPending=true;startupCheckUpdates=checkUpdates;startupRenderCount=0;
    try{
        auto weak=get_weak();
        startupRenderingToken=Microsoft::UI::Xaml::Media::CompositionTarget::Rendering([weak](auto const&,auto const&){
            if(auto self=weak.get();self&&++self->startupRenderCount>=2)self->RevealStartupWindow();
        });
        startupRenderingSubscribed=true;
        startupRevealTimer=DispatcherQueue().CreateTimer();
        startupRevealTimer.Interval(std::chrono::milliseconds(1000));startupRevealTimer.IsRepeating(false);
        startupRevealTimer.Tick([weak](auto const&,auto const&){if(auto self=weak.get())self->RevealStartupWindow();});
        startupRevealTimer.Start();
    }catch(...){gas::diagnostics::TraceCurrentException("MainWindow.reveal.schedule.exception");RevealStartupWindow();}
}
void MainWindow::RevealStartupWindow(){
    if(!startupRevealPending)return;
    startupRevealPending=false;
    if(startupRevealTimer)startupRevealTimer.Stop();
    if(startupRenderingSubscribed){
        startupRenderingSubscribed=false;
        try{Microsoft::UI::Xaml::Media::CompositionTarget::Rendering(startupRenderingToken);}catch(...){}
    }
    if(closing)return;
    BOOL cloak=FALSE;
    auto result=DwmSetWindowAttribute(Hwnd(),DWMWA_CLOAK,&cloak,sizeof(cloak));
    if(FAILED(result))gas::diagnostics::TraceHresult("MainWindow.reveal.cloak",result,L"DWM uncloak failed");
    gas::diagnostics::TraceStartup("MainWindow.reveal.complete");
    if(startupCheckUpdates){auto weak=get_weak();DispatcherQueue().TryEnqueue([weak]{if(auto self=weak.get())self->CheckAsync(false);});}
}
std::wstring MainWindow::Browse(){
    wchar_t b[32768]{};OPENFILENAMEW o{};o.lStructSize=sizeof(o);o.hwndOwner=Hwnd();o.lpstrFile=b;o.nMaxFile=32768;
    o.lpstrFilter=L"可执行程序 (*.exe)\0*.exe\0\0";o.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_EXPLORER;
    return GetOpenFileNameW(&o)?std::wstring(b):std::wstring{};
}
void MainWindow::Open(fs::path const& p){if(p.empty())return;auto r=reinterpret_cast<INT_PTR>(ShellExecuteW(Hwnd(),L"open",p.c_str(),nullptr,nullptr,SW_SHOWNORMAL));if(r<=32){if(current){current->status=L"无法打开指定路径";RefreshStatusBar();}else SetProgress(L"无法打开指定路径",-1);}}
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
void MainWindow::MoveProfile(std::wstring const& from,std::wstring const& to,bool after){
    if(from==to||closing||installing||dialogOpen||m_operationBusy)return;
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
    if(closing||installing||dialogOpen||m_operationBusy||!profileDragTimer||sessions.size()<2)return;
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
    if(draggedId.empty()||closing||installing||dialogOpen||m_operationBusy||GetForegroundWindow()!=Hwnd()||(GetAsyncKeyState(VK_ESCAPE)&0x8000)){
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
        NavigationViewItem item;item.Content(box_value(H(s->profile.name)));item.Tag(box_value(H(s->profile.id)));
        item.Resources().Insert(box_value(L"NavigationViewItemOnLeftIconBoxHeight"),box_value(gas::kGameIconSize+4.0));
        item.MinHeight(gas::kNavigationItemHeight);
        item.Icon(ExeIcon(s->profile.game));
        auto id=s->profile.id;
        item.AddHandler(UIElement::PointerPressedEvent(),winrt::box_value(Input::PointerEventHandler([this,id](auto const&,Input::PointerRoutedEventArgs const& e){BeginProfileDrag(id,e);})),true);
        items.Append(item);
        ToolTipService::SetToolTip(item,box_value(H(s->profile.name)));
        if(s.get()==current)Navigation().SelectedItem(item);
    }
}
void MainWindow::Select(gas::Session* s){
    if(current!=s)ResetProfileSections();
    current=s;syncing=true;
    EmptyPage().Visibility(ToVisibility(!s));ProfilePage().Visibility(ToVisibility(s!=nullptr));SettingsPage().Visibility(Visibility::Collapsed);
    if(s){
        prefs.selected=s->profile.id;
        for(auto const& v:Navigation().MenuItems())if(auto item=v.try_as<NavigationViewItem>();item&&unbox_value_or<hstring>(item.Tag(),hstring{})==H(s->profile.id)){Navigation().SelectedItem(item);break;}
        RefreshFields();
    }else{prefs.selected.clear();Navigation().SelectedItem(nullptr);}
    syncing=false;StorePrefs();RefreshAccountLayout();RefreshState();
}
void MainWindow::ShowSettings(){current=nullptr;RefreshAccountLayout();EmptyPage().Visibility(Visibility::Collapsed);ProfilePage().Visibility(Visibility::Collapsed);SettingsPage().Visibility(Visibility::Visible);RefreshStatusBar();}
void MainWindow::ResetProfileSections(){
    LaunchDetails().Visibility(Visibility::Collapsed);LaunchChevron().Glyph(L"\uE70D");
    ShadeDetails().Visibility(Visibility::Collapsed);ShadeChevron().Glyph(L"\uE70D");
    FpsDetails().Visibility(Visibility::Collapsed);FpsChevron().Glyph(L"\uE70D");
    ProfileScroll().ChangeView(nullptr,box_value(0.0).as<Windows::Foundation::IReference<double>>(),nullptr,true);
}
void MainWindow::OnProfileSectionClick(IInspectable const& sender,RoutedEventArgs const&){
    if(!current||syncing||closing||installing||dialogOpen||m_operationBusy)return;
    SaveArguments();
    const auto tag=unbox_value_or<hstring>(sender.as<Button>().Tag(),hstring{});
    if(tag==L"Fps"&&!IsGenshin(current))return;
    auto panel=tag==L"Launch"?LaunchDetails():tag==L"Shade"?ShadeDetails():FpsDetails();
    auto arrow=tag==L"Launch"?LaunchChevron():tag==L"Shade"?ShadeChevron():FpsChevron();
    bool expand=panel.Visibility()!=Visibility::Visible;
    panel.Visibility(ToVisibility(expand));arrow.Glyph(expand?L"\uE70E":L"\uE70D");
}
void MainWindow::RefreshFields(){
    if(!current)return;bool before=syncing;syncing=true;auto const& p=current->profile;
    ProfileTitle().Text(H(p.name));GamePath().Text(H(p.game));LaunchPath().Text(H(p.launch));Arguments().Text(H(p.args));
    LaunchSummary().Text(p.game.empty()?L"请选择游戏程序":H(fs::path(p.game).filename().wstring()));
    InjectorPath().Text(H(gas::Injector(root,p).wstring()));ShadeEnabled().IsOn(p.shade);AutoWait().IsOn(p.autoWait);
    auto dir=gas::Injector(root,p).parent_path();auto ver=shade::version(dir);
    ShadeVersion().Text(H(shade::missing(dir).empty()?(p.injector.empty()?L"本地框架 · ReShade ":L"外部框架 · ReShade ")+ver:L"框架未安装或文件缺失"));
    auto rel=shade::release(dir);auto missing=shade::missing(dir);
    LocalVersion().Text(H(missing.empty()?(rel.empty()?L"当前框架 · ReShade "+ver:L"当前 OpenHoYoShade "+rel):L"当前框架缺少："+missing));
    syncing=before;
}
void MainWindow::RefreshState(){
    SizeLockButton().IsEnabled(!installing&&!handoff&&!closing);
    CheckButton().IsEnabled(!checking&&!installing&&!dialogOpen&&!m_operationBusy);DownloadSource().IsEnabled(!checking&&!installing&&!dialogOpen);TestUpdates().IsEnabled(!checking&&!installing&&!dialogOpen);
    Navigation().IsEnabled(!installing&&!m_operationBusy);
    RefreshStatusBar();
    if(!current)return;auto& s=*current;
    bool editable=!s.busy()&&!installing&&!dialogOpen&&!m_operationBusy;
    for(auto const& c:{GameBrowse(),LaunchBrowse(),LaunchClear(),InjectorBrowse(),UseLocal(),InstallShade(),ProfileMenu()})c.IsEnabled(editable);
    InstallShade().IsEnabled(editable&&!checking);
    Arguments().IsEnabled(editable);ShadeEnabled().IsEnabled(editable);AutoWait().IsEnabled(s.profile.shade&&!installing&&!dialogOpen);
    StartButton().IsEnabled(!installing&&!dialogOpen&&s.stage!=gas::Stage::Running);
    StartButton().Content(box_value(s.stage==gas::Stage::Running?L"游戏运行中":s.stage==gas::Stage::Ready||s.stage==gas::Stage::Game?L"取消等待":L"启动游戏"));
    UpdateButtonStates();
}
bool MainWindow::Save(gas::Profile p){
    if(!current)return false;
    try{bool changed=p.game!=current->profile.game||p.injector!=current->profile.injector||(p.shade&&!current->profile.shade);gas::SaveProfile(root,p);current->profile=std::move(p);current->changeAuto();if(changed&&!current->busy()&&shade::missing(gas::Injector(root,current->profile).parent_path()).empty())try{current->status=gas::PrepareIni(root,current->profile);}catch(...){current->status=L"ReShade.ini 检查失败："+Error();gas::Log(root,current->profile,current->status);}RefreshFields();RefreshState();return true;}
    catch(...){current->status=L"保存配置失败："+Error();RefreshFields();RefreshState();return false;}
}
void MainWindow::SaveArguments(){if(!syncing&&current&&!current->busy()&&!installing&&W(Arguments().Text())!=current->profile.args){auto p=current->profile;p.args=W(Arguments().Text());Save(std::move(p));}}
void MainWindow::OnArgumentsLostFocus(IInspectable const&,RoutedEventArgs const&){SaveArguments();}
void MainWindow::OnGameBrowse(IInspectable const&,RoutedEventArgs const&){if(!current||current->busy())return;auto path=Browse();if(path.empty())return;if(IsGenshin(current)&&!gas::SameName(fs::path(path).filename().wstring(),L"YuanShen.exe")){current->status=L"请选择 YuanShen.exe";RefreshState();return;}auto p=current->profile;if(!gas::SameName(fs::path(p.game).stem().wstring(),fs::path(path).stem().wstring()))p.frameworkName.clear();p.game=path;if(Save(std::move(p))){RebuildNav();RefreshAccountLayout();}}
void MainWindow::OnLaunchBrowse(IInspectable const&,RoutedEventArgs const&){if(!current||current->busy())return;auto path=Browse();if(path.empty())return;auto p=current->profile;p.launch=path;Save(std::move(p));}
void MainWindow::OnLaunchClear(IInspectable const&,RoutedEventArgs const&){if(current&&!current->busy()){auto p=current->profile;p.launch.clear();Save(std::move(p));}}
void MainWindow::OnInjectorBrowse(IInspectable const&,RoutedEventArgs const&){if(!current||current->busy())return;auto path=Browse();if(path.empty())return;if(!gas::SameName(fs::path(path).filename().wstring(),L"inject.exe")){current->status=L"请选择 OpenHoYoShade 的 inject.exe";RefreshState();return;}auto p=current->profile;p.injector=path;Save(std::move(p));}
void MainWindow::OnUseLocal(IInspectable const&,RoutedEventArgs const&){if(current&&!current->busy()){auto p=current->profile;p.injector.clear();Save(std::move(p));}}
void MainWindow::OnShadeToggled(IInspectable const&,RoutedEventArgs const&){if(!syncing&&current&&!current->busy()){auto p=current->profile;p.shade=ShadeEnabled().IsOn();Save(std::move(p));}}
void MainWindow::OnWaitToggled(IInspectable const&,RoutedEventArgs const&){if(!syncing&&current){auto p=current->profile;p.autoWait=AutoWait().IsOn();Save(std::move(p));}}
void MainWindow::OnStartClick(IInspectable const&,RoutedEventArgs const&){
    if(!current||installing||handoff||dialogOpen||m_operationBusy)return;
    if(IsGenshin(current))RefreshUi(false,false);
    SaveArguments();
    if(IsGenshin(current)&&(current->stage==gas::Stage::Idle||current->stage==gas::Stage::Armed)){
        if(IsInteractionBlocked()||m_core.IsGameRunning())return;
    }
    current->begin();RefreshState();
}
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
    auto self=get_strong();if(!current||current->busy()||installing||dialogOpen||IsGenshin(current))co_return;
    auto target=current;auto id=target->profile.id;if(!(co_await Dialog(L"删除配置",L"删除 "+target->profile.name+L" 的配置文件？",L"删除")))co_return;
    if(closing||target->busy())co_return;std::wstring error;
    try{
        if(!fs::remove(target->profile.file))throw std::runtime_error("delete-config");
        current=nullptr;sessions.erase(std::remove_if(sessions.begin(),sessions.end(),[&](auto const& s){return s->profile.id==id;}),sessions.end());RebuildNav();Select(sessions.empty()?nullptr:sessions.front().get());
    }catch(...){error=Error();}
    if(!error.empty())co_await Dialog(L"删除失败",error);
}
void MainWindow::Tick(){
    if(closing||installing||handoff)return;
    AccountTick();
    for(auto& s:sessions){
        if((dialogOpen||m_operationBusy||(IsGenshin(s.get())&&m_settlementRunning))&&s->stage==gas::Stage::Idle)continue;
        try{s->tick();}catch(...){s->stop();s->status=L"运行状态异常："+Error();}
    }
    RefreshState();
}
bool MainWindow::RunningOrLaunching()const{
    if(m_core.IsGameRunning()||m_operationBusy||m_settlementRunning)return true;
    for(auto const& s:sessions)if(s->stage==gas::Stage::Running||s->stage==gas::Stage::Game||gas::TargetRunning(s->profile.game))return true;
    return false;
}
void MainWindow::RefreshStatusBar(){
    LogsButton().Visibility(ToVisibility(current!=nullptr));
    if(control||handoff)return;
    std::wstring status;
    if(m_operationBusy)status=L"正在处理原神账号…";
    else if(m_settlementRunning)status=L"正在同步原神账号状态…";
    else if(!globalStatus.empty())status=globalStatus;
    else if(current){
        status=current->profile.name+L" · ";
        if(IsGenshin(current)&&!credentialStatus.empty())status+=credentialStatus+(current->status.empty()?L"":L" · "+current->status);
        else status+=current->status.empty()?L"就绪":current->status;
    }else status=L"就绪";
    if(ProgressText().Text()!=H(status)){ProgressText().Text(H(status));ToolTipService::SetToolTip(ProgressText(),box_value(H(status)));}
}
void MainWindow::SetProgress(std::wstring const& s,double v){
    if(!control)globalStatus=s;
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
void MainWindow::FinishProgress(){control.reset();globalStatus.clear();StatusSpinner().IsActive(false);StatusSpinner().Visibility(Visibility::Collapsed);Progress().Visibility(Visibility::Collapsed);Progress().Value(0);ProgressPercent().Visibility(Visibility::Collapsed);ProgressPercent().Text(L"");CancelButton().Visibility(Visibility::Collapsed);RefreshState();}
gas::updates::Progress MainWindow::Reporter(std::shared_ptr<gas::updates::DownloadControl> const& c){
    auto queue=DispatcherQueue();auto weak=get_weak();return [queue,weak,c](std::wstring const& s,double v){queue.TryEnqueue([weak,c,s,v]{if(auto self=weak.get();self&&!self->closing&&self->control==c)self->SetProgress(s,v);});};
}
void MainWindow::OnCancelClick(IInspectable const&,RoutedEventArgs const&){if(control&&control->Cancel())SetProgress(L"正在取消…",-1);}
void MainWindow::OnCheckClick(IInspectable const&,RoutedEventArgs const&){CheckAsync(true);}
void MainWindow::RefreshCloseBehavior(){
    const auto mode=prefs.closeBehavior;
    CloseBehaviorButton().Content(box_value(mode==gas::CloseBehavior::Tray?L"收至托盘":mode==gas::CloseBehavior::Exit?L"退出程序":L"每次询问"));
    CloseAskItem().IsChecked(mode==gas::CloseBehavior::Ask);
    CloseTrayItem().IsChecked(mode==gas::CloseBehavior::Tray);
    CloseExitItem().IsChecked(mode==gas::CloseBehavior::Exit);
}
void MainWindow::OnCloseBehaviorChanged(IInspectable const& sender,RoutedEventArgs const&){
    if(initialized&&!syncing&&!closing&&!dialogOpen){
        auto tag=unbox_value_or<hstring>(sender.as<RadioMenuFlyoutItem>().Tag(),hstring{});
        prefs.closeBehavior=tag==L"tray"?gas::CloseBehavior::Tray:tag==L"exit"?gas::CloseBehavior::Exit:gas::CloseBehavior::Ask;
        StorePrefs();
    }
    RefreshCloseBehavior();
}
fire_and_forget MainWindow::PromptCloseAsync(){
    auto self=get_strong();
    ContentDialogResult result=ContentDialogResult::None;
    bool remember=false;
    try{
        RefreshState();
        ContentDialog d;d.XamlRoot(Root().XamlRoot());d.Title(box_value(L"关闭游戏启动管理器"));
        StackPanel panel;panel.Spacing(12);
        TextBlock text;text.Text(trayAdded?L"请选择关闭窗口后的操作。收至托盘后，自动等待和后台功能将继续运行。":L"系统托盘当前不可用，可以退出程序或取消。");text.TextWrapping(TextWrapping::Wrap);
        CheckBox check;check.Content(box_value(L"记住此设置"));
        panel.Children().Append(text);panel.Children().Append(check);d.Content(panel);
        d.PrimaryButtonText(L"收至托盘");d.SecondaryButtonText(L"退出程序");d.CloseButtonText(L"取消");
        d.IsPrimaryButtonEnabled(trayAdded);d.DefaultButton(ContentDialogButton::Close);
        result=co_await d.ShowAsync();auto checked=check.IsChecked();remember=checked&&checked.Value();
    }catch(...){SetProgress(L"关闭选项显示失败："+Error(),-1);}
    closePromptPending=false;dialogOpen=false;RefreshState();
    if(closing||result==ContentDialogResult::None)co_return;
    if(result==ContentDialogResult::Primary&&!trayAdded){SetProgress(L"系统托盘当前不可用",-1);co_return;}
    if(remember){
        prefs.closeBehavior=result==ContentDialogResult::Primary?gas::CloseBehavior::Tray:gas::CloseBehavior::Exit;
        StorePrefs();RefreshCloseBehavior();
    }
    if(result==ContentDialogResult::Primary){SaveWindowPlacement();ShowWindow(Hwnd(),SW_HIDE);}
    else if(result==ContentDialogResult::Secondary){exitRequested=true;PostMessageW(Hwnd(),WM_CLOSE,0,0);}
}
void MainWindow::RefreshSource(){const bool cnb=prefs.updateSource==gas::UpdateSource::CNB;DownloadSource().Content(box_value(cnb?L"CNB":L"GitHub"));GitHubSource().IsChecked(!cnb);CNBSource().IsChecked(cnb);}
void MainWindow::OnSourceChanged(IInspectable const& sender,RoutedEventArgs const&){if(initialized&&!syncing&&!checking&&!installing&&!closing){auto tag=unbox_value_or<hstring>(sender.as<RadioMenuFlyoutItem>().Tag(),hstring{});prefs.updateSource=tag==L"CNB"?gas::UpdateSource::CNB:gas::UpdateSource::GitHub;offered.clear();StorePrefs();}RefreshSource();}
void MainWindow::OnTestUpdatesToggled(IInspectable const&,RoutedEventArgs const&){if(initialized&&!syncing&&!checking&&!installing&&!closing){prefs.allowTestUpdates=TestUpdates().IsOn();offered.clear();StorePrefs();}}
fire_and_forget MainWindow::CheckAsync(bool manual){
    auto self=get_strong();if(!initialized||checking||installing||closing||dialogOpen||m_operationBusy||m_settlementRunning)co_return;
    checking=true;auto c=std::make_shared<gas::updates::DownloadControl>();control=c;SetProgress(L"正在检查更新…",-1);RefreshState();
    auto report=Reporter(c);auto source=prefs.updateSource;const bool allowTest=prefs.allowTestUpdates;std::optional<gas::updates::Package> app,shadePkg;std::wstring appError,shadeError;
    apartment_context ui;co_await resume_background();
    try{app=gas::updates::FindPackage(gas::updates::Kind::Manager,{},allowTest,report,source,c.get());}catch(...){appError=Error();}
    if(!c->Cancelled())try{shadePkg=gas::updates::FindPackage(gas::updates::Kind::Shade,{},false,report,source,c.get());}catch(...){shadeError=Error();}
    co_await ui;checking=false;FinishProgress();if(closing||c->Cancelled()||m_operationBusy||dialogOpen)co_return;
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
    auto report=Reporter(c);auto r=root;DWORD fpsPid=m_fpsWorkerProcess?GetProcessId(m_fpsWorkerProcess):0;SetProgress(L"正在准备更新…",-1);RefreshState();
    bool prepared=false;std::wstring error;apartment_context ui;co_await resume_background();
    try{prepared=gas::updates::PrepareManagerUpdate(package,r,fpsPid,report,c.get());}catch(...){error=Error();}
    co_await ui;
    if(prepared){handoff=true;SetProgress(L"正在交接安装程序…",1);PostMessageW(Hwnd(),WM_CLOSE,0,0);co_return;}
    installing=false;for(auto& s:sessions)s->changeAuto();FinishProgress();if(!c->Cancelled()&&!closing)co_await Dialog(L"更新失败",error);
}
void MainWindow::OnInstallShade(IInspectable const&,RoutedEventArgs const&){InstallAsync();}
fire_and_forget MainWindow::InstallAsync(){
    auto self=get_strong();if(!current||current->busy()||installing||checking||dialogOpen||closing||m_operationBusy)co_return;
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

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <algorithm>
#include <cwchar>
#include <initializer_list>
#include <thread>
#include <memory>
#include <uxtheme.h>
#include <dwmapi.h>
#include "component.h"

namespace fs = std::filesystem;
enum : int { Game=101, Launch, Injector, Args, Enable, BrowseGame, BrowseLaunch,
    BrowseInjector, Start, Plugins, Logs, Download, Source, Local, AddonsDir, ShadersDir, TexturesDir, PresetsDir, FrameworkDir, AutoWait };
enum class Stage { Idle, Ready, Armed, Game, Running };
HWND window{}, game{}, launch{}, injector{}, args{}, enabled{}, start{}, status{}, autoWait{};
HFONT font{}, titleFont{}, sectionFont{}, smallFont{};
HBRUSH bgBrush{}, cardBrush{};
HWND versionLabel{}, localLabel{}, downloadButton{};
bool installing=false;
UINT dpi=96;
constexpr UINT InstallProgress=WM_APP+10, InstallFinished=WM_APP+11;
int px(int n){return MulDiv(n,(int)dpi,96);}
fs::path localRoot();
void refreshShade();
fs::path root, config, logFile, gameLog;
HANDLE child{}, pipeRead{};
Stage stage=Stage::Idle;
ULONGLONG deadline{};
FILETIME oldLog{};
bool withShade{}, confirmed{}, launchOnReady{}, autoPaused{};
ULONGLONG idleAfter{};
std::string output;
std::wstring lastStatus;

std::wstring value(HWND h) {
    int n=GetWindowTextLengthW(h);
    std::wstring s(n+1,L'\0');
    GetWindowTextW(h,s.data(),n+1); s.resize(n); return s;
}
void log(std::wstring const& message) {
    std::error_code ec; fs::create_directories(logFile.parent_path(),ec);
    SYSTEMTIME t{}; GetLocalTime(&t);
    wchar_t stamp[48]{};
    swprintf_s(stamp,L"%04u-%02u-%02u %02u:%02u:%02u ",t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond);
    auto line=std::wstring(stamp)+message+L"\r\n";
    int n=WideCharToMultiByte(CP_UTF8,0,line.c_str(),(int)line.size(),nullptr,0,nullptr,nullptr);
    if(n<=0) return;
    std::string bytes(n,'\0');
    WideCharToMultiByte(CP_UTF8,0,line.c_str(),(int)line.size(),bytes.data(),n,nullptr,nullptr);
    std::ofstream f(logFile,std::ios::binary|std::ios::app); f.write(bytes.data(),bytes.size());
}
void show(std::wstring const& s) {
    if(s!=lastStatus){ lastStatus=s; SetWindowTextW(status,s.c_str()); log(s); }
}
bool regular(fs::path const& p) { std::error_code e; return fs::is_regular_file(p,e); }
bool exe(fs::path const& p) { return p.is_absolute() && regular(p) && _wcsicmp(p.extension().c_str(),L".exe")==0; }
fs::path localRoot(){return root/L"OpenHoYoShade";}
bool isLocal(fs::path const& p){return _wcsicmp(p.lexically_normal().c_str(),(localRoot()/L"inject.exe").lexically_normal().c_str())==0;}
std::wstring readSetting(wchar_t const* key,wchar_t const* fallback=L"") {
    std::vector<wchar_t> b(32768);
    GetPrivateProfileStringW(L"Launcher",key,fallback,b.data(),(DWORD)b.size(),config.c_str());
    return b.data();
}
bool saveSettings() {
    if(!regular(config)) {
        std::ofstream f(config,std::ios::binary); const unsigned char bom[]={0xff,0xfe};
        f.write(reinterpret_cast<char const*>(bom),2);
    }
    auto put=[&](wchar_t const* k,std::wstring const& s){
        return WritePrivateProfileStringW(L"Launcher",k,s.c_str(),config.c_str())!=FALSE;
    };
    return put(L"Game",value(game)) && put(L"Launch",value(launch)) &&
           put(L"Injector",isLocal(fs::path(value(injector)))?L"OpenHoYoShade\\inject.exe":value(injector)) && put(L"Arguments",value(args)) &&
           put(L"ReShade",SendMessageW(enabled,BM_GETCHECK,0,0)==BST_CHECKED?L"1":L"0") &&
           put(L"AutoWait",SendMessageW(autoWait,BM_GETCHECK,0,0)==BST_CHECKED?L"1":L"0");
}
bool gameRunning() {
    HANDLE snap=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    if(snap==INVALID_HANDLE_VALUE) return true; // Fail closed: never start an injector when process state is unknown.
    PROCESSENTRY32W e{}; e.dwSize=sizeof(e); bool found=false;
    if(!Process32FirstW(snap,&e)){CloseHandle(snap);return true;}
    do {
        if(_wcsicmp(e.szExeFile,L"AzurPromilia.exe")==0){found=true;break;}
    } while(Process32NextW(snap,&e));
    CloseHandle(snap); return found;
}
FILETIME modified(fs::path const& p) {
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if(GetFileAttributesExW(p.c_str(),GetFileExInfoStandard,&d)) return d.ftLastWriteTime;
    return {};
}
bool freshLog() {
    auto ft=modified(gameLog);
    if(CompareFileTime(&ft,&oldLog)<=0) return false;
    std::ifstream f(gameLog,std::ios::binary);
    std::string b(65536,'\0'); f.read(b.data(),b.size()); b.resize((size_t)f.gcount());
    return b.find("AzurPromilia.exe")!=std::string::npos &&
           b.find("Initialized.")!=std::string::npos;
}
void stopInjector(bool terminate) {
    if(child){if(terminate && WaitForSingleObject(child,0)==WAIT_TIMEOUT) TerminateProcess(child,ERROR_CANCELLED);
        CloseHandle(child); child=nullptr;}
    if(pipeRead){CloseHandle(pipeRead);pipeRead=nullptr;}
}
void controls(bool available) {
    for(int id:{Game,Launch,Injector,Args,Enable,BrowseGame,BrowseLaunch,BrowseInjector,Download,Plugins})
        EnableWindow(GetDlgItem(window,id),available);
    EnableWindow(autoWait,!installing);
    SetWindowTextW(start,available?L"启动游戏":L"取消等待");
}
bool wantsAuto(){return SendMessageW(autoWait,BM_GETCHECK,0,0)==BST_CHECKED && SendMessageW(enabled,BM_GETCHECK,0,0)==BST_CHECKED;}
void reset(std::wstring const& s,bool terminate=true) {
    stopInjector(terminate); stage=Stage::Idle; controls(true); show(s);
}
bool startProgram(fs::path const& p,std::wstring const& arguments) {
    auto cmd=L"\""+p.wstring()+L"\"";
    if(!arguments.empty()) cmd+=L" "+arguments;
    STARTUPINFOW si{};si.cb=sizeof(si); PROCESS_INFORMATION pi{};
    auto cwd=p.parent_path();
    if(!CreateProcessW(p.c_str(),cmd.data(),nullptr,nullptr,FALSE,0,nullptr,cwd.c_str(),&si,&pi)){
        log(L"启动程序失败，Win32="+std::to_wstring(GetLastError()));return false;
    }
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess); return true;
}
bool startInjector(fs::path const& p) {
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE}; HANDLE write{};
    if(!CreatePipe(&pipeRead,&write,&sa,0)) return false;
    if(!SetHandleInformation(pipeRead,HANDLE_FLAG_INHERIT,0)){
        CloseHandle(write);stopInjector(false);return false;
    }
    HANDLE input=CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,OPEN_EXISTING,0,nullptr);
    if(input==INVALID_HANDLE_VALUE){CloseHandle(write);stopInjector(false);return false;}
    STARTUPINFOW si{};si.cb=sizeof(si);si.dwFlags=STARTF_USESTDHANDLES;
    si.hStdOutput=write;si.hStdError=write;si.hStdInput=input;
    PROCESS_INFORMATION pi{};
    auto cmd=L"\""+p.wstring()+L"\" AzurPromilia.exe";
    auto cwd=p.parent_path();
    BOOL ok=CreateProcessW(p.c_str(),cmd.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,cwd.c_str(),&si,&pi);
    DWORD error=ok?0:GetLastError();
    CloseHandle(write); CloseHandle(input);
    if(!ok){log(L"启动注入器失败，Win32="+std::to_wstring(error));stopInjector(false);return false;}
    CloseHandle(pi.hThread);child=pi.hProcess;output.clear();return true;
}
void readOutput() {
    if(!pipeRead)return;
    DWORD avail=0,got=0;char b[4096];
    // Bound the work per timer tick so a noisy child cannot freeze the UI.
    for(int i=0;i<16 && PeekNamedPipe(pipeRead,nullptr,0,nullptr,&avail,nullptr) && avail;i++){
        if(!ReadFile(pipeRead,b,std::min<DWORD>(avail,sizeof(b)),&got,nullptr)||!got)break;
        output.append(b,got);
    }
    if(output.size()>65536)output.erase(0,output.size()-65536);
}
bool ready() {
    if(output.find("HOYOSHADE_READY:9999")!=std::string::npos)return true;
    // HoYoShade builds can emit either UTF-8 or CP936 console text.
    for(UINT cp:{static_cast<UINT>(CP_UTF8),936u}){
        int n=MultiByteToWideChar(cp,0,output.data(),(int)output.size(),nullptr,0);
        if(n<=0)continue;
        std::wstring s(n,L'\0');
        MultiByteToWideChar(cp,0,output.data(),(int)output.size(),s.data(),n);
        if(s.find(L"正在等待")!=std::wstring::npos && s.find(L"AzurPromilia.exe")!=std::wstring::npos)return true;
    }
    return false;
}
// Preserve user arguments and supply the required flag for direct game launches.
bool effectiveArguments(fs::path const& p, std::wstring& result) {
    result=value(args);
    if(_wcsicmp(p.filename().c_str(),L"AzurPromilia.exe")!=0) return true;
    constexpr wchar_t required[]=L"-start=azurpromilia_launcher";
    auto command=L"launcher.exe "+result;
    int count=0;
    auto argv=CommandLineToArgvW(command.c_str(),&count);
    if(!argv) return false;
    bool found=false, valid=true;
    for(int i=1;i<count;i++){
        if(_wcsnicmp(argv[i],L"-start=",7)==0 || _wcsicmp(argv[i],L"-start")==0){
            if(wcscmp(argv[i],required)!=0 || found) { valid=false; break; }
            found=true;
        }
    }
    LocalFree(argv);
    if(!valid) return false;
    if(!found){
        if(!result.empty()) result+=L" ";
        result+=required;
    }
    return true;
}
void pauseAuto(std::wstring const& reason,bool terminate=true) {
    autoPaused=true;reset(reason,terminate);
}
bool validGame(fs::path const& gp) {
    return exe(gp)&&_wcsicmp(gp.filename().c_str(),L"AzurPromilia.exe")==0;
}
bool validInjector(fs::path const& ip){
    return exe(ip)&&_wcsicmp(ip.filename().c_str(),L"inject.exe")==0&&regular(ip.parent_path()/L"ReShade64.dll");
}
bool launchConfig(fs::path& p,std::wstring& effective){
    auto gp=fs::path(value(game));
    if(!validGame(gp)){show(L"请选择 AzurPromilia.exe。");return false;}
    p=fs::path(value(launch));
    if(p.empty()){p=gp;SetWindowTextW(launch,p.c_str());}
    if(!exe(p)){show(L"请选择有效的游戏启动程序。");return false;}
    if(!effectiveArguments(p,effective)){show(L"启动参数冲突，请检查 -start 参数。");return false;}
    return true;
}
void observeGame(bool injected){
    withShade=injected;
    stage=Stage::Running;deadline=GetTickCount64()+30000;
    confirmed=false;controls(false);
    SetWindowTextW(start,L"游戏运行中");EnableWindow(start,FALSE);
    show(injected?L"游戏运行中，等待 ReShade 初始化…":L"游戏运行中 · 下次启动前进入等待");
}
void beginGame() {
    if(gameRunning()){observeGame(stage==Stage::Armed);return;}
    fs::path p;std::wstring effective;
    if(!launchConfig(p,effective)){pauseAuto(lastStatus);return;}
    if(!startProgram(p,effective)){pauseAuto(L"启动失败，请检查启动程序路径。");return;}
    stage=Stage::Game;deadline=GetTickCount64()+300000;
    SetWindowTextW(start,L"取消等待");EnableWindow(start,TRUE);
    show(L"等待蓝色星原启动（如出现官方启动器，请点击开始游戏）");
}
bool arm(bool launchAfterReady) {
    auto gp=fs::path(value(game)),ip=fs::path(value(injector));
    if(!validGame(gp)){pauseAuto(L"请选择 AzurPromilia.exe。");return false;}
    if(!validInjector(ip)){pauseAuto(L"请选择可用的 OpenHoYoShade 注入器。");return false;}
    // Upstream Beta.9 checks for existing processes on startup and terminates them.
    // Do not invoke it for a running game. A separately launched game can still race startup.
    if(gameRunning()){observeGame(false);return false;}
    if(!saveSettings()){pauseAuto(L"无法保存设置，请检查工具目录写权限。");return false;}
    gameLog=gp.parent_path()/L"ReShade.log";oldLog=modified(gameLog);
    confirmed=false;withShade=true;launchOnReady=launchAfterReady;
    controls(false);EnableWindow(start,TRUE);
    if(gameRunning()){observeGame(false);return false;}
    if(!startInjector(ip)){pauseAuto(L"注入器启动失败，请检查日志。");return false;}
    stage=Stage::Ready;deadline=GetTickCount64()+30000;show(L"等待注入器就绪…");
    return true;
}
void begin() {
    if(installing)return;
    if(stage==Stage::Running)return;
    if(stage==Stage::Armed){
        if(gameRunning()){observeGame(true);return;}
        if(!child||WaitForSingleObject(child,0)!=WAIT_TIMEOUT){pauseAuto(L"注入器已退出，请重新启动。");return;}
        beginGame();return;
    }
    if(stage!=Stage::Idle){pauseAuto(L"已取消等待；可重新启用自动等待。");return;}
    if(gameRunning()){if(wantsAuto())observeGame(false);else show(L"蓝色星原已运行，请退出游戏后重试。");return;}
    fs::path p;std::wstring effective;
    if(!launchConfig(p,effective))return;
    autoPaused=false;
    withShade=SendMessageW(enabled,BM_GETCHECK,0,0)==BST_CHECKED;
    if(withShade){arm(true);return;}
    if(!saveSettings()){show(L"无法保存设置，请检查工具目录写权限。");return;}
    controls(false);beginGame();
}
void tick() {
    if(installing)return;
    if(stage==Stage::Idle){
        if(!wantsAuto()||autoPaused||GetTickCount64()<idleAfter)return;
        if(gameRunning()){observeGame(false);return;}
        arm(false);return;
    }
    readOutput();
    if(stage==Stage::Ready){
        if(ready()){
            log(L"注入器已就绪");
            if(gameRunning()){observeGame(true);return;}
            stage=Stage::Armed;
            SetWindowTextW(start,L"启动游戏");EnableWindow(start,TRUE);
            if(launchOnReady)beginGame();else show(L"等待游戏启动 · 可使用官方启动器");
        }else if(gameRunning()){
            // Game was observed before the injector's readiness handshake.
            // Do not initiate a second injection or restart the game.
            stopInjector(true);observeGame(false);
        }else if(!child||WaitForSingleObject(child,0)==WAIT_OBJECT_0||GetTickCount64()>=deadline){
            pauseAuto(L"注入器未就绪，请检查本地组件。");
        }
    }else if(stage==Stage::Armed){
        if(gameRunning()){observeGame(true);return;}
        if(!child||WaitForSingleObject(child,0)!=WAIT_TIMEOUT){pauseAuto(L"注入器意外退出，请重新启用等待。");}
    }else if(stage==Stage::Game){
        if(gameRunning()){observeGame(withShade);return;}
        if(withShade&&(!child||WaitForSingleObject(child,0)!=WAIT_TIMEOUT)){
            pauseAuto(L"注入器已退出，未检测到游戏启动。");return;
        }
        if(!wantsAuto()&&GetTickCount64()>=deadline){pauseAuto(L"等待游戏启动超时。");}
    }else if(stage==Stage::Running){
        if(!gameRunning()){
            stopInjector(true);stage=Stage::Idle;controls(true);EnableWindow(start,TRUE);
            idleAfter=GetTickCount64()+500;
            show(wantsAuto()&&!autoPaused?L"游戏已退出，准备恢复等待":L"游戏已退出。");return;
        }
        if(withShade&&!confirmed){
            if(freshLog()){confirmed=true;show(L"游戏运行中 · ReShade 已初始化");stopInjector(false);}
            else if(GetTickCount64()>=deadline){
                confirmed=true;show(L"游戏运行中 · 未检测到新的 ReShade 初始化日志");
                stopInjector(true);
            }
        }
    }
}
void changeAuto(){
    autoPaused=false;idleAfter=0;
    if(!wantsAuto()&&(stage==Stage::Armed||(stage==Stage::Ready&&!launchOnReady))){
        reset(L"自动等待已关闭。");EnableWindow(start,TRUE);
    }
    saveSettings();
}
HWND control(wchar_t const* cls,wchar_t const* label,DWORD style,int x,int y,int w,int h,int id=0,DWORD ex=0) {
    auto c=CreateWindowExW(ex,cls,label,WS_CHILD|WS_VISIBLE|style,px(x),px(y),px(w),px(h),window,
        reinterpret_cast<HMENU>((INT_PTR)id),GetModuleHandleW(nullptr),nullptr);
    SendMessageW(c,WM_SETFONT,(WPARAM)font,TRUE);
    if(_wcsicmp(cls,L"BUTTON")==0||_wcsicmp(cls,L"EDIT")==0) SetWindowTheme(c,L"Explorer",nullptr);
    return c;
}
void browse(HWND edit) {
    wchar_t b[32768]{};
    OPENFILENAMEW of{};of.lStructSize=sizeof(of);of.hwndOwner=window;
    of.lpstrFilter=L"可执行程序 (*.exe)\0*.exe\0\0";of.lpstrFile=b;of.nMaxFile=32768;
    of.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
    if(GetOpenFileNameW(&of))SetWindowTextW(edit,b);
}
void openFolder(fs::path const& p){
    if(!p.empty())ShellExecuteW(window,L"open",p.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
}
void refreshShade(){
    if(!versionLabel||!localLabel||!downloadButton)return;
    auto p=fs::path(value(injector));auto dir=p.parent_path();
    bool valid=exe(p)&&regular(dir/L"ReShade64.dll");
    auto version=valid?shade::version(dir):L"";
    std::wstring label=valid?(isLocal(p)?L"本地框架 · ReShade":L"外部框架 · ReShade"):L"未选择可用框架";
    if(valid&&!version.empty())label+=L" "+version;
    SetWindowTextW(versionLabel,label.c_str());
    bool local=shade::missing(localRoot()).empty();
    SetWindowTextW(localLabel,local?L"OpenHoYoShade Beta.9 · 本地已安装":L"OpenHoYoShade Beta.9 · 本地未安装");
    SetWindowTextW(downloadButton,local?L"重新下载":L"下载 / 修复");
}
void downloadShade(){
    if(installing||stage!=Stage::Idle)return;
    if(gameRunning()){show(L"请退出游戏后安装框架。");return;}
    installing=true;controls(false);EnableWindow(start,FALSE);
    show(L"正在获取 OpenHoYoShade…");
    HWND receiver=window;auto folder=root;
    try{
        std::thread([receiver,folder]{
            auto result=shade::install(folder,[receiver](std::wstring const& s){
                auto p=std::make_unique<std::wstring>(s);
                if(PostMessageW(receiver,InstallProgress,0,reinterpret_cast<LPARAM>(p.get())))p.release();
            });
            auto p=std::make_unique<shade::Result>(std::move(result));
            if(PostMessageW(receiver,InstallFinished,0,reinterpret_cast<LPARAM>(p.get())))p.release();
        }).detach();
    }catch(...){installing=false;controls(true);EnableWindow(start,TRUE);show(L"无法启动下载任务。");}
}
void manageShade(){
    HMENU menu=CreatePopupMenu();if(!menu)return;
    auto p=fs::path(value(injector));bool valid=exe(p)&&regular(p.parent_path()/L"ReShade64.dll");
    UINT flags=MF_STRING|(valid?MF_ENABLED:MF_GRAYED);
    AppendMenuW(menu,flags,AddonsDir,L"打开插件目录");
    AppendMenuW(menu,flags,ShadersDir,L"打开着色器目录");
    AppendMenuW(menu,flags,TexturesDir,L"打开纹理目录");
    AppendMenuW(menu,flags,PresetsDir,L"打开预设目录");
    AppendMenuW(menu,flags,FrameworkDir,L"打开框架目录");
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    AppendMenuW(menu,MF_STRING|(shade::missing(localRoot()).empty()?MF_ENABLED:MF_GRAYED),Local,L"使用本地 OpenHoYoShade");
    RECT r{};GetWindowRect(GetDlgItem(window,Plugins),&r);
    UINT cmd=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_LEFTALIGN|TPM_TOPALIGN|TPM_RIGHTBUTTON,r.left,r.bottom,0,window,nullptr);
    DestroyMenu(menu);
    if(cmd==Local){SetWindowTextW(injector,(localRoot()/L"inject.exe").c_str());refreshShade();saveSettings();return;}
    if(!cmd||!valid)return;
    auto dir=p.parent_path();
    switch(cmd){
    case AddonsDir:dir/=L"reshade-shaders\\Addons";break;
    case ShadersDir:dir/=L"reshade-shaders\\Shaders";break;
    case TexturesDir:dir/=L"reshade-shaders\\Textures";break;
    case PresetsDir:dir/=L"Presets";break;
    case FrameworkDir:break;
    default:return;
    }
    std::error_code ec;fs::create_directories(dir,ec);
    if(ec){show(L"无法打开资源目录。");return;}openFolder(dir);
}
void drawCard(HDC dc,int x,int y,int w,int h){
    HPEN pen=CreatePen(PS_SOLID,1,RGB(224,228,234));
    auto oldPen=SelectObject(dc,pen),oldBrush=SelectObject(dc,cardBrush);
    RoundRect(dc,px(x),px(y),px(x+w),px(y+h),px(14),px(14));
    SelectObject(dc,oldBrush);SelectObject(dc,oldPen);DeleteObject(pen);
}
LRESULT CALLBACK proc(HWND h,UINT msg,WPARAM w,LPARAM l){
    switch(msg){
    case WM_CREATE:{
        window=h;
        dpi=GetDpiForWindow(h);if(!dpi)dpi=96;
        bgBrush=CreateSolidBrush(RGB(246,247,249));cardBrush=CreateSolidBrush(RGB(255,255,255));
        auto makeFont=[](int size,int weight){return CreateFontW(-px(size),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Microsoft YaHei UI");};
        font=makeFont(14,FW_NORMAL);titleFont=makeFont(24,FW_SEMIBOLD);
        sectionFont=makeFont(15,FW_SEMIBOLD);smallFont=makeFont(12,FW_NORMAL);
        auto label=[&](wchar_t const* t,int x,int y,int width,int height,HFONT f){
            auto c=control(L"STATIC",t,SS_NOPREFIX,x,y,width,height);
            SendMessageW(c,WM_SETFONT,(WPARAM)f,TRUE);return c;
        };
        label(L"蓝色星原",24,20,360,35,titleFont);
        auto v=label(L"v0.2.1",516,30,60,20,smallFont);
        (void)v;
        label(L"游戏设置",38,82,350,24,sectionFont);
        auto field=[&](wchar_t const* t,int y,int id,int browseId){
            label(t,38,y,510,20,font);
            auto e=control(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,38,y+23,432,30,id,WS_EX_CLIENTEDGE);
            control(L"BUTTON",L"浏览…",WS_TABSTOP,480,y+23,82,30,browseId);
            return e;
        };
        game=field(L"游戏程序",114,Game,BrowseGame);
        launch=field(L"启动程序（游戏或官方启动器）",179,Launch,BrowseLaunch);
        label(L"额外启动参数",38,244,200,20,font);
        label(L"直启游戏自动添加必需参数",310,246,250,20,smallFont);
        args=control(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,38,268,524,30,Args,WS_EX_CLIENTEDGE);
        label(L"ReShade",38,345,300,24,sectionFont);
        enabled=control(L"BUTTON",L"启用注入",WS_TABSTOP|BS_AUTOCHECKBOX,463,343,99,25,Enable);
        versionLabel=label(L"未选择可用框架",38,378,524,22,smallFont);
        injector=field(L"注入器路径",405,Injector,BrowseInjector);
        control(L"BUTTON",L"管理 ReShade  ﹀",WS_TABSTOP,38,470,524,34,Plugins);
        localLabel=label(L"OpenHoYoShade Beta.9 · 本地未安装",38,524,405,20,smallFont);
        control(L"BUTTON",L"查看来源",WS_TABSTOP,38,547,86,27,Source);
        downloadButton=control(L"BUTTON",L"下载 / 修复",WS_TABSTOP,450,528,112,38,Download);
        autoWait=control(L"BUTTON",L"自动等待游戏启动",WS_TABSTOP|BS_AUTOCHECKBOX,38,580,250,24,AutoWait);
        start=control(L"BUTTON",L"启动游戏",WS_TABSTOP|BS_OWNERDRAW,24,648,552,44,Start);
        status=label(L"等待启动",24,707,460,42,smallFont);
        control(L"BUTTON",L"日志",WS_TABSTOP,500,706,76,30,Logs);
        SetWindowTextW(game,readSetting(L"Game").c_str());
        SetWindowTextW(launch,readSetting(L"Launch").c_str());
        wchar_t appdata[32768]{};
        auto len=GetEnvironmentVariableW(L"LOCALAPPDATA",appdata,32768);
        fs::path fallback;
        if(len&&len<32768)fallback=fs::path(appdata)/L"DLSS5-HoYoShade"/L"AzurPromilia_Game"/L"inject.exe";
        auto defaultInjector=shade::missing(localRoot()).empty()?localRoot()/L"inject.exe":fallback;
        auto saved=fs::path(readSetting(L"Injector",regular(defaultInjector)?defaultInjector.c_str():L""));
        if(saved==fs::path(L"OpenHoYoShade\\inject.exe"))saved=root/saved;
        SetWindowTextW(injector,saved.c_str());
        SetWindowTextW(args,readSetting(L"Arguments").c_str());
        SendMessageW(enabled,BM_SETCHECK,readSetting(L"ReShade",L"1")==L"1"?BST_CHECKED:BST_UNCHECKED,0);
        SendMessageW(autoWait,BM_SETCHECK,readSetting(L"AutoWait",L"0")==L"1"?BST_CHECKED:BST_UNCHECKED,0);
        refreshShade();SetTimer(h,1,150,nullptr); return 0;
    }
    case WM_COMMAND:
        if(LOWORD(w)==Injector&&HIWORD(w)==EN_CHANGE){refreshShade();return 0;}
        switch(LOWORD(w)){
            case BrowseGame:browse(game);if(value(launch).empty())SetWindowTextW(launch,value(game).c_str());break;
            case BrowseLaunch:browse(launch);break;
            case BrowseInjector:browse(injector);refreshShade();break;
            case Start:begin();break;
            case AutoWait:changeAuto();break;
            case Enable:changeAuto();break;
            case Plugins:manageShade();break;
            case Download:downloadShade();break;
            case Source:ShellExecuteW(window,L"open",L"https://github.com/DuolaD/HoYoShade",nullptr,nullptr,SW_SHOWNORMAL);break;
            case Logs:{std::error_code ec;fs::create_directories(logFile.parent_path(),ec);openFolder(logFile.parent_path());break;}
        }return 0;
    case InstallProgress:{
        std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(l));show(*text);return 0;
    }
    case InstallFinished:{
        std::unique_ptr<shade::Result> r(reinterpret_cast<shade::Result*>(l));
        installing=false;controls(true);EnableWindow(start,TRUE);
        if(r->ok){
            auto p=fs::path(value(injector));
            if(!exe(p)||!regular(p.parent_path()/L"ReShade64.dll")){
                SetWindowTextW(injector,(localRoot()/L"inject.exe").c_str());
                saveSettings();
            }
        }
        refreshShade();show(r->detail);
        if(!r->ok)MessageBoxW(h,r->detail.c_str(),L"OpenHoYoShade",MB_OK|MB_ICONWARNING);
        return 0;
    }
    case WM_PAINT:{
        PAINTSTRUCT ps{};auto dc=BeginPaint(h,&ps);
        RECT r{};GetClientRect(h,&r);FillRect(dc,&r,bgBrush);
        drawCard(dc,24,68,552,248);drawCard(dc,24,330,552,288);
        HPEN pen=CreatePen(PS_SOLID,1,RGB(229,232,237));auto old=SelectObject(dc,pen);
        MoveToEx(dc,px(38),px(514),nullptr);LineTo(dc,px(562),px(514));
        SelectObject(dc,old);DeleteObject(pen);
        EndPaint(h,&ps);return 0;
    }
    case WM_CTLCOLORSTATIC:{
        auto dc=reinterpret_cast<HDC>(w);auto childWindow=reinterpret_cast<HWND>(l);
        RECT r{};GetWindowRect(childWindow,&r);MapWindowPoints(nullptr,h,reinterpret_cast<POINT*>(&r),2);
        bool card=(r.top>=px(68)&&r.top<px(316))||(r.top>=px(330)&&r.top<px(618));
        SetTextColor(dc,RGB(32,40,52));SetBkColor(dc,card?RGB(255,255,255):RGB(246,247,249));
        return reinterpret_cast<LRESULT>(card?cardBrush:bgBrush);
    }
    case WM_DRAWITEM:{
        auto d=reinterpret_cast<DRAWITEMSTRUCT*>(l);
        if(d->CtlID!=Start)break;
        auto dc=d->hDC;RECT r=d->rcItem;
        FillRect(dc,&r,bgBrush);
        bool disabled=(d->itemState&ODS_DISABLED)!=0,pressed=(d->itemState&ODS_SELECTED)!=0;
        HBRUSH brush=CreateSolidBrush(disabled?RGB(175,183,193):pressed?RGB(0,73,137):RGB(0,103,192));
        auto ob=SelectObject(dc,brush);auto op=SelectObject(dc,GetStockObject(NULL_PEN));
        RoundRect(dc,r.left,r.top,r.right,r.bottom,px(10),px(10));
        SelectObject(dc,op);SelectObject(dc,ob);DeleteObject(brush);
        SetBkMode(dc,TRANSPARENT);SetTextColor(dc,RGB(255,255,255));
        auto of=SelectObject(dc,sectionFont);auto t=value(start);
        DrawTextW(dc,t.c_str(),-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        SelectObject(dc,of);
        if(d->itemState&ODS_FOCUS){InflateRect(&r,-px(4),-px(4));DrawFocusRect(dc,&r);}
        return TRUE;
    }
    case WM_TIMER:tick();return 0;
    case WM_CLOSE:if(installing){show(L"正在安装框架，请等待操作完成。");return 0;}if(stage!=Stage::Idle&&stage!=Stage::Running)stopInjector(true);else stopInjector(false);
        saveSettings();DestroyWindow(h);return 0;
    case WM_DESTROY:KillTimer(h,1);for(auto f:{font,titleFont,sectionFont,smallFont})if(f)DeleteObject(f);if(bgBrush)DeleteObject(bgBrush);if(cardBrush)DeleteObject(cardBrush);PostQuitMessage(0);return 0;
    }return DefWindowProcW(h,msg,w,l);
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int){
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    dpi=GetDpiForSystem();if(!dpi)dpi=96;
    wchar_t module[32768]{};
    if(!GetModuleFileNameW(nullptr,module,32768))return 1;
    root=fs::path(module).parent_path();config=root/L"settings.ini";logFile=root/L"logs"/L"launcher.log";
    WNDCLASSW wc{};wc.lpfnWndProc=proc;wc.hInstance=instance;wc.lpszClassName=L"AzurPromiliaLauncher";
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.hbrBackground=(HBRUSH)(COLOR_BTNFACE+1);
    if(!RegisterClassW(&wc))return 1;
    DWORD style=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX;
    RECT r{0,0,px(600),px(756)};AdjustWindowRectExForDpi(&r,style,FALSE,0,dpi);
    auto h=CreateWindowW(wc.lpszClassName,L"蓝色星原启动工具",style,CW_USEDEFAULT,CW_USEDEFAULT,r.right-r.left,r.bottom-r.top,nullptr,nullptr,instance,nullptr);
    if(!h)return 1;
    ShowWindow(h,SW_SHOW);UpdateWindow(h);
    MSG m{};while(GetMessageW(&m,nullptr,0,0)>0){if(!IsDialogMessageW(h,&m)){TranslateMessage(&m);DispatchMessageW(&m);}}
    return (int)m.wParam;
}

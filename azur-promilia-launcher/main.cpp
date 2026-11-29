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

namespace fs = std::filesystem;
enum : int { Game=101, Launch, Injector, Args, Enable, BrowseGame, BrowseLaunch,
    BrowseInjector, Start, Plugins, Logs };
enum class Stage { Idle, Ready, Game, Running };
HWND window{}, game{}, launch{}, injector{}, args{}, enabled{}, start{}, status{};
HFONT font{};
fs::path root, config, logFile, gameLog;
HANDLE child{}, pipeRead{};
Stage stage=Stage::Idle;
ULONGLONG deadline{};
FILETIME oldLog{};
bool withShade{}, confirmed{};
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
           put(L"Injector",value(injector)) && put(L"Arguments",value(args)) &&
           put(L"ReShade",SendMessageW(enabled,BM_GETCHECK,0,0)==BST_CHECKED?L"1":L"0");
}
bool gameRunning() {
    HANDLE snap=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    if(snap==INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W e{}; e.dwSize=sizeof(e); bool found=false;
    if(Process32FirstW(snap,&e)) do {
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
    for(int id:{Game,Launch,Injector,Args,Enable,BrowseGame,BrowseLaunch,BrowseInjector})
        EnableWindow(GetDlgItem(window,id),available);
    SetWindowTextW(start,available?L"启动游戏":L"取消等待");
}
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
void beginGame() {
    fs::path p(value(launch));
    std::wstring effective;
    if(!effectiveArguments(p,effective)){reset(L"启动参数冲突，请检查 -start 参数。");return;}
    if(!startProgram(p,effective)){reset(L"启动失败，请检查启动程序路径。");return;}
    stage=Stage::Game;deadline=GetTickCount64()+300000;
    show(L"等待蓝色星原启动（如出现官方启动器，请点击开始游戏）");
}
void begin() {
    if(stage!=Stage::Idle){reset(L"已取消等待。",stage!=Stage::Running);return;}
    if(gameRunning()){show(L"蓝色星原已运行，请退出游戏后重试。");return;}
    fs::path gp(value(game)),lp(value(launch)),ip(value(injector));
    if(!exe(gp)||_wcsicmp(gp.filename().c_str(),L"AzurPromilia.exe")!=0){show(L"请选择 AzurPromilia.exe。");return;}
    if(lp.empty()){lp=gp;SetWindowTextW(launch,lp.c_str());}
    if(!exe(lp)){show(L"请选择有效的游戏启动程序。");return;}
    std::wstring effective;
    if(!effectiveArguments(lp,effective)){show(L"启动参数冲突，请检查 -start 参数。");return;}
    withShade=SendMessageW(enabled,BM_GETCHECK,0,0)==BST_CHECKED;
    if(withShade && (!exe(ip)||_wcsicmp(ip.filename().c_str(),L"inject.exe")!=0 ||
       !regular(ip.parent_path()/L"ReShade64.dll"))){show(L"请选择已有的 inject.exe，并检查同目录 ReShade64.dll。");return;}
    if(!saveSettings()){show(L"无法保存设置，请检查工具目录写权限。");return;}
    gameLog=gp.parent_path()/L"ReShade.log";oldLog=modified(gameLog);confirmed=false;
    controls(false);
    if(!withShade){beginGame();return;}
    if(!startInjector(ip)){reset(L"注入器启动失败，请检查日志。");return;}
    stage=Stage::Ready;deadline=GetTickCount64()+30000;show(L"等待注入器就绪…");
}
void tick() {
    if(stage==Stage::Idle)return;
    readOutput();
    if(stage==Stage::Ready){
        if(ready()){log(L"注入器已就绪");beginGame();}
        else if(!child||WaitForSingleObject(child,0)==WAIT_OBJECT_0||GetTickCount64()>=deadline){
            reset(L"注入器未就绪，启动已取消。请检查本地组件。");
        }
    }else if(stage==Stage::Game){
        if(gameRunning()){
            stage=Stage::Running;deadline=GetTickCount64()+30000;
            SetWindowTextW(start,L"停止监测");
            show(withShade?L"游戏运行中，等待 ReShade 初始化…":L"游戏运行中");
        }else if(GetTickCount64()>=deadline){reset(L"等待游戏启动超时。");}
    }else if(stage==Stage::Running){
        if(!gameRunning()){reset(L"游戏已退出。");return;}
        if(withShade&&!confirmed){
            if(freshLog()){confirmed=true;show(L"游戏运行中 · ReShade 已初始化");stopInjector(false);}
            else if(GetTickCount64()>=deadline){
                confirmed=true;show(L"游戏运行中 · 未检测到新的 ReShade 初始化日志");
                stopInjector(true);
            }
        }
    }
}
HWND control(wchar_t const* cls,wchar_t const* label,DWORD style,int x,int y,int w,int h,int id=0,DWORD ex=0) {
    auto c=CreateWindowExW(ex,cls,label,WS_CHILD|WS_VISIBLE|style,x,y,w,h,window,
        reinterpret_cast<HMENU>((INT_PTR)id),GetModuleHandleW(nullptr),nullptr);
    SendMessageW(c,WM_SETFONT,(WPARAM)font,TRUE);return c;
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
LRESULT CALLBACK proc(HWND h,UINT msg,WPARAM w,LPARAM l){
    switch(msg){
    case WM_CREATE:{
        window=h;
        font=CreateFontW(-16,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Microsoft YaHei UI");
        auto field=[&](wchar_t const* title,int y,int id,int browseId){
            control(L"STATIC",title,0,20,y,450,22);
            auto e=control(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,20,y+24,420,28,id,WS_EX_CLIENTEDGE);
            control(L"BUTTON",L"浏览",WS_TABSTOP,450,y+24,74,28,browseId);
            return e;
        };
        game=field(L"游戏程序",18,Game,BrowseGame);
        launch=field(L"启动程序（可选择官方启动器）",82,Launch,BrowseLaunch);
        injector=field(L"OpenHoYoShade 注入器",146,Injector,BrowseInjector);
        control(L"STATIC",L"额外启动参数（直启游戏自动添加必需参数）",0,20,210,504,22);
        args=control(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,20,234,504,28,Args,WS_EX_CLIENTEDGE);
        enabled=control(L"BUTTON",L"启用 ReShade 注入",WS_TABSTOP|BS_AUTOCHECKBOX,20,278,220,26,Enable);
        control(L"BUTTON",L"插件目录",WS_TABSTOP,345,278,85,28,Plugins);
        control(L"BUTTON",L"日志",WS_TABSTOP,439,278,85,28,Logs);
        start=control(L"BUTTON",L"启动游戏",WS_TABSTOP|BS_DEFPUSHBUTTON,20,320,504,42,Start);
        status=control(L"STATIC",L"等待启动",0,20,377,504,48);
        SetWindowTextW(game,readSetting(L"Game").c_str());
        SetWindowTextW(launch,readSetting(L"Launch").c_str());
        wchar_t appdata[32768]{};
        auto len=GetEnvironmentVariableW(L"LOCALAPPDATA",appdata,32768);
        fs::path fallback;
        if(len&&len<32768)fallback=fs::path(appdata)/L"DLSS5-HoYoShade"/L"AzurPromilia_Game"/L"inject.exe";
        SetWindowTextW(injector,readSetting(L"Injector",regular(fallback)?fallback.c_str():L"").c_str());
        SetWindowTextW(args,readSetting(L"Arguments").c_str());
        SendMessageW(enabled,BM_SETCHECK,readSetting(L"ReShade",L"1")==L"1"?BST_CHECKED:BST_UNCHECKED,0);
        SetTimer(h,1,150,nullptr); return 0;
    }
    case WM_COMMAND:
        switch(LOWORD(w)){
            case BrowseGame:browse(game);if(value(launch).empty())SetWindowTextW(launch,value(game).c_str());break;
            case BrowseLaunch:browse(launch);break;
            case BrowseInjector:browse(injector);break;
            case Start:begin();break;
            case Plugins:{auto p=fs::path(value(injector)).parent_path()/L"reshade-shaders"/L"Addons";openFolder(p);break;}
            case Logs:{std::error_code ec;fs::create_directories(logFile.parent_path(),ec);openFolder(logFile.parent_path());break;}
        }return 0;
    case WM_TIMER:tick();return 0;
    case WM_CLOSE:if(stage!=Stage::Idle&&stage!=Stage::Running)stopInjector(true);else stopInjector(false);
        saveSettings();DestroyWindow(h);return 0;
    case WM_DESTROY:KillTimer(h,1);if(font)DeleteObject(font);PostQuitMessage(0);return 0;
    }return DefWindowProcW(h,msg,w,l);
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int){
    wchar_t module[32768]{};
    if(!GetModuleFileNameW(nullptr,module,32768))return 1;
    root=fs::path(module).parent_path();config=root/L"settings.ini";logFile=root/L"logs"/L"launcher.log";
    WNDCLASSW wc{};wc.lpfnWndProc=proc;wc.hInstance=instance;wc.lpszClassName=L"AzurPromiliaLauncher";
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.hbrBackground=(HBRUSH)(COLOR_BTNFACE+1);
    if(!RegisterClassW(&wc))return 1;
    DWORD style=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX;
    RECT r{0,0,544,436};AdjustWindowRect(&r,style,FALSE);
    auto h=CreateWindowW(wc.lpszClassName,L"蓝色星原启动工具 v0.1.1",style,CW_USEDEFAULT,CW_USEDEFAULT,r.right-r.left,r.bottom-r.top,nullptr,nullptr,instance,nullptr);
    if(!h)return 1;
    ShowWindow(h,SW_SHOW);UpdateWindow(h);
    MSG m{};while(GetMessageW(&m,nullptr,0,0)>0){if(!IsDialogMessageW(h,&m)){TranslateMessage(&m);DispatchMessageW(&m);}}
    return (int)m.wParam;
}

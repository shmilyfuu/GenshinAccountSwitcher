#include "pch.h"
#include "Session.h"
#include "component.h"
#include <fstream>
#include <algorithm>
namespace gas {
void Session::show(std::wstring const& s){if(status!=s){status=s;Log(root,profile,s);}}
bool Session::gameRunning(){return TargetRunning(profile.game,false);}
void Session::stop(){reset(L"等待操作");paused=true;}
FILETIME modified(fs::path const& p) {
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if(GetFileAttributesExW(p.c_str(),GetFileExInfoStandard,&d)) return d.ftLastWriteTime;
    return {};
}
bool Session::freshLog() {
    auto ft=modified(gameLog);
    if(CompareFileTime(&ft,&oldLog)<=0) return false;
    std::ifstream f(gameLog,std::ios::binary);
    std::string b(65536,'\0'); f.read(b.data(),b.size()); b.resize((size_t)f.gcount());
    return b.find(winrt::to_string(winrt::hstring(fs::path(profile.game).filename().wstring())))!=std::string::npos &&
           b.find("Initialized.")!=std::string::npos;
}
void Session::stopInjector(bool terminate) {
    if(child){readOutput();if(terminate && WaitForSingleObject(child,0)==WAIT_TIMEOUT){TerminateProcess(child,ERROR_CANCELLED);WaitForSingleObject(child,1000);readOutput();}
        DWORD code{};if(GetExitCodeProcess(child,&code))Log(root,profile,L"注入器退出状态："+std::to_wstring(code));
        CloseHandle(child); child=nullptr;}
    if(pipeRead){CloseHandle(pipeRead);pipeRead=nullptr;}
}


void Session::reset(std::wstring const& s,bool terminate) {
    stopInjector(terminate); stage=Stage::Idle;  show(s);
}
bool Session::startProgram(fs::path const& p,std::wstring const& arguments) {
    auto cmd=L"\""+p.wstring()+L"\"";
    if(!arguments.empty()) cmd+=L" "+arguments;
    STARTUPINFOW si{};si.cb=sizeof(si); PROCESS_INFORMATION pi{};
    auto cwd=p.parent_path();
    if(!CreateProcessW(p.c_str(),cmd.data(),nullptr,nullptr,FALSE,0,nullptr,cwd.c_str(),&si,&pi)){
        show(L"启动程序失败，Win32="+std::to_wstring(GetLastError()));return false;
    }
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess); return true;
}
bool Session::startInjector(fs::path const& p) {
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
    auto cmd=L"\""+p.wstring()+L"\" \""+fs::path(profile.game).filename().wstring()+L"\"";
    auto cwd=p.parent_path();
    BOOL ok=CreateProcessW(p.c_str(),cmd.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,cwd.c_str(),&si,&pi);
    DWORD error=ok?0:GetLastError();
    CloseHandle(write); CloseHandle(input);
    if(!ok){show(L"启动注入器失败，Win32="+std::to_wstring(error));stopInjector(false);return false;}
    CloseHandle(pi.hThread);child=pi.hProcess;output.clear();return true;
}
void Session::readOutput() {
    if(!pipeRead)return;
    DWORD avail=0,got=0;char b[4096];
    // Bound the work per timer tick so a noisy child cannot freeze the UI.
    for(int i=0;i<16 && PeekNamedPipe(pipeRead,nullptr,0,nullptr,&avail,nullptr) && avail;i++){
        if(!ReadFile(pipeRead,b,std::min<DWORD>(avail,sizeof(b)),&got,nullptr)||!got)break;
        output.append(b,got);
        try{auto dir=Data(root)/L"logs";fs::create_directories(dir);auto path=dir/(profile.id+L".injector.log");RotateLog(path);std::ofstream raw(path,std::ios::binary|std::ios::app);raw.write(b,got);}catch(...){}
    }
    if(output.size()>65536)output.erase(0,output.size()-65536);
}
bool Session::ready() {
    if(output.find("HOYOSHADE_READY:9999")!=std::string::npos)return true;
    // HoYoShade builds can emit either UTF-8 or CP936 console text.
    for(UINT cp:{static_cast<UINT>(CP_UTF8),936u}){
        int n=MultiByteToWideChar(cp,0,output.data(),(int)output.size(),nullptr,0);
        if(n<=0)continue;
        std::wstring s(n,L'\0');
        MultiByteToWideChar(cp,0,output.data(),(int)output.size(),s.data(),n);
        if(s.find(L"正在等待")!=std::wstring::npos && s.find(fs::path(profile.game).filename().wstring())!=std::wstring::npos)return true;
    }
    return false;
}
void Session::pauseAuto(std::wstring const& reason,bool terminate) {
    paused=true;reset(reason,terminate);
}

bool validInjector(fs::path const& ip){std::error_code ec;return ValidExe(ip)&&SameName(ip.filename().wstring(),L"inject.exe")&&fs::is_regular_file(ip.parent_path()/L"ReShade64.dll",ec);}
bool Session::launchConfig(fs::path& p,std::wstring& effective){
 if(!ValidExe(profile.game)){show(L"请选择有效的游戏程序。");return false;}
 p=profile.launch.empty()?fs::path(profile.game):fs::path(profile.launch);
 if(!ValidExe(p)){show(L"请选择有效的启动程序。");return false;}
 effective=profile.args;return true;
}
void Session::observeGame(bool injected){
    withShade=injected;
    stage=Stage::Running;deadline=GetTickCount64()+30000;
    confirmed=false;
    
    show(injected?L"游戏运行中，等待 ReShade 初始化…":L"游戏运行中 · 下次启动前进入等待");
}
void Session::beginGame() {
    if(TargetRunning(profile.game)){observeGame(stage==Stage::Armed);return;}
    fs::path p;std::wstring effective;
    if(!launchConfig(p,effective)){pauseAuto(status);return;}
    if(!startProgram(p,effective)){pauseAuto(L"启动失败，请检查启动程序路径。");return;}
    stage=Stage::Game;deadline=GetTickCount64()+300000;
    
    show(L"等待游戏启动（如出现官方启动器，请点击开始游戏）");
}
bool Session::arm(bool launchAfterReady) {
    if(profile.frameworkName.empty()&&!gameRunning()){try{auto migrated=profile;SaveProfile(root,migrated);profile=std::move(migrated);}catch(...){pauseAuto(L"框架目录迁移失败，请检查日志。");return false;}}
    auto gp=fs::path(profile.game),ip=Injector(root,profile);
    if(conflict&&conflict(*this)){show(L"目标进程或框架正在由其他配置使用");return false;}
 if(!ValidExe(gp)){pauseAuto(L"请选择有效的游戏程序。");return false;}
    if(!validInjector(ip)||!shade::missing(ip.parent_path()).empty()){pauseAuto(L"OpenHoYoShade 框架不完整，请下载或修复。");return false;}
    // Upstream Beta.9 checks for existing processes on startup and terminates them.
    // Do not invoke it for a running game. A separately launched game can still race startup.
    if(gameRunning()){observeGame(false);return false;}
    
    try{Log(root,profile,L"当前框架："+ip.wstring());Log(root,profile,PrepareIni(root,profile));}catch(std::exception const& e){pauseAuto(L"ReShade.ini 检查失败："+std::wstring(winrt::to_hstring(e.what()).c_str()));return false;}catch(...){pauseAuto(L"ReShade.ini 检查失败");return false;}
    gameLog=gp.parent_path()/L"ReShade.log";oldLog=modified(gameLog);
    confirmed=false;withShade=true;launchOnReady=launchAfterReady;
    
    if(TargetRunning(profile.game)){observeGame(false);return false;}
    if(!startInjector(ip)){pauseAuto(L"注入器启动失败，请检查日志。");return false;}
    stage=Stage::Ready;deadline=GetTickCount64()+30000;show(L"等待注入器就绪…");
    return true;
}
void Session::begin() {
    
    if(stage==Stage::Running)return;
 if(stage==Stage::Idle&&conflict&&conflict(*this)){show(L"目标进程或框架正在由其他配置使用");return;}
    if(stage==Stage::Armed){
        if(gameRunning()){observeGame(true);return;}
        if(!child||WaitForSingleObject(child,0)!=WAIT_TIMEOUT){pauseAuto(L"注入器已退出，请重新启动。");return;}
        beginGame();return;
    }
    if(stage!=Stage::Idle){pauseAuto(L"已取消等待；可重新启用自动等待。");return;}
    if(gameRunning()){if(wantsAuto())observeGame(false);else show(L"游戏已运行，请退出游戏后重试。");return;}
    fs::path p;std::wstring effective;
    if(!launchConfig(p,effective))return;
    paused=false;
    withShade=profile.shade;
    if(withShade){arm(true);return;}
    
    beginGame();
}
void Session::tick() {
    
    if(stage==Stage::Idle){
        if(!wantsAuto()||paused||GetTickCount64()<idleAfter)return;
 if(conflict&&conflict(*this)){show(L"目标进程或框架正在由其他配置使用");return;}
        if(gameRunning()){observeGame(false);return;}
        arm(false);return;
    }
    readOutput();
    if(stage==Stage::Ready){
        if(ready()){
            show(L"注入器已就绪");
            if(gameRunning()){observeGame(true);return;}
            stage=Stage::Armed;
            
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
        if(GetTickCount64()>=deadline){
            if(wantsAuto()&&withShade&&child&&WaitForSingleObject(child,0)==WAIT_TIMEOUT){
                stage=Stage::Armed;launchOnReady=false;show(L"启动等待超时 · 已恢复自动等待");
            }else pauseAuto(L"等待游戏启动超时。");
        }
    }else if(stage==Stage::Running){
        if(!gameRunning()){
            stopInjector(true);stage=Stage::Idle;
            idleAfter=GetTickCount64()+500;
            show(wantsAuto()&&!paused?L"游戏已退出，准备恢复等待":L"游戏已退出。");return;
        }
        if(child&&WaitForSingleObject(child,0)==WAIT_OBJECT_0)stopInjector(false);
        if(withShade&&!confirmed){
            if(freshLog()){confirmed=true;show(L"游戏运行中 · ReShade 已初始化");}
            else if(GetTickCount64()>=deadline){
                confirmed=true;show(L"游戏运行中 · 未检测到新的 ReShade 初始化日志");
                stopInjector(true);
            }
        }
    }
}
void Session::changeAuto(){
    paused=false;idleAfter=0;
    if(!wantsAuto()&&(stage==Stage::Armed||(stage==Stage::Ready&&!launchOnReady))){
        reset(L"自动等待已关闭。");
    }
    
}

}

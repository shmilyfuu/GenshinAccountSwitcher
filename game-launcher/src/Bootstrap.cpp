#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <string>
#include <cwchar>
#include <filesystem>
#include <stdexcept>

namespace fs=std::filesystem;
namespace {
    void CheckPath(fs::path const& path){
        const auto attr=GetFileAttributesW(path.c_str());
        if(attr!=INVALID_FILE_ATTRIBUTES&&(attr&FILE_ATTRIBUTE_REPARSE_POINT))
            throw std::runtime_error("update-reparse-path");
    }
    void MovePath(fs::path const& from,fs::path const& to){
        CheckPath(from);CheckPath(to);
        const DWORD flags=fs::is_directory(from)?0:MOVEFILE_WRITE_THROUGH;
        for(unsigned attempt=0;attempt<21;++attempt){
            if(MoveFileExW(from.c_str(),to.c_str(),flags))return;
            const auto error=GetLastError();
            if(attempt==20||(error!=ERROR_ACCESS_DENIED&&error!=ERROR_SHARING_VIOLATION&&error!=ERROR_LOCK_VIOLATION&&error!=ERROR_USER_MAPPED_FILE))
                throw std::runtime_error("update-recovery-move: "+std::to_string(error));
            Sleep(500);
        }
    }
    void CompleteRecovery(fs::path const& stage){
        auto marker=stage/L"complete",temporary=stage/L"complete.tmp";
        CheckPath(marker);CheckPath(temporary);
        HANDLE file=CreateFileW(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(file==INVALID_HANDLE_VALUE)throw std::runtime_error("update-recovery-journal");
        DWORD written{};const char data[]="ok";
        const bool ok=WriteFile(file,data,2,&written,nullptr)&&written==2&&FlushFileBuffers(file);
        CloseHandle(file);
        if(!ok||!MoveFileExW(temporary.c_str(),marker.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("update-recovery-journal");
    }
    void RecoverStage(fs::path const& root,fs::path const& stage){
        CheckPath(stage);CheckPath(stage/L"installing");CheckPath(stage/L"complete");
        if(!fs::is_regular_file(stage/L"installing")||fs::is_regular_file(stage/L"complete"))return;
        auto lockPath=stage/L"transaction.lock";CheckPath(lockPath);
        HANDLE lock=CreateFileW(lockPath.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(lock==INVALID_HANDLE_VALUE)throw std::runtime_error("update-in-progress");
        struct Lock{HANDLE value;~Lock(){CloseHandle(value);}} guard{lock};
        if(fs::is_regular_file(stage/L"complete"))return;
        auto app=root/L"app",backup=stage/L"backup",oldApp=backup/L"app",interrupted=stage/L"interrupted-app";
        CheckPath(app);CheckPath(backup);CheckPath(oldApp);CheckPath(interrupted);
        if(fs::is_directory(oldApp)){
            if(!fs::is_regular_file(oldApp/L"GameLauncher.exe"))throw std::runtime_error("update-recovery-backup");
            if(fs::exists(app)){
                if(fs::exists(interrupted))throw std::runtime_error("update-recovery-conflict");
                MovePath(app,interrupted);
            }
            MovePath(oldApp,app);
        }
        if(!fs::is_regular_file(app/L"GameLauncher.exe"))throw std::runtime_error("update-recovery-runtime");
        CompleteRecovery(stage);
    }
    void RecoverUpdates(fs::path const& root){
        for(auto const& dir:{root,root/L"data"/L"updates"}){
            CheckPath(dir);
            if(!fs::is_directory(dir))continue;
            for(auto const& e:fs::directory_iterator(dir)){
                if(!e.path().filename().wstring().starts_with(L".app-update-"))continue;
                CheckPath(e.path());
                if(e.is_directory())RecoverStage(root,e.path());
            }
        }
    }
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR arguments, int)
{
    std::wstring module(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
    if (!length || length >= module.size()) return 1;
    module.resize(length);
    const auto root = module.substr(0, module.find_last_of(L"\\/"));
    try{RecoverUpdates(fs::path(root));}
    catch(...){
        MessageBoxW(nullptr,L"正在安装更新，或检测到未完成的更新且自动恢复失败。请关闭安装窗口后重试，并保留 data\\updates 中的备份文件。",L"游戏启动管理器",MB_OK|MB_ICONERROR);
        return 1;
    }
    const auto executable = root + L"\\app\\GameLauncher.exe";
    std::wstring command = L"\"" + executable + L"\"";
    if (arguments && *arguments) { command += L" "; command += arguments; }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, root.c_str(), &startup, &process))
    {
        const auto error = GetLastError();
        const auto message = L"无法启动游戏启动管理器。请检查 app 目录是否完整。\n错误代码：" + std::to_wstring(error);
        MessageBoxW(nullptr, message.c_str(), L"游戏启动管理器", MB_OK | MB_ICONERROR);
        return static_cast<int>(error);
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return 0;
}

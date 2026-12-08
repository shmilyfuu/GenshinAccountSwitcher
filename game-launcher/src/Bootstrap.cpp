#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <string>
#include <cwchar>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR arguments, int)
{
    std::wstring module(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
    if (!length || length >= module.size()) return 1;
    module.resize(length);
    const auto root = module.substr(0, module.find_last_of(L"\\/"));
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

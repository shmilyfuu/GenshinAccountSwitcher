#pragma once
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <windows.h>

namespace gas::updates
{
    enum class Kind { Manager, Fps, Shade };

    struct Package
    {
        Kind kind{ Kind::Manager };
        std::wstring tag, name, url, checksumUrl, digest;
        bool mirror{ false };
    };

    // A negative fraction denotes an indeterminate operation.
    using Progress = std::function<void(std::wstring const&, double)>;
    int CompareVersions(std::wstring const& left, std::wstring const& right);
    std::optional<Package> FindPackage(Kind kind, std::wstring const& exactTag = {}, bool allowTest = false, Progress const& progress = {});
    std::wstring Sha256(std::filesystem::path const& file);
    void DownloadVerified(Package const& package, std::filesystem::path const& archive,
                          Progress const& progress, std::wstring const& requiredHash = {});
    void Extract(std::filesystem::path const& archive, std::filesystem::path const& output, Progress const& progress);
    void RejectReparsePath(std::filesystem::path const& path);
    bool PrepareManagerUpdate(Package const& package, std::filesystem::path const& root,
                              DWORD fpsPid, Progress const& progress);
    bool IsApplyInvocation();
    void RunApplyWindow(winrt::Microsoft::UI::Xaml::Window& window);
}

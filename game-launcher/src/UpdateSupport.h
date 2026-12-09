#pragma once
#include <filesystem>
#include <atomic>
#include <stdexcept>
#include <functional>
#include <optional>
#include <string>
#include <windows.h>
#include "LauncherCore.h"

namespace gas::updates
{
    enum class Kind { Manager, Fps, Shade };

    struct Package
    {
        Kind kind{ Kind::Manager };
        std::wstring tag, name, url, checksumUrl, digest;
        UpdateSource source{ UpdateSource::GitHub };
    };

    // A negative fraction denotes an indeterminate operation.
    using Progress = std::function<void(std::wstring const&, double)>;
    struct DownloadCancelled : std::runtime_error
    {
        DownloadCancelled() : std::runtime_error("download-cancelled") {}
    };

    class DownloadControl
    {
        std::atomic<int> state{0}; // 0: cancellable, 1: cancelled, 2: installing
    public:
        bool CanCancel() const noexcept { return state.load() == 0; }
        bool Cancelled() const noexcept { return state.load() == 1; }
        bool Cancel() noexcept { int expected=0; return state.compare_exchange_strong(expected,1); }
        void Check() const { if(Cancelled())throw DownloadCancelled{}; }
        void Seal()
        {
            int expected=0;
            if(!state.compare_exchange_strong(expected,2)) Check();
        }
    };

    void CleanupFinishedUpdates(std::filesystem::path const& root) noexcept;
    void CleanupManagerDownloads(std::filesystem::path const& root) noexcept;
    void CleanupLegacyFiles(std::filesystem::path const& root) noexcept;
    std::filesystem::path UpdateWorkDirectory(std::filesystem::path const& root);
    void RemoveFinishedStage(std::filesystem::path const& stage) noexcept;
    int CompareVersions(std::wstring const& left, std::wstring const& right);
    std::optional<Package> FindPackage(Kind kind, std::wstring const& exactTag = {}, bool allowTest = false, Progress const& progress = {},
                                       UpdateSource source = UpdateSource::GitHub, DownloadControl* control = nullptr);
    std::wstring PackageDigest(Package const&, DownloadControl* control = nullptr);
    std::wstring Sha256(std::filesystem::path const& file);
    void DownloadVerified(Package const& package, std::filesystem::path const& archive,
                          Progress const& progress, std::wstring const& requiredHash = {}, DownloadControl* control = nullptr);
    void Extract(std::filesystem::path const& archive, std::filesystem::path const& output, Progress const& progress);
    void RejectReparsePath(std::filesystem::path const& path);
    bool PrepareManagerUpdate(Package const& package, std::filesystem::path const& root,
                              DWORD fpsPid, Progress const& progress, DownloadControl* control = nullptr);
    bool IsApplyInvocation();
    void RunApplyWindow(winrt::Microsoft::UI::Xaml::Window& window);
}

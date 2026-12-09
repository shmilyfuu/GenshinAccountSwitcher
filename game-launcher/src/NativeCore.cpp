#include "pch.h"
#include "NativeCore.h"

#include <wincrypt.h>
#include <tlhelp32.h>
#include <shellapi.h>
#include <fstream>
#include <algorithm>
#include <array>
#include <cwctype>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <winver.h>
#include <urlmon.h>
#include <sstream>
#include <atomic>
#include <memory>
#include <thread>

#pragma comment(lib, "Crypt32.lib")
#pragma comment(lib, "Advapi32.lib")
#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "Ole32.lib")
#pragma comment(lib, "Version.lib")
#pragma comment(lib, "Urlmon.lib")

namespace fs = std::filesystem;

namespace
{
    constexpr wchar_t kRegistryPath[] = L"Software\\miHoYo\\原神";
    constexpr wchar_t kAdlName[] = L"MIHOYOSDK_ADL_PROD_CN_h3123967166";
    constexpr wchar_t kLastUidName[] = L"__LastUid___h2153286551";
    constexpr wchar_t kGeneralDataName[] = L"GENERAL_DATA_h2389025596";
    constexpr wchar_t kHypRegistryPath[] = L"Software\\miHoYo\\HYP\\1_1\\hk4e_cn";
    constexpr wchar_t kGameInstallPathName[] = L"GameInstallPath";
    constexpr char kCredentialMagic[] = "GASCRED1";
    constexpr char kRecoveryMagic[] = "GASREC01";
    constexpr char kEntropy[] = "GenshinAccountSwitcher.v1";
    constexpr std::size_t kMaxBlobBytes = 16u * 1024u * 1024u;

    struct RegKey
    {
        HKEY key{};
        ~RegKey() { if (key) RegCloseKey(key); }
        RegKey(RegKey const&) = delete;
        RegKey& operator=(RegKey const&) = delete;
        RegKey() = default;
    };

    std::runtime_error Win32Error(char const* where, LONG code = static_cast<LONG>(GetLastError()))
    {
        return std::runtime_error(std::string(where) + ":" + std::to_string(code));
    }

    gas::RegistryValueBlob ReadBinaryValue(HKEY key, wchar_t const* name)
    {
        DWORD type{};
        DWORD size{};
        LONG result = RegQueryValueExW(key, name, nullptr, &type, nullptr, &size);
        if (result == ERROR_FILE_NOT_FOUND)
        {
            return gas::RegistryValueBlob::Missing();
        }
        if (result != ERROR_SUCCESS)
        {
            throw Win32Error("RegQueryValueExW", result);
        }
        if (type != REG_BINARY)
        {
            throw std::runtime_error("registry-value-not-binary");
        }

        std::vector<unsigned char> data(size);
        if (size != 0)
        {
            DWORD actual = size;
            result = RegQueryValueExW(key, name, nullptr, &type, data.data(), &actual);
            if (result != ERROR_SUCCESS)
            {
                throw Win32Error("RegQueryValueExW-data", result);
            }
            data.resize(actual);
        }
        return gas::RegistryValueBlob::Present(std::move(data));
    }

    std::wstring ReadStringValue(HKEY root, wchar_t const* subKey, wchar_t const* name)
    {
        RegKey key;
        LONG result = RegOpenKeyExW(root, subKey, 0, KEY_QUERY_VALUE, &key.key);
        if (result != ERROR_SUCCESS)
        {
            return {};
        }

        DWORD type{};
        DWORD bytes{};
        result = RegQueryValueExW(key.key, name, nullptr, &type, nullptr, &bytes);
        if (result != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) || bytes < sizeof(wchar_t))
        {
            return {};
        }

        std::wstring value(bytes / sizeof(wchar_t), L'\0');
        result = RegQueryValueExW(key.key, name, nullptr, &type, reinterpret_cast<BYTE*>(value.data()), &bytes);
        if (result != ERROR_SUCCESS)
        {
            return {};
        }
        while (!value.empty() && value.back() == L'\0') value.pop_back();
        return value;
    }

    void AppendInt32(std::vector<unsigned char>& out, std::int32_t value)
    {
        for (int i = 0; i < 4; ++i)
        {
            out.push_back(static_cast<unsigned char>((static_cast<std::uint32_t>(value) >> (i * 8)) & 0xffu));
        }
    }

    std::int32_t ReadInt32(std::vector<unsigned char> const& in, std::size_t& offset)
    {
        if (offset + 4 > in.size()) throw std::runtime_error("payload-truncated-int32");
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i)
        {
            value |= static_cast<std::uint32_t>(in[offset++]) << (i * 8);
        }
        return static_cast<std::int32_t>(value);
    }

    void AppendBlob(std::vector<unsigned char>& out, gas::RegistryValueBlob const& blob)
    {
        out.push_back(blob.exists ? 1u : 0u);
        if (!blob.exists) return;
        if (blob.data.size() > kMaxBlobBytes) throw std::runtime_error("payload-too-large");
        AppendInt32(out, static_cast<std::int32_t>(blob.data.size()));
        out.insert(out.end(), blob.data.begin(), blob.data.end());
    }

    gas::RegistryValueBlob ReadBlob(std::vector<unsigned char> const& in, std::size_t& offset)
    {
        if (offset >= in.size()) throw std::runtime_error("payload-truncated-bool");
        bool exists = in[offset++] != 0;
        if (!exists) return gas::RegistryValueBlob::Missing();

        auto length = ReadInt32(in, offset);
        if (length < 0 || static_cast<std::size_t>(length) > kMaxBlobBytes || offset + static_cast<std::size_t>(length) > in.size())
        {
            throw std::runtime_error("payload-invalid-length");
        }
        std::vector<unsigned char> data(in.begin() + static_cast<std::ptrdiff_t>(offset), in.begin() + static_cast<std::ptrdiff_t>(offset + length));
        offset += static_cast<std::size_t>(length);
        return gas::RegistryValueBlob::Present(std::move(data));
    }

    constexpr wchar_t const* kShadeDirectories[] = {
        L"InjectResource", L"LauncherResource", L"reshade-shaders", L"Presets"
    };

    // Match the upstream injector's required resource layout.
    std::wstring ShadeMissingFiles(fs::path const& root)
    {
        std::wstring missing;
        const auto append=[&](wchar_t const* item)
        {
            if (!missing.empty()) missing += L"\n";
            missing += item;
        };
        for (auto item : {L"inject.exe", L"ReShade64.dll",
            L"LauncherResource\\INIBuild.exe", L"LauncherResource\\AddonWhitelist.txt",
            L"InjectResource\\Fonts\\MiSans-Bold.ttf"})
        {
            std::error_code ec;
            if (!fs::is_regular_file(root / item, ec) || ec) append(item);
        }
        for (auto item : kShadeDirectories)
        {
            std::error_code ec;
            if (!fs::is_directory(root / item, ec) || ec) append(item);
        }
        return missing;
    }

    bool EqualNoCase(std::wstring const& a, std::wstring const& b)
    {
        return _wcsicmp(a.c_str(), b.c_str()) == 0;
    }
}

namespace gas
{
    RegistryValueBlob RegistryValueBlob::Missing()
    {
        return {};
    }

    RegistryValueBlob RegistryValueBlob::Present(std::vector<unsigned char> value)
    {
        RegistryValueBlob result;
        result.exists = true;
        result.data = std::move(value);
        return result;
    }

    bool RegistryValueBlob::ContentEquals(RegistryValueBlob const& other) const noexcept
    {
        return exists == other.exists && (!exists || data == other.data);
    }

    OperationResult OperationResult::Ok(std::wstring message)
    {
        return { true, std::move(message) };
    }

    OperationResult OperationResult::Fail(std::wstring message)
    {
        return { false, std::move(message) };
    }

    AppCore::AppCore()
    {
        m_baseDirectory = gas::Root();
        m_dataDirectory = m_baseDirectory / L"data";
        m_accountsDirectory = m_dataDirectory / L"accounts";
        m_recoveryDirectory = m_dataDirectory / L"recovery";
        m_logsDirectory = m_dataDirectory / L"logs";
        m_accountsFile = m_dataDirectory / L"accounts.json";
        m_settingsFile = m_dataDirectory / L"settings.json";
        m_recoveryFile = m_recoveryDirectory / L"LastRegistrySnapshot.dat";
        m_logFile = m_logsDirectory / L"app.log";
    }

    void AppCore::Initialize()
    {
        EnsureWritableDirectories();
        updates::CleanupFinishedUpdates(m_baseDirectory);
        try
        {
            auto tools=m_baseDirectory/L"tools"/L"diagnostics";
            for(auto name:{L"collect-diagnostics.cmd",L"collect-diagnostics.ps1"})
            {
                auto old=m_baseDirectory/name;
                if(!fs::is_regular_file(old))continue;
                updates::RejectReparsePath(old);updates::RejectReparsePath(tools);
                auto destination=tools/name;
                if(fs::exists(destination))destination=tools/L"legacy"/name;
                if(!fs::exists(destination)){fs::create_directories(destination.parent_path());fs::rename(old,destination);}
            }
            auto old=m_baseDirectory/L"checksums.sha256",current=FpsPackages(m_baseDirectory)/L"checksums.sha256";
            if(fs::is_regular_file(old))
            {
                updates::RejectReparsePath(old);updates::RejectReparsePath(current);
                if(fs::is_regular_file(current))fs::remove(old);
                else {fs::create_directories(current.parent_path());fs::rename(old,current);}
            }
        }
        catch(...) {Log(L"Directory",L"Layout migration deferred");}
        LoadAccounts();
        Log(L"Initialize", L"Success");
    }

    void AppCore::EnsureWritableDirectories()
    {
        std::error_code ec;
        fs::create_directories(m_accountsDirectory, ec);
        if (ec) throw std::runtime_error("create-accounts-directory");
        fs::create_directories(m_recoveryDirectory, ec);
        if (ec) throw std::runtime_error("create-recovery-directory");
        fs::create_directories(m_logsDirectory, ec);
        if (ec) throw std::runtime_error("create-logs-directory");

        auto testPath = m_dataDirectory / (L".write-test-" + std::to_wstring(GetCurrentProcessId()));
        HANDLE file = CreateFileW(testPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
        if (file == INVALID_HANDLE_VALUE) throw Win32Error("data-directory-not-writable");
        CloseHandle(file);
        DeleteFileW(testPath.c_str());
    }

    void AppCore::ReloadAccounts()
    {
        LoadAccounts();
    }

    std::optional<POINT> AppCore::LoadWindowPosition() const noexcept
    {
        try
        {
            auto obj = winrt::Windows::Data::Json::JsonObject::Parse(
                winrt::hstring(ReadTextUtf8(m_dataDirectory / L"window-position.json")));
            const auto x = obj.GetNamedNumber(L"x");
            const auto y = obj.GetNamedNumber(L"y");
            if (!(x >= -1000000 && x <= 1000000 && y >= -1000000 && y <= 1000000))
                return std::nullopt;
            return POINT{ static_cast<LONG>(x), static_cast<LONG>(y) };
        }
        catch (...) { return std::nullopt; }
    }

    void AppCore::SaveWindowPosition(POINT position) const noexcept
    {
        try
        {
            using namespace winrt::Windows::Data::Json;
            JsonObject obj;
            obj.Insert(L"x", JsonValue::CreateNumberValue(position.x));
            obj.Insert(L"y", JsonValue::CreateNumberValue(position.y));
            AtomicWriteTextUtf8(m_dataDirectory / L"window-position.json", obj.Stringify().c_str());
        }
        catch (...) {}
    }

    bool AppCore::RecoveryExists() const
    {
        std::error_code ec;
        return fs::exists(m_recoveryFile, ec) && !ec;
    }

    RegistrySnapshot AppCore::ReadRegistrySnapshot() const
    {
        RegKey key;
        LONG result = RegOpenKeyExW(HKEY_CURRENT_USER, kRegistryPath, 0, KEY_QUERY_VALUE, &key.key);
        if (result == ERROR_FILE_NOT_FOUND)
        {
            return {};
        }
        if (result != ERROR_SUCCESS) throw Win32Error("RegOpenKeyExW", result);

        RegistrySnapshot snapshot;
        snapshot.adl = ReadBinaryValue(key.key, kAdlName);
        snapshot.lastUid = ReadBinaryValue(key.key, kLastUidName);
        snapshot.generalData = ReadBinaryValue(key.key, kGeneralDataName);
        return snapshot;
    }

    void AppCore::WriteRegistryValue(wchar_t const* name, RegistryValueBlob const& value) const
    {
        RegKey key;
        DWORD disposition{};
        LONG result = RegCreateKeyExW(HKEY_CURRENT_USER, kRegistryPath, 0, nullptr, 0, KEY_SET_VALUE | KEY_QUERY_VALUE, nullptr, &key.key, &disposition);
        if (result != ERROR_SUCCESS) throw Win32Error("RegCreateKeyExW", result);

        if (!value.exists)
        {
            result = RegDeleteValueW(key.key, name);
            if (result != ERROR_SUCCESS && result != ERROR_FILE_NOT_FOUND) throw Win32Error("RegDeleteValueW", result);
        }
        else
        {
            DWORD size = static_cast<DWORD>(value.data.size());
            BYTE const* ptr = size ? value.data.data() : nullptr;
            result = RegSetValueExW(key.key, name, 0, REG_BINARY, ptr, size);
            if (result != ERROR_SUCCESS) throw Win32Error("RegSetValueExW", result);
        }
        RegFlushKey(key.key);
    }

    std::wstring AppCore::ParseUid(RegistryValueBlob const& blob)
    {
        if (!blob.exists || blob.data.empty()) return {};
        std::string text(blob.data.begin(), blob.data.end());
        while (!text.empty())
        {
            unsigned char c = static_cast<unsigned char>(text.back());
            if (c == 0 || c == ' ' || c == '\r' || c == '\n' || c == '\t') text.pop_back();
            else break;
        }
        if (text.empty()) return {};
        if (!std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; })) return {};
        return std::wstring(text.begin(), text.end());
    }

    bool AppCore::IsNumericUid(std::wstring const& uid)
    {
        return uid.size() >= 6 && uid.size() <= 12 && std::all_of(uid.begin(), uid.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
    }

    CurrentProbe AppCore::ProbeCurrent(bool reuseMatch)
    {
        CurrentProbe probe;
        probe.snapshot = ReadRegistrySnapshot();
        probe.uid = ParseUid(probe.snapshot.lastUid);
        if(!IsNumericUid(probe.uid))probe.uid.clear();
        const auto now=GetTickCount64();
        if(reuseMatch&&m_cachedProbe&&now-m_cachedProbeAt<30000&&
           probe.snapshot.adl.ContentEquals(m_cachedProbe->snapshot.adl)&&
           probe.snapshot.lastUid.ContentEquals(m_cachedProbe->snapshot.lastUid)){
            probe.exactAccountIndex=m_cachedProbe->exactAccountIndex;
            probe.ambiguousCredential=m_cachedProbe->ambiguousCredential;
            probe.uidMatches=m_cachedProbe->uidMatches;
            return probe;
        }
        int conflicting=-1;
        std::vector<int> exact;
        for(std::size_t i=0;i<m_accounts.size();++i){
            auto const& account=m_accounts[i];
            if(!probe.uid.empty()&&account.uid==probe.uid)probe.uidMatches.push_back(static_cast<int>(i));
            if(!probe.snapshot.adl.exists)continue;
            try{
                auto credential=LoadCredential(account.id);
                if(!credential.adl.ContentEquals(probe.snapshot.adl))continue;
                if((!probe.uid.empty()&&account.uid==probe.uid)||
                   (probe.uid.empty()&&credential.lastUid.ContentEquals(probe.snapshot.lastUid)))
                    exact.push_back(static_cast<int>(i));
                else if(!probe.uid.empty())conflicting=static_cast<int>(i);
            }catch(...){Log(L"ReadCredentialForCurrentDetection",L"Failed",&account.id);}
        }
        if(exact.size()==1)probe.exactAccountIndex=exact.front();
        else if(exact.size()>1)probe.ambiguousCredential=true;
        else probe.exactAccountIndex=conflicting;
        m_cachedProbe=probe;m_cachedProbeAt=now;
        return probe;
    }

    CurrentState AppCore::DetectCurrentState()
    {
        CurrentState state;
        auto probe = ProbeCurrent();
        state.uid = probe.uid;
        state.hasAdl = probe.snapshot.adl.exists && !probe.snapshot.adl.data.empty();
        state.gameRunning = IsGameRunning();
        state.gamePath = ResolveGameExecutable();

        if(probe.ambiguousCredential)state.matchKind=CurrentMatchKind::AmbiguousUid;
        else if (probe.exactAccountIndex >= 0)
        {
            auto const& account=m_accounts[static_cast<size_t>(probe.exactAccountIndex)];
            if(!probe.uid.empty()&&account.uid!=probe.uid)state.matchKind=CurrentMatchKind::Inconsistent;
            else{state.accountIndex=probe.exactAccountIndex;state.uid=account.uid;state.matchKind=CurrentMatchKind::ExactCredential;}
        }
        else if (probe.uidMatches.size() == 1)
        {
            state.accountIndex = probe.uidMatches.front();
            state.matchKind = CurrentMatchKind::UniqueUidCredentialChanged;
        }
        else if (probe.uidMatches.size() > 1)
        {
            state.matchKind = CurrentMatchKind::AmbiguousUid;
        }
        return state;
    }

    int AppCore::SaveNewAccount(std::wstring const& name, std::wstring const& uid, RegistrySnapshot const& snapshot)
    {
        if (IsGameRunning()) throw std::runtime_error("game-running");
        ValidateCredential(snapshot);
        if (name.empty()) throw std::runtime_error("empty-name");
        if (!IsNumericUid(uid)) throw std::runtime_error("invalid-uid");
        auto actualUid=ParseUid(snapshot.lastUid);
        if(IsNumericUid(actualUid)&&actualUid!=uid)throw std::runtime_error("uid-mismatch");
        m_cachedProbe.reset();

        AccountProfile profile;
        if (FAILED(CoCreateGuid(&profile.id))) throw std::runtime_error("guid-failed");
        profile.name = name;
        profile.uid = uid;
        profile.createdAt = UtcNowText();
        profile.updatedAt = profile.createdAt;

        SaveCredential(profile.id, snapshot);
        try
        {
            m_accounts.push_back(profile);
            SaveAccounts();
        }
        catch (...)
        {
            m_accounts.pop_back();
            DeleteCredential(profile.id);
            throw;
        }
        Log(L"AddAccount", L"Success", &profile.id);
        return static_cast<int>(m_accounts.size() - 1);
    }

    OperationResult AppCore::UpdateAccount(int index, RegistrySnapshot const& snapshot)
    {
        try
        {
            ValidateAccountIndex(index);
            if (IsGameRunning()) return OperationResult::Fail(L"原神正在运行，请完全退出游戏后再更新登录态。");
            ValidateCredential(snapshot);
            auto uid = ParseUid(snapshot.lastUid);
            auto oldCredential = LoadCredential(m_accounts[index].id);
            if(!IsNumericUid(uid)){
                if(!oldCredential.adl.ContentEquals(snapshot.adl)||!oldCredential.lastUid.ContentEquals(snapshot.lastUid))
                    return OperationResult::Fail(L"当前 UID 无法读取，且凭据与所选账号不同。");
            }else if(uid!=m_accounts[index].uid)return OperationResult::Fail(L"当前注册表 UID 与所选账号不同，已停止更新。");
            m_cachedProbe.reset();
            auto oldUpdatedAt = m_accounts[index].updatedAt;
            SaveCredential(m_accounts[index].id, snapshot);
            try
            {
                m_accounts[index].updatedAt = UtcNowText();
                SaveAccounts();
            }
            catch (...)
            {
                m_accounts[index].updatedAt = oldUpdatedAt;
                SaveCredential(m_accounts[index].id, oldCredential);
                throw;
            }
            Log(L"UpdateAccount", L"Success", &m_accounts[index].id);
            return OperationResult::Ok(L"登录态已更新。");
        }
        catch (...)
        {
            if (index >= 0 && index < static_cast<int>(m_accounts.size())) Log(L"UpdateAccount", L"Failed", &m_accounts[index].id);
            return OperationResult::Fail(L"更新失败，本地账号数据或 Windows 系统调用出现异常。");
        }
    }

    OperationResult AppCore::RenameAccount(int index, std::wstring const& newName)
    {
        try
        {
            ValidateAccountIndex(index);
            if (newName.empty()) return OperationResult::Fail(L"账号昵称不能为空。");
            auto old = m_accounts[index].name;
            m_accounts[index].name = newName;
            try { SaveAccounts(); }
            catch (...) { m_accounts[index].name = old; throw; }
            Log(L"RenameAccount", L"Success", &m_accounts[index].id);
            return OperationResult::Ok(L"账号昵称已更新。");
        }
        catch (...)
        {
            return OperationResult::Fail(L"重命名失败。");
        }
    }

    OperationResult AppCore::DeleteAccount(int index)
    {
        try
        {
            ValidateAccountIndex(index);
            m_cachedProbe.reset();
            auto id = m_accounts[index].id;
            auto credential = LoadCredential(id);
            auto old = m_accounts;
            m_accounts.erase(m_accounts.begin() + index);
            try
            {
                SaveAccounts();
                DeleteCredential(id);
            }
            catch (...)
            {
                m_accounts = std::move(old);
                try { SaveCredential(id, credential); SaveAccounts(); } catch (...) {}
                throw;
            }
            Log(L"DeleteAccount", L"Success", &id);
            return OperationResult::Ok(L"已删除本工具保存的账号记录。");
        }
        catch (...)
        {
            return OperationResult::Fail(L"删除失败。");
        }
    }

    OperationResult AppCore::SwitchAccount(int index)
    {
        try
        {
            ValidateAccountIndex(index);
            if (IsGameRunning()) return OperationResult::Fail(L"原神正在运行，请完全退出游戏后再切换账号。");

            auto target = LoadCredential(m_accounts[index].id);
            ValidateCredential(target);
            auto before = ReadRegistrySnapshot();
            SaveRecovery(before);

            WriteRegistryValue(kAdlName, target.adl);
            WriteRegistryValue(kLastUidName, target.lastUid);

            auto after = ReadRegistrySnapshot();
            if (!after.adl.ContentEquals(target.adl) || !after.lastUid.ContentEquals(target.lastUid))
            {
                Log(L"SwitchAccount", L"VerificationFailed", &m_accounts[index].id);
                return OperationResult::Fail(L"切换后的注册表逐字节校验失败。已停止后续操作，可使用“恢复上一次状态”。");
            }
            Log(L"SwitchAccount", L"Success", &m_accounts[index].id);
            return OperationResult::Ok(L"账号切换成功。");
        }
        catch (...)
        {
            if (index >= 0 && index < static_cast<int>(m_accounts.size())) Log(L"SwitchAccount", L"Failed", &m_accounts[index].id);
            return OperationResult::Fail(L"账号切换失败，本地凭据文件或 Windows 系统调用出现异常。");
        }
    }

    OperationResult AppCore::RestoreLastSnapshot()
    {
        try
        {
            if (IsGameRunning()) return OperationResult::Fail(L"原神正在运行，请完全退出游戏后再恢复。");
            auto snapshot = LoadRecovery();
            WriteRegistryValue(kAdlName, snapshot.adl);
            WriteRegistryValue(kLastUidName, snapshot.lastUid);
            WriteRegistryValue(kGeneralDataName, snapshot.generalData);
            auto after = ReadRegistrySnapshot();
            if (!after.adl.ContentEquals(snapshot.adl) || !after.lastUid.ContentEquals(snapshot.lastUid) || !after.generalData.ContentEquals(snapshot.generalData))
            {
                Log(L"Restore", L"VerificationFailed");
                return OperationResult::Fail(L"恢复后的注册表逐字节校验失败。");
            }
            Log(L"Restore", L"Success");
            return OperationResult::Ok(L"已恢复上一次切换前的注册表状态。");
        }
        catch (...)
        {
            Log(L"Restore", L"Failed");
            return OperationResult::Fail(L"恢复失败，当前没有可用恢复点或恢复文件无法读取。");
        }
    }

    bool AppCore::IsGameRunning(bool fresh) const
    {
        return TargetRunning(L"YuanShen.exe",fresh);
    }

    std::wstring AppCore::ResolveGameExecutable()
    {
        auto settings = LoadSettings();
        if (!settings.manualGamePath.empty() && IsValidGameExecutable(settings.manualGamePath)) return fs::absolute(settings.manualGamePath).wstring();

        auto install = ReadStringValue(HKEY_CURRENT_USER, kHypRegistryPath, kGameInstallPathName);
        if (!install.empty())
        {
            fs::path candidate = fs::path(install) / L"YuanShen.exe";
            if (IsValidGameExecutable(candidate)) return fs::absolute(candidate).wstring();
        }
        return {};
    }

    OperationResult AppCore::SetManualGameExecutable(std::wstring const& path)
    {
        try
        {
            if (!IsValidGameExecutable(path)) return OperationResult::Fail(L"请选择有效的 YuanShen.exe。");
            auto settings = LoadSettings();
            settings.manualGamePath = fs::absolute(path).wstring();
            SaveSettings(settings);
            return OperationResult::Ok(L"游戏路径已保存。");
        }
        catch (...)
        {
            return OperationResult::Fail(L"保存游戏路径失败。");
        }
    }

    fs::path AppCore::LocalReShadeDirectory() const
    {
        return ShadePlugins(m_baseDirectory);
    }

    std::wstring AppCore::LocalReShadeMissingFiles() const
    {
        return ShadeMissingFiles(LocalReShadeDirectory());
    }

    bool AppCore::LocalReShadeInstalled() const
    {
        return LocalReShadeMissingFiles().empty();
    }

    std::wstring AppCore::FpsMissingFiles() const
    {
        std::wstring missing;
        for (auto name : { L"GenshinFpsWorker.exe", L"UnlockerStub.dll", L"LICENSE-FPS-UNLOCKER.txt" })
        {
            std::error_code ec;
            if (!fs::is_regular_file(FpsPlugin(m_baseDirectory) / name, ec) || ec)
            {
                if (!missing.empty()) missing += L"\n";
                missing += name;
            }
        }
        return missing;
    }

    std::wstring AppCore::LocalReShadeRelease() const
    {
        try
        {
            auto meta = winrt::Windows::Data::Json::JsonObject::Parse(winrt::hstring(ReadTextUtf8(LocalReShadeDirectory() / L".gas-release.json")));
            auto tag = std::wstring(meta.GetNamedString(L"tag", L"").c_str());
            updates::CompareVersions(tag, tag);
            return tag;
        }
        catch (...) { return {}; }
    }

    std::pair<std::wstring,std::wstring> AppCore::VerifyInstalledComponents() const
    {
        std::wstring fps = FpsMissingFiles(), shade = LocalReShadeMissingFiles();
        if (fps.empty())
        {
            try
            {
                const auto file = FpsPackages(m_baseDirectory) / L"checksums.sha256";
                if (fs::is_regular_file(file))
                {
                    std::ifstream in(file);
                    std::string line;
                    while (std::getline(in,line))
                    {
                        std::istringstream stream(line);
                        std::string hash, name;
                        stream >> hash >> name;
                        auto relative=fs::path(name);
                        if(relative.empty()||relative.has_root_path()||relative.has_parent_path())continue;
                        std::transform(hash.begin(),hash.end(),hash.begin(),[](unsigned char ch){return static_cast<char>(std::tolower(ch));});
                        auto installed=FpsPlugin(m_baseDirectory)/relative;
                        if(!fs::is_regular_file(installed)||updates::Sha256(installed)!=winrt::to_hstring(hash).c_str())
                            fps+=L"校验异常："+relative.wstring()+L"\n";
                    }
                }
            }
            catch (...) { fps = L"帧率组件校验失败"; }
        }
        if (shade.empty())
        {
            try
            {
                auto root = LocalReShadeDirectory();
                if (fs::is_regular_file(root / L".gas-release.json"))
                {
                    auto meta = winrt::Windows::Data::Json::JsonObject::Parse(winrt::hstring(ReadTextUtf8(root / L".gas-release.json")));
                    auto hashes = meta.GetNamedObject(L"files");
                    for (auto name : {L"inject.exe", L"ReShade64.dll", L"LauncherResource\\INIBuild.exe", L"LauncherResource\\AddonWhitelist.txt"})
                    {
                        if (updates::Sha256(root / name) != hashes.GetNamedString(name,L"").c_str())
                            shade += L"校验异常：" + std::wstring(name) + L"\n";
                    }
                }
            }
            catch (...) { shade = L"OpenHoYoShade 校验失败"; }
        }
        return {fps,shade};
    }

    OperationResult AppCore::InstallComponent(bool fps, std::wstring const& tag, updates::Progress const& progress, updates::DownloadControl* control, UpdateSource source) const
    {
        fs::path stage;
        std::vector<std::pair<fs::path,fs::path>> replacements;
        std::vector<fs::path> added;
        try
        {
            if (IsGameRunning()) return OperationResult::Fail(L"请退出原神后安装组件。");
            updates::RejectReparsePath(m_baseDirectory);
            GUID guid{};
            if (FAILED(CoCreateGuid(&guid))) throw std::runtime_error("component-stage");
            stage = updates::UpdateWorkDirectory(m_baseDirectory) / (L".component-" + GuidToString(guid));
            fs::create_directory(stage);
            auto archive = stage / L"package.zip";
            std::wstring installedTag;
            progress(L"正在获取组件…",-1);
            if (fps)
            {
                auto cache=FpsPackages(m_baseDirectory);
                auto localZip=cache/L"fps-worker.zip",localHash=cache/L"fps-worker.zip.sha256",localVersion=cache/L"version.txt";
                updates::RejectReparsePath(cache);updates::RejectReparsePath(localZip);
                updates::RejectReparsePath(localHash);updates::RejectReparsePath(localVersion);
                fs::create_directories(cache);
                const std::wstring version=gas::kAppVersion;
                auto readDigest=[](fs::path const& path){
                    std::ifstream in(path);std::string hash;in>>hash;
                    std::transform(hash.begin(),hash.end(),hash.begin(),[](unsigned char ch){return static_cast<char>(std::tolower(ch));});
                    if(hash.size()!=64||hash.find_first_not_of("0123456789abcdef")!=std::string::npos)
                        throw std::runtime_error("fps-checksum-format");
                    return std::wstring(winrt::to_hstring(hash).c_str());
                };
                std::wstring expected;
                bool cached=false;
                try{
                    if(fs::is_regular_file(localZip)&&fs::is_regular_file(localHash)&&fs::is_regular_file(localVersion)&&ReadTextUtf8(localVersion)==version){
                        expected=readDigest(localHash);
                        progress(L"正在校验本地帧率组件…",-1);
                        cached=updates::Sha256(localZip)==expected;
                    }
                }catch(...){cached=false;}
                if(control)control->Check();
                if(cached)fs::copy_file(localZip,archive);
                else{
                    // The worker must match the running manager, including test releases.
                    // Standalone recovery assets are published alongside every GitHub release.
                    bool downloaded=false;
                    try{
                        auto release=updates::FindPackage(updates::Kind::Fps,version,true,progress,UpdateSource::GitHub,control);
                        if(release){
                            expected=updates::PackageDigest(*release,control);
                            updates::DownloadVerified(*release,archive,progress,expected,control);
                            downloaded=true;
                        }
                    }catch(updates::DownloadCancelled const&){throw;}catch(...){}
                    if(!downloaded){
                        if(control)control->Check();
                        progress(L"正在获取当前版本的组件安装资源…",-1);
                        auto release=updates::FindPackage(updates::Kind::Manager,version,true,progress,source,control);
                        if(!release)throw std::runtime_error("fps-recovery-release-unavailable");
                        auto managerZip=stage/L"manager.zip",managerExtracted=stage/L"manager";
                        updates::DownloadVerified(*release,managerZip,progress,{},control);
                        updates::Extract(managerZip,managerExtracted,progress);
                        auto seed=managerExtracted/L"app"/L"component-seed"/L"packages"/L"FPSUnlocker";
                        auto bundled=seed/L"fps-worker.zip",bundledHash=seed/L"fps-worker.zip.sha256";
                        updates::RejectReparsePath(bundled);updates::RejectReparsePath(bundledHash);
                        expected=readDigest(bundledHash);
                        if(!fs::is_regular_file(bundled)||updates::Sha256(bundled)!=expected)
                            throw std::runtime_error("fps-recovery-package-invalid");
                        fs::copy_file(bundled,archive,fs::copy_options::overwrite_existing);
                    }
                    if(control)control->Check();
                    if(updates::Sha256(archive)!=expected)throw std::runtime_error("fps-recovery-package-invalid");
                    auto temp=cache/L"fps-worker.zip.part";updates::RejectReparsePath(temp);
                    fs::copy_file(archive,temp,fs::copy_options::overwrite_existing);
                    if(updates::Sha256(temp)!=expected)throw std::runtime_error("fps-recovery-cache-invalid");
                    if(!MoveFileExW(temp.c_str(),localZip.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
                        throw Win32Error("fps-recovery-cache-write");
                    AtomicWriteTextUtf8(localHash,expected);
                    AtomicWriteTextUtf8(localVersion,version);
                }
                installedTag=version;
            }
            else
            {
                auto release = updates::FindPackage(updates::Kind::Shade,tag,false,progress,gas::UpdateSource::GitHub,control);
                if (!release) throw std::runtime_error("shade-release-unavailable");
                installedTag=release->tag;
                updates::DownloadVerified(*release,archive,progress,{},control);
            }
            if(control)control->Seal();
            auto extracted=stage/L"extracted";
            updates::Extract(archive,extracted,progress);
            auto target=fps?FpsPlugin(m_baseDirectory):LocalReShadeDirectory();
            const std::vector<fs::path> required=fps?
                std::vector<fs::path>{L"GenshinFpsWorker.exe",L"UnlockerStub.dll",L"LICENSE-FPS-UNLOCKER.txt"}:
                std::vector<fs::path>{L"inject.exe",L"ReShade64.dll",L"LauncherResource\\INIBuild.exe",
                    L"LauncherResource\\AddonWhitelist.txt",L"LICENSE",L"ReShade_LICENSE"};
            for(auto const& item:required)
                if(!fs::is_regular_file(extracted/item))
                    throw std::runtime_error("component-package-layout");
            if(!fps)
            {
                auto missing=ShadeMissingFiles(extracted);
                if(!missing.empty())
                    throw std::runtime_error(winrt::to_string(winrt::hstring(L"发行包缺少资源：\n"+missing)));
                using namespace winrt::Windows::Data::Json;
                JsonObject meta,hashes;
                meta.Insert(L"tag",JsonValue::CreateStringValue(winrt::hstring(installedTag)));
                for(auto name:{L"inject.exe",L"ReShade64.dll",L"LauncherResource\\INIBuild.exe",L"LauncherResource\\AddonWhitelist.txt"})
                    hashes.Insert(name,JsonValue::CreateStringValue(winrt::hstring(updates::Sha256(extracted/name))));
                meta.Insert(L"files",hashes);
                AtomicWriteTextUtf8(extracted/L".gas-release.json",meta.Stringify().c_str());
            }
            if(IsGameRunning())throw std::runtime_error("component-game-running");
            updates::RejectReparsePath(target);
            auto backupRoot=stage/L"backup";
            fs::create_directories(target);
            std::vector<fs::path> files;
            for(auto const& entry:fs::recursive_directory_iterator(extracted))
            {
                updates::RejectReparsePath(entry.path());
                if(entry.is_directory())continue;
                if(!entry.is_regular_file())throw std::runtime_error("component-entry");
                files.push_back(entry.path().lexically_relative(extracted));
            }
            replacements.reserve(files.size());added.reserve(files.size());
            size_t done=0;
            for(auto const& relative:files)
            {
                if(IsGameRunning())throw std::runtime_error("component-game-running");
                auto destination=target/relative;
                updates::RejectReparsePath(destination);
                auto first=relative.begin()->wstring();
                const bool userResource=!fps&&(_wcsicmp(first.c_str(),L"reshade-shaders")==0||
                    _wcsicmp(first.c_str(),L"Presets")==0||_wcsicmp(first.c_str(),L"ScreenShot")==0||
                    _wcsicmp(first.c_str(),L"ReShade.ini")==0);
                if(fs::exists(destination))
                {
                    if(userResource){++done;continue;}
                    if(!fs::is_regular_file(destination))throw std::runtime_error("component-target");
                    auto backup=backupRoot/relative;
                    fs::create_directories(backup.parent_path());
                    replacements.emplace_back(destination,backup);
                    fs::rename(destination,backup);
                }
                else added.push_back(destination);
                fs::create_directories(destination.parent_path());
                fs::rename(extracted/relative,destination);
                progress(L"正在安装组件 · "+std::to_wstring(++done)+L" / "+std::to_wstring(files.size()),
                         double(done)/double(files.size()));
            }
            if(!fps)
            {
                for(auto dir:kShadeDirectories)
                {
                    auto destination=target/dir;
                    updates::RejectReparsePath(destination);
                    fs::create_directories(destination);
                }
            }
            if(fps?!FpsMissingFiles().empty():!LocalReShadeInstalled())
                throw std::runtime_error("component-install-incomplete");
            if(fps){
                std::wstring manifest;
                for(auto const& relative:files)
                    manifest+=updates::Sha256(target/relative)+L"  "+relative.wstring()+L"\n";
                auto manifestPath=FpsPackages(m_baseDirectory)/L"checksums.sha256";
                updates::RejectReparsePath(manifestPath);
                AtomicWriteTextUtf8(manifestPath,manifest);
            }
            progress(L"组件安装完成",1);
            updates::RemoveFinishedStage(stage);
            Log(L"Component",fps?L"FPS | Installed":L"ReShade | Installed "+installedTag);
            return OperationResult::Ok(fps?L"帧率组件安装完成。":L"OpenHoYoShade "+installedTag+L" 安装完成。");
        }
        catch(...)
        {
            std::wstring detail=L"component-error";
            try{throw;}catch(std::exception const& e){detail=winrt::to_hstring(e.what()).c_str();}catch(...){}
            std::error_code ec;bool failed=false;
            for(auto const& file:added){fs::remove(file,ec);if(ec)failed=true;}
            for(auto i=replacements.rbegin();i!=replacements.rend();++i)
            {
                if(!fs::exists(i->second,ec)){if(ec)failed=true;continue;}
                fs::remove(i->first,ec);if(ec){failed=true;continue;}
                fs::rename(i->second,i->first,ec);if(ec)failed=true;
            }
            if(!stage.empty()&&!failed)updates::RemoveFinishedStage(stage);
            Log(L"Component",L"Failed | "+detail);
            if(failed)return OperationResult::Fail(L"组件安装失败，备份保留于：\n"+stage.wstring());
            if(control&&control->Cancelled())return OperationResult::Fail(L"下载已取消。");
            return OperationResult::Fail(L"组件安装失败："+detail);
        }
    }

    bool AppCore::LocalReShadeEnabled() const
    {
        return LoadSettings().localReShadeEnabled;
    }

    bool AppCore::LocalReShadeAutoWait() const
    {
        return LoadSettings().localReShadeAutoWait;
    }

    OperationResult AppCore::SetLocalReShadeAutoWait(bool enabled)
    {
        try
        {
            auto settings = LoadSettings();
            settings.localReShadeAutoWait = enabled;
            SaveSettings(settings);
            return OperationResult::Ok(enabled ? L"已启用 ReShade 自动等待。" : L"已关闭 ReShade 自动等待。");
        }
        catch (...) { return OperationResult::Fail(L"保存自动等待设置失败。"); }
    }

    std::wstring AppCore::LocalReShadeVersion() const
    {
        auto file = LocalReShadeDirectory() / L"ReShade64.dll";
        DWORD unused{};
        auto size = GetFileVersionInfoSizeW(file.c_str(), &unused);
        if (!size) return {};
        std::vector<unsigned char> bytes(size);
        if (!GetFileVersionInfoW(file.c_str(), 0, size, bytes.data())) return {};
        void* value{};
        UINT length{};
        if (!VerQueryValueW(bytes.data(), L"\\", &value, &length) || !value ||
            length < sizeof(VS_FIXEDFILEINFO)) return {};
        auto const* v = static_cast<VS_FIXEDFILEINFO const*>(value);
        if (v->dwSignature != 0xFEEF04BD) return {};
        auto result = std::to_wstring(HIWORD(v->dwFileVersionMS)) + L"." +
            std::to_wstring(LOWORD(v->dwFileVersionMS)) + L"." +
            std::to_wstring(HIWORD(v->dwFileVersionLS));
        if (LOWORD(v->dwFileVersionLS)) result += L"." + std::to_wstring(LOWORD(v->dwFileVersionLS));
        return result;
    }

    OperationResult AppCore::SetLocalReShadeEnabled(bool enabled, bool resetAutoWait)
    {
        try
        {
            if (enabled)
            {
                const auto missing = LocalReShadeMissingFiles();
                if (!missing.empty())
                    return OperationResult::Fail(L"框架目录：\n" + LocalReShadeDirectory().wstring() + L"\n\n缺少文件：\n" + missing);
            }
            auto settings = LoadSettings();
            settings.localReShadeEnabled = enabled;
            if (!enabled && resetAutoWait) settings.localReShadeAutoWait=false;
            SaveSettings(settings);
            return OperationResult::Ok(enabled ? L"本地 ReShade 已启用。" : L"本地 ReShade 已关闭。");
        }
        catch (...)
        {
            return OperationResult::Fail(L"保存 ReShade 设置失败。");
        }
    }

    CompanionSettings AppCore::GetLocalReShadeSettings() const
    {
        CompanionSettings companion;
        companion.enabled = LocalReShadeEnabled();
        companion.executable = (LocalReShadeDirectory() / L"inject.exe").wstring();
        companion.arguments = L"YuanShen.exe";
        companion.readyMarker = L"HOYOSHADE_READY:9999";
        return companion;
    }

    void AppCore::StopCompanion(winrt::handle& process) const noexcept
    {
        if (!process) return;
        const auto pid = GetProcessId(process.get());
        if (WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT)
        {
            if (TerminateProcess(process.get(), ERROR_CANCELLED))
            {
                const auto stopped=WaitForSingleObject(process.get(), 2000)==WAIT_OBJECT_0;
                Log(L"Companion", (stopped?L"Stopped | pid=":L"StopPending | pid=") + std::to_wstring(pid));
            }
            else
                Log(L"Companion", L"StopFailed | pid=" + std::to_wstring(pid) +
                    L" | error=" + std::to_wstring(GetLastError()));
        }
        process.close();
    }

    OperationResult AppCore::StartCompanion(CompanionSettings const& companion, winrt::handle& process, winrt::handle& job, DWORD& exitCode) const
    {
        exitCode=0;
        winrt::handle ownedJob;
        if (!companion.enabled) return OperationResult::Ok(L"");
        try
        {
            fs::path exe(companion.executable);
            if (!exe.is_absolute() || !fs::is_regular_file(exe) ||
                _wcsicmp(exe.extension().c_str(), L".exe") != 0)
                return OperationResult::Fail(L"第三方程序路径无效，请检查联动设置。");

            const auto working = exe.parent_path().wstring();
            auto command = L"\"" + exe.wstring() + L"\"";
            if (!companion.arguments.empty()) command += L" " + companion.arguments;
            const bool waitReady = !companion.readyMarker.empty();
            if(waitReady)
            {
                auto missing=ShadeMissingFiles(exe.parent_path());
                if(!missing.empty())
                {
                    exitCode=1001;
                    return OperationResult::Fail(L"OpenHoYoShade 缺少资源：\n"+missing);
                }
            }
            Log(L"Companion", L"Request | path=" + exe.wstring() +
                (waitReady ? L" | waitReady=true" : L" | waitReady=false"));

            STARTUPINFOEXW startup{};
            startup.StartupInfo.cb = waitReady ? sizeof(startup) : sizeof(STARTUPINFOW);
            winrt::handle stdoutRead, stdoutWrite, stderrRead, stderrWrite, input;
            std::vector<unsigned char> attributes;
            HANDLE handles[3]{}, jobs[1]{};
            struct AttributeGuard
            {
                PPROC_THREAD_ATTRIBUTE_LIST list{};
                ~AttributeGuard() { if (list) DeleteProcThreadAttributeList(list); }
            } attributeGuard;

            if (waitReady)
            {
                SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
                const auto makePipe = [&inherit](winrt::handle& reader, winrt::handle& writer)
                {
                    HANDLE read{}, write{};
                    if (!CreatePipe(&read, &write, &inherit, 0))
                        throw Win32Error("CreatePipe");
                    reader.attach(read);
                    writer.attach(write);
                    if (!SetHandleInformation(reader.get(), HANDLE_FLAG_INHERIT, 0))
                        throw Win32Error("SetHandleInformation");
                };
                makePipe(stdoutRead, stdoutWrite);
                makePipe(stderrRead, stderrWrite);

                const auto in = CreateFileW(L"NUL", GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, nullptr);
                if (in == INVALID_HANDLE_VALUE) throw Win32Error("CreateFileW");
                input.attach(in);

                ownedJob.attach(CreateJobObjectW(nullptr,nullptr));
                if(!ownedJob) throw Win32Error("CreateJobObjectW");
                JOBOBJECT_EXTENDED_LIMIT_INFORMATION jobInfo{};
                jobInfo.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
                if(!SetInformationJobObject(ownedJob.get(),JobObjectExtendedLimitInformation,&jobInfo,sizeof(jobInfo)))
                    throw Win32Error("SetInformationJobObject");
                SIZE_T size = 0;
                InitializeProcThreadAttributeList(nullptr, 2, 0, &size);
                if (!size) throw Win32Error("InitializeProcThreadAttributeList");
                attributes.resize(size);
                startup.lpAttributeList = reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
                if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 2, 0, &size))
                    throw Win32Error("InitializeProcThreadAttributeList");
                attributeGuard.list = startup.lpAttributeList;
                handles[0]=stdoutWrite.get(); handles[1]=stderrWrite.get(); handles[2]=input.get();
                if (!UpdateProcThreadAttribute(startup.lpAttributeList, 0,
                    PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof(handles), nullptr, nullptr))
                    throw Win32Error("UpdateProcThreadAttribute");
                jobs[0]=ownedJob.get();
                if(!UpdateProcThreadAttribute(startup.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_JOB_LIST,
                    jobs,sizeof(jobs),nullptr,nullptr))
                    throw Win32Error("UpdateProcThreadAttribute-job");

                startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
                startup.StartupInfo.hStdInput = input.get();
                startup.StartupInfo.hStdOutput = stdoutWrite.get();
                startup.StartupInfo.hStdError = stderrWrite.get();
            }

            // Beta.9 terminates already-running target processes during its startup.
            // Fail closed if we cannot establish that the target is absent.
            if (waitReady && _wcsicmp(companion.arguments.c_str(), L"YuanShen.exe") == 0)
            {
                const auto snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
                if (snap == INVALID_HANDLE_VALUE)
                    return OperationResult::Fail(L"无法确认游戏进程状态。");
                winrt::handle snapshot{ snap };
                PROCESSENTRY32W entry{};
                entry.dwSize = sizeof(entry);
                if (!Process32FirstW(snapshot.get(), &entry))
                    return OperationResult::Fail(L"无法确认游戏进程状态。");
                do
                {
                    if (_wcsicmp(entry.szExeFile, L"YuanShen.exe") == 0)
                        return OperationResult::Fail(L"原神已运行，请退出游戏后重试。");
                } while (Process32NextW(snapshot.get(), &entry));
                if (GetLastError() != ERROR_NO_MORE_FILES)
                    return OperationResult::Fail(L"无法确认游戏进程状态。");
            }

            PROCESS_INFORMATION pi{};
            const DWORD flags = waitReady ? EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW : 0;
            if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, waitReady ? TRUE : FALSE,
                flags, nullptr, working.c_str(), &startup.StartupInfo, &pi))
            {
                const auto error = GetLastError();
                Log(L"Companion", L"Failed | error=" + std::to_wstring(error));
                return OperationResult::Fail(L"启动第三方程序失败（Windows 错误 " + std::to_wstring(error) + L"）。");
            }
            process.attach(pi.hProcess);
            winrt::handle thread{ pi.hThread };
            Log(L"Companion", L"Created | pid=" + std::to_wstring(pi.dwProcessId));

            if (!waitReady)
            {
                if (WaitForSingleObject(process.get(), 300) == WAIT_OBJECT_0)
                {
                    DWORD code = 0;
                    if (GetExitCodeProcess(process.get(), &code) && code != 0)
                    {
                        Log(L"Companion", L"EarlyExit | exitCode=" + std::to_wstring(code));
                        StopCompanion(process);
                        return OperationResult::Fail(L"第三方程序启动失败（退出码 " + std::to_wstring(code) + L"）。");
                    }
                }
                return OperationResult::Ok(L"第三方程序已启动。");
            }

            stdoutWrite.close();
            stderrWrite.close();
            input.close();

            // The reader owns the pipes and a separate process handle, so both streams
            // remain drained after the ready signal and until the child exits.
            HANDLE duplicate{};
            if (!DuplicateHandle(GetCurrentProcess(), process.get(), GetCurrentProcess(),
                &duplicate, SYNCHRONIZE, FALSE, 0))
                throw Win32Error("DuplicateHandle");

            winrt::handle observed{ duplicate };
            auto ready = std::make_shared<std::atomic<bool>>(false);
            const auto marker = winrt::to_string(winrt::hstring(companion.readyMarker));

            std::thread([out = std::move(stdoutRead), err = std::move(stderrRead),
                child = std::move(observed), ready, marker]() mutable
            {
                try
                {
                    std::string tail;
                    const auto drain = [&](winrt::handle& pipe, bool inspect)
                    {
                        if (!pipe) return;
                        char buffer[4096];
                        for (int i = 0; i < 16; ++i)
                        {
                            DWORD available{};
                            if (!PeekNamedPipe(pipe.get(), nullptr, 0, nullptr, &available, nullptr))
                            {
                                pipe.close();
                                return;
                            }
                            if (!available) return;
                            DWORD read{};
                            if (!ReadFile(pipe.get(), buffer,
                                (std::min)(available, static_cast<DWORD>(sizeof(buffer))), &read, nullptr) || !read)
                            {
                                pipe.close();
                                return;
                            }
                            if (inspect && !ready->load())
                            {
                                tail.append(buffer, read);
                                if (tail.find(marker) != std::string::npos)
                                    ready->store(true);
                                else if (tail.size() > marker.size())
                                    tail.erase(0, tail.size() - marker.size());
                            }
                        }
                    };

                    for (;;)
                    {
                        drain(out, false);
                        drain(err, true);
                        if (WaitForSingleObject(child.get(), 0) != WAIT_TIMEOUT)
                            break;
                        if (!out && !err) break;
                        Sleep(10);
                    }
                }
                catch (...) {}
            }).detach();

            const auto deadline = GetTickCount64() + 30000;
            do
            {
                if (WaitForSingleObject(process.get(), 0) == WAIT_OBJECT_0)
                {
                    DWORD code = 0;
                    GetExitCodeProcess(process.get(), &code);
                    exitCode=code;
                    Log(L"Companion", L"EarlyExit | pid=" + std::to_wstring(pi.dwProcessId) +
                        L" | exitCode=" + std::to_wstring(code));
                    StopCompanion(process);
                    if(code==1001)
                    {
                        auto missing=ShadeMissingFiles(exe.parent_path());
                        return OperationResult::Fail(missing.empty()
                            ? L"OpenHoYoShade 文件自检失败（1001），请检查组件资源、路径及访问权限。"
                            : L"OpenHoYoShade 缺少资源：\n"+missing);
                    }
                    return OperationResult::Fail(L"第三方程序提前退出（退出码 " + std::to_wstring(code) + L"）。");
                }
                if (ready->load())
                {
                    Log(L"Companion", L"Ready | pid=" + std::to_wstring(pi.dwProcessId));
                    job=std::move(ownedJob);
                    return OperationResult::Ok(L"第三方程序已就绪。");
                }
                Sleep(10);
            } while (GetTickCount64() < deadline);

            Log(L"Companion", L"ReadyTimeout | pid=" + std::to_wstring(pi.dwProcessId));
            StopCompanion(process);
            return OperationResult::Fail(L"等待第三方程序就绪超时（30 秒）。");
        }
        catch (...)
        {
            StopCompanion(process);
            Log(L"Companion", L"Failed | exception");
            return OperationResult::Fail(L"启动第三方程序时发生异常。");
        }
    }

    OperationResult AppCore::LaunchGame(std::wstring const& path, winrt::handle& process, bool shellLaunch)
    {
        try
        {
            if (IsGameRunning()) return OperationResult::Fail(L"原神已经运行。");
            if (!IsValidGameExecutable(path))
                return OperationResult::Fail(L"原神路径无效，请重新指定 YuanShen.exe。");

            fs::path exe = fs::absolute(path);
            auto working = exe.parent_path().wstring();
            std::wstring command = L"\"" + exe.wstring() + L"\"";
            Log(L"LaunchGame", L"Request | path=" + exe.wstring() + L" | cwd=" + working +
                (shellLaunch ? L" | mode=ShellStart" : L" | mode=Direct"));

            if (shellLaunch)
            {
                // CMD expands percent-delimited variables, even inside quoted paths.
                if (exe.wstring().find(L'%') != std::wstring::npos)
                    return OperationResult::Fail(L"游戏路径含有百分号，无法通过命令行安全启动。请重新指定游戏路径。");

                wchar_t systemDir[MAX_PATH + 1]{};
                const auto length = GetSystemDirectoryW(systemDir, static_cast<UINT>(std::size(systemDir)));
                if (!length || length >= std::size(systemDir))
                    throw Win32Error("GetSystemDirectoryW");

                const auto cmd = (fs::path(systemDir) / L"cmd.exe").wstring();
                const auto arguments = L"/d /v:off /c start \"\" /d \"" + working + L"\" \"" + exe.wstring() + L"\"";
                Log(L"LaunchGame", L"ShellRequest | path=" + cmd + L" | arg=" + arguments);

                SHELLEXECUTEINFOW info{};
                info.cbSize = sizeof(info);
                info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
                info.lpFile = cmd.c_str();
                info.lpParameters = arguments.c_str();
                info.lpDirectory = working.c_str();
                info.nShow = SW_HIDE;
                if (!ShellExecuteExW(&info))
                {
                    const auto error = GetLastError();
                    Log(L"LaunchGame", L"ShellFailed | error=" + std::to_wstring(error));
                    return OperationResult::Fail(L"游戏启动请求失败（Windows 错误 " + std::to_wstring(error) + L"）。");
                }
                if (!info.hProcess)
                {
                    Log(L"LaunchGame", L"ShellFailed | missing process handle");
                    return OperationResult::Fail(L"Windows 未返回启动命令进程句柄。");
                }
                process.attach(info.hProcess);
                Log(L"LaunchGame", L"ShellCreated | pid=" + std::to_wstring(GetProcessId(process.get())));
                return OperationResult::Ok(L"游戏启动请求已发出。");
            }

            STARTUPINFOW startup{};
            startup.cb = sizeof(startup);
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE,
                0, nullptr, working.c_str(), &startup, &pi))
            {
                process.attach(pi.hProcess);
                CloseHandle(pi.hThread);
                Log(L"LaunchGame", L"Created | method=CreateProcessW | pid=" + std::to_wstring(pi.dwProcessId));
                return OperationResult::Ok(L"游戏进程已创建。");
            }

            const auto error = GetLastError();
            if (error != ERROR_ELEVATION_REQUIRED)
            {
                Log(L"LaunchGame", L"Failed | method=CreateProcessW | error=" + std::to_wstring(error));
                return OperationResult::Fail(L"创建原神进程失败（Windows 错误 " + std::to_wstring(error) + L"）。\n" + exe.wstring());
            }

            // A game executable that requests elevation uses the normal Windows UAC flow.
            Log(L"LaunchGame", L"ElevationRequired");
            SHELLEXECUTEINFOW info{};
            info.cbSize = sizeof(info);
            info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
            info.lpVerb = L"runas";
            info.lpFile = exe.c_str();
            info.lpDirectory = working.c_str();
            info.nShow = SW_SHOWNORMAL;
            if (!ShellExecuteExW(&info))
            {
                const auto shellError = GetLastError();
                Log(L"LaunchGame", L"Failed | method=ShellExecuteExW | error=" + std::to_wstring(shellError));
                return OperationResult::Fail(L"启动原神失败（Windows 错误 " + std::to_wstring(shellError) + L"）。");
            }
            if (!info.hProcess)
            {
                Log(L"LaunchGame", L"Failed | method=ShellExecuteExW | missing process handle");
                return OperationResult::Fail(L"Windows 未返回原神进程句柄，无法确认游戏已启动。");
            }
            process.attach(info.hProcess);
            Log(L"LaunchGame", L"Created | method=ShellExecuteExW | pid=" + std::to_wstring(GetProcessId(process.get())));
            return OperationResult::Ok(L"游戏进程已创建。");
        }
        catch (...)
        {
            Log(L"LaunchGame", L"Failed | exception");
            return OperationResult::Fail(L"启动原神时发生异常。");
        }
    }

    OperationResult AppCore::VerifyGameLaunch(HANDLE process, bool shellLaunch) const
    {
        if (!process) return OperationResult::Fail(L"启动进程句柄无效。");
        if (shellLaunch)
        {
            DWORD currentSession{};
            if (!ProcessIdToSessionId(GetCurrentProcessId(), &currentSession))
                return OperationResult::Fail(L"无法识别当前 Windows 会话。");

            const auto findGame = [currentSession]() -> DWORD
            {
                winrt::handle snapshot;
                auto raw = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
                if (raw == INVALID_HANDLE_VALUE) return 0;
                snapshot.attach(raw);
                PROCESSENTRY32W entry{};
                entry.dwSize = sizeof(entry);
                if (!Process32FirstW(snapshot.get(), &entry)) return 0;
                do
                {
                    if (_wcsicmp(entry.szExeFile, L"YuanShen.exe") != 0) continue;
                    DWORD session{};
                    if (ProcessIdToSessionId(entry.th32ProcessID, &session) && session == currentSession)
                        return entry.th32ProcessID;
                } while (Process32NextW(snapshot.get(), &entry));
                return 0;
            };

            const auto deadline = GetTickCount64() + 15000;
            DWORD lastPid = 0;
            ULONGLONG observedSince = 0;
            bool shellExited = false;
            DWORD shellCode = 0;
            do
            {
                if (!shellExited && WaitForSingleObject(process, 0) == WAIT_OBJECT_0)
                {
                    shellExited = true;
                    if (GetExitCodeProcess(process, &shellCode))
                        Log(L"LaunchGame", L"ShellExit | exitCode=" + std::to_wstring(shellCode));
                    else
                        Log(L"LaunchGame", L"ShellExit | exitCode=unknown");
                }

                const auto gamePid = findGame();
                if (gamePid != lastPid)
                {
                    lastPid = gamePid;
                    observedSince = GetTickCount64();
                    if (gamePid)
                        Log(L"LaunchGame", L"GameDetected | pid=" + std::to_wstring(gamePid));
                }
                if (gamePid && GetTickCount64() - observedSince >= 1000)
                {
                    Log(L"LaunchGame", L"Running | pid=" + std::to_wstring(gamePid));
                    return OperationResult::Ok(L"原神进程正在运行。");
                }
                if (shellExited && shellCode != 0 && !gamePid)
                    return OperationResult::Fail(L"游戏启动命令执行失败（退出码 " + std::to_wstring(shellCode) + L"）。");
                Sleep(100);
            } while (GetTickCount64() < deadline);
            Log(L"LaunchGame", L"GameNotDetected | timeout=15000");
            return OperationResult::Fail(L"游戏启动请求已发出，但 15 秒内未确认原神进程持续运行。请查看日志。");
        }
        const auto pid = GetProcessId(process);
        const auto wait = WaitForSingleObject(process, 2000);
        if (wait == WAIT_TIMEOUT)
        {
            Log(L"LaunchGame", L"Running | pid=" + std::to_wstring(pid));
            return OperationResult::Ok(L"原神进程正在运行。");
        }
        if (wait == WAIT_OBJECT_0)
        {
            DWORD code = 0;
            const bool hasCode = GetExitCodeProcess(process, &code) != FALSE;
            const auto detail = hasCode ? std::to_wstring(code) : std::wstring(L"unknown");
            Log(L"LaunchGame", L"EarlyExit | pid=" + std::to_wstring(pid) + L" | exitCode=" + detail);
            if (IsGameRunning())
            {
                Log(L"LaunchGame", L"GameProcessDetectedAfterExit");
                return OperationResult::Ok(L"已检测到原神进程。");
            }
            return OperationResult::Fail(L"原神进程启动后立即退出（退出码 " + detail + L"）。请查看日志。");
        }
        const auto error = GetLastError();
        Log(L"LaunchGame", L"VerificationFailed | pid=" + std::to_wstring(pid) + L" | error=" + std::to_wstring(error));
        return OperationResult::Fail(L"无法确认原神进程状态（Windows 错误 " + std::to_wstring(error) + L"）。");
    }

    void AppCore::ValidateAccountIndex(int index) const
    {
        if (index < 0 || index >= static_cast<int>(m_accounts.size())) throw std::runtime_error("invalid-account-index");
    }

    void AppCore::ValidateCredential(RegistrySnapshot const& snapshot)
    {
        if (!snapshot.adl.exists || snapshot.adl.data.empty()) throw std::runtime_error("invalid-adl");
    }

    std::filesystem::path AppCore::CredentialFile(GUID const& id) const
    {
        return m_accountsDirectory / (GuidToString(id) + L".dat");
    }

    void AppCore::SaveCredential(GUID const& id, RegistrySnapshot const& snapshot) const
    {
        ValidateCredential(snapshot);
        auto plain = SerializeSnapshot(snapshot, false);
        AtomicWriteBytes(CredentialFile(id), Protect(plain));
    }

    RegistrySnapshot AppCore::LoadCredential(GUID const& id) const
    {
        auto path = CredentialFile(id);
        if (!fs::exists(path)) throw std::runtime_error("credential-missing");
        auto result = DeserializeSnapshot(Unprotect(ReadAllBytes(path)), false);
        ValidateCredential(result);
        return result;
    }

    void AppCore::DeleteCredential(GUID const& id) const
    {
        std::error_code ec;
        fs::remove(CredentialFile(id), ec);
        if (ec) throw std::runtime_error("credential-delete-failed");
    }

    void AppCore::SaveRecovery(RegistrySnapshot const& snapshot) const
    {
        AtomicWriteBytes(m_recoveryFile, Protect(SerializeSnapshot(snapshot, true)));
        (void)LoadRecovery();
    }

    RegistrySnapshot AppCore::LoadRecovery() const
    {
        if (!fs::exists(m_recoveryFile)) throw std::runtime_error("recovery-missing");
        return DeserializeSnapshot(Unprotect(ReadAllBytes(m_recoveryFile)), true);
    }

    std::vector<unsigned char> AppCore::SerializeSnapshot(RegistrySnapshot const& snapshot, bool recovery)
    {
        std::vector<unsigned char> out;
        auto magic = recovery ? kRecoveryMagic : kCredentialMagic;
        out.insert(out.end(), magic, magic + 8);
        AppendInt32(out, 1);
        AppendBlob(out, snapshot.adl);
        AppendBlob(out, snapshot.lastUid);
        AppendBlob(out, snapshot.generalData);
        return out;
    }

    RegistrySnapshot AppCore::DeserializeSnapshot(std::vector<unsigned char> const& bytes, bool recovery)
    {
        auto expected = recovery ? kRecoveryMagic : kCredentialMagic;
        if (bytes.size() < 12 || !std::equal(bytes.begin(), bytes.begin() + 8, expected)) throw std::runtime_error("payload-magic");
        std::size_t offset = 8;
        if (ReadInt32(bytes, offset) != 1) throw std::runtime_error("payload-version");
        RegistrySnapshot result;
        result.adl = ReadBlob(bytes, offset);
        result.lastUid = ReadBlob(bytes, offset);
        result.generalData = ReadBlob(bytes, offset);
        if (offset != bytes.size()) throw std::runtime_error("payload-trailing-data");
        return result;
    }

    std::vector<unsigned char> AppCore::Protect(std::vector<unsigned char> const& plaintext)
    {
        DATA_BLOB input{ static_cast<DWORD>(plaintext.size()), const_cast<BYTE*>(reinterpret_cast<BYTE const*>(plaintext.data())) };
        DATA_BLOB entropy{ static_cast<DWORD>(sizeof(kEntropy) - 1), const_cast<BYTE*>(reinterpret_cast<BYTE const*>(kEntropy)) };
        DATA_BLOB output{};
        if (!CryptProtectData(&input, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)) throw Win32Error("CryptProtectData");
        std::vector<unsigned char> result(output.pbData, output.pbData + output.cbData);
        if (output.pbData) LocalFree(output.pbData);
        return result;
    }

    std::vector<unsigned char> AppCore::Unprotect(std::vector<unsigned char> const& ciphertext)
    {
        DATA_BLOB input{ static_cast<DWORD>(ciphertext.size()), const_cast<BYTE*>(reinterpret_cast<BYTE const*>(ciphertext.data())) };
        DATA_BLOB entropy{ static_cast<DWORD>(sizeof(kEntropy) - 1), const_cast<BYTE*>(reinterpret_cast<BYTE const*>(kEntropy)) };
        DATA_BLOB output{};
        LPWSTR description{};
        if (!CryptUnprotectData(&input, &description, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)) throw Win32Error("CryptUnprotectData");
        if (description) LocalFree(description);
        std::vector<unsigned char> result(output.pbData, output.pbData + output.cbData);
        if (output.pbData) LocalFree(output.pbData);
        return result;
    }

    void AppCore::LoadAccounts()
    {
        std::vector<AccountProfile> accounts;
        if (!fs::exists(m_accountsFile)) {m_accounts.clear();m_cachedProbe.reset();return;}
        auto text = ReadTextUtf8(m_accountsFile);
        if (text.empty()) throw std::runtime_error("empty-accounts");

        auto root = winrt::Windows::Data::Json::JsonObject::Parse(winrt::hstring(text));
        if (!root.HasKey(L"accounts")) throw std::runtime_error("missing-accounts");
        auto array = root.GetNamedArray(L"accounts");
        for (auto const& value : array)
        {
            auto obj = value.GetObject();
            AccountProfile profile;
            profile.id = GuidFromString(obj.GetNamedString(L"id"));
            profile.name = obj.GetNamedString(L"name").c_str();
            profile.uid = obj.GetNamedString(L"uid").c_str();
            profile.createdAt = obj.GetNamedString(L"createdAt", L"").c_str();
            profile.updatedAt = obj.GetNamedString(L"updatedAt", L"").c_str();
            if (profile.name.empty() || !IsNumericUid(profile.uid)) throw std::runtime_error("invalid-account-metadata");
            if(std::any_of(accounts.begin(),accounts.end(),[&](auto const& a){return IsEqualGUID(a.id,profile.id);}))throw std::runtime_error("duplicate-account-id");
            accounts.push_back(std::move(profile));
        }
        std::stable_sort(accounts.begin(), accounts.end(), [](auto const& a, auto const& b) { return a.createdAt < b.createdAt; });
        m_accounts=std::move(accounts);m_cachedProbe.reset();
    }

    void AppCore::SaveAccounts() const
    {
        using namespace winrt::Windows::Data::Json;
        JsonObject root;
        JsonArray array;
        for (auto const& account : m_accounts)
        {
            JsonObject obj;
            obj.Insert(L"id", JsonValue::CreateStringValue(winrt::hstring(GuidToString(account.id))));
            obj.Insert(L"name", JsonValue::CreateStringValue(winrt::hstring(account.name)));
            obj.Insert(L"uid", JsonValue::CreateStringValue(winrt::hstring(account.uid)));
            obj.Insert(L"createdAt", JsonValue::CreateStringValue(winrt::hstring(account.createdAt)));
            obj.Insert(L"updatedAt", JsonValue::CreateStringValue(winrt::hstring(account.updatedAt)));
            array.Append(obj);
        }
        root.Insert(L"accounts", array);
        AtomicWriteTextUtf8(m_accountsFile, root.Stringify().c_str());
    }

    AppSettings AppCore::LoadSettings() const
    {
        AppSettings settings;
        if (!fs::exists(m_settingsFile)) return settings;
        try
        {
            auto text = ReadTextUtf8(m_settingsFile);
            if (text.empty()) return settings;
            auto obj = winrt::Windows::Data::Json::JsonObject::Parse(winrt::hstring(text));
            settings.manualGamePath = obj.GetNamedString(L"manualGamePath", L"").c_str();
            settings.localReShadeEnabled = obj.GetNamedBoolean(L"localReShadeEnabled", false);
            settings.localReShadeAutoWait = obj.GetNamedBoolean(L"localReShadeAutoWait", false);
        }
        catch (...) {}
        return settings;
    }

    void AppCore::SaveSettings(AppSettings const& settings) const
    {
        using namespace winrt::Windows::Data::Json;
        JsonObject obj;
        if(fs::exists(m_settingsFile))try{obj=JsonObject::Parse(winrt::hstring(ReadTextUtf8(m_settingsFile)));}catch(...){}
        obj.Insert(L"manualGamePath", JsonValue::CreateStringValue(winrt::hstring(settings.manualGamePath)));
        obj.Insert(L"localReShadeEnabled", JsonValue::CreateBooleanValue(settings.localReShadeEnabled));
        obj.Insert(L"localReShadeAutoWait", JsonValue::CreateBooleanValue(settings.localReShadeAutoWait));
        AtomicWriteTextUtf8(m_settingsFile, obj.Stringify().c_str());
    }

    std::wstring AppCore::GuidToString(GUID const& id)
    {
        wchar_t buffer[64]{};
        int length = StringFromGUID2(id, buffer, static_cast<int>(std::size(buffer)));
        if (length <= 0) throw std::runtime_error("guid-format");
        std::wstring text(buffer);
        if (text.size() >= 2 && text.front() == L'{' && text.back() == L'}') text = text.substr(1, text.size() - 2);
        return text;
    }

    GUID AppCore::GuidFromString(std::wstring const& text)
    {
        std::wstring decorated = text;
        if (decorated.empty()) throw std::runtime_error("guid-empty");
        if (decorated.front() != L'{') decorated = L"{" + decorated + L"}";
        GUID id{};
        if (FAILED(CLSIDFromString(decorated.c_str(), &id))) throw std::runtime_error("guid-parse");
        return id;
    }

    std::wstring AppCore::UtcNowText()
    {
        SYSTEMTIME st{};
        GetSystemTime(&st);
        wchar_t buffer[32]{};
        swprintf_s(buffer, L"%04u-%02u-%02uT%02u:%02u:%02uZ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        return buffer;
    }

    std::vector<unsigned char> AppCore::ReadAllBytes(fs::path const& path)
    {
        std::ifstream stream(path, std::ios::binary);
        if (!stream) throw std::runtime_error("file-open-read");
        stream.seekg(0, std::ios::end);
        auto length = stream.tellg();
        if (length < 0) throw std::runtime_error("file-length");
        stream.seekg(0, std::ios::beg);
        std::vector<unsigned char> bytes(static_cast<std::size_t>(length));
        if (!bytes.empty()) stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!stream && !bytes.empty()) throw std::runtime_error("file-read");
        return bytes;
    }

    std::wstring AppCore::ReadTextUtf8(fs::path const& path)
    {
        auto bytes = ReadAllBytes(path);
        std::string text(bytes.begin(), bytes.end());
        return winrt::to_hstring(text).c_str();
    }

    void AppCore::AtomicWriteBytes(fs::path const& path, std::vector<unsigned char> const& bytes)
    {
        fs::create_directories(path.parent_path());
        fs::path temp = path;
        temp += L".tmp-" + std::to_wstring(GetCurrentProcessId());
        HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) throw Win32Error("CreateFileW-write");
        bool ok = true;
        DWORD written{};
        if (!bytes.empty())
        {
            ok = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) && written == bytes.size();
        }
        if (ok) ok = FlushFileBuffers(file) != FALSE;
        CloseHandle(file);
        if (!ok)
        {
            DeleteFileW(temp.c_str());
            throw Win32Error("WriteFile");
        }
        if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            DeleteFileW(temp.c_str());
            throw Win32Error("MoveFileExW");
        }
    }

    void AppCore::AtomicWriteTextUtf8(fs::path const& path, std::wstring const& text)
    {
        auto utf8 = winrt::to_string(winrt::hstring(text));
        AtomicWriteBytes(path, std::vector<unsigned char>(utf8.begin(), utf8.end()));
    }

    bool AppCore::IsValidGameExecutable(fs::path const& path)
    {
        if (path.empty()) return false;
        std::error_code ec;
        if (!fs::exists(path, ec) || ec || !fs::is_regular_file(path, ec) || ec) return false;
        return EqualNoCase(path.filename().wstring(), L"YuanShen.exe");
    }

    void AppCore::Log(std::wstring const& operation, std::wstring const& result, GUID const* accountId) const noexcept
    {
        try
        {
            std::wstring line = UtcNowText() + L" | " + operation + L" | " + result;
            if (accountId) line += L" | " + GuidToString(*accountId);
            line += L"\r\n";
            auto utf8 = winrt::to_string(winrt::hstring(line));
            RotateLog(m_logFile);
            HANDLE file = CreateFileW(m_logFile.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return;
            DWORD written{};
            WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
            CloseHandle(file);
        }
        catch (...) {}
    }
}

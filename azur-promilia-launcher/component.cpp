#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <urlmon.h>
#include <wincrypt.h>
#include <objbase.h>
#include <winver.h>
#include "component.h"
#include <algorithm>
#include <cctype>
#include <cwchar>
#include <array>
#include <fstream>
#include <stdexcept>
#include <vector>
#include <utility>

namespace fs=std::filesystem;
namespace shade {
constexpr wchar_t url[]=L"https://github.com/DuolaD/HoYoShade/releases/download/V3.0.0-Beta.9/OpenHoYoShade-V3.0.0-Beta.9.zip";
constexpr char pinnedHash[]="ca982d326145b9b5e2f2c864fd484fa4ea098d731de6535c023678d5c8f99d77";
static const std::array<fs::path,4> needed={L"inject.exe",L"ReShade64.dll",L"LauncherResource\\INIBuild.exe",L"LauncherResource\\AddonWhitelist.txt"};

std::wstring missing(fs::path const& folder){
    std::wstring s;
    for(auto const& f:needed){
        std::error_code ec;
        if(!fs::is_regular_file(folder/f,ec)){
            if(!s.empty())s+=L"、";
            s+=f.wstring();
        }
    }
    return s;
}
std::wstring version(fs::path const& folder){
    auto p=folder/L"ReShade64.dll";DWORD unused{};
    auto n=GetFileVersionInfoSizeW(p.c_str(),&unused);
    if(!n)return {};
    std::vector<BYTE> b(n);
    if(!GetFileVersionInfoW(p.c_str(),0,n,b.data()))return {};
    void* raw{};UINT len{};
    if(!VerQueryValueW(b.data(),L"\\",&raw,&len)||len<sizeof(VS_FIXEDFILEINFO)||!raw)return {};
    auto v=static_cast<VS_FIXEDFILEINFO const*>(raw);
    if(v->dwSignature!=0xFEEF04BD)return {};
    return std::to_wstring(HIWORD(v->dwFileVersionMS))+L"."+
           std::to_wstring(LOWORD(v->dwFileVersionMS))+L"."+
           std::to_wstring(HIWORD(v->dwFileVersionLS))+L"."+
           std::to_wstring(LOWORD(v->dwFileVersionLS));
}
void fail(char const* reason){throw std::runtime_error(reason);}
void download(std::wstring const& u,fs::path const& p){
    if(FAILED(URLDownloadToFileW(nullptr,u.c_str(),p.c_str(),0,nullptr))||
       !fs::is_regular_file(p))fail("download");
}
std::string digest(fs::path const& p){
    struct Crypto{
        HCRYPTPROV prov{};HCRYPTHASH hash{};
        ~Crypto(){if(hash)CryptDestroyHash(hash);if(prov)CryptReleaseContext(prov,0);}
    } c;
    if(!CryptAcquireContextW(&c.prov,nullptr,nullptr,PROV_RSA_AES,CRYPT_VERIFYCONTEXT)||
       !CryptCreateHash(c.prov,CALG_SHA_256,0,0,&c.hash))fail("sha256-init");
    std::ifstream in(p,std::ios::binary);
    if(!in)fail("archive-read");
    std::array<char,65536> b{};
    while(in){
        in.read(b.data(),b.size());auto n=in.gcount();
        if(n>0&&!CryptHashData(c.hash,reinterpret_cast<BYTE const*>(b.data()),static_cast<DWORD>(n),0))fail("sha256");
    }
    if(!in.eof())fail("archive-read");
    BYTE bytes[32]{};DWORD n=sizeof(bytes);
    if(!CryptGetHashParam(c.hash,HP_HASHVAL,bytes,&n,0)||n!=sizeof(bytes))fail("sha256-result");
    std::string out;
    for(auto v:bytes){constexpr char hex[]="0123456789abcdef";out+=hex[v>>4];out+=hex[v&15];}
    return out;
}
void extract(fs::path const& archive,fs::path const& dst){
    wchar_t sys[32768]{};
    auto n=GetSystemDirectoryW(sys,32768);
    if(!n||n>=32768)fail("system-directory");
    auto tar=fs::path(sys)/L"tar.exe";
    auto cmd=L"\""+tar.wstring()+L"\" -xf \""+archive.wstring()+L"\" -C \""+dst.wstring()+L"\"";
    STARTUPINFOW si{};si.cb=sizeof(si);PROCESS_INFORMATION pi{};
    if(!CreateProcessW(tar.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,dst.c_str(),&si,&pi))fail("extract-start");
    CloseHandle(pi.hThread);
    auto wait=WaitForSingleObject(pi.hProcess,120000);
    DWORD code=1;
    if(wait==WAIT_OBJECT_0)GetExitCodeProcess(pi.hProcess,&code);
    else{TerminateProcess(pi.hProcess,ERROR_TIMEOUT);WaitForSingleObject(pi.hProcess,5000);}
    CloseHandle(pi.hProcess);
    if(wait!=WAIT_OBJECT_0||code!=0)fail("extract");
}
bool reparse(fs::path const& p){
    DWORD attrs=GetFileAttributesW(p.c_str());
    return attrs!=INVALID_FILE_ATTRIBUTES&&(attrs&FILE_ATTRIBUTE_REPARSE_POINT)!=0;
}
void checkDestination(fs::path const& target,fs::path const& rel){
    auto p=target;
    if(reparse(p))fail("target-reparse");
    for(auto const& part:rel){p/=part;if(reparse(p))fail("target-reparse");}
}
bool resource(fs::path const& rel){
    auto first=rel.begin()->wstring();
    for(auto s:{L"reshade-shaders",L"Presets",L"ScreenShot",L"ReShade.ini"}){
        if(_wcsicmp(first.c_str(),s)==0)return true;
    }
    return false;
}
Result install(fs::path const& root,std::function<void(std::wstring const&)> const& progress){
    struct Com { HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED); ~Com(){if(SUCCEEDED(hr))CoUninitialize();} } com;
    fs::path stage;
    std::vector<std::pair<fs::path,fs::path>> replaced;
    std::vector<fs::path> added;
    try{
        GUID guid{};
        if(FAILED(CoCreateGuid(&guid)))fail("stage-id");
        wchar_t id[40]{};
        if(!StringFromGUID2(guid,id,40))fail("stage-id");
        stage=root/(std::wstring(L".shade-")+id);
        fs::create_directories(stage);
        auto archive=stage/L"package.zip",checksum=stage/L"package.sha256";
        auto unpacked=stage/L"unpacked",backup=stage/L"backup",target=root/L"OpenHoYoShade";
        progress(L"正在下载 OpenHoYoShade V3.0.0-Beta.9…");
        download(std::wstring(url)+L".sha256",checksum);
        download(url,archive);
        progress(L"正在校验 SHA-256…");
        std::ifstream in(checksum,std::ios::binary);
        std::string expected;in>>expected;
        std::transform(expected.begin(),expected.end(),expected.begin(),[](unsigned char v){return static_cast<char>(std::tolower(v));});
        if(expected!=pinnedHash||digest(archive)!=expected)fail("checksum-mismatch");
        progress(L"正在解压框架…");
        fs::create_directories(unpacked);
        extract(archive,unpacked);
        if(!missing(unpacked).empty()||!fs::is_regular_file(unpacked/L"LICENSE")||
           !fs::is_regular_file(unpacked/L"ReShade_LICENSE"))fail("package-layout");
        progress(L"正在安装框架…");
        if(reparse(target))fail("target-reparse");
        fs::create_directories(target);
        for(auto const& entry:fs::recursive_directory_iterator(unpacked)){
            auto rel=entry.path().lexically_relative(unpacked);
            if(entry.is_symlink()||reparse(entry.path()))fail("package-reparse");
            checkDestination(target,rel);
            auto dst=target/rel;
            if(entry.is_directory()){fs::create_directories(dst);continue;}
            if(!entry.is_regular_file())fail("package-entry");
            if(fs::exists(dst)){
                if(resource(rel))continue;
                if(!fs::is_regular_file(dst))fail("target-entry");
                auto saved=backup/rel;
                fs::create_directories(saved.parent_path());
                replaced.emplace_back(dst,saved);
                fs::rename(dst,saved);
            }else added.push_back(dst);
            fs::create_directories(dst.parent_path());
            fs::rename(entry.path(),dst);
        }
        if(!missing(target).empty())fail("install-incomplete");
        std::error_code ec;fs::remove_all(stage,ec);
        return {true,L"OpenHoYoShade 安装完成"};
    }catch(std::exception const& e){
        bool rollbackFailed=false;std::error_code ec;
        for(auto const& p:added){fs::remove(p,ec);if(ec)rollbackFailed=true;}
        for(auto i=replaced.rbegin();i!=replaced.rend();++i){
            if(!fs::exists(i->second,ec)){if(ec)rollbackFailed=true;continue;}
            fs::remove(i->first,ec);if(ec){rollbackFailed=true;continue;}
            fs::rename(i->second,i->first,ec);if(ec)rollbackFailed=true;
        }
        if(!stage.empty()&&!rollbackFailed)fs::remove_all(stage,ec);
        std::string reason=e.what();std::wstring detail(reason.begin(),reason.end());
        if(rollbackFailed)return {false,L"安装失败，备份保留于："+stage.wstring()};
        return {false,L"安装失败："+detail};
    }
}
}

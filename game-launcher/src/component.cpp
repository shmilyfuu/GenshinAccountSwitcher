#include "pch.h"
#include <windows.h>
#include <wincrypt.h>
#include <objbase.h>
#include <winver.h>
#include "component.h"
#include "LauncherCore.h"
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
std::wstring release(fs::path const& p){std::ifstream f(p/L".launcher-release",std::ios::binary);std::string s;std::getline(f,s);return winrt::to_hstring(s).c_str();}
static const std::array<fs::path,5> needed={L"inject.exe",L"ReShade64.dll",L"LauncherResource\\INIBuild.exe",L"LauncherResource\\AddonWhitelist.txt",L"InjectResource\\Fonts\\MiSans-Bold.ttf"};
static const std::array<fs::path,6> directories={L"InjectResource",L"LauncherResource",L"reshade-shaders\\Addons",L"reshade-shaders\\Shaders",L"reshade-shaders\\Textures",L"Presets"};

std::wstring missing(fs::path const& folder){
    std::wstring s;
    for(auto const& f:needed){
        std::error_code ec;
        if(!fs::is_regular_file(folder/f,ec)){
            if(!s.empty())s+=L"、";
            s+=f.wstring();
        }
    }
    for(auto const& f:directories){std::error_code ec;if(!fs::is_directory(folder/f,ec)){if(!s.empty())s+=L"、";s+=f.wstring();}}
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
Result install(fs::path const& root,fs::path const& target,gas::updates::Package const& package,gas::updates::Progress const& progress,gas::updates::DownloadControl* control){
    struct Com { HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED); ~Com(){if(SUCCEEDED(hr))CoUninitialize();} } com;
    fs::path stage;
    std::vector<std::pair<fs::path,fs::path>> replaced;
    std::vector<fs::path> added;
    try{
        GUID guid{};
        if(FAILED(CoCreateGuid(&guid)))fail("stage-id");
        wchar_t id[40]{};
        if(!StringFromGUID2(guid,id,40))fail("stage-id");
        stage=gas::updates::UpdateWorkDirectory(root)/(std::wstring(L".component-")+id);
        fs::create_directories(stage);
        auto archive=stage/L"package.zip";
        auto unpacked=stage/L"unpacked",backup=stage/L"backup";
        auto cache=gas::ShadePackages(root);gas::updates::RejectReparsePath(cache);fs::create_directories(cache);
        auto cached=cache/package.name;auto checksum=cached;checksum+=L".sha256";
        gas::updates::RejectReparsePath(cached);gas::updates::RejectReparsePath(checksum);
        progress(L"正在校验发行包缓存…",-1);auto digest=gas::updates::PackageDigest(package,control);
        bool reuse=false;
        if(fs::is_regular_file(cached))try{reuse=gas::updates::Sha256(cached)==digest;}catch(...){}
        if(reuse){progress(L"使用已校验的本地发行包",1);fs::copy_file(cached,archive);}
        else{
            gas::updates::DownloadVerified(package,archive,progress,digest,control);
            auto temp=cache/(package.name+L"."+id+L".tmp");gas::updates::RejectReparsePath(temp);
            fs::copy_file(archive,temp);
            if(!MoveFileExW(temp.c_str(),cached.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){std::error_code ec;fs::remove(temp,ec);fail("cache-write");}
        }
        if(gas::updates::Sha256(archive)!=digest)fail("cache-checksum");
        {std::ofstream sidecar(checksum,std::ios::binary|std::ios::trunc);sidecar<<winrt::to_string(winrt::hstring(digest+L"  "+package.name))<<"\n";sidecar.close();if(!sidecar)fail("cache-sidecar");}
        if(control)control->Seal();
        gas::updates::Extract(archive,unpacked,progress);
        if(!missing(unpacked).empty()||!fs::is_regular_file(unpacked/L"LICENSE")||
           !fs::is_regular_file(unpacked/L"ReShade_LICENSE"))fail("package-layout");
        progress(L"正在安装框架…",-1);
        gas::updates::RejectReparsePath(target);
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
        auto metaPath=target/L".launcher-release",metaNew=stage/L"release-info";
        gas::updates::RejectReparsePath(metaPath);
        {std::ofstream meta(metaNew,std::ios::binary|std::ios::trunc);meta<<winrt::to_string(winrt::hstring(package.tag));meta.close();if(!meta)fail("release-metadata");}
        if(fs::exists(metaPath)){auto saved=backup/L".launcher-release";if(fs::exists(saved))fail("release-metadata");fs::create_directories(saved.parent_path());fs::rename(metaPath,saved);replaced.emplace_back(metaPath,saved);}else added.push_back(metaPath);
        fs::rename(metaNew,metaPath);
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

#pragma comment(lib,"Version.lib")

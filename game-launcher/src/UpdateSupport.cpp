#include "pch.h"
#include "UpdateSupport.h"
#include "WindowIcon.h"
#include "LauncherCore.h"
#include <winhttp.h>
#include <wincrypt.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <microsoft.ui.xaml.window.h>
#include <dwmapi.h>
#include <algorithm>
#include <array>
#include <fstream>
#include <regex>
#include <tuple>
#include <stdexcept>
#include <exception>
#include <sstream>
#include <cwctype>

#pragma comment(lib, "Winhttp.lib")
#pragma comment(lib, "Advapi32.lib")
#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "Dwmapi.lib")

namespace fs = std::filesystem;
using namespace winrt::Windows::Data::Json;
namespace gas::updates
{
    namespace
    {
        struct Internet
        {
            HINTERNET h{};
            explicit Internet(HINTERNET value):h(value) { if (!h) throw std::runtime_error("network-open"); }
            ~Internet(){ if(h) WinHttpCloseHandle(h); }
            Internet(Internet const&)=delete;
            Internet& operator=(Internet const&)=delete;
        };

        using Version = std::tuple<unsigned long,unsigned long,unsigned long,int,unsigned long>;
        std::optional<Version> ParseVersion(std::wstring const& tag)
        {
            static const std::wregex pattern(LR"([vV]([0-9]{1,6})\.([0-9]{1,6})\.([0-9]{1,6})(?:-(test|[Bb]eta)\.([0-9]{1,6}))?)");
            std::wsmatch m;
            if (!std::regex_match(tag,m,pattern)) return {};
            return Version{std::stoul(m[1]),std::stoul(m[2]),std::stoul(m[3]),m[4].matched?0:1,m[5].matched?std::stoul(m[5]):0};
        }

        bool TestTag(std::wstring const& tag){ auto v=ParseVersion(tag);return v&&std::get<3>(*v)==0; }
        std::wstring W(winrt::hstring const& h){return h.c_str();}
        std::wstring StringField(JsonObject const& object, wchar_t const* key)
        {
            auto v=object.GetNamedValue(key,JsonValue::CreateNullValue());
            return v.ValueType()==JsonValueType::String?W(v.GetString()):std::wstring{};
        }
        bool BoolField(JsonObject const& object, wchar_t const* key)
        {
            auto v=object.GetNamedValue(key,JsonValue::CreateNullValue());
            return v.ValueType()==JsonValueType::Boolean&&v.GetBoolean();
        }
        JsonArray ArrayField(JsonObject const& object, wchar_t const* key)
        {
            auto v=object.GetNamedValue(key,JsonValue::CreateNullValue());
            return v.ValueType()==JsonValueType::Array?v.GetArray():JsonArray{};
        }
        std::string Failure()
        {
            try { throw; }
            catch(winrt::hresult_error const& e){return winrt::to_string(e.message());}
            catch(std::exception const& e){return e.what();}
            catch(...){return "unknown-error";}
        }
        std::wstring KindName(Kind kind)
        {
            if(kind==Kind::Shade)return L"OpenHoYoShade";
            if(kind==Kind::Fps)return L"帧率组件";
            return L"管理器";
        }
        bool HashValid(std::wstring const& s){return s.size()==64 && s.find_first_not_of(L"0123456789abcdef")==std::wstring::npos;}
        std::wstring Lower(std::wstring s){for(auto& c:s)c=static_cast<wchar_t>(std::towlower(c));return s;}

        std::wstring Api(Kind kind)
        {
            return kind==Kind::Shade?L"https://api.github.com/repos/DuolaD/HoYoShade":
                L"https://api.github.com/repos/shmilyfuu/GenshinAccountSwitcher";
        }
        std::wstring Prefix(Kind kind)
        {
            return kind==Kind::Shade?L"openhoyoshade-":L"game-launcher-";
        }
        std::wstring ReleaseTag(Kind kind,std::wstring const& tag,bool mirror)
        {
            return (mirror||kind==Kind::Manager)?Prefix(kind)+tag:tag;
        }
        std::wstring ComponentTag(Kind kind,std::wstring const& tag,bool mirror)
        {
            if(!mirror&&kind!=Kind::Manager)return tag;
            auto prefix=Prefix(kind);
            return tag.starts_with(prefix)?tag.substr(prefix.size()):L"";
        }
        std::wstring Name(Kind kind,std::wstring const& tag)
        {
            if(kind==Kind::Shade)return L"OpenHoYoShade-"+tag+L".zip";
            if(kind==Kind::Fps)return L"fps-worker.zip";
            return L"GameLauncher-Windows-x64.zip";
        }
        std::wstring MirrorBase()
        {
            return L"https://cnb.cool/ethanshmily/github-mirror/-/releases/download/";
        }
        std::wstring MirrorAsset(std::wstring const& releaseTag,std::wstring const& name)
        {
            return MirrorBase()+releaseTag+L"/"+name;
        }
        bool AllowedAsset(std::wstring const& url,UpdateSource source)
        {
            return source==UpdateSource::GitHub?url.starts_with(L"https://github.com/"):
                url.starts_with(MirrorBase());
        }

        void ReadUrl(std::wstring const& url,size_t limit,ULONGLONG timeout,
                     std::function<void(char const*,DWORD)> const& write,Progress const& progress={},std::wstring const& status={},DownloadControl* control=nullptr)
        {
            if(control)control->Check();
            if(!url.starts_with(L"https://"))throw std::runtime_error("https-required");
            URL_COMPONENTSW parts{};
            parts.dwStructSize=sizeof(parts);
            parts.dwHostNameLength=parts.dwUrlPathLength=parts.dwExtraInfoLength=static_cast<DWORD>(-1);
            if(!WinHttpCrackUrl(url.c_str(),0,0,&parts)||parts.nScheme!=INTERNET_SCHEME_HTTPS)
                throw std::runtime_error("invalid-url");
            const std::wstring host(parts.lpszHostName,parts.dwHostNameLength);
            std::wstring path(parts.lpszUrlPath,parts.dwUrlPathLength);
            if(parts.dwExtraInfoLength)path.append(parts.lpszExtraInfo,parts.dwExtraInfoLength);
            Internet session(WinHttpOpen(L"GameLauncher/0.3",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                         WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0));
            WinHttpSetTimeouts(session.h,5000,5000,8000,8000);
            DWORD redirect=WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
            WinHttpSetOption(session.h,WINHTTP_OPTION_REDIRECT_POLICY,&redirect,sizeof(redirect));
            Internet connection(WinHttpConnect(session.h,host.c_str(),parts.nPort,0));
            Internet request(WinHttpOpenRequest(connection.h,L"GET",path.c_str(),nullptr,WINHTTP_NO_REFERER,
                                              WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE));
            if(control)control->Check();
            if(!WinHttpSendRequest(request.h,WINHTTP_NO_ADDITIONAL_HEADERS,0,WINHTTP_NO_REQUEST_DATA,0,0,0))
            {if(control)control->Check();throw std::runtime_error("network-send-"+std::to_string(GetLastError()));}
            if(control)control->Check();
            if(!WinHttpReceiveResponse(request.h,nullptr))
            {if(control)control->Check();throw std::runtime_error("network-response-"+std::to_string(GetLastError()));}
            if(control)control->Check();
            DWORD code{},len=sizeof(code);
            if(!WinHttpQueryHeaders(request.h,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX,&code,&len,WINHTTP_NO_HEADER_INDEX)||code!=200)
                throw std::runtime_error("http-"+std::to_string(code));
            DWORD total{};len=sizeof(total);
            if(!WinHttpQueryHeaders(request.h,WINHTTP_QUERY_CONTENT_LENGTH|WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX,&total,&len,WINHTTP_NO_HEADER_INDEX))total=0;
            if(total>limit)throw std::runtime_error("download-limit");
            std::array<char,65536> buffer{};
            size_t done=0;
            const auto deadline=GetTickCount64()+timeout;
            ULONGLONG last=0;
            while(true)
            {
                if(control)control->Check();
                if(GetTickCount64()>deadline)throw std::runtime_error("download-timeout");
                DWORD got=0;
                if(!WinHttpReadData(request.h,buffer.data(),static_cast<DWORD>(buffer.size()),&got))
                {if(control)control->Check();throw std::runtime_error("download-read-"+std::to_string(GetLastError()));}
                if(control)control->Check();
                if(!got)break;
                done+=got;
                if(done>limit)throw std::runtime_error("download-limit");
                write(buffer.data(),got);
                if(progress&&(GetTickCount64()-last>=150))
                {
                    last=GetTickCount64();
                    auto detail=status+L" · "+std::to_wstring(done/1024)+L" KB";
                    if(total)detail+=L" / "+std::to_wstring(total/1024)+L" KB";
                    progress(detail,total?std::min(1.0,double(done)/double(total)):-1);
                }
            }
            if(!done||(total&&done!=total))throw std::runtime_error("download-incomplete");
            if(progress)progress(status,1);
        }

        std::string Text(std::wstring const& url,size_t limit=4*1024*1024,DownloadControl* control=nullptr)
        {
            std::string data;
            ReadUrl(url,limit,25000,[&](char const* p,DWORD n){data.append(p,n);},{},{},control);
            return data;
        }

        std::wstring Checksum(std::wstring const& url,DownloadControl* control)
        {
            auto data=Text(url,65536,control);
            if(data.starts_with("\xEF\xBB\xBF"))data.erase(0,3);
            std::istringstream stream(data);
            std::string hash;
            stream>>hash;
            auto value=Lower(W(winrt::to_hstring(hash)));
            if(!HashValid(value))throw std::runtime_error("checksum-format");
            return value;
        }

        std::optional<Package> FromRelease(JsonObject const& release,Kind kind,UpdateSource source,bool allowTest,
                                           std::wstring const& exact,DownloadControl* control)
        {
            if(control)control->Check();
            const bool mirror=source!=UpdateSource::GitHub;
            const auto remoteTag=StringField(release,L"tag_name");
            auto tag=ComponentTag(kind,remoteTag,mirror);
            if(!ParseVersion(tag)||BoolField(release,L"draft")||StringField(release,L"release_status")==L"draft"||(!exact.empty()&&tag!=exact))
                return {};
            if(kind!=Kind::Shade&&!allowTest&&(TestTag(tag)||BoolField(release,L"prerelease")||StringField(release,L"release_status")==L"pre"))return {};
            auto name=Name(kind,tag);
            auto downloadTag=remoteTag;
            if(mirror)
            {
                auto grouped=StringField(release,L"download_tag");
                if(!grouped.empty())
                {
                    if(kind==Kind::Shade){if(grouped!=L"openhoyoshade")return {};downloadTag=grouped;}
                    else if(kind==Kind::Manager){
                    auto expected=tag.find(L"-test.")!=std::wstring::npos?L"game-launcher-test":L"game-launcher";
                    if(grouped!=expected&&grouped!=L"game-launcher")return {};
                    downloadTag=grouped;
                    name=L"GameLauncher-"+tag+L"-Windows-x64.zip";
                    }else return {};
                }
            }
            auto assets=ArrayField(release,L"assets");
            Package p{kind,tag,name,L"",L"",L"",source};
            for(auto const& item:assets)
            {
                auto a=item.GetObject();
                const auto n=StringField(a,L"name");
                if(n!=name&&n!=name+L".sha256")continue;
                auto url=mirror?MirrorAsset(downloadTag,n):StringField(a,L"browser_download_url");
                if(url.empty()&&!mirror)url=StringField(a,L"browserDownloadUrl");
                if(!AllowedAsset(url,source))continue;
                if(n==name)
                {
                    p.url=url;
                    const auto raw=Lower(StringField(a,L"digest"));
                    if(raw.starts_with(L"sha256:")&&HashValid(raw.substr(7)))p.digest=raw.substr(7);
                }
                else p.checksumUrl=url;
            }
            if(p.url.empty()||p.checksumUrl.empty())return {};
            return p;
        }

        std::optional<Package> Source(Kind kind,UpdateSource source,std::wstring const& exact,bool allowTest,DownloadControl* control=nullptr)
        {
            const bool mirror=source!=UpdateSource::GitHub;
            std::vector<std::pair<Version,JsonObject>> ordered;
            auto base=Api(kind)+L"/releases";
            if(mirror)
            {
                if(!exact.empty()&&(!ParseVersion(exact)||(kind!=Kind::Shade&&!allowTest&&TestTag(exact))))
                    throw std::runtime_error("invalid-release-tag");
                auto project=kind==Kind::Shade?std::wstring(L"openhoyoshade"):std::wstring(L"game-launcher");
                auto url=MirrorAsset(L"manifests",project+L".json");
                JsonObject manifest;
                try
                {
                    for(unsigned attempt=0;;++attempt)
                    {
                        try
                        {
                            manifest=JsonObject::Parse(winrt::to_hstring(Text(url,4*1024*1024,control)));
                            break;
                        }
                        catch(DownloadCancelled const&){throw;}
                        catch(...)
                        {
                            auto error=Failure();
                            if(attempt>=2 || (error!="http-404"&&error!="http-502"&&error!="http-503"&&error!="http-504"))
                                throw;
                            for(unsigned tick=0;tick<30;++tick)
                            {
                                if(control)control->Check();
                                Sleep(100);
                            }
                        }
                    }
                }
                catch(DownloadCancelled const&){throw;}
                catch(...){throw std::runtime_error("版本清单查询失败："+Failure());}
                if(manifest.GetNamedNumber(L"schema",0)!=1||StringField(manifest,L"project")!=project)
                    throw std::runtime_error("版本清单格式异常");
                auto entries=ArrayField(manifest,L"releases");
                for(auto const& item:entries)
                {
                    auto r=item.GetObject();
                    auto tag=ComponentTag(kind,StringField(r,L"tag_name"),true);
                    if(auto v=ParseVersion(tag))ordered.emplace_back(*v,r);
                }
            }
            else
            {
                if(!exact.empty())
                {
                    if(!ParseVersion(exact))throw std::runtime_error("invalid-release-tag");
                    auto value=JsonValue::Parse(winrt::to_hstring(Text(base+L"/tags/"+ReleaseTag(kind,exact,false),4*1024*1024,control)));
                    if(value.ValueType()!=JsonValueType::Object)return {};
                    return FromRelease(value.GetObject(),kind,source,allowTest,exact,control);
                }
                auto array=JsonArray::Parse(winrt::to_hstring(Text(base+L"?per_page=100",4*1024*1024,control)));
                for(auto const& item:array)
                {
                    auto r=item.GetObject();
                    if(auto v=ParseVersion(ComponentTag(kind,StringField(r,L"tag_name"),false)))ordered.emplace_back(*v,r);
                }
            }
            std::sort(ordered.begin(),ordered.end(),[](auto const& a,auto const& b){return a.first>b.first;});
            for(auto const& [v,r]:ordered)
                if(auto p=FromRelease(r,kind,source,allowTest,exact,control))
                {
                    if(mirror&&p->digest.empty())throw std::runtime_error("版本清单缺少 SHA-256");
                    return p;
                }
            return {};
        }

        std::wstring Platform(UpdateSource source){return source==UpdateSource::CNB?L"CNB":L"GitHub";}
        void DownloadOne(Package const& p,fs::path const& archive,Progress const& progress,std::wstring const& requiredHash,DownloadControl* control)
        {
            progress(L"正在获取校验文件 · "+Platform(p.source),-1);
            std::wstring expected;
            try { expected=p.digest.empty()?Checksum(p.checksumUrl,control):p.digest; }
            catch(DownloadCancelled const&){throw;}
            catch(...){throw std::runtime_error("校验文件获取失败："+Failure());}
            if(!HashValid(expected))throw std::runtime_error("checksum-format");
            if((!p.digest.empty()&&p.digest!=expected)||(!requiredHash.empty()&&requiredHash!=expected))
                throw std::runtime_error("checksum-source-mismatch");
            progress(L"正在下载 "+p.name+L" · "+Platform(p.source),0);
            {
                std::ofstream output(archive,std::ios::binary|std::ios::trunc);
                if(!output)throw std::runtime_error("download-open");
                try { ReadUrl(p.url,512ull*1024*1024,600000,[&](char const* bytes,DWORD count){
                    output.write(bytes,count);
                    if(!output)throw std::runtime_error("download-write");
                },progress,L"正在下载 · "+Platform(p.source),control); }
                catch(DownloadCancelled const&){throw;}
                catch(...){throw std::runtime_error("发行包下载失败："+Failure());}
                output.flush();
                if(!output)throw std::runtime_error("download-write");
            }
            progress(L"正在校验 SHA-256…",-1);
            if(Sha256(archive)!=expected)throw std::runtime_error("checksum-mismatch");
            if(control)control->Check();
        }

        std::wstring ModulePath()
        {
            std::wstring result(32768,L'\0');
            DWORD n=GetModuleFileNameW(nullptr,result.data(),static_cast<DWORD>(result.size()));
            if(!n||n>=result.size())throw std::runtime_error("module-path");
            result.resize(n);
            return result;
        }

        std::vector<std::wstring> Arguments()
        {
            int count{};
            auto args=CommandLineToArgvW(GetCommandLineW(),&count);
            if(!args)return {};
            std::vector<std::wstring> result;
            for(int i=0;i<count;++i)result.emplace_back(args[i]);
            LocalFree(args);
            return result;
        }

        bool GameRunning(fs::path const& root){return gas::ConfiguredGameRunning(root);}

        void WaitForExit(DWORD pid)
        {
            if(!pid)return;
            HANDLE p=OpenProcess(SYNCHRONIZE,FALSE,pid);
            if(!p)
            {
                if(GetLastError()==ERROR_INVALID_PARAMETER)return;
                throw std::runtime_error("update-process-access");
            }
            winrt::handle handle{p};
            if(WaitForSingleObject(p,60000)!=WAIT_OBJECT_0)throw std::runtime_error("update-process-timeout");
        }

        void Launch(fs::path const& exe,std::wstring args)
        {
            std::wstring command=L"\""+exe.wstring()+L"\""+(args.empty()?L"":L" "+args);
            STARTUPINFOW si{};si.cb=sizeof(si);
            PROCESS_INFORMATION pi{};
            if(!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,0,nullptr,
                exe.parent_path().c_str(),&si,&pi))throw std::runtime_error("update-launch");
            AllowSetForegroundWindow(pi.dwProcessId);
            CloseHandle(pi.hThread);CloseHandle(pi.hProcess);
        }

        std::vector<fs::path> PackageFiles(fs::path const& dir)
        {
            std::vector<fs::path> files;
            for(auto const& e:fs::recursive_directory_iterator(dir))
            {
                RejectReparsePath(e.path());
                if(e.is_directory())continue;
                if(!e.is_regular_file())throw std::runtime_error("update-file-type");
                auto rel=e.path().lexically_relative(dir);
                if(rel.empty()||rel.is_absolute())throw std::runtime_error("update-path");
                auto first=Lower(rel.begin()->wstring());
                if(first==L"data"||first==L"openhoyoshade"||first==L"components"||first==L"packages"||first==L"plugins"||first.starts_with(L".app-update-")||
                   first.starts_with(L".component-"))throw std::runtime_error("update-protected-path");
                files.push_back(rel);
            }
            for(auto name:{L"GameLauncher.exe",L"app/GameLauncher.exe",L"app/resources.pri"})
                if(!fs::is_regular_file(dir/name))throw std::runtime_error("update-package-layout");
            for(auto const& rel:files)
                if(rel!=L"GameLauncher.exe"&&rel!=L"resources.pri"&&Lower(rel.begin()->wstring())!=L"app")
                    throw std::runtime_error("update-package-layout");
            if(fs::exists(dir/L"resources.pri")&&(!fs::is_regular_file(dir/L"resources.pri")||Sha256(dir/L"resources.pri")!=Sha256(dir/L"app"/L"resources.pri")))throw std::runtime_error("update-package-layout");
            return files;
        }

        void WriteInstallMarker(fs::path const& path)
        {
            auto temporary=path;temporary+=L".tmp";
            RejectReparsePath(path);RejectReparsePath(temporary);
            HANDLE raw=CreateFileW(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
            if(raw==INVALID_HANDLE_VALUE)throw std::runtime_error("update-journal");
            {
                winrt::handle file{raw};DWORD written{};const char value[]="ok";
                if(!WriteFile(raw,value,2,&written,nullptr)||written!=2||!FlushFileBuffers(raw))
                    throw std::runtime_error("update-journal");
            }
            if(!MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
                throw std::runtime_error("update-journal");
        }

        void MoveUpdatePath(fs::path const& from,fs::path const& to,bool replace,char const* operation)
        {
            RejectReparsePath(from);RejectReparsePath(to);
            // Directory moves stay on the same volume. Use ordinary rename semantics
            // rather than file replacement/write-through flags for directories.
            const bool directory=fs::is_directory(from);
            const DWORD flags=directory?0:(MOVEFILE_WRITE_THROUGH|(replace?MOVEFILE_REPLACE_EXISTING:0));
            DWORD error=ERROR_SUCCESS;
            for(unsigned attempt=0;attempt<21;++attempt){
                if(MoveFileExW(from.c_str(),to.c_str(),flags))return;
                error=GetLastError();
                if(error!=ERROR_SHARING_VIOLATION&&error!=ERROR_LOCK_VIOLATION&&error!=ERROR_ACCESS_DENIED&&error!=ERROR_USER_MAPPED_FILE)break;
                if(attempt<20)Sleep(500);
            }
            throw std::runtime_error(std::string(operation)+" (Win32="+std::to_string(error)+")");
        }

        void ApplyFiles(fs::path const& stage,fs::path const& root,Progress const& progress)
        {
            auto extracted=stage/L"extracted";
            auto backup=stage/L"backup";
            PackageFiles(extracted);
            const auto app=root/L"app",entry=root/L"GameLauncher.exe";
            const auto newApp=extracted/L"app",newEntry=extracted/L"GameLauncher.exe";
            const auto oldApp=backup/L"app",oldEntry=backup/L"GameLauncher.exe";
            const auto lockPath=stage/L"transaction.lock";
            RejectReparsePath(app);RejectReparsePath(entry);RejectReparsePath(backup);RejectReparsePath(lockPath);
            if(!fs::is_directory(app)||!fs::is_regular_file(entry)||fs::exists(backup))
                throw std::runtime_error("update-target");
            HANDLE raw=CreateFileW(lockPath.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
            if(raw==INVALID_HANDLE_VALUE)throw std::runtime_error("update-transaction-busy");
            winrt::handle transaction{raw};
            fs::create_directory(backup);
            bool appBacked=false,entryInstalled=false,appInstalled=false;
            const bool replaceEntry=Sha256(entry)!=Sha256(newEntry);
            try
            {
                if(GameRunning(root))throw std::runtime_error("update-game-running");
                progress(L"正在备份程序文件…",0.1);
                if(replaceEntry)fs::copy_file(entry,oldEntry);
                WriteInstallMarker(stage/L"installing");
                // Replace the bootstrap atomically before moving the runtime so the
                // recovery-capable entry point remains available throughout installation.
                if(replaceEntry){
                    progress(L"正在更新程序入口…",0.15);
                    MoveUpdatePath(newEntry,entry,true,"update-bootstrap-replace");entryInstalled=true;
                }
                progress(L"正在备份运行目录…",0.25);
                MoveUpdatePath(app,oldApp,false,"update-runtime-backup");appBacked=true;
                if(GameRunning(root))throw std::runtime_error("update-game-running");
                progress(L"正在安装程序文件…",0.5);
                MoveUpdatePath(newApp,app,false,"update-runtime-install");appInstalled=true;
                WriteInstallMarker(stage/L"complete");
                progress(L"程序文件安装完成",1);
            }
            catch(...)
            {
                auto original=std::current_exception();
                try{
                    if(appInstalled)MoveUpdatePath(app,newApp,false,"rollback-new-runtime");
                    if(appBacked)MoveUpdatePath(oldApp,app,false,"rollback-old-runtime");
                    if(entryInstalled)MoveUpdatePath(oldEntry,entry,true,"rollback-bootstrap");
                }catch(...){
                    // Leave the transaction and backup for startup recovery.
                    throw std::runtime_error("update-rollback-failed: "+Failure());
                }
                std::rethrow_exception(original);
            }
        }
    }

    int CompareVersions(std::wstring const& left,std::wstring const& right)
    {
        auto a=ParseVersion(left),b=ParseVersion(right);
        if(!a||!b)throw std::runtime_error("invalid-version");
        return *a<*b?-1:*a>*b?1:0;
    }

    std::optional<Package> FindPackage(Kind kind,std::wstring const& exactTag,bool allowTest,Progress const& progress,UpdateSource source,DownloadControl* control)
    {
        if(control)control->Check();
        if(kind==Kind::Fps&&source==UpdateSource::CNB)source=UpdateSource::GitHub;
        const auto platform=Platform(source);
        if(progress)progress(L"正在检查 "+KindName(kind)+L" · "+platform,-1);
        try
        {
            if(auto p=Source(kind,source,exactTag,allowTest,control))return p;
            if(kind==Kind::Manager&&exactTag.empty())return {};
            throw std::runtime_error("没有完整的可下载发行包");
        }
        catch(DownloadCancelled const&){throw;}
        catch(...)
        {
            if(control)control->Check();
            throw std::runtime_error(winrt::to_string(winrt::hstring(platform))+": "+Failure());
        }
    }

    std::wstring PackageDigest(Package const& package, DownloadControl* control)
    {
        if(control)control->Check();
        auto digest=package.digest.empty()?Checksum(package.checksumUrl,control):package.digest;
        if(!HashValid(digest))throw std::runtime_error("checksum-format");
        return digest;
    }

    std::wstring Sha256(fs::path const& file)
    {
        struct Crypto
        {
            HCRYPTPROV provider{};HCRYPTHASH hash{};
            ~Crypto(){if(hash)CryptDestroyHash(hash);if(provider)CryptReleaseContext(provider,0);}
        } c;
        if(!CryptAcquireContextW(&c.provider,nullptr,nullptr,PROV_RSA_AES,CRYPT_VERIFYCONTEXT)||
            !CryptCreateHash(c.provider,CALG_SHA_256,0,0,&c.hash))throw std::runtime_error("hash-init");
        std::ifstream in(file,std::ios::binary);
        if(!in)throw std::runtime_error("hash-open");
        std::array<char,65536> buf{};
        while(in)
        {
            in.read(buf.data(),buf.size());auto n=in.gcount();
            if(n&&!CryptHashData(c.hash,reinterpret_cast<BYTE const*>(buf.data()),static_cast<DWORD>(n),0))
                throw std::runtime_error("hash-data");
        }
        if(!in.eof())throw std::runtime_error("hash-read");
        BYTE digest[32]{};DWORD len=sizeof(digest);
        if(!CryptGetHashParam(c.hash,HP_HASHVAL,digest,&len,0)||len!=32)throw std::runtime_error("hash-result");
        constexpr wchar_t hex[]=L"0123456789abcdef";
        std::wstring value;
        for(auto b:digest){value+=hex[b>>4];value+=hex[b&15];}
        return value;
    }

    void DownloadVerified(Package const& package,fs::path const& archive,Progress const& progress,std::wstring const& requiredHash,DownloadControl* control)
    {
        const auto trusted=requiredHash.empty()?package.digest:requiredHash;
        try{DownloadOne(package,archive,progress,trusted,control);}
        catch(...)
        {
            auto error=Failure();
            std::error_code ec;
            fs::remove(archive,ec);
            if(control)control->Check();
            throw std::runtime_error(winrt::to_string(winrt::hstring(Platform(package.source)))+": "+error);
        }
    }

    fs::path UpdateWorkDirectory(fs::path const& root)
    {
        auto work=root/L"data"/L"updates";
        RejectReparsePath(work);
        fs::create_directories(work);
        return work;
    }

    namespace {
        fs::path ManagerDownloadRoot(fs::path const& root){
            return root/L"data"/L"updates"/L"downloads";
        }
        fs::path CachedManagerArchive(Package const& package,fs::path const& root,Progress const& progress,DownloadControl* control){
            if(package.kind!=Kind::Manager||!ParseVersion(package.tag))throw std::runtime_error("update-cache-version");
            progress(L"正在获取更新包校验信息…",-1);
            const auto digest=PackageDigest(package,control);
            auto folder=ManagerDownloadRoot(root)/package.tag/digest;
            auto archive=folder/L"GameLauncher-Windows-x64.zip";
            auto partial=folder/L"GameLauncher-Windows-x64.zip.part";
            RejectReparsePath(folder);RejectReparsePath(archive);RejectReparsePath(partial);
            fs::create_directories(folder);
            if(fs::is_regular_file(archive)){
                progress(L"正在校验本地更新包…",-1);
                if(Sha256(archive)==digest){
                    if(control)control->Check();
                    progress(L"使用已校验的本地更新包",1);
                    return archive;
                }
            }
            // Reuse a complete verified archive left by an earlier installer.
            for(auto const& e:fs::directory_iterator(UpdateWorkDirectory(root))){
                if(!e.is_directory()||!e.path().filename().wstring().starts_with(L".app-update-"))continue;
                auto candidate=e.path()/L"package.zip";
                try{
                    RejectReparsePath(candidate);
                    if(!fs::is_regular_file(candidate)||Sha256(candidate)!=digest)continue;
                    fs::copy_file(candidate,partial,fs::copy_options::overwrite_existing);
                    if(Sha256(partial)!=digest)throw std::runtime_error("update-cache-copy");
                    MoveUpdatePath(partial,archive,true,"update-cache-commit");
                    if(control)control->Check();
                    progress(L"使用已校验的本地更新包",1);
                    return archive;
                }catch(DownloadCancelled const&){throw;}catch(...){}
            }
            auto verified=package;verified.digest=digest;
            DownloadVerified(verified,partial,progress,digest,control);
            MoveUpdatePath(partial,archive,true,"update-cache-commit");
            return archive;
        }
    }

    void CleanupManagerDownloads(fs::path const& root) noexcept
    {
        try{
            auto cache=ManagerDownloadRoot(root);RejectReparsePath(cache);
            if(!fs::is_directory(cache))return;
            for(auto const& version:fs::directory_iterator(cache)){
                RejectReparsePath(version.path());
                auto tag=version.path().filename().wstring();
                if(!version.is_directory()||!ParseVersion(tag)||CompareVersions(tag,gas::kAppVersion)>0)continue;
                for(auto const& entry:fs::directory_iterator(version.path())){
                    RejectReparsePath(entry.path());
                    if(!entry.is_directory()||!HashValid(entry.path().filename().wstring()))continue;
                    for(auto name:{L"GameLauncher-Windows-x64.zip",L"GameLauncher-Windows-x64.zip.part"}){
                        auto file=entry.path()/name;RejectReparsePath(file);
                        if(fs::is_regular_file(file))fs::remove(file);
                    }
                    if(fs::is_empty(entry.path()))fs::remove(entry.path());
                }
                if(fs::is_empty(version.path()))fs::remove(version.path());
            }
            if(fs::is_empty(cache))fs::remove(cache);
        }catch(...){}
    }

    void RemoveFinishedStage(fs::path const& stage) noexcept
    {
        try
        {
            RejectReparsePath(stage);
            if(!fs::is_directory(stage))return;
            // Keep the marker until every other file has been removed.
            auto marker=stage/L"complete";
            std::ofstream mark(marker,std::ios::binary|std::ios::trunc);
            mark<<"ok";mark.close();
            if(!mark)return;
            auto runner=stage/L"runner"/L"GameLauncher.exe";
            if(fs::exists(runner))
            {
                HANDLE handle=CreateFileW(runner.c_str(),DELETE,0,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
                if(handle==INVALID_HANDLE_VALUE)return;
                CloseHandle(handle);
            }
            std::error_code ec;
            for(auto const& e:fs::directory_iterator(stage))
            {
                if(e.path()==marker)continue;
                RejectReparsePath(e.path());
                fs::remove_all(e.path(),ec);
                if(ec)return;
            }
            fs::remove(marker,ec);if(!ec)fs::remove(stage,ec);
        }
        catch(...){}
    }

    void CleanupLegacyFiles(fs::path const& root) noexcept
    {
        try
        {
            const auto app=root/L"app";
            RejectReparsePath(app);
            if(fs::path(ModulePath()).parent_path()!=app||!fs::is_regular_file(app/L"GameLauncher.exe"))return;
            const auto index=app/L"legacy-files.json";
            RejectReparsePath(index);
            if(!fs::is_regular_file(index)||fs::file_size(index)>1024*1024)return;
            std::ifstream stream(index,std::ios::binary);
            std::string json((std::istreambuf_iterator<char>(stream)),std::istreambuf_iterator<char>());
            auto entries=JsonArray::Parse(winrt::to_hstring(json));
            std::vector<fs::path> directories;
            for(auto const& value:entries)
            {
                try
                {
                    auto entry=value.GetObject();
                    fs::path rel(StringField(entry,L"path"));
                    auto hash=Lower(StringField(entry,L"sha256"));
                    if(rel.empty()||rel.has_root_path()||!HashValid(hash))continue;
                    bool safe=true;
                    for(auto const& part:rel)
                        if(part==L"."||part==L".."||part.empty()||part.wstring().find(L':')!=std::wstring::npos)safe=false;
                    if(!safe)continue;
                    auto first=Lower(rel.begin()->wstring());
                    if(first==L"app"||first==L"data"||first==L"openhoyoshade"||first==L"components"||first==L"packages"||first==L"plugins"||
                       first==L"gamelauncher.exe"||first.starts_with(L".app-update-")||first.starts_with(L".component-"))continue;
                    auto target=root/rel;
                    RejectReparsePath(target);
                    if(fs::is_regular_file(target)&&Sha256(target)==hash)fs::remove(target);
                    for(auto parent=target.parent_path();parent!=root&&!parent.empty();parent=parent.parent_path())
                        directories.push_back(parent);
                }catch(...){}
            }
            // Legacy resource index may be a verified duplicate from the migration package.
            try
            {
                auto legacy=root/L"resources.pri",deployed=app/L"resources.pri";
                RejectReparsePath(legacy);RejectReparsePath(deployed);
                if(fs::is_regular_file(legacy)&&fs::is_regular_file(deployed)&&Sha256(legacy)==Sha256(deployed))fs::remove(legacy);
            }catch(...){}
            std::sort(directories.begin(),directories.end(),[](auto const& a,auto const& b){return a.native().size()>b.native().size();});
            for(auto const& dir:directories)
            {
                try{RejectReparsePath(dir);if(fs::is_directory(dir)&&fs::is_empty(dir))fs::remove(dir);}catch(...){}
            }
        }catch(...){}
    }

    void CleanupFinishedUpdates(fs::path const& root) noexcept
    {
        try
        {
            for(auto const& dir:{root,root/L"data"/L"updates"})
            {
                RejectReparsePath(dir);
                if(!fs::is_directory(dir))continue;
                std::vector<fs::path> finished;
                for(auto const& e:fs::directory_iterator(dir))
                {
                    auto name=e.path().filename().wstring();
                    if(!(name.starts_with(L".app-update-")||name.starts_with(L".component-")))continue;
                    if(e.is_directory()&&!e.is_symlink()&&fs::is_regular_file(e.path()/L"complete"))
                        finished.push_back(e.path());
                }
                for(auto const& stage:finished)RemoveFinishedStage(stage);
            }
        }
        catch(...){}
    }

    void RejectReparsePath(fs::path const& path)
    {
        for(auto p=path;!p.empty();)
        {
            const DWORD attr=GetFileAttributesW(p.c_str());
            if(attr!=INVALID_FILE_ATTRIBUTES&&(attr&FILE_ATTRIBUTE_REPARSE_POINT))
                throw std::runtime_error("reparse-path");
            auto parent=p.parent_path();if(parent==p)break;p=parent;
        }
    }

    void Extract(fs::path const& archive,fs::path const& output,Progress const& progress)
    {
        fs::create_directories(output);
        RejectReparsePath(output);
        progress(L"正在解压发行包…",-1);
        wchar_t sys[MAX_PATH+1]{};
        auto n=GetSystemDirectoryW(sys,MAX_PATH+1);
        if(!n||n>MAX_PATH)throw std::runtime_error("system-dir");
        auto tar=fs::path(sys)/L"tar.exe";
        auto command=L"\""+tar.wstring()+L"\" -xf \""+archive.wstring()+L"\" -C \""+output.wstring()+L"\"";
        STARTUPINFOW si{};si.cb=sizeof(si);PROCESS_INFORMATION pi{};
        if(!CreateProcessW(tar.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,output.c_str(),&si,&pi))
            throw std::runtime_error("extract-start");
        winrt::handle p{pi.hProcess},t{pi.hThread};
        if(WaitForSingleObject(p.get(),180000)!=WAIT_OBJECT_0){TerminateProcess(p.get(),ERROR_TIMEOUT);throw std::runtime_error("extract-timeout");}
        DWORD exit{};if(!GetExitCodeProcess(p.get(),&exit)||exit)throw std::runtime_error("extract-failed");
        for(auto const& entry:fs::recursive_directory_iterator(output))RejectReparsePath(entry.path());
        progress(L"发行包解压完成",1);
    }

    bool PrepareManagerUpdate(Package const& package,fs::path const& root,DWORD fpsPid,Progress const& progress,DownloadControl* control)
    {
        if(package.kind!=Kind::Manager||CompareVersions(package.tag,gas::kAppVersion)<=0||GameRunning(root))
            throw std::runtime_error("update-not-applicable");
        auto archive=CachedManagerArchive(package,root,progress,control);
        GUID id{};if(FAILED(CoCreateGuid(&id)))throw std::runtime_error("update-stage");
        wchar_t guid[64]{};StringFromGUID2(id,guid,64);
        auto stage=UpdateWorkDirectory(root)/(L".app-update-"+std::wstring(guid));
        RejectReparsePath(root);fs::create_directory(stage);
        try
        {
            if(control)control->Seal();
            auto extracted=stage/L"extracted";
            Extract(archive,extracted,progress);
            PackageFiles(extracted);
            if(GameRunning(root))throw std::runtime_error("update-game-running");
            progress(L"正在准备安装程序…",-1);
            auto runner=stage/L"runner";fs::create_directory(runner);
            auto runtime=fs::path(ModulePath()).parent_path();
            if(runtime!=root/L"app")throw std::runtime_error("update-runtime-layout");
            RejectReparsePath(runtime);
            for(auto const& entry:fs::recursive_directory_iterator(runtime))
                RejectReparsePath(entry.path());
            fs::copy(runtime,runner,fs::copy_options::recursive);
            Launch(runner/L"GameLauncher.exe",L"--apply-update "+std::to_wstring(GetCurrentProcessId())+L" "+std::to_wstring(fpsPid));
            return true;
        }
        catch(...){RemoveFinishedStage(stage);throw;}
    }

    bool IsApplyInvocation()
    {
        auto args=Arguments();
        return args.size()==4&&args[1]==L"--apply-update";
    }

    winrt::fire_and_forget ApplyAsync(winrt::Microsoft::UI::Xaml::Window window,
        winrt::Microsoft::UI::Xaml::Controls::TextBlock status,
        winrt::Microsoft::UI::Xaml::Controls::ProgressBar bar,
        winrt::Microsoft::UI::Xaml::Controls::Button close)
    {
        auto queue=window.DispatcherQueue();
        winrt::apartment_context ui;
        fs::path root,stage;
        std::wstring error;
        bool success=false, validatedContext=false;
        co_await winrt::resume_background();
        try
        {
            auto args=Arguments();
            auto runner=fs::path(ModulePath()).parent_path();
            stage=runner.parent_path();root=stage.parent_path();
            if(root.filename()==L"updates"&&root.parent_path().filename()==L"data")root=root.parent_path().parent_path();
            if(runner.filename()!=L"runner"||!stage.filename().wstring().starts_with(L".app-update-")||
               args.size()!=4||args[1]!=L"--apply-update")throw std::runtime_error("update-context");
            RejectReparsePath(stage);
            validatedContext=true;
            const auto parent=static_cast<DWORD>(std::stoul(args[2]));
            const auto fps=static_cast<DWORD>(std::stoul(args[3]));
            if(!parent||parent==GetCurrentProcessId())throw std::runtime_error("update-parent");
            WaitForExit(parent);WaitForExit(fps);
            if(GameRunning(root))throw std::runtime_error("update-game-running");
            ApplyFiles(stage,root,[queue,status,bar](std::wstring const& text,double p){
                queue.TryEnqueue([status,bar,text,p]{status.Text(winrt::hstring(text));bar.IsIndeterminate(p<0);if(p>=0)bar.Value(p*100);});
            });
            success=true;
        }
        catch(std::exception const& e){error=W(winrt::to_hstring(e.what()));}
        catch(...){error=L"update-error";}
        const bool rollbackFailed=error.starts_with(L"update-rollback-failed");
        if(!success&&validatedContext&&!rollbackFailed)RemoveFinishedStage(stage);
        co_await ui;
        bar.IsIndeterminate(false);
        if(success)
        {
            bar.Value(100);status.Text(L"安装完成，即将重新启动…");
            co_await winrt::resume_after(std::chrono::seconds(2));
            co_await ui;
            try{Launch(root/L"GameLauncher.exe",{});}
            catch(...){status.Text(L"安装完成，请手动启动游戏启动管理器。");close.IsEnabled(true);co_return;}
            close.IsEnabled(true);
            winrt::Microsoft::UI::Xaml::Application::Current().Exit();
        }
        else
        {
            status.Text(winrt::hstring(L"安装失败："+error+(rollbackFailed?L"\n请保留更新目录中的备份文件。":L"\n更新包已保留，重新启动后可重试安装。")));
            close.IsEnabled(true);
        }
    }

    void RunApplyWindow(winrt::Microsoft::UI::Xaml::Window& window)
    {
        using namespace winrt::Microsoft::UI::Xaml;
        using namespace winrt::Microsoft::UI::Xaml::Controls;
        window=Window();
        window.Title(L"游戏启动管理器 · 更新");
        auto panel=winrt::Microsoft::UI::Xaml::Markup::XamlReader::Load(LR"XAML(
<Border xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation"
        xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml"
        RequestedTheme="Dark"
        Background="{ThemeResource ApplicationPageBackgroundThemeBrush}"
        Padding="24">
    <Grid RowSpacing="16">
        <Grid.RowDefinitions>
            <RowDefinition Height="Auto"/>
            <RowDefinition Height="*"/>
            <RowDefinition Height="Auto"/>
        </Grid.RowDefinitions>
        <TextBlock Text="正在安装更新" Style="{StaticResource TitleTextBlockStyle}"/>
        <StackPanel Grid.Row="1" Spacing="12" VerticalAlignment="Top">
            <TextBlock x:Name="UpdateStatus" Text="正在等待程序退出…"
                       Style="{StaticResource BodyTextBlockStyle}" TextWrapping="Wrap"/>
            <ProgressBar x:Name="UpdateProgress" Minimum="0" Maximum="100" IsIndeterminate="True"/>
        </StackPanel>
        <Button x:Name="UpdateClose" Grid.Row="2" Content="关闭" MinWidth="88"
                HorizontalAlignment="Right" IsEnabled="False" Style="{StaticResource AccentButtonStyle}"/>
    </Grid>
</Border>
)XAML").as<Border>();
        auto status=panel.FindName(L"UpdateStatus").as<TextBlock>();
        auto bar=panel.FindName(L"UpdateProgress").as<ProgressBar>();
        auto close=panel.FindName(L"UpdateClose").as<Button>();
        close.Click([](auto const&,auto const&){Application::Current().Exit();});
        window.Content(panel);
        window.AppWindow().Closing([close](auto const&, auto const& args){ if(!close.IsEnabled()) args.Cancel(true); });
        HWND hwnd{};window.as<::IWindowNative>()->get_WindowHandle(&hwnd);
        if(hwnd)
        {
            BOOL dark=TRUE;
            DwmSetWindowAttribute(hwnd,DWMWA_USE_IMMERSIVE_DARK_MODE,&dark,sizeof(dark));
            auto style=GetWindowLongPtrW(hwnd,GWL_STYLE);
            style&=~static_cast<LONG_PTR>(WS_THICKFRAME|WS_MAXIMIZEBOX|WS_MINIMIZEBOX);
            SetWindowLongPtrW(hwnd,GWL_STYLE,style);
            const auto dpi=GetDpiForWindow(hwnd);
            RECT rect{0,0,MulDiv(460,dpi,96),MulDiv(220,dpi,96)};
            AdjustWindowRectExForDpi(&rect,static_cast<DWORD>(style),FALSE,
                                    static_cast<DWORD>(GetWindowLongPtrW(hwnd,GWL_EXSTYLE)),dpi);
            MONITORINFO mi{sizeof(mi)};
            POINT cursor{};GetCursorPos(&cursor);
            auto monitor=MonitorFromPoint(cursor,MONITOR_DEFAULTTONEAREST);
            const int width=rect.right-rect.left,height=rect.bottom-rect.top;
            if(GetMonitorInfoW(monitor,&mi)){
                auto work=mi.rcWork;
                SetWindowPos(hwnd,nullptr,work.left+(work.right-work.left-width)/2,work.top+(work.bottom-work.top-height)/2,
                             width,height,SWP_NOZORDER|SWP_FRAMECHANGED);
            }else SetWindowPos(hwnd,nullptr,0,0,width,height,SWP_NOMOVE|SWP_NOZORDER|SWP_FRAMECHANGED);
        }
        gas::ShowAppWindow(window);
        if(hwnd){
            SetWindowPos(hwnd,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW);
            SetForegroundWindow(hwnd);
        }
        ApplyAsync(window,status,bar,close);
    }
}

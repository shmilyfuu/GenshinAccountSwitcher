#include "pch.h"
#include "LauncherCore.h"
#include "UpdateSupport.h"
#include <tlhelp32.h>
#include <fstream>
#include <iterator>
#include <algorithm>
#include <cwctype>
#include <objbase.h>
#include <map>
#include <set>
#include <sstream>
#include "component.h"
using namespace winrt::Windows::Data::Json;
namespace gas {
fs::path Root(){std::wstring b(32768,L'\0');auto n=GetModuleFileNameW(nullptr,b.data(),(DWORD)b.size());if(!n||n>=b.size())throw std::runtime_error("module-path");b.resize(n);auto dir=fs::path(b).parent_path();if(_wcsicmp(dir.filename().c_str(),L"app")==0&&fs::is_regular_file(dir.parent_path()/L"GameLauncher.exe"))return dir.parent_path();return dir;}
fs::path Data(fs::path const& r){return r/L"data";}
fs::path FpsPackages(fs::path const& r){return r/L"packages"/L"FPSUnlocker";}
fs::path FpsPlugin(fs::path const& r){return r/L"plugins"/L"FPSUnlocker";}
fs::path ShadePackages(fs::path const& r){return r/L"packages"/L"OpenHoYoShade";}
fs::path ShadePlugins(fs::path const& r){return r/L"plugins"/L"OpenHoYoShade";}
fs::path Framework(fs::path const& r,Profile const& p){return ShadePlugins(r)/(p.frameworkName.empty()?p.id:p.frameworkName);}
fs::path Injector(fs::path const& r,Profile const& p){return p.injector.empty()?Framework(r,p)/L"inject.exe":fs::path(p.injector);}
std::wstring NewId(){GUID g{};winrt::check_hresult(CoCreateGuid(&g));wchar_t b[40]{};StringFromGUID2(g,b,40);return b;}
bool SameName(std::wstring const& a,std::wstring const& b){return _wcsicmp(a.c_str(),b.c_str())==0;}
bool ValidExe(fs::path const& p){std::error_code ec;return p.is_absolute()&&SameName(p.extension().wstring(),L".exe")&&fs::is_regular_file(p,ec);}
bool ValidName(std::wstring const& s){
 if(s.empty()||s.size()>100||s.front()==L' '||s.back()==L' '||s.back()==L'.'||s.find_first_of(L"<>:\"/\\|?*")!=std::wstring::npos)return false;
 for(auto c:s)if(c<32)return false;
 auto stem=s.substr(0,s.find(L'.'));for(auto& c:stem)c=(wchar_t)towupper(c);
 if(stem==L"CON"||stem==L"PRN"||stem==L"AUX"||stem==L"NUL")return false;
 if(stem.size()==4&&(stem.starts_with(L"COM")||stem.starts_with(L"LPT"))&&stem[3]>=L'1'&&stem[3]<=L'9')return false;
 return true;
}
bool TargetRunning(std::wstring const& path,bool fresh){
 if(path.empty())return false;
 struct ProcessSnapshot{ULONGLONG at{};bool valid{};std::vector<std::wstring> names;};
 thread_local ProcessSnapshot cache;
 const auto now=GetTickCount64();
 if(fresh||!cache.at||now-cache.at>=150){
  cache.at=now;cache.valid=false;cache.names.clear();
  auto h=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
  if(h!=INVALID_HANDLE_VALUE){
   winrt::handle snap{h};PROCESSENTRY32W e{};e.dwSize=sizeof(e);
   if(Process32FirstW(h,&e)){
    do{cache.names.emplace_back(e.szExeFile);}while(Process32NextW(h,&e));
    cache.valid=GetLastError()==ERROR_NO_MORE_FILES;
   }
  }
 }
 const auto name=fs::path(path).filename().wstring();
 return !cache.valid||std::any_of(cache.names.begin(),cache.names.end(),[&](auto const& item){return SameName(name,item);});
}
JsonObject Read(fs::path const& p){std::ifstream f(p,std::ios::binary);if(!f)throw std::runtime_error("read-config");std::string s((std::istreambuf_iterator<char>(f)),std::istreambuf_iterator<char>());return JsonObject::Parse(winrt::to_hstring(s));}
void Write(fs::path const& p,JsonObject const& j){
 updates::RejectReparsePath(p);fs::create_directories(p.parent_path());auto tmp=p;tmp+=L".tmp";updates::RejectReparsePath(tmp);
 auto bytes=winrt::to_string(j.Stringify());std::ofstream f(tmp,std::ios::binary|std::ios::trunc);f.write(bytes.data(),bytes.size());f.close();
 if(!f||!MoveFileExW(tmp.c_str(),p.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))throw std::runtime_error("save-config");
}
std::wstring S(JsonObject const& j,wchar_t const* k){return j.GetNamedString(k,L"").c_str();}
void Set(JsonObject const& j,wchar_t const* k,std::wstring const& v){j.SetNamedValue(k,JsonValue::CreateStringValue(winrt::hstring(v)));}
namespace {
 void CheckTree(fs::path const& path){
  updates::RejectReparsePath(path);
  if(!fs::exists(path))return;
  if(!fs::is_directory(path))throw std::runtime_error("component-layout-directory");
  for(auto const& e:fs::recursive_directory_iterator(path)){
   updates::RejectReparsePath(e.path());
   if(!e.is_directory()&&!e.is_regular_file())throw std::runtime_error("component-layout-entry");
  }
 }
 void MoveLayoutFile(fs::path const& source,fs::path const& target,DWORD flags=0){
  updates::RejectReparsePath(source);updates::RejectReparsePath(target);
  fs::create_directories(target.parent_path());
  if(!MoveFileExW(source.c_str(),target.c_str(),flags|MOVEFILE_WRITE_THROUGH))
   throw std::runtime_error("component-layout-move");
 }
 void CopyLayoutFile(fs::path const& source,fs::path const& target){
  updates::RejectReparsePath(source);updates::RejectReparsePath(target);
  if(fs::is_regular_file(target)&&updates::Sha256(source)==updates::Sha256(target))return;
  auto temporary=target;temporary+=L".layout-tmp";
  updates::RejectReparsePath(temporary);fs::create_directories(target.parent_path());
  fs::copy_file(source,temporary,fs::copy_options::overwrite_existing);
  if(updates::Sha256(source)!=updates::Sha256(temporary))throw std::runtime_error("component-layout-copy");
  MoveLayoutFile(temporary,target,MOVEFILE_REPLACE_EXISTING);
 }
 void MergeLayoutTree(fs::path const& source,fs::path const& target,fs::path const& conflicts,bool strict){
  CheckTree(source);CheckTree(target);
  if(!fs::exists(source))return;
  if(!fs::exists(target)){MoveLayoutFile(source,target);return;}
  std::vector<fs::path> files,dirs;
  for(auto const& e:fs::recursive_directory_iterator(source)){
   auto rel=e.path().lexically_relative(source),destination=target/rel;
   updates::RejectReparsePath(destination);
   if(e.is_directory()){
    if(fs::exists(destination)&&!fs::is_directory(destination))throw std::runtime_error("component-layout-conflict");
    dirs.push_back(rel);
   }else{
    if(fs::exists(destination)&&(!fs::is_regular_file(destination)||(strict&&updates::Sha256(e.path())!=updates::Sha256(destination))))
     throw std::runtime_error("component-layout-conflict");
    files.push_back(rel);
   }
  }
  for(auto const& rel:dirs)fs::create_directories(target/rel);
  for(auto const& rel:files){
   auto from=source/rel,to=target/rel;
   if(!fs::exists(to))MoveLayoutFile(from,to);
   else if(updates::Sha256(from)==updates::Sha256(to))fs::remove(from);
   else MoveLayoutFile(from,conflicts/rel);
  }
  std::sort(dirs.begin(),dirs.end(),[](auto const& a,auto const& b){return a.native().size()>b.native().size();});
  for(auto const& rel:dirs)if(fs::is_empty(source/rel))fs::remove(source/rel);
  if(fs::is_empty(source))fs::remove(source);
 }
 bool RebaseInjector(fs::path const& root,std::wstring& value){
  if(value.empty())return false;
  auto path=fs::path(value).lexically_normal();
  if(!path.is_absolute())return false;
  auto old=(root/L"OpenHoYoShade").lexically_normal();
  auto i=old.begin(),j=path.begin();
  for(;i!=old.end();++i,++j)if(j==path.end()||!SameName(i->wstring(),j->wstring()))return false;
  fs::path rel;for(;j!=path.end();++j)rel/=*j;
  if(rel.empty())return false;
  auto moved=ShadePlugins(root)/rel;
  updates::RejectReparsePath(moved);
  if(!fs::is_regular_file(moved))return false;
  value=moved.wstring();return true;
 }
 std::wstring ReadDigest(fs::path const& path){
  updates::RejectReparsePath(path);std::ifstream in(path);std::string hash;in>>hash;
  if(hash.size()!=64||hash.find_first_not_of("0123456789abcdef")!=std::string::npos)throw std::runtime_error("component-layout-digest");
  return winrt::to_hstring(hash).c_str();
 }
 void ValidateFpsSeed(fs::path const& packages,fs::path const& worker){
  CheckTree(packages);CheckTree(worker);
  std::ifstream versionFile(packages/L"version.txt");std::string version;
  if(!(versionFile>>version)||winrt::to_hstring(version)!=winrt::hstring(kAppVersion))throw std::runtime_error("component-layout-version");
  auto zip=packages/L"fps-worker.zip";
  if(!fs::is_regular_file(zip)||updates::Sha256(zip)!=ReadDigest(packages/L"fps-worker.zip.sha256"))throw std::runtime_error("component-layout-package");
  for(auto name:{L"GenshinFpsWorker.exe",L"UnlockerStub.dll",L"LICENSE-FPS-UNLOCKER.txt"})
   if(!fs::is_regular_file(worker/name))throw std::runtime_error("component-layout-worker");
  auto manifest=packages/L"checksums.sha256";updates::RejectReparsePath(manifest);
  std::ifstream in(manifest);std::string line;std::set<fs::path> checked;
  while(std::getline(in,line)){
   std::istringstream stream(line);std::string hash,name;stream>>hash>>name;
   fs::path rel(winrt::to_hstring(name).c_str());
   if(rel.empty()||rel.has_root_path()||rel.has_parent_path()||hash.size()!=64||hash.find_first_not_of("0123456789abcdef")!=std::string::npos||!checked.insert(rel).second)
    throw std::runtime_error("component-layout-manifest");
   auto file=worker/rel;updates::RejectReparsePath(file);
   if(!fs::is_regular_file(file)||updates::Sha256(file)!=winrt::to_hstring(hash).c_str())throw std::runtime_error("component-layout-worker-hash");
  }
  for(auto const& e:fs::recursive_directory_iterator(worker))
   if(e.is_regular_file()&&!checked.contains(e.path().lexically_relative(worker)))throw std::runtime_error("component-layout-manifest-incomplete");
  if(checked.empty())throw std::runtime_error("component-layout-manifest-empty");
 }
}
bool MigrateComponentLayout(fs::path const& root){
 auto app=root/L"app",seed=app/L"component-seed",oldShade=root/L"OpenHoYoShade",oldCache=root/L"components";
 auto oldWorker=app/L"fps-worker",oldFpsCache=app/L"components";
 auto recovery=Data(root)/L"recovery"/L"component-layout"/NewId();
 const bool pending=fs::exists(seed)||fs::exists(oldShade)||fs::exists(oldCache)||fs::exists(oldWorker)||fs::exists(oldFpsCache);
 if(pending&&(TargetRunning(L"YuanShen.exe")||TargetRunning(L"GenshinFpsWorker.exe")||ConfiguredGameRunning(root)))
  throw std::runtime_error("component-layout-game-running");
 if(fs::exists(seed)){
  auto packageSource=seed/L"packages"/L"FPSUnlocker",workerSource=seed/L"plugins"/L"FPSUnlocker";
  ValidateFpsSeed(packageSource,workerSource);
  CheckTree(FpsPackages(root));CheckTree(FpsPlugin(root));
  for(auto const& e:fs::directory_iterator(workerSource))if(e.is_regular_file())CopyLayoutFile(e.path(),FpsPlugin(root)/e.path().filename());
  for(auto const& e:fs::directory_iterator(packageSource))if(e.is_regular_file())CopyLayoutFile(e.path(),FpsPackages(root)/e.path().filename());
  auto consumed=app/L"component-seed-consumed";CheckTree(consumed);
  if(fs::exists(consumed))fs::remove_all(consumed);
  MoveLayoutFile(seed,consumed);fs::remove_all(consumed);
 }
 auto consumed=app/L"component-seed-consumed";CheckTree(consumed);if(fs::exists(consumed))fs::remove_all(consumed);
 MergeLayoutTree(oldWorker,FpsPlugin(root),recovery/L"fps-worker",false);
 MergeLayoutTree(oldFpsCache,FpsPackages(root),recovery/L"fps-packages",false);
 MergeLayoutTree(oldCache,ShadePackages(root),recovery/L"shade-packages",false);
 MergeLayoutTree(oldShade,ShadePlugins(root),recovery/L"shade",true);
 for(auto const& dir:{FpsPackages(root),FpsPlugin(root),ShadePackages(root),ShadePlugins(root)}){
  updates::RejectReparsePath(dir);fs::create_directories(dir);
 }
 auto configs=Data(root)/L"configs";updates::RejectReparsePath(configs);
 bool rebased=false;
 if(fs::is_directory(configs))for(auto const& e:fs::directory_iterator(configs)){
  if(!e.is_regular_file()||!SameName(e.path().extension().wstring(),L".json"))continue;
  updates::RejectReparsePath(e.path());
  JsonObject j;
  try{j=Read(e.path());}catch(...){continue;}
  auto injector=S(j,L"injector");
  if(RebaseInjector(root,injector)){Set(j,L"injector",injector);Write(e.path(),j);rebased=true;}
 }
 return pending||rebased;
}
std::vector<Profile> LoadProfiles(fs::path const& r,std::wstring& warnings){
 auto dir=Data(r)/L"configs";updates::RejectReparsePath(dir);fs::create_directories(dir);std::vector<Profile> result;
 for(auto const& e:fs::directory_iterator(dir)){
  if(!e.is_regular_file()||!SameName(e.path().extension().wstring(),L".json"))continue;
  try{updates::RejectReparsePath(e.path());auto j=Read(e.path());Profile p;
   p.id=S(j,L"id");p.name=S(j,L"name");p.game=S(j,L"game");p.launch=S(j,L"launch");p.args=S(j,L"arguments");p.injector=S(j,L"injector");p.frameworkName=S(j,L"frameworkName");
   if(!p.frameworkName.empty()&&!ValidName(p.frameworkName))throw std::runtime_error("invalid-framework-name");
   p.shade=j.GetNamedBoolean(L"reshade",false);p.autoWait=j.GetNamedBoolean(L"autoWait",false);p.genshin=j.GetNamedBoolean(L"genshin",false);p.file=e.path();
   GUID guid{};if(p.id.size()!=38||FAILED(CLSIDFromString(p.id.c_str(),&guid))||!ValidName(p.name)||!SameName(e.path().stem().wstring(),p.name))throw std::runtime_error("invalid-profile");
   if(std::any_of(result.begin(),result.end(),[&](auto const& x){return SameName(x.id,p.id);}))throw std::runtime_error("duplicate-id");
   result.push_back(std::move(p));
  }catch(...){warnings+=e.path().filename().wstring()+L" 读取失败；";}
 }
 std::sort(result.begin(),result.end(),[](auto const& a,auto const& b){return _wcsicmp(a.name.c_str(),b.name.c_str())<0;});return result;
}
std::wstring FrameworkStem(Profile const& p){
 auto name=fs::path(p.game).stem().wstring();
 for(auto& c:name)if(!(c>=L'a'&&c<=L'z')&&!(c>=L'A'&&c<=L'Z')&&!(c>=L'0'&&c<=L'9')&&c!=L'_'&&c!=L'-'&&c!=L'.')c=L'_';
 if(!ValidName(name))name=L"Game";return name;
}
void SaveProfile(fs::path const& r,Profile& p){
 if(!ValidName(p.name)||p.id.empty())throw std::runtime_error("invalid-name");
 auto dst=Data(r)/L"configs"/(p.name+L".json");bool same=!p.file.empty()&&SameName(p.file.wstring(),dst.wstring());
 if(!same&&fs::exists(dst))throw std::runtime_error("duplicate-name");
 fs::path oldDir,newDir;bool moved=false;
 if(p.frameworkName.empty()){

  std::wstring warnings;auto profiles=LoadProfiles(r,warnings);
  auto stem=FrameworkStem(p);auto parent=ShadePlugins(r);updates::RejectReparsePath(parent);
  oldDir=parent/p.id;
  if(fs::exists(oldDir)&&TargetRunning(p.game))throw std::runtime_error("game-running-framework-migration");
  for(unsigned i=1;;++i){
   auto name=stem+(i==1?L"":L"_"+std::to_wstring(i));auto candidate=parent/name;
   bool used=fs::exists(candidate)||std::any_of(profiles.begin(),profiles.end(),[&](auto const& other){return other.id!=p.id&&!other.frameworkName.empty()&&SameName(other.frameworkName,name);});
   if(!used){p.frameworkName=name;newDir=candidate;break;}
  }
  if(fs::exists(oldDir)){
   updates::RejectReparsePath(oldDir);updates::RejectReparsePath(newDir);
   fs::rename(oldDir,newDir);moved=true;
   if(!p.injector.empty()&&SameName(fs::path(p.injector).lexically_normal().wstring(),(oldDir/L"inject.exe").lexically_normal().wstring()))p.injector.clear();
  }
 }
 try{
 JsonObject j;Set(j,L"id",p.id);Set(j,L"name",p.name);Set(j,L"game",p.game);Set(j,L"launch",p.launch);Set(j,L"arguments",p.args);Set(j,L"injector",p.injector);Set(j,L"frameworkName",p.frameworkName);
 j.SetNamedValue(L"reshade",JsonValue::CreateBooleanValue(p.shade));j.SetNamedValue(L"autoWait",JsonValue::CreateBooleanValue(p.autoWait));j.SetNamedValue(L"genshin",JsonValue::CreateBooleanValue(p.genshin));Write(dst,j);
 if(!p.file.empty()&&!same){std::error_code ec;fs::remove(p.file,ec);if(ec){fs::remove(dst);throw std::runtime_error("rename-config");}}p.file=dst;
 }catch(...){if(moved){std::error_code ec;fs::rename(newDir,oldDir,ec);}throw;}
}
Preferences LoadPreferences(fs::path const& r,std::wstring* warning){try{auto j=Read(Data(r)/L"settings.json");Preferences p;p.selected=S(j,L"selected");p.paneOpen=j.GetNamedBoolean(L"paneOpen",true);p.sizeLocked=j.GetNamedBoolean(L"sizeLocked",false);p.updateSource=S(j,L"updateSource")==L"CNB"?UpdateSource::CNB:UpdateSource::GitHub;p.allowTestUpdates=j.GetNamedBoolean(L"allowTestUpdates",p.allowTestUpdates);auto close=S(j,L"closeBehavior");p.closeBehavior=close==L"tray"?CloseBehavior::Tray:close==L"exit"?CloseBehavior::Exit:CloseBehavior::Ask;auto order=j.GetNamedValue(L"profileOrder",JsonValue::CreateNullValue());if(order.ValueType()==JsonValueType::Array)for(auto const& v:order.GetArray())if(v.ValueType()==JsonValueType::String)p.order.emplace_back(v.GetString().c_str());return p;}catch(...){if(warning){std::error_code ec;if(fs::exists(Data(r)/L"settings.json",ec))*warning+=L"设置文件读取失败，已使用默认设置；";}return {};}}
void SavePreferences(fs::path const& r,Preferences const& p){JsonObject j;const auto path=Data(r)/L"settings.json";try{j=Read(path);}catch(...){if(fs::exists(path)){auto backup=path;backup+=L".corrupt-"+NewId();updates::RejectReparsePath(path);updates::RejectReparsePath(backup);fs::copy_file(path,backup);}}Set(j,L"selected",p.selected);j.SetNamedValue(L"paneOpen",JsonValue::CreateBooleanValue(p.paneOpen));j.SetNamedValue(L"sizeLocked",JsonValue::CreateBooleanValue(p.sizeLocked));Set(j,L"updateSource",p.updateSource==UpdateSource::CNB?L"CNB":L"GitHub");j.SetNamedValue(L"allowTestUpdates",JsonValue::CreateBooleanValue(p.allowTestUpdates));Set(j,L"closeBehavior",p.closeBehavior==CloseBehavior::Tray?L"tray":p.closeBehavior==CloseBehavior::Exit?L"exit":L"ask");JsonArray order;for(auto const& id:p.order)order.Append(JsonValue::CreateStringValue(winrt::hstring(id)));j.SetNamedValue(L"profileOrder",order);if(j.HasKey(L"preferGitCode"))j.Remove(L"preferGitCode");Write(Data(r)/L"settings.json",j);}
bool ConfiguredGameRunning(fs::path const& r){try{std::wstring errors;for(auto const& p:LoadProfiles(r,errors))if(TargetRunning(p.game))return true;return !errors.empty();}catch(...){return true;}}
void RotateLog(fs::path const& path) noexcept{
 try{std::error_code ec;const auto size=fs::file_size(path,ec);if(ec||size<8*1024*1024)return;
  auto previous=path;previous+=L".1";updates::RejectReparsePath(path);updates::RejectReparsePath(previous);
  MoveFileExW(path.c_str(),previous.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
 }catch(...){}
}
void Log(fs::path const& r,Profile const& p,std::wstring const& message){try{auto dir=Data(r)/L"logs";fs::create_directories(dir);auto path=dir/(p.id+L".log");RotateLog(path);std::ofstream f(path,std::ios::binary|std::ios::app);SYSTEMTIME t{};GetLocalTime(&t);wchar_t stamp[64]{};swprintf_s(stamp,L"%04u-%02u-%02u %02u:%02u:%02u ",t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond);f<<winrt::to_string(winrt::hstring(std::wstring(stamp)+message+L"\r\n"));}catch(...){}}
}

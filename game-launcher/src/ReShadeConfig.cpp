#include "pch.h"
#include "LauncherCore.h"
#include "UpdateSupport.h"
#include "component.h"
#include <fstream>
#include <iterator>
#include <array>
#include <algorithm>
#include <cwctype>
#include <sstream>
namespace gas {
namespace {
struct Field{const wchar_t* section;const wchar_t* key;const wchar_t* suffix;const wchar_t* marker;};
const std::array<Field,8> fields={{
 {L"ADDON",L"AddonPath",L"reshade-shaders\\Addons\\",L"\\reshade-shaders\\"},
 {L"GENERAL",L"EffectSearchPaths",L"reshade-shaders\\Shaders\\**",L"\\reshade-shaders\\"},
 {L"GENERAL",L"TextureSearchPaths",L"reshade-shaders\\Textures\\**",L"\\reshade-shaders\\"},
 {L"GENERAL",L"PresetPath",L"Presets\\Mod OFF.ini",L"\\Presets\\"},
 {L"SCREENSHOT",L"SavePath",L"ScreenShot\\",L"\\ScreenShot\\"},
 {L"STYLE",L"EditorFont",L"InjectResource\\Fonts\\MiSans-Bold.ttf",L"\\InjectResource\\"},
 {L"STYLE",L"Font",L"InjectResource\\Fonts\\MiSans-Bold.ttf",L"\\InjectResource\\"},
 {L"STYLE",L"LatinFont",L"InjectResource\\Fonts\\MiSans-Bold.ttf",L"\\InjectResource\\"}
}};
std::wstring lower(std::wstring s){for(auto& c:s)c=(wchar_t)towlower(c);return s;}
std::wstring trim(std::wstring s){auto a=s.find_first_not_of(L" \t\r\n"),b=s.find_last_not_of(L" \t\r\n");return a==std::wstring::npos?L"":s.substr(a,b-a+1);}
std::string read(fs::path const& p){
 updates::RejectReparsePath(p);std::ifstream f(p,std::ios::binary);if(!f)throw std::runtime_error("ini-read");
 if(fs::file_size(p)>4*1024*1024)throw std::runtime_error("ini-size");
 return {std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>()};
}
void write(fs::path const& p,std::string const& bytes,bool replace=true){
 updates::RejectReparsePath(p);auto temp=p;temp+=L"."+NewId()+L".tmp";updates::RejectReparsePath(temp);
 try{std::ofstream f(temp,std::ios::binary|std::ios::trunc);f.write(bytes.data(),bytes.size());f.close();
 if(!f||!MoveFileExW(temp.c_str(),p.c_str(),(replace?MOVEFILE_REPLACE_EXISTING:0)|MOVEFILE_WRITE_THROUGH))throw std::runtime_error("ini-write");
 }catch(...){std::error_code ec;fs::remove(temp,ec);throw;}
}
std::wstring fix(Field const& field,std::wstring value,fs::path const& dir){
 auto fallback=(dir/field.suffix).wstring();auto root=dir.wstring()+L"\\";
 if(value.empty())return fallback;
 std::replace(value.begin(),value.end(),L'/',L'\\');
 auto low=lower(value),mark=lower(field.marker),rootLow=lower(root);
 if(low.starts_with(rootLow)){
  if(SameName(field.key,L"EffectSearchPaths")||SameName(field.key,L"TextureSearchPaths"))return low.ends_with(L"\\**")?value:fallback;
  if(SameName(field.key,L"PresetPath")&&!fs::is_regular_file(fs::path(value)))return fallback;
  return value;
 }
 auto pos=low.find(mark);
 if(pos!=std::wstring::npos){
  auto oldRoot=value.substr(0,pos+1);
  if(oldRoot.find(L',')==std::wstring::npos){
   size_t at=0;auto oldLower=lower(oldRoot);
   while((at=lower(value).find(oldLower,at))!=std::wstring::npos){value.replace(at,oldRoot.size(),root);at+=root.size();}
   if(SameName(field.key,L"EffectSearchPaths")||SameName(field.key,L"TextureSearchPaths"))return lower(value).ends_with(L"\\**")?value:fallback;
   if(SameName(field.key,L"PresetPath")&&!fs::is_regular_file(fs::path(value)))return fallback;
   return value;
  }
 }
 if(SameName(field.key,L"PresetPath")){
  auto name=fs::path(value).filename();if(!name.empty()&&fs::is_regular_file(dir/L"Presets"/name))return (dir/L"Presets"/name).wstring();
 }
 return fallback;
}
std::string rewrite(std::string const& bytes,fs::path const& dir){
 bool bom=bytes.starts_with("\xef\xbb\xbf");auto src=bom?bytes.substr(3):bytes;
 if(src.find('\0')!=std::string::npos||(!src.empty()&&!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,src.data(),(int)src.size(),nullptr,0)))throw std::runtime_error("ini-encoding");
 auto w=std::wstring(winrt::to_hstring(src).c_str());std::wstring nl=w.find(L"\r\n")!=std::wstring::npos?L"\r\n":L"\n";
 std::wistringstream in(w);std::wstring out,section,line;std::array<bool,8> seen{};
 auto addMissing=[&]{for(size_t i=0;i<fields.size();++i)if(!seen[i]&&SameName(section,fields[i].section)){
  out+=std::wstring(fields[i].key)+L"="+(dir/fields[i].suffix).wstring()+nl;seen[i]=true;
 }};
 while(std::getline(in,line)){
  if(!line.empty()&&line.back()==L'\r')line.pop_back();auto t=trim(line);
  if(t.size()>2&&t.front()==L'['&&t.back()==L']'){addMissing();section=t.substr(1,t.size()-2);}
  else if(auto eq=line.find(L'=');eq!=std::wstring::npos&&!t.empty()&&t[0]!=L';'&&t[0]!=L'#'){
   auto key=trim(line.substr(0,eq));for(size_t i=0;i<fields.size();++i)if(SameName(section,fields[i].section)&&SameName(key,fields[i].key)){
    auto old=trim(line.substr(eq+1));auto value=fix(fields[i],old,dir);
    if(value!=old)line=line.substr(0,eq+1)+value;seen[i]=true;break;
   }
  }
  out+=line+nl;
 }
 addMissing();
 for(size_t i=0;i<fields.size();++i)if(!seen[i]){
  section=fields[i].section;out+=nl+L"["+section+L"]"+nl;addMissing();
 }
 auto result=winrt::to_string(winrt::hstring(out));return bom?"\xef\xbb\xbf"+result:result;
}
}
std::wstring PrepareIni(fs::path const& root,Profile const& p){
 if(!ValidExe(p.game))throw std::runtime_error("game-executable");
 if(TargetRunning(p.game))return L"游戏运行中，配置检查延后";
 auto dir=Injector(root,p).parent_path();auto missing=shade::missing(dir);if(!missing.empty())throw std::runtime_error("framework-incomplete");
 updates::RejectReparsePath(dir);auto ini=fs::path(p.game).parent_path()/L"ReShade.ini";updates::RejectReparsePath(ini);
 if(!fs::exists(ini)){
  auto builder=dir/L"LauncherResource"/L"INIBuild.exe";updates::RejectReparsePath(builder);
  auto cmd=L"\""+builder.wstring()+L"\"";STARTUPINFOW si{};si.cb=sizeof(si);PROCESS_INFORMATION pi{};
  if(!CreateProcessW(builder.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,dir.c_str(),&si,&pi))throw std::runtime_error("ini-builder-start");
  winrt::handle proc{pi.hProcess},thread{pi.hThread};
  if(WaitForSingleObject(proc.get(),15000)!=WAIT_OBJECT_0){TerminateProcess(proc.get(),ERROR_TIMEOUT);throw std::runtime_error("ini-builder-timeout");}
  DWORD code{};if(!GetExitCodeProcess(proc.get(),&code)||code)throw std::runtime_error("ini-builder-exit");
  auto bytes=rewrite(read(dir/L"ReShade.ini"),dir);
  if(TargetRunning(p.game))return L"游戏已启动，配置检查延后";
  if(!fs::exists(ini)){
   write(ini,bytes,false);
   Log(root,p,L"已生成 ReShade.ini："+ini.wstring());return L"已生成 ReShade.ini";
  }
 }
 auto old=read(ini),next=rewrite(old,dir);
 if(old==next)return L"ReShade.ini 已检查";
 if(TargetRunning(p.game))return L"游戏运行中，配置检查延后";
 auto backup=Data(root)/L"recovery"/p.id/(L"ReShade-"+NewId()+L".ini");updates::RejectReparsePath(backup);fs::create_directories(backup.parent_path());
 if(!CopyFileW(ini.c_str(),backup.c_str(),TRUE))throw std::runtime_error("ini-backup");
 if(TargetRunning(p.game))return L"游戏运行中，配置检查延后";
 write(ini,next);Log(root,p,L"已更新 ReShade.ini 路径，备份："+backup.wstring());return L"ReShade.ini 路径已更新";
}
}

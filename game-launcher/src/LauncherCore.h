#pragma once
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
namespace gas {
namespace fs=std::filesystem;
inline constexpr wchar_t kAppVersion[]=L"v0.3.6-test.2";
struct Profile {std::wstring id,name,game,launch,args,injector,frameworkName;bool shade{},autoWait{};fs::path file;};
enum class UpdateSource { GitHub, GitCode, CNB };
struct Preferences {std::wstring selected;UpdateSource updateSource{UpdateSource::GitHub};bool paneOpen{true},allowTestUpdates{std::wstring_view(kAppVersion).find(L"-test.")!=std::wstring_view::npos};std::vector<std::wstring> order;int windowX{},windowY{},windowWidth{},windowHeight{};bool maximized{};};
fs::path Root();
fs::path Data(fs::path const&);
fs::path Framework(fs::path const&,Profile const&);
fs::path Injector(fs::path const&,Profile const&);
std::wstring NewId();
bool ValidExe(fs::path const&);
bool ValidName(std::wstring const&);
bool SameName(std::wstring const&,std::wstring const&);
bool TargetRunning(std::wstring const&);
bool ConfiguredGameRunning(fs::path const&);
std::vector<Profile> LoadProfiles(fs::path const&,std::wstring&);
void SaveProfile(fs::path const&,Profile&);
Preferences LoadPreferences(fs::path const&);
void SavePreferences(fs::path const&,Preferences const&);
void Log(fs::path const&,Profile const&,std::wstring const&);
std::wstring PrepareIni(fs::path const&,Profile const&);
}

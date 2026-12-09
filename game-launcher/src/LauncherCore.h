#pragma once
#include <filesystem>
#include <string>
#include <vector>
namespace gas {
namespace fs=std::filesystem;
inline constexpr wchar_t kAppVersion[]=L"v1.0.0-test.20";
inline constexpr double kGameIconSize=36.0;
inline constexpr double kNavigationItemHeight=56.0;
inline constexpr double kExpandedPaneWidth=188.0;
inline constexpr double kCompactPaneWidth=64.0;
struct Profile {std::wstring id,name,game,launch,args,injector,frameworkName;bool shade{},autoWait{},genshin{};fs::path file;};
enum class UpdateSource { GitHub, CNB };
enum class CloseBehavior { Ask, Tray, Exit };
struct Preferences {std::wstring selected;bool paneOpen{true},sizeLocked{};UpdateSource updateSource{UpdateSource::GitHub};bool allowTestUpdates{std::wstring(kAppVersion).find(L"-test.")!=std::wstring::npos};std::vector<std::wstring> order;CloseBehavior closeBehavior{CloseBehavior::Ask};};
fs::path Root();
fs::path Data(fs::path const&);
fs::path FpsPackages(fs::path const&);
fs::path FpsPlugin(fs::path const&);
fs::path ShadePackages(fs::path const&);
fs::path ShadePlugins(fs::path const&);
bool MigrateComponentLayout(fs::path const&);
fs::path Framework(fs::path const&,Profile const&);
fs::path Injector(fs::path const&,Profile const&);
std::wstring NewId();
bool ValidExe(fs::path const&);
bool ValidName(std::wstring const&);
bool SameName(std::wstring const&,std::wstring const&);
bool TargetRunning(std::wstring const&,bool fresh=true);
void RotateLog(fs::path const&) noexcept;
bool ConfiguredGameRunning(fs::path const&);
std::vector<Profile> LoadProfiles(fs::path const&,std::wstring&);
void SaveProfile(fs::path const&,Profile&);
Preferences LoadPreferences(fs::path const&,std::wstring* warning=nullptr);
void SavePreferences(fs::path const&,Preferences const&);
void Log(fs::path const&,Profile const&,std::wstring const&);
std::wstring PrepareIni(fs::path const&,Profile const&);
}

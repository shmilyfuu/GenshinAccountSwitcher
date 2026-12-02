#pragma once
#include "LauncherCore.h"
#include <windows.h>
#include <functional>
namespace gas {
enum class Stage{Idle,Ready,Armed,Game,Running};
class Session {
public:
 Profile profile;fs::path root;Stage stage{Stage::Idle};std::wstring status{L"等待操作"};bool paused{};
 std::function<bool(Session const&)> conflict;
 Session(fs::path r,Profile p):profile(std::move(p)),root(std::move(r)){}
 ~Session(){stopInjector(true);}
 Session(Session const&)=delete;
 bool wantsAuto()const{return profile.shade&&profile.autoWait;}
 bool busy()const{return stage!=Stage::Idle;}
 void begin();void tick();void changeAuto();void stop();
private:
 HANDLE child{},pipeRead{};ULONGLONG deadline{},idleAfter{};FILETIME oldLog{};fs::path gameLog;bool withShade{},confirmed{},launchOnReady{};std::string output;
 void show(std::wstring const&);bool gameRunning();bool freshLog();void stopInjector(bool);bool startProgram(fs::path const&,std::wstring const&);bool startInjector(fs::path const&);void readOutput();bool ready();void reset(std::wstring const&,bool=true);void pauseAuto(std::wstring const&,bool=true);bool launchConfig(fs::path&,std::wstring&);void observeGame(bool);void beginGame();bool arm(bool);
};
}

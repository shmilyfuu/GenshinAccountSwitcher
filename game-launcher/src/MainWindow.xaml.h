#pragma once
#include "MainWindow.g.h"
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include "LauncherCore.h"
#include "Session.h"
#include "UpdateSupport.h"
namespace winrt::GameLauncher::implementation {
struct MainWindow:MainWindowT<MainWindow>{
    MainWindow();
    void OnLoaded(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnAddClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnRenameClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnDeleteClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnGameBrowse(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnLaunchBrowse(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnLaunchClear(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnArgumentsLostFocus(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnShadeToggled(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnWaitToggled(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnInjectorBrowse(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnUseLocal(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnInstallShade(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnResourceClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnLogsClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnStartClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnCheckClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnSourceChanged(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnTestUpdatesToggled(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnDataClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OnCancelClick(IInspectable const&,Microsoft::UI::Xaml::RoutedEventArgs const&);
private:
    std::filesystem::path root;
    gas::Preferences prefs;
    std::vector<std::unique_ptr<gas::Session>> sessions;
    gas::Session* current{};
    Microsoft::UI::Dispatching::DispatcherQueueTimer timer{nullptr},updateTimer{nullptr};
    std::shared_ptr<gas::updates::DownloadControl> control;
    std::optional<gas::updates::Package> latestShade;
    std::wstring offered,draggedId;
    Microsoft::UI::Dispatching::DispatcherQueueTimer profileDragTimer{nullptr};
    POINT dragStartScreen{};
    Windows::Foundation::Point dragStartRoot{};
    bool profileDragging{};
    bool initialized{},syncing{},dialogOpen{},checking{},installing{},closing{},handoff{};
    HWND Hwnd();
    std::wstring Browse();
    void Open(std::filesystem::path const&);
    void StorePrefs();
    void AddSession(gas::Profile);
    bool Conflict(gas::Session const&)const;
    void RebuildNav();
    void RestoreWindow();
    void SaveWindow();
    void MoveProfile(std::wstring const&,std::wstring const&,bool);
    void BeginProfileDrag(std::wstring const&,Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const&);
    void TrackProfileDrag();
    void EndProfileDrag();
    void Select(gas::Session*);
    void ShowSettings();
    void RefreshFields();
    void RefreshState();
    void RefreshSource();
    void SaveArguments();
    bool Save(gas::Profile);
    void Tick();
    bool RunningOrLaunching()const;
    void SetProgress(std::wstring const&,double);
    void FinishProgress();
    gas::updates::Progress Reporter(std::shared_ptr<gas::updates::DownloadControl> const&);
    winrt::Windows::Foundation::IAsyncOperation<bool> Dialog(std::wstring const&,std::wstring const&,std::wstring const& action={});
    winrt::fire_and_forget EditAsync(bool);
    winrt::fire_and_forget DeleteAsync();
    winrt::fire_and_forget CheckAsync(bool);
    winrt::fire_and_forget UpdateAsync(gas::updates::Package);
    winrt::fire_and_forget InstallAsync();
};
}
namespace winrt::GameLauncher::factory_implementation{
struct MainWindow:MainWindowT<MainWindow,implementation::MainWindow>{};
}

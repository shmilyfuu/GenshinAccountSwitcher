#include "pch.h"
#include "MainWindow.xaml.h"
#include <algorithm>
#include <cmath>
#include <objbase.h>
using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Media;
using namespace Windows::UI;
namespace fs=std::filesystem;
namespace {
    SolidColorBrush MakeBrush(uint8_t a, uint8_t r, uint8_t g, uint8_t b)
    {
        return SolidColorBrush(Color{ a, r, g, b });
    }

    Thickness MakeThickness(double l, double t, double r, double b)
    {
        return Thickness{ l, t, r, b };
    }

    hstring H(std::wstring const& value) { return hstring(value); }

    std::wstring Trim(std::wstring value)
    {
        auto first = value.find_first_not_of(L" \t\r\n");
        if (first == std::wstring::npos) return {};
        auto last = value.find_last_not_of(L" \t\r\n");
        return value.substr(first, last - first + 1);
    }

    std::wstring GuidFileStem(GUID const& id)
    {
        wchar_t buffer[64]{};
        if (StringFromGUID2(id, buffer, static_cast<int>(std::size(buffer))) <= 0) return {};
        std::wstring text(buffer);
        if (text.size() >= 2 && text.front() == L'{' && text.back() == L'}')
            text = text.substr(1, text.size() - 2);
        return text;
    }
}


namespace winrt::GameLauncher::implementation {
    bool MainWindow::IdentitySnapshotEquals(gas::RegistrySnapshot const& a, gas::RegistrySnapshot const& b) noexcept
    {
        return a.adl.ContentEquals(b.adl) && a.lastUid.ContentEquals(b.lastUid);
    }

    gas::CurrentState MainWindow::ClassifyProbe(gas::CurrentProbe const& probe, bool gameRunning)
    {
        gas::CurrentState state;
        state.uid = probe.uid;
        state.hasAdl = probe.snapshot.adl.exists && !probe.snapshot.adl.data.empty();
        state.gameRunning = gameRunning;

        if (!state.hasAdl)return state;
        if(probe.ambiguousCredential){state.matchKind=gas::CurrentMatchKind::AmbiguousUid;return state;}

        auto const& accounts = m_core.Accounts();
        if (probe.exactAccountIndex >= 0 && probe.exactAccountIndex < static_cast<int>(accounts.size()))
        {
            auto const& exact = accounts[static_cast<size_t>(probe.exactAccountIndex)];
            if (!probe.uid.empty()&&exact.uid != probe.uid)
            {
                state.matchKind = gas::CurrentMatchKind::Inconsistent;
                return state;
            }
            state.accountIndex = probe.exactAccountIndex;
            state.uid=exact.uid;
            state.matchKind = gas::CurrentMatchKind::ExactCredential;
            return state;
        }

        if (probe.uidMatches.size() == 1)
        {
            state.accountIndex = probe.uidMatches.front();
            state.matchKind = gas::CurrentMatchKind::UniqueUidCredentialChanged;
        }
        else if (probe.uidMatches.size() > 1)
        {
            state.matchKind = gas::CurrentMatchKind::AmbiguousUid;
        }
        return state;
    }

    void MainWindow::RefreshUi(bool rebuildAccounts, bool showRefreshStatus,bool reuseMatch)
    {
        if (!m_initialized) return;
        try
        {
            auto probe = m_core.ProbeCurrent(reuseMatch);
            m_lastRenderedSnapshot = probe.snapshot;
            m_haveRenderedSnapshot = true;
            bool running = m_core.IsGameRunning(!reuseMatch);
            m_currentState = ClassifyProbe(probe, running);
            auto const& accounts = m_core.Accounts();

            CurrentUidText().Text(m_currentState.uid.empty() ? L"UID —" : H(L"UID " + m_currentState.uid));
            credentialStatus.clear();

            switch (m_currentState.matchKind)
            {
            case gas::CurrentMatchKind::ExactCredential:
                if (m_currentState.accountIndex >= 0)
                    CurrentAccountText().Text(H(accounts[static_cast<size_t>(m_currentState.accountIndex)].name));
                break;

            case gas::CurrentMatchKind::UniqueUidCredentialChanged:
                if (m_currentState.accountIndex >= 0)
                    CurrentAccountText().Text(H(accounts[static_cast<size_t>(m_currentState.accountIndex)].name));
                credentialStatus=running
                    ? L"登录信息已变化，游戏退出后将自动同步"
                    : L"登录信息已变化，正在等待自动同步";
                break;

            case gas::CurrentMatchKind::AmbiguousUid:
                CurrentAccountText().Text(L"UID 已保存（存在多条记录）");
                credentialStatus=L"无法自动判断对应记录，请在更多操作中手动处理";
                break;

            case gas::CurrentMatchKind::Inconsistent:
                CurrentAccountText().Text(L"登录状态正在变化…");
                credentialStatus=L"UID 与登录凭据暂时不一致，程序不会自动写入";
                break;

            default:
                if (m_currentState.hasAdl)
                    CurrentAccountText().Text(m_currentState.uid.empty() ? L"未确认账号" : L"未保存账号");
                else
                    CurrentAccountText().Text(L"未检测到登录态");
                break;
            }

            bool showAdd = m_currentState.hasAdl &&
                (m_currentState.matchKind == gas::CurrentMatchKind::None);
            AddButton().Visibility(showAdd ? Visibility::Visible : Visibility::Collapsed);
            const bool currentSaved = m_currentState.accountIndex >= 0 &&
                (m_currentState.matchKind == gas::CurrentMatchKind::ExactCredential ||
                 m_currentState.matchKind == gas::CurrentMatchKind::UniqueUidCredentialChanged);
            CurrentAccountPanel().Visibility(currentSaved ? Visibility::Collapsed : Visibility::Visible);

            AccountCountText().Text(H(std::to_wstring(accounts.size()) + L" 个"));
            if (m_selectedIndex >= static_cast<int>(accounts.size())) m_selectedIndex = -1;
            if (m_selectedIndex < 0 && m_currentState.accountIndex >= 0)
                m_selectedIndex = m_currentState.accountIndex;

            if (rebuildAccounts) RebuildAccounts();

            UpdateButtonStates();
            if (showRefreshStatus) SetStatus(L"状态已刷新。");
        }
        catch (...)
        {
            SetStatus(L"刷新失败：无法读取当前注册表或本地账号数据。");
        }
    }

    GridViewItem MainWindow::BuildAccountItem(int index)
    {
        auto const& account = m_core.Accounts().at(static_cast<size_t>(index));
        GridViewItem item;
        item.HorizontalContentAlignment(HorizontalAlignment::Stretch);
        item.VerticalContentAlignment(VerticalAlignment::Stretch);
        item.MinWidth(0);
        item.MinHeight(0);
        item.Height(52);
        item.Margin(Thickness{ 0 });
        item.HorizontalAlignment(HorizontalAlignment::Stretch);
        item.VerticalAlignment(VerticalAlignment::Top);
        item.Padding(Thickness{ 0 });

        Grid content;
        content.ColumnSpacing(4);
        content.RowSpacing(2);
        content.VerticalAlignment(VerticalAlignment::Center);
        ColumnDefinition nameColumn; nameColumn.Width(GridLength{1,GridUnitType::Star});
        ColumnDefinition badgeColumn; badgeColumn.Width(GridLength{1,GridUnitType::Auto});
        content.ColumnDefinitions().Append(nameColumn);
        content.ColumnDefinitions().Append(badgeColumn);
        RowDefinition nameRow; nameRow.Height(GridLength{1,GridUnitType::Auto});
        RowDefinition uidRow; uidRow.Height(GridLength{1,GridUnitType::Auto});
        content.RowDefinitions().Append(nameRow);
        content.RowDefinitions().Append(uidRow);

        TextBlock name;
        name.Text(H(account.name));
        name.Style(Root().Resources().Lookup(box_value(L"AccountNameTextStyle")).as<Style>());
        name.VerticalAlignment(VerticalAlignment::Center);
        content.Children().Append(name);

        auto badge = winrt::Microsoft::UI::Xaml::Markup::XamlReader::Load(LR"XAML(
<Border xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation"
        Background="{ThemeResource AccentFillColorDefaultBrush}"
        CornerRadius="{ThemeResource ControlCornerRadius}"
        Padding="5,1" VerticalAlignment="Center" Visibility="Collapsed">
    <TextBlock Text="当前账号" FontSize="11" FontWeight="Normal" LineHeight="14" LineStackingStrategy="BlockLineHeight" VerticalAlignment="Center" Foreground="{ThemeResource TextOnAccentFillColorPrimaryBrush}"/>
</Border>
)XAML").as<Border>();
        Grid::SetColumn(badge,1);
        Grid::SetRowSpan(badge,2);
        content.Children().Append(badge);

        TextBlock uid;
        uid.Text(H(L"UID " + account.uid));
        uid.Style(Root().Resources().Lookup(box_value(L"CardCaptionTextStyle")).as<Style>());
        uid.TextTrimming(TextTrimming::CharacterEllipsis);
        Grid::SetRow(uid,1);
        content.Children().Append(uid);

        Button switchAccount;
        switchAccount.Content(box_value(L"切换"));
        switchAccount.FontSize(12);
        switchAccount.Height(28);
        switchAccount.MinHeight(0);
        switchAccount.MinWidth(0);
        switchAccount.Padding(Thickness{8,0,8,0});
        switchAccount.VerticalContentAlignment(VerticalAlignment::Center);
        switchAccount.HorizontalContentAlignment(HorizontalAlignment::Center);
        switchAccount.VerticalAlignment(VerticalAlignment::Center);
        switchAccount.Visibility(Visibility::Collapsed);
        ToolTipService::SetToolTip(switchAccount,box_value(H(L"切换到"+account.name)));
        Grid::SetColumn(switchAccount,1);
        Grid::SetRowSpan(switchAccount,2);
        switchAccount.Click([weak=get_weak(),index](auto const&,auto const&){
            if(auto self=weak.get();self&&index!=self->m_currentState.accountIndex&&!self->IsInteractionBlocked())
                self->SwitchAccountAsync(index);
        });
        content.Children().Append(switchAccount);

        Border card;
        card.Child(content);
        auto resources=Root().Resources();
        auto normal=resources.Lookup(box_value(L"AccountCardSurface")).as<Style>();
        auto hover=resources.Lookup(box_value(L"AccountCardHoverSurface")).as<Style>();
        auto selected=resources.Lookup(box_value(L"AccountCardSelectedSurface")).as<Style>();
        auto selectedHover=resources.Lookup(box_value(L"AccountCardSelectedHoverSurface")).as<Style>();
        card.Style(normal);
        item.Content(card);
        item.PointerEntered([hover,selectedHover](auto const& sender,auto const&){
            auto row=sender.template as<GridViewItem>();
            row.Tag(box_value(true));
            if(auto surface=row.Content().template try_as<Border>())surface.Style(row.IsSelected()?selectedHover:hover);
        });
        auto reset=[normal,selected](auto const& sender,auto const&){
            auto row=sender.template as<GridViewItem>();
            row.Tag(box_value(false));
            if(auto surface=row.Content().template try_as<Border>())surface.Style(row.IsSelected()?selected:normal);
        };
        item.PointerExited(reset);
        item.PointerCanceled(reset);
        ToolTipService::SetToolTip(item,box_value(H(account.name + L"\nUID " + account.uid)));
        return item;
    }

    void MainWindow::UpdateAccountGridLayout()
    {
        auto list=AccountsList();
        const double available=list.ActualWidth();
        if(available<=0)return;
        constexpr double gap=8.0;
        double minimumCardWidth=160.0;
        TextBlock uidMeasure;
        uidMeasure.Style(Root().Resources().Lookup(box_value(L"CardCaptionTextStyle")).as<Style>());
        uidMeasure.TextWrapping(TextWrapping::NoWrap);
        for(auto const& account:m_core.Accounts()){
            uidMeasure.Text(H(L"UID "+account.uid));
            uidMeasure.Measure(Windows::Foundation::Size{1000.0f,100.0f});
            minimumCardWidth=(std::max)(minimumCardWidth,std::ceil(static_cast<double>(uidMeasure.DesiredSize().Width))+82.0);
        }
        const int columns=available>=2*minimumCardWidth+gap?2:1;
        const double scale=Root().XamlRoot()?Root().XamlRoot().RasterizationScale():1.0;
        const double slot=std::floor(available/columns*scale)/scale;
        if(slot<=gap)return;
        if(auto panel=list.ItemsPanelRoot().try_as<ItemsWrapGrid>()){
            if(panel.MaximumRowsOrColumns()!=columns)panel.MaximumRowsOrColumns(columns);
            if(panel.ItemWidth()!=slot)panel.ItemWidth(slot);
        }
        auto items=list.Items();
        for(uint32_t i=0;i<items.Size();++i){
            auto item=items.GetAt(i).try_as<GridViewItem>();
            if(!item)continue;
            const double left=columns==2&&i%2==1?gap/2:0.0;
            const double right=columns==2&&i%2==0?gap/2:0.0;
            item.Margin(Thickness{left,0,right,0});
            item.Width(slot-left-right);
        }
    }

    void MainWindow::RebuildAccounts()
    {
        m_rebuildingAccounts = true;
        AccountsList().Items().Clear();
        for (int i = 0; i < static_cast<int>(m_core.Accounts().size()); ++i)
            AccountsList().Items().Append(BuildAccountItem(i));

        UpdateAccountGridLayout();
        AccountsList().SelectedIndex(m_selectedIndex);
        m_rebuildingAccounts = false;
        RefreshAccountMarkers();
    }

    void MainWindow::RefreshAccountMarkers()
    {
        auto const kind=m_currentState.matchKind;
        const int active=(kind==gas::CurrentMatchKind::ExactCredential ||
            kind==gas::CurrentMatchKind::UniqueUidCredentialChanged) ? m_currentState.accountIndex : -1;
        const bool canSwitch=!IsInteractionBlocked();
        auto items=AccountsList().Items();
        for(uint32_t i=0;i<items.Size();++i)
        {
            auto item=items.GetAt(i).try_as<GridViewItem>();
            if(!item)continue;
            auto card=item.Content().try_as<Border>();
            if(!card)continue;
            auto grid=card.Child().try_as<Grid>();
            if(!grid || grid.Children().Size()<4)continue;
            auto badge=grid.Children().GetAt(1).try_as<Border>();
            auto switchAccount=grid.Children().GetAt(3).try_as<Button>();
            if(!badge||!switchAccount)continue;
            const bool currentAccount=static_cast<int>(i)==active;
            const auto visibility=currentAccount?Visibility::Visible:Visibility::Collapsed;
            if(badge.Visibility()!=visibility)badge.Visibility(visibility);
            const auto switchVisibility=!currentAccount?Visibility::Visible:Visibility::Collapsed;
            if(switchAccount.Visibility()!=switchVisibility)switchAccount.Visibility(switchVisibility);
            if(switchAccount.IsEnabled()!=canSwitch)switchAccount.IsEnabled(canSwitch);
        }
    }

    void MainWindow::OnAccountSelectionChanged(IInspectable const&, SelectionChangedEventArgs const& args)
    {
        auto resources=Root().Resources();
        auto updateStyle=[&](IInspectable const& value,bool selected){
            auto row=value.try_as<GridViewItem>();
            if(!row)return;
            auto card=row.Content().try_as<Border>();
            if(!card)return;
            const bool hover=unbox_value_or<bool>(row.Tag(),false);
            const wchar_t* key=selected
                ? (hover?L"AccountCardSelectedHoverSurface":L"AccountCardSelectedSurface")
                : (hover?L"AccountCardHoverSurface":L"AccountCardSurface");
            card.Style(resources.Lookup(box_value(hstring(key))).as<Style>());
        };
        for(auto const& value:args.RemovedItems())updateStyle(value,false);
        for(auto const& value:args.AddedItems())updateStyle(value,true);
        if (m_rebuildingAccounts) return;
        m_selectedIndex = AccountsList().SelectedIndex();
        UpdateButtonStates();
    }

    bool MainWindow::BackupCredential(gas::AccountProfile const& account)
    {
        try
        {
            auto stem = GuidFileStem(account.id);
            if (stem.empty()) return false;
            auto accountsDir = m_core.DataDirectory() / L"accounts";
            auto source = accountsDir / (stem + L".dat");
            auto previousDir = accountsDir / L"previous";
            auto destination = previousDir / (stem + L".dat");

            std::error_code ec;
            std::filesystem::create_directories(previousDir, ec);
            if (ec || !std::filesystem::exists(source)) return false;
            std::filesystem::copy_file(source, destination,
                std::filesystem::copy_options::overwrite_existing, ec);
            return !ec;
        }
        catch (...) { return false; }
    }

    void MainWindow::RemoveCredentialBackup(gas::AccountProfile const& account) noexcept
    {
        try
        {
            auto stem = GuidFileStem(account.id);
            if (stem.empty()) return;
            std::error_code ec;
            std::filesystem::remove(m_core.DataDirectory() / L"accounts" / L"previous" / (stem + L".dat"), ec);
        }
        catch (...) {}
    }

    fire_and_forget MainWindow::SettleAndReconcileAsync(bool initialPass)
    {
        auto lifetime = get_strong();
        if (m_settlementRunning || m_operationBusy || dialogOpen || closing) co_return;
        m_settlementRunning = true;
        m_settlementFailed = false;
        UpdateButtonStates();

        struct ResetFlag
        {
            MainWindow* owner;
            ~ResetFlag()
            {
                owner->m_settlementRunning = false;
                owner->UpdateButtonStates();
            }
        } reset{ this };

        try
        {
            apartment_context uiContext;
            co_await resume_after(std::chrono::milliseconds(initialPass ? 150 : 450));
            co_await uiContext;

            if (m_core.IsGameRunning() || closing) co_return;
            for(auto const& s:sessions)if(IsGenshin(s.get())&&(s->stage==gas::Stage::Game||s->stage==gas::Stage::Running))co_return;

            std::optional<gas::CurrentProbe> previous;
            std::optional<gas::CurrentProbe> settled;

            for (int i = 0; i < 10; ++i)
            {
                auto probe = m_core.ProbeCurrent();
                auto state = ClassifyProbe(probe, false);

                if (state.matchKind != gas::CurrentMatchKind::Inconsistent && previous &&
                    previous->uid == probe.uid &&
                    IdentitySnapshotEquals(previous->snapshot, probe.snapshot))
                {
                    settled = std::move(probe);
                    break;
                }

                previous = std::move(probe);
                co_await resume_after(std::chrono::milliseconds(200));
                co_await uiContext;
                if (m_core.IsGameRunning() || closing) co_return;
            }

            if (!settled)
            {
                m_settlementFailed = true;
                RefreshUi(false, false);
                SetStatus(L"登录状态仍在变化，本次未自动更新。可稍后使用“更多 → 刷新状态”。");
                co_return;
            }

            auto finalState = ClassifyProbe(*settled, false);
            if (finalState.matchKind == gas::CurrentMatchKind::UniqueUidCredentialChanged &&
                finalState.accountIndex >= 0)
            {
                auto account = m_core.Accounts()[static_cast<size_t>(finalState.accountIndex)];
                if (!BackupCredential(account))
                {
                    m_settlementFailed = true;
                    RefreshUi(false, false);
                    SetStatus(L"无法创建上一版登录凭据备份，本次未自动更新。");
                    co_return;
                }

                auto result = m_core.UpdateAccount(finalState.accountIndex, settled->snapshot);
                RefreshUi(false, false);
                if (result.success)
                    SetStatus(L"“" + account.name + L"”的登录信息已自动更新。");
                else
                {
                    m_settlementFailed = true;
                    SetStatus(L"自动更新登录信息失败，已保留上一版凭据。");
                }
                co_return;
            }

            RefreshUi(false, false);
            if (finalState.matchKind == gas::CurrentMatchKind::AmbiguousUid)
                SetStatus(L"当前 UID 对应多条已保存记录，本次未自动更新。");
            else if (finalState.matchKind == gas::CurrentMatchKind::Inconsistent)
            {
                m_settlementFailed = true;
                SetStatus(L"UID 与登录凭据不一致，本次未自动处理。");
            }
            else if (finalState.matchKind == gas::CurrentMatchKind::None && finalState.hasAdl && !finalState.uid.empty())
                SetStatus(L"检测到未保存账号，可在当前账号区域添加。");
            else if (!initialPass && finalState.matchKind == gas::CurrentMatchKind::ExactCredential)
                SetStatus(L"账号状态已同步。");
            else if (!initialPass && finalState.uid.empty())
                SetStatus(L"未检测到可确认的当前 UID，本次未自动处理。");
            else if (initialPass)
                SetStatus(L"");
        }
        catch (...)
        {
            m_settlementFailed = true;
            RefreshUi(false, false);
            SetStatus(L"自动同步登录状态时发生异常，本次未修改已保存账号。");
        }
    }

    fire_and_forget MainWindow::AddCurrentAsync()
    {
        auto lifetime = get_strong();
        if(IsInteractionBlocked()) co_return;
        m_operationBusy=true;UpdateButtonStates();
        struct BusyGuard {MainWindow* owner;~BusyGuard(){owner->m_operationBusy=false;owner->UpdateButtonStates();}} guard{this};
        std::wstring failure;
        try
        {
            if (m_core.IsGameRunning())
            {
                co_await ShowMessageAsync(L"无法添加", L"原神正在运行。请完全退出游戏后再保存当前登录态。");
                co_return;
            }

            auto probe = m_core.ProbeCurrent();
            auto state = ClassifyProbe(probe, false);
            if (state.matchKind == gas::CurrentMatchKind::Inconsistent)
            {
                co_await ShowMessageAsync(L"登录状态尚未确认", L"当前 UID 与登录凭据暂时不一致，请稍后刷新后再添加。");
                co_return;
            }
            if (!probe.snapshot.adl.exists || probe.snapshot.adl.data.empty())
            {
                co_await ShowMessageAsync(L"无法添加", L"当前注册表中没有可用的原神登录态。");
                co_return;
            }
            if (state.matchKind == gas::CurrentMatchKind::ExactCredential && probe.exactAccountIndex >= 0)
            {
                m_selectedIndex = probe.exactAccountIndex;
                RefreshUi(true, false);
                co_await ShowMessageAsync(L"已经保存", L"当前登录态已经精确匹配一个已保存账号。");
                co_return;
            }

            std::wstring uid = probe.uid;
            if (uid.empty())
            {
                auto input = co_await PromptTextAsync(
                    L"输入 UID",
                    L"当前注册表没有可解析的 UID。请输入这个账号的 UID，仅用于本工具账号标识：",
                    L"", L"例如：123456789");
                uid = Trim(input.c_str());
                if (!gas::AppCore::IsNumericUid(uid))
                {
                    if (!uid.empty()) co_await ShowMessageAsync(L"UID 无效", L"UID 需要由 6–12 位数字组成。");
                    co_return;
                }

                if (probe.exactAccountIndex >= 0 &&
                    probe.exactAccountIndex < static_cast<int>(m_core.Accounts().size()) &&
                    m_core.Accounts()[static_cast<size_t>(probe.exactAccountIndex)].uid == uid)
                {
                    m_selectedIndex = probe.exactAccountIndex;
                    RefreshUi(true, false);
                    co_await ShowMessageAsync(L"已经保存", L"当前登录凭据与该 UID 的已保存账号完全一致。");
                    co_return;
                }
            }

            std::vector<int> uidMatches = probe.uidMatches;
            if (probe.uid.empty())
            {
                uidMatches.clear();
                for (int i = 0; i < static_cast<int>(m_core.Accounts().size()); ++i)
                {
                    if (m_core.Accounts()[static_cast<size_t>(i)].uid == uid)
                        uidMatches.push_back(i);
                }
            }

            if (uidMatches.size() == 1)
            {
                int existingIndex = uidMatches.front();
                auto existing = m_core.Accounts()[static_cast<size_t>(existingIndex)];
                ContentDialog dialog;
                dialog.XamlRoot(Root().XamlRoot());
                dialog.Title(box_value(L"检测到相同 UID"));
                TextBlock text;
                text.Text(H(L"UID " + uid + L" 已保存为“" + existing.name +
                    L"”，当前登录凭据与保存快照不同。\n\n可以更新现有记录，也可以另存一条新记录。"));
                text.TextWrapping(TextWrapping::Wrap);
                dialog.Content(text);
                dialog.PrimaryButtonText(L"更新现有记录");
                dialog.SecondaryButtonText(L"另存一条");
                dialog.CloseButtonText(L"取消");
                auto choice = co_await dialog.ShowAsync();
                if (choice == ContentDialogResult::Primary)
                {
                    if (!BackupCredential(existing))
                    {
                        co_await ShowMessageAsync(L"更新失败", L"无法创建上一版登录凭据备份，已停止更新。");
                        co_return;
                    }
                    auto result = m_core.UpdateAccount(existingIndex, probe.snapshot);
                    m_selectedIndex = existingIndex;
                    RefreshUi(true, false);
                    co_await ShowMessageAsync(result.success ? L"更新完成" : L"更新失败", result.message);
                    co_return;
                }
                if (choice != ContentDialogResult::Secondary) co_return;
            }
            else if (uidMatches.size() > 1 &&
                !(co_await ConfirmAsync(
                    L"存在多条相同 UID 记录",
                    L"当前 UID 在已保存账号中有多条记录。继续后会把当前登录态另存为新记录。",
                    L"继续另存")))
            {
                co_return;
            }

            auto nameInput = co_await PromptTextAsync(
                L"添加当前账号",
                L"当前 UID：" + uid + L"\n请输入账号昵称：",
                L"", L"例如：主账号");
            auto name = Trim(nameInput.c_str());
            if (name.empty()) co_return;

            m_selectedIndex = m_core.SaveNewAccount(name, uid, probe.snapshot);
            RefreshUi(true, false);
            SetStatus(L"账号已添加。");
        }
        catch (...)
        {
            failure = L"保存当前账号时发生异常。请确认游戏已经完全退出，并检查程序目录写入权限。";
        }
        if (!failure.empty()) co_await ShowMessageAsync(L"添加失败", failure);
    }

    fire_and_forget MainWindow::UpdateSelectedAsync()
    {
        auto lifetime = get_strong();
        if(IsInteractionBlocked()) co_return;
        m_operationBusy=true;UpdateButtonStates();
        struct BusyGuard {MainWindow* owner;~BusyGuard(){owner->m_operationBusy=false;owner->UpdateButtonStates();}} guard{this};
        if (m_selectedIndex < 0 || m_selectedIndex >= static_cast<int>(m_core.Accounts().size())) co_return;
        if (m_core.IsGameRunning())
        {
            co_await ShowMessageAsync(L"无法更新", L"原神正在运行。登录信息会在游戏退出后自动同步；如需手动更新，请先完全退出游戏。");
            co_return;
        }

        auto account = m_core.Accounts()[static_cast<size_t>(m_selectedIndex)];
        if (!(co_await ConfirmAsync(
            L"更新登录态",
            L"确定用当前注册表登录态更新“" + account.name + L"”吗？\nUID：" + account.uid,
            L"更新"))) co_return;

        std::wstring failure;
        try
        {
            auto probe = m_core.ProbeCurrent();
            auto state = ClassifyProbe(probe, false);
            if (state.matchKind == gas::CurrentMatchKind::Inconsistent)
            {
                co_await ShowMessageAsync(L"更新失败", L"当前 UID 与登录凭据不一致，已停止更新。");
                co_return;
            }
            if (!BackupCredential(account))
            {
                co_await ShowMessageAsync(L"更新失败", L"无法创建上一版登录凭据备份，已停止更新。");
                co_return;
            }
            auto result = m_core.UpdateAccount(m_selectedIndex, probe.snapshot);
            RefreshUi(true, false);
            co_await ShowMessageAsync(result.success ? L"更新完成" : L"更新失败", result.message);
        }
        catch (...)
        {
            failure = L"无法读取当前注册表登录态。";
        }
        if (!failure.empty()) co_await ShowMessageAsync(L"更新失败", failure);
    }

    fire_and_forget MainWindow::RenameSelectedAsync()
    {
        auto lifetime = get_strong();
        if(IsInteractionBlocked()) co_return;
        m_operationBusy=true;UpdateButtonStates();
        struct BusyGuard {MainWindow* owner;~BusyGuard(){owner->m_operationBusy=false;owner->UpdateButtonStates();}} guard{this};
        if (m_selectedIndex < 0 || m_selectedIndex >= static_cast<int>(m_core.Accounts().size())) co_return;
        auto oldName = m_core.Accounts()[static_cast<size_t>(m_selectedIndex)].name;
        auto input = co_await PromptTextAsync(L"重命名账号", L"当前账号："+oldName+L"\nUID："+m_core.Accounts()[static_cast<size_t>(m_selectedIndex)].uid+L"\n请输入新的账号昵称：", oldName, L"");
        auto name = Trim(input.c_str());
        if (name.empty() || name == oldName) co_return;
        auto result = m_core.RenameAccount(m_selectedIndex, name);
        RefreshUi(true, false);
        co_await ShowMessageAsync(result.success ? L"重命名完成" : L"重命名失败", result.message);
    }

    fire_and_forget MainWindow::DeleteSelectedAsync()
    {
        auto lifetime = get_strong();
        if(IsInteractionBlocked()) co_return;
        m_operationBusy=true;UpdateButtonStates();
        struct BusyGuard {MainWindow* owner;~BusyGuard(){owner->m_operationBusy=false;owner->UpdateButtonStates();}} guard{this};
        if (m_selectedIndex < 0 || m_selectedIndex >= static_cast<int>(m_core.Accounts().size())) co_return;
        auto account = m_core.Accounts()[static_cast<size_t>(m_selectedIndex)];
        if (!(co_await ConfirmAsync(
            L"删除账号",
            L"确定删除“" + account.name + L"”吗？\n\n只会删除本工具保存的本地快照。",
            L"删除"))) co_return;

        auto result = m_core.DeleteAccount(m_selectedIndex);
        if (result.success) RemoveCredentialBackup(account);
        m_selectedIndex = -1;
        RefreshUi(true, false);
        co_await ShowMessageAsync(result.success ? L"删除完成" : L"删除失败", result.message);
    }

    fire_and_forget MainWindow::SwitchAccountAsync(int targetIndex)
    {
        auto lifetime = get_strong();
        if (targetIndex < 0 || targetIndex >= static_cast<int>(m_core.Accounts().size())) co_return;
        if (targetIndex == m_currentState.accountIndex) co_return;
        if (IsInteractionBlocked())
        {
            co_await ShowMessageAsync(L"无法切换", L"游戏运行中、账号状态同步中或已有操作正在进行。");
            co_return;
        }
        m_operationBusy = true;
        UpdateButtonStates();
        struct BusyGuard
        {
            MainWindow* window;
            ~BusyGuard() { window->m_operationBusy = false; window->UpdateButtonStates(); }
        } busy{ this };

        auto account = m_core.Accounts()[static_cast<size_t>(targetIndex)];
        gas::RegistrySnapshot before{};
        bool haveBefore = false;
        try
        {
            before = m_core.ProbeCurrent().snapshot;
            haveBefore = true;
        }
        catch (...) {}

        auto result = m_core.SwitchAccount(targetIndex);
        if (!result.success)
        {
            std::wstring rollbackText;
            if (haveBefore)
            {
                try
                {
                    auto after = m_core.ProbeCurrent().snapshot;
                    if (!IdentitySnapshotEquals(before, after))
                    {
                        auto rollback = m_core.RestoreLastSnapshot();
                        rollbackText = rollback.success
                            ? L"\n\n检测到注册表发生部分变化，已自动恢复切换前状态。"
                            : L"\n\n检测到注册表发生部分变化，自动恢复失败。可在“更多”中再次尝试恢复。";
                    }
                }
                catch (...) {}
            }
            RefreshUi(false, false);
            co_await ShowMessageAsync(L"切换失败", result.message + rollbackText);
            co_return;
        }

        bool verified=false;
        try
        {
            auto verifyProbe = m_core.ProbeCurrent();
            auto verifyState = ClassifyProbe(verifyProbe, false);
            verified=verifyState.accountIndex==targetIndex&&verifyState.matchKind==gas::CurrentMatchKind::ExactCredential;
        }
        catch (...) {}
        if(!verified)
        {
            RefreshUi(false, false);
            co_await ShowMessageAsync(L"状态复核失败", L"注册表写入后无法确认目标账号，请刷新账号状态后检查当前账号。");
            co_return;
        }
        m_selectedIndex=targetIndex;
        if(AccountsList().SelectedIndex()!=targetIndex)AccountsList().SelectedIndex(targetIndex);
        RefreshUi(false, false);
        SetStatus(L"已切换到“" + account.name + L"”。");
    }

    fire_and_forget MainWindow::RestoreAsync()
    {
        auto lifetime = get_strong();
        if(IsInteractionBlocked()) co_return;
        m_operationBusy=true;UpdateButtonStates();
        struct BusyGuard {MainWindow* owner;~BusyGuard(){owner->m_operationBusy=false;owner->UpdateButtonStates();}} guard{this};
        if (!(co_await ConfirmAsync(
            L"恢复上一次状态",
            L"确定恢复最近一次账号切换前保存的注册表快照吗？该功能主要用于切换异常后的人工恢复。",
            L"恢复"))) co_return;

        auto result = m_core.RestoreLastSnapshot();
        RefreshUi(false, false);
        co_await ShowMessageAsync(result.success ? L"恢复完成" : L"恢复失败", result.message);
    }

    winrt::Windows::Foundation::IAsyncOperation<hstring> MainWindow::PromptTextAsync(
        std::wstring const& title,
        std::wstring const& message,
        std::wstring const& initial,
        std::wstring const& placeholder)
    {
        StackPanel panel;
        panel.Spacing(10);
        TextBlock description;
        description.Text(H(message));
        description.TextWrapping(TextWrapping::Wrap);
        panel.Children().Append(description);
        TextBox input;
        input.Text(H(initial));
        input.PlaceholderText(H(placeholder));
        panel.Children().Append(input);

        ContentDialog dialog;
        dialog.XamlRoot(Root().XamlRoot());
        dialog.Title(box_value(H(title)));
        dialog.Content(panel);
        dialog.PrimaryButtonText(L"确定");
        dialog.CloseButtonText(L"取消");
        dialog.DefaultButton(ContentDialogButton::Primary);
        auto result = co_await dialog.ShowAsync();
        if (result != ContentDialogResult::Primary) co_return hstring{};
        co_return input.Text();
    }

    winrt::Windows::Foundation::IAsyncOperation<bool> MainWindow::ConfirmAsync(
        std::wstring const& title,
        std::wstring const& message,
        std::wstring const& primary)
    {
        ContentDialog dialog;
        dialog.XamlRoot(Root().XamlRoot());
        dialog.Title(box_value(H(title)));
        TextBlock text;
        text.Text(H(message));
        text.TextWrapping(TextWrapping::Wrap);
        dialog.Content(text);
        dialog.PrimaryButtonText(H(primary));
        dialog.CloseButtonText(L"取消");
        dialog.DefaultButton(ContentDialogButton::Primary);
        auto result = co_await dialog.ShowAsync();
        co_return result == ContentDialogResult::Primary;
    }

    winrt::Windows::Foundation::IAsyncAction MainWindow::ShowMessageAsync(
        std::wstring const& title,
        std::wstring const& message)
    {
        ContentDialog dialog;
        dialog.XamlRoot(Root().XamlRoot());
        dialog.Title(box_value(H(title)));
        TextBlock text;
        text.Text(H(message));
        text.TextWrapping(TextWrapping::Wrap);
        dialog.Content(text);
        dialog.CloseButtonText(L"确定");
        co_await dialog.ShowAsync();
    }



bool MainWindow::IsGenshin(gas::Session const* s) const{
    return s&&(s->profile.genshin||gas::SameName(fs::path(s->profile.game).filename().wstring(),L"YuanShen.exe"));
}
void MainWindow::InitializeAccounts(){
    m_core.Initialize();m_initialized=true;
    if(std::none_of(sessions.begin(),sessions.end(),[this](auto const& s){return IsGenshin(s.get());})){
        gas::Profile p;p.id=gas::NewId();p.name=L"原神";p.genshin=true;p.game=m_core.ResolveGameExecutable();p.frameworkName=L"YuanShen";
        for(unsigned i=2;fs::exists(gas::Data(root)/L"configs"/(p.name+L".json"));++i)p.name=L"原神 "+std::to_wstring(i);
        if(fs::exists(gas::ShadePlugins(root)/L"inject.exe")&&!fs::exists(gas::ShadePlugins(root)/L"YuanShen"/L"inject.exe"))p.injector=(gas::ShadePlugins(root)/L"inject.exe").wstring();
        p.shade=m_core.LocalReShadeEnabled();p.autoWait=m_core.LocalReShadeAutoWait();
        gas::SaveProfile(root,p);AddSession(std::move(p));
    }
    m_gameWasRunning=m_core.IsGameRunning();
    m_componentsChecked=true;m_fpsComponentInstalled=m_core.FpsMissingFiles().empty();
    InitializeFpsControls();RefreshUi(true,false);
    if(!m_gameWasRunning)SettleAndReconcileAsync(true);
}
void MainWindow::RefreshAccountLayout(){
    const bool show=IsGenshin(current);
    AccountPane().Visibility(show?Visibility::Visible:Visibility::Collapsed);
    FpsPane().Visibility(show?Visibility::Visible:Visibility::Collapsed);
    for(auto const& item:{AccountRefreshItem(),UpdateMenuItem(),RenameMenuItem(),DeleteMenuItem(),RestoreMenuItem()})item.Visibility(show?Visibility::Visible:Visibility::Collapsed);
    AccountMenuSeparator().Visibility(show?Visibility::Visible:Visibility::Collapsed);
    DeleteProfileItem().Visibility(show?Visibility::Collapsed:Visibility::Visible);
    if(show)RefreshUi(true,false);RefreshStatusBar();
}
bool MainWindow::IsInteractionBlocked() const{
    if(!m_initialized||closing||installing||handoff||dialogOpen||m_operationBusy||m_settlementRunning||m_settlementFailed||m_core.IsGameRunning(false))return true;
    for(auto const& s:sessions)if(IsGenshin(s.get())&&(s->stage==gas::Stage::Ready||s->stage==gas::Stage::Game||s->stage==gas::Stage::Running))return true;
    return false;
}
void MainWindow::UpdateButtonStates(){
    if(!m_initialized)return;
    RefreshStatusBar();
    const bool show=IsGenshin(current),allowed=!IsInteractionBlocked(),selected=m_selectedIndex>=0&&m_selectedIndex<(int)m_core.Accounts().size();
    Navigation().IsEnabled(!installing&&!m_operationBusy);
    if(!show)return;
    RefreshAccountMarkers();
    auto selectedName=selected?m_core.Accounts()[static_cast<size_t>(m_selectedIndex)].name:std::wstring{};
    auto suffix=selected?L"："+selectedName:std::wstring{};
    UpdateMenuItem().Text(H(L"更新登录态"+suffix));
    RenameMenuItem().Text(H(L"重命名账号"+suffix));
    DeleteMenuItem().Text(H(L"删除账号"+suffix));
    AddButton().IsEnabled(allowed);UpdateMenuItem().IsEnabled(allowed&&selected);RenameMenuItem().IsEnabled(allowed&&selected);DeleteMenuItem().IsEnabled(allowed&&selected);RestoreMenuItem().IsEnabled(allowed&&m_core.RecoveryExists());
    AccountRefreshItem().IsEnabled(!m_operationBusy&&!m_settlementRunning&&!installing);
    AccountsList().IsEnabled(!m_operationBusy&&!m_settlementRunning);
    if(current&&(current->stage==gas::Stage::Idle||current->stage==gas::Stage::Armed)){
        StartButton().IsEnabled(allowed&&gas::ValidExe(current->profile.game));
        StartButton().Content(box_value(m_core.IsGameRunning(false)?L"游戏运行中":L"启动游戏"));
    }
    FpsToggle().IsEnabled(m_componentsChecked&&m_fpsComponentInstalled&&!installing&&!m_operationBusy&&!dialogOpen);
    FpsDownloadButton().IsEnabled(!m_core.IsGameRunning(false)&&!installing&&!checking&&!m_operationBusy);
    FpsNumber().IsEnabled(m_fpsEnabled&&m_fpsComponentInstalled&&!installing&&!m_operationBusy);
    FpsSlider().IsEnabled(FpsNumber().IsEnabled());
}
void MainWindow::AccountTick(){
    if(!m_initialized||closing)return;
    auto now=GetTickCount64();if(now<m_accountNextProbe)return;m_accountNextProbe=now+1000;
    try{
        bool running=m_core.IsGameRunning(false);
        if(running)m_gameWasRunning=true;
        else if(m_gameWasRunning&&!m_operationBusy&&!m_settlementRunning&&!dialogOpen&&!installing){m_gameWasRunning=false;SettleAndReconcileAsync(false);}
        RefreshFpsStatus();
        if(IsGenshin(current)&&!m_operationBusy&&!m_settlementRunning&&!dialogOpen)RefreshUi(false,false,true);
    }catch(...){}
}
void MainWindow::SetStatus(std::wstring const& value){if(IsGenshin(current)){current->status=value;RefreshStatusBar();}}
void MainWindow::OnAccountAddClick(IInspectable const&,RoutedEventArgs const&){AddCurrentAsync();}
void MainWindow::OnAccountUpdateClick(IInspectable const&,RoutedEventArgs const&){UpdateSelectedAsync();}
void MainWindow::OnAccountRenameClick(IInspectable const&,RoutedEventArgs const&){RenameSelectedAsync();}
void MainWindow::OnAccountDeleteClick(IInspectable const&,RoutedEventArgs const&){DeleteSelectedAsync();}
void MainWindow::OnAccountRestoreClick(IInspectable const&,RoutedEventArgs const&){RestoreAsync();}
void MainWindow::OnAccountRefreshClick(IInspectable const&,RoutedEventArgs const&){SettleAndReconcileAsync(true);}
void MainWindow::SetFpsStatus(std::wstring const& value){FpsComponentText().Text(H(value));}
void MainWindow::RefreshLaunchSettingsUi(){m_fpsComponentInstalled=m_core.FpsMissingFiles().empty();UpdateFpsInputs();UpdateButtonStates();}
void MainWindow::OnFpsRepairClick(IInspectable const&,RoutedEventArgs const&){RepairFpsAsync();}
fire_and_forget MainWindow::RepairFpsAsync(){
    auto self=get_strong();
    if(installing||checking||dialogOpen||closing||m_core.IsGameRunning()||m_operationBusy)co_return;
    if(m_fpsWorkerProcess&&WaitForSingleObject(m_fpsWorkerProcess,0)==WAIT_TIMEOUT){co_await Dialog(L"帧率后台正在运行",L"请关闭帧率解锁并等待后台退出后重试。");co_return;}
    installing=true;auto c=std::make_shared<gas::updates::DownloadControl>();control=c;auto report=Reporter(c);
    SetProgress(L"正在修复帧率组件…",-1);RefreshState();
    auto source=prefs.updateSource;
    apartment_context ui;co_await resume_background();auto result=m_core.InstallComponent(true,L"",report,c.get(),source);co_await ui;
    installing=false;FinishProgress();RefreshLaunchSettingsUi();RefreshFpsStatus();if(!closing&&!c->Cancelled())co_await Dialog(result.success?L"修复完成":L"修复失败",result.message);
}

}

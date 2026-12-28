// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "pch.h"
#include "SftpClient.h"
#include "SftpDrop.h"
#include "ForwardListener.h"
#include "../TerminalSettingsModel/CredentialVault.h"
#include "ConnectionSidebar.h"
#include "ConnectionGroup.g.cpp"
#include "ConnectionItem.g.cpp"
#include "RemoteFileItem.g.cpp"
#include "TransferRecord.g.cpp"
#include "ConnectionSidebar.g.cpp"
#include <ctime>
#include "AppLogic.h"
#include "../TerminalSettingsModel/ConnectionStore.h"

namespace winrt::TerminalApp::implementation
{
    using namespace TerminalConnections;
    using Microsoft::Terminal::Settings::Model::CascadiaSettings;
    using Windows::UI::Xaml::Visibility;
    using Windows::UI::Xaml::FocusState;
    using Windows::System::VirtualKey;

    namespace
    {
        hstring directory()
        {
            return CascadiaSettings::SettingsDirectory();
        }

        hstring sshAliasFromCommand(const hstring& command)
        {
            const std::wstring_view line{ command };
            const auto split = line.rfind(L"\" ");
            if (split == line.npos || !line.starts_with(L"\"") || line.find(L'"', 1) != split)
            {
                return {};
            }
            const auto alias = line.substr(split + 2);
            if (!validAlias(alias) || alias.find(L':') != alias.npos ||
                !til::equals_insensitive_ascii(std::filesystem::path{ line.substr(1, split - 1) }.filename().native(), L"ssh.exe"))
            {
                return {};
            }
            return hstring{ alias };
        }

        // Up/Down in a grouped ListView normally stop at each focusable header.
        // Keep the card-to-card path and let Left move to the group's button.
        void navigateGroups(const Windows::UI::Xaml::Controls::ListView& list, const Windows::UI::Xaml::Input::KeyRoutedEventArgs& e) try
        {
            using namespace Windows::UI::Xaml::Controls;
            const auto key = e.Key();
            if (key != VirtualKey::Left && key != VirtualKey::Up && key != VirtualKey::Down)
            {
                return;
            }

            const auto row = e.OriginalSource().try_as<ListViewItem>();
            if (!row || !list.ItemsSource().try_as<Windows::UI::Xaml::Data::ICollectionView>())
            {
                return;
            }
            const auto window = Windows::UI::Core::CoreWindow::GetForCurrentThread();
            for (const auto modifier : { VirtualKey::Control, VirtualKey::Shift, VirtualKey::Menu })
            {
                if (window && WI_IsFlagSet(window.GetKeyState(modifier), Windows::UI::Core::CoreVirtualKeyStates::Down))
                {
                    return;
                }
            }

            const auto header = list.GroupHeaderContainerFromItemContainer(row).try_as<ListViewHeaderItem>();
            if (key == VirtualKey::Left)
            {
                if (header)
                {
                    if (const auto button = header.ContentTemplateRoot().try_as<Button>())
                    {
                        e.Handled(button.Focus(FocusState::Keyboard));
                    }
                }
                return;
            }

            const auto items = list.Items();
            uint32_t index;
            if (!items.IndexOf(row.Content(), index) || (key == VirtualKey::Up ? index == 0 : index + 1 == items.Size()))
            {
                return;
            }
            const auto item = items.GetAt(key == VirtualKey::Up ? index - 1 : index + 1);
            auto next = list.ContainerFromItem(item).try_as<ListViewItem>();
            if (!next)
            {
                list.ScrollIntoView(item);
                list.UpdateLayout();
                next = list.ContainerFromItem(item).try_as<ListViewItem>();
            }
            if (next && list.GroupHeaderContainerFromItemContainer(next) != header && next.Focus(FocusState::Keyboard))
            {
                list.SelectedItem(item);
                e.Handled(true);
            }
        }
        CATCH_LOG();

        void reloadSettings()
        {
            if (auto logic = AppLogic::Current())
            {
                logic->ReloadSettingsThrottled();
            }
        }
    }

    ConnectionGroup::ConnectionGroup(const hstring& key, std::vector<TerminalApp::ConnectionItem>&& members, bool collapsed, bool canToggle) :
        _key{ key },
        _members{ std::move(members) },
        _items{ single_threaded_observable_vector<TerminalApp::ConnectionItem>() },
        _canToggle{ canToggle }
    {
        if (!collapsed)
        {
            _items.ReplaceAll(_members);
        }
    }

    hstring ConnectionGroup::AccessibleName() const
    {
        const auto action = !_canToggle ? L"" : _items.Size() ? L"收起分组 " : L"展开分组 ";
        return action + Label() + L"，" + Count() + L" 个连接";
    }

    void ConnectionGroup::Toggle()
    {
        if (_items.Size())
        {
            _items.Clear();
        }
        else
        {
            _items.ReplaceAll(_members);
        }
        PropertyChanged.raise(*this, Windows::UI::Xaml::Data::PropertyChangedEventArgs{ L"Glyph" });
        PropertyChanged.raise(*this, Windows::UI::Xaml::Data::PropertyChangedEventArgs{ L"AccessibleName" });
    }

    void ConnectionSidebar::SetSettings(const CascadiaSettings& settings)
    {
        _settings = settings;
        _refreshConnections();
        if (!_selectAfterReload.empty())
        {
            if (const auto selected = ConnectionList().SelectedItem())
            {
                ConnectionList().ScrollIntoView(selected);
            }
            else
            {
                ConnectionMessage().Text(L"连接已保存，但未载入。请检查配置。");
            }
            _selectAfterReload.clear();
        }
    }

    hstring ConnectionSidebar::GroupForProfile(const guid& id) const
    {
        const auto it = _profileGroups.find(to_hstring(id));
        return it == _profileGroups.end() ? hstring{} : it->second;
    }

    hstring ConnectionSidebar::_selectedConnection()
    {
        const auto item = ConnectionList().SelectedItem().try_as<TerminalApp::ConnectionItem>();
        return item ? item.Id() : hstring{};
    }

    hstring ConnectionSidebar::_selectedGroup()
    {
        const auto filter = ConnectionGroupFilter();
        const auto selected = filter.SelectedItem();
        return selected && selected != filter.Items().GetAt(0) ? unbox_value<hstring>(selected) : hstring{};
    }

    // Keep disk access out of the search handler. Cache only display data,
    // never the contents of a project's environment.
    void ConnectionSidebar::_refreshConnections() try
    {
        const auto root = load(directory());
        const auto stars = section(root, L"favorites");
        const auto recent = section(root, L"recent");
        const auto items = section(root, L"items");
        const auto sshGroups = section(root, L"sshGroups");
        std::set<hstring> groups;
        for (const auto& entry : section(root, L"groups"))
        {
            groups.insert(entry.Key());
        }

        _rows.clear();
        _profileGroups.clear();
        for (const auto& profile : _settings.ActiveProfiles())
        {
            const auto id = to_hstring(profile.Guid());
            auto label = profile.Name();
            hstring group;
            hstring alias;
            auto searchText = label;
            const auto discovered = profile.Source() == L"Windows.Terminal.SSH";
            if (items.HasKey(id))
            {
                const auto metadata = items.GetNamedObject(id);
                group = metadata.GetNamedString(L"group", L"");
                alias = metadata.GetNamedString(L"ssh", L"");
                // The generator prefixes names for use in the profile menu.
                // The sidebar has a separate line for the group.
                const auto name = metadata.GetNamedString(L"name", L"");
                if (!name.empty() && label == group + L" / " + name)
                {
                    label = name;
                }
            }
            else if (discovered)
            {
                group = sshGroups.GetNamedString(id, L"");
                alias = sshAliasFromCommand(profile.Commandline());
                if (!group.empty())
                {
                    searchText = group + L" / " + label;
                }
            }
            if (!alias.empty() && !matches(label, alias))
            {
                searchText = searchText + L"  ·  " + alias;
            }
            if (!group.empty())
            {
                groups.insert(group);
                _profileGroups.emplace(id, group);
            }
            const auto ssh = discovered || !alias.empty();
            hstring detail = ssh ? L"SSH" : items.HasKey(id) ? L"本地项目" : L"本地配置";
            if (!alias.empty())
            {
                detail = detail + L" · " + alias;
            }
            if (!group.empty())
            {
                detail = group + L" · " + detail;
            }
            _rows.push_back({ winrt::make<ConnectionItem>(id, label, detail, ssh, stars.GetNamedBoolean(id, false)),
                              group, searchText, recent.GetNamedNumber(id, 0) });
        }

        const auto selected = _selectedGroup();
        const auto filter = ConnectionGroupFilter();
        _updatingGroups = true;
        filter.Items().Clear();
        auto selection = box_value(L"全部分组");
        filter.Items().Append(selection);
        for (const auto& group : groups)
        {
            const auto option = box_value(group);
            if (group == selected)
            {
                selection = option;
            }
            filter.Items().Append(option);
        }
        filter.SelectedItem(selection);
        filter.Visibility(groups.empty() ? Visibility::Collapsed : Visibility::Visible);
        _updatingGroups = false;

        std::stable_sort(_rows.begin(), _rows.end(), [&](const Row& a, const Row& b) {
            if (_recentOnly)
            {
                return a.last > b.last;
            }
            return a.item.IsFavorite() != b.item.IsFavorite() ? a.item.IsFavorite() : a.searchText < b.searchText;
        });
        _filterConnections();
    }
    catch (...)
    {
        _updatingGroups = false;
        _profileGroups.clear();
        _rows.clear();
        ConnectionList().ItemsSource(nullptr);
        ConnectionCount().Text(L"");
        ConnectionMessage().Text(L"无法读取 connections.json，请检查文件格式。");
    }

    void ConnectionSidebar::_filterConnections()
    {
        const auto selected = _selectAfterReload.empty() ? _selectedConnection() : _selectAfterReload;
        const auto group = _selectedGroup();
        const auto query = ConnectionSearch().Text();
        // "Recent" is a single chronological list. Preserve the flat list for
        // users who haven't assigned any profiles to groups, too.
        const auto grouped = !_recentOnly && !_profileGroups.empty();
        const auto canToggle = group.empty() && query.empty();
        using Members = std::vector<TerminalApp::ConnectionItem>;
        Members flat;
        std::vector<std::pair<hstring, Members>> groups;
        std::map<hstring, size_t> positions;
        TerminalApp::ConnectionItem selection{ nullptr };
        size_t count = 0;
        for (const auto& row : _rows)
        {
            const auto groupName = grouped ? ConnectionGroup::DisplayName(row.group) : std::wstring_view{ row.group };
            if ((_recentOnly && !row.last) || (!group.empty() && group != row.group) ||
                (!matches(row.searchText, query) && !matches(groupName, query)))
            {
                continue;
            }
            ++count;
            if (row.item.Id() == selected)
            {
                selection = row.item;
                if (!_selectAfterReload.empty())
                {
                    // A newly saved connection must be visible after reload.
                    _collapsedGroups.erase(row.group);
                }
            }
            if (grouped)
            {
                // First appearance preserves the existing favorite-first order.
                const auto [it, inserted] = positions.try_emplace(row.group, groups.size());
                if (inserted)
                {
                    groups.emplace_back(row.group, Members{});
                }
                groups[it->second].second.push_back(row.item);
            }
            else
            {
                flat.push_back(row.item);
            }
        }

        const auto list = ConnectionList();
        if (grouped)
        {
            std::vector<TerminalApp::ConnectionGroup> headers;
            headers.reserve(groups.size());
            for (auto& [key, members] : groups)
            {
                // Filters temporarily reveal matches without changing the saved state.
                const auto collapsed = canToggle && _collapsedGroups.contains(key);
                headers.push_back(winrt::make<ConnectionGroup>(key, std::move(members), collapsed, canToggle));
            }
            Windows::UI::Xaml::Data::CollectionViewSource source;
            source.IsSourceGrouped(true);
            source.ItemsPath(Windows::UI::Xaml::PropertyPath{ L"Items" });
            source.Source(single_threaded_observable_vector<TerminalApp::ConnectionGroup>(std::move(headers)));
            list.ItemsSource(source.View());
        }
        else
        {
            list.ItemsSource(single_threaded_observable_vector<TerminalApp::ConnectionItem>(std::move(flat)));
        }
        ConnectionCount().Text(to_hstring(count) + L" 个连接");
        _selectVisibleConnection(selection, count != 0);
    }

    void ConnectionSidebar::_selectVisibleConnection(const TerminalApp::ConnectionItem& item, const bool hasMatches)
    {
        _pendingRemoval.clear();
        const auto list = ConnectionList();
        const auto items = list.Items();
        uint32_t index;
        if (item && items.IndexOf(item, index))
        {
            list.SelectedItem(item);
        }
        else
        {
            // Never substitute another connection for a saved profile that failed to load.
            list.SelectedItem(items.Size() && _selectAfterReload.empty() ? items.GetAt(0) : nullptr);
        }
        ConnectionMessage().Text(items.Size() ? L"双击或按 Enter 新开标签" :
                                 hasMatches ? L"展开分组以查看连接" : L"没有匹配的连接");
    }

    void ConnectionSidebar::GroupToggleClick(const Windows::Foundation::IInspectable& sender, const Windows::UI::Xaml::RoutedEventArgs&) try
    {
        const auto button = sender.as<Windows::UI::Xaml::Controls::Button>();
        const auto group = button.DataContext().try_as<TerminalApp::ConnectionGroup>();
        if (!group || !group.CanToggle())
        {
            return;
        }
        const auto keyboard = button.FocusState() == FocusState::Keyboard;
        const auto selected = ConnectionList().SelectedItem().try_as<TerminalApp::ConnectionItem>();
        const auto impl = get_self<ConnectionGroup>(group);
        impl->Toggle();
        if (group.Items().Size())
        {
            _collapsedGroups.erase(impl->Key());
        }
        else
        {
            _collapsedGroups.insert(impl->Key());
        }
        _selectVisibleConnection(selected, true);
        // Selecting a fallback card can move keyboard focus to it. A second
        // Enter should toggle the same header, never launch that connection.
        if (keyboard && button.DataContext() == group)
        {
            button.Focus(FocusState::Keyboard);
        }
    }
    catch (...)
    {
        ConnectionMessage().Text(L"无法切换分组，请重试。");
    }

    void ConnectionSidebar::_openConnection() try
    {
        const auto id = _selectedConnection();
        if (id.empty() || !Launch)
        {
            return;
        }
        if (!_settings.FindProfile(guid{ id }) || !Launch(id))
        {
            ConnectionMessage().Text(L"打开失败，请检查配置和目录。");
            return;
        }
        try
        {
            update(directory(), [&](const auto& root) {
                const auto now = clock::now().time_since_epoch().count();
                section(root, L"recent").SetNamedValue(id, JsonValue::CreateNumberValue(static_cast<double>(now)));
            });
            _refreshConnections();
        }
        catch (...)
        {
            ConnectionMessage().Text(L"已打开，但未能保存最近记录。");
        }
    }
    catch (...)
    {
        ConnectionMessage().Text(L"打开失败，请检查配置和目录。");
    }

    hstring ConnectionSidebar::_sshAlias(const hstring& id)
    {
        if (id.empty())
        {
            return {};
        }
        const auto profile = _settings.FindProfile(guid{ id });
        if (!profile || (profile.Source() != source && profile.Source() != L"Windows.Terminal.SSH"))
        {
            return {};
        }
        const auto alias = sshAliasFromCommand(profile.Commandline());
        if (!alias.empty() && profile.Source() == source &&
            section(load(directory()), L"items").GetNamedObject(id).GetNamedString(L"ssh", L"") != alias)
        {
            return {};
        }
        return alias;
    }

    namespace
    {
        bool validFingerprint(std::wstring_view pin)
        {
            // OpenSSH prints 32 SHA-256 bytes as 43 unpadded Base64 characters.
            // The last character encodes four bits, with the low two bits zero.
            constexpr std::wstring_view prefix{ L"SHA256:" };
            constexpr std::wstring_view alphabet{ L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/" };
            return pin.size() == prefix.size() + 43 && pin.starts_with(prefix) &&
                   pin.find_first_not_of(alphabet, prefix.size()) == pin.npos &&
                   alphabet.find(pin.back()) % 4 == 0;
        }

        hstring binding(const hstring& alias, const hstring& host, const hstring& port, const hstring& user, const hstring& pin)
        {
            if (!validAlias(host) || !validPort(port) || user.empty() || !validFingerprint(pin) ||
                std::wstring_view{ user }.find_first_of(L"\r\n") != std::wstring_view::npos)
            {
                return {};
            }
            return alias + L"\n" + host + L"\n" + port + L"\n" + user + L"\n" + pin;
        }

        CredentialVault profileVault(const hstring& id)
        {
            const auto base = wil::ExpandEnvironmentStringsW<std::wstring>(L"%LOCALAPPDATA%");
            THROW_HR_IF(E_INVALIDARG, !std::filesystem::path{ base }.is_absolute());
            return CredentialVault{ std::filesystem::path{ base } / L"TerminalConnections" / L"Vault" / to_hstring(guid{ id }).c_str() };
        }

        hstring sizeText(const SftpClient::Entry& entry)
        {
            if (entry.folder)
            {
                return L"文件夹";
            }
            if (!entry.size)
            {
                return L"—";
            }
            if (*entry.size < 1024)
            {
                return to_hstring(*entry.size) + L" B";
            }
            constexpr std::wstring_view units[]{ L"KiB", L"MiB", L"GiB", L"TiB", L"PiB", L"EiB" };
            auto size = static_cast<double>(*entry.size) / 1024;
            size_t unit = 0;
            while (size >= 1024 && unit + 1 < std::size(units))
            {
                size /= 1024;
                ++unit;
            }
            return hstring{ fmt::format(FMT_COMPILE(L"{:.1f} {}"), size, units[unit]) };
        }

        hstring modifiedText(const SftpClient::Entry& entry)
        {
            if (entry.modified)
            {
                const time_t seconds = *entry.modified;
                tm local{};
                wchar_t buffer[32]{};
                if (localtime_s(&local, &seconds) == 0 && std::wcsftime(buffer, std::size(buffer), L"%Y-%m-%d %H:%M", &local))
                {
                    return hstring{ buffer };
                }
            }
            return L"—";
        }

        void feedback(const Windows::UI::Xaml::Controls::Grid& bar,
                      const Windows::UI::Xaml::Controls::FontIcon& icon,
                      const Windows::UI::Xaml::Controls::TextBlock& label,
                      const hstring& text, const hstring& glyph)
        {
            bar.Visibility(text.empty() ? Visibility::Collapsed : Visibility::Visible);
            icon.Glyph(glyph);
            label.Text(text);
        }
    }

    hstring ConnectionSidebar::_noticeGlyph(Notice kind)
    {
        switch (kind)
        {
        case Notice::Busy:
            return L"\uE895";
        case Notice::Success:
            return L"\uE73E";
        case Notice::Error:
            return L"\uEA39";
        default:
            return L"\uE946";
        }
    }

    void ConnectionSidebar::_toolMessage(const hstring& text, Notice kind)
    {
        feedback(ToolFeedback(), ToolIcon(), ToolMessage(), text, _noticeGlyph(kind));
    }

    void ConnectionSidebar::_forwardMessage(const hstring& text, Notice kind)
    {
        feedback(ForwardFeedback(), ForwardIcon(), ForwardMessage(), text, _noticeGlyph(kind));
    }

    void ConnectionSidebar::_transferState(const hstring& text, Notice kind)
    {
        feedback(TransferFeedback(), TransferIcon(), TransferState(), text, _noticeGlyph(kind));
    }

    void ConnectionSidebar::_selectToolSection()
    {
        const auto credentials = CredentialTab().IsChecked().Value();
        const auto forwards = ForwardTab().IsChecked().Value();
        CredentialSection().Visibility(credentials ? Visibility::Visible : Visibility::Collapsed);
        ForwardSection().Visibility(forwards ? Visibility::Visible : Visibility::Collapsed);
        SftpSection().Visibility(SftpTab().IsChecked().Value() ? Visibility::Visible : Visibility::Collapsed);
        if (!credentials)
        {
            ToolPassword().Password(L"");
        }
        _toolMessage(L"");
        ToolPanel().ChangeView(nullptr, 0.0, nullptr, true);
    }

    void ConnectionSidebar::_focusToolSection()
    {
        const auto tab = CredentialTab().IsChecked().Value() ? CredentialTab() :
                         ForwardTab().IsChecked().Value() ? ForwardTab() : SftpTab();
        tab.Focus(FocusState::Programmatic);
    }

    void ConnectionSidebar::_clearListing()
    {
        RemoteFiles().ItemsSource(nullptr);
        _listedBinding.clear();
        _listedPath.clear();
    }

    void ConnectionSidebar::_setListing(std::vector<TerminalApp::RemoteFileItem>&& files, const hstring& path, const hstring& target)
    {
        // Like the connection cards, expose a collection the XAML ListView can
        // enumerate as inspectable items. Publish the path only after binding.
        RemoteFiles().ItemsSource(single_threaded_observable_vector<TerminalApp::RemoteFileItem>(std::move(files)));
        _listedPath = path;
        _listedBinding = target;
    }

    void ConnectionSidebar::_editRemotePath()
    {
        PathBar().Visibility(Visibility::Collapsed);
        RemotePath().Visibility(Visibility::Visible);
        RemotePath().Focus(FocusState::Programmatic);
        RemotePath().SelectAll();
    }

    void ConnectionSidebar::_setRemotePath(const hstring& path)
    {
        // Only the display splits on '/'. Keep exact prefixes for navigation,
        // including repeated separators, spaces and non-ASCII characters.
        _displayPath = path;
        RemotePath().Text(path);
        const std::wstring_view value{ _displayPath };
        auto crumbs = single_threaded_vector<Windows::Foundation::IInspectable>();
        crumbs.Append(box_value(L"/"));
        _crumbEnds = { 1 };
        for (auto start = value.find_first_not_of(L'/'); start != value.npos;)
        {
            const auto end = value.find(L'/', start);
            crumbs.Append(box_value(hstring{ value.substr(start, end - start) }));
            _crumbEnds.push_back(end == value.npos ? value.size() : end);
            start = value.find_first_not_of(L'/', end);
        }
        RemoteBreadcrumbs().ItemsSource(crumbs);
        Windows::UI::Xaml::Controls::ToolTipService::SetToolTip(PathBar(), box_value(path));
        RemotePath().Visibility(Visibility::Collapsed);
        PathBar().Visibility(Visibility::Visible);
    }

    void ConnectionSidebar::_browse(const hstring& path) try
    {
        if (path.empty() || path.front() != L'/')
        {
            _transferState(L"请输入以 / 开头的绝对远程目录。");
            _editRemotePath();
            return;
        }
        const bool editing = RemotePath().Visibility() == Visibility::Visible;
        if (path != _listedPath)
        {
            _clearListing();
        }
        _setRemotePath(path);
        if (editing)
        {
            FileList().Focus(FocusState::Programmatic);
        }
        _queueFile(FileTask::Kind::List);
    }
    catch (...)
    {
        _transferState(L"无法读取目录，请检查连接配置。");
    }

    void ConnectionSidebar::_openFolder(const TerminalApp::RemoteFileItem& item)
    {
        if (item && item.IsFolder() && !_listedPath.empty() && _listedPath == RemotePath().Text())
        {
            _browse(_listedPath + (_listedPath.back() == L'/' ? L"" : L"/") + item.Name());
        }
    }

    winrt::fire_and_forget ConnectionSidebar::_loadKeyConfig()
    try
    {
        const auto lifetime = get_strong();
        const auto dispatcher = Dispatcher();
        const auto alias = _toolAlias;
        const auto revision = ++_authRevision;
        _activeKey.reset();
        _clearListing();
        ToolPassword().Password(L"");
        _toolMessage(L"正在读取 SSH 配置…", Notice::Busy);
        co_await resume_background();
        std::shared_ptr<const KeyConfig> config;
        try
        {
            config = std::make_shared<KeyConfig>(keyConfig(alias));
        }
        CATCH_LOG();
        co_await wil::resume_foreground(dispatcher);
        if (revision != _authRevision)
        {
            co_return;
        }
        if (!config || config->host.empty() || config->port.empty() || config->user.empty())
        {
            _toolMessage(L"无法读取 SSH 配置，请检查别名。");
            co_return;
        }
        _activeKey = config;
        FileHost().Text(to_hstring(config->host));
        FilePort().Text(to_hstring(config->port));
        FileUser().Text(to_hstring(config->user));
        FilePin().Text(L"");
        ToolStatus().Text(L"当前使用密钥，优先 ssh-agent");
        _toolMessage(L"请填写可信主机指纹，再切换到 SFTP 读取目录。", Notice::Info);
    }
    CATCH_LOG()

    void ConnectionSidebar::_queueFile(FileTask::Kind kind, const std::vector<std::filesystem::path>& uploads)
    {
        const auto endpoint = section(load(directory()), L"sftp").GetNamedObject(_toolId, JsonObject{});
        FileTask task{ _toolId, _toolAlias, _credentialId, FileHost().Text(), FilePort().Text(), FileUser().Text(),
                       FilePin().Text(), RemotePath().Text(), LocalPath().Text(), kind, _activeKey, _authRevision };
        const auto target = binding(task.alias, task.host, task.port, task.user, task.pin);
        const bool matchesIdentity = task.identity ?
            task.identity->host == til::u16u8(task.host) && task.identity->port == til::u16u8(task.port) && task.identity->user == til::u16u8(task.user) :
            !task.key.empty() && target == endpoint.GetNamedString(L"binding", L"");
        if (!matchesIdentity || target.empty() || _sshAlias(task.id) != task.alias ||
            (kind != FileTask::Kind::List && target != _listedBinding))
        {
            _transferState(L"请核对主机、端口、用户名和指纹，选择密钥或保存密码后读取目录。");
            return;
        }
        if (_fileTasks.size() >= MaxWaitingTransfers || task.remote.empty() || task.remote.front() != L'/')
        {
            _transferState(L"请输入绝对远程目录，队列最多等待 64 项。");
            return;
        }
        if (!uploads.empty())
        {
            // Stage every task before publishing the batch or starting the worker.
            std::vector<FileTask> batch;
            const auto prefix = task.remote + (task.remote.back() == L'/' ? L"" : L"/");
            for (const auto& path : uploads)
            {
                task.local = path.c_str();
                task.remote = prefix + hstring{ path.filename().native() };
                batch.emplace_back(task);
            }
            _fileTasks.insert(_fileTasks.end(), std::make_move_iterator(batch.begin()), std::make_move_iterator(batch.end()));
        }
        else
        {
            if (kind != FileTask::Kind::List)
            {
                const std::filesystem::path path{ task.local.c_str() };
                if (!path.is_absolute() || !path.has_filename() || task.remote != _listedPath)
                {
                    _transferState(L"请先读取目标目录，并输入完整本地文件路径。");
                    return;
                }
                const auto item = RemoteFiles().SelectedItem().try_as<TerminalApp::RemoteFileItem>();
                if (kind == FileTask::Kind::Download && (!item || item.IsFolder()))
                {
                    _transferState(L"请选择要下载的文件。");
                    return;
                }
                const auto name = kind == FileTask::Kind::Download ? item.Name() : hstring{ path.filename().native() };
                task.remote = task.remote + (task.remote.back() == L'/' ? L"" : L"/") + name;
            }
            _fileTasks.emplace_back(std::move(task));
        }
        if (!_transferring)
        {
            _processFiles();
        }
        else
        {
            _transferState(L"等待任务数 " + to_hstring(_fileTasks.size()), Notice::Busy);
        }
    }

    winrt::fire_and_forget ConnectionSidebar::_processFiles()
    {
        const auto lifetime = get_strong();
        const auto dispatcher = Dispatcher();
        _transferring = true;
        try
        {
            while (!_fileTasks.empty())
            {
                const auto task = std::move(_fileTasks.front());
                _fileTasks.erase(_fileTasks.begin());
                const auto action = task.kind == FileTask::Kind::List ? L"读取" :
                                    task.kind == FileTask::Kind::Upload ? L"上传" : L"下载";
                const auto label = action + hstring{ L" · " } + task.remote;
                const auto log = TransferLog().Items();
                log.InsertAt(0, winrt::make<TransferRecord>(_noticeGlyph(Notice::Busy), label, task.alias + L" · 处理中"));
                if (log.Size() > 64)
                {
                    log.RemoveAtEnd();
                }

                const auto bar = TransferProgress();
                SafeDispatcherTimer timer;
                const auto progress = std::make_shared<SftpClient::Progress>();
                if (task.id == _toolId && task.revision == _authRevision)
                {
                    _transferState(L"处理中 · " + label, Notice::Busy);
                    bar.Value(0);
                    bar.IsIndeterminate(true);
                    bar.Visibility(Visibility::Visible);
                    if (task.kind != FileTask::Kind::List)
                    {
                        timer.Interval(std::chrono::milliseconds{ 100 });
                        timer.Tick([progress, bar](auto&&, auto&&) {
                            if (const auto total = progress->total.load())
                            {
                                bar.IsIndeterminate(false);
                                bar.Value(100.0 * static_cast<double>(std::min(total, progress->bytes.load())) / static_cast<double>(total));
                            }
                        });
                        timer.Start();
                    }
                }
                std::vector<SftpClient::Entry> entries;
                hstring status{ L"完成" };
                bool success = false;
                co_await resume_background();
                try
                {
                    SftpClient client;
                    const auto actual = client.connect(til::u16u8(task.host), til::u16u8(task.port));
                    if (actual != til::u16u8(task.pin))
                    {
                        status = L"主机指纹不匹配，未发送密码";
                    }
                    else
                    {
                        const auto user = til::u16u8(task.user);
                        if (task.identity)
                        {
                            if (!client.loginKey(*task.identity))
                            {
                                status = L"密钥认证失败，请将加密私钥加载到 ssh-agent 或检查 IdentityFile。";
                                throw std::runtime_error("key authentication");
                            }
                        }
                        else
                        {
                            profileVault(task.id).use(guid{ task.key }, binding(task.alias, task.host, task.port, task.user, task.pin),
                                                  [&](std::string_view secret) { client.login(user, secret); });
                        }
                        const auto path = til::u16u8(task.remote);
                        switch (task.kind)
                        {
                        case FileTask::Kind::List:
                            entries = client.list(path);
                            break;
                        case FileTask::Kind::Upload:
                            client.upload(task.local.c_str(), path, progress.get());
                            break;
                        case FileTask::Kind::Download:
                            client.download(path, task.local.c_str(), progress.get());
                            break;
                        }
                        success = true;
                    }
                }
                catch (...)
                {
                    if (status == L"完成")
                    {
                        status = L"失败，请检查连接、认证、路径或同名文件";
                    }
                }
                co_await wil::resume_foreground(dispatcher);
                timer.Stop();
                bar.IsIndeterminate(false);
                bar.Visibility(Visibility::Collapsed);
                const auto current = task.id == _toolId && task.revision == _authRevision;
                if (current && task.kind == FileTask::Kind::List && task.remote == RemotePath().Text())
                {
                    _clearListing();
                    if (success && task.pin == FilePin().Text() && task.host == FileHost().Text() && task.port == FilePort().Text() && task.user == FileUser().Text())
                    {
                        std::vector<TerminalApp::RemoteFileItem> files;
                        files.reserve(entries.size());
                        for (const auto& entry : entries)
                        {
                            const hstring name{ til::u8u16(entry.name) };
                            if (til::u16u8(name) != entry.name)
                            {
                                continue;
                            }
                            files.push_back(winrt::make<RemoteFileItem>(name, entry.folder, sizeText(entry), modifiedText(entry)));
                        }
                        status = L"已读取 " + to_hstring(files.size()) + L" 项";
                        _setListing(std::move(files), task.remote, binding(task.alias, task.host, task.port, task.user, task.pin));
                    }
                }
                const auto kind = success ? Notice::Success : Notice::Error;
                log.SetAt(0, winrt::make<TransferRecord>(_noticeGlyph(kind), label, task.alias + L" · " + status));
                if (current)
                {
                    _transferState(status, kind);
                }
            }
        }
        catch (...)
        {
            LOG_CAUGHT_EXCEPTION();
            if (dispatcher.HasThreadAccess())
            {
                TransferProgress().IsIndeterminate(false);
                TransferProgress().Visibility(Visibility::Collapsed);
                _transferState(L"无法更新传输状态，请重试。");
            }
        }
        _transferring = false;
    }

    winrt::fire_and_forget ConnectionSidebar::_dropFiles(Windows::UI::Xaml::DragEventArgs args)
    {
        const auto lifetime = get_strong();
        const auto deferral = args.GetDeferral();
        const auto finish = wil::scope_exit([&]() noexcept { try { deferral.Complete(); } CATCH_LOG(); });
        try
        {
            const auto id = _toolId;
            const auto revision = _authRevision;
            const auto path = _listedPath;
            const auto files = co_await args.DataView().GetStorageItemsAsync();
            if (id != _toolId || revision != _authRevision || path.empty() || path != _listedPath ||
                path != RemotePath().Text() || ToolPanel().Visibility() != Visibility::Visible || SftpSection().Visibility() != Visibility::Visible)
            {
                _transferState(L"请先读取要上传到的目录。");
                co_return;
            }
            std::vector<std::filesystem::path> paths;
            if (files.Size() <= MaxWaitingTransfers)
            {
                for (const auto& file : files)
                {
                    paths.emplace_back(file.IsOfType(Windows::Storage::StorageItemTypes::File) ? file.Path().c_str() : L"");
                }
            }
            const auto result = files.Size() > MaxWaitingTransfers ? DropResult::Full : validateDrop(_fileTasks.size(), paths);
            if (result != DropResult::Ready)
            {
                _transferState(result == DropResult::Full ?
                                         L"队列空间不足，整批未上传。最多等待 64 项。" :
                                         L"请只拖入有完整路径的文件，不支持文件夹。整批未上传。");
                co_return;
            }
            _queueFile(FileTask::Kind::Upload, paths);
        }
        catch (...)
        {
            _transferState(L"无法读取拖入的文件。");
        }
    }

    void ConnectionSidebar::_showTools()
    {
        _toolId = _selectedConnection();
        _toolAlias = _sshAlias(_toolId);
        if (_toolAlias.empty())
        {
            ConnectionMessage().Text(L"请选择使用标准 SSH 别名的连接。");
            return;
        }
        ++_authRevision;
        _activeKey.reset();
        _credentialId = section(load(directory()), L"credentials").GetNamedString(_toolId, L"");
        const auto endpoint = section(load(directory()), L"sftp").GetNamedObject(_toolId, JsonObject{});
        FileHost().Text(endpoint.GetNamedString(L"host", _toolAlias));
        FilePort().Text(endpoint.GetNamedString(L"port", L"22"));
        FileUser().Text(endpoint.GetNamedString(L"user", L""));
        FilePin().Text(endpoint.GetNamedString(L"pin", L""));
        _setRemotePath(L"/");
        LocalPath().Text(L"");
        _clearListing();
        _transferState(L"");
        TransferProgress().Visibility(Visibility::Collapsed);
        ToolTarget().Text(L"SSH  /  " + _toolAlias);
        Windows::UI::Xaml::Controls::ToolTipService::SetToolTip(ToolTarget(), box_value(_toolAlias));
        ToolStatus().Text(_credentialId.empty() ? L"未保存凭证" : L"已保存凭证，重新保存将替换");
        ToolErase().IsEnabled(!_credentialId.empty());
        ToolPassword().Password(L"");
        _forwardMessage(L"");
        _refreshForwards();
        ToolLocal().Text(L"");
        ToolRemote().Text(L"");
        ToolHost().Text(L"127.0.0.1");
        ConnectionBrowser().Visibility(Visibility::Collapsed);
        ToolPanel().Visibility(Visibility::Visible);
        const auto tab = !_credentialId.empty() ? SftpTab() : !_forwardEntries.empty() ? ForwardTab() : CredentialTab();
        if (tab.IsChecked().Value())
        {
            _selectToolSection();
        }
        else
        {
            tab.IsChecked(true);
        }
        _focusToolSection();
    }

    void ConnectionSidebar::_refreshForwards()
    {
        const auto group = GroupForProfile(guid{ _toolId });
        ForwardShared().IsEnabled(!group.empty());
        ForwardShared().IsChecked(false);
        ForwardShared().Content(box_value(group.empty() ? hstring{ L"未分组" } : L"应用到分组 · " + group));
        ForwardList().Items().Clear();
        _forwardEntries.clear();
        for (const auto& [port, rule] : forwardRules(load(directory()), _toolId, group))
        {
            _forwardEntries.push_back({ port, rule.host, rule.remote, rule.inherited });
            ForwardList().Items().Append(box_value(port + L" → " + rule.host + L":" + rule.remote + (rule.inherited ? L" · 分组" : L"")));
        }
        _renderForwards();
    }

    void ConnectionSidebar::_changeForward(bool remove)
    {
        const ForwardRule rule{ ToolLocal().Text(), ToolHost().Text(), ToolRemote().Text() };
        if (_sshAlias(_toolId) != _toolAlias || sshToolCommand(_toolAlias, false, rule.local, rule.host, rule.remote).empty())
        {
            _forwardMessage(L"请检查连接、主机和端口。");
            return;
        }
        const bool shared = ForwardShared().IsChecked().Value();
        const hstring scope{ shared ? L"groupForwards" : L"forwards" };
        const auto owner = shared ? GroupForProfile(guid{ _toolId }) : _toolId;
        bool changed = false;
        update(directory(), [&](const auto& root) {
            if (remove)
            {
                const auto entries = section(section(root, scope), owner);
                const auto value = entries.GetNamedObject(rule.local, JsonObject{});
                if (value.GetNamedString(L"host", L"") == rule.host && value.GetNamedString(L"port", L"") == rule.remote)
                {
                    entries.Remove(rule.local);
                    changed = true;
                }
            }
            else
            {
                rule.save(root, scope, owner);
                changed = true;
            }
        });
        _refreshForwards();
        _forwardMessage(!changed ? L"未找到匹配规则，请重新选择。" :
                        remove ? L"已删除。运行中的转发不受影响。" : L"已保存。同端口优先使用本连接规则。",
                        changed ? Notice::Success : Notice::Error);
    }

    void ConnectionSidebar::_renderForwards()
    {
        hstring summary;
        for (const auto& [key, status] : _forwardStates)
        {
            if (key.first == _toolId)
            {
                summary = summary + key.second + L" → " + status.text + L"\n";
            }
        }
        ForwardState().Text(summary);
    }

    winrt::fire_and_forget ConnectionSidebar::_watchForward(Microsoft::Terminal::TerminalConnection::ConptyConnection connection, hstring id, hstring local, hstring target)
    try
    {
        using Microsoft::Terminal::TerminalConnection::ConnectionState;
        const auto weak = get_weak();
        const auto dispatcher = Dispatcher();
        const auto port = static_cast<unsigned short>(_wtoi(local.c_str()));
        const auto key = std::make_pair(id, local);
        // A quick restart can reuse the port before the previous poll observes the exit.
        const auto generation = ++_forwardStates[key].generation;
        bool listened = false;
        for (;;)
        {
            auto self = weak.get();
            if (!self || self->_forwardStates[key].generation != generation)
            {
                co_return;
            }
            const auto state = connection.State();
            const bool ended = state >= ConnectionState::Closing;
            hstring status;
            if (ended)
            {
                status = listened ? L"已停止" : L"启动失败，SSH 已退出，请检查认证和连接";
            }
            else
            {
                const auto handle = reinterpret_cast<HANDLE>(connection.RootProcessHandle());
                const auto pid = handle ? GetProcessId(handle) : 0;
                try
                {
                    const bool listening = pid && ownsLoopbackListener(pid, port);
                    listened |= listening;
                    status = listening ? L"监听中" : L"等待监听，请检查 SSH 标签";
                }
                catch (...)
                {
                    status = L"无法查询监听状态";
                }
            }
            const auto text = target + L" · " + status;
            if (self->_forwardStates[key].text != text)
            {
                self->_forwardStates[key].text = text;
                self->_renderForwards();
            }
            if (ended)
            {
                co_return;
            }
            self = nullptr;
            co_await winrt::resume_after(std::chrono::seconds{ 1 });
            co_await wil::resume_foreground(dispatcher);
        }
    }
    CATCH_LOG()

    void ConnectionSidebar::_runTool(bool sftp)
    {
        const auto command = sshToolCommand(_toolAlias, sftp, ToolLocal().Text(), ToolHost().Text(), ToolRemote().Text());
        _toolMessage(L"");
        if (command.empty())
        {
            if (sftp)
            {
                _toolMessage(L"请重新选择 SSH 连接。");
            }
            else
            {
                _forwardMessage(L"请填写有效主机和 1–65535 的端口号。");
            }
            return;
        }
        if (!sftp)
        {
            _forwardMessage(L"");
            const auto port = static_cast<unsigned short>(_wtoi(ToolLocal().Text().c_str()));
            if (const auto error = checkLoopbackPort(port))
            {
                _forwardMessage(L"启动失败，本机端口被占用或无法绑定，错误码 " + to_hstring(error));
                return;
            }
        }
        Microsoft::Terminal::TerminalConnection::ConptyConnection connection{ nullptr };
        const auto title = sftp ? L"SFTP · " + _toolAlias : L"转发 " + ToolLocal().Text() + L" · " + _toolAlias;
        if (_sshAlias(_toolId) != _toolAlias || !LaunchTool || !LaunchTool(_toolId, hstring{ command }, title, sftp, connection))
        {
            _toolMessage(L"无法启动，请重新选择连接。");
            return;
        }
        ToolPassword().Password(L"");
        if (!sftp)
        {
            _watchForward(connection, _toolId, ToolLocal().Text(), ToolHost().Text() + L":" + ToolRemote().Text());
        }
        else
        {
            _toolMessage(L"请在终端中确认认证和连接结果。", Notice::Info);
        }
    }

    void ConnectionSidebar::_changeCredential(bool remove)
    {
        THROW_HR_IF(E_INVALIDARG, _toolAlias.empty() || _sshAlias(_toolId) != _toolAlias);
        // Scope deletion to the selected profile, even if another GUID is copied into JSON.
        const auto vault = profileVault(_toolId);
        const auto previous = _credentialId;
        const auto target = binding(_toolAlias, FileHost().Text(), FilePort().Text(), FileUser().Text(), FilePin().Text());
        if (!remove && target.empty())
        {
            ToolPassword().Password(L"");
            _toolMessage(L"请检查主机、端口、用户名及 SHA256 指纹。");
            return;
        }
        hstring next;
        auto rollback = wil::scope_exit([&]() noexcept {
            if (!next.empty())
            {
                try
                {
                    vault.erase(guid{ next });
                }
                CATCH_LOG();
            }
        });
        if (!remove)
        {
            auto secret = til::u16u8(ToolPassword().Password());
            const auto wipe = wil::scope_exit([&]() noexcept { SecureZeroMemory(secret.data(), secret.size()); });
            ToolPassword().Password(L"");
            next = to_hstring(vault.store(target, secret));
        }
        update(directory(), [&](const auto& root) {
            const auto credentials = section(root, L"credentials");
            THROW_HR_IF(E_CHANGED_STATE, credentials.GetNamedString(_toolId, L"") != previous);
            const auto endpoints = section(root, L"sftp");
            if (endpoints.HasKey(_toolId))
            {
                endpoints.Remove(_toolId);
            }
            if (!remove)
            {
                JsonObject endpoint;
                put(endpoint, L"binding", target);
                put(endpoint, L"host", FileHost().Text());
                put(endpoint, L"port", FilePort().Text());
                put(endpoint, L"user", FileUser().Text());
                put(endpoint, L"pin", FilePin().Text());
                endpoints.SetNamedValue(_toolId, endpoint);
            }
            if (remove)
            {
                credentials.Remove(_toolId);
            }
            else
            {
                put(credentials, _toolId, next);
            }
        });
        rollback.release();
        _clearListing();
        ++_authRevision;
        _activeKey.reset();
        _credentialId = next;
        ToolErase().IsEnabled(!next.empty());
        ToolStatus().Text(remove ? L"未保存凭证" : L"已保存凭证，重新保存将替换");
        _transferState(L"");
        _toolMessage(remove ? L"已移除凭证。" : L"已保存凭证，可在 SFTP 中读取目录。", Notice::Success);
        if (!previous.empty())
        {
            try
            {
                vault.erase(guid{ previous });
            }
            catch (...)
            {
                _toolMessage(L"引用已更新，但旧凭证文件未能清除。");
            }
        }
    }

    void ConnectionSidebar::RowActionClick(const Windows::Foundation::IInspectable& sender, const Windows::UI::Xaml::RoutedEventArgs&) try
    {
        const auto button = sender.as<Windows::UI::Xaml::Controls::Button>();
        const auto item = button.DataContext().try_as<TerminalApp::ConnectionItem>();
        const auto list = ConnectionList();
        if (!item)
        {
            return;
        }

        list.SelectedItem(item);
        if (list.SelectedItem() != item)
        {
            return;
        }

        const auto action = unbox_value<hstring>(button.Tag());
        if (action == L"open")
        {
            _openConnection();
        }
        else if (action == L"edit")
        {
            _editConnection(false, false);
        }
        else if (action == L"remove")
        {
            _removeConnection();
        }
    }
    catch (...)
    {
        ConnectionMessage().Text(L"读写失败，请检查连接文件或重试。");
    }

    ConnectionSidebar::ConnectionSidebar()
    {
        InitializeComponent();
        const auto bind = [weak = get_weak()](auto action) {
            return [weak, action](auto&&, auto&&) {
                if (const auto self = weak.get())
                {
                    try
                    {
                        action(*self);
                    }
                    catch (...)
                    {
                        self->ConnectionMessage().Text(L"读写失败，请检查连接文件或重试。");
                        self->_toolMessage(L"操作失败，请检查输入或重新打开 SSH 工具。");
                        self->EditorMessage().Text(L"无法保存，请检查输入和文件权限。");
                    }
                }
            };
        };
        ConnectionsToggle().Click(bind([](ConnectionSidebar& self) {
            const auto show = self.ConnectionsBody().Visibility() == Visibility::Collapsed;
            const auto state = show ? Visibility::Visible : Visibility::Collapsed;
            self.ToolPassword().Password(L"");
            self.ConnectionsBody().Visibility(state);
            self.ConnectionsTitle().Visibility(state);
            if (show)
            {
                self._refreshConnections();
                if (self.ToolPanel().Visibility() == Visibility::Visible)
                {
                    self._focusToolSection();
                }
                else if (self.ConnectionEditor().Visibility() == Visibility::Visible)
                {
                    self.EntryName().Focus(FocusState::Programmatic);
                }
                else
                {
                    self.ConnectionSearch().Focus(FocusState::Programmatic);
                }
            }
            else if (self.FocusTerminal)
            {
                self.FocusTerminal();
            }
        }));
        // TextChanged is deferred. Synchronize the selection before Enter or a
        // toolbar action can operate on the previous search result.
        ConnectionSearch().TextChanging(bind([](ConnectionSidebar& self) { self._filterConnections(); }));
        ConnectionGroupFilter().SelectionChanged(bind([](ConnectionSidebar& self) {
            if (!self._updatingGroups)
            {
                self._filterConnections();
            }
        }));
        ConnectionList().SelectionChanged(bind([](ConnectionSidebar& self) {
            const auto item = self.ConnectionList().SelectedItem().try_as<TerminalApp::ConnectionItem>();
            self.FavoriteIcon().Glyph(item && item.IsFavorite() ? L"\uE735" : L"\uE734");
            if (!self._pendingRemoval.empty())
            {
                self._pendingRemoval.clear();
                self.ConnectionMessage().Text(L"双击或按 Enter 新开标签");
            }
        }));
        ConnectionRecent().Click(bind([](ConnectionSidebar& self) {
            self._recentOnly = !self._recentOnly;
            self.ConnectionRecent().Content(box_value(self._recentOnly ? hstring{ L"全部" } : hstring{ L"最近" }));
            self._refreshConnections();
        }));
        const auto enter = [weak = get_weak()](auto&&, const Windows::UI::Xaml::Input::KeyRoutedEventArgs& e) {
            // Let header and inline buttons handle their own keyboard activation.
            if (e.Key() == VirtualKey::Enter && !e.OriginalSource().try_as<Windows::UI::Xaml::Controls::Button>())
            {
                e.Handled(true);
                if (const auto self = weak.get())
                {
                    self->_openConnection();
                }
            }
        };
        ConnectionSearch().KeyDown(enter);
        // ListViewItem handles Enter before it bubbles up to the list.
        ConnectionList().PreviewKeyDown([enter](const Windows::Foundation::IInspectable& sender, const Windows::UI::Xaml::Input::KeyRoutedEventArgs& e) {
            enter(sender, e);
            navigateGroups(sender.as<Windows::UI::Xaml::Controls::ListView>(), e);
        });
        ConnectionList().DoubleTapped([weak = get_weak()](auto&&, const Windows::UI::Xaml::Input::DoubleTappedRoutedEventArgs& e) {
            if (const auto self = weak.get())
            {
                // A double tap on unused space must not launch the selected host.
                const auto list = self->ConnectionList();
                auto target = e.OriginalSource().try_as<Windows::UI::Xaml::DependencyObject>();
                while (target && target != list)
                {
                    if (target.try_as<Windows::UI::Xaml::Controls::Button>() ||
                        target.try_as<Windows::UI::Xaml::Controls::ListViewHeaderItem>())
                    {
                        e.Handled(true);
                        break;
                    }
                    if (const auto container = target.try_as<Windows::UI::Xaml::Controls::ListViewItem>())
                    {
                        if (const auto item = container.Content().try_as<TerminalApp::ConnectionItem>())
                        {
                            list.SelectedItem(item);
                            if (list.SelectedItem() == item)
                            {
                                self->_openConnection();
                            }
                        }
                        e.Handled(true);
                        break;
                    }
                    target = Windows::UI::Xaml::Media::VisualTreeHelper::GetParent(target);
                }
            }
        });
        const auto selectTool = bind([](ConnectionSidebar& self) { self._selectToolSection(); });
        CredentialTab().Checked(selectTool);
        ForwardTab().Checked(selectTool);
        SftpTab().Checked(selectTool);
        EditRemotePath().Click(bind([](ConnectionSidebar& self) { self._editRemotePath(); }));
        RemoteBreadcrumbs().ItemClicked([weak = get_weak()](auto&&, const Microsoft::UI::Xaml::Controls::BreadcrumbBarItemClickedEventArgs& args) {
            if (const auto self = weak.get())
            {
                const auto index = static_cast<size_t>(args.Index());
                if (index < self->_crumbEnds.size())
                {
                    if (index + 1 == self->_crumbEnds.size())
                    {
                        self->_editRemotePath();
                    }
                    else
                    {
                        self->_browse(hstring{ std::wstring_view{ self->_displayPath }.substr(0, self->_crumbEnds[index]) });
                    }
                }
            }
        });
        PathBar().Tapped([weak = get_weak()](auto&&, const Windows::UI::Xaml::Input::TappedRoutedEventArgs& args) {
            if (const auto self = weak.get())
            {
                // The current crumb and empty space also act as the edit affordance.
                auto target = args.OriginalSource().try_as<Windows::UI::Xaml::DependencyObject>();
                while (target && target != self->PathBar())
                {
                    if (target.try_as<Windows::UI::Xaml::Controls::Button>() ||
                        target.try_as<Microsoft::UI::Xaml::Controls::BreadcrumbBarItem>())
                    {
                        return;
                    }
                    target = Windows::UI::Xaml::Media::VisualTreeHelper::GetParent(target);
                }
                self->_editRemotePath();
            }
        });
        RemotePath().PreviewKeyDown([weak = get_weak()](auto&&, const Windows::UI::Xaml::Input::KeyRoutedEventArgs& args) {
            if (const auto self = weak.get())
            {
                if (args.Key() == VirtualKey::Enter)
                {
                    args.Handled(true);
                    self->_browse(self->RemotePath().Text());
                }
                else if (args.Key() == VirtualKey::Escape)
                {
                    args.Handled(true);
                    self->_setRemotePath(self->_displayPath);
                    self->EditRemotePath().Focus(FocusState::Keyboard);
                }
            }
        });
        RemoteFiles().PreviewKeyDown([weak = get_weak()](auto&&, const Windows::UI::Xaml::Input::KeyRoutedEventArgs& args) {
            if (args.Key() == VirtualKey::Enter)
            {
                if (const auto self = weak.get())
                {
                    args.Handled(true);
                    self->_openFolder(self->RemoteFiles().SelectedItem().try_as<TerminalApp::RemoteFileItem>());
                }
            }
        });
        RemoteFiles().DoubleTapped([weak = get_weak()](auto&&, const Windows::UI::Xaml::Input::DoubleTappedRoutedEventArgs& args) {
            if (const auto self = weak.get())
            {
                const auto list = self->RemoteFiles();
                auto target = args.OriginalSource().try_as<Windows::UI::Xaml::DependencyObject>();
                while (target && target != list)
                {
                    if (const auto row = target.try_as<Windows::UI::Xaml::Controls::ListViewItem>())
                    {
                        args.Handled(true);
                        self->_openFolder(row.Content().try_as<TerminalApp::RemoteFileItem>());
                        break;
                    }
                    target = Windows::UI::Xaml::Media::VisualTreeHelper::GetParent(target);
                }
            }
        });

        RemoteFiles().AllowDrop(true);
        RemoteFiles().DragOver([](auto&&, const Windows::UI::Xaml::DragEventArgs& e) {
            using namespace Windows::ApplicationModel::DataTransfer;
            if (e.DataView().Contains(StandardDataFormats::StorageItems()))
            {
                e.AcceptedOperation(DataPackageOperation::Copy);
                e.Handled(true);
            }
        });
        RemoteFiles().Drop([weak = get_weak()](auto&&, const Windows::UI::Xaml::DragEventArgs& e) {
            e.Handled(true);
            if (const auto self = weak.get())
            {
                self->_dropFiles(e);
            }
        });
        FileList().Click(bind([](ConnectionSidebar& self) { self._browse(self.RemotePath().Text()); }));
        FilePut().Click(bind([](ConnectionSidebar& self) { self._queueFile(FileTask::Kind::Upload); }));
        FileGet().Click(bind([](ConnectionSidebar& self) { self._queueFile(FileTask::Kind::Download); }));
        FileClear().Click(bind([](ConnectionSidebar& self) {
            self._fileTasks.clear();
            self._transferState(L"已清除等待任务，正在执行的任务将继续。", Notice::Info);
        }));
        FileUp().Click(bind([](ConnectionSidebar& self) {
            auto path = std::wstring{ self.RemotePath().Text() };
            while (path.size() > 1 && path.back() == L'/')
            {
                path.pop_back();
            }
            const auto pos = path.rfind(L'/');
            self._browse(pos == path.npos || !pos ? hstring{ L"/" } : hstring{ path.substr(0, pos) });
        }));
        ToolOpen().Click(bind([](ConnectionSidebar& self) { self._showTools(); }));
        ToolSftp().Click(bind([](ConnectionSidebar& self) { self._runTool(true); }));
        ForwardSave().Click(bind([](ConnectionSidebar& self) { self._changeForward(false); }));
        ForwardRemove().Click(bind([](ConnectionSidebar& self) { self._changeForward(true); }));
        ForwardList().SelectionChanged(bind([](ConnectionSidebar& self) {
            const auto index = static_cast<size_t>(self.ForwardList().SelectedIndex());
            if (index < self._forwardEntries.size())
            {
                const auto& item = self._forwardEntries[index];
                self.ToolLocal().Text(item.local);
                self.ToolHost().Text(item.host);
                self.ToolRemote().Text(item.remote);
                self.ForwardShared().IsChecked(item.shared);
                self._forwardMessage(L"");
            }
        }));
        ToolTunnel().Click(bind([](ConnectionSidebar& self) { self._runTool(false); }));
        FileKey().Click(bind([](ConnectionSidebar& self) { self._loadKeyConfig(); }));
        ToolSave().Click(bind([](ConnectionSidebar& self) { self._changeCredential(false); }));
        ToolErase().Click(bind([](ConnectionSidebar& self) {
            self.ToolPassword().Password(L"");
            self._changeCredential(true);
        }));
        ToolBack().Click(bind([](ConnectionSidebar& self) {
            self.ToolPassword().Password(L"");
            self.ToolPanel().Visibility(Visibility::Collapsed);
            self._closeEditor();
        }));
        ConnectionLaunch().Click(bind([](ConnectionSidebar& self) { self._openConnection(); }));
        ConnectionStar().Click(bind([](ConnectionSidebar& self) {
            const auto id = self._selectedConnection();
            if (!id.empty())
            {
                update(directory(), [&](const auto& root) {
                    const auto stars = section(root, L"favorites");
                    if (stars.GetNamedBoolean(id, false))
                    {
                        stars.Remove(id);
                    }
                    else
                    {
                        stars.SetNamedValue(id, JsonValue::CreateBooleanValue(true));
                    }
                });
                self._refreshConnections();
            }
        }));
        ConnectionAdd().Click(bind([](ConnectionSidebar& self) { self._editConnection(false, true); }));
        ConnectionEdit().Click(bind([](ConnectionSidebar& self) { self._editConnection(false, false); }));
        ConnectionGroups().Click(bind([](ConnectionSidebar& self) { self._editConnection(true, false); }));
        EntryReset().Click(bind([](ConnectionSidebar& self) {
            self.EntryEnvironment().Text(L"");
            self.EntryDirectory().Text(L"");
        }));
        EntryGroup().TextChanging(bind([](ConnectionSidebar& self) { self._updateInheritance(); }));
        EntryAlias().TextChanging(bind([](ConnectionSidebar& self) { self._updateInheritance(); }));
        EntryCancel().Click(bind([](ConnectionSidebar& self) { self._closeEditor(); }));
        EntrySave().Click(bind([](ConnectionSidebar& self) { self._saveConnection(); }));
        ConnectionRemove().Click(bind([](ConnectionSidebar& self) { self._removeConnection(); }));
    }

    void ConnectionSidebar::_removeConnection()
    {
        const auto id = _selectedConnection();
        if (!section(load(directory()), L"items").HasKey(id))
        {
            ConnectionMessage().Text(L"只可删除手动创建的连接。");
            return;
        }
        if (section(load(directory()), L"credentials").HasKey(id))
        {
            ConnectionMessage().Text(L"请先在 SSH 工具中移除凭证。");
            return;
        }
        if (_pendingRemoval != id)
        {
            _pendingRemoval = id;
            ConnectionMessage().Text(L"再次点击删除确认。不会删除目录或 SSH 配置。");
            return;
        }
        update(directory(), [&](const auto& root) {
            THROW_HR_IF(E_CHANGED_STATE, section(root, L"credentials").HasKey(id));
            for (const auto key : { L"items", L"favorites", L"recent", L"forwards" })
            {
                const auto values = section(root, key);
                if (values.HasKey(id))
                {
                    values.Remove(id);
                }
            }
        });
        _pendingRemoval.clear();
        std::erase_if(_rows, [&](const Row& row) { return row.item.Id() == id; });
        _filterConnections();
        reloadSettings();
    }

    void ConnectionSidebar::_closeEditor()
    {
        ConnectionEditor().Visibility(Visibility::Collapsed);
        ConnectionBrowser().Visibility(Visibility::Visible);
        ConnectionSearch().Focus(FocusState::Programmatic);
    }

    void ConnectionSidebar::_editConnection(bool group, bool create)
    {
        const auto root = load(directory());
        const auto items = section(root, L"items");
        _editingGroup = group;
        _editingConnection = create ? hstring{} : _selectedConnection();
        const auto profile = _editingConnection.empty() ? Microsoft::Terminal::Settings::Model::Profile{ nullptr } :
                                                        _settings.FindProfile(guid{ _editingConnection });
        _editingDiscovered = !group && profile && profile.Source() == L"Windows.Terminal.SSH";
        if (!create && !group && !_editingDiscovered && !items.HasKey(_editingConnection))
        {
            ConnectionMessage().Text(L"自动发现的配置请在原设置中编辑，也可以新建连接。");
            return;
        }
        _pendingRemoval.clear();
        const auto item = items.GetNamedObject(_editingConnection, JsonObject{});
        const auto folder = profile ? GroupForProfile(profile.Guid()) : _selectedGroup();
        const auto groups = section(root, L"groups");
        _groupHints.clear();
        for (const auto& entry : groups)
        {
            const auto defaults = entry.Value().GetObject();
            _groupHints.emplace(entry.Key(), std::pair{ defaults.GetNamedString(L"directory", L""), !defaults.GetNamedString(L"env", L"").empty() });
        }
        const auto values = group ? groups.GetNamedObject(folder, JsonObject{}) : item;
        EditorHeading().Text(group ? L"分组默认值" : create ? L"新建连接" : L"编辑连接");
        EntryName().IsReadOnly(_editingDiscovered);
        EntryName().Text(_editingDiscovered ? profile.Name() : group ? folder : item.GetNamedString(L"name", L""));
        EntryGroup().Text(folder);
        EntryAlias().Text(group ? hstring{} : item.GetNamedString(L"ssh", L""));
        EntryDirectory().Text(values.GetNamedString(L"directory", L""));
        EntryEnvironment().Text(values.GetNamedString(L"env", L""));
        const auto visible = group ? Visibility::Collapsed : Visibility::Visible;
        EntryGroup().Visibility(visible);
        EntryAlias().Visibility(_editingDiscovered ? Visibility::Collapsed : visible);
        _updateInheritance();
        EditorMessage().Text(_editingDiscovered ? L"只保存分组。留空可移出分组，不会改动 SSH 配置。" :
                             group ? L"输入新名称可创建分组。同名分组会更新默认值。" :
                                    hasPwsh() ? L"本地使用 PowerShell 7。SSH 认证由 OpenSSH 处理。" :
                                                L"未找到 PowerShell 7，将使用 Windows PowerShell。可安装 PowerShell 7 后重载。");
        ConnectionBrowser().Visibility(Visibility::Collapsed);
        ConnectionEditor().Visibility(Visibility::Visible);
        EntryName().Focus(FocusState::Programmatic);
    }

    void ConnectionSidebar::_updateInheritance()
    {
        const auto local = !_editingDiscovered && (_editingGroup || EntryAlias().Text().empty());
        EntryDirectory().Visibility(local ? Visibility::Visible : Visibility::Collapsed);
        EntryEnvironment().Visibility(local ? Visibility::Visible : Visibility::Collapsed);
        EntryReset().Visibility(!_editingGroup && local ? Visibility::Visible : Visibility::Collapsed);

        const auto group = EntryGroup().Text();
        const auto it = _groupHints.find(group);
        const auto inherit = !_editingGroup && it != _groupHints.end();
        const auto hasDirectory = inherit && !it->second.first.empty();
        const auto hasEnv = inherit && it->second.second;
        EntryDirectory().PlaceholderText(hasDirectory ? group + L" / " + it->second.first : hstring{ L"请输入绝对目录" });
        EntryEnvironment().PlaceholderText(hasEnv ? L"继承自 " + group : hstring{ L"每行 KEY=VALUE" });
        EntryReset().IsEnabled(hasDirectory || hasEnv);
    }

    void ConnectionSidebar::_saveConnection()
    {
        const auto name = EntryName().Text();
        const auto folder = EntryGroup().Text();
        if (_editingDiscovered)
        {
            // Store only a group assignment for the generated profile. The
            // destination and authentication stay entirely in OpenSSH.
            update(directory(), [&](const auto& data) {
                const auto groups = section(data, L"sshGroups");
                if (!folder.empty())
                {
                    put(groups, _editingConnection, folder);
                }
                else if (groups.HasKey(_editingConnection))
                {
                    groups.Remove(_editingConnection);
                }
            });
            _finishSave();
            return;
        }
        const auto alias = _editingGroup ? hstring{} : EntryAlias().Text();
        const auto cwd = alias.empty() ? EntryDirectory().Text() : hstring{};
        const auto env = alias.empty() ? EntryEnvironment().Text() : hstring{};
        if (std::wstring_view{ name }.find_first_not_of(L" \t") == std::wstring_view::npos ||
            (!alias.empty() && !validAlias(alias)) || !validEnvironment(env))
        {
            EditorMessage().Text(L"请检查名称、SSH 别名和环境变量格式。");
            return;
        }
        const auto root = load(directory());
        const auto defaults = section(root, L"groups").GetNamedObject(folder, JsonObject{});
        const auto resolved = cwd.empty() && !_editingGroup ? defaults.GetNamedString(L"directory", L"") : cwd;
        if (alias.empty() && (!_editingGroup || !resolved.empty()) &&
            (!std::filesystem::path{ resolved.c_str() }.is_absolute() || !std::filesystem::is_directory(resolved.c_str())))
        {
            EditorMessage().Text(L"请输入已存在的绝对目录，或继承已有分组的目录。");
            return;
        }
        JsonObject item;
        put(item, L"directory", cwd);
        put(item, L"env", env);
        if (!_editingGroup)
        {
            put(item, L"name", name);
            put(item, L"group", folder);
            put(item, L"ssh", alias);
            if (_editingConnection.empty())
            {
                GUID id{};
                check_hresult(CoCreateGuid(&id));
                _editingConnection = to_hstring(guid{ id });
            }
        }
        bool needsDirectory = false;
        bool hasCredential = false;
        update(directory(), [&](const auto& data) {
            if (!_editingGroup && section(data, L"credentials").HasKey(_editingConnection) &&
                section(data, L"items").GetNamedObject(_editingConnection).GetNamedString(L"ssh", L"") != alias)
            {
                hasCredential = true;
                return;
            }
            if (_editingGroup && cwd.empty())
            {
                // Without a directory these projects would disappear at the next reload.
                for (const auto& entry : section(data, L"items"))
                {
                    const auto child = entry.Value().GetObject();
                    if (child.GetNamedString(L"group", L"") == name &&
                        child.GetNamedString(L"ssh", L"").empty() && child.GetNamedString(L"directory", L"").empty())
                    {
                        needsDirectory = true;
                        return;
                    }
                }
            }
            section(data, _editingGroup ? L"groups" : L"items").SetNamedValue(_editingGroup ? name : _editingConnection, item);
        });
        if (hasCredential)
        {
            EditorMessage().Text(L"更换 SSH 别名前请先移除已保存凭证。");
            return;
        }
        if (needsDirectory)
        {
            EditorMessage().Text(L"组内项目还在继承工作目录。请保留目录或先为项目单独设置。");
            return;
        }
        _finishSave();
    }

    void ConnectionSidebar::_finishSave()
    {
        _closeEditor();
        ConnectionSearch().Text(L"");
        ConnectionGroupFilter().SelectedIndex(0);
        _recentOnly = false;
        ConnectionRecent().Content(box_value(hstring{ L"最近" }));
        if (!_editingGroup)
        {
            // Don't let Enter launch an unrelated result during the throttled reload.
            _selectAfterReload = _editingConnection;
            _rows.clear();
            ConnectionList().ItemsSource(nullptr);
            ConnectionCount().Text(L"");
            ConnectionMessage().Text(L"正在更新连接…");
        }
        reloadSettings();
    }
}

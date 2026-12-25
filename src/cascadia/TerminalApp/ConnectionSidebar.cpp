// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "pch.h"
#include <set>
#include "ConnectionSidebar.h"
#include "ConnectionSidebar.g.cpp"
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

        void reloadSettings()
        {
            if (auto logic = AppLogic::Current())
            {
                logic->ReloadSettingsThrottled();
            }
        }
    }

    void ConnectionSidebar::SetSettings(const CascadiaSettings& settings)
    {
        _settings = settings;
        _refreshConnections();
        if (!_selectAfterReload.empty())
        {
            const auto it = std::find(_connectionIds.begin(), _connectionIds.end(), _selectAfterReload);
            ConnectionList().SelectedIndex(it == _connectionIds.end() ? -1 : static_cast<int32_t>(it - _connectionIds.begin()));
            if (it != _connectionIds.end())
            {
                ConnectionList().ScrollIntoView(ConnectionList().SelectedItem());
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
        const auto index = static_cast<size_t>(ConnectionList().SelectedIndex());
        return index < _connectionIds.size() ? _connectionIds[index] : hstring{};
    }

    hstring ConnectionSidebar::_selectedGroup()
    {
        const auto filter = ConnectionGroupFilter();
        return filter.SelectedIndex() > 0 ? unbox_value<hstring>(filter.SelectedItem()) : hstring{};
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
            if (items.HasKey(id))
            {
                const auto metadata = items.GetNamedObject(id);
                group = metadata.GetNamedString(L"group", L"");
                const auto alias = metadata.GetNamedString(L"ssh", L"");
                if (!alias.empty() && alias != label)
                {
                    label = label + L"  ·  " + alias;
                }
            }
            else if (profile.Source() == L"Windows.Terminal.SSH")
            {
                group = sshGroups.GetNamedString(id, L"");
                if (!group.empty())
                {
                    label = group + L" / " + label;
                }
            }
            if (!group.empty())
            {
                groups.insert(group);
                _profileGroups.emplace(id, group);
            }
            _rows.push_back({ id, label, group, stars.GetNamedBoolean(id, false), recent.GetNamedNumber(id, 0) });
        }

        const auto selected = _selectedGroup();
        const auto filter = ConnectionGroupFilter();
        _updatingGroups = true;
        filter.Items().Clear();
        filter.Items().Append(box_value(L"全部分组"));
        int32_t index = 0;
        for (const auto& group : groups)
        {
            if (group == selected)
            {
                index = static_cast<int32_t>(filter.Items().Size());
            }
            filter.Items().Append(box_value(group));
        }
        filter.SelectedIndex(index);
        filter.Visibility(groups.empty() ? Visibility::Collapsed : Visibility::Visible);
        _updatingGroups = false;

        std::stable_sort(_rows.begin(), _rows.end(), [&](const Row& a, const Row& b) {
            if (_recentOnly)
            {
                return a.last > b.last;
            }
            return a.favorite != b.favorite ? a.favorite : a.label < b.label;
        });
        _filterConnections();
    }
    catch (...)
    {
        _updatingGroups = false;
        _profileGroups.clear();
        _rows.clear();
        _connectionIds.clear();
        ConnectionList().Items().Clear();
        ConnectionMessage().Text(L"无法读取 connections.json，请检查文件格式。");
    }

    void ConnectionSidebar::_filterConnections()
    {
        const auto selected = _selectedConnection();
        const auto group = _selectedGroup();
        const auto query = ConnectionSearch().Text();
        _pendingRemoval.clear();
        _connectionIds.clear();
        const auto list = ConnectionList();
        list.Items().Clear();
        int32_t selection = 0;
        for (const auto& row : _rows)
        {
            if ((_recentOnly && !row.last) || (!group.empty() && group != row.group) ||
                (!matches(row.label, query) && !matches(row.group, query)))
            {
                continue;
            }
            if (row.id == selected)
            {
                selection = static_cast<int32_t>(_connectionIds.size());
            }
            _connectionIds.push_back(row.id);
            list.Items().Append(box_value(row.favorite ? L"★ " + row.label : row.label));
        }
        list.SelectedIndex(_connectionIds.empty() ? -1 : selection);
        ConnectionMessage().Text(_connectionIds.empty() ? L"没有匹配的连接" : L"双击或按 Enter 新开标签");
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
                        self->EditorMessage().Text(L"无法保存，请检查输入和文件权限。");
                    }
                }
            };
        };
        ConnectionsToggle().Click(bind([](ConnectionSidebar& self) {
            const auto show = self.ConnectionsBody().Visibility() == Visibility::Collapsed;
            const auto state = show ? Visibility::Visible : Visibility::Collapsed;
            self.ConnectionsBody().Visibility(state);
            self.ConnectionsTitle().Visibility(state);
            if (show)
            {
                self._refreshConnections();
                if (self.ConnectionEditor().Visibility() == Visibility::Visible)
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
            if (e.Key() == VirtualKey::Enter)
            {
                e.Handled(true);
                if (const auto self = weak.get())
                {
                    self->_openConnection();
                }
            }
        };
        ConnectionSearch().KeyDown(enter);
        ConnectionList().KeyDown(enter);
        ConnectionList().DoubleTapped([weak = get_weak()](auto&&, const Windows::UI::Xaml::Input::DoubleTappedRoutedEventArgs& e) {
            if (const auto self = weak.get())
            {
                // A double tap on unused space must not launch the selected host.
                const auto list = self->ConnectionList();
                auto target = e.OriginalSource().try_as<Windows::UI::Xaml::DependencyObject>();
                while (target && target != list)
                {
                    if (const auto item = target.try_as<Windows::UI::Xaml::Controls::ListViewItem>())
                    {
                        list.SelectedIndex(list.IndexFromContainer(item));
                        self->_openConnection();
                        e.Handled(true);
                        break;
                    }
                    target = Windows::UI::Xaml::Media::VisualTreeHelper::GetParent(target);
                }
            }
        });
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
        if (_pendingRemoval != id)
        {
            _pendingRemoval = id;
            ConnectionMessage().Text(L"再次点击删除确认。不会删除目录或 SSH 配置。");
            return;
        }
        update(directory(), [&](const auto& root) {
            for (const auto key : { L"items", L"favorites", L"recent" })
            {
                const auto values = section(root, key);
                if (values.HasKey(id))
                {
                    values.Remove(id);
                }
            }
        });
        _pendingRemoval.clear();
        std::erase_if(_rows, [&](const Row& row) { return row.id == id; });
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
        update(directory(), [&](const auto& data) {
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
            _connectionIds.clear();
            ConnectionList().Items().Clear();
            ConnectionMessage().Text(L"正在更新连接…");
        }
        reloadSettings();
    }
}

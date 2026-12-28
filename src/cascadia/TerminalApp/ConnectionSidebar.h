// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <set>

namespace TerminalConnections
{
    struct KeyConfig;
}
#include "ConnectionGroup.g.h"
#include "ConnectionItem.g.h"
#include "ConnectionSidebar.g.h"

namespace winrt::TerminalApp::implementation
{
    // Immutable display data. Never bind a profile, command line or project
    // environment to a visual that can be recycled for a different connection.
    struct ConnectionItem : ConnectionItemT<ConnectionItem>
    {
        ConnectionItem(const hstring& id, const hstring& label, const hstring& detail, bool ssh, bool favorite) :
            _id{ id }, _label{ label }, _detail{ detail }, _ssh{ ssh }, _favorite{ favorite } {}

        hstring Id() const noexcept { return _id; }
        hstring Label() const noexcept { return _label; }
        hstring Detail() const noexcept { return _detail; }
        bool IsSsh() const noexcept { return _ssh; }
        bool IsFavorite() const noexcept { return _favorite; }
        hstring Glyph() const { return _ssh ? L"\uE968" : L"\uE756"; }
        hstring ToString() const { return _label + L"，" + _detail + (_favorite ? L"，已收藏" : L""); }

    private:
        hstring _id, _label, _detail;
        bool _ssh, _favorite;
    };

    // CollectionViewSource flattens only Items into the selection model.
    // Keep the full, sorted membership so a toggle need not replace the view.
    struct ConnectionGroup : ConnectionGroupT<ConnectionGroup>
    {
        ConnectionGroup(const hstring& key, std::vector<TerminalApp::ConnectionItem>&& members, bool collapsed, bool canToggle);

        static std::wstring_view DisplayName(const hstring& key) noexcept
        {
            if (key.empty())
            {
                return L"未分组";
            }
            return key == L"未分组" ? L"未分组（自定义）" : std::wstring_view{ key };
        }

        hstring Label() const { return hstring{ DisplayName(_key) }; }
        hstring Count() const { return to_hstring(_members.size()); }
        hstring Glyph() const { return _items.Size() ? L"\uE70D" : L"\uE76C"; }
        hstring AccessibleName() const;
        bool CanToggle() const noexcept { return _canToggle; }
        auto Items() const noexcept { return _items; }
        til::property_changed_event PropertyChanged;

        const hstring& Key() const noexcept { return _key; }
        void Toggle();

    private:
        hstring _key;
        std::vector<TerminalApp::ConnectionItem> _members;
        Windows::Foundation::Collections::IObservableVector<TerminalApp::ConnectionItem> _items;
        bool _canToggle;
    };

    struct ConnectionSidebar : ConnectionSidebarT<ConnectionSidebar>
    {
        ConnectionSidebar();
        void SetSettings(const Microsoft::Terminal::Settings::Model::CascadiaSettings& settings);

        hstring GroupForProfile(const guid& id) const;
        void GroupToggleClick(const Windows::Foundation::IInspectable& sender, const Windows::UI::Xaml::RoutedEventArgs&);
        void RowActionClick(const Windows::Foundation::IInspectable& sender, const Windows::UI::Xaml::RoutedEventArgs&);

        std::function<bool(const hstring&)> Launch;
        std::function<void()> FocusTerminal;
        std::function<bool(const hstring&, const hstring&, const hstring&, bool, Microsoft::Terminal::TerminalConnection::ConptyConnection&)> LaunchTool;

    private:
        struct Row
        {
            TerminalApp::ConnectionItem item;
            hstring group;
            hstring searchText;
            double last;
        };

        void _refreshConnections();
        void _filterConnections();
        void _selectVisibleConnection(const TerminalApp::ConnectionItem& item, bool hasMatches);
        void _openConnection();
        void _editConnection(bool group, bool create);
        void _updateInheritance();
        void _closeEditor();
        void _saveConnection();
        void _finishSave();
        void _removeConnection();
        hstring _sshAlias(const hstring& id);
        void _showTools();
        void _runTool(bool sftp);
        void _refreshForwards();
        void _changeForward(bool remove);
        void _renderForwards();
        struct ForwardEntry
        {
            hstring local, host, remote;
            bool shared;
        };
        std::vector<ForwardEntry> _forwardEntries;
        struct ForwardStateEntry
        {
            uint64_t generation{};
            hstring text;
        };
        std::map<std::pair<hstring, hstring>, ForwardStateEntry> _forwardStates;
        winrt::fire_and_forget _watchForward(Microsoft::Terminal::TerminalConnection::ConptyConnection connection, hstring id, hstring local, hstring target);
        void _changeCredential(bool remove);
        winrt::fire_and_forget _loadKeyConfig();
        std::shared_ptr<const TerminalConnections::KeyConfig> _activeKey;
        uint64_t _authRevision{};
        hstring _listedBinding;
        struct FileTask
        {
            hstring id, alias, key, host, port, user, pin, remote, local;
            enum class Kind { List, Upload, Download } kind;
            std::shared_ptr<const TerminalConnections::KeyConfig> identity;
            uint64_t revision;
        };
        std::vector<FileTask> _fileTasks;
        std::vector<std::pair<hstring, bool>> _files;
        hstring _listedPath;
        bool _transferring{};
        winrt::fire_and_forget _dropFiles(Windows::UI::Xaml::DragEventArgs args);
        void _queueFile(FileTask::Kind kind, const std::vector<std::filesystem::path>& uploads = {});
        winrt::fire_and_forget _processFiles();
        hstring _toolId;
        hstring _toolAlias;
        hstring _credentialId;
        hstring _selectedConnection();
        hstring _selectedGroup();

        Microsoft::Terminal::Settings::Model::CascadiaSettings _settings{ nullptr };
        hstring _editingConnection;
        hstring _pendingRemoval;
        hstring _selectAfterReload;
        bool _editingGroup{};
        bool _editingDiscovered{};
        bool _recentOnly{};
        bool _updatingGroups{};
        std::map<hstring, std::pair<hstring, bool>> _groupHints;
        std::map<hstring, hstring> _profileGroups;
        std::set<hstring> _collapsedGroups;
        std::vector<Row> _rows;
    };
}

namespace winrt::TerminalApp::factory_implementation
{
    BASIC_FACTORY(ConnectionSidebar);
}

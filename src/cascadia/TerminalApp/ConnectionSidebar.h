// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <filesystem>
#include <map>
#include <memory>

namespace TerminalConnections
{
    struct KeyConfig;
}
#include "ConnectionSidebar.g.h"

namespace winrt::TerminalApp::implementation
{
    struct ConnectionSidebar : ConnectionSidebarT<ConnectionSidebar>
    {
        ConnectionSidebar();
        void SetSettings(const Microsoft::Terminal::Settings::Model::CascadiaSettings& settings);

        hstring GroupForProfile(const guid& id) const;

        std::function<bool(const hstring&)> Launch;
        std::function<void()> FocusTerminal;
        std::function<bool(const hstring&, const hstring&, const hstring&, bool, Microsoft::Terminal::TerminalConnection::ConptyConnection&)> LaunchTool;

    private:
        struct Row
        {
            hstring id;
            hstring label;
            hstring group;
            bool favorite;
            double last;
        };

        void _refreshConnections();
        void _filterConnections();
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
        std::vector<Row> _rows;
        std::vector<hstring> _connectionIds;
    };
}

namespace winrt::TerminalApp::factory_implementation
{
    BASIC_FACTORY(ConnectionSidebar);
}

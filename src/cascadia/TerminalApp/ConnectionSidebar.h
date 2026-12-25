// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <map>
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

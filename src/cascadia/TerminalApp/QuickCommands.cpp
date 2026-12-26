// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "pch.h"
#include "TerminalPage.h"
#include "ConnectionSidebar.h"
#include "QuickCommands.h"

using namespace winrt::Microsoft::Terminal::Control;
using namespace winrt::Microsoft::Terminal::Settings::Model;
using namespace winrt::Microsoft::Terminal::TerminalConnection;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Windows::System;
using namespace ::TerminalApp::QuickCommands;

namespace winrt::TerminalApp::implementation
{
    namespace
    {
        using Microsoft::UI::Xaml::Controls::TreeViewNode;

        struct Snippet
        {
            TreeViewNode node;
            hstring path;
            hstring input;
        };

        // Keep the node identity: neither the leaf name nor its displayed
        // breadcrumb is necessarily unique.
        TreeViewNode AddSnippet(const Command& command,
                                const hstring& group,
                                const hstring& query,
                                std::vector<Snippet>& leaves)
        {
            const hstring name{ Preview(command.Name()) };
            const auto path = group.empty() ? name : group + L" / " + name;
            TreeViewNode node;
            node.Content(box_value(name));
            if (command.HasNestedCommands())
            {
                for (const auto& [_, child] : command.NestedCommands())
                {
                    if (const auto nested = AddSnippet(child, path, query, leaves))
                    {
                        node.Children().Append(nested);
                    }
                }
                if (!node.Children().Size())
                {
                    return nullptr;
                }
                node.IsExpanded(!query.empty());
            }
            else
            {
                const auto action = command.ActionAndArgs();
                if (!action || action.Action() != ShortcutAction::SendInput ||
                    (!query.empty() && FindStringOrdinal(FIND_FROMSTART, path.c_str(), path.size(), query.c_str(), query.size(), TRUE) < 0))
                {
                    return nullptr;
                }
                const auto args = action.Args().try_as<SendInputArgs>();
                if (!args)
                {
                    return nullptr;
                }
                leaves.push_back({ node, path, args.Input() });
            }
            return node;
        }
    }

    void TerminalPage::_ShowQuickCommands()
    {
        if (_quickCommandsOpen || !_activated)
        {
            return;
        }
        // Only a direct ConPTY leaf may receive commands. A diagnostic tap can
        // look like a terminal while forwarding input to a different pane.
        const auto tab = _GetFocusedTabImpl();
        const auto pane = tab ? tab->GetActivePane() : nullptr;
        const auto control = pane ? pane->GetTerminalControl() : nullptr;
        const auto connection = control ? control.Connection() : nullptr;
        if (!connection || !connection.try_as<ConptyConnection>())
        {
            _ShowControlNoticeDialog(L"快捷命令", L"请先选中一个本地或 SSH 终端窗格。");
            return;
        }
        _PreviewQuickCommands(connection);
    }

    safe_void_coroutine TerminalPage::_PreviewQuickCommands(ITerminalConnection connection)
    {
        if (_quickCommandsOpen || !_activated)
        {
            co_return;
        }
        const auto lifetime = get_strong();
        _quickCommandsOpen = true;
        const auto reset = wil::scope_exit([&] { _quickCommandsOpen = false; });

        try
        {
            const auto notice = winrt::get_self<implementation::ConnectionSidebar>(Connections())->QuickCommandNotice();
            notice.Visibility(Visibility::Collapsed);
            // GetActiveTerminalControl may choose a child of a selected split.
            // Require a single, explicitly active terminal leaf instead.
            const auto tab = _GetFocusedTabImpl();
            const auto pane = tab ? tab->GetActivePane() : nullptr;
            const auto control = pane ? pane->GetTerminalControl() : nullptr;
            if (!control || !connection || control.Connection() != connection ||
                connection.State() != ConnectionState::Connected || control.ReadOnly())
            {
                _ShowControlNoticeDialog(L"快捷命令", L"请先选中一个已连接、可写的终端窗格。");
                co_return;
            }
            if (tab->TabStatus().IsInputBroadcastActive())
            {
                _ShowControlNoticeDialog(L"快捷命令", L"请先关闭此标签页的输入广播，再填入命令。");
                co_return;
            }

            const auto revision = ++_quickCommandRevision;
            const auto isCurrent = [&] {
                return _activated && revision == _quickCommandRevision &&
                       _GetFocusedTabImpl() == tab && tab->GetActivePane() == pane &&
                       pane->GetTerminalControl() == control && control.Connection() == connection &&
                       connection.State() == ConnectionState::Connected && !control.ReadOnly() &&
                       !tab->TabStatus().IsInputBroadcastActive();
            };

            // Subscribe before the lookup yields. Switching away and back is
            // still a change even if isCurrent would otherwise see the same tab.
            const auto onTab = _tabView.SelectionChanged(auto_revoke, [&](auto&&, auto&&) { _InvalidateQuickCommands(); });
            const auto onReadOnly = control.ReadOnlyChanged(auto_revoke, [&](auto&&, auto&&) { _InvalidateQuickCommands(); });
            const auto onBroadcast = tab->TabStatus().PropertyChanged(auto_revoke, [&](auto&&, const auto& e) {
                if (e.PropertyName() == L"IsInputBroadcastActive")
                {
                    _InvalidateQuickCommands();
                }
            });
            const auto dispatcher = Dispatcher();
            // Connection notifications can arrive on a worker thread. A late
            // disconnect from this invocation must not dismiss the next one.
            const auto onConnection = control.ConnectionStateChanged(auto_revoke, [weak = get_weak(), dispatcher, revision](auto&&, auto&&) {
                dispatcher.TryRunAsync(Windows::UI::Core::CoreDispatcherPriority::Normal, [weak, revision] {
                    if (const auto page = weak.get(); page && page->_quickCommandRevision == revision)
                    {
                        page->_InvalidateQuickCommands();
                    }
                });
            });
            // Empty command line avoids DEL prefixes. Empty working directory
            // excludes .wt.json snippets from the current project and its parents.
            const auto actions = _settings.GlobalSettings().ActionMap();
            const auto commands = co_await actions.FilterToSnippets({}, {});
            co_await wil::resume_foreground(dispatcher);
            if (!isCurrent())
            {
                notice.Visibility(Visibility::Visible);
                co_return;
            }

            const auto dialog = FindName(L"QuickCommandsDialog").as<ContentDialog>();
            const auto tree = QuickTree();
            const auto search = QuickSearch();
            const auto insert = QuickInsert();
            const auto cancel = QuickCancel();
            const auto content = dialog.Content().as<UIElement>();
            const auto clear = wil::scope_exit([&] {
                tree.RootNodes().Clear();
                search.Text({});
                QuickPreview().Text({});
                QuickStatus().Text({});
                QuickTarget().Text({});
                insert.IsEnabled(false);
            });
            QuickTarget().Text(til::hstring_format(FMT_COMPILE(L"窗格 #{}  ·  {}"), control.ContentId(), Preview(control.Title())));

            std::vector<Snippet> leaves;
            TreeViewNode selected{ nullptr };
            hstring input;
            InsertKeys keys;
            auto cancelKey = VirtualKey::None;
            bool closing = false;
            TreeViewNode confirmed{ nullptr };
            hstring confirmedInput;
            const auto clearSelection = [&] {
                keys.Cancel();
                selected = nullptr;
                input.clear();
                insert.IsEnabled(false);
                QuickPreview().Text({});
                QuickScroll().Visibility(Visibility::Collapsed);
                QuickStatus().Text(L"选择片段以预览内容。");
            };
            const auto filter = [&] {
                clearSelection();
                tree.RootNodes().Clear();
                leaves.clear();
                const auto query = search.Text();
                for (const auto& command : commands)
                {
                    if (const auto node = AddSnippet(command, {}, query, leaves))
                    {
                        tree.RootNodes().Append(node);
                    }
                }
                if (leaves.empty())
                {
                    QuickStatus().Text(commands.Size() ? L"没有匹配的命令。" : L"暂无片段。请在 settings.json 的 actions 中添加 sendInput 命令。");
                }
            };
            filter();
            const auto onSearch = search.TextChanging(auto_revoke, [&](auto&&, auto&&) { filter(); });
            const auto onCollapse = tree.Collapsed(auto_revoke, [&](auto&&, auto&&) { clearSelection(); });
            const auto onInvoke = tree.ItemInvoked(auto_revoke, [&](auto&&, const auto& e) {
                clearSelection();
                const auto node = e.InvokedItem().try_as<TreeViewNode>();
                if (!node)
                {
                    return;
                }
                if (node.Children().Size())
                {
                    node.IsExpanded(!node.IsExpanded());
                    return;
                }
                const auto it = std::ranges::find(leaves, node, &Snippet::node);
                if (it == leaves.end())
                {
                    return;
                }
                if (it->input.size() > MaxLength)
                {
                    QuickStatus().Text(L"片段超过 4096 个 UTF-16 码元，无法填入。");
                    return;
                }
                QuickPreview().Text(Preview(it->input));
                QuickScroll().Visibility(Visibility::Visible);
                QuickScroll().ScrollToVerticalOffset(0);
                if (!IsValidInput(it->input))
                {
                    QuickStatus().Text(L"仅支持非空的单行文本，不能含控制符、换行或无效字符。");
                    return;
                }
                selected = node;
                input = it->input;
                QuickStatus().Text(it->path);
                insert.IsEnabled(true);
            });

            // TranslateMessage can queue the character *after* a rapid key-up.
            // Keep it in the popup until pending input has been dispatched.
            const auto dismiss = [&] {
                if (!std::exchange(closing, true))
                {
                    dispatcher.RunAsync(Windows::UI::Core::CoreDispatcherPriority::Low, [weak = get_weak(), revision, dialog] {
                        if (const auto page = weak.get(); page && page->_quickCommandsOpen && page->_quickCommandRevision == revision)
                        {
                            dialog.Hide();
                        }
                    });
                }
            };
            const auto confirm = [&] {
                if (!closing && !confirmed && cancelKey == VirtualKey::None && !keys.Held() &&
                    selected && tree.SelectedNode() == selected && IsValidInput(input))
                {
                    // Hide is asynchronous. A queued invocation must not replace
                    // the command the user actually confirmed.
                    confirmed = selected;
                    confirmedInput = input;
                    // Keep keyboard focus here until the popup closes. Disabling
                    // the button now would route a queued space to the search box.
                    dismiss();
                }
            };
            const auto cancelPending = [&] {
                keys.Cancel();
                confirmed = nullptr;
                confirmedInput.clear();
            };
            const auto onClick = insert.Click(auto_revoke, [&](auto&&, auto&&) { confirm(); });
            const auto onCancel = cancel.Click(auto_revoke, [&](auto&&, auto&&) {
                cancelPending();
                dismiss();
            });
            const auto onClosing = dialog.Closing(auto_revoke, [&](auto&&, auto&&) { closing = true; });
            // The regular button Enter handler fires on key-down. Wait for release
            // before dismissing, or typematic Enter could reach the terminal.
            const auto onLostFocus = insert.LostFocus(auto_revoke, [&](auto&&, auto&&) { keys.Cancel(); });
            // ContentDialog reparents its content to a popup. Observe both
            // events on its content root, including releases after focus moves.
            const auto onDown = content.PreviewKeyDown(auto_revoke, [&](auto&&, const auto& e) {
                const auto key = e.Key();
                const bool activate = key == VirtualKey::Enter || key == VirtualKey::Space;
                if (key == VirtualKey::Escape || (activate && cancel.FocusState() != FocusState::Unfocused))
                {
                    e.Handled(true);
                    cancelPending();
                    cancelKey = key;
                }
                else if (activate)
                {
                    keys.Press(key, e.KeyStatus().WasKeyDown);
                    if (insert.FocusState() != FocusState::Unfocused)
                    {
                        e.Handled(true);
                    }
                    else
                    {
                        // Let the tree and search box handle their own keys but
                        // block a concurrent click while the key is still held.
                        keys.Cancel();
                    }
                }
            });
            const auto onUp = content.PreviewKeyUp(auto_revoke, [&](auto&&, const auto& e) {
                if (cancelKey != VirtualKey::None && e.Key() == cancelKey)
                {
                    e.Handled(true);
                    dismiss();
                }
                else if (keys.Held() && (e.Key() == VirtualKey::Enter || e.Key() == VirtualKey::Space))
                {
                    if (insert.FocusState() != FocusState::Unfocused)
                    {
                        e.Handled(true);
                    }
                    if (keys.Release(e.Key()))
                    {
                        confirm();
                    }
                }
            });

            co_await _ShowDialogHelper(L"QuickCommandsDialog");
            if (!isCurrent() || (confirmed && (confirmed != selected || confirmedInput != input || !IsValidInput(confirmedInput))))
            {
                notice.Visibility(Visibility::Visible);
                co_return;
            }
            if (!confirmed)
            {
                co_return;
            }

            // Never route through sendInput dispatch, which can broadcast.
            control.WriteInputStringWithoutBroadcast(confirmedInput, WriteInputStringType::Raw);
            if (isCurrent())
            {
                control.Focus(FocusState::Programmatic);
            }
        }
        catch (...)
        {
            _ShowControlNoticeDialog(L"快捷命令", L"无法加载或填入命令。请先检查目标窗格。");
        }
    }

    void TerminalPage::_InvalidateQuickCommands()
    {
        if (_quickCommandsOpen)
        {
            ++_quickCommandRevision;
            if (const auto dialog = QuickCommandsDialog())
            {
                dialog.Hide();
            }
        }
    }
}

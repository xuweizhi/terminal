// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "pch.h"
#include "TerminalPaneContent.h"
#include "SessionLog.h"

using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Microsoft::Terminal::TerminalConnection;
using namespace winrt::Microsoft::Terminal::Settings::Model;

namespace winrt::TerminalApp::implementation
{
    using Writer = ::TerminalApp::SessionLog;

    // The app hosts its windows on one UI thread. Retain draining writers until
    // their completion arrives, even after their original panes are gone.
    static thread_local std::vector<std::shared_ptr<PaneSessionLog>> recordings;

    struct PaneSessionLog
    {
        std::shared_ptr<Writer> writer;
        ITerminalConnection::TerminalOutput_revoker output;
        ITerminalConnection::StateChanged_revoker state;
        Border marker{ nullptr };
        bool stopping{};

        void seal()
        {
            stopping = true;
            if (writer)
            {
                writer->requestStop();
            }
            output.revoke();
            state.revoke();
        }
    };

    static void showLogResult(const winrt::weak_ref<TerminalApp::IDialogPresenter>& presenter,
                              const std::filesystem::path& path,
                              const DWORD error,
                              const bool started)
    {
        if (const auto host = presenter.get())
        {
            ContentDialog dialog;
            dialog.Title(box_value(hstring{ !started ? L"会话日志未开始" : error ? L"记录中断，日志可能不完整" : L"会话日志已保存" }));
            dialog.CloseButtonText(L"关闭");
            TextBlock message;
            message.TextWrapping(TextWrapping::Wrap);
            message.IsTextSelectionEnabled(true);
            hstring reason;
            if (!started)
            {
                reason = L"无法创建日志，请检查目录权限和可用空间。\n";
            }
            else if (error)
            {
                reason = error == ERROR_BUFFER_OVERFLOW ? L"输出积压超过 4 MiB。\n" : L"写入或刷新文件失败。\n";
            }
            message.Text(reason + path.c_str());
            dialog.Content(message);
            if (started)
            {
                dialog.PrimaryButtonText(L"打开日志文件夹");
                dialog.PrimaryButtonClick([folder = path.parent_path()](auto&&, auto&&) {
                    ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                });
            }
            host.ShowDialog(dialog);
        }
    }

    void TerminalPaneContent::AppendSessionLogAction(const Microsoft::UI::Xaml::Controls::CommandBarFlyout& menu,
                                                     const winrt::weak_ref<TerminalApp::IDialogPresenter>& presenter,
                                                     std::function<bool()> isCurrent)
    {
        // Exclude diagnostic taps: those can turn raw *input* into TerminalOutput.
        const auto connection = _control.Connection();
        if (!connection || !connection.try_as<ConptyConnection>())
        {
            return;
        }

        AppBarButton action;
        if (const auto recording = _sessionLog)
        {
            action.Label(recording->stopping ? L"正在停止记录…" : recording->writer ? L"停止记录会话" : L"正在准备记录…");
            action.IsEnabled(recording->writer && !recording->stopping);
            action.Click([weak = get_weak(), expected = std::weak_ptr{ recording }](auto&&, auto&&) {
                const auto self = weak.get();
                const auto current = expected.lock();
                if (current && self && self->_sessionLog == current)
                {
                    current->seal();
                }
            });
        }
        else
        {
            action.Label(L"开始记录会话…");
            action.IsEnabled(connection.State() == ConnectionState::Connected);
            action.Click([weak = get_weak(), connection, presenter, isCurrent = std::move(isCurrent)](auto&&, auto&&) {
                if (const auto self = weak.get(); self && !self->_sessionLog && isCurrent() && self->_control.Connection() == connection)
                {
                    self->_startSessionLog(presenter, isCurrent);
                }
            });
        }
        menu.SecondaryCommands().Append(action);
    }

    safe_void_coroutine TerminalPaneContent::_startSessionLog(winrt::weak_ref<TerminalApp::IDialogPresenter> presenter,
                                                              std::function<bool()> isCurrent)
    {
        const auto host = presenter.get();
        const auto connection = _control.Connection();
        if (!host || !connection || connection.State() != ConnectionState::Connected)
        {
            co_return;
        }

        const auto weak = get_weak();
        const auto id = _control.ContentId();
        const auto dispatcher = _control.Dispatcher();
        const auto queue = Windows::System::DispatcherQueue::GetForCurrentThread();
        const auto recording = std::make_shared<PaneSessionLog>();
        _sessionLog = recording;
        const auto cancel = wil::scope_exit([&] {
            if (const auto self = weak.get(); self && self->_sessionLog == recording && !recording->writer)
            {
                self->_sessionLog.reset();
            }
        });
        const auto valid = [&] {
            const auto self = weak.get();
            return self && self->_sessionLog == recording && isCurrent() && self->_control.ContentId() == id &&
                   self->_control.Connection() == connection && connection.State() == ConnectionState::Connected;
        };

        const auto folder = std::filesystem::path{ CascadiaSettings::SettingsDirectory().c_str() } / L"SessionLogs";
        ContentDialog dialog;
        dialog.Title(box_value(hstring{ L"记录窗格 #" } + to_hstring(id) + L" 的输出？"));
        dialog.PrimaryButtonText(L"开始记录");
        dialog.CloseButtonText(L"取消");
        dialog.DefaultButton(ContentDialogButton::Close);
        StackPanel content;
        content.Spacing(12);
        TextBlock info;
        info.TextWrapping(TextWrapping::Wrap);
        info.Text(hstring{ L"仅保存此后收到的输出。程序回显的命令和敏感信息也会以明文保存，请妥善保管日志。\n\n保存位置\n" } + folder.c_str());
        content.Children().Append(info);
        CheckBox ansi;
        ansi.Content(box_value(L"保留 ANSI 控制序列（可能包含隐藏数据）"));
        content.Children().Append(ansi);
        dialog.Content(content);

        if (co_await host.ShowDialog(dialog) != ContentDialogResult::Primary || !valid())
        {
            co_return;
        }

        const auto preserveAnsi = ansi.IsChecked().Value();
        std::shared_ptr<Writer> writer;
        co_await winrt::resume_background();
        try
        {
            writer = std::make_shared<Writer>(folder, preserveAnsi, [queue, weak, presenter, expected = std::weak_ptr{ recording }](DWORD error) {
                queue.TryEnqueue([weak, presenter, expected, error] {
                    const auto self = weak.get();
                    const auto current = expected.lock();
                    if (!current)
                    {
                        return;
                    }
                    std::erase(recordings, current);
                    const auto attached = self && self->_sessionLog == current;
                    const auto notify = attached && current->stopping;
                    if (attached)
                    {
                        self->StopSessionLog();
                    }
                    if (notify || (error && (!self || !self->_sessionLog)))
                    {
                        showLogResult(presenter, current->writer->path(), error, true);
                    }
                });
            });
        }
        CATCH_LOG();
        co_await wil::resume_foreground(dispatcher);

        if (!valid())
        {
            co_return;
        }
        if (!writer)
        {
            showLogResult(presenter, folder, 0, false);
            co_return;
        }

        const auto self = weak.get();
        const auto root = self->_control.Content().as<Grid>();
        Border marker;
        marker.HorizontalAlignment(HorizontalAlignment::Right);
        marker.VerticalAlignment(VerticalAlignment::Bottom);
        marker.Margin({ 0, 0, 18, 4 });
        marker.Padding({ 6, 2, 6, 2 });
        marker.CornerRadius({ 4, 4, 4, 4 });
        marker.IsHitTestVisible(false);
        marker.Background(Media::SolidColorBrush{ Windows::UI::Color{ 240, 152, 25, 44 } });
        TextBlock label;
        label.Text(L"● 记录中");
        label.FontSize(12);
        label.Foreground(Media::SolidColorBrush{ Windows::UI::Colors::White() });
        marker.Child(label);

        // Each event closure captures only this generation's writer. Revocation
        // alone does not cancel callbacks already dispatched by the connection.
        const auto sink = std::weak_ptr{ writer };
        recording->state = connection.StateChanged(winrt::auto_revoke, [sink](const ITerminalConnection& source, auto&&) {
            if (const auto log = sink.lock(); log && source.State() >= ConnectionState::Closing)
            {
                log->requestStop();
            }
        });
        recording->output = connection.TerminalOutput(winrt::auto_revoke, [sink](const winrt::array_view<const char16_t> data) noexcept {
            if (const auto log = sink.lock())
            {
                log->append(winrt_array_to_wstring_view(data));
            }
        });
        // A disconnect can race with either subscription. Until start() succeeds
        // the writer rejects output and deletes the unclaimed file on close.
        if (!valid() || !writer->start())
        {
            recording->seal();
            co_return;
        }
        root.Children().Append(marker);
        recording->marker = marker;
        recordings.emplace_back(recording);
        recording->writer = std::move(writer);
    }

    void TerminalPaneContent::StopSessionLog()
    {
        if (const auto recording = std::exchange(_sessionLog, nullptr))
        {
            recording->seal();
            if (recording->writer)
            {
                const auto children = _control.Content().as<Grid>().Children();
                uint32_t index;
                if (children.IndexOf(recording->marker, index))
                {
                    children.RemoveAt(index);
                }
            }
        }
    }

    void TerminalPaneContent::DrainSessionLogs(const bool quitAll)
    {
        // Only a window exit can lead to TerminateProcess. An ordinary pane
        // close, detach or restart must not block other panes on a slow disk.
        if (quitAll)
        {
            for (const auto& recording : recordings)
            {
                recording->seal();
            }
        }
        for (const auto& recording : recordings)
        {
            if (recording->stopping)
            {
                recording->writer->stop();
            }
        }
    }
}

// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <windows.h>
#include <objbase.h>
#include <wil/resource.h>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace TerminalApp
{
    // One lifetime per recording. The connection thread only copies the borrowed
    // UTF-16 span. Conversion, writes and the completion callback run on the worker.
    class SessionLog final
    {
    public:
        static constexpr size_t maxPendingChars = 2 * 1024 * 1024;

        SessionLog(const std::filesystem::path& directory, bool ansi, std::function<void(DWORD)> onClosed = {}) :
            _ansi{ ansi },
            _onClosed{ std::move(onClosed) }
        {
            std::filesystem::create_directory(directory);
            SYSTEMTIME now{};
            GetLocalTime(&now);
            for (int attempt = 0; ; ++attempt)
            {
                GUID id{};
                THROW_IF_FAILED(CoCreateGuid(&id));
                wchar_t guid[40]{};
                StringFromGUID2(id, guid, ARRAYSIZE(guid));
                wchar_t name[96]{};
                swprintf_s(name, L"%04u%02u%02u-%02u%02u%02u-%s%s.log",
                           now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, guid, ansi ? L".ansi" : L".txt");
                _path = directory / name;
                _file.reset(CreateFileW(_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
                if (_file)
                {
                    break;
                }
                THROW_LAST_ERROR_IF(GetLastError() != ERROR_FILE_EXISTS || attempt == 2);
            }
            try
            {
                _worker = std::thread{ [this] { _run(); } };
            }
            catch (...)
            {
                _discard();
                throw;
            }
        }

        ~SessionLog()
        {
            stop();
        }

        const std::filesystem::path& path() const noexcept { return _path; }

        // Both event handlers must be registered before the connection is
        // rechecked. A disconnect while binding wins over an attempted start.
        bool start() noexcept
        {
            std::lock_guard guard{ _mutex };
            if (_stopping || _started)
            {
                return false;
            }
            _started = true;
            return true;
        }

        void append(std::wstring_view output) noexcept
        {
            if (output.empty())
            {
                return;
            }

            {
                std::lock_guard guard{ _mutex };
                if (!_started || _stopping)
                {
                    return;
                }
                if (output.size() > maxPendingChars - _pending.size())
                {
                    _seal(ERROR_BUFFER_OVERFLOW);
                }
                else
                {
                    try
                    {
                        _pending.append(output);
                    }
                    catch (...)
                    {
                        _seal(ERROR_NOT_ENOUGH_MEMORY);
                    }
                }
            }
            _ready.notify_one();
        }

        // Safe from any thread, including in-flight connection callbacks.
        void requestStop() noexcept
        {
            {
                std::lock_guard guard{ _mutex };
                _stopping = true;
            }
            _ready.notify_one();
        }

        // Only the owner joins the worker, never the connection callback.
        DWORD stop() noexcept
        {
            requestStop();
            if (_worker.joinable())
            {
                _worker.join();
            }
            return _error;
        }

    private:
        void _discard() noexcept
        {
            _file.reset();
            LOG_IF_WIN32_BOOL_FALSE(DeleteFileW(_path.c_str()));
        }

        // VT strings can contain arbitrary payloads (titles, hyperlinks, clipboard
        // data). Discard them incrementally without buffering the payload. This
        // produces a transcript, not a reconstruction of cursor movement.
        enum class State
        {
            Text,
            Escape,
            Intermediate,
            Csi,
            Osc,
            String,
        };

        bool _printable(wchar_t ch) noexcept
        {
            if (ch == 0x18 || ch == 0x1a || ch == 0x9c)
            {
                _state = State::Text;
            }
            else if (_state == State::Osc || _state == State::String)
            {
                if ((_stringEscape && ch == L'\\') || (_state == State::Osc && ch == 7))
                {
                    _state = State::Text;
                }
                _stringEscape = ch == 0x1b;
            }
            else if (ch == 0x1b)
            {
                _state = State::Escape;
            }
            else if (ch == 0x9b || (_state == State::Escape && ch == L'['))
            {
                _state = State::Csi;
            }
            else if (ch == 0x9d || (_state == State::Escape && ch == L']'))
            {
                _state = State::Osc;
                _stringEscape = false;
            }
            else if (ch == 0x90 || ch == 0x98 || ch == 0x9e || ch == 0x9f ||
                     (_state == State::Escape && (ch == L'P' || ch == L'X' || ch == L'^' || ch == L'_')))
            {
                _state = State::String;
                _stringEscape = false;
            }
            else if (_state == State::Escape || _state == State::Intermediate)
            {
                _state = ch >= L' ' && ch <= L'/' ? State::Intermediate : State::Text;
            }
            else if (_state == State::Csi)
            {
                if (ch >= L'@' && ch <= L'~')
                {
                    _state = State::Text;
                }
            }
            else
            {
                return ch == L'\r' || ch == L'\n' || ch == L'\t' || (ch >= L' ' && (ch < 0x7f || ch > 0x9f));
            }
            return false;
        }

        DWORD _write(std::wstring& text, bool final)
        {
            if (_highSurrogate)
            {
                text.insert(text.begin(), _highSurrogate);
                _highSurrogate = 0;
            }
            if (!final && !text.empty() && IS_HIGH_SURROGATE(text.back()))
            {
                _highSurrogate = text.back();
                text.pop_back();
            }
            if (!_ansi)
            {
                size_t kept = 0;
                for (size_t i = 0; i < text.size(); ++i)
                {
                    const auto ch = text[i];
                    if (_printable(ch))
                    {
                        // Check adjacency before filtering. Removing a control
                        // sequence must not join two unrelated surrogate halves.
                        const auto unpaired = IS_HIGH_SURROGATE(ch) && (i + 1 == text.size() || !IS_LOW_SURROGATE(text[i + 1]));
                        text[kept++] = unpaired ? L'\xfffd' : ch;
                    }
                }
                text.resize(kept);
            }
            if (text.empty())
            {
                return ERROR_SUCCESS;
            }

            _utf8.resize(text.size() * 3);
            const auto count = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                                    _utf8.data(), static_cast<int>(_utf8.size()), nullptr, nullptr);
            if (!count)
            {
                return GetLastError();
            }
            DWORD written{};
            if (!WriteFile(_file.get(), _utf8.data(), static_cast<DWORD>(count), &written, nullptr))
            {
                return GetLastError();
            }
            return written == static_cast<DWORD>(count) ? ERROR_SUCCESS : ERROR_WRITE_FAULT;
        }

        // Called with _mutex held.
        void _seal(DWORD error) noexcept
        {
            _stopping = true;
            if (!_error)
            {
                _error = error;
            }
        }

        void _run() noexcept
        {
            DWORD error{};
            try
            {
                std::wstring chunk;
                for (;;)
                {
                    chunk.clear();
                    bool final;
                    {
                        std::unique_lock guard{ _mutex };
                        _ready.wait(guard, [&] { return _stopping || !_pending.empty(); });
                        if (!_started)
                        {
                            guard.unlock();
                            _discard();
                            return;
                        }
                        _pending.swap(chunk);
                        final = _stopping;
                    }
                    error = _write(chunk, final);
                    if (final || error)
                    {
                        break;
                    }
                }
                if (!error && !FlushFileBuffers(_file.get()))
                {
                    error = GetLastError();
                }
            }
            catch (...)
            {
                error = ERROR_NOT_ENOUGH_MEMORY;
            }

            {
                std::lock_guard guard{ _mutex };
                _seal(error);
                error = _error;
            }
            _file.reset();
            if (_onClosed)
            {
                try
                {
                    _onClosed(error);
                }
                CATCH_LOG()
            }
        }

        const bool _ansi;
        const std::function<void(DWORD)> _onClosed;
        std::filesystem::path _path;
        wil::unique_hfile _file;
        std::thread _worker;
        std::mutex _mutex;
        std::condition_variable _ready;
        std::wstring _pending;
        bool _started{};
        bool _stopping{};
        DWORD _error{};

        // Worker-only state, retained across arbitrary output event boundaries.
        State _state{};
        bool _stringEscape{};
        wchar_t _highSurrogate{};
        std::string _utf8;
    };
}

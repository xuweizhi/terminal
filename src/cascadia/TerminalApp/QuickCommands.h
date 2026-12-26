// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <til/unicode.h>
#include <winrt/Windows.System.h>

namespace TerminalApp::QuickCommands
{
    constexpr size_t MaxLength = 4096;

    // A click cannot bypass a held activation key. Overlapping keys and
    // focus changes cancel the gesture, but still require both releases.
    class InsertKeys
    {
        using Key = winrt::Windows::System::VirtualKey;

    public:
        bool Held() const noexcept { return _enter || _space; }
        void Cancel() noexcept { _armed = false; }

        void Press(const Key key, const bool repeat) noexcept
        {
            if (!repeat)
            {
                _armed = !Held();
            }
            (key == Key::Enter ? _enter : _space) = true;
        }

        bool Release(const Key key) noexcept
        {
            auto& down = key == Key::Enter ? _enter : _space;
            return std::exchange(down, false) && std::exchange(_armed, false) && !Held();
        }

    private:
        bool _enter{};
        bool _space{};
        bool _armed{};
    };

    // C0, DEL, C1, Unicode line breaks, explicit bidi formatting and malformed UTF-16.
    constexpr bool IsUnsafe(const std::wstring_view text, const size_t i) noexcept
    {
        const auto ch = text[i];
        if (til::is_leading_surrogate(ch))
        {
            return i + 1 == text.size() || !til::is_trailing_surrogate(text[i + 1]);
        }
        if (til::is_trailing_surrogate(ch))
        {
            return !i || !til::is_leading_surrogate(text[i - 1]);
        }
        return ch < 0x20 || (ch >= 0x7f && ch <= 0x9f) ||
               (ch >= 0x2028 && ch <= 0x202e) || (ch >= 0x2066 && ch <= 0x2069) ||
               ch == 0x061c || ch == 0x200e || ch == 0x200f;
    }

    // Never trim or rewrite a sendInput action. In particular, dropping a line
    // break could join two independent commands into a different command.
    constexpr bool IsValidInput(const std::wstring_view input) noexcept
    {
        if (input.empty() || input.size() > MaxLength)
        {
            return false;
        }

        for (size_t i = 0; i < input.size(); ++i)
        {
            if (IsUnsafe(input, i))
            {
                return false;
            }
        }
        return input.find_first_not_of(L" \u00a0\u1680\u2000\u2001\u2002\u2003\u2004\u2005\u2006\u2007\u2008\u2009\u200a\u202f\u205f\u3000") != input.npos;
    }

    inline std::wstring Preview(const std::wstring_view text)
    {
        std::wstring result;
        for (size_t i = 0; i < text.size(); ++i)
        {
            if (IsUnsafe(text, i))
            {
                fmt::format_to(std::back_inserter(result), FMT_COMPILE(L"<U+{:04X}>"), static_cast<unsigned>(text[i]));
            }
            else
            {
                result.push_back(text[i]);
            }
        }
        return result;
    }
}

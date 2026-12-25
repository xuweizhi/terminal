// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.
#pragma once

#include <filesystem>
#include <winrt/Windows.Data.Json.h>
#include <til/io.h>
#include <til/unicode.h>

namespace TerminalConnections
{
    using winrt::hstring;
    using winrt::Windows::Data::Json::JsonObject;
    using winrt::Windows::Data::Json::JsonValue;
    constexpr wchar_t source[] = L"Terminal.Connections";

    inline bool hasPwsh()
    {
        return std::filesystem::exists(wil::ExpandEnvironmentStringsW<std::wstring>(L"%ProgramFiles%\\PowerShell\\7\\pwsh.exe"));
    }

    inline bool validAlias(std::wstring_view value)
    {
        return !value.empty() && value.size() <= 255 && value.front() != L'-' &&
               value.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-:") == value.npos;
    }

    inline bool matches(std::wstring_view name, std::wstring_view query)
    {
        for (const auto ch : name)
        {
            if (!query.empty() && til::tolower_ascii(ch) == til::tolower_ascii(query.front()))
            {
                query.remove_prefix(1);
            }
        }
        return query.empty();
    }

    inline void put(const JsonObject& obj, const hstring& key, const hstring& value)
    {
        obj.SetNamedValue(key, JsonValue::CreateStringValue(value));
    }

    inline hstring effective(const JsonObject& item, const JsonObject& group, const hstring& key)
    {
        const auto value = item.GetNamedString(key, L"");
        return value.empty() ? group.GetNamedString(key, L"") : value;
    }

    template<typename F>
    bool parseEnvironment(std::wstring_view text, F consume)
    {
        while (!text.empty())
        {
            const auto end = text.find_first_of(L"\r\n");
            const auto line = text.substr(0, end);
            text.remove_prefix(end == text.npos ? text.size() : end + 1);
            if (line.empty())
            {
                continue;
            }
            const auto eq = line.find(L'=');
            if (!eq || eq == line.npos || line.substr(0, eq).find_first_of(L" \t") != line.npos)
            {
                return false;
            }
            consume(hstring{ line.substr(0, eq) }, hstring{ line.substr(eq + 1) });
        }
        return true;
    }

    inline bool validEnvironment(std::wstring_view text)
    {
        return parseEnvironment(text, [](const auto&, const auto&) {});
    }

    inline std::filesystem::path path(const hstring& directory)
    {
        return std::filesystem::path{ directory.c_str() } / L"connections.json";
    }

    inline JsonObject load(const hstring& directory)
    {
        const auto bytes = til::io::read_file_as_utf8_string_if_exists(path(directory));
        return bytes.empty() ? JsonObject{} : JsonObject::Parse(hstring{ til::u8u16(bytes) });
    }

    inline JsonObject section(const JsonObject& root, const hstring& key)
    {
        if (!root.HasKey(key))
        {
            root.SetNamedValue(key, JsonObject{});
        }
        return root.GetNamedObject(key);
    }

    template<typename F>
    void update(const hstring& directory, F edit)
    {
        // Serialize read-modify-write across Terminal windows.
        auto lockPath = path(directory);
        lockPath += L".lock";
        wil::unique_hfile lock{ CreateFileW(lockPath.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr) };
        THROW_LAST_ERROR_IF(!lock);
        const auto root = load(directory);
        edit(root);
        til::io::write_utf8_string_to_file_atomic(path(directory), til::u16u8(root.Stringify()));
    }
}

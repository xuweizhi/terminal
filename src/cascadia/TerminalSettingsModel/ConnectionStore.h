// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.
#pragma once

#include <filesystem>
#include <map>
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

    inline bool validPort(std::wstring_view port)
    {
        return !port.empty() && port.size() <= 5 && port.front() != L'0' &&
               port.find_first_not_of(L"0123456789") == port.npos && (port.size() < 5 || port <= L"65535");
    }

    inline std::wstring sshToolCommand(std::wstring_view alias, bool sftp, std::wstring_view local,
                                       std::wstring_view host, std::wstring_view remote)
    {
        // sftp treats a colon in a destination as a remote path separator.
        if (!validAlias(alias) || alias.find(L':') != std::wstring_view::npos)
        {
            return {};
        }
        wchar_t system[MAX_PATH]{};
        const auto length = GetSystemDirectoryW(system, MAX_PATH);
        if (!length || length >= MAX_PATH)
        {
            return {};
        }
        auto command = std::wstring{ L"\"" }.append(system).append(L"\\OpenSSH\\");
        if (sftp)
        {
            return command.append(L"sftp.exe\" ").append(alias);
        }
        if (!validPort(local) || !validPort(remote) || !validAlias(host) || host.find(L':') != std::wstring_view::npos ||
            host.front() == L'.' || host.find(L"..") != std::wstring_view::npos)
        {
            return {};
        }
        return command.append(L"ssh.exe\" -N -o ExitOnForwardFailure=yes -L 127.0.0.1:")
            .append(local).append(L":").append(host).append(L":").append(remote).append(L" ").append(alias);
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

    struct ForwardRule
    {
        hstring local, host, remote;
        bool inherited{};

        void save(const JsonObject& root, const hstring& scope, const hstring& owner) const
        {
            THROW_HR_IF(E_INVALIDARG, owner.empty() || sshToolCommand(L"check", false, local, host, remote).empty());
            JsonObject value;
            put(value, L"host", host);
            put(value, L"port", remote);
            section(section(root, scope), owner).SetNamedValue(local, value);
        }
    };

    inline std::map<hstring, ForwardRule> forwardRules(const JsonObject& root, const hstring& id, const hstring& group)
    {
        std::map<hstring, ForwardRule> rules;
        for (const bool inherited : { true, false })
        {
            const auto& owner = inherited ? group : id;
            if (owner.empty())
            {
                continue;
            }
            const auto entries = root.GetNamedObject(inherited ? L"groupForwards" : L"forwards", JsonObject{}).GetNamedObject(owner, JsonObject{});
            for (const auto& entry : entries)
            {
                const auto value = entries.GetNamedObject(entry.Key(), JsonObject{});
                ForwardRule rule{ entry.Key(), value.GetNamedString(L"host", L""), value.GetNamedString(L"port", L""), inherited };
                if (!sshToolCommand(L"check", false, rule.local, rule.host, rule.remote).empty())
                {
                    rules[rule.local] = rule;
                }
            }
        }
        return rules;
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

// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.
#pragma once

#include <wil/resource.h>
#include <wil/result.h>
#include <sstream>
#include <filesystem>
#include <vector>

namespace TerminalConnections
{
    struct KeyConfig
    {
        std::string host, port, user;
        std::vector<std::string> files;
        bool identitiesOnly{};
        bool agent{ true };
    };

    inline KeyConfig parseKeyConfig(std::istream& input, const std::string& home)
    {
        KeyConfig config;
        for (std::string line; std::getline(input, line);)
        {
            if (line.ends_with('\r'))
            {
                line.pop_back();
            }
            const auto field = line.substr(0, line.find(' '));
            if (field.size() == line.size())
            {
                continue;
            }
            auto value = line.substr(field.size() + 1);
            if (field == "hostname")
            {
                config.host = value;
            }
            else if (field == "port")
            {
                config.port = value;
            }
            else if (field == "user")
            {
                config.user = value;
            }
            else if (field == "identitiesonly")
            {
                config.identitiesOnly = value == "yes";
            }
            else if (field == "identityagent")
            {
                config.agent = value != "none";
            }
            else if (field == "identityfile")
            {
                if (value.starts_with("~/") || value.starts_with("~\\"))
                {
                    value.replace(0, 1, home);
                }
                const std::filesystem::path path{ value };
                if (path.is_absolute() && path.has_root_name() && path.root_name().native().size() == 2)
                {
                    config.files.emplace_back(value);
                }
            }
        }
        return config;
    }

    // Resolve Include, Host and Match through the system client, without a shell.
    // Run on a worker only. Never persist or log the expanded configuration.
    inline KeyConfig keyConfig(std::wstring_view alias)
    {
        THROW_HR_IF(E_INVALIDARG, alias.empty() || alias.size() > 255 || alias.front() == L'-' ||
                    alias.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != alias.npos);
        wchar_t system[MAX_PATH]{};
        const auto count = GetSystemDirectoryW(system, MAX_PATH);
        THROW_HR_IF(E_FAIL, !count || count >= MAX_PATH);
        const auto exe = std::wstring{ system } + L"\\OpenSSH\\ssh.exe";
        auto command = L"\"" + exe + L"\" -G " + std::wstring{ alias };
        wil::unique_handle reader, writer;
        SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
        THROW_IF_WIN32_BOOL_FALSE(CreatePipe(reader.put(), writer.put(), &sa, 0));
        THROW_IF_WIN32_BOOL_FALSE(SetHandleInformation(reader.get(), HANDLE_FLAG_INHERIT, 0));
        STARTUPINFOEXW info{};
        info.StartupInfo.cb = sizeof(info);
        info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        info.StartupInfo.hStdOutput = writer.get();
        SIZE_T size{};
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        std::vector<BYTE> attributes(size);
        info.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
        THROW_IF_WIN32_BOOL_FALSE(InitializeProcThreadAttributeList(info.lpAttributeList, 1, 0, &size));
        const auto release = wil::scope_exit([&] { DeleteProcThreadAttributeList(info.lpAttributeList); });
        THROW_IF_WIN32_BOOL_FALSE(UpdateProcThreadAttribute(info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                                           &info.StartupInfo.hStdOutput, sizeof(HANDLE), nullptr, nullptr));
        wil::unique_process_information process;
        THROW_IF_WIN32_BOOL_FALSE(CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                                                CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &info.StartupInfo, &process));
        writer.reset();
        std::stringstream output;
        const auto deadline = GetTickCount64() + 8000;
        for (;;)
        {
            DWORD available{};
            if (!PeekNamedPipe(reader.get(), nullptr, 0, nullptr, &available, nullptr))
            {
                THROW_LAST_ERROR_IF(GetLastError() != ERROR_BROKEN_PIPE);
                break;
            }
            if (GetTickCount64() > deadline || output.tellp() > 1048576)
            {
                TerminateProcess(process.hProcess, ERROR_TIMEOUT);
                THROW_HR(E_ABORT);
            }
            if (!available)
            {
                Sleep(10);
                continue;
            }
            char block[4096];
            DWORD bytes{};
            THROW_IF_WIN32_BOOL_FALSE(ReadFile(reader.get(), block, sizeof(block), &bytes, nullptr));
            output.write(block, bytes);
        }
        DWORD code{};
        THROW_HR_IF(E_FAIL, WaitForSingleObject(process.hProcess, 1000) != WAIT_OBJECT_0 ||
                    !GetExitCodeProcess(process.hProcess, &code) || code);
        char home[MAX_PATH]{};
        const auto len = GetEnvironmentVariableA("USERPROFILE", home, MAX_PATH);
        THROW_HR_IF(E_FAIL, !len || len >= MAX_PATH);
        return parseKeyConfig(output, home);
    }
}

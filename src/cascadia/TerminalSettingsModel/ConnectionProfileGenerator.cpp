// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "pch.h"
#include "CascadiaSettings.h"
#include "ConnectionProfileGenerator.h"
#include "ConnectionStore.h"
#include "SshHostGenerator.h"

using namespace winrt::Microsoft::Terminal::Settings::Model;

std::wstring_view ConnectionProfileGenerator::GetNamespace() const noexcept
{
    return TerminalConnections::source;
}

std::wstring_view ConnectionProfileGenerator::GetDisplayName() const noexcept
{
    return L"Connections";
}

std::wstring_view ConnectionProfileGenerator::GetIcon() const noexcept
{
    return L"\uE8B7";
}

void ConnectionProfileGenerator::GenerateProfiles(std::vector<winrt::com_ptr<implementation::Profile>>& profiles) const
{
    using namespace TerminalConnections;
    const auto root = load(implementation::CascadiaSettings::SettingsDirectory());
    const auto items = section(root, L"items");
    if (!items.Size())
    {
        return;
    }

    const auto groups = section(root, L"groups");
    const auto shell = hasPwsh() ? L"\"%ProgramFiles%\\PowerShell\\7\\pwsh.exe\"" :
                                   L"\"%SystemRoot%\\System32\\WindowsPowerShell\\v1.0\\powershell.exe\"";
    std::wstring ssh;
    SshHostGenerator::TryFindSshExePath(ssh);

    for (const auto& entry : items)
    {
        // Keep malformed entries isolated from other connections.
        try
        {
            const auto item = entry.Value().GetObject();
            const auto name = item.GetNamedString(L"name");
            const auto folder = item.GetNamedString(L"group", L"");
            const auto alias = item.GetNamedString(L"ssh", L"");
            if (name.empty())
            {
                continue;
            }

            // The stable ID keeps favorites and history across moves and renames.
            const auto profile = winrt::make_self<implementation::Profile>(winrt::guid{ entry.Key() });
            profile->Name(folder.empty() ? name : folder + L" / " + name);
            if (alias.empty())
            {
                const auto defaults = groups.GetNamedObject(folder, JsonObject{});
                const auto cwd = effective(item, defaults, L"directory");
                const auto env = winrt::single_threaded_map<hstring, hstring>();
                if (cwd.empty() || !parseEnvironment(effective(item, defaults, L"env"), [&](const auto& key, const auto& value) { env.Insert(key, value); }))
                {
                    continue;
                }
                profile->StartingDirectory(cwd);
                profile->EnvironmentVariables(env);
                profile->Commandline(shell);
                profile->Icon(L"\uE8B7");
            }
            else
            {
                if (ssh.empty() || !validAlias(alias))
                {
                    continue;
                }
                profile->Commandline(L"\"" + hstring{ ssh } + L"\" " + alias);
                profile->Icon(L"\uE977");
            }
            profiles.emplace_back(profile);
        }
        CATCH_LOG();
    }
}

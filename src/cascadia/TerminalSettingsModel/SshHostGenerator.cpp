// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "pch.h"
#include <fstream>
#include <set>

#include "SshHostGenerator.h"
#include "../../inc/DefaultSettings.h"

#include "DynamicProfileUtils.h"

static constexpr std::wstring_view SshHostGeneratorNamespace{ L"Windows.Terminal.SSH" };

static constexpr std::wstring_view PROFILE_TITLE_PREFIX = L"SSH - ";
static constexpr std::wstring_view PROFILE_ICON_PATH = L"\uE977"; // PC1
static constexpr std::wstring_view GENERATOR_ICON_PATH = L"\uE969"; // StorageNetworkWireless

// OpenSSH is installed under System32 when installed via Optional Features
static constexpr std::wstring_view SSH_EXE_PATH1 = L"%SystemRoot%\\System32\\OpenSSH\\ssh.exe";

// OpenSSH (x86/x64) is installed under Program Files when installed via MSI
static constexpr std::wstring_view SSH_EXE_PATH2 = L"%ProgramFiles%\\OpenSSH\\ssh.exe";

// OpenSSH (x86) is installed under Program Files x86 when installed via MSI on x64 machine
static constexpr std::wstring_view SSH_EXE_PATH3 = L"%ProgramFiles(x86)%\\OpenSSH\\ssh.exe";

static constexpr std::wstring_view SSH_SYSTEM_CONFIG_PATH = L"%ProgramData%\\ssh\\ssh_config";
static constexpr std::wstring_view SSH_USER_CONFIG_PATH = L"%UserProfile%\\.ssh\\config";

using namespace ::Microsoft::Terminal::Settings::Model;
using namespace winrt::Microsoft::Terminal::Settings::Model;

winrt::hstring _getProfileName(const std::wstring_view& hostName) noexcept
{
    return til::hstring_format(FMT_COMPILE(L"{0}{1}"), PROFILE_TITLE_PREFIX, hostName);
}

winrt::hstring _getProfileCommandLine(const std::wstring_view& sshExePath, const std::wstring_view& hostName) noexcept
{
    return til::hstring_format(FMT_COMPILE(LR"("{0}" {1})"), sshExePath, hostName);
}

/*static*/ bool SshHostGenerator::_tryFindSshExePath(std::wstring& sshExePath) noexcept
{
    try
    {
        for (const auto& path : { SSH_EXE_PATH1, SSH_EXE_PATH2, SSH_EXE_PATH3 })
        {
            if (std::filesystem::exists(wil::ExpandEnvironmentStringsW<std::wstring>(path.data())))
            {
                sshExePath = path;
                return true;
            }
        }
    }
    CATCH_LOG();

    return false;
}

namespace
{
    namespace fs = std::filesystem;

    // Discover launch targets only. OpenSSH resolves HostName, User, Port,
    // IdentityFile, Match and ProxyJump when the selected alias is launched.
    struct Directive
    {
        bool isHost;
        std::vector<std::wstring> values;
    };

    Directive splitDirective(std::wstring_view line)
    {
        const auto start = line.find_first_not_of(L" \t");
        if (start == line.npos)
        {
            return {};
        }
        line.remove_prefix(start);
        const auto end = line.find_first_of(L" \t=");
        if (end == line.npos)
        {
            return {};
        }
        const auto key = line.substr(0, end);
        const bool isHost = til::equals_insensitive_ascii(key, L"Host");
        if (!isHost && !til::equals_insensitive_ascii(key, L"Include"))
        {
            return {};
        }
        std::vector<std::wstring> values;
        line.remove_prefix(end);
        bool allowEquals = true;
        while (!line.empty())
        {
            const auto ch = line.front();
            if (ch == L'#')
            {
                break;
            }
            if (ch == L' ' || ch == L'\t' || (allowEquals && ch == L'='))
            {
                allowEquals = allowEquals && ch != L'=';
                line.remove_prefix(1);
                continue;
            }
            allowEquals = false;
            wchar_t quote = 0;
            std::wstring word;
            while (!line.empty())
            {
                const auto c = line.front();
                line.remove_prefix(1);
                if (!quote && (c == L'"' || c == L'\''))
                {
                    quote = c;
                }
                else if (quote && c == quote)
                {
                    quote = 0;
                }
                else if (!quote && (c == L' ' || c == L'\t'))
                {
                    break;
                }
                else
                {
                    word.push_back(c);
                }
            }
            if (quote || word.empty())
            {
                return {};
            }
            values.emplace_back(std::move(word));
        }
        return { isHost, std::move(values) };
    }

    struct HostDiscovery
    {
        // Discovery runs during settings load. Bound include cycles, fan-out and
        // input size independently, including configurations with no usable hosts.
        static constexpr size_t MaxDepth = 16;
        static constexpr size_t MaxFiles = 256;
        static constexpr size_t MaxAliases = 4096;

        const fs::path base;
        std::vector<std::wstring>& aliases;
        std::set<fs::path> visited;
        std::set<std::wstring> seen;
        size_t remainingIncludes = 256;
        size_t remainingBytes = 4 * 1024 * 1024;

        explicit HostDiscovery(const fs::path& directory, std::vector<std::wstring>& names) :
            base{ directory }, aliases{ names }
        {
            for (const auto& name : names)
            {
                remember(name);
            }
        }

        bool remember(std::wstring name)
        {
            for (auto& c : name)
            {
                c = til::tolower_ascii(c);
            }
            return seen.insert(std::move(name)).second;
        }

        void read(const fs::path& path, size_t depth)
        {
            if (depth > MaxDepth || visited.size() >= MaxFiles || !remainingBytes || !visited.insert(path.lexically_normal()).second)
            {
                return;
            }
            std::error_code ec;
            const auto size = fs::file_size(path, ec);
            if (ec || size > remainingBytes)
            {
                return;
            }
            remainingBytes -= static_cast<size_t>(size);
            std::ifstream input{ path, std::ios::binary };
            std::string line;
            while (aliases.size() < MaxAliases && std::getline(input, line))
            {
                if (line.ends_with('\r'))
                {
                    line.pop_back();
                }
                std::string_view bytes{ line };
                if (bytes.starts_with("\xef\xbb\xbf"))
                {
                    bytes.remove_prefix(3);
                }
                const auto [isHost, values] = splitDirective(til::u8u16(bytes));
                for (const auto& value : values)
                {
                    if (isHost)
                    {
                        // A profile command line must contain exactly one destination.
                        constexpr std::wstring_view allowed = L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-:";
                        if (aliases.size() < MaxAliases && value.size() <= 255 && value.front() != L'-' && value.find_first_not_of(allowed) == value.npos &&
                            remember(value))
                        {
                            aliases.emplace_back(value);
                        }
                    }
                    else if (depth < MaxDepth && remainingIncludes && visited.size() < MaxFiles)
                    {
                        --remainingIncludes;
                        expand(value, depth + 1);
                    }
                }
            }
        }

        void expand(const std::wstring& value, size_t depth)
        {
            // Relative Include paths use the original config directory, even in nested files.
            const auto pattern = value.starts_with(L"~/") || value.starts_with(L"~\\") ?
                                     fs::path{ wil::ExpandEnvironmentStringsW<std::wstring>(L"%USERPROFILE%") } / value.substr(2) :
                                     base / value;
            if (pattern.native().starts_with(L"\\\\") || pattern.native().starts_with(L"//"))
            {
                return;
            }
            WIN32_FIND_DATAW data{};
            const wil::unique_hfind handle{ FindFirstFileW(pattern.c_str(), &data) };
            if (!handle)
            {
                return;
            }
            std::vector<fs::path> matches;
            do
            {
                if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                {
                    matches.emplace_back(pattern.parent_path() / data.cFileName);
                }
            } while (matches.size() < MaxFiles && FindNextFileW(handle.get(), &data));
            std::sort(matches.begin(), matches.end());
            for (const auto& match : matches)
            {
                read(match, depth);
            }
        }
    };
}

void SshHostGenerator::DiscoverHosts(const std::filesystem::path& configPath, std::vector<std::wstring>& hostNames) noexcept
{
    try
    {
        HostDiscovery{ configPath.parent_path(), hostNames }.read(configPath, 0);
    }
    CATCH_LOG();
}

std::wstring_view SshHostGenerator::GetNamespace() const noexcept
{
    return SshHostGeneratorNamespace;
}

std::wstring_view SshHostGenerator::GetDisplayName() const noexcept
{
    return RS_(L"SshHostGeneratorDisplayName");
}

std::wstring_view SshHostGenerator::GetIcon() const noexcept
{
    return GENERATOR_ICON_PATH;
}

// Method Description:
// - Generate a list of profiles for each detected OpenSSH host.
// Arguments:
// - <none>
// Return Value:
// - <A list of SSH host profiles.>
void SshHostGenerator::GenerateProfiles(std::vector<winrt::com_ptr<implementation::Profile>>& profiles) const
{
    std::wstring sshExePath;
    if (_tryFindSshExePath(sshExePath))
    {
        std::vector<std::wstring> hostNames;

        DiscoverHosts(wil::ExpandEnvironmentStringsW<std::wstring>(SSH_USER_CONFIG_PATH.data()), hostNames);
        DiscoverHosts(wil::ExpandEnvironmentStringsW<std::wstring>(SSH_SYSTEM_CONFIG_PATH.data()), hostNames);

        for (const auto& hostName : hostNames)
        {
            const auto profile{ CreateDynamicProfile(_getProfileName(hostName)) };

            profile->Commandline(_getProfileCommandLine(sshExePath, hostName));
            profile->Icon(winrt::hstring{ PROFILE_ICON_PATH });

            profiles.emplace_back(profile);
        }
    }
}

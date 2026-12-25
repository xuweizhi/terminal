// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "pch.h"
#include "../TerminalSettingsModel/SshHostGenerator.h"

#include <fstream>

using namespace WEX::TestExecution;
using namespace winrt::Microsoft::Terminal::Settings::Model;

namespace SettingsModelUnitTests
{
    namespace fs = std::filesystem;

    class SshHostGeneratorTests
    {
        TEST_CLASS(SshHostGeneratorTests);

        TEST_METHOD(SshConfigDiscovery);
        TEST_METHOD(NestedIncludes);
        TEST_METHOD(OpenSshQuoting);
        TEST_METHOD(RejectUnsafeAliases);
        TEST_METHOD(MergeUserAndSystem);
        TEST_METHOD(GenerateAliasProfiles);

    private:
        // Nothing in these tests reads or writes the user's actual SSH configuration.
        struct Config
        {
            Config()
            {
                GUID id{};
                winrt::check_hresult(CoCreateGuid(&id));
                root = fs::temp_directory_path() / winrt::to_hstring(winrt::guid{ id }).c_str();
                fs::create_directories(root);
            }

            ~Config()
            {
                std::error_code ec;
                fs::remove_all(root, ec);
            }

            void write(const fs::path& file, std::string_view text) const
            {
                const auto path = root / file;
                fs::create_directories(path.parent_path());
                std::ofstream out{ path, std::ios::binary };
                out << text;
                out.close();
                VERIFY_IS_TRUE(out.good());
            }

            fs::path root;
        };
    };

    void SshHostGeneratorTests::SshConfigDiscovery()
    {
        const Config config;
        config.write("config", "Host a\nHost * !blocked *.example\nHostName ignored\n"
                               "Host=dev prod # comment\n  User tester\n  Port 2222\n"
                               "Host -bad bad%PATH% x? =no\nHostName example\n"
                               "Include \"test hosts/*.conf\"\nHost DEV\n");
        config.write("test hosts/b.conf", "Host b\nInclude config\n");
        config.write("test hosts/a.conf", "hOsT \"jump\"\nProxyJump a\n");
        std::vector<std::wstring> aliases;
        SshHostGenerator::DiscoverHosts(config.root / "config", aliases);
        const std::vector<std::wstring> expected{ L"a", L"dev", L"prod", L"jump", L"b" };
        VERIFY_IS_TRUE(aliases == expected);
    }

    void SshHostGeneratorTests::OpenSshQuoting()
    {
        const Config config;
        config.write("config", "Host 'single' \"double\" 'bad name' ok\n"
                               "Include 'team #1/hosts.conf'\n"
                               "Host 'dangling\nHost \"mismatch'\nHost end\n");
        config.write("team #1/hosts.conf", "Host 'office'\n");
        std::vector<std::wstring> aliases;
        SshHostGenerator::DiscoverHosts(config.root / "config", aliases);
        const std::vector<std::wstring> expected{ L"single", L"double", L"ok", L"office", L"end" };
        VERIFY_IS_TRUE(aliases == expected);
    }

    void SshHostGeneratorTests::NestedIncludes()
    {
        const Config config;
        config.write("config", "\xef\xbb\xbf  Host=one\r\nInclude missing.conf \"dir #1/*.conf\"\nHost tail\n");
        config.write("dir #1/z.conf", "Host last\n");
        config.write("dir #1/a.conf", "Include nested/second\nHost middle\n");
        // OpenSSH resolves relative includes from the top-level configuration directory.
        config.write("nested/second", "Host t\nInclude config\n");
        std::vector<std::wstring> aliases;
        SshHostGenerator::DiscoverHosts(config.root / "config", aliases);
        const std::vector<std::wstring> expected{ L"one", L"t", L"middle", L"last", L"tail" };
        VERIFY_IS_TRUE(aliases == expected);
    }

    void SshHostGeneratorTests::RejectUnsafeAliases()
    {
        const Config config;
        config.write("config", "Host -oPort=22 \"bad name\" \"bad\tname\" %TEMP% !negated *.test x?\n"
                               "HostName ignored\n"
                               "Host \"unterminated\n"
                               "Host a\x01z x;echo bad|name name&bad user@other\n"
                               "Host * literal-1 192.0.2.5 2001:db8::1 # -bad\n"
                               "Match host literal-1\nHostName hidden\n");
        std::vector<std::wstring> aliases;
        SshHostGenerator::DiscoverHosts(config.root / "config", aliases);
        const std::vector<std::wstring> expected{ L"literal-1", L"192.0.2.5", L"2001:db8::1" };
        VERIFY_IS_TRUE(aliases == expected);
    }

    void SshHostGeneratorTests::GenerateAliasProfiles()
    {
        const Config config;
        config.write(".ssh/config", "Host primary -bad\n  HostName db.example.invalid\n  User tester\n"
                                    "  Port 2222\n  ProxyJump gateway\n  IdentityFile \"mock key\"\n");
        config.write("ssh/ssh_config", "Host PRIMARY secondary\n");
        // A placeholder keeps the test independent of whether OpenSSH is installed.
        // GenerateProfiles only checks for the file and never starts the executable.
        config.write("Program Files/OpenSSH/ssh.exe", "");

        std::vector<winrt::com_ptr<implementation::Profile>> profiles;
        {
            const auto user = wil::TryGetEnvironmentVariableW<std::wstring>(L"USERPROFILE");
            const auto data = wil::TryGetEnvironmentVariableW<std::wstring>(L"ProgramData");
            const auto programs = wil::TryGetEnvironmentVariableW<std::wstring>(L"ProgramFiles");
            const auto restore = wil::scope_exit([&]() noexcept {
                SetEnvironmentVariableW(L"USERPROFILE", user.empty() ? nullptr : user.c_str());
                SetEnvironmentVariableW(L"ProgramData", data.empty() ? nullptr : data.c_str());
                SetEnvironmentVariableW(L"ProgramFiles", programs.empty() ? nullptr : programs.c_str());
            });
            VERIFY_WIN32_BOOL_SUCCEEDED(SetEnvironmentVariableW(L"USERPROFILE", config.root.c_str()));
            VERIFY_WIN32_BOOL_SUCCEEDED(SetEnvironmentVariableW(L"ProgramData", config.root.c_str()));
            VERIFY_WIN32_BOOL_SUCCEEDED(SetEnvironmentVariableW(L"ProgramFiles", (config.root / L"Program Files").c_str()));
            SshHostGenerator{}.GenerateProfiles(profiles);
        }

        VERIFY_ARE_EQUAL(2u, profiles.size());
        VERIFY_ARE_EQUAL(L"SSH - primary", profiles.at(0)->Name());
        VERIFY_ARE_EQUAL(L"SSH - secondary", profiles.at(1)->Name());
        VERIFY_ARE_NOT_EQUAL(profiles.at(0)->Guid(), profiles.at(1)->Guid());
        int count = 0;
        const wil::unique_hlocal_ptr<PWSTR[]> argv{ CommandLineToArgvW(profiles.at(0)->Commandline().c_str(), &count) };
        VERIFY_IS_NOT_NULL(argv.get());
        VERIFY_ARE_EQUAL(2, count);
        VERIFY_IS_TRUE(fs::path{ argv[0] }.filename() == L"ssh.exe");
        VERIFY_IS_TRUE(std::wstring_view{ argv[1] } == L"primary");
    }

    void SshHostGeneratorTests::MergeUserAndSystem()
    {
        const Config config;
        config.write("user", "Host MyServer\n  HostName server.example\n  Port 2222\n  IdentityFile \"private file\"\n");
        config.write("system", "host myserver\nHostName ignored\nHost shared\n");
        std::vector<std::wstring> aliases;
        SshHostGenerator::DiscoverHosts(config.root / "user", aliases);
        SshHostGenerator::DiscoverHosts(config.root / "system", aliases);
        const std::vector<std::wstring> expected{ L"MyServer", L"shared" };
        VERIFY_IS_TRUE(aliases == expected);
    }
}

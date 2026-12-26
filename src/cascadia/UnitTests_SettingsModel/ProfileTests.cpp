// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "pch.h"
#include <fstream>
#include <wil/token_helpers.h>
#pragma comment(lib, "advapi32.lib")
#include "../TerminalSettingsModel/CredentialVault.h"
#include "../TerminalSettingsModel/ConnectionStore.h"

#include "../TerminalSettingsModel/ColorScheme.h"
#include "../TerminalSettingsModel/CascadiaSettings.h"
#include "../TerminalSettingsModel/resource.h"
#include "JsonTestClass.h"

using namespace Microsoft::Console;
using namespace winrt::Microsoft::Terminal::Settings::Model;
using namespace WEX::Logging;
using namespace WEX::TestExecution;
using namespace WEX::Common;

namespace SettingsModelUnitTests
{
    class ProfileTests : public JsonTestClass
    {
        TEST_CLASS(ProfileTests);

        TEST_METHOD(CredentialVaultLifecycle)
        {
            namespace fs = std::filesystem;
            using TerminalConnections::CredentialVault;
            GUID id{};
            winrt::check_hresult(CoCreateGuid(&id));
            const auto root = fs::temp_directory_path() / winrt::to_hstring(winrt::guid{ id }).c_str();
            VERIFY_IS_TRUE(fs::create_directory(root));
            const auto cleanup = wil::scope_exit([&]() noexcept {
                std::error_code ec;
                fs::remove_all(root, ec);
            });
            CredentialVault vault{ root };
            const auto key = vault.store(L"alpha", "temporary-test-value");
            bool matched = false;
            vault.use(key, L"alpha", [&](std::string_view bytes) { matched = bytes == "temporary-test-value"; });
            VERIFY_IS_TRUE(matched);
            const auto reject = [](std::string_view) { VERIFY_FAIL(L"Unexpected disclosure"); };
            VERIFY_THROWS(vault.use(key, L"beta", reject), wil::ResultException);
            const auto file = *fs::directory_iterator(root);
            // A newly created vault file must not inherit grants from its parent.
            DWORD required{};
            GetFileSecurityW(file.path().c_str(), DACL_SECURITY_INFORMATION, nullptr, 0, &required);
            VERIFY_IS_TRUE(required > 0);
            std::vector<BYTE> descriptor(required);
            VERIFY_IS_TRUE(GetFileSecurityW(file.path().c_str(), DACL_SECURITY_INFORMATION, descriptor.data(), required, &required));
            SECURITY_DESCRIPTOR_CONTROL flags{};
            DWORD revision{};
            VERIFY_IS_TRUE(GetSecurityDescriptorControl(descriptor.data(), &flags, &revision));
            VERIFY_IS_TRUE((flags & SE_DACL_PROTECTED) != 0);
            PACL acl{};
            BOOL present{}, defaulted{};
            VERIFY_IS_TRUE(GetSecurityDescriptorDacl(descriptor.data(), &present, &acl, &defaulted));
            VERIFY_IS_TRUE(present && acl && acl->AceCount == 1);
            void* entry{};
            VERIFY_IS_TRUE(GetAce(acl, 0, &entry));
            const auto grant = static_cast<ACCESS_ALLOWED_ACE*>(entry);
            VERIFY_IS_TRUE(grant->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && grant->Header.AceFlags == 0);
            const auto user = wil::get_token_information<TOKEN_USER>(GetCurrentProcessToken());
            VERIFY_IS_TRUE(grant->Mask == (FILE_GENERIC_READ | FILE_GENERIC_WRITE | DELETE));
            VERIFY_IS_TRUE(EqualSid(&grant->SidStart, user->User.Sid));
            std::ifstream input{ file.path(), std::ios::binary };
            std::string data{ std::istreambuf_iterator<char>{ input }, {} };
            input.close();
            VERIFY_IS_TRUE(!data.empty() && data.find("temporary-test-value") == data.npos);
            std::ofstream(file.path(), std::ios::binary) << "damaged";
            VERIFY_THROWS(vault.use(key, L"alpha", reject), wil::ResultException);
            vault.erase(key);
            vault.erase(key);
            VERIFY_IS_TRUE(fs::is_empty(root));
            VERIFY_THROWS(vault.use(key, L"alpha", reject), wil::ResultException);
        }

        TEST_METHOD(ForwardRules)
        {
            using namespace TerminalConnections;
            JsonObject root;
            const ForwardRule shared{ L"8080", L"db", L"80" };
            const ForwardRule own{ L"8080", L"cache", L"81" };
            shared.save(root, L"groupForwards", L"dev");
            own.save(root, L"forwards", L"a");
            ForwardRule{ L"9000", L"localhost", L"22" }.save(root, L"forwards", L"a");
            const auto copy = JsonObject::Parse(root.Stringify());
            const auto rules = forwardRules(copy, L"a", L"dev");
            VERIFY_IS_TRUE(rules.size() == 2 && rules.at(L"8080").host == L"cache");
            VERIFY_IS_TRUE(forwardRules(copy, L"b", L"dev").at(L"8080").host == L"db");
            VERIFY_IS_TRUE(forwardRules(copy, L"b", L"other").empty());
            section(section(copy, L"forwards"), L"a").Remove(L"8080");
            VERIFY_IS_TRUE(forwardRules(copy, L"a", L"dev").at(L"8080").inherited);
        }

        TEST_METHOD(SshTools)
        {
            using namespace TerminalConnections;
            VERIFY_IS_TRUE(sshToolCommand(L"demo", false, L"8080", L"bad..host", L"80").empty());
            VERIFY_IS_TRUE(validPort(L"65535"));
            VERIFY_IS_FALSE(validPort(L"65536"));
            VERIFY_IS_FALSE(validPort(L"0"));
            VERIFY_IS_FALSE(validPort(L"-1"));
            VERIFY_IS_FALSE(validPort(L"22 -v"));
            VERIFY_IS_TRUE(sshToolCommand(L"demo", true, L"", L"", L"").ends_with(L"sftp.exe\" demo"));
            VERIFY_IS_TRUE(sshToolCommand(L"demo", false, L"8080", L"db.local", L"80").ends_with(L"-L 127.0.0.1:8080:db.local:80 demo"));
            VERIFY_IS_TRUE(sshToolCommand(L"-bad", true, L"", L"", L"").empty());
            VERIFY_IS_TRUE(sshToolCommand(L"demo:path", true, L"", L"", L"").empty());
            VERIFY_IS_TRUE(sshToolCommand(L"demo", false, L"8080", L"x:80", L"80").empty());
        }

        TEST_METHOD(ConnectionProfiles)
        {
            using namespace TerminalConnections;
            VERIFY_IS_TRUE(validAlias(L"prod-01.example"));
            VERIFY_IS_FALSE(validAlias(L"-oProxyCommand"));
            VERIFY_IS_FALSE(validAlias(L"prod foo"));
            VERIFY_IS_FALSE(validAlias(L"prod%PATH%"));
            VERIFY_IS_TRUE(matches(L"生产 / Project One", L"生pjo"));
            VERIFY_IS_FALSE(matches(L"Project", L"tx"));
            JsonObject item;
            JsonObject group;
            put(group, L"directory", LR"(C:\项目 dir)");
            VERIFY_IS_TRUE(effective(item, group, L"directory") == LR"(C:\项目 dir)");
            put(item, L"directory", L"D:\\");
            VERIFY_IS_TRUE(effective(item, group, L"directory") == L"D:\\");
            put(item, L"directory", L"");
            VERIFY_IS_TRUE(effective(item, group, L"directory") == LR"(C:\项目 dir)");
            VERIFY_IS_TRUE(validEnvironment(L"FOO=one=two\nBAR=中文"));
            VERIFY_IS_FALSE(validEnvironment(L"NO_VALUE"));
        }

        TEST_METHOD(ProfileGeneratesGuid);
        TEST_METHOD(LayerProfileProperties);
        TEST_METHOD(LayerProfileIcon);
        TEST_METHOD(LayerProfilesOnArray);
        TEST_METHOD(ProfileWithEnvVars);
        TEST_METHOD(ProfileWithEnvVarsSameNameDifferentCases);

        TEST_METHOD(DuplicateProfileTest);
        TEST_METHOD(TestGenGuidsForProfiles);
        TEST_METHOD(TestCorrectOldDefaultShellPaths);
        TEST_METHOD(ProfileDefaultsProhibitedSettings);

        TEST_METHOD(SettingInheritanceFallback);
        TEST_METHOD(ClearSettingRestoresInheritance);
        TEST_METHOD(HasSettingAtSpecificLayer);
    };

    void ProfileTests::ProfileGeneratesGuid()
    {
        // Parse some profiles without guids. We should NOT generate new guids
        // for them. If a profile doesn't have a GUID, we'll leave its _guid
        // set to nullopt. The Profile::Guid() getter will
        // ensure all profiles have a GUID that's actually set.
        // The null guid _is_ a valid guid, so we won't re-generate that
        // guid. null is _not_ a valid guid, so we'll leave that nullopt

        // See SettingsTests::ValidateProfilesGenerateGuids for a version of
        // this test that includes synthesizing GUIDS for profiles without GUIDs
        // set

        const auto parseAndVerifyProfile = [](const std::string profile, const bool hasGuid) {
            const auto profileAsJson = VerifyParseSucceeded(profile);
            const auto profileParsed = implementation::Profile::FromJson(profileAsJson);

            VERIFY_ARE_EQUAL(profileParsed->HasGuid(), hasGuid);
            return profileParsed;
        };

        // Invalid GUID Values
        const std::string profileWithoutGuid{ R"({
                                              "name" : "profile0"
                                              })" };
        const std::string secondProfileWithoutGuid{ R"({
                                              "name" : "profile1"
                                              })" };
        const std::string profileWithNullForGuid{ R"({
                                              "name" : "profile2",
                                              "guid" : null
                                              })" };
        const std::string profileWithHyphenlessGuid{ R"({
                                              "name" : "profile4",
                                              "guid" : "{6239A42C1DE449A380BDE8FDD045185C}"
                                              })" };
        const std::string profileWithRawGuid{ R"({
                                              "name" : "profile4",
                                              "guid" : "6239a42c-1de4-49a3-80bd-e8fdd045185c"
                                              })" };
        const std::string profileWithGuidFormatP{ R"({
                                              "name" : "profile4",
                                              "guid" : "(6239a42c-1de4-49a3-80bd-e8fdd045185c)\\"
                                              })" };
        // Valid GUIDs
        const std::string profileWithNullGuid{ R"({
                                              "name" : "profile3",
                                              "guid" : "{00000000-0000-0000-0000-000000000000}"
                                              })" };
        const std::string profileWithGuidFormatB{ R"({
                                              "name" : "profile4",
                                              "guid" : "{6239a42c-1de4-49a3-80bd-e8fdd045185c}"
                                              })" };
        const std::string profileWithGuidUpperCaseFormatB{ R"({
                                              "name" : "profile4",
                                              "guid" : "{6239A42C-1DE4-49A3-80BD-E8FDD045185C}"
                                              })" };

        parseAndVerifyProfile(profileWithoutGuid, false);
        parseAndVerifyProfile(secondProfileWithoutGuid, false);

        // The following crash JSON parsing
        VERIFY_THROWS(parseAndVerifyProfile(profileWithHyphenlessGuid, false), std::exception);
        VERIFY_THROWS(parseAndVerifyProfile(profileWithRawGuid, false), std::exception);
        VERIFY_THROWS(parseAndVerifyProfile(profileWithGuidFormatP, false), std::exception);

        const auto parsedNullGuidProfile = parseAndVerifyProfile(profileWithNullGuid, true);
        const auto parsedGuidProfileFormatB = parseAndVerifyProfile(profileWithGuidFormatB, true);
        const auto parsedGuidProfileUpperCaseFormatB = parseAndVerifyProfile(profileWithGuidUpperCaseFormatB, true);

        const winrt::guid nullGuid{};
        const winrt::guid cmdGuid = Utils::GuidFromString(L"{6239a42c-1de4-49a3-80bd-e8fdd045185c}");

        VERIFY_ARE_EQUAL(parsedNullGuidProfile->Guid(), nullGuid);
        VERIFY_ARE_EQUAL(parsedGuidProfileFormatB->Guid(), cmdGuid);
        VERIFY_ARE_EQUAL(parsedGuidProfileUpperCaseFormatB->Guid(), cmdGuid);
    }

    void ProfileTests::LayerProfileProperties()
    {
        static constexpr std::string_view profile0String{ R"({
            "name": "profile0",
            "guid": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
            "foreground": "#000000",
            "background": "#010101",
            "selectionBackground": "#010101"
        })" };
        static constexpr std::string_view profile1String{ R"({
            "name": "profile1",
            "guid": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
            "foreground": "#020202",
            "startingDirectory": "C:/"
        })" };
        static constexpr std::string_view profile2String{ R"({
            "name": "profile2",
            "guid": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
            "foreground": "#030303",
            "selectionBackground": "#020202"
        })" };

        const auto profile0Json = VerifyParseSucceeded(profile0String);
        const auto profile1Json = VerifyParseSucceeded(profile1String);
        const auto profile2Json = VerifyParseSucceeded(profile2String);

        auto profile0 = implementation::Profile::FromJson(profile0Json);
        VERIFY_IS_NOT_NULL(profile0->DefaultAppearance().Foreground());
        VERIFY_ARE_EQUAL(til::color(0, 0, 0), til::color{ profile0->DefaultAppearance().Foreground().Value() });

        VERIFY_IS_NOT_NULL(profile0->DefaultAppearance().Background());
        VERIFY_ARE_EQUAL(til::color(1, 1, 1), til::color{ profile0->DefaultAppearance().Background().Value() });

        VERIFY_IS_NOT_NULL(profile0->DefaultAppearance().SelectionBackground());
        VERIFY_ARE_EQUAL(til::color(1, 1, 1), til::color{ profile0->DefaultAppearance().SelectionBackground().Value() });

        VERIFY_ARE_EQUAL(L"profile0", profile0->Name());

        VERIFY_IS_TRUE(profile0->StartingDirectory().empty());

        Log::Comment(NoThrowString().Format(
            L"Layering profile1 on top of profile0"));
        auto profile1{ profile0->CreateChild() };
        profile1->LayerJson(profile1Json);

        VERIFY_IS_NOT_NULL(profile1->DefaultAppearance().Foreground());
        VERIFY_ARE_EQUAL(til::color(2, 2, 2), til::color{ profile1->DefaultAppearance().Foreground().Value() });

        VERIFY_IS_NOT_NULL(profile1->DefaultAppearance().Background());
        VERIFY_ARE_EQUAL(til::color(1, 1, 1), til::color{ profile1->DefaultAppearance().Background().Value() });

        VERIFY_IS_NOT_NULL(profile1->DefaultAppearance().Background());
        VERIFY_ARE_EQUAL(til::color(1, 1, 1), til::color{ profile1->DefaultAppearance().Background().Value() });

        VERIFY_ARE_EQUAL(L"profile1", profile1->Name());

        VERIFY_IS_FALSE(profile1->StartingDirectory().empty());
        VERIFY_ARE_EQUAL(L"C:/", profile1->StartingDirectory());

        Log::Comment(NoThrowString().Format(
            L"Layering profile2 on top of (profile0+profile1)"));
        auto profile2{ profile1->CreateChild() };
        profile2->LayerJson(profile2Json);

        VERIFY_IS_NOT_NULL(profile2->DefaultAppearance().Foreground());
        VERIFY_ARE_EQUAL(til::color(3, 3, 3), til::color{ profile2->DefaultAppearance().Foreground().Value() });

        VERIFY_IS_NOT_NULL(profile2->DefaultAppearance().Background());
        VERIFY_ARE_EQUAL(til::color(1, 1, 1), til::color{ profile2->DefaultAppearance().Background().Value() });

        VERIFY_IS_NOT_NULL(profile2->DefaultAppearance().SelectionBackground());
        VERIFY_ARE_EQUAL(til::color(2, 2, 2), til::color{ profile2->DefaultAppearance().SelectionBackground().Value() });

        VERIFY_ARE_EQUAL(L"profile2", profile2->Name());

        VERIFY_IS_FALSE(profile2->StartingDirectory().empty());
        VERIFY_ARE_EQUAL(L"C:/", profile2->StartingDirectory());
    }

    void ProfileTests::LayerProfileIcon()
    {
        static constexpr std::string_view profile0String{ R"({
            "name": "profile0",
            "guid": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
            "icon": "not-null.png"
        })" };
        static constexpr std::string_view profile1String{ R"({
            "name": "profile1",
            "guid": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
            "icon": null
        })" };
        static constexpr std::string_view profile2String{ R"({
            "name": "profile2",
            "guid": "{6239a42c-1111-49a3-80bd-e8fdd045185c}"
        })" };
        static constexpr std::string_view profile3String{ R"({
            "name": "profile3",
            "guid": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
            "icon": "another-real.png"
        })" };

        const auto profile0Json = VerifyParseSucceeded(profile0String);
        const auto profile1Json = VerifyParseSucceeded(profile1String);
        const auto profile2Json = VerifyParseSucceeded(profile2String);
        const auto profile3Json = VerifyParseSucceeded(profile3String);

        auto profile0 = implementation::Profile::FromJson(profile0Json);
        VERIFY_IS_FALSE(profile0->Icon().Path().empty());
        VERIFY_ARE_EQUAL(L"not-null.png", profile0->Icon().Path());

        Log::Comment(NoThrowString().Format(
            L"Verify that layering an object with the key set to null will clear the key"));
        profile0->LayerJson(profile1Json);
        VERIFY_IS_TRUE(profile0->Icon().Path().empty());

        profile0->LayerJson(profile2Json);
        VERIFY_IS_TRUE(profile0->Icon().Path().empty());

        profile0->LayerJson(profile3Json);
        VERIFY_IS_FALSE(profile0->Icon().Path().empty());
        VERIFY_ARE_EQUAL(L"another-real.png", profile0->Icon().Path());

        Log::Comment(NoThrowString().Format(
            L"Verify that layering an object _without_ the key will not clear the key"));
        profile0->LayerJson(profile2Json);
        VERIFY_IS_FALSE(profile0->Icon().Path().empty());
        VERIFY_ARE_EQUAL(L"another-real.png", profile0->Icon().Path());

        auto profile1 = implementation::Profile::FromJson(profile1Json);
        VERIFY_IS_TRUE(profile1->Icon().Path().empty());
        profile1->LayerJson(profile3Json);
        VERIFY_IS_FALSE(profile1->Icon().Path().empty());
        VERIFY_ARE_EQUAL(L"another-real.png", profile1->Icon().Path());
    }

    void ProfileTests::LayerProfilesOnArray()
    {
        static constexpr std::string_view inboxProfiles{ R"({
            "profiles": [
                {
                    "name" : "profile0",
                    "guid" : "{6239a42c-0000-49a3-80bd-e8fdd045185c}"
                }, {
                    "name" : "profile1",
                    "guid" : "{6239a42c-1111-49a3-80bd-e8fdd045185c}"
                }, {
                    "name" : "profile2",
                    "guid" : "{6239a42c-2222-49a3-80bd-e8fdd045185c}"
                }
            ]
        })" };
        static constexpr std::string_view userProfiles{ R"({
            "profiles": [
                {
                    "name" : "profile3",
                    "guid" : "{6239a42c-0000-49a3-80bd-e8fdd045185c}"
                }, {
                    "name" : "profile4",
                    "guid" : "{6239a42c-1111-49a3-80bd-e8fdd045185c}"
                }
            ]
        })" };

        const auto settings = winrt::make_self<implementation::CascadiaSettings>(userProfiles, inboxProfiles);
        const auto allProfiles = settings->AllProfiles();
        VERIFY_ARE_EQUAL(3u, allProfiles.Size());
        VERIFY_ARE_EQUAL(L"profile3", allProfiles.GetAt(0).Name());
        VERIFY_ARE_EQUAL(L"profile4", allProfiles.GetAt(1).Name());
        VERIFY_ARE_EQUAL(L"profile2", allProfiles.GetAt(2).Name());
    }

    void ProfileTests::DuplicateProfileTest()
    {
        static constexpr std::string_view userProfiles{ R"({
            "profiles": {
                "defaults": {
                    "font": {
                        "size": 123
                    }
                },
                "list": [
                    {
                        "name": "profile0",
                        "guid": "{6239a42c-0000-49a3-80bd-e8fdd045185c}",
                        "backgroundImage": "file:///some/path",
                        "hidden": false,
                    }
                ]
            }
        })" };

        const auto settings = winrt::make_self<implementation::CascadiaSettings>(userProfiles);
        const auto profile = settings->AllProfiles().GetAt(0);
        const auto duplicatedProfile = settings->DuplicateProfile(profile);

        // GH#11392: Ensure duplicated profiles properly inherit the base layer, even for nested objects.
        VERIFY_ARE_EQUAL(123, duplicatedProfile.FontInfo().FontSize());

        duplicatedProfile.Guid(profile.Guid());
        duplicatedProfile.Name(profile.Name());

        const auto json = winrt::get_self<implementation::Profile>(profile)->ToJson();
        const auto duplicatedJson = winrt::get_self<implementation::Profile>(duplicatedProfile)->ToJson();
        VERIFY_ARE_EQUAL(json, duplicatedJson, til::u8u16(toString(duplicatedJson)).c_str());
    }

    void ProfileTests::TestGenGuidsForProfiles()
    {
        // We'll generate GUIDs in the Profile::Guid getter. We should make sure that
        // the GUID generated for a dynamic profile (with a source) is different
        // than that of a profile without a source.

        static constexpr std::string_view inboxSettings{ R"({
            "profiles": [
                {
                    "name" : "profile0",
                    "source": "Terminal.App.UnitTest.0"
                },
                {
                    "name" : "profile1"
                }
            ]
        })" };
        static constexpr std::string_view userSettings{ R"({
            "profiles": [
                {
                    "name": "profile0",
                    "source": "Terminal.App.UnitTest.0",
                },
                {
                    "name": "profile0"
                }
            ]
        })" };

        const auto settings = winrt::make_self<implementation::CascadiaSettings>(userSettings, inboxSettings);

        VERIFY_ARE_EQUAL(3u, settings->AllProfiles().Size());

        VERIFY_ARE_EQUAL(L"profile0", settings->AllProfiles().GetAt(0).Name());
        VERIFY_IS_TRUE(settings->AllProfiles().GetAt(0).HasGuid());
        VERIFY_IS_FALSE(settings->AllProfiles().GetAt(0).Source().empty());

        VERIFY_ARE_EQUAL(L"profile0", settings->AllProfiles().GetAt(1).Name());
        VERIFY_IS_TRUE(settings->AllProfiles().GetAt(1).HasGuid());
        VERIFY_IS_TRUE(settings->AllProfiles().GetAt(1).Source().empty());

        VERIFY_ARE_NOT_EQUAL(settings->AllProfiles().GetAt(0).Guid(), settings->AllProfiles().GetAt(1).Guid());
    }

    void ProfileTests::ProfileWithEnvVars()
    {
        const std::string profileString{ R"({
            "name": "profile0",
            "guid": "{6239a42c-0000-49a3-80bd-e8fdd045185c}",
            "environment": {
                "VAR_1": "value1",
                "VAR_2": "value2",
                "VAR_3": "%VAR_3%;value3"
            }
        })" };
        const auto profile = implementation::Profile::FromJson(VerifyParseSucceeded(profileString));
        std::vector<IEnvironmentVariableMap> envVarMaps{};
        envVarMaps.emplace_back(profile->EnvironmentVariables());
        for (auto& envMap : envVarMaps)
        {
            VERIFY_ARE_EQUAL(static_cast<uint32_t>(3), envMap.Size());
            VERIFY_ARE_EQUAL(L"value1", envMap.Lookup(L"VAR_1"));
            VERIFY_ARE_EQUAL(L"value2", envMap.Lookup(L"VAR_2"));
            VERIFY_ARE_EQUAL(L"%VAR_3%;value3", envMap.Lookup(L"VAR_3"));
        }
    }

    void ProfileTests::ProfileWithEnvVarsSameNameDifferentCases()
    {
        const std::string userSettings{ R"({
            "profiles": [
                {
                    "name": "profile0",
                    "guid": "{6239a42c-0000-49a3-80bd-e8fdd045185c}",
                    "environment": {
                        "FOO": "VALUE",
                        "Foo": "Value"
                    }
                }
            ]
        })" };
        const auto settings = winrt::make_self<implementation::CascadiaSettings>(userSettings);
        const auto warnings = settings->Warnings();
        VERIFY_ARE_EQUAL(static_cast<uint32_t>(2), warnings.Size());
        uint32_t index;
        VERIFY_IS_TRUE(warnings.IndexOf(SettingsLoadWarnings::InvalidProfileEnvironmentVariables, index));
    }

    void ProfileTests::TestCorrectOldDefaultShellPaths()
    {
        static constexpr std::string_view inboxProfiles{ R"({
            "profiles": [
                {
                    "guid": "{61c54bbd-c2c6-5271-96e7-009a87ff44bf}",
                    "name": "Windows PowerShell",
                    "commandline": "%SystemRoot%\\System32\\WindowsPowerShell\\v1.0\\powershell.exe",
                },
                {
                    "guid": "{0caa0dad-35be-5f56-a8ff-afceeeaa6101}",
                    "name": "Command Prompt",
                    "commandline": "%SystemRoot%\\System32\\cmd.exe",
                }
            ]
        })" };
        static constexpr std::string_view userProfiles{ R"({
            "profiles": {
                "defaults":
                {
                    "commandline": "pwsh.exe"
                },
                "list":
                [
                    {
                        "name" : "powershell 1",
                        "commandline": "powershell.exe",
                        "guid" : "{61c54bbd-c2c6-5271-96e7-009a87ff44bf}"
                    },
                    {
                        "name" : "powershell 2",
                        "commandline": "powershell.exe",
                        "guid" : "{61c54bbd-0000-5271-96e7-009a87ff44bf}"
                    },
                    {
                        "name" : "cmd 1",
                        "commandline": "cmd.exe",
                        "guid" : "{0caa0dad-35be-5f56-a8ff-afceeeaa6101}"
                    },
                    {
                        "name" : "cmd 2",
                        "commandline": "cmd.exe",
                        "guid" : "{0caa0dad-0000-5f56-a8ff-afceeeaa6101}"
                    }
                ]
            }
        })" };

        implementation::SettingsLoader loader{ userProfiles, inboxProfiles };
        loader.MergeInboxIntoUserSettings();
        loader.FinalizeLayering();
        loader.FixupUserSettings();

        const auto settings = winrt::make_self<implementation::CascadiaSettings>(std::move(loader));
        const auto allProfiles = settings->AllProfiles();
        VERIFY_ARE_EQUAL(4u, allProfiles.Size());
        VERIFY_ARE_EQUAL(L"powershell 1", allProfiles.GetAt(0).Name());
        VERIFY_ARE_EQUAL(L"powershell 2", allProfiles.GetAt(1).Name());
        VERIFY_ARE_EQUAL(L"cmd 1", allProfiles.GetAt(2).Name());
        VERIFY_ARE_EQUAL(L"cmd 2", allProfiles.GetAt(3).Name());

        VERIFY_ARE_EQUAL(L"%SystemRoot%\\System32\\WindowsPowerShell\\v1.0\\powershell.exe", allProfiles.GetAt(0).Commandline());
        VERIFY_ARE_EQUAL(L"powershell.exe", allProfiles.GetAt(1).Commandline());
        VERIFY_ARE_EQUAL(L"%SystemRoot%\\System32\\cmd.exe", allProfiles.GetAt(2).Commandline());
        VERIFY_ARE_EQUAL(L"cmd.exe", allProfiles.GetAt(3).Commandline());
    }

    void ProfileTests::ProfileDefaultsProhibitedSettings()
    {
        static constexpr std::string_view userProfiles{ R"({
            "profiles": {
                "defaults":
                {
                    "guid": "{00000000-0000-0000-0000-000000000000}",
                    "name": "Default Profile Name",
                    "source": "Default Profile Source",
                    "commandline": "foo.exe"
                },
                "list":
                [
                    {
                        "name" : "PowerShell",
                        "commandline": "powershell.exe",
                        "guid" : "{61c54bbd-c2c6-5271-96e7-009a87ff44bf}"
                    },
                    {
                        "name": "Profile with just a name"
                    },
                    {
                        "guid": "{a0776706-1fa6-4439-b46c-287a65c084d5}",
                    }
                ]
            }
        })" };

        const auto settings = winrt::make_self<implementation::CascadiaSettings>(userProfiles);

        // Profile Defaults should not have a GUID, name, source, or commandline.
        const auto profileDefaults = settings->ProfileDefaults();
        VERIFY_IS_FALSE(profileDefaults.HasGuid());
        VERIFY_IS_FALSE(profileDefaults.HasName());
        VERIFY_IS_FALSE(profileDefaults.HasSource());
        VERIFY_IS_FALSE(profileDefaults.HasCommandline());

        const auto allProfiles = settings->AllProfiles();
        VERIFY_ARE_EQUAL(3u, allProfiles.Size());

        // Profile settings should be set to the ones set at that layer
        VERIFY_ARE_EQUAL(L"PowerShell", allProfiles.GetAt(0).Name());
        VERIFY_ARE_EQUAL(L"%SystemRoot%\\System32\\WindowsPowerShell\\v1.0\\powershell.exe", allProfiles.GetAt(0).Commandline());
        VERIFY_ARE_EQUAL(Utils::GuidFromString(L"{61c54bbd-c2c6-5271-96e7-009a87ff44bf}"), static_cast<GUID>(allProfiles.GetAt(0).Guid()));
        VERIFY_IS_FALSE(allProfiles.GetAt(0).HasSource());

        // Profile should not inherit the values attempted to be set on the Profiles Defaults layer
        // This profile only has a name set
        VERIFY_ARE_EQUAL(L"Profile with just a name", allProfiles.GetAt(1).Name());
        VERIFY_ARE_NOT_EQUAL(Utils::GuidFromString(L"{00000000-0000-0000-0000-000000000000}"), static_cast<GUID>(allProfiles.GetAt(1).Guid()));
        VERIFY_ARE_NOT_EQUAL(L"Default Profile Source", allProfiles.GetAt(1).Source());
        VERIFY_ARE_NOT_EQUAL(L"foo.exe", allProfiles.GetAt(1).Commandline());

        // Profile should not inherit the values attempted to be set on the Profiles Defaults layer
        // This profile only has a guid set
        VERIFY_ARE_NOT_EQUAL(L"Default Profile Name", allProfiles.GetAt(2).Name());
        VERIFY_ARE_NOT_EQUAL(Utils::GuidFromString(L"{00000000-0000-0000-0000-000000000000}"), static_cast<GUID>(allProfiles.GetAt(2).Guid()));
        VERIFY_ARE_NOT_EQUAL(L"Default Profile Source", allProfiles.GetAt(2).Source());
        VERIFY_ARE_NOT_EQUAL(L"foo.exe", allProfiles.GetAt(2).Commandline());
    }

    void ProfileTests::SettingInheritanceFallback()
    {
        // Verify that when no layer defines a setting, the default value is used.
        // Also verify that when only user defaults defines it, profiles inherit from there.
        static constexpr std::string_view userSettings{ R"({
            "profiles": {
                "defaults": {
                    "historySize": 5000
                },
                "list": [
                    {
                        "name": "profile0",
                        "guid": "{6239a42c-0000-49a3-80bd-e8fdd045185c}"
                    },
                    {
                        "name": "profile1",
                        "guid": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
                        "snapOnInput": false
                    }
                ]
            }
        })" };

        const auto settings = winrt::make_self<implementation::CascadiaSettings>(userSettings);
        const auto allProfiles = settings->AllProfiles();

        VERIFY_ARE_EQUAL(2u, allProfiles.Size());

        // profile0: historySize inherited from defaults
        VERIFY_ARE_EQUAL(5000, allProfiles.GetAt(0).HistorySize());
        // profile0: snapOnInput not set anywhere, falls back to default (true)
        VERIFY_ARE_EQUAL(true, allProfiles.GetAt(0).SnapOnInput());

        // profile1: historySize inherited from defaults
        VERIFY_ARE_EQUAL(5000, allProfiles.GetAt(1).HistorySize());
        // profile1: snapOnInput explicitly set to false
        VERIFY_ARE_EQUAL(false, allProfiles.GetAt(1).SnapOnInput());
    }

    void ProfileTests::ClearSettingRestoresInheritance()
    {
        // Verify that clearing a setting at the profile layer causes it to
        // fall back to the parent's value.
        static constexpr std::string_view parentString{ R"({
            "name": "parent",
            "guid": "{6239a42c-0000-49a3-80bd-e8fdd045185c}",
            "historySize": 1000,
            "tabTitle": "ParentTitle"
        })" };
        static constexpr std::string_view childString{ R"({
            "name": "child",
            "guid": "{6239a42c-0000-49a3-80bd-e8fdd045185c}",
            "historySize": 2000,
            "tabTitle": "ChildTitle"
        })" };

        const auto parentJson = VerifyParseSucceeded(parentString);
        const auto childJson = VerifyParseSucceeded(childString);

        auto parent = implementation::Profile::FromJson(parentJson);
        auto child = parent->CreateChild();
        child->LayerJson(childJson);

        // Verify child has its own values
        VERIFY_ARE_EQUAL(2000, child->HistorySize());
        VERIFY_ARE_EQUAL(L"ChildTitle", child->TabTitle());
        VERIFY_IS_TRUE(child->HasHistorySize());
        VERIFY_IS_TRUE(child->HasTabTitle());

        // Clear historySize on child: should fall back to parent
        child->ClearHistorySize();
        VERIFY_IS_FALSE(child->HasHistorySize());
        VERIFY_ARE_EQUAL(1000, child->HistorySize());

        // Clear tabTitle on child: should fall back to parent
        child->ClearTabTitle();
        VERIFY_IS_FALSE(child->HasTabTitle());
        VERIFY_ARE_EQUAL(L"ParentTitle", child->TabTitle());
    }

    void ProfileTests::HasSettingAtSpecificLayer()
    {
        // Verify that HasXxx() correctly reports whether a setting is defined
        // at the current layer vs inherited from a parent.
        static constexpr std::string_view userSettings{ R"({
            "profiles": {
                "defaults": {
                    "historySize": 5000,
                    "tabTitle": "DefaultTitle"
                },
                "list": [
                    {
                        "name": "profile0",
                        "guid": "{6239a42c-0000-49a3-80bd-e8fdd045185c}",
                        "historySize": 9001
                    },
                    {
                        "name": "profile1",
                        "guid": "{6239a42c-1111-49a3-80bd-e8fdd045185c}"
                    }
                ]
            }
        })" };

        const auto settings = winrt::make_self<implementation::CascadiaSettings>(userSettings);
        const auto allProfiles = settings->AllProfiles();

        VERIFY_ARE_EQUAL(2u, allProfiles.Size());

        // profile0: historySize is explicitly set
        VERIFY_IS_TRUE(allProfiles.GetAt(0).HasHistorySize());
        VERIFY_ARE_EQUAL(9001, allProfiles.GetAt(0).HistorySize());

        // profile0: tabTitle is NOT set at this layer (inherited from defaults)
        VERIFY_IS_FALSE(allProfiles.GetAt(0).HasTabTitle());
        VERIFY_ARE_EQUAL(L"DefaultTitle", allProfiles.GetAt(0).TabTitle());

        // profile1: historySize is NOT set at this layer (inherited from defaults)
        VERIFY_IS_FALSE(allProfiles.GetAt(1).HasHistorySize());
        VERIFY_ARE_EQUAL(5000, allProfiles.GetAt(1).HistorySize());

        // ProfileDefaults: historySize is set
        VERIFY_IS_TRUE(settings->ProfileDefaults().HasHistorySize());
        VERIFY_ARE_EQUAL(5000, settings->ProfileDefaults().HistorySize());
    }
}

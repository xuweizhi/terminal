// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <filesystem>
#include <dpapi.h>
#include <wil/token_helpers.h>
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "crypt32.lib")

namespace TerminalConnections
{
    // Only the returned GUID belongs in connection metadata. The caller supplies
    // a dedicated local directory and an authenticated destination identifier.
    class CredentialVault
    {
    public:
        explicit CredentialVault(std::filesystem::path directory) :
            _directory{ std::move(directory) }
        {
        }

        [[nodiscard]] winrt::guid store(std::wstring_view destination, std::string_view secret) const
        {
            THROW_HR_IF(E_INVALIDARG, secret.empty() || secret.size() > 16384);
            GUID raw{};
            THROW_IF_FAILED(CoCreateGuid(&raw));
            const winrt::guid id{ raw };
            auto context = _context(id, destination);
            auto entropy = _blob(context);
            DATA_BLOB input{ static_cast<DWORD>(secret.size()), reinterpret_cast<BYTE*>(const_cast<char*>(secret.data())) };
            DATA_BLOB encrypted{};
            THROW_IF_WIN32_BOOL_FALSE(CryptProtectData(&input, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &encrypted));
            const auto release = wil::scope_exit([&]() noexcept { LocalFree(encrypted.pbData); });

            std::filesystem::create_directories(_directory);
            const auto path = _path(id);
            // Protect the ACL at creation so parent grants never apply, even briefly.
            const auto user = wil::get_token_information<TOKEN_USER>(GetCurrentProcessToken());
            alignas(DWORD) BYTE storage[sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) + SECURITY_MAX_SID_SIZE]{};
            const auto acl = reinterpret_cast<PACL>(storage);
            THROW_IF_WIN32_BOOL_FALSE(InitializeAcl(acl, sizeof(storage), ACL_REVISION));
            THROW_IF_WIN32_BOOL_FALSE(AddAccessAllowedAce(acl, ACL_REVISION, FILE_GENERIC_READ | FILE_GENERIC_WRITE | DELETE, user->User.Sid));
            SECURITY_DESCRIPTOR descriptor{};
            THROW_IF_WIN32_BOOL_FALSE(InitializeSecurityDescriptor(&descriptor, SECURITY_DESCRIPTOR_REVISION));
            THROW_IF_WIN32_BOOL_FALSE(SetSecurityDescriptorDacl(&descriptor, TRUE, acl, FALSE));
            THROW_IF_WIN32_BOOL_FALSE(SetSecurityDescriptorControl(&descriptor, SE_DACL_PROTECTED, SE_DACL_PROTECTED));
            SECURITY_ATTRIBUTES security{ sizeof(SECURITY_ATTRIBUTES), &descriptor, FALSE };
            wil::unique_hfile file{ CreateFileW(path.c_str(), GENERIC_WRITE, 0, &security, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr) };
            THROW_LAST_ERROR_IF(!file);
            auto rollback = wil::scope_exit([&]() noexcept {
                file.reset();
                DeleteFileW(path.c_str());
            });
            DWORD written{};
            THROW_IF_WIN32_BOOL_FALSE(WriteFile(file.get(), encrypted.pbData, encrypted.cbData, &written, nullptr));
            THROW_HR_IF(E_FAIL, written != encrypted.cbData);
            THROW_IF_WIN32_BOOL_FALSE(FlushFileBuffers(file.get()));
            rollback.release();
            return id;
        }

        // The view is borrowed for this synchronous call only.
        template<typename F>
        void use(winrt::guid id, std::wstring_view destination, F consume) const
        {
            auto context = _context(id, destination);
            auto entropy = _blob(context);
            wil::unique_hfile file{ CreateFileW(_path(id).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr) };
            THROW_LAST_ERROR_IF(!file);
            LARGE_INTEGER size{};
            THROW_IF_WIN32_BOOL_FALSE(GetFileSizeEx(file.get(), &size));
            THROW_HR_IF(E_INVALIDARG, size.QuadPart <= 0 || size.QuadPart > 65536);
            std::vector<BYTE> bytes(static_cast<size_t>(size.QuadPart));
            DWORD count{};
            THROW_IF_WIN32_BOOL_FALSE(ReadFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr));
            THROW_HR_IF(E_FAIL, count != bytes.size());
            DATA_BLOB input{ count, bytes.data() };
            DATA_BLOB plain{};
            THROW_IF_WIN32_BOOL_FALSE(CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &plain));
            const auto wipe = wil::scope_exit([&]() noexcept {
                SecureZeroMemory(plain.pbData, plain.cbData);
                LocalFree(plain.pbData);
            });
            consume(std::string_view{ reinterpret_cast<const char*>(plain.pbData), plain.cbData });
        }

        // ID-only cleanup works even for corrupt blobs. The caller must verify
        // the ID belongs to the selected connection before requesting deletion.
        void erase(winrt::guid id) const
        {
            const auto path = _path(id);
            if (!DeleteFileW(path.c_str()))
            {
                const auto error = GetLastError();
                THROW_WIN32_IF(error, error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND);
            }
        }

    private:
        std::filesystem::path _directory;

        std::filesystem::path _path(winrt::guid id) const
        {
            return _directory / (std::wstring{ winrt::to_hstring(id) } + L".dpapi");
        }

        static std::wstring _context(winrt::guid id, std::wstring_view destination)
        {
            THROW_HR_IF(E_INVALIDARG, destination.empty() || destination.size() > 4096);
            return std::wstring{ winrt::to_hstring(id) }.append(destination);
        }

        static DATA_BLOB _blob(std::wstring& value) noexcept
        {
            return { static_cast<DWORD>(value.size() * sizeof(wchar_t)), reinterpret_cast<BYTE*>(value.data()) };
        }
    };
}

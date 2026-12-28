// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.
#pragma once

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincrypt.h>
#include <libssh2.h>
#include <libssh2_sftp.h>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
#include "SftpKeyConfig.h"
#pragma comment(lib, "user32.lib")

#pragma comment(lib, "libssh2.lib")
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "crypt32.lib")

namespace TerminalConnections
{
    // Single-worker ownership. Never call network operations from the UI thread.
    class SftpClient
    {
        struct Runtime
        {
            Runtime()
            {
                WSADATA data{};
                check(WSAStartup(MAKEWORD(2, 2), &data) == 0, "winsock");
                if (libssh2_init(0) != 0)
                {
                    WSACleanup();
                    throw std::runtime_error("libssh2");
                }
            }
            ~Runtime()
            {
                libssh2_exit();
                WSACleanup();
            }
        };
        SOCKET _socket = INVALID_SOCKET;
        LIBSSH2_SESSION* _session{};
        LIBSSH2_SFTP* _sftp{};
        using Handle = std::unique_ptr<LIBSSH2_SFTP_HANDLE, decltype(&libssh2_sftp_close_handle)>;

        static void check(bool ok, const char* stage)
        {
            if (!ok)
            {
                throw std::runtime_error(stage);
            }
        }

    public:
        struct Entry
        {
            std::string name;
            bool folder;
            std::optional<uint64_t> size;
            std::optional<uint32_t> modified;
        };

        // One transfer, one writer. The UI samples these counters independently
        // of the network loop, even when the server does not provide a size.
        struct Progress
        {
            std::atomic<uint64_t> total{};
            std::atomic<uint64_t> bytes{};
        };

        SftpClient() = default;
        SftpClient(const SftpClient&) = delete;
        SftpClient& operator=(const SftpClient&) = delete;
        ~SftpClient()
        {
            // All file handles have been closed synchronously. Do not wait for
            // another channel-close acknowledgement from a silent peer.
            if (_session)
            {
                libssh2_session_set_timeout(_session, 1000);
                libssh2_session_disconnect(_session, "Finished");
                ::shutdown(_socket, SD_BOTH);
            }
            if (_sftp)
            {
                libssh2_sftp_shutdown(_sftp);
            }
            if (_session)
            {
                libssh2_session_free(_session);
            }
            if (_socket != INVALID_SOCKET)
            {
                closesocket(_socket);
            }
        }

        std::string connect(const std::string& host, const std::string& port)
        {
            static const Runtime runtime{};
            check(!_session && _socket == INVALID_SOCKET, "state");
            addrinfo hints{};
            hints.ai_socktype = SOCK_STREAM;
            hints.ai_flags = AI_NUMERICSERV;
            addrinfo* raw{};
            check(getaddrinfo(host.c_str(), port.c_str(), &hints, &raw) == 0, "address");
            const std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> addresses{ raw, freeaddrinfo };
            for (auto addr = raw; addr; addr = addr->ai_next)
            {
                _socket = socket(addr->ai_family, SOCK_STREAM, IPPROTO_TCP);
                if (_socket == INVALID_SOCKET)
                {
                    continue;
                }
                if (::connect(_socket, addr->ai_addr, static_cast<int>(addr->ai_addrlen)) == 0)
                {
                    break;
                }
                closesocket(_socket);
                _socket = INVALID_SOCKET;
            }
            check(_socket != INVALID_SOCKET, "connection");
            _session = libssh2_session_init();
            check(_session != nullptr, "session");
            libssh2_session_set_timeout(_session, 15000);
            check(libssh2_session_handshake(_session, _socket) == 0, "handshake");
            const auto hash = libssh2_hostkey_hash(_session, LIBSSH2_HOSTKEY_HASH_SHA256);
            check(hash != nullptr, "hash");
            char encoded[48]{};
            DWORD length = sizeof(encoded);
            check(CryptBinaryToStringA(reinterpret_cast<const BYTE*>(hash), 32, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, encoded, &length) != 0, "encoding");
            return "SHA256:" + std::string(encoded, 43);
        }

        // The caller must verify the peer fingerprint before supplying credentials.
        bool loginKey(const KeyConfig& config)
        {
            check(_session && !_sftp && !config.user.empty(), "state");
            const auto user = config.user.c_str();
            std::unique_ptr<LIBSSH2_AGENT, decltype(&libssh2_agent_free)> agent{
                config.agent ? libssh2_agent_init(_session) : nullptr, libssh2_agent_free
            };
            if (agent && !libssh2_agent_connect(agent.get()) && !libssh2_agent_list_identities(agent.get()))
            {
                libssh2_agent_publickey* previous{};
                libssh2_agent_publickey* identity{};
                while (!libssh2_agent_get_identity(agent.get(), &identity, previous))
                {
                    previous = identity;
                    if (config.identitiesOnly)
                    {
                        bool matched = false;
                        for (const auto& file : config.files)
                        {
                            std::ifstream pub{ file + ".pub" };
                            std::string type, encoded;
                            DWORD size = static_cast<DWORD>(identity->blob_len);
                            std::vector<BYTE> blob(size);
                            if (pub >> type >> encoded &&
                                CryptStringToBinaryA(encoded.c_str(), 0, CRYPT_STRING_BASE64, blob.data(), &size, nullptr, nullptr) &&
                                size == identity->blob_len && !memcmp(blob.data(), identity->blob, size))
                            {
                                matched = true;
                                break;
                            }
                        }
                        if (!matched)
                        {
                            continue;
                        }
                    }
                    if (!libssh2_agent_userauth(agent.get(), user, identity))
                    {
                        break;
                    }
                }
            }
            if (!libssh2_userauth_authenticated(_session))
            {
                for (const auto& file : config.files)
                {
                    const auto pub = file + ".pub";
                    if (std::filesystem::is_regular_file(file) &&
                        !libssh2_userauth_publickey_fromfile_ex(_session, user, static_cast<unsigned>(config.user.size()),
                                                               std::filesystem::is_regular_file(pub) ? pub.c_str() : nullptr,
                                                               file.c_str(), nullptr))
                    {
                        break;
                    }
                }
            }
            if (!libssh2_userauth_authenticated(_session))
            {
                return false;
            }
            _sftp = libssh2_sftp_init(_session);
            check(_sftp != nullptr, "subsystem");
            return true;
        }

        void login(std::string_view user, std::string_view secret)
        {
            check(_session && !_sftp && !user.empty() && !secret.empty(), "credentials");
            check(libssh2_userauth_password_ex(_session, user.data(), static_cast<unsigned>(user.size()), secret.data(),
                                               static_cast<unsigned>(secret.size()), nullptr) == 0, "authentication");
            _sftp = libssh2_sftp_init(_session);
            check(_sftp != nullptr, "subsystem");
        }

        std::vector<Entry> list(const std::string& path)
        {
            check(_sftp != nullptr, "state");
            Handle dir{ libssh2_sftp_opendir(_sftp, path.c_str()), libssh2_sftp_close_handle };
            check(!!dir, "directory");
            std::vector<Entry> entries;
            for (;;)
            {
                char buffer[4096]{};
                LIBSSH2_SFTP_ATTRIBUTES attrs{};
                const auto n = libssh2_sftp_readdir(dir.get(), buffer, sizeof(buffer), &attrs);
                check(n >= 0 && n < static_cast<int>(sizeof(buffer)), "listing");
                if (!n)
                {
                    return entries;
                }
                std::string name(buffer, static_cast<size_t>(n));
                if (name == "." || name == ".." || name.find_first_of("/\\\r\n") != name.npos || name.find('\0') != name.npos)
                {
                    continue;
                }
                check(entries.size() < 10000, "directory limit");
                Entry entry{ std::move(name), (attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) && LIBSSH2_SFTP_S_ISDIR(attrs.permissions), {}, {} };
                if (attrs.flags & LIBSSH2_SFTP_ATTR_SIZE)
                {
                    entry.size = attrs.filesize;
                }
                if (attrs.flags & LIBSSH2_SFTP_ATTR_ACMODTIME)
                {
                    entry.modified = attrs.mtime;
                }
                entries.emplace_back(std::move(entry));
            }
        }

        void upload(const std::filesystem::path& local, const std::string& remote, Progress* progress = nullptr)
        {
            std::ifstream input(local, std::ios::binary);
            check(_sftp && input && std::filesystem::is_regular_file(local), "local file");
            if (progress)
            {
                std::error_code ec;
                const auto size = std::filesystem::file_size(local, ec);
                progress->total = ec ? 0 : size;
            }
            Handle file{ libssh2_sftp_open(_sftp, remote.c_str(), LIBSSH2_FXF_WRITE | LIBSSH2_FXF_CREAT | LIBSSH2_FXF_EXCL, 0600), libssh2_sftp_close_handle };
            check(!!file, "remote create");
            try
            {
                char buffer[32768];
                while (input.read(buffer, sizeof(buffer)) || input.gcount())
                {
                    std::string_view bytes(buffer, static_cast<size_t>(input.gcount()));
                    while (!bytes.empty())
                    {
                        const auto n = libssh2_sftp_write(file.get(), bytes.data(), bytes.size());
                        check(n > 0 && static_cast<size_t>(n) <= bytes.size(), "upload");
                        bytes.remove_prefix(static_cast<size_t>(n));
                        if (progress)
                        {
                            progress->bytes += static_cast<uint64_t>(n);
                        }
                    }
                }
                check(input.eof() && !input.bad(), "local read");
                check(libssh2_sftp_close_handle(file.release()) == 0, "remote close");
            }
            catch (...)
            {
                file.reset();
                libssh2_sftp_unlink(_sftp, remote.c_str());
                throw;
            }
        }

        void download(const std::string& remote, const std::filesystem::path& local, Progress* progress = nullptr)
        {
            check(_sftp != nullptr, "state");
            Handle file{ libssh2_sftp_open(_sftp, remote.c_str(), LIBSSH2_FXF_READ, 0), libssh2_sftp_close_handle };
            check(!!file, "remote read");
            // EOF alone cannot distinguish a complete download from a truncated file.
            // Some servers omit size metadata, so keep streaming in that case.
            LIBSSH2_SFTP_ATTRIBUTES attrs{};
            const bool hasSize = libssh2_sftp_fstat(file.get(), &attrs) == 0 && (attrs.flags & LIBSSH2_SFTP_ATTR_SIZE) != 0;
            auto remaining = attrs.filesize;
            if (progress)
            {
                progress->total = hasSize ? remaining : 0;
            }
            const auto output = CreateFileW(local.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            check(output != INVALID_HANDLE_VALUE, "local create");
            try
            {
                char buffer[32768];
                for (;;)
                {
                    const auto n = libssh2_sftp_read(file.get(), buffer, sizeof(buffer));
                    check(n >= 0, "download");
                    if (!n)
                    {
                        check(!hasSize || remaining == 0, "incomplete download");
                        break;
                    }
                    if (hasSize)
                    {
                        const auto count = static_cast<decltype(remaining)>(n);
                        check(count <= remaining, "remote file grew");
                        remaining -= count;
                    }
                    DWORD written{};
                    check(WriteFile(output, buffer, static_cast<DWORD>(n), &written, nullptr) && written == static_cast<DWORD>(n), "local write");
                    if (progress)
                    {
                        progress->bytes += written;
                    }
                }
                check(FlushFileBuffers(output) != 0, "flush");
            }
            catch (...)
            {
                CloseHandle(output);
                DeleteFileW(local.c_str());
                throw;
            }
            CloseHandle(output);
        }
    };
}

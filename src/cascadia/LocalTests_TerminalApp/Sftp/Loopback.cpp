// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "../../TerminalApp/SftpClient.h"
#include "../../TerminalApp/SftpDrop.h"
#include <objbase.h>
#include <winrt/base.h>
#include <wil/result.h>
#include "../../TerminalApp/ForwardListener.h"
#include "../../TerminalSettingsModel/CredentialVault.h"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <optional>

using namespace TerminalConnections;
namespace fs = std::filesystem;

static void require(bool valid, const char* reason)
{
    if (!valid)
    {
        throw std::runtime_error(reason);
    }
}

template<typename F>
static void expectFailure(F operation, const char* reason)
{
    try
    {
        operation();
    }
    catch (const std::exception&)
    {
        return;
    }
    throw std::runtime_error(reason);
}

static std::string readFile(const fs::path& path)
{
    std::ifstream input{ path, std::ios::binary };
    require(!!input, "missing test file");
    return { std::istreambuf_iterator<char>{ input }, {} };
}

static void verifyForwardListener()
{
    WSADATA data{};
    require(WSAStartup(MAKEWORD(2, 2), &data) == 0, "Winsock initialization");
    const auto cleanup = wil::scope_exit([] { WSACleanup(); });
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    {
        const auto sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        const auto closeSocket = wil::scope_exit([&] { closesocket(sock); });
        int size = sizeof(addr);
        require(::bind(sock, reinterpret_cast<const sockaddr*>(&addr), size) == 0, "dynamic loopback bind");
        require(getsockname(sock, reinterpret_cast<sockaddr*>(&addr), &size) == 0 && listen(sock, 1) == 0, "listen");
        const auto port = ntohs(addr.sin_port);
        require(ownsLoopbackListener(GetCurrentProcessId(), port), "expected listener owner");
        require(!ownsLoopbackListener(0, port), "foreign listener owner");
        require(checkLoopbackPort(port) != 0, "port conflict");
    }
    require(checkLoopbackPort(ntohs(addr.sin_port)) == 0, "port release");
    std::cout << "PASS forward listener ownership, conflict and release\n";
}

int main(int argc, char** argv)
try
{
    std::istringstream options{ "hostname example\r\nuser test\nport 2222\nidentitiesonly yes\nidentityagent none\n"
                                "identityfile none\nidentityfile ~/test key\nidentityfile relative\nidentityfile //server/share/key\n" };
    const auto cfg = parseKeyConfig(options, "C:/home");
    require(cfg.host == "example" && cfg.user == "test" && cfg.port == "2222" && cfg.identitiesOnly && !cfg.agent &&
            cfg.files.size() == 1 && cfg.files.front() == "C:/home/test key", "SSH key configuration");
    verifyForwardListener();
    require(argc == 3, "expected port and public host fingerprint");
    const std::vector<fs::path> batch{ L"C:\\资料 1.txt", L"C:\\two.txt" };
    require(validateDrop(62, batch) == DropResult::Ready, "exact capacity");
    require(validateDrop(63, batch) == DropResult::Full, "partial batch accepted");
    require(validateDrop(0, { batch.front(), {} }) == DropResult::Invalid, "folder or missing path accepted");
    require(validateDrop(0, { L"relative" }) == DropResult::Invalid, "relative drop accepted");
    require(validateDrop(0, {}) == DropResult::Invalid, "empty drop accepted");
    std::cout << "PASS drop batch validation\n";
    const std::string port{ argv[1] };
    const std::string fingerprint{ argv[2] };
    const auto target = L"fixture@127.0.0.1:" + std::to_wstring(std::stoi(port));
    CredentialVault vault{ fs::current_path() / L"vault" };
    std::string password;
    std::getline(std::cin, password);
    const auto id = vault.store(target, password);
    SecureZeroMemory(password.data(), password.size());
    const auto cleanup = wil::scope_exit([&]() noexcept {
        try
        {
            vault.erase(id);
        }
        CATCH_LOG();
    });

    auto login = [&](SftpClient& client, const std::string& pin, const std::wstring& destination) {
        require(client.connect("127.0.0.1", port) == pin, "host key mismatch");
        vault.use(id, destination, [&](std::string_view secret) { client.login("fixture", secret); });
    };
    {
        SftpClient other;
        expectFailure([&] { login(other, fingerprint + "!", target); }, "wrong host key accepted");
    }
    {
        SftpClient other;
        expectFailure([&] { login(other, fingerprint, target + L"-other"); }, "wrong vault destination accepted");
    }
    {
        SftpClient other;
        require(other.connect("127.0.0.1", port) == fingerprint, "unexpected host key");
        expectFailure([&] { other.login("fixture", "invalid"); }, "wrong password accepted");
    }
    std::optional<SftpClient> session{ std::in_place };
    auto& client = *session;
    login(client, fingerprint, target);
    std::cout << "PASS static libssh2 " << libssh2_version(0) << ", host key, DPAPI and password authentication\n";

    const auto listing = client.list("/");
    require(listing.size() == 2, "unexpected or unsafe listing entries");
    require(std::ranges::any_of(listing, [](const auto& entry) { return entry.folder && entry.name == "资料 1"; }), "missing directory");
    require(std::ranges::any_of(listing, [](const auto& entry) { return !entry.folder && entry.name == "empty"; }), "missing file");
    const auto& folder = listing[0];
    const auto& empty = listing[1];
    require(!folder.size && !folder.modified && empty.size == 0u && empty.modified == 1700000000u,
            "missing metadata or zero size confused with unknown");
    require(client.list("/资料 1").empty(), "expected empty subdirectory");
    expectFailure([&] { client.list("/denied"); }, "denied directory was readable");
    std::cout << "PASS UTF-8 directory, multi-page listing, filtered names, empty and denied directories\n";

    const std::string remote{ "/资料 1/测试 data.bin" };
    const fs::path local{ L"测试 data.bin" };
    const auto data = readFile("input.bin");
    SftpClient::Progress sent;
    client.upload("input.bin", remote, &sent);
    require(sent.bytes == data.size() && sent.total == data.size(), "upload progress mismatch");
    const auto children = client.list("/资料 1");
    require(children.size() == 1 && !children[0].folder && children[0].name == "测试 data.bin", "uploaded entry missing");
    expectFailure([&] { client.upload("empty", remote); }, "overwrote remote file");
    require(children[0].size == data.size() && !children[0].modified, "size without modification time");
    SftpClient::Progress received;
    client.download(remote, local, &received);
    require(received.bytes == data.size() && received.total == data.size(), "download progress mismatch");
    expectFailure([&] { client.download("/empty", local); }, "overwrote local file");
    require(readFile(local) == data, "binary mismatch after round trip");
    client.upload("empty", "/zero");
    client.download("/zero", "copy.zero");
    require(readFile("copy.zero").empty(), "zero-length file mismatch");
    std::cout << "PASS " << data.size() << "-byte round trip, empty file and no overwrite\n";

    expectFailure([&] { client.upload("input.bin", "/fail-write"); }, "server write failure ignored");
    expectFailure([&] { client.download("/fail-read", "partial"); }, "server read failure ignored");
    require(!fs::exists("partial"), "incomplete local file left behind");
    client.upload("input.bin", "/truncated");
    expectFailure([&] { client.download("/truncated", "retry"); }, "premature EOF accepted");
    require(!fs::exists("retry"), "truncated download left behind");
    client.upload("input.bin", "/growing");
    expectFailure([&] { client.download("/growing", "retry"); }, "oversized download accepted");
    require(!fs::exists("retry"), "oversized download left behind");
    client.upload("input.bin", "/unknown-size");
    SftpClient::Progress streamed;
    client.download("/unknown-size", "stream", &streamed);
    require(streamed.bytes == data.size() && streamed.total == 0, "unknown length must stay indeterminate");
    require(readFile("stream") == data, "missing size metadata prevented download");
    std::cout << "PASS early EOF, file growth, partial cleanup and unknown-size streaming\n";
    client.download(remote, "retry");
    require(readFile("retry") == data, "session did not recover");
    std::cout << "PASS failed write/read cleanup, continued transfers on same connection\n";

    const auto start = std::chrono::steady_clock::now();
    session.reset();
    const auto elapsed = std::chrono::steady_clock::now() - start;
    require(elapsed < std::chrono::seconds{ 5 }, "silent peer stalled session teardown");
    std::cout << "PASS silent peer shutdown in " << std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() << " ms\n";
    return 0;
}
catch (const std::exception& error)
{
    std::cerr << "FAIL " << error.what() << '\n';
    return 1;
}

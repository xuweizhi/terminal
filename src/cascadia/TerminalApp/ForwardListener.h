// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.
#pragma once

#include <winsock2.h>
#include <iphlpapi.h>
#include <vector>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")

namespace TerminalConnections
{
    inline int checkLoopbackPort(unsigned short port)
    {
        WSADATA data{};
        const int error = WSAStartup(MAKEWORD(2, 2), &data);
        if (error)
        {
            return error;
        }
        const auto cleanup = wil::scope_exit([] { WSACleanup(); });
        const auto sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (sock == INVALID_SOCKET)
        {
            return WSAGetLastError();
        }
        const auto closeSocket = wil::scope_exit([&] { closesocket(sock); });
        const BOOL exclusive = TRUE;
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(port);
        if (setsockopt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) ||
            ::bind(sock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)))
        {
            return WSAGetLastError();
        }
        return 0;
    }

    inline bool ownsLoopbackListener(DWORD pid, unsigned short port)
    {
        DWORD size = 4096;
        std::vector<BYTE> buffer;
        // The table may grow between sizing and retrieval.
        for (int attempt = 0; ; ++attempt)
        {
            buffer.resize(size);
            const auto result = GetExtendedTcpTable(buffer.data(), &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
            if (result != ERROR_INSUFFICIENT_BUFFER || attempt == 3)
            {
                THROW_IF_WIN32_ERROR(result);
                break;
            }
        }
        const auto table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(buffer.data());
        for (DWORD i = 0; i < table->dwNumEntries; ++i)
        {
            const auto& row = table->table[i];
            if (row.dwOwningPid == pid && row.dwLocalAddr == htonl(INADDR_LOOPBACK) && row.dwLocalPort == htons(port))
            {
                return true;
            }
        }
        return false;
    }
}

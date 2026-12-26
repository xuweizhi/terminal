// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objbase.h>
#include <wil/resource.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include "../../TerminalApp/SessionLog.h"

using TerminalApp::SessionLog;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

static void check(bool condition, const char* message)
{
    if (!condition)
    {
        throw std::runtime_error(message);
    }
    std::printf("PASS %s\n", message);
}

static std::string readLog(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        throw std::runtime_error("Cannot read test log");
    }
    return { std::istreambuf_iterator<char>{ file }, {} };
}

static bool released(const fs::path& path)
{
    const wil::unique_hfile file{ CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr) };
    return !!file;
}

static void isolation(const fs::path& dir)
{
    SessionLog left{ dir, false };
    SessionLog right{ dir, true };
    check(left.path() != right.path() && left.path().parent_path() == dir, "distinct files in isolated directory");
    left.append(L"too early");
    check(left.start() && !left.start() && right.start(), "independent activation and no duplicate start");
    left.append(L"\x1b[3");
    right.append(L"\x1b[33mRIGHT\x1b[0m\r\n");
    left.append(L"1m左\t");
    left.append(std::wstring_view{ L"\xd83d", 1 });
    left.append(L"\xde80\x1b[0m\r\n");
    left.append(L"\x1b]0;private");
    left.append(L" title\x07\x1b]52;c;hidden\x1b");
    left.append(L"\\\x1bP1;secret\x1b\\\x1b(A");
    left.append(L"\x009b" L"31m\x009d" L"8;;link\x009c" L"end\x07");
    check(left.stop() == ERROR_SUCCESS && released(left.path()), "stop drains and releases the file");
    left.append(L"late");
    right.append(L"still running");
    const auto until = std::chrono::steady_clock::now() + 3s;
    while (!readLog(right.path()).ends_with("still running") && std::chrono::steady_clock::now() < until)
    {
        std::this_thread::sleep_for(5ms);
    }
    check(readLog(right.path()) == "\x1b[33mRIGHT\x1b[0m\r\nstill running", "other pane streams ANSI immediately and independently");
    check(left.stop() == ERROR_SUCCESS && readLog(left.path()) == "左\t🚀\r\nend", "plain UTF-8, split controls and surrogate, no late output");
    check(right.stop() == ERROR_SUCCESS && released(right.path()), "second pane closes independently");

    fs::path next;
    {
        SessionLog restarted{ dir, false };
        restarted.start();
        next = restarted.path();
        restarted.append(L"next");
        restarted.append(L"\xd800");
    }
    check(released(next) && readLog(next) == "next\xef\xbf\xbd" && readLog(left.path()) == "左\t🚀\r\nend",
          "destruction flushes trailing incomplete UTF-16 to a new file without overwriting");
}

static void lifecycle(const fs::path& dir)
{
    SessionLog canceled{ dir, false };
    canceled.append(L"disconnected during setup");
    canceled.requestStop();
    check(!canceled.start(), "disconnect during binding wins over activation");
    check(canceled.stop() == ERROR_SUCCESS && !fs::exists(canceled.path()),
          "disconnect before subscription is ready leaves no file");

    wil::unique_event completed{ wil::EventOptions::ManualReset };
    std::atomic<int> reports{};
    SessionLog recording{ dir, false, [&](DWORD error) {
                             if (!error)
                             {
                                 ++reports;
                             }
                             completed.SetEvent();
                         } };
    recording.start();
    recording.append(L"before");
    const auto until = std::chrono::steady_clock::now() + 3s;
    while (readLog(recording.path()) != "before" && std::chrono::steady_clock::now() < until)
    {
        std::this_thread::sleep_for(5ms);
    }
    recording.append(L"\x1b]0;title\x1b");
    std::this_thread::sleep_for(20ms);
    recording.append(L"\\\xd83d");
    std::this_thread::sleep_for(20ms);
    recording.append(L"\xde80");
    recording.append(L"\x1b]test\x1bXhidden\aafter");
    recording.append(L"\x1bPignored\aagain\x1b\\\x1b[31");
    recording.requestStop();
    std::jthread late{ [&] {
        for (int i = 0; i < 1000; ++i)
        {
            recording.append(L"late");
        }
    } };
    check(completed.wait(3000) && reports == 1 && released(recording.path()),
          "asynchronous stop notifies once after file closes");
    check(recording.stop() == ERROR_SUCCESS && readLog(recording.path()) == "before🚀after",
          "in-flight output fenced, split OSC and UTF-16 survive worker batches");
}

static void encoding(const fs::path& dir)
{
    SessionLog plain{ dir, false };
    SessionLog ansi{ dir, true };
    plain.start();
    ansi.start();
    const auto binary = std::wstring_view{ L"X\0\x1b[31mY\x7f", 9 };
    plain.append(binary);
    ansi.append(binary);
    plain.append(L"\x0090hidden\x009c\x0098hidden\x009c\x009ehidden\x009c\x009fhidden\x009c");
    plain.append(L"\x1bXhidden\x1b\\\x1b^hidden\x1b\\\x1b_hidden\x1b\\");
    plain.append(L"\r\n\t");
    check(ansi.stop() == ERROR_SUCCESS && readLog(ansi.path()) == std::string("X\0\x1b[31mY\x7f", 9),
          "ANSI retains NUL, CSI and DEL using explicit lengths");
    check(plain.stop() == ERROR_SUCCESS && readLog(plain.path()) == "XY\r\n\t",
          "plain text strips C0, DEL, C1 and ESC control strings");

    SessionLog invalid{ dir, false };
    invalid.start();
    invalid.append(L"\xd83d\x1b[0m\xde80");
    check(invalid.stop() == ERROR_SUCCESS && readLog(invalid.path()) == "\xef\xbf\xbd\xef\xbf\xbd",
          "stripping controls cannot form a surrogate pair from two isolated halves");
}

static void draining(const fs::path& dir)
{
    wil::unique_event closing{ wil::EventOptions::ManualReset };
    wil::unique_event unblock{ wil::EventOptions::ManualReset };
    SessionLog slow{ dir, false, [&](DWORD) {
                        closing.SetEvent();
                        unblock.wait(5000);
                    } };
    SessionLog other{ dir, false };
    slow.start();
    other.start();
    slow.append(L"tail");
    slow.requestStop();
    check(closing.wait(3000), "first worker held in completion");
    other.append(L"independent");
    check(other.stop() == ERROR_SUCCESS && readLog(other.path()) == "independent", "other pane drains while first worker is held");
    unblock.SetEvent();
    check(slow.stop() == ERROR_SUCCESS && readLog(slow.path()) == "tail", "delayed completion keeps queued tail");
}

static void failures(const fs::path& dir)
{
    const auto blocker = dir / L"not-a-directory";
    std::ofstream(blocker) << "preserved";
    bool rejected = false;
    try
    {
        SessionLog invalid{ blocker, false };
    }
    catch (const std::exception&)
    {
        rejected = true;
    }
    check(rejected && readLog(blocker) == "preserved", "invalid directory fails without truncation");

    std::atomic<int> errors{};
    wil::unique_event failed{ wil::EventOptions::ManualReset };
    SessionLog blocked{ dir, false, [&](DWORD error) {
                           if (error == ERROR_LOCK_VIOLATION)
                           {
                               ++errors;
                           }
                           failed.SetEvent();
                       } };
    SessionLog unaffected{ dir, false };
    blocked.start();
    unaffected.start();
    wil::unique_hfile lock{ CreateFileW(blocked.path().c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr) };
    OVERLAPPED range{};
    check(lock && LockFileEx(lock.get(), LOCKFILE_FAIL_IMMEDIATELY | LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &range),
          "lock a range after successful creation");
    blocked.append(L"must fail");
    unaffected.append(L"healthy");
    check(failed.wait(3000), "write failure reported while terminal still running");
    blocked.append(L"late");
    lock.reset();
    check(blocked.stop() == ERROR_LOCK_VIOLATION && errors == 1 && released(blocked.path()) && readLog(blocked.path()).empty(),
          "one failure notice, no write after failure, handle released");
    check(unaffected.stop() == ERROR_SUCCESS && readLog(unaffected.path()) == "healthy", "failure contained to one pane");

    SessionLog slow{ dir, false };
    slow.start();
    slow.append(std::wstring(SessionLog::maxPendingChars + 1, L'x'));
    check(slow.stop() == ERROR_BUFFER_OVERFLOW && released(slow.path()), "bounded queue stops instead of blocking or silently losing data");
    SessionLog retry{ dir, false };
    retry.start();
    retry.append(L"ok");
    check(retry.stop() == ERROR_SUCCESS && readLog(retry.path()) == "ok", "fresh recording works after failure");
}

int main()
try
{
    const auto dir = fs::current_path() / (L"logs-" + std::to_wstring(GetCurrentProcessId()));
    if (fs::exists(dir))
    {
        throw std::runtime_error("Test directory already exists");
    }
    const auto cleanup = wil::scope_exit([&] {
        std::error_code ignored;
        fs::remove_all(dir, ignored);
    });
    isolation(dir);
    lifecycle(dir);
    encoding(dir);
    draining(dir);
    failures(dir);
    return 0;
}
catch (const std::exception& ex)
{
    std::fprintf(stderr, "FAIL %s\n", ex.what());
    return 1;
}

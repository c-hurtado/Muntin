#pragma once

#include <windows.h>
#include <sddl.h>

#include <algorithm>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <common/SettingsAPI/settings_objects.h>

// The status feed (v-next #6): what Muntin is doing, one JSON object per line on a named pipe. A client gets the current line when
// it connects and a new one whenever it changes. Outbound only: nothing a client sends is read.
namespace StatusFeed
{
    // \\.\pipe\Muntin-<Windows session>: each signed-in user has a Muntin of their own
    inline std::wstring PipeName()
    {
        DWORD session = 0;
        ProcessIdToSessionId(GetCurrentProcessId(), &session);
        return L"\\\\.\\pipe\\Muntin-" + std::to_wstring(session);
    }

    // Registered, so that no other program's own message means the same
    inline UINT ClientMessage() noexcept
    {
        static const UINT message = RegisterWindowMessageW(L"{3c1f7a52-9b0e-4d8a-a1c6-7e54d2b9f013}");
        return message;
    }

    struct Monitor
    {
        std::wstring monitor;
        bool primary{};
        int page{};
        int pages{ 1 };
        bool stage{};
        std::wstring layout; // Stage layout name; empty in dock mode
        int docked{}; // windows docked on the current page
        int strip{}; // windows in the Stage strip
    };

    // Without the newline. scene: the layout last loaded or saved, empty for none (written as null).
    inline std::wstring ToJson(const std::wstring& scene, const std::vector<std::wstring>& scenes, std::vector<Monitor> monitors)
    {
        std::sort(monitors.begin(), monitors.end(), [](const Monitor& a, const Monitor& b) { return a.monitor < b.monitor; });

        json::JsonArray names;
        for (const auto& name : scenes)
        {
            names.Append(json::value(name));
        }

        json::JsonArray list;
        for (const auto& m : monitors)
        {
            json::JsonObject entry;
            entry.SetNamedValue(L"monitor", json::value(m.monitor));
            entry.SetNamedValue(L"primary", json::value(m.primary));
            entry.SetNamedValue(L"page", json::value(m.page));
            entry.SetNamedValue(L"pages", json::value(m.pages));
            entry.SetNamedValue(L"mode", json::value(std::wstring{ m.stage ? L"stage" : L"dock" }));
            entry.SetNamedValue(L"layout", json::value(m.layout));
            entry.SetNamedValue(L"docked", json::value(m.docked));
            entry.SetNamedValue(L"strip", json::value(m.strip));
            list.Append(entry);
        }

        json::JsonObject status;
        status.SetNamedValue(L"version", json::value(1));
        status.SetNamedValue(L"scene", scene.empty() ? winrt::Windows::Data::Json::JsonValue::CreateNullValue() : json::value(scene));
        status.SetNamedValue(L"scenes", names);
        status.SetNamedValue(L"monitors", list);
        return std::wstring{ status.Stringify() };
    }

    // Full access for SYSTEM and the user Muntin runs as, nothing for anyone else
    inline PSECURITY_DESCRIPTOR CurrentUserOnly() noexcept
    {
        HANDLE token{};
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        {
            return nullptr;
        }

        alignas(TOKEN_USER) BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
        DWORD size = 0;
        const bool got = GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &size);
        CloseHandle(token);
        wchar_t* sid{};
        if (!got || !ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer)->User.Sid, &sid))
        {
            return nullptr;
        }

        const std::wstring sddl = std::wstring{ L"D:P(A;;GA;;;SY)(A;;GA;;;" } + sid + L")";
        LocalFree(sid);
        PSECURITY_DESCRIPTOR descriptor{};
        ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr);
        return descriptor;
    }

    // The server. A thread of its own waits for clients, queues each one and posts `message` to the window. The message carries
    // nothing: any process can post it, so no handle is ever taken from it. TakeClients and Send run on the thread of that window.
    class Server
    {
    public:
        static constexpr size_t MaxClients = 8;

        Server(HWND window, UINT message, const std::wstring& name = PipeName()) noexcept :
            m_window(window), m_message(message), m_name(name)
        {
            m_security = CurrentUserOnly();
            m_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            // The first instance: fails when something else already serves the name, then there is no feed
            const HANDLE first = m_security && m_stop ? Create(FILE_FLAG_FIRST_PIPE_INSTANCE) : INVALID_HANDLE_VALUE;
            if (first != INVALID_HANDLE_VALUE)
            {
                m_thread = std::thread([this, first] { Accept(first); });
            }
        }

        ~Server()
        {
            if (m_thread.joinable())
            {
                SetEvent(m_stop);
                m_thread.join();
            }

            for (const auto& list : { m_clients, m_waiting })
            {
                for (const HANDLE client : list)
                {
                    CloseHandle(client);
                }
            }

            if (m_stop)
            {
                CloseHandle(m_stop);
            }

            LocalFree(m_security);
        }

        Server(const Server&) = delete;
        Server& operator=(const Server&) = delete;

        bool Listening() const noexcept { return m_thread.joinable(); }
        bool HasClients() const noexcept { return !m_clients.empty(); }

        // The queued clients get the current line at once. The ones already here get it too when it is new to them, so that
        // every client has the same last line.
        void TakeClients(const std::string& line) noexcept
        {
            std::vector<HANDLE> waiting;
            {
                const std::lock_guard guard(m_lock);
                waiting.swap(m_waiting);
            }

            if (waiting.empty())
            {
                return;
            }

            Send(line);
            for (const HANDLE client : waiting)
            {
                if (m_clients.size() < MaxClients && Write(client, line))
                {
                    m_clients.push_back(client);
                }
                else
                {
                    CloseHandle(client);
                }
            }
        }

        // Sends the line to every client when it differs from the last one sent; drops the clients that are gone
        void Send(const std::string& line) noexcept
        {
            if (line == m_last)
            {
                DropGone();
                return;
            }

            m_last = line;
            std::erase_if(m_clients, [&](HANDLE client) {
                const bool gone = !Write(client, line);
                if (gone)
                {
                    CloseHandle(client);
                }

                return gone;
            });
        }

    private:
        HANDLE Create(DWORD flags) noexcept
        {
            SECURITY_ATTRIBUTES attributes{ sizeof(SECURITY_ATTRIBUTES), m_security, FALSE };
            return CreateNamedPipeW(m_name.c_str(), PIPE_ACCESS_OUTBOUND | FILE_FLAG_OVERLAPPED | flags, PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, PIPE_UNLIMITED_INSTANCES, 64 * 1024, 0, 0, &attributes);
        }

        // Never waits: a client that doesn't read until its buffer is full is dropped
        static bool Write(HANDLE pipe, const std::string& data) noexcept
        {
            OVERLAPPED overlapped{};
            overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!overlapped.hEvent)
            {
                return false;
            }

            DWORD written = 0;
            bool done = WriteFile(pipe, data.data(), static_cast<DWORD>(data.size()), nullptr, &overlapped);
            if (done || GetLastError() == ERROR_IO_PENDING)
            {
                done = GetOverlappedResult(pipe, &overlapped, &written, FALSE);
                if (!done)
                {
                    CancelIoEx(pipe, &overlapped);
                    GetOverlappedResult(pipe, &overlapped, &written, TRUE); // The structure is ours again
                    done = false;
                }
            }

            CloseHandle(overlapped.hEvent);
            return done && written == data.size();
        }

        // An empty write fails once the client has closed its end
        void DropGone() noexcept
        {
            std::erase_if(m_clients, [](HANDLE client) {
                const bool gone = !Write(client, {});
                if (gone)
                {
                    CloseHandle(client);
                }

                return gone;
            });
        }

        void Accept(HANDLE pipe) noexcept
        {
            const HANDLE connected = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            while (connected && pipe != INVALID_HANDLE_VALUE)
            {
                OVERLAPPED overlapped{};
                overlapped.hEvent = connected;
                ResetEvent(connected);
                bool ok = ConnectNamedPipe(pipe, &overlapped);
                const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
                if (error == ERROR_PIPE_CONNECTED)
                {
                    ok = true;
                }
                else if (error == ERROR_IO_PENDING)
                {
                    const HANDLE events[]{ m_stop, connected };
                    DWORD ignored = 0;
                    if (WaitForMultipleObjects(2, events, FALSE, INFINITE) != WAIT_OBJECT_0 + 1)
                    {
                        CancelIoEx(pipe, &overlapped);
                        GetOverlappedResult(pipe, &overlapped, &ignored, TRUE);
                        break;
                    }

                    ok = GetOverlappedResult(pipe, &overlapped, &ignored, FALSE);
                }

                if (WaitForSingleObject(m_stop, 0) == WAIT_OBJECT_0)
                {
                    break;
                }

                // The next instance first, so that the name is never without one
                HANDLE next = Create(0);
                if (ok)
                {
                    {
                        const std::lock_guard guard(m_lock);
                        m_waiting.push_back(pipe);
                    }

                    PostMessageW(m_window, m_message, 0, 0);
                }
                else
                {
                    CloseHandle(pipe);
                }

                // Out of resources: tried again each second, the feed doesn't end for good
                while (next == INVALID_HANDLE_VALUE && WaitForSingleObject(m_stop, 1000) == WAIT_TIMEOUT)
                {
                    next = Create(0);
                }

                pipe = next;
            }

            if (pipe != INVALID_HANDLE_VALUE)
            {
                CloseHandle(pipe);
            }

            if (connected)
            {
                CloseHandle(connected);
            }
        }

        const HWND m_window;
        const UINT m_message;
        const std::wstring m_name;
        PSECURITY_DESCRIPTOR m_security{};
        HANDLE m_stop{};
        std::thread m_thread;
        std::vector<HANDLE> m_clients;
        std::mutex m_lock;
        std::vector<HANDLE> m_waiting; // Connected, not yet taken by the window's thread; under m_lock
        std::string m_last;
    };

    // The first line the server sends, without the newline; nothing when there is no server or it doesn't answer in time
    inline std::optional<std::string> ReadLine(const std::wstring& name = PipeName(), DWORD timeoutMillis = 5000) noexcept
    {
        const ULONGLONG until = GetTickCount64() + timeoutMillis;
        HANDLE pipe = INVALID_HANDLE_VALUE;
        for (;;)
        {
            // Identification only: whoever serves the name can't act as this user
            pipe = CreateFileW(name.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
            if (pipe != INVALID_HANDLE_VALUE || GetLastError() != ERROR_PIPE_BUSY || GetTickCount64() >= until)
            {
                break;
            }

            WaitNamedPipeW(name.c_str(), 100);
        }

        if (pipe == INVALID_HANDLE_VALUE)
        {
            return std::nullopt;
        }

        std::string line;
        std::optional<std::string> result;
        while (!result && GetTickCount64() < until)
        {
            DWORD available = 0;
            if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr))
            {
                break;
            }

            char buffer[4096];
            DWORD read = 0;
            if (available == 0)
            {
                Sleep(10);
            }
            else if (ReadFile(pipe, buffer, (std::min)(available, static_cast<DWORD>(sizeof(buffer))), &read, nullptr))
            {
                line.append(buffer, read);
                if (const auto end = line.find('\n'); end != std::string::npos)
                {
                    result = line.substr(0, end);
                }
            }
        }

        CloseHandle(pipe);
        return result;
    }
}

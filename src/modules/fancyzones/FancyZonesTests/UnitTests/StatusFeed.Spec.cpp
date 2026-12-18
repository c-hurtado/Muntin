#include "pch.h"

#include <FancyZonesLib/StatusFeed.h>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace FancyZonesUnitTests
{
    TEST_CLASS (StatusFeedUnitTests)
    {
        static constexpr UINT Posted = WM_APP + 1;

        // Hands the posted client to the server, as the window procedure of FancyZones does
        static bool Pump(HWND window, StatusFeed::Server& server, const std::string& line)
        {
            const ULONGLONG until = GetTickCount64() + 3000;
            MSG message{};
            while (GetTickCount64() < until)
            {
                if (PeekMessageW(&message, window, Posted, Posted, PM_REMOVE))
                {
                    server.TakeClients(line);
                    return true;
                }

                Sleep(5);
            }

            return false;
        }

    public:
        TEST_METHOD (NoSceneIsNullAndMonitorsAreInOrder)
        {
            const auto text = StatusFeed::ToJson(L"", { L"work" }, { { L"B", false, 1, 3, true, L"pair", 0, 2 }, { L"A", true, 0, 3, false, L"", 4, 0 } });
            const auto status = winrt::Windows::Data::Json::JsonObject::Parse(text);
            Assert::IsTrue(status.GetNamedValue(L"scene").ValueType() == json::JsonValueType::Null);
            Assert::AreEqual(1u, status.GetNamedArray(L"scenes").Size());
            const auto monitors = status.GetNamedArray(L"monitors");
            Assert::AreEqual(std::wstring{ L"A" }, std::wstring{ monitors.GetObjectAt(0).GetNamedString(L"monitor") });
            Assert::AreEqual(std::wstring{ L"dock" }, std::wstring{ monitors.GetObjectAt(0).GetNamedString(L"mode") });
            Assert::AreEqual(std::wstring{ L"stage" }, std::wstring{ monitors.GetObjectAt(1).GetNamedString(L"mode") });
            Assert::AreEqual(2.0, monitors.GetObjectAt(1).GetNamedNumber(L"strip"));
            Assert::IsTrue(text.find(L'\n') == std::wstring::npos);
        }

        TEST_METHOD (ALaterClientLeavesNoOneWithAnOldLine)
        {
            const std::wstring name = L"\\\\.\\pipe\\MuntinTestLate" + std::to_wstring(GetCurrentProcessId());
            const HWND window = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
            {
                StatusFeed::Server server(window, Posted, name);
                const auto connect = [&] { return CreateFileW(name.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr); };
                const HANDLE first = connect();
                Assert::IsTrue(Pump(window, server, "a\n"));
                const HANDLE second = connect();
                Assert::IsTrue(Pump(window, server, "b\n"));
                server.Send("a\n"); // Back to what it was before the second one came

                for (const auto& [client, expected] : { std::pair{ first, std::string{ "a\nb\na\n" } }, std::pair{ second, std::string{ "b\na\n" } } })
                {
                    char buffer[64]{};
                    DWORD read = 0;
                    std::string got;
                    while (got.size() < expected.size() && ReadFile(client, buffer, sizeof(buffer), &read, nullptr))
                    {
                        got.append(buffer, read);
                    }

                    Assert::AreEqual(expected, got);
                    CloseHandle(client);
                }
            }

            DestroyWindow(window);
        }

        TEST_METHOD (AClientGetsTheLineThenTheChangesAndIsDroppedWhenItLeaves)
        {
            const std::wstring name = L"\\\\.\\pipe\\MuntinTest" + std::to_wstring(GetCurrentProcessId());
            const HWND window = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
            {
                StatusFeed::Server server(window, Posted, name);
                Assert::IsTrue(server.Listening());
                Assert::IsFalse(StatusFeed::Server(window, Posted, name).Listening(), L"the name is taken");

                const HANDLE client = CreateFileW(name.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
                Assert::IsTrue(client != INVALID_HANDLE_VALUE);
                Assert::IsTrue(Pump(window, server, "one\n"));
                server.Send("two\n");
                server.Send("two\n"); // Unchanged: not sent again

                char buffer[64]{};
                DWORD read = 0;
                std::string got;
                while (got.size() < 8 && ReadFile(client, buffer, sizeof(buffer), &read, nullptr))
                {
                    got.append(buffer, read);
                }

                Assert::AreEqual(std::string{ "one\ntwo\n" }, got);
                DWORD available = 1;
                Assert::IsTrue(PeekNamedPipe(client, nullptr, 0, nullptr, &available, nullptr));
                Assert::AreEqual(0ul, available);

                CloseHandle(client);
                server.Send("two\n");
                Assert::IsFalse(server.HasClients());

                // The next client is served too
                std::optional<std::string> line;
                std::thread reader([&] { line = StatusFeed::ReadLine(name); });
                const bool added = Pump(window, server, "three\n");
                reader.join();
                Assert::IsTrue(added);
                Assert::AreEqual(std::string{ "three" }, line.value_or(""));
            }

            Assert::IsFalse(StatusFeed::ReadLine(name, 200).has_value());
            DestroyWindow(window);
        }
    };
}

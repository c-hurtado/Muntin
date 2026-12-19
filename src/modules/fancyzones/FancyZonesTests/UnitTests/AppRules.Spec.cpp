#include "pch.h"

#include <FancyZonesLib/AppRules.h>
#include <FancyZonesLib/DecisionJournal.h>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace AppRulesUnitTests
{
    TEST_CLASS (AppRulesUnitTests)
    {
    public:
        TEST_METHOD (APackagedAppIsTheSameAfterAnUpdate)
        {
            constexpr auto old = L"C:\\Program Files\\WindowsApps\\Microsoft.WindowsTerminal_1.24.1.0_x64__8wekyb3d8bbwe\\WindowsTerminal.exe";
            Assert::IsTrue(AppRules::SameProgram(old, L"C:\\Program Files\\WindowsApps\\Microsoft.WindowsTerminal_1.25.2.0_x64__8wekyb3d8bbwe\\windowsterminal.exe"));
            Assert::IsFalse(AppRules::SameProgram(old, L"C:\\Program Files\\WindowsApps\\Microsoft.WindowsTerminalPreview_1.24.1.0_x64__8wekyb3d8bbwe\\WindowsTerminal.exe"));
            Assert::IsFalse(AppRules::SameProgram(L"C:\\a\\app.exe", L"C:\\b\\app.exe"));
        }

        TEST_METHOD (AddKeepsTheOthersAndIgnoresCase)
        {
            Assert::AreEqual(std::wstring{ L"A.exe\r\nB.exe" }, AppRules::Add(L"A.exe", L"B.exe"));
            Assert::AreEqual(std::wstring{ L"a.exe" }, AppRules::Add(L"a.exe", L"A.EXE"));
            Assert::AreEqual(std::wstring{ L"A.exe" }, AppRules::Add(L"", L"A.exe"));
            Assert::AreEqual(std::wstring{ L"A.exe\r\nB.exe" }, AppRules::Add(L"A.exe\r\n\r\n", L"B.exe"));
        }

        TEST_METHOD (RemoveDropsOneApp)
        {
            Assert::AreEqual(std::wstring{ L"A.exe\r\nC.exe" }, AppRules::Remove(L"A.exe\nb.exe\r\nC.exe", L"B.exe"));
            Assert::AreEqual(std::wstring{}, AppRules::Remove(L"A.exe", L"a.exe"));
            Assert::AreEqual(std::wstring{ L"A.exe" }, AppRules::Remove(L"A.exe", L"B.exe"));
        }

        TEST_METHOD (OnlyAProcessNameIsValid)
        {
            Assert::IsTrue(AppRules::IsValidApp(L"UnrealEditor.exe"));
            Assert::IsFalse(AppRules::IsValidApp(L""));
            Assert::IsFalse(AppRules::IsValidApp(L"   "));
            Assert::IsFalse(AppRules::IsValidApp(L"C:\\x\\a.exe"));
            Assert::IsFalse(AppRules::IsValidApp(L"a*.exe"));
        }

        TEST_METHOD (JournalLogsAVerdictOncePerWindowAndKeepsTheLast)
        {
            auto& journal = DecisionJournal::instance();
            Assert::IsTrue(journal.IsNew(0xABCDEF, L"ToolWindow"));
            DecisionJournal::Entry entry;
            entry.window = 0xABCDEF;
            entry.verdict = L"ToolWindow";
            entry.title = L"a \"quoted\"\ttitle";
            journal.Add(entry);
            Assert::IsFalse(journal.IsNew(0xABCDEF, L"ToolWindow"));
            Assert::IsTrue(journal.IsNew(0xABCDEF, L"Processable"));
            Assert::IsTrue(journal.ToJson().find(L"a \\\"quoted\\\"\\ttitle") != std::wstring::npos);

            for (int i = 0; i < 2 * static_cast<int>(DecisionJournal::Capacity); ++i)
            {
                DecisionJournal::Entry other;
                other.window = static_cast<uint64_t>(i) + 1000ull;
                other.verdict = L"Processable";
                journal.Add(other);
            }

            Assert::AreEqual(DecisionJournal::Capacity, journal.Entries().size());
        }
    };
}

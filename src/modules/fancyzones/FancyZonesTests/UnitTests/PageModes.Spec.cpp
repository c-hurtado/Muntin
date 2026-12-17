#include "pch.h"

#include <FancyZonesLib/PageModes.h>
#include <FancyZonesLib/Settings.h>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace FancyZonesUnitTests
{
    TEST_CLASS (PageModesUnitTests)
    {
        const PageModes::Mode dock{ 0, L"" };
        const PageModes::Mode stage{ 1, L"pair" };

    public:
        TEST_METHOD (APageWithoutAnEntryFollowsTheGlobalMode)
        {
            PageModes::Table table;
            Assert::IsTrue(dock == table.Resolve(L"MON_1", 0, dock));
            Assert::IsTrue(stage == table.Resolve(L"MON_1", 3, stage));
        }

        TEST_METHOD (AnEntryWinsOnlyForItsOwnMonitorAndPage)
        {
            PageModes::Table table;
            table.Set(L"MON_1", 1, stage, dock);
            Assert::IsTrue(stage == table.Resolve(L"MON_1", 1, dock));
            Assert::IsTrue(dock == table.Resolve(L"MON_1", 0, dock));
            Assert::IsTrue(dock == table.Resolve(L"MON_2", 1, dock));
        }

        TEST_METHOD (AnEntryEqualToTheGlobalModeIsDropped)
        {
            PageModes::Table table;
            table.Set(L"MON_1", 1, stage, dock);
            Assert::AreEqual<size_t>(1, table.Size());
            table.Set(L"MON_1", 1, dock, dock);
            Assert::AreEqual<size_t>(0, table.Size());
            Assert::IsFalse(table.HasEntry(L"MON_1", 1));
        }

        TEST_METHOD (TheSettingsFileValueParsesAndSkipsBadEntries)
        {
            const auto json = json::JsonObject::Parse(LR"({"MON_1#1":{"mode":1,"layout":"pair"},"MON_2#0":{"mode":9},"bad":3,"nomode":{"layout":"x"}})");
            const auto table = FancyZonesSettings::ParsePageModes(json);
            Assert::AreEqual<size_t>(2, table.Size());
            Assert::IsTrue(PageModes::Mode{ 1, L"pair" } == table.Resolve(L"MON_1", 1, dock));
            Assert::AreEqual(1, table.Resolve(L"MON_2", 0, dock).arrange); // 9 clamps to Stage
            Assert::IsTrue(dock == table.Resolve(L"nomode", 0, dock));
        }
    };
}

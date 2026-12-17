#include "pch.h"

#include <FancyZonesLib/PageModes.h>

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
    };
}

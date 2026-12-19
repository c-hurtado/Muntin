#include "pch.h"

#include <FancyZonesLib/OverviewHit.h>
#include <FancyZonesLib/PageModes.h>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace FancyZonesUnitTests
{
    TEST_CLASS (OverviewHitUnitTests)
    {
        // A 1000 x 800 screen at the origin, fully open, resting on page 0
        OverviewHit::View Open() const { return { { 0, 0, 1000, 800 }, 0.0, DesktopScroll::OverviewZoom }; }

    public:
        TEST_METHOD (AtZoomOneAWindowIsWhereItIs)
        {
            OverviewHit::View view{ { 100, 50, 1100, 850 }, 0.0, 1.0 };
            const OverviewHit::Thumb thumb{ reinterpret_cast<HWND>(1), 100, 300, 400, 200 };
            const RECT place = OverviewHit::Place(view, thumb);
            Assert::AreEqual<LONG>(300, place.left);
            Assert::AreEqual<LONG>(50 + 100, place.top);
            Assert::AreEqual<LONG>(700, place.right);
            Assert::AreEqual<LONG>(350, place.bottom);
        }

        TEST_METHOD (TheTopmostWindowUnderThePointWins)
        {
            const auto view = Open();
            const std::vector<OverviewHit::Thumb> thumbs{ { reinterpret_cast<HWND>(1), 0, 0, 1000, 800 }, { reinterpret_cast<HWND>(2), 0, 0, 400, 400 } };
            const RECT second = OverviewHit::Place(view, thumbs[1]);
            const POINT inside{ (second.left + second.right) / 2, (second.top + second.bottom) / 2 };
            Assert::IsTrue(reinterpret_cast<HWND>(2) == OverviewHit::WindowAt(view, thumbs, inside));
            Assert::IsTrue(nullptr == OverviewHit::WindowAt(view, thumbs, POINT{ 5000, 5000 }));
            // A dragged window looks past itself to what it is held over
            Assert::IsTrue(reinterpret_cast<HWND>(1) == OverviewHit::WindowAt(view, thumbs, inside, reinterpret_cast<HWND>(2)));
        }

        TEST_METHOD (APointInAPageBandBelongsToThatPage)
        {
            const auto view = Open();
            for (int page = 0; page < 2; page++)
            {
                const RECT band = OverviewHit::PageBand(view, page);
                const POINT middle{ 500, (band.top + band.bottom) / 2 };
                Assert::AreEqual(page, OverviewHit::PageAt(view, middle, 2));
            }
        }

        TEST_METHOD (TheGapBetweenPagesGoesToTheNearerOne)
        {
            const auto view = Open();
            const RECT first = OverviewHit::PageBand(view, 0);
            const RECT second = OverviewHit::PageBand(view, 1);
            Assert::IsTrue(first.bottom < second.top); // The overview opens a gap
            Assert::AreEqual(0, OverviewHit::PageAt(view, POINT{ 500, first.bottom + 1 }, 2));
            Assert::AreEqual(1, OverviewHit::PageAt(view, POINT{ 500, second.top - 1 }, 2));
        }

        TEST_METHOD (OutsideTheMonitorOrFarFromEveryPageIsNoTarget)
        {
            const auto view = Open();
            Assert::AreEqual(-1, OverviewHit::PageAt(view, POINT{ -1, 400 }, 2));
            Assert::AreEqual(-1, OverviewHit::PageAt(view, POINT{ 500, 100000 }, 2));
        }

        TEST_METHOD (TwoMonitorsOfDifferentScalesEachOwnTheirPoints)
        {
            // Physical pixels: a 1920 wide monitor at 100% and a 2560 wide one at 150% side by side
            const std::vector<OverviewHit::View> views{ { { 0, 0, 1920, 1080 }, 0.0, 0.5 }, { { 1920, 0, 4480, 1440 }, 0.0, 0.5 } };
            Assert::AreEqual(0, OverviewHit::ViewAt(views, POINT{ 1919, 500 }));
            Assert::AreEqual(1, OverviewHit::ViewAt(views, POINT{ 1920, 500 }));
            Assert::AreEqual(-1, OverviewHit::ViewAt(views, POINT{ 4480, 500 }));
            // The same page index maps to bands of each monitor's own height
            Assert::IsTrue(OverviewHit::PageBand(views[1], 0).bottom > OverviewHit::PageBand(views[0], 0).bottom);
        }

        TEST_METHOD (APressIsADragOnlyBeyondTheDragBox)
        {
            Assert::IsFalse(OverviewHit::IsDrag({ 100, 100 }, { 104, 96 }, 4, 4));
            Assert::IsTrue(OverviewHit::IsDrag({ 100, 100 }, { 105, 100 }, 4, 4));
            Assert::IsTrue(OverviewHit::IsDrag({ 100, 100 }, { 100, 95 }, 4, 4));
        }

        TEST_METHOD (ADropMovesOnlyToAnotherPage)
        {
            const OverviewHit::View view{ { 0, 0, 1000, 1000 }, 0, DesktopScroll::OverviewZoom };
            const RECT second = OverviewHit::PageBand(view, 1);
            const POINT point{ 500, (second.top + second.bottom) / 2 };
            Assert::AreEqual(1, OverviewHit::DropPage(view, point, 2, 0));
            Assert::AreEqual(-1, OverviewHit::DropPage(view, point, 2, 1));
            Assert::AreEqual(-1, OverviewHit::DropPage(view, { -5, point.y }, 2, 0));
        }

        TEST_METHOD (ChipSitsInTheTopLeftOfItsPageAsDrawn)
        {
            const auto view = Open();
            for (int page = 0; page < 2; page++)
            {
                const RECT chip = OverviewHit::ChipRect(view, page, 72, 28, 8);
                Assert::AreEqual(258L, chip.left);
                Assert::AreEqual(OverviewHit::PageBand(view, page).top + 8, chip.top);
                Assert::AreEqual(page, OverviewHit::ChipAt(view, POINT{ chip.left, chip.top }, 2, 72, 28, 8));
                Assert::AreEqual(-1, OverviewHit::ChipAt(view, POINT{ chip.right, chip.top }, 2, 72, 28, 8));
            }
        }

        TEST_METHOD (ChipShowsOnlyWholeInsideTheOverview)
        {
            const RECT work{ 0, 40, 1000, 800 };
            Assert::IsTrue(OverviewHit::ChipShown(RECT{ 8, 40, 80, 68 }, work));
            Assert::IsFalse(OverviewHit::ChipShown(RECT{ 8, 39, 80, 67 }, work)); // Into a taskbar at the top
            Assert::IsFalse(OverviewHit::ChipShown(RECT{ 8, -300, 80, -272 }, work)); // A monitor above
            Assert::IsFalse(OverviewHit::ChipShown(RECT{ 8, 790, 80, 818 }, work));
        }

        TEST_METHOD (ClickedChipsChangeOnlyTheirPages)
        {
            const PageModes::Mode dock{ 0, L"" };
            PageModes::Table before;
            before.Set(L"other", 0, { 1, L"pair" }, dock);

            const auto on = PageModes::WithPages(before, L"m", 0b101, 0b100, L"stage", dock);
            Assert::IsFalse(on.HasEntry(L"m", 0)); // Back to the global mode: no entry
            Assert::IsFalse(on.HasEntry(L"m", 1));
            Assert::IsTrue(PageModes::Mode{ 1, L"stage" } == on.Resolve(L"m", 2, dock));
            Assert::IsTrue(on.HasEntry(L"other", 0));

            const auto off = PageModes::WithPages(on, L"m", 0b100, 0, L"stage", dock);
            Assert::IsFalse(off.HasEntry(L"m", 2));
        }
    };
}

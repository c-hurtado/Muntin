#include "pch.h"

#include <FancyZonesLib/PlacementHistory.h>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace FancyZonesUnitTests
{
    TEST_CLASS (PlacementHistoryUnitTests)
    {
        static PlacementHistory::Entry Numbered(int number)
        {
            PlacementHistory::Entry entry;
            entry.windows.push_back({ reinterpret_cast<HWND>(static_cast<intptr_t>(number)) });
            return entry;
        }

        static int NumberOf(const PlacementHistory::Entry& entry)
        {
            return static_cast<int>(reinterpret_cast<intptr_t>(entry.windows[0].window));
        }

        static std::unique_ptr<Dock::Node> Leaf(int window)
        {
            auto node = std::make_unique<Dock::Node>();
            node->window = reinterpret_cast<HWND>(static_cast<intptr_t>(window));
            return node;
        }

        static std::unique_ptr<Dock::Node> Split(int first, int second, float ratio)
        {
            auto node = std::make_unique<Dock::Node>();
            node->sideBySide = true;
            node->ratio = ratio;
            node->first = Leaf(first);
            node->second = Leaf(second);
            return node;
        }

        TEST_METHOD (KeepsTheNewestMoves)
        {
            PlacementHistory::Stack stack;
            for (int i = 1; i <= 25; i++)
            {
                stack.Push(Numbered(i));
            }

            Assert::AreEqual(PlacementHistory::Limit, stack.Size());
            Assert::AreEqual(25, NumberOf(*stack.Top()));
        }

        TEST_METHOD (TakesTheNewestThatAppliesAndKeepsTheRest)
        {
            PlacementHistory::Stack stack;
            for (int i = 1; i <= 3; i++)
            {
                stack.Push(Numbered(i));
            }

            const auto taken = stack.TakeNewest([](const PlacementHistory::Entry& entry) { return NumberOf(entry) < 3; });
            Assert::AreEqual(2, NumberOf(*taken));
            Assert::AreEqual(size_t{ 2 }, stack.Size());
            Assert::AreEqual(3, NumberOf(*stack.Top()));
            Assert::IsFalse(stack.TakeNewest([](const PlacementHistory::Entry&) { return false; }).has_value());
        }

        // Taking the closed window out frees an empty slot elsewhere in the tree
        TEST_METHOD (PruneSurvivesLeavesBeingFreedUnderIt)
        {
            Dock::Tree tree;
            tree.root = std::make_unique<Dock::Node>();
            tree.root->first = Split(1, 0, 0.5f);
            tree.root->second = Leaf(0);
            PlacementHistory::Prune(tree, [](HWND) { return true; });
            for (const auto leaf : tree.Leaves())
            {
                Assert::IsTrue(leaf->window == nullptr);
            }
        }

        TEST_METHOD (ArrivalsAreNotedOnEveryMove)
        {
            PlacementHistory::Stack stack;
            stack.Push(Numbered(1));
            stack.Push(Numbered(2));
            stack.Arrived(reinterpret_cast<HWND>(9));
            Assert::AreEqual(size_t{ 1 }, stack.Top()->arrived.size());
            stack.DropTop();
            Assert::AreEqual(size_t{ 1 }, stack.Top()->arrived.size());
        }

        TEST_METHOD (ShapeIsSplitsAndWindows)
        {
            Assert::IsTrue(PlacementHistory::SameShape(nullptr, nullptr));
            Assert::IsFalse(PlacementHistory::SameShape(Leaf(1).get(), nullptr));
            Assert::IsTrue(PlacementHistory::SameShape(Split(1, 2, 0.5f).get(), Split(1, 2, 0.5f).get()));
            Assert::IsFalse(PlacementHistory::SameShape(Split(1, 2, 0.5f).get(), Split(2, 1, 0.5f).get()));
            Assert::IsFalse(PlacementHistory::SameShape(Split(1, 2, 0.5f).get(), Split(1, 2, 0.6f).get()));
            Assert::IsFalse(PlacementHistory::SameShape(Split(1, 2, 0.5f).get(), Leaf(1).get()));
        }
    };
}

#include "pch.h"

#include <FancyZonesLib/SceneStore.h>
#include <FancyZonesLib/Scenes.h>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace FancyZonesUnitTests
{
    TEST_CLASS (ScenesUnitTests)
    {
        const wchar_t* legacy = LR"({"Work":{"MON_1":{"type":"leaf"},"MON_2":{"type":"leaf","app":"a.exe"}},"Play":{"MON_1":{"type":"leaf"}},"junk":3})";

    public:
        TEST_METHOD (AStagePageKeepsItsAppOrderAndSplits)
        {
            Scenes::SceneMap scenes;
            Scenes::Page page;
            page.mode = 1;
            page.layout = L"master";
            page.apps = { L"C:\\a.exe", L"C:\\b.exe" };
            page.hasCuts = true;
            page.cuts.SetNamedValue(L"masterCut", json::value(700.0));
            scenes[L"Work"].monitors[L"M1"].pages.push_back(page);

            const auto read = Scenes::FromJson(Scenes::ToJson(scenes));

            const auto& back = read.at(L"Work").monitors.at(L"M1").pages.at(0);
            Assert::IsTrue(back.apps == page.apps);
            Assert::IsTrue(back.hasCuts);
            Assert::AreEqual(700.0, back.cuts.GetNamedNumber(L"masterCut"));
        }

        TEST_METHOD (LegacyNamedLayoutsBecomeOneDockPagePerMonitor)
        {
            const auto scenes = Scenes::FromLegacyNamed(json::JsonObject::Parse(legacy));
            Assert::AreEqual<size_t>(2, scenes.size());
            const auto& work = scenes.at(L"work"); // Names compare without case
            Assert::AreEqual<size_t>(2, work.monitors.size());
            Assert::AreEqual<size_t>(1, work.monitors.at(L"MON_2").pages.size());
            Assert::AreEqual(0, work.monitors.at(L"MON_2").pages[0].mode);
            Assert::IsTrue(work.monitors.at(L"MON_2").pages[0].hasTree);
        }

        TEST_METHOD (ScenesSurviveAWriteAndARead)
        {
            auto scenes = Scenes::FromLegacyNamed(json::JsonObject::Parse(legacy));
            Scenes::Page stage;
            stage.mode = 1;
            stage.layout = L"pair";
            scenes[L"Work"].monitors[L"MON_1"].pages.push_back(stage);

            const auto text = Scenes::ToJson(scenes).Stringify();
            const auto back = Scenes::FromJson(json::JsonObject::Parse(text));
            Assert::AreEqual<size_t>(2, back.size());
            const auto& pages = back.at(L"Work").monitors.at(L"MON_1").pages;
            Assert::AreEqual<size_t>(2, pages.size());
            Assert::IsTrue(pages[0].hasTree);
            Assert::AreEqual(1, pages[1].mode);
            Assert::AreEqual(std::wstring{ L"pair" }, pages[1].layout);
            Assert::IsFalse(pages[1].hasTree);
        }

        TEST_METHOD (BadEntriesAreSkippedAndANewerFileStillReads)
        {
            const auto back = Scenes::FromJson(json::JsonObject::Parse(
                LR"({"version":9,"future":true,"scenes":{"A":{"M":[{"mode":1,"extra":1},5]},"B":3,"C":{"M":[]}}})"));
            Assert::AreEqual<size_t>(1, back.size());
            Assert::AreEqual<size_t>(1, back.at(L"A").monitors.at(L"M").pages.size());
            Assert::AreEqual(1, back.at(L"A").monitors.at(L"M").pages[0].mode);
        }

        TEST_METHOD (OnlyPagesThatDifferFromTheGlobalModeNeedPerPageModes)
        {
            const PageModes::Mode dock{ 0, L"" };
            Scenes::Scene scene;
            scene.monitors[L"MON_1"].pages = { Scenes::Page{ 0, L"" }, Scenes::Page{ 1, L"pair" } };
            bool perPage = false;
            auto table = SceneStore::ModesOf(scene, dock, perPage);
            Assert::IsTrue(perPage);
            Assert::AreEqual<size_t>(1, table.Size()); // Page 0 is the global mode: no entry
            Assert::IsTrue(PageModes::Mode{ 1, L"pair" } == table.Resolve(L"MON_1", 1, dock));

            scene.monitors[L"MON_1"].pages = { Scenes::Page{ 0, L"" }, Scenes::Page{ 0, L"" } };
            table = SceneStore::ModesOf(scene, dock, perPage);
            Assert::IsFalse(perPage);
            Assert::AreEqual<size_t>(0, table.Size());
        }
    };
}

#include "ui/paper_surface.h"
// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

#include "ui/application.h"
#include "ui/keys.h"
#include "ui/view.h"

#include "session.h"
#include "terminalview.h"

#include "scenario.h"

using namespace nord;

// The program in front is the one the test started, not the shell still
// coming up, which also counts as a program running.
static bool runsSleep(TerminalPage* page)
{
    return page->session().foregroundProcessName() == "sleep";
}

TEST(TabsTest, SingleSessionKeepsNavigationVisible)
{
    Scenario scenario;
    ui::TestDriver& driver = scenario.open(scenario.shell());

    ASSERT_EQ(tabs(driver).size(), 1u);
    EXPECT_TRUE(driver.shows("sessions:item:0"));
    EXPECT_TRUE(driver.shows("tabs:new"));

    ASSERT_TRUE(driver.click("tabs:new"));
    ASSERT_EQ(tabs(driver).size(), 2u);

    EXPECT_TRUE(driver.shows("sessions:item:0"));
    EXPECT_TRUE(driver.shows("tabs:new"));

    run(driver, "exit 0");
    ASSERT_TRUE(waitFor([&] { return tabs(driver).size() == 1; }));

    EXPECT_TRUE(driver.shows("sessions:item:0"));
    EXPECT_TRUE(driver.shows("tabs:new"));
}

TEST(TabsTest, NativeSidebarSelectsSessions)
{
    Scenario scenario;
    ui::TestDriver& driver = scenario.open(scenario.shell());

    ASSERT_TRUE(driver.shows("window:sidebar"));
    // TestDriver::find reports missing views as failures.
    // Inspect the actual layout when asserting absence.
    EXPECT_EQ(
        driver.window().layoutDump().find("\"tabs:bar\""),
        std::string::npos);
    ASSERT_TRUE(driver.shows("window:controls"));
    ASSERT_TRUE(driver.shows("sessions:item:0"));
    ASSERT_TRUE(driver.shows("actions:settings"));

    const auto sidebar = driver.frame("window:sidebar");
    const auto canvas = driver.frame("window:pages");

    EXPECT_DOUBLE_EQ(canvas.y, sidebar.y);
    EXPECT_DOUBLE_EQ(canvas.height, sidebar.height);
    EXPECT_GE(canvas.x, sidebar.x + sidebar.width);
    EXPECT_GT(canvas.width, 0);

    TerminalPage* first = shownTab(driver);
    ASSERT_NE(first, nullptr);

    ASSERT_TRUE(driver.click("tabs:new"));
    ASSERT_EQ(tabs(driver).size(), 2u);
    ASSERT_TRUE(driver.shows("sessions:item:1"));

    TerminalPage* second = shownTab(driver);
    ASSERT_NE(second, nullptr);
    ASSERT_NE(second, first);

    ASSERT_TRUE(driver.click("sessions:item:0"));
    EXPECT_EQ(shownTab(driver), first);

    ASSERT_TRUE(driver.click("sessions:item:1"));
    EXPECT_EQ(shownTab(driver), second);

    run(driver, "exit 0");
    ASSERT_TRUE(waitFor([&] {
        return tabs(driver).size() == 1;
    }));

    EXPECT_FALSE(driver.shows("sessions:item:1"));
    EXPECT_EQ(shownTab(driver), first);
}

TEST(TabsTest, SidebarCloseButtonClosesSession)
{
    Scenario scenario;
    ui::TestDriver& driver = scenario.open(scenario.shell());

    TerminalPage* first = shownTab(driver);
    ASSERT_NE(first, nullptr);

    ASSERT_TRUE(clickSidebarAction(driver, "tabs:new"));
    ASSERT_EQ(tabs(driver).size(), 2u);

    ASSERT_TRUE(waitFor([&] {
        return !shownTab(driver)->session().hasActiveProcess();
    }));

    ASSERT_TRUE(clickSidebarAction(driver, "sessions:close:1"));

    ASSERT_EQ(tabs(driver).size(), 1u);
    EXPECT_EQ(shownTab(driver), first);
}

TEST(TabsTest, TerminalCanvasUsesSharedPaperSurface)
{
    Scenario scenario;
    ui::TestDriver& driver = scenario.open(scenario.shell());

    driver.layout();

    auto* paper = driver.find<ui::PaperSurface>(
        "terminal:paper");

    ASSERT_NE(paper, nullptr);
    ASSERT_TRUE(driver.shows("terminal:paper"));

    const auto canvas = driver.frame("window:pages");
    const auto bounds = driver.frame("terminal:paper");

    EXPECT_DOUBLE_EQ(bounds.x, canvas.x);
    EXPECT_DOUBLE_EQ(bounds.y, canvas.y);
    EXPECT_DOUBLE_EQ(bounds.width, canvas.width);
    EXPECT_DOUBLE_EQ(bounds.height, canvas.height);

    const auto style = paper->paperStyle();

    ASSERT_TRUE(style.color.has_value());
    EXPECT_GT(style.texture, 0.);
    EXPECT_FALSE(style.shadow);
    EXPECT_FALSE(style.edge);
    EXPECT_DOUBLE_EQ(style.thickness, 0.);

    // Compare the actual rendered canvas with and
    // without the shared Toolkit's paper grain.
    const auto textured = driver.window().grab();

    auto flat = style;
    flat.texture = 0.;
    paper->setPaperStyle(flat);

    const auto smooth = driver.window().grab();

    paper->setPaperStyle(style);

    ASSERT_GT(bounds.width, 110.);
    ASSERT_GT(bounds.height, 80.);

    const double scale =
        double(textured.width()) /
        driver.window().size().width;

    // Sample the lower interior of the terminal,
    // away from the shell prompt and scrollbar.
    const int left = int((bounds.x + 10.) * scale);
    const int right = int((bounds.x + 100.) * scale);

    const int top = int((bounds.bottom() - 70.) * scale);
    const int bottom = int((bounds.bottom() - 12.) * scale);

    int differences = 0;

    for (int y = top; y < bottom; ++y) {
        for (int x = left; x < right; ++x) {
            if (textured.pixel(x, y) != smooth.pixel(x, y))
                ++differences;
        }
    }

    EXPECT_GT(differences, 100);

    // Session changes must retain the same paper
    // surface rather than recreating its texture.
    ASSERT_TRUE(clickSidebarAction(driver, "tabs:new"));

    EXPECT_EQ(
        driver.find<ui::PaperSurface>("terminal:paper"),
        paper);

    EXPECT_EQ(tabs(driver).size(), 2u);
}

TEST(TabsTest, ManyTabsOpenAndClose)
{
    Scenario scenario;
    ui::TestDriver& driver = scenario.open(scenario.shell());
    for (int i = 0; i < 50; ++i) {
        EXPECT_TRUE(clickSidebarAction(driver, "tabs:new"));
        // Until its shell has the terminal, closing the tab would ask first.
        ASSERT_TRUE(waitFor([&] { return !shownTab(driver)->session().hasActiveProcess(); })) << i;
        EXPECT_TRUE(clickSidebarAction(driver, "actions:tab"));
        EXPECT_TRUE(driver.choosePopupItem("Close Tab"));
    }
    EXPECT_EQ(tabs(driver).size(), 1u);
}

TEST(TabsTest, ShellExitClosesItsTab)
{
    Scenario scenario;
    ui::TestDriver& driver = scenario.open(scenario.shell());
    EXPECT_TRUE(clickSidebarAction(driver, "tabs:new"));
    ASSERT_EQ(tabs(driver).size(), 2u);
    run(driver, "exit 0");
    EXPECT_TRUE(waitFor([&] { return tabs(driver).size() == 1; }));
}

TEST(TabsTest, CloseOtherTabsKeepsTheChosenTab)
{
    Scenario scenario;
    ui::TestDriver& driver = scenario.open(scenario.shell());
    TerminalPage* busy = shownTab(driver);
    ASSERT_NE(busy, nullptr);
    run(driver, "sleep 30");
    ASSERT_TRUE(waitFor([&] { return runsSleep(busy); }));
    EXPECT_TRUE(clickSidebarAction(driver, "tabs:new"));
    ASSERT_EQ(tabs(driver).size(), 2u);

    EXPECT_TRUE(clickSidebarAction(driver, "actions:tab"));
    EXPECT_TRUE(driver.choosePopupItem("Close Other Tabs"));
    scenario.confirm(driver);
    ASSERT_EQ(tabs(driver).size(), 1u);
    ASSERT_NE(shownTab(driver), nullptr);
    EXPECT_NE(shownTab(driver), busy);
    EXPECT_TRUE(driver.shows("tab:page"));
}

TEST(TabsTest, CloseOtherTabsAfterTheKeptTabEnded)
{
    Scenario scenario;
    ui::TestDriver& driver = scenario.open(scenario.shell());
    TerminalPage* busy = shownTab(driver);
    ASSERT_NE(busy, nullptr);
    run(driver, "sleep 30");
    ASSERT_TRUE(waitFor([&] { return runsSleep(busy); }));
    EXPECT_TRUE(clickSidebarAction(driver, "tabs:new"));
    ASSERT_EQ(tabs(driver).size(), 2u);
    run(driver, "sleep 1; exit");

    EXPECT_TRUE(clickSidebarAction(driver, "actions:tab"));
    EXPECT_TRUE(driver.choosePopupItem("Close Other Tabs"));
    ASSERT_TRUE(waitFor([&] { return tabs(driver).size() == 1; }));
    scenario.confirm(driver);
    ASSERT_EQ(tabs(driver).size(), 1u);
    EXPECT_EQ(shownTab(driver), busy);
    EXPECT_TRUE(busy->isVisible());
}

TEST(TabsTest, LanguageChangeKeepsTheShellsAndTheSearch)
{
    Scenario scenario;
    ui::TestDriver& driver = scenario.open(scenario.shell());
    TerminalPage* busy = shownTab(driver);
    ASSERT_NE(busy, nullptr);
    run(driver, "sleep 30");
    ASSERT_TRUE(waitFor([&] { return runsSleep(busy); }));
    EXPECT_TRUE(clickSidebarAction(driver, "tabs:new"));
    ASSERT_EQ(tabs(driver).size(), 2u);
    TerminalPage* page = shownTab(driver);
    ASSERT_NE(page, busy);
    term::Session* session = &page->session();
    term::TerminalView* terminal = page->terminal();

    EXPECT_TRUE(clickSidebarAction(driver, "actions:tab"));
    EXPECT_TRUE(driver.choosePopupItem("Rename Tab…"));
    driver.typeText("Build");
    driver.typeKey(ui::key::Return);
    EXPECT_EQ(driver.text("header:title"), "Build");
    EXPECT_TRUE(clickSidebarAction(driver, "actions:find"));
    EXPECT_TRUE(driver.hasFocus("find:field"));
    driver.typeText("needle");

    EXPECT_TRUE(clickSidebarAction(driver, "actions:settings"));
    ui::TestDriver& settings = scenario.dialog(driver);
    ASSERT_NE(&settings.window(), &driver.window());
    const ui::View* settingsContent = settings.find("settings:content");
    ASSERT_NE(settingsContent, nullptr);

    EXPECT_TRUE(clickSidebarAction(driver, "actions:tab"));
    EXPECT_TRUE(driver.choosePopupItem("Close Other Tabs"));

    ui::Application::instance()->languageChanged.emit();
    ASSERT_EQ(tabs(driver).size(), 2u);
    EXPECT_EQ(shownTab(driver), page);
    EXPECT_EQ(&page->session(), session);
    EXPECT_EQ(page->terminal(), terminal);
    EXPECT_EQ(page->title(), "Build");
    EXPECT_TRUE(busy->session().hasActiveProcess());
    EXPECT_EQ(driver.text("find:field"), "needle");
    const ui::View* rebuilt = settings.find("settings:content");
    ASSERT_NE(rebuilt, nullptr);
    EXPECT_NE(rebuilt, settingsContent);

    // The close question is asked again and still closes the other tab.
    scenario.confirm(driver);
    ASSERT_EQ(tabs(driver).size(), 1u);
    EXPECT_EQ(shownTab(driver), page);
}

// A new tab starts where the shell last said it is (OSC 7), and else where
// the program in front is.
TEST(TabsTest, NewTabsStartInTheDirectoryTheShellReported)
{
    Scenario scenario;
    const std::string reported = scenario.directory() + "/reported";
    std::filesystem::create_directories(reported);
    // The new tab's shell, once it runs where it was started.
    const auto startsIn = [&](const std::string& output, const std::string& expected) {
        ui::TestDriver& driver = scenario.open(printer(scenario, output + "ready"));
        EXPECT_TRUE(waitFor([&] { return shows(driver, "ready"); }));
        TerminalPage* first = shownTab(driver);
        EXPECT_TRUE(waitFor([&] { return first->session().foregroundProcessName() == "sleep"; }));
        EXPECT_TRUE(clickSidebarAction(driver, "tabs:new"));
        std::string directory;
        const bool started = waitFor([&] {
            TerminalPage* added = shownTab(driver);
            directory = added && added != first ? added->session().currentDir() : std::string();
            return directory == expected;
        });
        EXPECT_TRUE(started) << directory;
    };
    startsIn("\\033]7;file://host" + reported + "\\a", reported);
    startsIn("", scenario.directory());
}

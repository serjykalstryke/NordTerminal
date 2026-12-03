// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include <vector>

#include "ui/application.h"
#include "ui/menu.h"
#include "ui/keys.h"
#include "ui/window.h"
#include "session.h"

#include "scenario.h"

using namespace nord;

TEST(MenuTest, EachWindowUsesLocalSidebarActions)
{
    Scenario scenario;
    ui::TestDriver& first = scenario.open(scenario.shell());
    ui::TestDriver& second = scenario.open(scenario.shell());

    const std::vector<std::string> controls{
        "window:sidebar",
        "window:controls",
        "tabs:new",
        "actions:copy",
        "actions:paste",
        "actions:select-all",
        "actions:find",
        "actions:tab",
        "actions:tools",
        "actions:settings"
    };

    for (ui::TestDriver* driver : {&first, &second}) {
        EXPECT_EQ(driver->window().mainMenu(), nullptr);

        for (const auto& name : controls)
            EXPECT_NE(driver->find(name), nullptr) << name;
    }

    ui::Application::instance()->languageChanged.emit();

    EXPECT_EQ(first.window().mainMenu(), nullptr);
    EXPECT_EQ(second.window().mainMenu(), nullptr);

    for (const auto& name : controls)
        EXPECT_NE(first.find(name), nullptr) << name;

    ASSERT_TRUE(clickSidebarAction(first, "actions:tools"));
    ASSERT_TRUE(first.choosePopupItem("Actual Size"));

    ASSERT_TRUE(clickSidebarAction(first, "tabs:new"));

    EXPECT_EQ(tabs(first).size(), 2u);
    EXPECT_EQ(tabs(second).size(), 1u);
}

TEST(MenuTest, ShortcutsWorkWithoutMainMenu)
{
    Scenario scenario;
    ui::TestDriver& driver = scenario.open(scenario.shell());

    ASSERT_EQ(driver.window().mainMenu(), nullptr);

    const uint32_t ctrl = ui::ControlModifier;
    const uint32_t ctrlShift = ctrl | ui::ShiftModifier;

    ASSERT_EQ(tabs(driver).size(), 1u);

    TerminalPage* first = shownTab(driver);
    ASSERT_NE(first, nullptr);

    // Open Find using the keyboard without any main menu.
    driver.typeKey(ui::key::letter('f'), ctrlShift);
    ASSERT_TRUE(driver.hasFocus("find:field"));

    // New Tab must also work while Find owns keyboard focus.
    driver.typeKey(ui::key::letter('t'), ctrlShift);
    ASSERT_EQ(tabs(driver).size(), 2u);

    TerminalPage* second = shownTab(driver);
    ASSERT_NE(second, nullptr);
    ASSERT_NE(second, first);

    driver.typeKey(ui::key::Tab, ctrl);
    EXPECT_EQ(shownTab(driver), first);

    driver.typeKey(ui::key::Tab, ctrlShift);
    ASSERT_EQ(shownTab(driver), second);

    ASSERT_TRUE(waitFor([&] {
        return !second->session().hasActiveProcess();
    }));

    driver.typeKey(ui::key::letter('w'), ctrlShift);
    ASSERT_EQ(tabs(driver).size(), 1u);
    EXPECT_EQ(shownTab(driver), first);
}

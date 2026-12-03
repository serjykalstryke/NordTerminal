// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: MIT

#pragma once

#include <functional>
#include <string>

#include "base/signal.h"
#include "ui/view.h"

namespace term {
class TerminalView;
}

namespace nord::ui {
class HeaderButton;
}

class FindField;

// Floats over a terminal while searching its output and history. Enter goes to
// the next older match, Shift+Enter to the next newer one. Drawn in the
// terminal's colours; the field itself has no frame, only the bar does.
class FindBar : public nord::ui::View
{
public:
    explicit FindBar(term::TerminalView* terminal);
    ~FindBar() override;

    // The colour scheme's own colours.
    void setColors(nord::ui::Color background, nord::ui::Color text, bool darkMode,
                   nord::ui::Color error, nord::ui::Color accent);

    void open(const std::string& text);
    void close();
    void retranslate();

    std::function<void()> onClosed;

    nord::ui::SizeF sizeHint() const override { return {320, 40}; }
    bool acceptsPointer() const override { return true; }

protected:
    void layout() override;
    void paint(nord::ui::Painter& painter) override;

private:
    void search(bool forwards, bool fromSelection);
    void updateColors();

    term::TerminalView* m_terminal;
    FindField* m_field;
    nord::ui::HeaderButton* m_previous;
    nord::ui::HeaderButton* m_next;
    nord::ui::HeaderButton* m_close;
    nord::base::Subscription m_findResult;
    bool m_notFound = false;
    nord::ui::Color m_background = nord::ui::Color::rgb(0x1A1B26);
    nord::ui::Color m_text = nord::ui::Color::rgb(0xC0CAF5);
    nord::ui::Color m_error = nord::ui::Color::rgb(0xF7768E);
    nord::ui::Color m_accent = nord::ui::Color::rgb(0x7AA2F7);
    bool m_darkMode = true;
};

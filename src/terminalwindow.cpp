// SPDX-FileCopyrightText: 2026 Reion Wong <reionwong@gmail.com>
// SPDX-License-Identifier: MIT

#include "terminalwindow.h"

#include <algorithm>
#include <cmath>

#include "base/event_loop.h"
#include "base/i18n.h"
#include "base/strings.h"
#include "ui/about_dialog.h"
#include "ui/animation.h"
#include "ui/application.h"
#include "ui/dialog_window.h"
#include "ui/drag.h"
#include "ui/header_button.h"
#include "ui/keys.h"
#include "ui/label.h"
#include "ui/menu.h"
#include "ui/painter.h"
#include "ui/cell_layout.h"
#include "ui/theme.h"
#include "ui/view.h"
#include "ui/window.h"
#include "ui/button.h"
#include "ui/sidebar.h"
#include "ui/paper_surface.h"
#include "ui/split_view.h"
#include "ui/scroll_view.h"
#include "ui/window_controls.h"
#include "ui/text_field.h"

#include "colorschemes.h"
#include "session.h"
#include "terminalview.h"

#include "processhelper.h"
#include "settingsdialog.h"
#include "terminalpage.h"
#include "terminalsettings.h"
#include "windows.h"

using namespace nord::ui;
using nord::i18n::format;
using nord::i18n::tr;
using nord::i18n::trn;
namespace strings = nord::base::strings;

// Session transport stays compatible with the existing implementation.
static constexpr const char* kTabMimeType =
    "application/x-cutefish-terminal-tab";

static constexpr double kSidebarWidth = 220;
static constexpr double kControlInset = 50;

// Shared Paper material beneath the full-height terminal workspace.
class TerminalPageStack final : public View
{
public:
    TerminalPageStack()
    {
        setClipsChildren(true);

        PaperStyle style;
        style.stock = PaperStock::Manuscript;
        style.texture = 0.65;
        style.cornerRadius = 0.;
        style.thickness = 0.;
        style.shadow = false;
        style.edge = false;

        m_paper = addChild<PaperSurface>(style);
        m_paper->setName("terminal:paper");

        // Paper is stationary while terminal content scrolls.
        // Reuse the Toolkit's independent compositing layer.
        m_paper->setLayered(true);
    }

    void setPaperAppearance(Color color, double opacity)
    {
        auto style = m_paper->paperStyle();

        if (!style.color || *style.color != color) {
            style.color = color;
            m_paper->setPaperStyle(style);
        }

        // PaperSurface renders an opaque stock color.
        // Apply transparency to the surface itself,
        // never to the terminal pages or their text.
        m_paper->setOpacity(opacity);
    }

protected:
    void layout() override
    {
        for (const auto& page : children())
            page->setGeometry(localRect());
    }

private:
    PaperSurface* m_paper = nullptr;
};

class SessionNavigationItem final : public NavigationItem
{
public:
    explicit SessionNavigationItem(const std::string& text)
        : NavigationItem(text, "utilities-terminal")
    {}

    std::function<void(PointF)> onContext;
    std::function<void()> onClose;
    std::function<void(PointF)> onReorder;
    std::function<bool(PointF)> onDragOutside;

protected:
    void pointerPress(const PointerEvent& event) override
    {
        m_dragged = false;
        m_pressed = event.button == MouseButton::Left;
        m_origin = event.position;

        NavigationItem::pointerPress(event);
    }

    void pointerMove(const PointerEvent& event) override
    {
        if (!m_pressed)
            return;

        if (!m_dragged &&
            std::abs(event.position.x - m_origin.x) < 6 &&
            std::abs(event.position.y - m_origin.y) < 6)
            return;

        m_dragged = true;

        if (onDragOutside &&
            onDragOutside(mapToWindow(event.position))) {
            cancelPress(event);
            m_pressed = false;
        }
    }

    void pointerRelease(const PointerEvent& event) override
    {
        const bool reordered = m_pressed && m_dragged;
        m_pressed = false;

        if (event.button == MouseButton::Right) {
            if (localRect().contains(event.position) && onContext)
                onContext(mapToWindow(event.position));
            return;
        }

        if (event.button == MouseButton::Middle) {
            if (localRect().contains(event.position) && onClose)
                onClose();
            return;
        }

        if (reordered) {
            cancelPress(event);
            if (onReorder)
                onReorder(mapToWindow(event.position));
            return;
        }

        if (m_dragged) {
            cancelPress(event);
            return;
        }

        NavigationItem::pointerRelease(event);
    }

private:
    void cancelPress(const PointerEvent& event)
    {
        PointerEvent release = event;
        release.button = MouseButton::Left;
        release.position = {-1, -1};
        NavigationItem::pointerRelease(release);
    }

    PointF m_origin;
    bool m_pressed = false;
    bool m_dragged = false;
};

class TerminalWindow::Content : public SplitView
{
public:
    explicit Content(TerminalWindow* owner)
        : m_owner(owner)
    {
        setName("window:content");
        setLeadingWidth(kSidebarWidth);

        sidebar = leadingPane()->addChild<Sidebar>();
        sidebar->setName("window:sidebar");
        sidebar->setLayoutHints({
            .fillWidth = true,
            .fillHeight = true
        });

        // Reserve only the sidebar's upper corner for window controls.
        sidebar->setMargins({12, kControlInset, 12, 12});

        auto* controls =
            topLeadingControls()->addChild<WindowControls>();
        controls->setName("window:controls");

        auto* dragRegion =
            topLeadingControls()->addChild<WindowDragRegion>();
        dragRegion->setName("window:drag");
        dragRegion->setToolTip(tr("Move Window"));
        dragRegion->setLayoutHints({
            .preferredWidth = 24,
            .preferredHeight = 26
        });

        title = sidebar->addChild<Label>();
        title->setName("header:title");
        title->setElide(Label::Elide::Right);
        title->setLayoutHints({.fillWidth = true});

        newTab = sidebar->addChild<Button>(tr("New Session"));
        newTab->setName("tabs:new");
        newTab->setLayoutHints({.fillWidth = true});

        auto* scroll = sidebar->addChild<ScrollView>();
        scroll->setName("sidebar:scroll");
        scroll->setLayoutHints({
            .fillWidth = true,
            .fillHeight = true
        });
        scroll->setRevealFocusedChild(true);

        auto* body = scroll->setContent<Column>();
        body->setSpacing(5);

        sessionList = body->addChild<Column>();
        sessionList->setName("sessions:list");
        sessionList->setSpacing(4);
        sessionList->setLayoutHints({.fillWidth = true});

        const auto addAction = [body](
            const std::string& name,
            const std::string& text,
            std::function<void()> action
        ) {
            auto* button = body->addChild<Button>(text);
            button->setName(name);
            button->setLayoutHints({.fillWidth = true});
            button->onClicked = std::move(action);
            return button;
        };

        copy = addAction("actions:copy", tr("Copy"), [this] {
            if (auto* page = m_owner->currentPage()) {
                page->focusTerminal();
                page->terminal()->copyClipboard();
            }
        });

        paste = addAction("actions:paste", tr("Paste"), [this] {
            if (auto* page = m_owner->currentPage()) {
                page->focusTerminal();
                page->terminal()->pasteClipboard();
            }
        });

        selectAll = addAction(
            "actions:select-all", tr("Select All"), [this] {
                if (auto* page = m_owner->currentPage()) {
                    page->focusTerminal();
                    page->terminal()->selectAll();
                }
            });

        find = addAction("actions:find", tr("Find"), [this] {
            if (auto* page = m_owner->currentPage())
                page->openFind();
        });

        sessionActions = addAction(
            "actions:tab", tr("Session Actions"), [this] {
                if (!m_owner->currentPage())
                    return;

                m_owner->openTabMenu(
                    m_owner->m_currentIndex,
                    sessionActions->mapToWindow({
                        0, sessionActions->geometry().height
                    }));
            });

        tools = addAction(
            "actions:tools", tr("Terminal Tools"), [this] {
                m_owner->m_toolsMenu->popupFor(tools);
            });

        settings = sidebar->addChild<Button>(tr("Settings"));
        settings->setName("actions:settings");
        settings->setLayoutHints({.fillWidth = true});
        settings->onClicked = [this] {
            m_owner->showSettings();
        };

        pages = contentPane()->addChild<TerminalPageStack>();
        pages->setName("window:pages");
        pages->setLayoutHints({
            .fillWidth = true,
            .fillHeight = true
        });

        retranslateControls();
    }

    Sidebar* sidebar;
    Label* title;
    Button* newTab;
    Column* sessionList;
    TerminalPageStack* pages;

    Button* copy;
    Button* paste;
    Button* selectAll;
    Button* find;
    Button* sessionActions;
    Button* tools;
    Button* settings;

    void retranslateControls()
    {
        newTab->setText(tr("New Session"));
        newTab->setToolTip(tr("New Session") +
                          std::string(" (Ctrl+Shift+T)"));

        copy->setText(tr("Copy"));
        paste->setText(tr("Paste"));
        selectAll->setText(tr("Select All"));
        find->setText(tr("Find"));
        sessionActions->setText(tr("Session Actions"));
        tools->setText(tr("Terminal Tools"));
        settings->setText(tr("Settings"));
    }

    int insertionIndex(PointF position) const
    {
        for (size_t i = 0; i < m_sessionRows.size(); ++i) {
            auto* row = m_sessionRows[i]->parent();

            const double centre = row->mapToWindow({
                0, row->geometry().height / 2
            }).y;

            if (position.y < centre)
                return int(i);
        }

        return int(m_sessionRows.size());
    }

    bool overSidebar(PointF position) const
    {
        return sidebar->localRect().contains(
            sidebar->mapFromWindow(position));
    }

    void startRename(int index)
    {
        if (index < 0 || index >= int(m_sessionEditors.size()))
            return;

        auto* editor = m_sessionEditors[size_t(index)];
        auto* item = m_sessionRows[size_t(index)];

        editor->setText(
            m_owner->m_pages[size_t(index)]->title());

        item->setVisible(false);
        editor->setVisible(true);
        editor->setFocus(FocusReason::Keyboard);
        editor->selectAll();
    }

    void refreshSessions()
    {
        std::vector<std::string> titles;

        for (auto* page : m_owner->m_pages) {
            auto text = page->title();
            titles.push_back(text.empty()
                ? std::string(tr("Shell"))
                : std::move(text));
        }

        // Track session identity as well as title. Two shells
        // may have identical titles and still exchange places.
        if (titles != m_sessionTitles ||
            m_sessionPages != m_owner->m_pages) {

            m_sessionRows.clear();
            m_sessionEditors.clear();

            while (!sessionList->children().empty()) {
                std::shared_ptr<View> retired(
                    sessionList->takeChild(
                        sessionList->children().back().get()));

                nord::base::EventLoop::current()->post(
                    [retired] {});
            }

            m_sessionTitles = titles;
            m_sessionPages = m_owner->m_pages;

            for (size_t index = 0; index < titles.size(); ++index) {
                auto* page = m_sessionPages[index];

                auto* row = sessionList->addChild<Row>();
                row->setSpacing(4);
                row->setLayoutHints({.fillWidth = true});

                auto* item =
                    row->addChild<SessionNavigationItem>(
                        titles[index]);

                item->setName(
                    "sessions:item:" + std::to_string(index));

                item->setLayoutHints({.fillWidth = true});
                item->setToolTip(titles[index]);

                auto* editor = row->addChild<TextField>();
                editor->setName(
                    "sessions:rename:" + std::to_string(index));

                editor->setLayoutHints({.fillWidth = true});
                editor->setVisible(false);

                auto* close = row->addChild<HeaderButton>(
                    "close", 26);

                close->setName(
                    "sessions:close:" + std::to_string(index));

                close->setMovesWindow(false);
                close->setToolTip(tr("Close Session"));

                item->onActivated = [this, page] {
                    m_owner->selectTab(
                        m_owner->indexOfPage(page));
                };

                auto closeSession = [this, page] {
                    const int i = m_owner->indexOfPage(page);
                    if (i >= 0)
                        m_owner->closeProtection(i);
                };

                close->onClicked = closeSession;
                item->onClose = closeSession;

                item->onContext = [this, page](PointF point) {
                    m_owner->openTabMenu(
                        m_owner->indexOfPage(page), point);
                };

                item->onReorder = [this, page](PointF point) {
                    if (!overSidebar(point))
                        return;

                    const int from = m_owner->indexOfPage(page);
                    if (from < 0)
                        return;

                    int to = insertionIndex(point);

                    if (to > from)
                        --to;

                    m_owner->moveTab(from, to);
                };

                item->onDragOutside =
                    [this, page](PointF point) {
                        const auto local =
                            sidebar->mapFromWindow(point);

                        if (m_owner->tabCount() < 2 ||
                            (local.x >= -12 &&
                             local.x <= sidebar->geometry().width + 12))
                            return false;

                        auto* owner = m_owner;
                        std::weak_ptr<bool> alive = owner->m_alive;

                        nord::base::EventLoop::current()->post(
                            [owner, alive, page, point] {
                                if (alive.lock())
                                    owner->detachTab(
                                        owner->indexOfPage(page), point);
                            });

                        return true;
                    };

                editor->onAccepted =
                    [this, page, item, editor] {
                        const std::string title(
                            strings::trimmed(editor->text()));

                        editor->setVisible(false);
                        item->setVisible(true);

                        if (m_owner->indexOfPage(page) >= 0)
                            page->setCustomTitle(title);

                        if (auto* current = m_owner->currentPage())
                            current->focusTerminal();
                    };

                editor->onEditingFinished = [item, editor] {
                    editor->setVisible(false);
                    item->setVisible(true);
                };

                m_sessionRows.push_back(item);
                m_sessionEditors.push_back(editor);
            }

            sessionList->requestLayout();
        }

        for (size_t index = 0; index < m_sessionRows.size(); ++index) {
            m_sessionRows[index]->setSelected(
                int(index) == m_owner->m_currentIndex);
        }
    }

protected:
    void layout() override
    {
        SplitView::layout();
        m_owner->updateBackground();
    }

    // Accept live sessions from another window of this process.
    bool canDrop(const DropOffer& offer) const override
    {
        return sourceOf(offer) != nullptr;
    }

    void dragEnter(const DragEvent& event) override
    {
        dragUpdate(event);
    }

    uint32_t dragUpdate(const DragEvent& event) override
    {
        const bool over = event.offer &&
            sourceOf(*event.offer) &&
            overSidebar(mapToWindow(event.position));

        m_owner->m_incoming = over;
        return over ? MoveAction : NoAction;
    }

    void dragLeave() override
    {
        m_owner->m_incoming = false;
    }

    uint32_t drop(const DragEvent& event) override
    {
        TerminalWindow* source =
            event.offer ? sourceOf(*event.offer) : nullptr;

        const PointF position = mapToWindow(event.position);

        if (!source || !overSidebar(position) ||
            source->tabCount() != 1) {
            dragLeave();
            return NoAction;
        }

        const int index = insertionIndex(position);
        dragLeave();

        auto page = source->takePage();
        if (!page)
            return NoAction;

        m_owner->insertTab(std::move(page), index);
        m_owner->window().activate();

        return MoveAction;
    }

private:
    TerminalWindow* sourceOf(const DropOffer& offer) const
    {
        const DragSource* source = offer.localSource();
        if (!source || !offer.hasMimeType(kTabMimeType) || source->context == m_owner)
            return nullptr;
        return static_cast<TerminalWindow*>(const_cast<void*>(source->context));
    }

    std::vector<std::string> m_sessionTitles;
    std::vector<SessionNavigationItem*> m_sessionRows;
    std::vector<TextField*> m_sessionEditors;
    std::vector<TerminalPage*> m_sessionPages;
    TerminalWindow* m_owner;
};

// Over the content: the zoom indicator and the visual bell.
class TerminalWindow::Overlay : public View
{
public:
    explicit Overlay(TerminalWindow* owner)
        : m_owner(owner)
        , m_zoomLabel(addChild<Label>())
    {
        setName("window:overlay");
        m_zoomLabel->setFontSize(13);
        m_zoomLabel->setWeight(500);
        m_zoomLabel->setVisible(false);

        m_zoomHide.setSingleShot(true);
        m_zoomHide.setInterval(std::chrono::milliseconds(900));
        m_zoomHide.onTimeout = [this] { startZoomFade(); };
    }

    bool acceptsPointer() const override { return false; }

    // Shows the size briefly while zooming.
    void showZoom(int pointSize)
    {
        m_zoomLabel->setText(format(tr("{size} pt"), {{"size", std::to_string(pointSize)}}));
        if (m_zoomFade)
            m_zoomFade->stop();
        m_zoomOpacity = 1;
        m_zoomLabel->setVisible(true);
        m_zoomLabel->setOpacity(1);
        m_zoomHide.start();
        requestLayout();
        requestPaint();
    }

    // The terminal workspace briefly lightens, or darkens on a light scheme.
    void flash()
    {
        if (!window())
            return;
        if (!m_bellFade) {
            m_bellFade = std::make_unique<Animation>(window());
            m_bellFade->setDuration(std::chrono::milliseconds(180));
            m_bellFade->setEasing(Animation::Easing::Linear);
            m_bellFade->onUpdate = [this](double value) {
                m_bellOpacity = 0.12 * (1 - value);
                requestPaint();
            };
        }
        m_bellFade->stop();
        m_bellOpacity = 0.12;
        m_bellFade->start();
        requestPaint();
    }

protected:
    void layout() override
    {
        const Theme& theme = Theme::current();
        const SizeF labelSize = m_zoomLabel->sizeHint();
        const double width = labelSize.width + theme.largeSpacing * 2;
        const double height = 36;
        const RectF canvas =
            m_owner->m_content->contentPane()->geometry();

        m_zoomRect = {
            canvas.x + rounding::centeredStart(canvas.width, width),
            canvas.y + rounding::centeredStart(canvas.height, height),
            width, height
        };

        m_zoomLabel->setGeometry({m_zoomRect.x + rounding::centeredStart(width, labelSize.width),
                                  m_zoomRect.y + rounding::centeredStart(height, labelSize.height), labelSize.width,
                                  labelSize.height});
    }

    void paint(Painter& painter) override
    {
        const Theme& theme = Theme::current();
        if (m_zoomOpacity > 0) {
            painter.save();
            painter.multiplyOpacity(m_zoomOpacity);
            painter.drawSmoothRectangle(m_zoomRect, m_zoomRect.height / 2, theme.secondBackground, 1,
                                       theme.text.withAlpha(0.1));
            painter.restore();
        }
        if (m_bellOpacity > 0)
            painter.fillRect(
                m_owner->m_content->contentPane()->geometry(),
                m_owner->chromeForeground().withAlpha(m_bellOpacity));
    }

private:
    void startZoomFade()
    {
        if (!window())
            return;
        if (!m_zoomFade) {
            m_zoomFade = std::make_unique<Animation>(window());
            m_zoomFade->setDuration(std::chrono::milliseconds(200));
            m_zoomFade->setEasing(Animation::Easing::Linear);
            m_zoomFade->onUpdate = [this](double value) {
                m_zoomOpacity = 1 - value;
                m_zoomLabel->setOpacity(m_zoomOpacity);
                m_zoomLabel->setVisible(m_zoomOpacity > 0);
                requestPaint();
            };
        }
        m_zoomFade->start();
    }

    TerminalWindow* m_owner;
    Label* m_zoomLabel;
    RectF m_zoomRect;
    double m_zoomOpacity = 0;
    double m_bellOpacity = 0;
    nord::base::Timer m_zoomHide;
    std::unique_ptr<Animation> m_zoomFade;
    std::unique_ptr<Animation> m_bellFade;
};

TerminalWindow::TerminalWindow(Windows& windows, TerminalSettings& settings, Options options)
    : m_windows(windows)
    , m_settings(settings)
    , m_window(std::make_unique<Window>())
    , m_fontZoom(options.fontZoom)
{
    m_window->setMinimumSize({400, 300});
    m_window->resize(options.size.width > 0 ? options.size : SizeF{760, 450});
    if (options.restoresSize)
        m_window->setRestoresSize("main");

    auto content = std::make_unique<Content>(this);
    m_content = content.get();
    m_window->setContentView(std::move(content));
    m_overlay = m_window->overlay()->addChild<Overlay>(this);

    m_content->newTab->onClicked = [this] { openNewTab(); };
    m_window->onCloseRequested = [this] { close(); };
    m_window->onActiveChanged = [this] { updateTitle(); };
    m_window->onStatesChanged = [this] { applySettings(); };

    m_connections.push_back(m_settings.changed.connect([this] { applySettings(); }));
    m_connections.push_back(Application::instance()->languageChanged.connect([this] { retranslate(); }));
    applySettings();
    buildToolsMenu();
    registerShortcuts();

    if (options.detachedPage) {
        insertTab(std::move(options.detachedPage), 0);
        return;
    }

    if (!options.startDirectory.empty()) {
        openTab(options.startDirectory, options.command);
        return;
    }

    openTab("$PWD", options.command);
}

TerminalWindow::~TerminalWindow()
{
    m_connections.clear();
    m_pageConnections.clear();
    *m_alive = false;
    // The shells end with the window.
    while (!m_pages.empty()) {
        TerminalPage* page = m_pages.back();
        m_pages.pop_back();
        m_content->pages->takeChild(page).reset();
    }
}

Color TerminalWindow::schemeColor(int index, Color fallback) const
{
    if (index < 0 || index >= int(m_schemeColors.size()))
        return fallback;
    return m_schemeColors[size_t(index)];
}

int TerminalWindow::fontPointSize() const
{
    return std::clamp(m_settings.fontPointSize() + m_fontZoom, 5, 40);
}

void TerminalWindow::zoom(int step)
{
    const int size = step == 0 ? m_settings.fontPointSize() : fontPointSize() + step;
    m_fontZoom = std::clamp(size, 5, 40) - m_settings.fontPointSize();
    applySettings();
    m_overlay->showZoom(fontPointSize());
}

void TerminalWindow::applySettings()
{
    m_colorScheme = m_settings.colorScheme();
    const term::ColorScheme& scheme = term::colorScheme(m_colorScheme);
    m_terminalBackground = Color::rgb(scheme.background);
    m_chromeForeground = Color::rgb(scheme.foreground);
    m_schemeColors.clear();
    for (const uint32_t color : scheme.colors)
        m_schemeColors.push_back(Color::rgb(color));
    // Dark when 0.2126 r + 0.7152 g + 0.0722 b < 0.5, channels from 0 to 1.
    m_chromeDark = (0.2126 * m_terminalBackground.r + 0.7152 * m_terminalBackground.g
                    + 0.0722 * m_terminalBackground.b) / 255.0 < 0.5;

    m_window->setHeaderDarkMode(std::nullopt);
    updateBackground();

    for (TerminalPage* page : m_pages)
        page->applySettings();
    updateTitle();
}

// The shells, their output and the tabs stay; menus close, and the dialogs are
// made again, an open one shown again with what it was asking about.
void TerminalWindow::retranslate()
{
    if (m_tabMenu)
        m_tabMenu->close();
    m_tabMenu.reset();
    m_content->retranslateControls();
    buildToolsMenu();
    for (TerminalPage* page : m_pages)
        page->retranslate();
    if (m_settingsDialog)
        m_settingsDialog->retranslate();
    if (m_aboutDialog) {
        m_aboutDialog.reset();
        showAbout();
    }

    const bool exitShown = m_exitPrompt && m_exitPrompt->window();
    const bool linkShown = m_linkConfirm && m_linkConfirm->window();
    const bool pasteShown = m_pasteConfirm && m_pasteConfirm->window();
    m_exitPrompt.reset();
    m_linkConfirm.reset();
    m_pasteConfirm.reset();
    if (exitShown)
        showExitPrompt();
    if (linkShown)
        showLinkConfirm();
    if (pasteShown)
        showPasteConfirm();
}

void TerminalWindow::updateBackground()
{
    m_window->setBackgroundColor(
        m_terminalBackground.withAlpha(0.));

    m_content->pages->setPaperAppearance(
        m_terminalBackground,
        m_settings.opacity());
    const SizeF size = m_window->size();
    if (m_settings.blur())
        m_window->setBackgroundBlur({0, 0, size.width, size.height}, Theme::current().windowRadius);
    else
        m_window->setBackgroundBlur({}, 0);

    if (m_overlay)
        m_overlay->requestLayout();
}

void TerminalWindow::updateTitle()
{
    TerminalPage* page = currentPage();
    const std::string title = page ? page->title() : std::string();
    m_window->setTitle(title);
    m_content->title->setText(title);

    // The tab strip remains available regardless of tab count.
    m_content->refreshSessions();

}

TerminalPage* TerminalWindow::currentPage() const
{
    if (m_currentIndex < 0 || m_currentIndex >= tabCount())
        return nullptr;
    return m_pages[size_t(m_currentIndex)];
}

int TerminalWindow::indexOfPage(const TerminalPage* page) const
{
    const auto found = std::find(m_pages.begin(), m_pages.end(), page);
    return found == m_pages.end() ? -1 : int(found - m_pages.begin());
}

void TerminalWindow::attach(TerminalPage* page)
{
    page->setTerminalWindow(this);
    // Looked up when the shell exits: closing other tabs shifts the index,
    // and a tab dragged into another window closes there.
    std::vector<nord::base::Subscription>& connections = m_pageConnections[page];
    connections.push_back(page->terminalClosed.connect([this, page] {
        const int index = indexOfPage(page);
        if (index >= 0)
            nord::base::EventLoop::current()->post([alive = std::weak_ptr<bool>(m_alive), this, page] {
                if (alive.lock() && indexOfPage(page) >= 0)
                    closeTab(indexOfPage(page));
            });
    }));
    connections.push_back(page->titleChanged.connect([this] { updateTitle(); }));
}

void TerminalWindow::showPage(int index)
{
    m_currentIndex = index;
    for (int i = 0; i < tabCount(); ++i)
        m_pages[size_t(i)]->setVisible(i == index);
    if (TerminalPage* page = currentPage())
        page->focusTerminal();
    updateTitle();
}

void TerminalWindow::openNewTab()
{
    if (TerminalPage* page = currentPage())
        openTab(page->session().inheritedDirectory(), {}, m_currentIndex + 1);
    else
        openTab("$HOME");
}

void TerminalWindow::openTab(const std::string& path, const std::vector<std::string>& command, int index)
{
    auto page = std::make_unique<TerminalPage>(this, path, command);
    TerminalPage* created = page.get();
    insertTab(std::move(page), index < 0 ? tabCount() : index);
    created->startShell();
}

void TerminalWindow::insertTab(std::unique_ptr<TerminalPage> page, int index)
{
    TerminalPage* raw = page.get();
    index = std::clamp(index, 0, tabCount());
    m_content->pages->addChild(std::move(page));
    m_content->pages->requestLayout();
    m_pages.insert(m_pages.begin() + index, raw);
    attach(raw);
    m_content->requestLayout();
    showPage(index);
}

std::unique_ptr<TerminalPage> TerminalWindow::takeTab(int index)
{
    if (index < 0 || index >= tabCount())
        return nullptr;
    TerminalPage* page = m_pages[size_t(index)];
    m_pages.erase(m_pages.begin() + index);
    m_pageConnections.erase(page);
    std::unique_ptr<View> view = m_content->pages->takeChild(page);
    if (tabCount() > 0)
        showPage(std::min(index, tabCount() - 1));
    else
        m_currentIndex = -1;
    updateTitle();
    return std::unique_ptr<TerminalPage>(static_cast<TerminalPage*>(view.release()));
}

std::unique_ptr<TerminalPage> TerminalWindow::takePage()
{
    std::unique_ptr<TerminalPage> page = takeTab(0);
    m_window->hide();
    return page;
}

// Pulls a tab out into a window of its own, which follows the pointer until
// it is dropped. Escape puts the tab back. `position` is where the pointer is
// in this window.
void TerminalWindow::detachTab(int index, PointF position)
{
    if (index < 0 || index >= tabCount() || tabCount() < 2) {
        return;
    }

    m_detaching = true;
    Options options;
    options.detachedPage = takeTab(index);
    options.size = m_window->size();
    options.fontZoom = m_fontZoom;
    options.restoresSize = false;
    TerminalWindow* detached = m_windows.create(std::move(options));

    // The pointer stays over the new window's title bar, as far across as it
    // is over this one.
    DragSource source;
    source.mimeTypes = {kTabMimeType};
    source.data = [](const std::string&) { return std::string(); };
    source.actions = MoveAction;
    source.attachedWindow = &detached->window();
    source.attachedOffset = {std::min(position.x, detached->window().size().width - 1), 25.0};
    source.context = detached;

    std::weak_ptr<bool> alive = m_alive;
    std::weak_ptr<bool> detachedAlive = detached->m_alive;
    // Escape puts the tab back; let go anywhere, it stays in its window.
    source.onEnded = [this, alive, detached, detachedAlive, index](DropAction, bool dropped) {
        if (alive.lock()) {
            m_detaching = false;
            updateTitle();
        }
        if (!detachedAlive.lock())
            return;
        if (!dropped && detached->tabCount() == 1 && alive.lock())
            insertTab(detached->takePage(), index);
        if (detached->tabCount() == 0)
            m_windows.release(detached);
        else
            detached->window().activate();
    };

    if (!m_content->startDrag(std::move(source))) {
        m_detaching = false;
        insertTab(detached->takePage(), index);
        m_windows.release(detached);
    }
    updateTitle();
}

// Rename Tab…, Close Tab, Close Other Tabs, at the pointer.
void TerminalWindow::openTabMenu(int index, PointF position)
{
    if (index < 0 || index >= tabCount())
        return;
    m_tabMenuIndex = index;
    if (!m_tabMenu)
        m_tabMenu = std::make_unique<Menu>();
    m_tabMenu->clear();
    m_tabMenu->addItem(tr("Rename Tab…"), [this] {
        m_content->startRename(m_tabMenuIndex);
    });

    m_tabMenu->addSeparator();

    const size_t previous = m_tabMenu->addItem(
        tr("Show Previous Tab"), [this] { cycleTab(-1); });

    const size_t next = m_tabMenu->addItem(
        tr("Show Next Tab"), [this] { cycleTab(1); });

    const size_t moveUp = m_tabMenu->addItem(
        tr("Move Session Up"), [this] {
            moveTab(m_tabMenuIndex, m_tabMenuIndex - 1);
        });

    const size_t moveDown = m_tabMenu->addItem(
        tr("Move Session Down"), [this] {
            moveTab(m_tabMenuIndex, m_tabMenuIndex + 1);
        });

    m_tabMenu->setItemEnabled(previous, tabCount() > 1);
    m_tabMenu->setItemEnabled(next, tabCount() > 1);
    m_tabMenu->setItemEnabled(moveUp, index > 0);
    m_tabMenu->setItemEnabled(moveDown, index < tabCount() - 1);

    m_tabMenu->setItemKeyEquivalent(previous, "Tab",
        ControlModifier | ShiftModifier);

    m_tabMenu->setItemKeyEquivalent(next, "Tab",
        ControlModifier);

    m_tabMenu->addSeparator();
    m_tabMenu->addItem(tr("Close Tab"), [this] { closeProtection(m_tabMenuIndex); });
    if (tabCount() > 1)
        m_tabMenu->addItem(tr("Close Other Tabs"), [this] { closeOtherTabs(m_tabMenuIndex); });
    m_tabMenu->popup(m_window.get(), position);
}

void TerminalWindow::closeTab(int index)
{
    if (index < 0 || index >= tabCount())
        return;

    takeTab(index).reset();

    if (tabCount() == 0) {
        m_quitting = true;
        close();
    }
}

// Asks before running action when a process is still running in one of pages.
void TerminalWindow::confirmClose(const std::vector<TerminalPage*>& pages, std::function<void()> action)
{
    const bool active = std::any_of(pages.begin(), pages.end(),
                                    [](TerminalPage* page) { return page->session().needsConfirmClose(); });
    if (!active) {
        action();
        return;
    }

    m_pendingAction = std::move(action);
    showExitPrompt();
}

void TerminalWindow::showExitPrompt()
{
    if (!m_exitPrompt) {
        m_exitPrompt = std::make_unique<ConfirmDialog>(m_window.get(), tr("Process is running, are you sure you want to quit?"));
        m_exitPrompt->setCancelText(tr("Cancel"));
        m_exitPrompt->setConfirmText(tr("OK"));
        m_exitPrompt->setDestructive(true);
        m_exitPrompt->onAccepted = [this] {
            if (auto pending = std::exchange(m_pendingAction, nullptr))
                pending();
        };
        m_exitPrompt->onRejected = [this] { m_pendingAction = nullptr; };
    }
    m_exitPrompt->show();
}

void TerminalWindow::closeProtection(int index)
{
    if (index < 0 || index >= tabCount())
        return;
    TerminalPage* page = m_pages[size_t(index)];
    confirmClose({page}, [this, page] { closeTab(indexOfPage(page)); });
}

void TerminalWindow::closeCurrentTab()
{
    closeProtection(m_currentIndex);
}

void TerminalWindow::closeOtherTabs(int index)
{
    if (index < 0 || index >= tabCount())
        return;
    TerminalPage* keep = m_pages[size_t(index)];
    std::vector<TerminalPage*> others;
    for (TerminalPage* page : m_pages) {
        if (page != keep)
            others.push_back(page);
    }
    confirmClose(others, [this, keep, others] {
        // The kept tab's shell may have ended while the dialog was open; the
        // other tabs then stay rather than leave the window empty.
        if (indexOfPage(keep) < 0)
            return;
        for (TerminalPage* page : others)
            closeTab(indexOfPage(page));
        showPage(indexOfPage(keep));
    });
}

void TerminalWindow::selectTab(int index)
{
    if (index < 0 || index >= tabCount())
        return;
    showPage(index);
}

// Next (step 1) or previous (step -1) tab, wrapping around.
void TerminalWindow::cycleTab(int step)
{
    const int count = tabCount();
    if (count > 1)
        selectTab((m_currentIndex + step + count) % count);
}

// Moves the current tab by step, keeping it current.
void TerminalWindow::moveCurrentTab(int step)
{
    moveTab(m_currentIndex, m_currentIndex + step);
}

void TerminalWindow::moveTab(int from, int to)
{
    if (from == to || from < 0 || to < 0 || from >= tabCount() || to >= tabCount())
        return;
    TerminalPage* page = m_pages[size_t(from)];
    m_pages.erase(m_pages.begin() + from);
    m_pages.insert(m_pages.begin() + to, page);
    showPage(indexOfPage(page));
}

// In this process, so every window shares one settings object.
void TerminalWindow::newWindow()
{
    TerminalPage* page = currentPage();
    const std::string directory = page ? page->session().inheritedDirectory() : std::string();
    Options options;
    options.startDirectory = directory.empty() ? "$HOME" : directory;
    m_windows.create(std::move(options));
}

void TerminalWindow::close()
{
    if (!m_quitting) {
        if (std::any_of(m_pages.begin(), m_pages.end(),
                        [](TerminalPage* page) { return page->session().needsConfirmClose(); })) {
            confirmClose(m_pages, [this] {
                m_quitting = true;
                close();
            });
            return;
        }
    }
    finishClose();
}

void TerminalWindow::finishClose()
{
    // The shells end with the window, and the application with the last window.
    while (!m_pages.empty())
        takeTab(tabCount() - 1).reset();
    if (m_settingsDialog)
        m_settingsDialog->close();
    if (m_aboutDialog)
        m_aboutDialog->close();
    m_windows.release(this);
}

bool TerminalWindow::isFullScreen() const
{
    return m_window->states().fullScreen;
}

void TerminalWindow::toggleFullScreen()
{
    m_window->setFullScreen(!isFullScreen());
}

void TerminalWindow::flashBell()
{
    m_overlay->flash();
}

void TerminalWindow::quitApplication()
{
    std::vector<TerminalWindow*> windows;
    for (const std::unique_ptr<TerminalWindow>& window : m_windows.windows())
        windows.push_back(window.get());
    for (TerminalWindow* window : windows)
        window->close();
}

void TerminalWindow::registerShortcuts()
{
    const uint32_t ctrl = ControlModifier;
    const uint32_t ctrlShift = ControlModifier | ShiftModifier;

    m_window->addShortcut(ctrlShift, key::letter('n'),
        [this] { newWindow(); });

    m_window->addShortcut(ctrlShift, key::letter('t'),
        [this] { openNewTab(); });

    m_window->addShortcut(ctrlShift, key::letter('w'),
        [this] { closeCurrentTab(); });

    m_window->addShortcut(ctrlShift, key::letter('q'),
        [this] { close(); });

    m_window->addShortcut(ctrlShift, key::letter('c'), [this] {
        if (TerminalPage* page = currentPage())
            page->terminal()->copyClipboard();
    });

    m_window->addShortcut(ctrlShift, key::letter('v'), [this] {
        if (TerminalPage* page = currentPage())
            page->terminal()->pasteClipboard();
    });

    m_window->addShortcut(ctrlShift, key::letter('a'), [this] {
        if (TerminalPage* page = currentPage())
            page->terminal()->selectAll();
    });

    m_window->addShortcut(ctrlShift, key::letter('f'), [this] {
        if (TerminalPage* page = currentPage())
            page->openFind();
    });

    m_window->addShortcut(ctrlShift, key::letter('k'), [this] {
        if (TerminalPage* page = currentPage())
            page->session().clearScreenAndScrollback();
    });

    m_window->addShortcut(ctrl, '=', [this] { zoom(1); });
    m_window->addShortcut(ctrl, '-', [this] { zoom(-1); });
    m_window->addShortcut(ctrl, '0', [this] { zoom(0); });

    m_window->addShortcut(0, key::F1 + 10,
        [this] { toggleFullScreen(); });

    m_window->addShortcut(ctrl, key::Tab,
        [this] { cycleTab(1); });

    m_window->addShortcut(ctrlShift, key::Tab,
        [this] { cycleTab(-1); });
}

void TerminalWindow::buildToolsMenu()
{
    // Never publish a global application menu.
    m_window->setMainMenu(nullptr);

    if (m_toolsMenu)
        m_toolsMenu->close();

    m_toolsMenu = std::make_unique<Menu>();

    Menu* tools = m_toolsMenu.get();

    const uint32_t ctrl = ControlModifier;
    const uint32_t ctrlShift = ctrl | ShiftModifier;

    const size_t newWindow = tools->addItem(
        tr("New Window"), [this] { this->newWindow(); });

    tools->setItemKeyEquivalent(newWindow, "n", ctrlShift);

    tools->addItem(tr("Open File Manager"), [this] {
        if (TerminalPage* page = currentPage())
            ProcessHelper::openFileManager(page->session().currentDir());
    });

    tools->addSeparator();

    const size_t clearAll = tools->addItem(
        tr("Clear Screen and Scrollback"), [this] {
            if (TerminalPage* page = currentPage())
                page->session().clearScreenAndScrollback();
        });

    tools->setItemKeyEquivalent(clearAll, "k", ctrlShift);

    const size_t clearScrollback = tools->addItem(
        tr("Clear Scrollback"), [this] {
            if (TerminalPage* page = currentPage())
                page->session().clearScrollback();
        });

    tools->addItem(tr("Reset Terminal"), [this] {
        if (TerminalPage* page = currentPage())
            page->session().resetTerminal();
    });

    tools->addSeparator();

    const size_t bigger = tools->addItem(
        tr("Bigger"), [this] { zoom(1); });

    const size_t smaller = tools->addItem(
        tr("Smaller"), [this] { zoom(-1); });

    const size_t actualSize = tools->addItem(
        tr("Actual Size"), [this] { zoom(0); });

    tools->setItemKeyEquivalent(bigger, "=", ctrl);
    tools->setItemKeyEquivalent(smaller, "-", ctrl);
    tools->setItemKeyEquivalent(actualSize, "0", ctrl);

    const size_t fullScreen = tools->addItem(
        tr("Enter Full Screen"), [this] { toggleFullScreen(); });

    tools->setItemKeyEquivalent(fullScreen, "F11", 0);

    tools->addSeparator();

    tools->addItem(tr("Minimize"), [this] {
        m_window->minimize();
    });

    tools->addItem(tr("Zoom"), [this] {
        m_window->setMaximized(!m_window->states().maximized);
    });

    tools->addItem(tr("Hide Terminal"), [this] {
        m_window->hideApplication();
    });

    const size_t closeWindow = tools->addItem(
        tr("Close Window"), [this] { close(); });

    tools->setItemKeyEquivalent(closeWindow, "q", ctrlShift);

    tools->addSeparator();

    tools->addItem(tr("About Terminal"), [this] {
        showAbout();
    });

    tools->addItem(tr("Quit Terminal"), [this] {
        quitApplication();
    });

    tools->onAboutToShow = [
        this, tools, clearScrollback, fullScreen
    ] {
        TerminalPage* page = currentPage();

        tools->setItemEnabled(clearScrollback,
            page && page->terminal()->scrollbarMaximum() > 0);

        tools->setItemText(fullScreen,
            isFullScreen()
                ? tr("Exit Full Screen")
                : tr("Enter Full Screen"));
    };
}

// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QActionEvent>
#include <QMenuBar>

// Keep the window's own bar under KXMLGUI/KHamburgerMenu control. Cocoa
// gets the same menus, including changes after toolbar customisation.
class MacSystemMenuBar final : public QMenuBar
{
public:
    explicit MacSystemMenuBar(QMenuBar *windowBar)
        : QMenuBar(windowBar)
    {
        setNativeMenuBar(true);
        addActions(windowBar->actions());
        windowBar->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == parent()) {
            if (event->type() == QEvent::ActionAdded) {
                auto *change = static_cast<QActionEvent *>(event);
                insertAction(change->before(), change->action());
            } else if (event->type() == QEvent::ActionRemoved) {
                removeAction(static_cast<QActionEvent *>(event)->action());
            }
        }
        return QMenuBar::eventFilter(watched, event);
    }
};

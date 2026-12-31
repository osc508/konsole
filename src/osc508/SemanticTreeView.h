/*
    SPDX-FileCopyrightText: 2026 Henry Catalini Smith <henry@catalinismith.se>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef SEMANTICTREEVIEW_H
#define SEMANTICTREEVIEW_H

#include <QAccessible>
#include <QDeadlineTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QTimer>

#include <memory>
#include <optional>
#include <set>

#include "Osc508.h"
#include "Table.h"

namespace Konsole
{
class SemanticTree;
class SemanticNode;
class TerminalDisplay;

/**
 * Presents a program's accessibility tree in one terminal display. Each node
 * is a QAccessibleInterface below that of the display.
 */
class SemanticTreeView : public QObject, public QAccessible::ActivationObserver
{
    Q_OBJECT

public:
    SemanticTreeView(SemanticTree *tree, TerminalDisplay *display);
    ~SemanticTreeView() override;

    /** The interface of the tree's root, or null if there's no tree. */
    QAccessibleInterface *root() const;
    /** The interface that has the focus while the display has it, if any. */
    QAccessibleInterface *focus() const;
    /** Whether the tree stands in for the display's text. */
    bool replacesText() const;
    /** Whether text should wait, in case the program is about to describe it. */
    bool holdsText() const;
    /** Presents a tree that is waiting now, so that it comes before the text. */
    void flush();

    /** Call when the display gets or loses the focus. */
    void focusChanged();

    void accessibilityActiveChanged(bool active) override;

private:
    friend class SemanticNode;

    void queueRefresh();
    void refresh();
    void letGo();
    void announce(const QString &text, bool assertive);

    // What the tree says about a node, as it's shown
    const Osc508::Node *node(quint32 id) const;
    SemanticNode *interfaceFor(quint32 id) const;
    QList<quint32> childrenOf(quint32 id) const;
    QString nameOf(const Osc508::Node &node) const;
    QString textIn(quint32 id, bool skipLive = false) const;
    QString textOfAll(const std::vector<uint32_t> &ids) const;
    bool isSelected(quint32 id) const;
    // The table that a node is, or is a cell of, and that table's id
    std::pair<quint32, Osc508::Table> tableOf(quint32 id) const;
    QRect rectOf(quint32 id) const;

    QPointer<SemanticTree> _source;
    TerminalDisplay *const _display;
    QTimer _refresh;

    // What was presented last
    std::shared_ptr<const Osc508::Tree> _tree;
    std::set<quint32> _shown;
    QHash<quint32, quint32> _parents;
    // How deep the items of a tree are, if some are inside others
    QHash<quint32, int> _levels;
    QHash<quint32, SemanticNode *> _nodes;
    quint32 _focus = 0;
    // The node that had the focus and went, for a moment
    SemanticNode *_left = nullptr;
    QTimer _leftTimer;
    // Until when only alerts are announced
    QDeadlineTimer _quiet;
    QTimer _later;
    // The tree is gone, and until when the last one stays
    bool _ending = false;
    QDeadlineTimer _end;
    // The current item of the node with the focus
    quint32 _active = 0;
    std::optional<std::pair<quint32, QString>> _activeSaid;
    QHash<quint32, QString> _live;
    int _originLine = 0;
};

}

#endif // SEMANTICTREEVIEW_H

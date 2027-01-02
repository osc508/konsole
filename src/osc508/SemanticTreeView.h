/*
    SPDX-FileCopyrightText: 2026 Henry Catalini Smith <henry@catalinismith.se>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef SEMANTICTREEVIEW_H
#define SEMANTICTREEVIEW_H

#include <QAccessible>
#include <QDeadlineTimer>
#include <QElapsedTimer>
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
    /** Call when the program gets a key, or text from an input method, which
     * has no key. */
    void keyPressed(int key, Qt::KeyboardModifiers modifiers);

    void accessibilityActiveChanged(bool active) override;

private:
    friend class SemanticNode;

    void queueRefresh();
    void refresh();
    void followReader();
    void readerMovedTo(QAccessible::Id id);
    void letGo();
    void refreshIn(int milliseconds);
    void findMoved(const Osc508::Node &before, const Osc508::Node &node);
    void presentMove();
    void presentName();
    void announce(const QString &text, bool assertive);

    // What the tree says about a node, as it's shown
    const Osc508::Node *node(quint32 id) const;
    SemanticNode *interfaceFor(quint32 id) const;
    QList<quint32> childrenOf(quint32 id) const;
    QString nameOf(const Osc508::Node &node) const;
    QString ownNameOf(const Osc508::Node &node) const;
    QString descriptionOf(const Osc508::Node &node) const;
    QString textIn(quint32 id, bool skipLive = false) const;
    QString textOfAll(const std::vector<uint32_t> &ids) const;
    bool isSelected(quint32 id) const;
    // The table that a node is, or is a cell of, and that table's id
    std::pair<quint32, Osc508::Table> tableOf(quint32 id) const;
    bool isScrolledOut(quint32 id) const;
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
    // The node that a screen reader says it's at, if it does
    bool _following = false;
    quint32 _readerAt = 0;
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
    struct LiveText {
        QString text;
        qint64 time = 0; // when it was last announced
    };
    QHash<quint32, LiveText> _live;

    // The name and description of the focus, and what's still to be said
    struct Name {
        quint32 id = 0;
        QString text;
        QString heard; // the last one that Orca took notice of
        QString description;
        QString noticed; // the last description that Orca took notice of
        bool nameDue = false;
        bool descriptionDue = false;
        qint64 changed = 0; // 0 if there's nothing left to say
        qint64 said = 0;
    };
    Name _name;

    QElapsedTimer _clock;
    qint64 _keyTime = 0;
    // The last key moves the caret in some programs, and screen readers don't
    // know it
    bool _keyUnknown = false;
    // It adds or takes away lines, where it's not a command
    bool _keyEdits = false;
    // Nothing has come of it yet
    bool _keyPending = false;
    // Where that took the caret, until it's said, and when it last moved
    Osc508::Move _move = Osc508::Move::eNONE;
    qint64 _moved = 0;
    qint64 _moveDue = 0;
    int _originLine = 0;
};

}

#endif // SEMANTICTREEVIEW_H

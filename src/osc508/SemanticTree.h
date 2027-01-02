/*
    SPDX-FileCopyrightText: 2026 Henry Catalini Smith <henry@catalinismith.se>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef SEMANTICTREE_H
#define SEMANTICTREE_H

#include <QObject>
#include <QTimer>

#include <functional>

#include "Osc508.h"
#include "konsoleprivate_export.h"

namespace Konsole
{
/**
 * Connects an emulation to an OSC 508 session: the accessibility tree that the
 * program in the terminal describes its interface with.
 *
 * See https://osc508.github.io/spec/
 */
class KONSOLEPRIVATE_EXPORT SemanticTree : public QObject
{
    Q_OBJECT

public:
    explicit SemanticTree(QObject *parent = nullptr);

    /** What tells the time, in milliseconds. Tests replace it. */
    void setClock(std::function<quint64()> clock);
    /** Where each session's key comes from. Tests need known ones. */
    void setKeySource(std::function<std::optional<Osc508::Key>()> source);
    /** What finds the terminal's foreground process group. */
    void setForeground(std::function<int()> foreground);

    // What happens in the terminal
    void setMode(int mode, bool set, bool alternateScreen);
    void reportMode(int mode);
    /**
     * Whether the display's text should wait. Only a program that can describe
     * itself asks about the mode, and many draw before they read the answer.
     */
    bool holdsText() const;
    /** An OSC 508: what follows "508;", and the length of the whole sequence. */
    void sequence(const QByteArray &data, size_t length);
    void screenChanged(bool alternateScreen);
    void end();

    /** Whether an assistive technology is there to read trees. */
    void setWanted(bool wanted);

    const Osc508::Session &session() const
    {
        return _session;
    }
    std::shared_ptr<const Osc508::Tree> tree() const
    {
        return _session.tree();
    }

    // What the user asks for with an assistive technology. These return
    // whether the program was told.
    bool act(quint32 id, std::string_view action);
    bool actCustom(quint32 id, quint16 customId);
    bool setValue(quint32 id, const QString &value);
    bool setValue(quint32 id, double num);
    bool setSelection(quint32 id, Osc508::Selection sel);

Q_SIGNALS:
    /** Something for the program to read. */
    void reply(const QByteArray &data);
    void treeChanged();
    /** The wait for a first tree is over, and what was drawn is news. */
    void textReleased();
    void announced(const QString &text, bool assertive);

private:
    // Sends what the session wants to say, and tells the views what changed.
    void after();
    void holdText(int milliseconds);
    void releaseText();

    Osc508::Session _session;
    std::shared_ptr<const Osc508::Tree> _lastTree;
    std::function<quint64()> _clock;
    std::function<int()> _foreground;
    QTimer _poll;
    QTimer _hold;
    // Until the announcements that are held back can be made
    QTimer _release;
};

}

#endif // SEMANTICTREE_H

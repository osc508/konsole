/*
    SPDX-FileCopyrightText: 2027 Henry Catalini Smith <henry@catalinismith.se>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef SCREENREADER_H
#define SCREENREADER_H

#include <QAccessible>
#include <QDBusMessage>
#include <QObject>

namespace Konsole
{
/**
 * Where a screen reader is in Konsole. A screen reader such as Orca doesn't
 * ask an application to scroll to what it's reading, but tells everyone on
 * the accessibility bus where it is, for magnifiers. That's how text that's
 * scrolled out of view can come into view as it's read.
 */
class ScreenReader : public QObject
{
    Q_OBJECT

public:
    /** The one that all displays share. It listens from the first call on. */
    static ScreenReader *self();

Q_SIGNALS:
    /** It got to the object with this id, which can be any of Konsole's, or to
     * another application if it's 0. */
    void movedTo(QAccessible::Id id);

private Q_SLOTS:
    void modeChanged(const QDBusMessage &message);
    void regionChanged(const QDBusMessage &message);

private:
    ScreenReader();
    void listen(const QString &address);
    void askProcess(const QString &name);
    void tell();

    // The process of this program as the bus knows it, and the name on the bus
    // that Qt gave to its accessible objects
    uint _process = 0;
    QString _ours;
    // Where the screen reader is
    QString _name;
    QString _path;
    bool _byPointer = false;
};
}

#endif

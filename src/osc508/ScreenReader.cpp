/*
    SPDX-FileCopyrightText: 2027 Henry Catalini Smith <henry@catalinismith.se>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "ScreenReader.h"

#include <QCoreApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>

using namespace Konsole;
using namespace Qt::Literals::StringLiterals;

namespace
{
const QString BusName = u"konsole-screen-reader"_s;
}

ScreenReader *ScreenReader::self()
{
    static auto *const reader = new ScreenReader;
    return reader;
}

ScreenReader::ScreenReader()
    : QObject(qApp)
{
    const auto call = QDBusMessage::createMethodCall(u"org.a11y.Bus"_s, u"/org/a11y/bus"_s, u"org.a11y.Bus"_s, u"GetAddress"_s);
    auto *const watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *watcher) {
        const QDBusPendingReply<QString> reply = *watcher;
        watcher->deleteLater();
        if (reply.isValid()) {
            listen(reply.value());
        }
    });
}

void ScreenReader::listen(const QString &address)
{
    QDBusConnection bus = QDBusConnection::connectToBus(address, BusName);
    if (!bus.isConnected()) {
        return;
    }
    const QString interface = u"org.a11y.atspi.Event.ScreenReader"_s;
    bus.connect(QString(), QString(), interface, u"ModeChanged"_s, this, SLOT(modeChanged(QDBusMessage)));
    bus.connect(QString(), QString(), interface, u"RegionChanged"_s, this, SLOT(regionChanged(QDBusMessage)));
    askProcess(bus.baseService());
}

// Qt has a connection of its own for accessible objects, and doesn't say what
// its name is. It's the one that belongs to the same process.
void ScreenReader::askProcess(const QString &name)
{
    const QDBusConnection bus(BusName);
    auto *const watcher = new QDBusPendingCallWatcher(bus.interface()->asyncCall(u"GetConnectionUnixProcessID"_s, name), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, name](QDBusPendingCallWatcher *watcher) {
        const QDBusPendingReply<uint> reply = *watcher;
        watcher->deleteLater();
        if (!reply.isValid()) {
            return;
        }
        if (name == QDBusConnection(BusName).baseService()) {
            _process = reply.value();
        } else if (reply.value() == _process) {
            _ours = name;
            tell();
        }
    });
}

void ScreenReader::modeChanged(const QDBusMessage &message)
{
    // What the pointer is over is in view already.
    _byPointer = message.arguments().value(0).toString().startsWith("mouse"_L1);
}

void ScreenReader::regionChanged(const QDBusMessage &message)
{
    if (_byPointer || message.signature() != "siiva{sv}"_L1) {
        return;
    }
    const auto where = message.arguments().at(3).value<QDBusVariant>().variant().value<QDBusArgument>();
    if (where.currentSignature() != "(so)"_L1) {
        return;
    }
    QString name;
    QDBusObjectPath path;
    where.beginStructure();
    where >> name >> path;
    where.endStructure();

    _name = name;
    _path = path.path();

    if (_ours.isEmpty() && _process != 0) {
        askProcess(name);
    }
    tell();
}

void ScreenReader::tell()
{
    // These are the paths that Qt gives its objects.
    const QString prefix = u"/org/a11y/atspi/accessible/"_s;
    const bool ours = _name == _ours && _path.startsWith(prefix);
    Q_EMIT movedTo(ours ? _path.mid(prefix.size()).toUInt() : 0);
}

#include "moc_ScreenReader.cpp"

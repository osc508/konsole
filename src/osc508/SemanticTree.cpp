/*
    SPDX-FileCopyrightText: 2026 Henry Catalini Smith <henry@catalinismith.se>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "SemanticTree.h"

#include <chrono>

using namespace Konsole;

SemanticTree::SemanticTree(QObject *parent)
    : QObject(parent)
    , _clock([] {
        using namespace std::chrono;
        return quint64(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
    })
{
    _poll.setInterval(1000);
    connect(&_poll, &QTimer::timeout, this, [this] {
        _session.poll(_foreground ? std::optional<int>(_foreground()) : std::nullopt, _clock());
        after();
    });
    _release.setSingleShot(true);
    connect(&_release, &QTimer::timeout, this, [this] {
        _session.release_announcements(_clock());
        after();
    });
    _hold.setSingleShot(true);
    connect(&_hold, &QTimer::timeout, this, &SemanticTree::textReleased);
}

void SemanticTree::setClock(std::function<quint64()> clock)
{
    _clock = std::move(clock);
}

void SemanticTree::setKeySource(std::function<std::optional<Osc508::Key>()> source)
{
    _session.set_key_source(std::move(source));
}

void SemanticTree::setForeground(std::function<int()> foreground)
{
    _foreground = std::move(foreground);
}

void SemanticTree::setMode(int mode, bool set, bool alternateScreen)
{
    if (mode == Osc508::Session::k_mode_numeric_actions) {
        _session.set_numeric_actions(set);
    } else if (mode == Osc508::Session::k_mode_text_actions) {
        _session.set_text_actions(set);
    } else if (set) {
        if (!_session.enabled()) {
            holdText(1000);
        }
        _session.enable(alternateScreen, _clock());
    } else {
        _session.end();
        releaseText();
    }
    after();
}

void SemanticTree::holdText(int milliseconds)
{
    _hold.start(milliseconds);
}

void SemanticTree::releaseText()
{
    if (_hold.isActive()) {
        _hold.stop();
        Q_EMIT textReleased();
    }
}

bool SemanticTree::holdsText() const
{
    return _hold.isActive();
}

void SemanticTree::reportMode(int mode)
{
    if (mode == Osc508::Session::k_mode_session && !_session.enabled()) {
        holdText(500);
    }
    Q_EMIT reply("\033[?" + QByteArray::number(mode) + ';' + QByteArray::number(_session.mode_value(mode)) + "$y");
}

void SemanticTree::sequence(const QByteArray &data, size_t length)
{
    _session.sequence(std::string_view(data.constData(), size_t(data.size())), length, _clock());
    after();
}

void SemanticTree::screenChanged(bool alternateScreen)
{
    _session.screen_changed(alternateScreen);
    after();
}

void SemanticTree::end()
{
    _session.end();
    releaseText();
    after();
}

void SemanticTree::setWanted(bool wanted)
{
    _session.set_wanted(wanted, _clock());
    after();
}

bool SemanticTree::act(quint32 id, std::string_view action)
{
    const bool sent = _session.act(id, action);
    after();
    return sent;
}

bool SemanticTree::actCustom(quint32 id, quint16 customId)
{
    const bool sent = _session.act_custom(id, customId);
    after();
    return sent;
}

bool SemanticTree::setValue(quint32 id, const QString &value)
{
    const bool sent = _session.set_value(id, value.toStdString());
    after();
    return sent;
}

bool SemanticTree::setValue(quint32 id, double num)
{
    const bool sent = _session.set_value(id, num);
    after();
    return sent;
}

bool SemanticTree::setSelection(quint32 id, Osc508::Selection sel)
{
    const bool sent = _session.set_selection(id, sel);
    after();
    return sent;
}

void SemanticTree::after()
{
    if (_session.enabled() != _poll.isActive()) {
        if (_session.enabled()) {
            _poll.start();
        } else {
            _poll.stop();
        }
    }
    if (const auto replies = _session.take_replies(); !replies.empty()) {
        Q_EMIT reply(QByteArray::fromStdString(replies));
    }
    if (_session.tree() != _lastTree) {
        _lastTree = _session.tree();
        Q_EMIT treeChanged();
        if (_lastTree) {
            releaseText();
        }
    }
    if (const auto due = _session.announcement_due(); due && !_release.isActive()) {
        const auto now = _clock();
        _release.start(*due > now ? int(*due - now) : 0);
    }
    for (const auto &announcement : _session.take_announcements()) {
        Q_EMIT announced(QString::fromStdString(announcement.text), announcement.assertive);
    }
}

#include "moc_SemanticTree.cpp"

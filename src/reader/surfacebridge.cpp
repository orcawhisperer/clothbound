#include "reader/surfacebridge.h"

#include "reader/reader.h"

#include <QMetaType>
#include <QThread>
#include <cmath>

namespace {

bool extractSessionToken(const QVariantMap &payload, qint64 *out) {
    const auto it = payload.constFind(QStringLiteral("session"));
    if (it == payload.constEnd())
        return false;
    const QVariant &v = it.value();
    const int type = v.typeId();
    bool ok = false;
    if (type == QMetaType::Double || type == QMetaType::Float) {
        const double d = v.toDouble(&ok);
        if (!ok || !std::isfinite(d) || std::trunc(d) != d || d < 1.0 || d > double(1LL << 53))
            return false;
        if (out)
            *out = qint64(d);
        return true;
    }
    if (type == QMetaType::LongLong || type == QMetaType::Int || type == QMetaType::ULongLong ||
        type == QMetaType::UInt) {
        const qint64 s = v.toLongLong(&ok);
        if (!ok || s <= 0)
            return false;
        if (out)
            *out = s;
        return true;
    }
    return false;
}

}  // namespace

SurfaceBridge::SurfaceBridge(Reader *reader, QObject *parent)
    : QObject(parent ? parent : reader), m_reader(reader) {}

bool SurfaceBridge::matchesSessionId(qint64 session) const {
    return m_reader && m_reader->isOpen() && session > 0 && session == m_reader->session();
}

bool SurfaceBridge::hasMatchingSession(const QVariantMap &payload) const {
    qint64 token = 0;
    return extractSessionToken(payload, &token) && matchesSessionId(token);
}

void SurfaceBridge::surfaceLoaded() {
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_reader)
        m_reader->surfaceLoaded();
}

void SurfaceBridge::relocated(const QVariantMap &location) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (!hasMatchingSession(location))
        return;
    m_reader->relocated(location);
}

void SurfaceBridge::tapped(const QString &zone) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (!m_reader || !m_reader->isOpen())
        return;
    if (zone != QLatin1String("center") && zone != QLatin1String("turn"))
        return;
    m_reader->tapped(zone);
}

void SurfaceBridge::keyPressed(const QString &key, int modifiers) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (!m_reader || !m_reader->isOpen())
        return;
    if (key.isEmpty() || key.size() > 32)
        return;
    m_reader->keyPressed(key, modifiers & 0x0F);
}

void SurfaceBridge::selectionChanged(const QVariantMap &selection) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (!hasMatchingSession(selection))
        return;
    m_reader->selectionChanged(selection);
}

void SurfaceBridge::markClicked(int id, const QVariantMap &rect) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (!hasMatchingSession(rect))
        return;
    m_reader->markClicked(id, rect);
}

void SurfaceBridge::imageClicked(const QVariantMap &info) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (!hasMatchingSession(info))
        return;
    m_reader->imageClicked(info);
}

void SurfaceBridge::openExternal(const QString &url) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (!m_reader || !m_reader->isOpen())
        return;
    m_reader->openExternal(url);
}

void SurfaceBridge::speakableReadyFor(qint64 session, int chapter, const QString &blocks) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (!matchesSessionId(session))
        return;
    m_reader->speakableReadyFor(session, chapter, blocks);
}

void SurfaceBridge::listenFromSession(qint64 session, int chapter, qint64 offset) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (!matchesSessionId(session))
        return;
    m_reader->listenFromSession(session, chapter, qMax<qint64>(0, offset));
}

void SurfaceBridge::notifyPageTurn(int direction) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (!m_reader || !m_reader->isOpen())
        return;
    m_reader->notifyPageTurn(direction);
}

void SurfaceBridge::log(const QString &message) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_reader)
        m_reader->log(message.left(4096));
}

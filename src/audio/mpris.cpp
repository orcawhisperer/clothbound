#include "audio/mpris.h"

#include "library/library.h"
#include "audio/narration.h"
#include "reader/reader.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QUrl>
#include <algorithm>
#include <cmath>

namespace {
const QString path = QStringLiteral("/org/mpris/MediaPlayer2");
const QString playerInterface = QStringLiteral("org.mpris.MediaPlayer2.Player");
// Suppress minor estimated mpris:length jitter during lookahead clip completions.
constexpr qint64 metadataLengthJitterThresholdUs = 5000000LL;

bool metadataChangedSignificantly(const QVariantMap &prev, const QVariantMap &curr) {
    if (prev.isEmpty() != curr.isEmpty())
        return true;
    const QString lengthKey = QStringLiteral("mpris:length");
    if (prev.size() != curr.size())
        return true;
    for (auto it = curr.cbegin(); it != curr.cend(); ++it) {
        if (it.key() == lengthKey)
            continue;
        const auto pit = prev.constFind(it.key());
        if (pit == prev.cend() || pit.value() != it.value())
            return true;
    }
    const bool prevHasLen = prev.contains(lengthKey);
    const bool currHasLen = curr.contains(lengthKey);
    if (prevHasLen != currHasLen)
        return true;
    if (prevHasLen) {
        const qint64 oldLen = prev.value(lengthKey).toLongLong();
        const qint64 newLen = curr.value(lengthKey).toLongLong();
        if (qAbs(newLen - oldLen) >= metadataLengthJitterThresholdUs)
            return true;
    }
    return false;
}
}

Mpris::Mpris(Narration *narration, Reader *reader, Library *library, QObject *parent)
    : QObject(parent), m_narration(narration), m_reader(reader), m_library(library) {
    new MprisRoot(this);
    auto *player = new MprisPlayer(this);
    if (narration) {
        connect(narration, &Narration::stateChanged, this, &Mpris::update);
        connect(narration, &Narration::positionChanged, this, &Mpris::update);
        connect(narration, &Narration::rateChanged, this, &Mpris::update);
        connect(narration, &Narration::volumeChanged, this, &Mpris::update);
        connect(narration, &Narration::seeked, this, [this, player](qint64 positionUs) {
            if (m_registered)
                emit player->Seeked(qlonglong(positionUs));
        });
    }
    if (reader)
        connect(reader, &Reader::bookChanged, this, &Mpris::update);
}

Mpris::~Mpris() {
    if (m_registered) {
        QDBusConnection bus = QDBusConnection::sessionBus();
        bus.unregisterService(m_service);
        bus.unregisterObject(path);
    }
}

QString Mpris::playbackStatus() const {
    if (!m_narration || !m_narration->active())
        return QStringLiteral("Stopped");
    return m_narration->playing() ? QStringLiteral("Playing") : QStringLiteral("Paused");
}

QVariantMap Mpris::metadata() const {
    if (!m_narration || !m_narration->active())
        return {};
    const int book = m_reader ? qMax(0, m_reader->bookId()) : 0;
    const int chapter = qMax(0, m_narration->chapter());
    QVariantMap map;
    map["mpris:trackid"] = QVariant::fromValue(
        QDBusObjectPath(QStringLiteral("/app/clothbound/book%1/chapter%2").arg(book).arg(chapter)));
    const qint64 length = m_narration->durationUs();
    if (length > 0)
        map["mpris:length"] = QVariant::fromValue(qlonglong(length));
    const QString bookTitle = m_reader ? m_reader->title() : QString();
    const QString title = m_reader ? m_reader->titleOfChapter(chapter) : QString();
    map["xesam:title"] = title.isEmpty() ? bookTitle : title;
    map["xesam:album"] = bookTitle;
    if (m_reader && !m_reader->author().isEmpty())
        map["xesam:artist"] = QStringList{m_reader->author()};
    // The cover, without the cache-busting query the window uses.
    if (m_library && m_reader) {
        const QString cover = m_library->coverUrl(m_reader->bookId()).section('?', 0, 0);
        if (!cover.isEmpty())
            map["mpris:artUrl"] = cover;
    }
    return map;
}

QVariantMap Mpris::collectChanges() {
    QVariantMap changed;
    if (!m_narration)
        return changed;
    const QString status = playbackStatus();
    if (status != m_status) {
        m_status = status;
        changed["PlaybackStatus"] = status;
    }
    const QVariantMap now = metadata();
    if (metadataChangedSignificantly(m_metadata, now)) {
        m_metadata = now;
        changed["Metadata"] = now;
        ++m_metadataAnnounceCount;
    }
    const double currentRate = m_narration->rate();
    if (std::isfinite(currentRate) && !qFuzzyCompare(1.0 + currentRate, 1.0 + m_rate)) {
        m_rate = currentRate;
        changed["Rate"] = m_rate;
    }
    // Suppress 10 Hz D-Bus volume storms during quadratic sleep-timer fade-out/pause.
    const double currentVol = m_narration->volume();
    if (!m_narration->sleepVolumeManaged() && std::isfinite(currentVol) &&
        !qFuzzyCompare(1.0 + currentVol, 1.0 + m_volume)) {
        m_volume = currentVol;
        changed["Volume"] = m_volume;
        ++m_volumeAnnounceCount;
    }
    return changed;
}

// Clothbound is a player while it reads aloud, and gone from the desktop's list
// of players otherwise.
void Mpris::update() {
    if (!m_narration)
        return;
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return;
    if (m_narration->active() && !m_registered) {
        if (!bus.registerObject(path, this, QDBusConnection::ExportAdaptors))
            return;
        const QString flatpakId = qEnvironmentVariable("FLATPAK_ID").trimmed();
        m_service = QStringLiteral("org.mpris.MediaPlayer2.") +
                    (flatpakId.isEmpty() ? QStringLiteral("clothbound") : flatpakId);
        // A second Clothbound takes a name of its own.
        bool registered = bus.registerService(m_service);
        if (!registered) {
            m_service += QStringLiteral(".instance%1").arg(QCoreApplication::applicationPid());
            registered = bus.registerService(m_service);
        }
        if (!registered) {
            bus.unregisterObject(path);
            m_service.clear();
            return;
        }
        m_registered = true;
    } else if (!m_narration->active() && m_registered) {
        bus.unregisterService(m_service);
        bus.unregisterObject(path);
        m_registered = false;
        m_service.clear();
        m_status.clear();
        m_metadata.clear();
        m_rate = 1.0;
        m_volume = 1.0;
        return;
    }
    if (!m_registered)
        return;
    const QVariantMap changed = collectChanges();
    if (!changed.isEmpty())
        announce(changed);
}

void Mpris::announce(const QVariantMap &changed) {
    QDBusMessage signal =
        QDBusMessage::createSignal(path, QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("PropertiesChanged"));
    signal << playerInterface << changed << QStringList();
    QDBusConnection::sessionBus().send(signal);
}

MprisRoot::MprisRoot(Mpris *mpris) : QDBusAbstractAdaptor(mpris), m_mpris(mpris) {}

QString MprisRoot::desktopEntry() const {
    const QString flatpakId = qEnvironmentVariable("FLATPAK_ID").trimmed();
    return flatpakId.isEmpty() ? QStringLiteral("clothbound") : flatpakId;
}

void MprisRoot::Raise() { emit m_mpris->raiseRequested(); }

MprisPlayer::MprisPlayer(Mpris *mpris) : QDBusAbstractAdaptor(mpris), m_mpris(mpris) {}

double MprisPlayer::rate() const { return m_mpris && m_mpris->narration() ? m_mpris->narration()->rate() : 1.0; }
void MprisPlayer::setRate(double rate) {
    Narration *n = m_mpris ? m_mpris->narration() : nullptr;
    if (!n || !std::isfinite(rate) || rate < 0.0)
        return;
    // Per MPRIS 2.2 spec, Rate == 0.0 pauses playback; negative Rate is a no-op.
    if (rate == 0.0)
        n->pause();
    else
        n->setRate(rate);
}
double MprisPlayer::volume() const { return m_mpris && m_mpris->narration() ? m_mpris->narration()->volume() : 1.0; }
void MprisPlayer::setVolume(double volume) {
    Narration *n = m_mpris ? m_mpris->narration() : nullptr;
    if (!n || !std::isfinite(volume))
        return;
    n->setVolume(volume);
}
qlonglong MprisPlayer::position() const {
    return m_mpris && m_mpris->narration() ? qlonglong(m_mpris->narration()->positionUs()) : 0;
}
void MprisPlayer::Next() {
    if (Narration *n = m_mpris ? m_mpris->narration() : nullptr)
        n->nextParagraph();
}
void MprisPlayer::Previous() {
    if (Narration *n = m_mpris ? m_mpris->narration() : nullptr)
        n->previousParagraph();
}
void MprisPlayer::Pause() {
    if (Narration *n = m_mpris ? m_mpris->narration() : nullptr)
        n->pause();
}
void MprisPlayer::PlayPause() {
    if (Narration *n = m_mpris ? m_mpris->narration() : nullptr)
        n->toggle();
}
void MprisPlayer::Stop() {
    if (Narration *n = m_mpris ? m_mpris->narration() : nullptr)
        n->stop();
}
void MprisPlayer::Play() {
    if (Narration *n = m_mpris ? m_mpris->narration() : nullptr)
        n->resume();
}
void MprisPlayer::Seek(qlonglong offsetUs) {
    Narration *n = m_mpris ? m_mpris->narration() : nullptr;
    if (!n)
        return;
    // Clamp extreme D-Bus Seek deltas so downstream microsecond->sample scaling cannot overflow int64.
    constexpr qint64 maxSeekUs = 100LL * 365 * 24 * 3600 * 1000000LL;
    n->seekByUs(std::clamp<qint64>(qint64(offsetUs), -maxSeekUs, maxSeekUs));
}
void MprisPlayer::SetPosition(const QDBusObjectPath &trackId, qlonglong positionUs) {
    Narration *n = m_mpris ? m_mpris->narration() : nullptr;
    if (!n)
        return;
    const QDBusObjectPath current = m_mpris->metadata().value(QStringLiteral("mpris:trackid")).value<QDBusObjectPath>();
    const qint64 durationUs = n->durationUs();
    if (current.path().isEmpty() || trackId.path() != current.path() || positionUs < 0 ||
        qint64(positionUs) > durationUs)
        return;
    constexpr qint64 maxPosUs = 100LL * 365 * 24 * 3600 * 1000000LL;
    n->seekToUs(std::min<qint64>(qint64(positionUs), maxPosUs));
}

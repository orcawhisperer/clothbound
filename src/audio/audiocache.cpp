#include "audio/audiocache.h"

#include "audio/speech.h"
#include "formats/audiopcm.h"
#include "formats/tsanhandoff.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QMetaObject>
#include <QProcess>
#include <QSaveFile>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QThread>
#include <QUrl>
#include <QtConcurrent>
#include <cmath>
#include <cstdio>
#include <memory>

namespace {
constexpr int maxConcurrentEncodes = 3;
constexpr int maxConcurrentDecodes = 4;
constexpr int touchFlushMs = 5000;

bool decodeWavPcm(const QByteArray &bytes, int targetSampleRate, QByteArray &outPcm) {
    if (bytes.isEmpty() || targetSampleRate <= 0)
        return false;
    int wavRate = 0;
    QByteArray pcm = AudioPcm::pcmFromWav(bytes, &wavRate, true);
    if (pcm.isEmpty() || wavRate <= 0)
        return false;
    if (wavRate != targetSampleRate)
        pcm = AudioPcm::resamplePcm16(pcm, wavRate, targetSampleRate);
    if (pcm.isEmpty())
        return false;
    outPcm = std::move(pcm);
    return true;
}
}

AudioCache::AudioCache(const QString &directory, const QString &databaseConnection, QObject *parent, qint64 capBytes)
    : QObject(parent), m_directory(directory), m_connection(databaseConnection), m_cap(capBytes),
      m_ffmpeg(QStandardPaths::findExecutable(QStringLiteral("ffmpeg"))) {
    m_wavDecodePool.setMaxThreadCount(2);
    m_touchTimer.setSingleShot(true);
    m_touchTimer.setInterval(touchFlushMs);
    connect(&m_touchTimer, &QTimer::timeout, this, &AudioCache::flushTouches);
    QDir().mkpath(m_directory);
    cleanupPartials();
    cleanupOrphanedTrash();
    migrate();
    syncStats();
}

AudioCache::~AudioCache() {
    ++m_clearGen;
    m_touchTimer.stop();
    flushTouches();
    m_encodeQueue.clear();
    m_decodeQueue.clear();
    const auto encodeProcs = m_encodePartials.keys();
    for (QProcess *proc : encodeProcs) {
        const QString partial = m_encodePartials.take(proc);
        m_encodeKeys.remove(proc);
        proc->disconnect(this);
        if (proc->state() != QProcess::NotRunning) {
            proc->kill();
            proc->waitForFinished(1000);
        }
        QFile::remove(partial);
    }
    for (const QPointer<QProcess> &proc : std::as_const(m_decodeProcesses)) {
        if (!proc)
            continue;
        proc->disconnect(this);
        if (proc->state() != QProcess::NotRunning) {
            proc->kill();
            proc->waitForFinished(1000);
        }
    }
    m_decodeProcesses.clear();
    for (const QPointer<QProcess> &proc : std::as_const(m_dyingProcesses)) {
        if (!proc)
            continue;
        proc->disconnect(this);
        if (proc->state() != QProcess::NotRunning) {
            proc->kill();
            proc->waitForFinished(1000);
        }
    }
    m_dyingProcesses.clear();
    m_wavDecodePool.waitForDone();
    if (m_clearFuture.isRunning())
        m_clearFuture.waitForFinished();
    if (m_orphanFuture.isRunning())
        m_orphanFuture.waitForFinished();
    for (const QString &trashDir : std::as_const(m_pendingTrash))
        QDir(trashDir).removeRecursively();
    m_pendingTrash.clear();
}

void AudioCache::killProcessAsync(QProcess *proc, const QString &partial) {
    if (!proc)
        return;
    proc->disconnect(this);
    if (proc->state() == QProcess::NotRunning) {
        if (!partial.isEmpty())
            QFile::remove(partial);
        proc->deleteLater();
        return;
    }
    m_dyingProcesses.append(proc);
    connect(proc, &QProcess::finished, this, [this, proc, partial] {
        m_dyingProcesses.removeAll(proc);
        if (!partial.isEmpty())
            QFile::remove(partial);
        proc->deleteLater();
    });
    proc->kill();
}

void AudioCache::cleanupOrphanedTrash() {
    QStringList orphans;
    const QString cleanDir = QDir::cleanPath(m_directory);
    const QFileInfo dirInfo(cleanDir);
    const QDir parent = dirInfo.dir();
    if (parent.exists() && !dirInfo.fileName().isEmpty()) {
        const QString pattern = QStringLiteral(".%1.trash-*").arg(dirInfo.fileName());
        for (const QString &name : parent.entryList({pattern}, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot))
            orphans.append(parent.filePath(name));
    }
    const QDir dir(m_directory);
    for (const QString &name :
         dir.entryList({QStringLiteral(".trash-*")}, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot))
        orphans.append(dir.filePath(name));
    if (!orphans.isEmpty()) {
        m_orphanFuture = QtConcurrent::run([orphans] {
            for (const QString &path : orphans)
                QDir(path).removeRecursively();
        });
    }
}

void AudioCache::flushTouches() {
    m_touchTimer.stop();
    if (m_pendingTouches.isEmpty())
        return;
    const auto touches = std::exchange(m_pendingTouches, {});
    if (!QSqlDatabase::contains(m_connection))
        return;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return;
    const bool inTx = db.transaction();
    QSqlQuery touch(db);
    touch.prepare(QStringLiteral("UPDATE audio_clips SET used_at = ? WHERE key = ?"));
    for (auto it = touches.cbegin(); it != touches.cend(); ++it) {
        touch.addBindValue(it.value());
        touch.addBindValue(it.key());
        touch.exec();
    }
    if (inTx)
        db.commit();
}

void AudioCache::cleanupPartials() {
    QSet<QString> active;
    for (const QString &path : std::as_const(m_encodePartials))
        active.insert(path);
    QDir dir(m_directory);
    const QStringList partials = dir.entryList({QStringLiteral("*.part"), QStringLiteral("*.part.*")}, QDir::Files);
    for (const QString &name : partials) {
        const QString path = dir.filePath(name);
        if (!active.contains(path))
            QFile::remove(path);
    }
}

bool AudioCache::migrate() {
    Q_ASSERT(QThread::currentThread() == thread());
    QSqlQuery query(QSqlDatabase::database(m_connection));
    return query.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS audio_clips (key TEXT PRIMARY KEY, file TEXT NOT NULL,"
                                     " bytes INTEGER NOT NULL, seconds REAL NOT NULL, used_at INTEGER NOT NULL)")) &&
           query.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS narration_directions (key TEXT PRIMARY KEY,"
                                     " json TEXT NOT NULL, made_at INTEGER NOT NULL)")) &&
           // Added later: where each sentence of a clip ends, when known, and its sample rate.
           (hasColumn(QStringLiteral("boundaries")) ||
            query.exec(QStringLiteral("ALTER TABLE audio_clips ADD COLUMN boundaries TEXT NOT NULL DEFAULT ''"))) &&
           (hasColumn(QStringLiteral("sample_rate")) ||
            query.exec(QStringLiteral("ALTER TABLE audio_clips ADD COLUMN sample_rate INTEGER NOT NULL DEFAULT 24000"))) &&
           query.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS audio_clips_used_at ON audio_clips (used_at)")) &&
           query.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS narration_directions_made_at ON narration_directions (made_at)"));
}

bool AudioCache::hasColumn(const QString &column) const {
    QSqlQuery query(QSqlDatabase::database(m_connection));
    query.exec(QStringLiteral("PRAGMA table_info(audio_clips)"));
    while (query.next())
        if (query.value(1).toString() == column)
            return true;
    return false;
}

QList<qint64> AudioCache::boundaries(const QString &key, int targetSampleRate) {
    Q_ASSERT(QThread::currentThread() == thread());
    QSqlQuery query(QSqlDatabase::database(m_connection));
    query.prepare(QStringLiteral("SELECT boundaries, sample_rate FROM audio_clips WHERE key = ?"));
    query.addBindValue(key);
    QList<qint64> result;
    if (query.exec() && query.next()) {
        const int storedRate = query.value(1).toInt();
        const bool rescale = targetSampleRate > 0 && storedRate > 0 && storedRate != targetSampleRate;
        for (const QString &part : query.value(0).toString().split(',', Qt::SkipEmptyParts)) {
            qint64 b = part.toLongLong();
            if (rescale)
                b = qint64(std::llround(double(b) * double(targetSampleRate) / double(storedRate)));
            result.append(b);
        }
    }
    return result;
}

int AudioCache::clipSampleRate(const QString &key) const {
    Q_ASSERT(QThread::currentThread() == thread());
    QSqlQuery query(QSqlDatabase::database(m_connection));
    query.prepare(QStringLiteral("SELECT sample_rate FROM audio_clips WHERE key = ?"));
    query.addBindValue(key);
    return query.exec() && query.next() ? query.value(0).toInt() : 0;
}

QString AudioCache::directions(const QString &key) {
    Q_ASSERT(QThread::currentThread() == thread());
    QSqlQuery query(QSqlDatabase::database(m_connection));
    query.prepare(QStringLiteral("SELECT json FROM narration_directions WHERE key = ?"));
    query.addBindValue(key);
    return query.exec() && query.next() ? query.value(0).toString() : QString();
}

void AudioCache::storeDirections(const QString &key, const QString &json) {
    Q_ASSERT(QThread::currentThread() == thread());
    QSqlQuery query(QSqlDatabase::database(m_connection));
    query.prepare(QStringLiteral("INSERT OR REPLACE INTO narration_directions (key, json, made_at) VALUES (?, ?, ?)"));
    query.addBindValue(key);
    query.addBindValue(json);
    query.addBindValue(QDateTime::currentSecsSinceEpoch());
    query.exec();
    evictDirections(key);
}

void AudioCache::evictDirections(const QString &keepKey) {
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    if (!db.isOpen())
        return;
    const qint64 cutoff = QDateTime::currentSecsSinceEpoch() - m_directionsTtlSecs;
    {
        QSqlQuery expired(db);
        expired.prepare(QStringLiteral("DELETE FROM narration_directions WHERE made_at < ? AND key != ?"));
        expired.addBindValue(cutoff);
        expired.addBindValue(keepKey);
        expired.exec();
    }
    if (m_maxDirections <= 0)
        return;
    QSqlQuery cnt(db);
    if (!cnt.exec(QStringLiteral("SELECT COUNT(*) FROM narration_directions")) || !cnt.next())
        return;
    const int total = cnt.value(0).toInt();
    if (total <= m_maxDirections)
        return;
    const int toDrop = total - m_maxDirections;
    QSqlQuery drop(db);
    drop.prepare(QStringLiteral(
        "DELETE FROM narration_directions WHERE key IN ("
        "SELECT key FROM narration_directions WHERE key != ? ORDER BY made_at ASC LIMIT ?)"));
    drop.addBindValue(keepKey);
    drop.addBindValue(toDrop);
    drop.exec();
}

QString AudioCache::keyFor(const QString &provider, const QString &model, const QString &voice, const QString &style,
                           const QString &text) {
    const QString material = provider + '\n' + model + '\n' + voice + '\n' + style + '\n' + text;
    return QString::fromLatin1(QCryptographicHash::hash(material.toUtf8(), QCryptographicHash::Sha1).toHex());
}

QString AudioCache::lookup(const QString &key) {
    Q_ASSERT(QThread::currentThread() == thread());
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    QSqlQuery query(db);
    query.prepare(QStringLiteral("SELECT file FROM audio_clips WHERE key = ?"));
    query.addBindValue(key);
    if (!query.exec() || !query.next())
        return {};
    const QString file = QDir(m_directory).filePath(query.value(0).toString());
    if (!QFileInfo::exists(file)) {
        QSqlQuery del(db);
        del.prepare(QStringLiteral("DELETE FROM audio_clips WHERE key = ?"));
        del.addBindValue(key);
        del.exec();
        syncStats();
        emit changed();
        return {};
    }
    m_pendingTouches.insert(key, QDateTime::currentSecsSinceEpoch());
    if (!m_touchTimer.isActive())
        m_touchTimer.start();
    return file;
}

QString AudioCache::lookupPath(const QString &key) const {
    Q_ASSERT(QThread::currentThread() == thread());
    QSqlQuery query(QSqlDatabase::database(m_connection));
    query.prepare(QStringLiteral("SELECT file FROM audio_clips WHERE key = ?"));
    query.addBindValue(key);
    if (!query.exec() || !query.next())
        return {};
    const QString file = QDir(m_directory).filePath(query.value(0).toString());
    return QFileInfo::exists(file) ? file : QString();
}

QHash<QString, QPair<QString, double>> AudioCache::clipInfoBatch(const QStringList &keys) const {
    Q_ASSERT(QThread::currentThread() == thread());
    QHash<QString, QPair<QString, double>> result;
    if (keys.isEmpty())
        return result;
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    const QDir dir(m_directory);
    constexpr int chunkSize = 400;
    for (int offset = 0; offset < keys.size(); offset += chunkSize) {
        const int count = qMin(chunkSize, int(keys.size()) - offset);
        QStringList placeholders;
        placeholders.reserve(count);
        for (int i = 0; i < count; ++i)
            placeholders.append(QStringLiteral("?"));
        QSqlQuery query(db);
        query.prepare(QStringLiteral("SELECT key, file, seconds FROM audio_clips WHERE key IN (") +
                      placeholders.join(',') + QLatin1Char(')'));
        for (int i = 0; i < count; ++i)
            query.addBindValue(keys.at(offset + i));
        if (!query.exec())
            continue;
        while (query.next()) {
            const QString file = dir.filePath(query.value(1).toString());
            if (QFileInfo::exists(file))
                result.insert(query.value(0).toString(), {file, query.value(2).toDouble()});
        }
    }
    return result;
}

void AudioCache::remove(const QString &key) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (key.isEmpty())
        return;
    m_pendingTouches.remove(key);

    // Cancel any queued or in-flight encode for this key so it cannot resurrect after removal.
    bool cancelledEncode = false;
    for (int i = int(m_encodeQueue.size()) - 1; i >= 0; --i) {
        if (m_encodeQueue[i].key == key) {
            m_encodeQueue.removeAt(i);
            cancelledEncode = true;
        }
    }
    QList<QProcess *> matchingProcs;
    for (auto it = m_encodeKeys.cbegin(); it != m_encodeKeys.cend(); ++it)
        if (it.value() == key)
            matchingProcs.append(it.key());
    for (QProcess *proc : matchingProcs) {
        const QString partial = m_encodePartials.take(proc);
        m_encodeKeys.remove(proc);
        m_activeEncodeKeys.remove(key);
        m_activeEncodes = qMax(0, m_activeEncodes - 1);
        cancelledEncode = true;
        killProcessAsync(proc, partial);
    }

    QSqlDatabase db = QSqlDatabase::database(m_connection);
    QString filePath;
    QSqlQuery query(db);
    query.prepare(QStringLiteral("SELECT file FROM audio_clips WHERE key = ?"));
    query.addBindValue(key);
    if (query.exec() && query.next())
        filePath = QDir(m_directory).filePath(query.value(0).toString());
    // Delete the DB row before unlinking the file so a failed delete never orphans a DB pointer.
    QSqlQuery del(db);
    del.prepare(QStringLiteral("DELETE FROM audio_clips WHERE key = ?"));
    del.addBindValue(key);
    if (del.exec() && !filePath.isEmpty())
        QFile::remove(filePath);
    syncStats();
    emit changed();
    if (cancelledEncode) {
        pumpEncodes();
        if (!hasPendingStores())
            emit storesIdle();
    }
}

bool AudioCache::isStoring(const QString &key) const {
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_activeEncodeKeys.contains(key))
        return true;
    for (const EncodeJob &job : m_encodeQueue)
        if (job.key == key)
            return true;
    return false;
}

bool AudioCache::hasPendingStores() const {
    Q_ASSERT(QThread::currentThread() == thread());
    return m_activeEncodes > 0 || !m_encodeQueue.isEmpty();
}

void AudioCache::indexClip(const QString &key, const QString &name, double seconds, const QString &joined,
                           int sampleRate) {
    const QString path = QDir(m_directory).filePath(name);
    QSqlQuery query(QSqlDatabase::database(m_connection));
    query.prepare(QStringLiteral("INSERT OR REPLACE INTO audio_clips"
                                 " (key, file, bytes, seconds, used_at, boundaries, sample_rate)"
                                 " VALUES (?, ?, ?, ?, ?, ?, ?)"));
    query.addBindValue(key);
    query.addBindValue(name);
    query.addBindValue(QFileInfo(path).size());
    query.addBindValue(seconds);
    query.addBindValue(QDateTime::currentSecsSinceEpoch());
    query.addBindValue(joined);
    query.addBindValue(sampleRate > 0 ? sampleRate : 24000);
    query.exec();
    evict(key);
    syncStats();
    emit stored(key);
    emit changed();
}

void AudioCache::store(const QString &key, const QByteArray &pcm, int sampleRate, const QList<qint64> &boundaries) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (pcm.isEmpty() || sampleRate <= 0)
        return;
    const double seconds = double(pcm.size()) / 2.0 / sampleRate;
    QStringList marks;
    for (qint64 boundary : boundaries)
        marks.append(QString::number(boundary));
    const QString joined = marks.isEmpty() ? QStringLiteral("") : marks.join(',');

    // Without ffmpeg the narration is kept as WAV, larger but just as good.
    if (m_ffmpeg.isEmpty()) {
        QDir().mkpath(m_directory);
        const QString name = key + QStringLiteral(".wav");
        QSaveFile file(QDir(m_directory).filePath(name));
        const QByteArray wav = AudioPcm::wavFromPcm16(pcm, sampleRate, 1);
        if (!wav.isEmpty() && file.open(QIODevice::WriteOnly) && file.write(wav) == wav.size() && file.commit())
            indexClip(key, name, seconds, joined, sampleRate);
        else
            emit storeFailed(key);
        if (!hasPendingStores())
            emit storesIdle();
        return;
    }

    for (int i = int(m_encodeQueue.size()) - 1; i >= 0; --i)
        if (m_encodeQueue[i].key == key)
            m_encodeQueue.removeAt(i);
    m_encodeQueue.append({key, pcm, sampleRate, seconds, joined});
    pumpEncodes();
}

void AudioCache::pumpEncodes() {
    while (m_activeEncodes < maxConcurrentEncodes && !m_encodeQueue.isEmpty()) {
        int pick = -1;
        for (int i = 0; i < m_encodeQueue.size(); ++i) {
            if (!m_activeEncodeKeys.contains(m_encodeQueue[i].key)) {
                pick = i;
                break;
            }
        }
        if (pick < 0)
            break;
        EncodeJob job = m_encodeQueue.takeAt(pick);
        ++m_activeEncodes;
        m_activeEncodeKeys.insert(job.key);

        QDir().mkpath(m_directory);
        const QString name = job.key + QStringLiteral(".opus");
        const QString target = QDir(m_directory).filePath(name);
        const QString partial = QStringLiteral("%1.part.%2.%3")
                                    .arg(target)
                                    .arg(QCoreApplication::applicationPid())
                                    .arg(++m_tempSeq);

        auto *ffmpeg = new QProcess(this);
        m_encodePartials.insert(ffmpeg, partial);
        m_encodeKeys.insert(ffmpeg, job.key);
        ffmpeg->setProgram(m_ffmpeg);
        ffmpeg->setArguments({"-hide_banner", "-loglevel", "error", "-f", "s16le", "-ar", QString::number(job.sampleRate),
                              "-ac", "1", "-i", "pipe:0", "-c:a", "libopus", "-b:a", "48k", "-application", "audio",
                              "-f", "ogg", "-y", partial});

        auto handled = std::make_shared<bool>(false);
        const QString key = job.key;
        const double secs = job.seconds;
        const QString joined = job.joined;
        const int rate = job.sampleRate;
        const quint64 clearGen = m_clearGen;
        auto finish = [this, ffmpeg, partial, target, name, key, secs, joined, rate, clearGen, handled](bool ok) {
            if (*handled)
                return;
            *handled = true;
            m_encodePartials.remove(ffmpeg);
            m_encodeKeys.remove(ffmpeg);
            m_activeEncodeKeys.remove(key);
            --m_activeEncodes;
            ffmpeg->deleteLater();
            if (clearGen != m_clearGen) {
                QFile::remove(partial);
            } else if (ok && QFile::exists(partial)) {
                if (Speech::atomicReplace(partial, target)) {
                    indexClip(key, name, secs, joined, rate);
                } else {
                    QFile::remove(partial);
                    emit storeFailed(key);
                }
            } else {
                QFile::remove(partial);
                emit storeFailed(key);
            }
            pumpEncodes();
            if (!hasPendingStores())
                emit storesIdle();
        };

        connect(ffmpeg, &QProcess::finished, this, [finish](int code, QProcess::ExitStatus status) {
            finish(code == 0 && status == QProcess::NormalExit);
        });
        connect(ffmpeg, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart)
                finish(false);
        });
        QByteArray pcm = std::move(job.pcm);
        connect(ffmpeg, &QProcess::started, ffmpeg, [ffmpeg, pcm = std::move(pcm)] {
            ffmpeg->write(pcm);
            ffmpeg->closeWriteChannel();
        });
        ffmpeg->start();
    }
}

void AudioCache::decode(const QString &file, int sampleRate, QObject *context,
                        std::function<void(const QByteArray &, bool)> done) {
    Q_ASSERT(QThread::currentThread() == thread());
    QObject *target = context ? context : this;
    QPointer<QObject> guard(target);
    auto defer = [target, guard, done](const QByteArray &pcm, bool ok) {
        QMetaObject::invokeMethod(
            target,
            [guard, done, pcm, ok] {
                if (guard)
                    done(pcm, ok);
            },
            Qt::QueuedConnection);
    };
    if (sampleRate <= 0 || !QFileInfo::exists(file)) {
        defer({}, false);
        return;
    }
    if (file.endsWith(QStringLiteral(".wav"), Qt::CaseInsensitive)) {
        const quint64 clearGen = m_clearGen;
        m_activeDecodeFiles[file] += 1;
        Clothbound::startPoolTask(&m_wavDecodePool, [this, file, sampleRate, guard, done = std::move(done), clearGen]() mutable {
            QFile wav(file);
            const QByteArray bytes = wav.open(QIODevice::ReadOnly) ? wav.readAll() : QByteArray();
            QByteArray pcm;
            const bool ok = decodeWavPcm(bytes, sampleRate, pcm);
            QMetaObject::invokeMethod(
                this,
                [this, file, guard, done = std::move(done), pcm = std::move(pcm), ok, clearGen]() mutable {
                    const int left = m_activeDecodeFiles.value(file) - 1;
                    if (left <= 0)
                        m_activeDecodeFiles.remove(file);
                    else
                        m_activeDecodeFiles[file] = left;
                    if (!guard)
                        return;
                    const bool valid = ok && clearGen == m_clearGen;
                    if (guard->thread() == QThread::currentThread()) {
                        done(valid ? pcm : QByteArray(), valid);
                    } else {
                        QMetaObject::invokeMethod(
                            guard.data(),
                            [guard, done = std::move(done), pcm = std::move(pcm), valid] {
                                if (guard)
                                    done(valid ? pcm : QByteArray(), valid);
                            },
                            Qt::QueuedConnection);
                    }
                },
                Qt::QueuedConnection);
        });
        return;
    }
    if (m_ffmpeg.isEmpty()) {
        defer({}, false);
        return;
    }
    m_decodeQueue.append({file, sampleRate, QPointer<QObject>(target), std::move(done)});
    pumpDecodes();
}

void AudioCache::pumpDecodes() {
    while (m_activeDecodes < maxConcurrentDecodes && !m_decodeQueue.isEmpty()) {
        DecodeJob job = m_decodeQueue.takeFirst();
        if (job.context.isNull())
            continue;
        ++m_activeDecodes;
        const QString file = job.file;
        m_activeDecodeFiles[file] += 1;
        auto *ffmpeg = new QProcess(this);
        m_decodeProcesses.append(ffmpeg);

        auto handled = std::make_shared<bool>(false);
        const quint64 clearGen = m_clearGen;
        auto finish = [this, ffmpeg, file, guard = job.context, done = std::move(job.done), clearGen, handled](
                          bool ok, QByteArray pcm) {
            if (*handled)
                return;
            *handled = true;
            m_decodeProcesses.removeAll(ffmpeg);
            const int left = m_activeDecodeFiles.value(file) - 1;
            if (left <= 0)
                m_activeDecodeFiles.remove(file);
            else
                m_activeDecodeFiles[file] = left;
            --m_activeDecodes;
            ffmpeg->deleteLater();
            const bool valid = ok && clearGen == m_clearGen;
            if (guard)
                done(valid ? pcm : QByteArray(), valid);
            pumpDecodes();
        };

        connect(ffmpeg, &QProcess::finished, this, [ffmpeg, finish](int code, QProcess::ExitStatus status) {
            const bool exitedOk = code == 0 && status == QProcess::NormalExit;
            QByteArray pcm = exitedOk ? ffmpeg->readAllStandardOutput() : QByteArray();
            finish(exitedOk && !pcm.isEmpty(), std::move(pcm));
        });
        connect(ffmpeg, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart)
                finish(false, {});
        });
        ffmpeg->start(m_ffmpeg, {"-hide_banner", "-loglevel", "error", "-i", job.file, "-f", "s16le", "-ac", "1", "-ar",
                                 QString::number(job.sampleRate), "pipe:1"});
    }
}

void AudioCache::syncStats() {
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    // Self-heal if the user deleted ~/.cache/clothbound while Clothbound is running:
    // recreate the directory and drop stale DB pointers to missing cache files.
    if (!QDir(m_directory).exists()) {
        QDir().mkpath(m_directory);
        QSqlQuery(db).exec(QStringLiteral("DELETE FROM audio_clips"));
        m_totalBytes = 0;
        m_clipCount = 0;
        return;
    }
    QSqlQuery query(db);
    if (query.exec(QStringLiteral("SELECT COALESCE(SUM(bytes), 0), COUNT(*) FROM audio_clips")) && query.next()) {
        m_totalBytes = qMax<qint64>(0, query.value(0).toLongLong());
        m_clipCount = qMax(0, query.value(1).toInt());
    } else {
        m_totalBytes = 0;
        m_clipCount = 0;
    }
}

void AudioCache::refreshStats() {
    Q_ASSERT(QThread::currentThread() == thread());
    const qint64 beforeBytes = m_totalBytes;
    const int beforeClips = m_clipCount;
    syncStats();
    if (m_totalBytes != beforeBytes || m_clipCount != beforeClips)
        emit changed();
}

QString AudioCache::audiobookFolder() const {
    QString music = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
    if (music.isEmpty())
        music = QDir::homePath() + QStringLiteral("/Music");
    return music + QStringLiteral("/Clothbound");
}

void AudioCache::openAudiobookFolder() const {
    Q_ASSERT(QThread::currentThread() == thread());
    const QString folder = audiobookFolder();
    QDir().mkpath(folder);
    QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
}

void AudioCache::evict(const QString &keepKey) {
    flushTouches();
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    QSqlQuery total(db);
    total.exec(QStringLiteral("SELECT COALESCE(SUM(bytes), 0) FROM audio_clips"));
    qint64 bytes = total.next() ? total.value(0).toLongLong() : 0;
    if (bytes <= m_cap)
        return;
    QSet<QString> protectedKeys = m_activeEncodeKeys;
    if (!keepKey.isEmpty())
        protectedKeys.insert(keepKey);
    for (const EncodeJob &job : std::as_const(m_encodeQueue))
        protectedKeys.insert(job.key);

    // Down to nine tenths of the cap, so eviction doesn't run on every clip.
    // Collect candidates first, delete DB rows transactionally, then unlink files.
    QSqlQuery oldest(db);
    oldest.exec(QStringLiteral("SELECT key, file, bytes FROM audio_clips ORDER BY used_at ASC"));
    QList<QPair<QString, QString>> victims;
    const QDir dir(m_directory);
    while (bytes > m_cap * 9 / 10 && oldest.next()) {
        const QString key = oldest.value(0).toString();
        const QString filePath = dir.filePath(oldest.value(1).toString());
        if (protectedKeys.contains(key) || m_activeDecodeFiles.contains(filePath))
            continue;
        bytes -= oldest.value(2).toLongLong();
        victims.append({key, filePath});
    }
    if (victims.isEmpty())
        return;
    const bool inTx = db.transaction();
    QSqlQuery remove(db);
    remove.prepare(QStringLiteral("DELETE FROM audio_clips WHERE key = ?"));
    bool allDeleted = true;
    for (const auto &[key, filePath] : std::as_const(victims)) {
        Q_UNUSED(filePath);
        remove.addBindValue(key);
        if (!remove.exec()) {
            allDeleted = false;
            break;
        }
    }
    if (inTx) {
        if (allDeleted) {
            allDeleted = db.commit();
        } else {
            db.rollback();
        }
    }
    if (!allDeleted)
        return;
    for (const auto &[key, filePath] : std::as_const(victims)) {
        Q_UNUSED(key);
        QFile::remove(filePath);
    }
}

void AudioCache::pumpTrash() {
    if (m_clearFuture.isRunning() || m_pendingTrash.isEmpty())
        return;
    const QStringList batch = std::exchange(m_pendingTrash, {});
    auto *watcher = new QFutureWatcher<void>(this);
    connect(watcher, &QFutureWatcher<void>::finished, this, [this, watcher] {
        watcher->deleteLater();
        if (!m_pendingTrash.isEmpty()) {
            pumpTrash();
            return;
        }
        m_clearing = false;
        cleanupPartials();
        emit changed();
    });
    m_clearFuture = QtConcurrent::run([batch] {
        for (const QString &trashDir : batch)
            QDir(trashDir).removeRecursively();
    });
    watcher->setFuture(m_clearFuture);
}

void AudioCache::clear() {
    Q_ASSERT(QThread::currentThread() == thread());
    ++m_clearGen;
    m_touchTimer.stop();
    m_pendingTouches.clear();

    const bool hadStores = hasPendingStores();
    m_encodeQueue.clear();
    const auto encodeProcs = m_encodePartials.keys();
    m_encodePartials.clear();
    m_encodeKeys.clear();
    m_activeEncodeKeys.clear();
    m_activeEncodes = 0;
    for (QProcess *proc : encodeProcs)
        killProcessAsync(proc);
    emit cleared();
    if (hadStores)
        emit storesIdle();

    const auto queuedDecodes = std::exchange(m_decodeQueue, {});
    for (const DecodeJob &job : queuedDecodes) {
        if (job.context && job.done) {
            QMetaObject::invokeMethod(
                job.context,
                [guard = job.context, done = job.done] {
                    if (guard)
                        done({}, false);
                },
                Qt::QueuedConnection);
        }
    }
    const auto decodeProcs = m_decodeProcesses;
    for (const QPointer<QProcess> &proc : decodeProcs) {
        if (proc && proc->state() != QProcess::NotRunning)
            proc->kill();
    }

    QSqlDatabase db = QSqlDatabase::database(m_connection);
    const bool inTx = db.transaction();
    QSqlQuery(db).exec(QStringLiteral("DELETE FROM audio_clips"));
    QSqlQuery(db).exec(QStringLiteral("DELETE FROM narration_directions"));
    if (inTx)
        db.commit();
    m_totalBytes = 0;
    m_clipCount = 0;

    // Atomically swap the cache directory aside so concurrent store() calls write
    // into a fresh directory and can never race with asynchronous trash removal.
    const QString cleanDir = QDir::cleanPath(m_directory);
    QDir currentDir(cleanDir);
    const bool hasEntries =
        currentDir.exists() && !currentDir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty();
    if (hasEntries) {
        const QFileInfo dirInfo(cleanDir);
        const QString siblingTrash =
            dirInfo.dir().filePath(QStringLiteral(".%1.trash-%2-%3")
                                       .arg(dirInfo.fileName())
                                       .arg(QCoreApplication::applicationPid())
                                       .arg(++m_trashSeq));
        if (std::rename(QFile::encodeName(cleanDir).constData(), QFile::encodeName(siblingTrash).constData()) == 0) {
            QDir().mkpath(m_directory);
            m_pendingTrash.append(siblingTrash);
        } else {
            const QString innerTrash =
                currentDir.filePath(QStringLiteral(".trash-%1-%2").arg(QCoreApplication::applicationPid()).arg(++m_trashSeq));
            if (QDir().mkpath(innerTrash)) {
                const QStringList entries =
                    currentDir.entryList(QDir::Files | QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot);
                for (const QString &name : entries) {
                    if (name.startsWith(QLatin1String(".trash-")))
                        continue;
                    const QString src = currentDir.filePath(name);
                    const QString dst = QDir(innerTrash).filePath(name);
                    if (std::rename(QFile::encodeName(src).constData(), QFile::encodeName(dst).constData()) != 0)
                        QFile::remove(src);
                }
                m_pendingTrash.append(innerTrash);
            }
        }
    } else {
        QDir().mkpath(m_directory);
    }

    if (m_pendingTrash.isEmpty() && !m_clearFuture.isRunning()) {
        cleanupPartials();
        emit changed();
        return;
    }
    m_clearing = true;
    emit changed();
    pumpTrash();
}

double AudioCache::seconds(const QString &key) {
    Q_ASSERT(QThread::currentThread() == thread());
    QSqlQuery query(QSqlDatabase::database(m_connection));
    query.prepare(QStringLiteral("SELECT seconds FROM audio_clips WHERE key = ?"));
    query.addBindValue(key);
    return query.exec() && query.next() ? query.value(0).toDouble() : 0;
}

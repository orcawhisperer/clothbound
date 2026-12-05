#include "audio/voicepacks.h"

#include "audio/sherpaonnx.h"
#include "formats/tsanhandoff.h"

#include <QByteArrayView>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QSet>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QThread>
#include <algorithm>
#include <memory>
#include <sys/stat.h>
#include <unistd.h>

namespace {
const QString installedMarker = QStringLiteral(".clothbound-installed");
// Legacy sentinel accepted as a read fallback so pre-rebrand voice packs remain usable.
const QString legacyInstalledMarker = QStringLiteral(".dogear-installed");
constexpr int downloadTimeoutMs = 60000;
constexpr qint64 downloadSizeSlackBytes = 64LL * 1024;
constexpr qint64 downloadFallbackMaxBytes = 512LL * 1024 * 1024;

bool isValidPackDir(const QString &dir) {
    if (dir.isEmpty() || dir.size() > 200)
        return false;
    if (dir == QLatin1String(".") || dir == QLatin1String("..") || dir.startsWith(QLatin1Char('.')))
        return false;
    for (const QChar c : dir) {
        if (c == QLatin1Char('/') || c == QLatin1Char('\\') || c == QLatin1Char(':') || c.unicode() < 0x20 ||
            c.unicode() == 0x7F)
            return false;
    }
    return QDir::cleanPath(dir) == dir;
}

bool isSafeRelativeSubpath(const QString &rel) {
    if (rel.isEmpty())
        return true;
    if (rel.startsWith(QLatin1Char('/')) || rel.startsWith(QLatin1Char('\\')))
        return false;
    for (const QChar c : rel)
        if (c == QLatin1Char('\\') || c.unicode() < 0x20 || c.unicode() == 0x7F)
            return false;
    const QStringList parts = rel.split(QLatin1Char('/'), Qt::KeepEmptyParts);
    for (const QString &part : parts)
        if (part.isEmpty() || part == QLatin1String(".") || part == QLatin1String(".."))
            return false;
    return true;
}

bool isLoopbackHost(const QString &host) {
    return host == QLatin1String("127.0.0.1") || host == QLatin1String("::1") ||
           host.compare(QLatin1String("localhost"), Qt::CaseInsensitive) == 0;
}

bool isValidManifestUrl(const QUrl &url, bool customManifest) {
    if (!url.isValid() || url.host().isEmpty())
        return false;
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("https"))
        return true;
    return customManifest && scheme == QLatin1String("http");
}

bool isAllowedDownloadUrl(const QUrl &url, bool customManifest) {
    if (!url.isValid() || url.host().isEmpty())
        return false;
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("https"))
        return true;
    return customManifest && scheme == QLatin1String("http") && isLoopbackHost(url.host());
}

bool isWithinRoot(const QString &candidate, const QString &canonicalRoot) {
    return candidate == canonicalRoot || candidate.startsWith(canonicalRoot + QLatin1Char('/'));
}

// Verifies every entry inside `extractedRoot` is a regular file, real directory, or
// strictly contained relative symlink (zero escaping symlinks or special device files).
bool verifyExtractedTreeSafe(const QString &extractedRoot) {
    struct stat rootSt {};
    const QByteArray nativeRoot = QFile::encodeName(extractedRoot);
    if (::lstat(nativeRoot.constData(), &rootSt) != 0 || !S_ISDIR(rootSt.st_mode))
        return false;
    const QString canonicalRoot = QFileInfo(extractedRoot).canonicalFilePath();
    if (canonicalRoot.isEmpty())
        return false;

    QDirIterator it(extractedRoot, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString entryPath = it.next();
        struct stat st {};
        const QByteArray native = QFile::encodeName(entryPath);
        if (::lstat(native.constData(), &st) != 0)
            return false;
        if (S_ISREG(st.st_mode) || S_ISDIR(st.st_mode))
            continue;
        if (!S_ISLNK(st.st_mode))
            return false;

        QByteArray linkBuf(4096, '\0');
        ssize_t len = ::readlink(native.constData(), linkBuf.data(), size_t(linkBuf.size()));
        if (len <= 0 || len >= linkBuf.size())
            return false;
        linkBuf.truncate(int(len));
        const QString rawTarget = QFile::decodeName(linkBuf);
        if (rawTarget.isEmpty() || rawTarget.startsWith(QLatin1Char('/')))
            return false;

        const QString parentCanon = QFileInfo(QFileInfo(entryPath).absolutePath()).canonicalFilePath();
        if (parentCanon.isEmpty() || !isWithinRoot(parentCanon, canonicalRoot))
            return false;
        const QString cleanedTarget = QDir::cleanPath(parentCanon + QLatin1Char('/') + rawTarget);
        if (!isWithinRoot(cleanedTarget, canonicalRoot))
            return false;

        // If the symlink resolves to an existing entry, verify its fully resolved canonical target too.
        const QFileInfo entryInfo(entryPath);
        if (entryInfo.exists()) {
            const QString canonTarget = entryInfo.canonicalFilePath();
            if (canonTarget.isEmpty() || !isWithinRoot(canonTarget, canonicalRoot))
                return false;
        }
    }
    return true;
}

int gradeRank(const QString &grade) {
    static const QStringList order{"F+", "D-", "D", "D+", "C-", "C", "C+", "B-", "B", "B+", "A-", "A"};
    const int at = int(order.indexOf(grade));
    return at < 0 ? 5 : at;  // ungraded counts as C
}

int qualityRank(const QString &quality) {
    static const QStringList order{"x_low", "low", "medium", "high"};
    return int(qMax<qsizetype>(0, order.indexOf(quality)));
}

QString baseOf(const QString &language) { return language.section('-', 0, 0).section('_', 0, 0).toLower(); }

QString regionOf(const QString &language) {
    const QString norm = QString(language).replace('_', '-');
    return norm.section('-', 1, 1).toUpper();
}

qint64 sizeOf(const QString &directory) {
    qint64 total = 0;
    QDirIterator it(directory, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext())
        total += it.nextFileInfo().size();
    return total;
}

QString curatedVoiceNote(const QString &voiceId) {
    const QString key = voiceId.section(QLatin1Char(':'), -1).toLower();
    static const QHash<QString, QString> notes{
        {QStringLiteral("bf_emma"), QStringLiteral("warm, measured")},
        {QStringLiteral("bm_george"), QStringLiteral("low, unhurried")},
        {QStringLiteral("bm_lewis"), QStringLiteral("bright")},
        {QStringLiteral("bm_fable"), QStringLiteral("storyteller")},
        {QStringLiteral("bf_isabella"), QStringLiteral("poised")},
        {QStringLiteral("af_heart"), QStringLiteral("clear, friendly")},
        {QStringLiteral("af_bella"), QStringLiteral("expressive, warm")},
        {QStringLiteral("am_michael"), QStringLiteral("steady")},
        {QStringLiteral("am_fenrir"), QStringLiteral("deep, resonant")},
        {QStringLiteral("af_nicole"), QStringLiteral("soft, intimate")},
        {QStringLiteral("af_sarah"), QStringLiteral("crisp, calm")},
        {QStringLiteral("af_sky"), QStringLiteral("light, breezy")},
        {QStringLiteral("bria"), QStringLiteral("natural, warm")},
        {QStringLiteral("loona"), QStringLiteral("bright, crisp")},
    };
    return notes.value(key);
}
}

VoicePacks::VoicePacks(const QString &directory, QObject *parent, const QString &architecture, const QByteArray &manifest)
    : QObject(parent), m_directory(directory), m_architecture(architecture.isEmpty() ? currentArchitecture() : architecture),
      m_customManifest(!manifest.isEmpty()), m_network(new QNetworkAccessManager(this)) {
    QByteArray json = manifest;
    if (json.isEmpty()) {
        QFile file(QStringLiteral(":/voices/packs.json"));
        if (file.open(QIODevice::ReadOnly))
            json = file.readAll();
    }
    load(json);
    QDir().mkpath(m_directory);
    cleanupOrphanedStaging();
    scanInstalledPacks();
    // Seed estimates immediately from the manifest so callers never block on
    // recursive directory walks during startup, then refine off the UI thread.
    for (const Pack &pack : std::as_const(m_packs))
        if (isInstalledCached(pack.id))
            m_packMegabytes.insert(pack.id, pack.size / (1024.0 * 1024.0));
    if (!m_engine.url.isEmpty() && isInstalledCached(m_engine.id))
        m_packMegabytes.insert(m_engine.id, m_engine.size / (1024.0 * 1024.0));
    recomputeMegabytes();
    if (!m_packMegabytes.isEmpty())
        measureInstalledAsync();
}

VoicePacks::~VoicePacks() {
    m_cancelled->store(true, std::memory_order_release);
    ++m_generation;
    ++m_measureGeneration;
    if (m_download)
        m_download->abort();
    if (m_tar)
        m_dyingTars.append(m_tar);
    for (const QPointer<QProcess> &proc : std::as_const(m_dyingTars)) {
        if (!proc)
            continue;
        proc->disconnect(this);
        if (proc->state() != QProcess::NotRunning) {
            proc->kill();
            proc->waitForFinished(1000);
        }
    }
    m_dyingTars.clear();
    m_tar = nullptr;
    if (m_activeStaging) {
        QDir(m_activeStaging->path()).removeRecursively();
        m_activeStaging.reset();
    }
    if (m_part)
        m_part->close();
    {
        std::unique_lock<std::mutex> lock(m_taskMutex);
        m_taskCv.wait(lock, [this] { return m_activeTasks == 0; });
    }
    for (const QString &path : std::as_const(m_pendingTrash))
        QDir(path).removeRecursively();
    m_pendingTrash.clear();
}

VoicePacks::DirStamp VoicePacks::readDirStamp() const {
    struct stat st {};
    const QByteArray native = QFile::encodeName(m_directory);
    if (::stat(native.constData(), &st) != 0)
        return {};
    DirStamp stamp;
    stamp.valid = true;
    stamp.mtimeSec = qint64(st.st_mtim.tv_sec);
    stamp.mtimeNsec = qint64(st.st_mtim.tv_nsec);
    stamp.nlink = quint64(st.st_nlink);
    stamp.ino = quint64(st.st_ino);
    return stamp;
}

void VoicePacks::scanInstalledPacks() const {
    m_installedPacks.clear();
    const QDir base(m_directory);
    auto check = [&](const Pack &p) {
        if (p.dir.isEmpty())
            return;
        if (QFile::exists(base.filePath(p.dir + QLatin1Char('/') + installedMarker)) ||
            QFile::exists(base.filePath(p.dir + QLatin1Char('/') + legacyInstalledMarker)))
            m_installedPacks.insert(p.id);
    };
    if (!m_engine.url.isEmpty())
        check(m_engine);
    for (const Pack &p : std::as_const(m_packs))
        check(p);
    m_dirStamp = readDirStamp();
}

void VoicePacks::syncInstalledIfDirChanged() const {
    const DirStamp now = readDirStamp();
    if (!m_dirStamp.valid || now != m_dirStamp)
        scanInstalledPacks();
}

void VoicePacks::cleanupOrphanedStaging() {
    const QDir dir(m_directory);
    const QStringList orphans = dir.entryList(
        {QStringLiteral(".unpack-*"), QStringLiteral(".trash-*"), QStringLiteral(".backup-*")},
        QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot);
    for (const QString &name : orphans)
        scheduleTrashRemoval(dir.filePath(name));
}

void VoicePacks::scheduleTrashRemoval(const QString &path) {
    if (path.isEmpty())
        return;
    m_pendingTrash.append(path);
    pumpTrash();
}

void VoicePacks::pumpTrash() {
    if (m_trashRunning || m_pendingTrash.isEmpty())
        return;
    m_trashRunning = true;
    QStringList batch = std::exchange(m_pendingTrash, {});
    {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        ++m_activeTasks;
    }
    Clothbound::startPoolTask(
        QThreadPool::globalInstance(),
        [this, self = QPointer<VoicePacks>(this), cancelled = m_cancelled, batch = std::move(batch)]() mutable {
            BackgroundTaskGuard scope{this, self};
            for (const QString &path : std::as_const(batch))
                QDir(path).removeRecursively();
            if (cancelled->load(std::memory_order_acquire))
                return;
            Clothbound::invokeQueued(this, [self = std::move(self)] {
                if (!self)
                    return;
                self->m_trashRunning = false;
                if (!self->m_pendingTrash.isEmpty())
                    self->pumpTrash();
            });
        });
}

QString VoicePacks::engineVersion() const { return QString::fromLatin1(SherpaOnnx::version); }

int VoicePacks::installedVoiceCount() const {
    Q_ASSERT(QThread::currentThread() == thread());
    syncInstalledIfDirChanged();
    if (!isInstalledCached(m_engine.id))
        return 0;
    int count = 0;
    for (const Voice &voice : m_voices)
        if (isInstalledCached(voice.pack))
            ++count;
    return count;
}

int VoicePacks::voiceCountForPack(const QString &packId) const {
    int count = 0;
    for (const Voice &voice : m_voices)
        if (voice.pack == packId)
            ++count;
    return count;
}

void VoicePacks::recomputeMegabytes() {
    double total = 0;
    for (auto it = m_packMegabytes.cbegin(); it != m_packMegabytes.cend(); ++it)
        total += it.value();
    m_megabytes = total;
}

void VoicePacks::measureInstalledAsync() {
    syncInstalledIfDirChanged();
    QList<QPair<QString, QString>> targets;
    if (!m_engine.url.isEmpty() && isInstalledCached(m_engine.id))
        targets.append({m_engine.id, QDir(m_directory).filePath(m_engine.dir)});
    for (const Pack &pack : std::as_const(m_packs))
        if (isInstalledCached(pack.id))
            targets.append({pack.id, QDir(m_directory).filePath(pack.dir)});
    if (targets.isEmpty())
        return;
    const quint64 gen = ++m_measureGeneration;
    {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        ++m_activeTasks;
    }
    Clothbound::startPoolTask(
        QThreadPool::globalInstance(),
        [this, self = QPointer<VoicePacks>(this), cancelled = m_cancelled, targets = std::move(targets),
         gen]() mutable {
            BackgroundTaskGuard scope{this, self};
            QHash<QString, double> measured;
            for (const auto &[id, dir] : std::as_const(targets)) {
                if (cancelled->load(std::memory_order_acquire))
                    return;
                measured.insert(id, sizeOf(dir) / (1024.0 * 1024.0));
            }
            if (cancelled->load(std::memory_order_acquire))
                return;
            Clothbound::invokeQueued(this, [self = std::move(self), measured = std::move(measured), gen] {
                if (!self || gen != self->m_measureGeneration)
                    return;
                self->syncInstalledIfDirChanged();
                for (auto it = measured.cbegin(); it != measured.cend(); ++it)
                    if (self->isInstalledCached(it.key()))
                        self->m_packMegabytes.insert(it.key(), it.value());
                self->recomputeMegabytes();
                emit self->changed();
            });
        });
}

QString VoicePacks::currentArchitecture() {
    const QString arch = QSysInfo::currentCpuArchitecture();
    return arch == QStringLiteral("arm64") ? QStringLiteral("aarch64") : arch;
}

QString VoicePacks::accentFor(const QString &language, const QString &voiceId) {
    if (voiceId.contains(QLatin1String("alba"), Qt::CaseInsensitive) ||
        language.contains(QLatin1String("scotland"), Qt::CaseInsensitive))
        return tr("Scottish");
    const QString norm = QString(language).replace(QLatin1Char('_'), QLatin1Char('-')).toLower();
    if (norm == QLatin1String("en-gb"))
        return tr("British");
    if (norm == QLatin1String("en-us"))
        return tr("American");
    if (norm == QLatin1String("en-au"))
        return tr("Australian");
    if (norm == QLatin1String("en-ie"))
        return tr("Irish");
    if (norm == QLatin1String("en-in"))
        return tr("Indian");
    if (norm == QLatin1String("en-ca"))
        return tr("Canadian");
    if (norm == QLatin1String("pt-br"))
        return tr("Brazilian");
    if (norm == QLatin1String("pt-pt"))
        return tr("Portuguese");
    if (norm == QLatin1String("es-mx"))
        return tr("Mexican");
    if (norm == QLatin1String("es-es"))
        return tr("Spanish");
    if (norm == QLatin1String("fr-ca"))
        return tr("Canadian French");
    const QString native = QLocale(language).nativeLanguageName();
    return native.isEmpty() ? language : native;
}

void VoicePacks::load(const QByteArray &manifest) {
    const QJsonObject root = QJsonDocument::fromJson(manifest).object();
    const QJsonObject engine = root.value("engine").toObject();
    const QJsonObject forHere = engine.value(m_architecture).toObject();
    if (!forHere.isEmpty()) {
        const QUrl url(forHere.value("url").toString());
        const QString dir = forHere.value("dir").toString();
        if (isValidPackDir(dir) && isValidManifestUrl(url, m_customManifest)) {
            m_engine = {QStringLiteral("engine"), QStringLiteral("engine"), tr("Speech engine"), url,
                        forHere.value("size").toInteger(), forHere.value("sha256").toString().trimmed().toLower().toLatin1(),
                        dir, engine.value("license").toString()};
        }
    }

    const QJsonObject kokoro = root.value("kokoro").toObject();
    // Kokoro comes in the build that's quickest on this processor.
    const QJsonObject variant = kokoro.value("variants").toObject().value(m_architecture).toObject();
    if (!kokoro.isEmpty() && !variant.isEmpty()) {
        const QUrl url(variant.value("url").toString());
        const QString dir = variant.value("dir").toString();
        const QString modelFile = variant.value("model").toString();
        if (isValidPackDir(dir) && isValidManifestUrl(url, m_customManifest) && isSafeRelativeSubpath(modelFile)) {
            const Pack pack{kokoro.value("id").toString(), QStringLiteral("kokoro"), kokoro.value("title").toString(),
                            url, variant.value("size").toInteger(),
                            variant.value("sha256").toString().trimmed().toLower().toLatin1(), dir,
                            kokoro.value("license").toString()};
            m_kokoroModel = modelFile;
            m_packs.insert(pack.id, pack);
            const QJsonObject languages = kokoro.value("languages").toObject();
            for (auto it = languages.begin(); it != languages.end(); ++it) {
                const QJsonObject setup = it.value().toObject();
                const QString lex = setup.value("lexicon").toString();
                const QString dict = setup.value("dict").toString();
                if (!isSafeRelativeSubpath(lex) || !isSafeRelativeSubpath(dict))
                    continue;
                m_kokoroLanguages.insert(it.key(), {lex, setup.value("lang").toString(), dict});
            }
            for (const auto &value : kokoro.value("voices").toArray()) {
                const QJsonObject v = value.toObject();
                Voice voice;
                voice.id = QStringLiteral("builtin:kokoro:") + v.value("id").toString();
                voice.pack = pack.id;
                voice.name = v.value("name").toString();
                voice.language = v.value("language").toString();
                voice.gender = v.value("gender").toString();
                voice.grade = v.value("grade").toString();
                voice.recommended = v.value("recommended").toBool();
                voice.speaker = v.value("speaker").toInt();
                m_voices.append(voice);
            }
        }
    }

    // Pocket TTS: English voices made like a short recording.
    const QJsonObject pocket = root.value("pocket").toObject();
    if (!pocket.isEmpty()) {
        const QUrl url(pocket.value("url").toString());
        const QString dir = pocket.value("dir").toString();
        if (isValidPackDir(dir) && isValidManifestUrl(url, m_customManifest)) {
            const Pack pack{pocket.value("id").toString(), QStringLiteral("pocket"), pocket.value("title").toString(),
                            url, pocket.value("size").toInteger(),
                            pocket.value("sha256").toString().trimmed().toLower().toLatin1(), dir,
                            pocket.value("license").toString()};
            m_packs.insert(pack.id, pack);
            for (const auto &value : pocket.value("voices").toArray()) {
                const QJsonObject v = value.toObject();
                const QString ref = v.value("reference").toString();
                if (!isSafeRelativeSubpath(ref))
                    continue;
                Voice voice;
                voice.id = QStringLiteral("builtin:pocket:") + v.value("id").toString();
                voice.pack = pack.id;
                voice.name = v.value("name").toString();
                voice.language = v.value("language").toString();
                voice.gender = v.value("gender").toString();
                voice.recommended = v.value("recommended").toBool();
                voice.reference = ref;
                m_voices.append(voice);
            }
        }
    }

    const QJsonObject piper = root.value("piper").toObject();
    const QString piperLicense = piper.value("license").toString();
    for (const auto &value : piper.value("voices").toArray()) {
        const QJsonObject v = value.toObject();
        const QUrl url(v.value("url").toString());
        const QString dir = v.value("dir").toString();
        const QString modelFile = v.value("model").toString();
        if (!isValidPackDir(dir) || !isValidManifestUrl(url, m_customManifest) || !isSafeRelativeSubpath(modelFile))
            continue;
        const QString language = v.value("language").toString();
        const Pack pack{QStringLiteral("piper:") + v.value("id").toString(), QStringLiteral("piper"),
                        QStringLiteral("%1 · %2").arg(v.value("name").toString(), QLocale(language).nativeLanguageName()),
                        url, v.value("size").toInteger(),
                        v.value("sha256").toString().trimmed().toLower().toLatin1(), dir, piperLicense};
        m_packs.insert(pack.id, pack);
        Voice voice;
        voice.id = QStringLiteral("builtin:piper:") + v.value("id").toString();
        voice.pack = pack.id;
        voice.name = v.value("name").toString();
        voice.language = language;
        voice.quality = v.value("quality").toString();
        voice.recommended = v.value("recommended").toBool();
        voice.model = modelFile;
        m_voices.append(voice);
    }
}

std::optional<VoicePacks::Pack> VoicePacks::pack(const QString &packId) const {
    Q_ASSERT(QThread::currentThread() == thread());
    if (packId == m_engine.id && !m_engine.url.isEmpty())
        return m_engine;
    const auto it = m_packs.constFind(packId);
    if (it == m_packs.constEnd())
        return std::nullopt;
    return *it;
}

bool VoicePacks::isInstalled(const QString &packId) const {
    Q_ASSERT(QThread::currentThread() == thread());
    if (packId.isEmpty())
        return false;
    syncInstalledIfDirChanged();
    return isInstalledCached(packId);
}

QString VoicePacks::engineLibrary() const {
    Q_ASSERT(QThread::currentThread() == thread());
    if (!engineInstalled())
        return {};
    return QDir(m_directory).filePath(m_engine.dir + QStringLiteral("/lib/libsherpa-onnx-c-api.so"));
}

const VoicePacks::Voice *VoicePacks::findVoice(const QString &id) const {
    for (const Voice &voice : m_voices)
        if (voice.id == id)
            return &voice;
    return nullptr;
}

std::optional<VoicePacks::Model> VoicePacks::model(const QString &voiceId) const {
    Q_ASSERT(QThread::currentThread() == thread());
    const Voice *voice = findVoice(voiceId);
    if (!voice)
        return std::nullopt;
    syncInstalledIfDirChanged();
    if (!isInstalledCached(m_engine.id) || !isInstalledCached(voice->pack))
        return std::nullopt;
    const QString dir = QDir(m_directory).filePath(m_packs.value(voice->pack).dir);
    auto path = [&dir](const QString &file) { return file.isEmpty() ? QString() : dir + '/' + file; };
    Model model;
    if (!voice->reference.isEmpty()) {
        model.kind = QStringLiteral("pocket");
        model.key = voice->pack;
        model.dir = dir;
        model.reference = path(voice->reference);
        return model;
    }
    if (voice->pack.startsWith(QStringLiteral("piper:"))) {
        model.kind = QStringLiteral("piper");
        model.key = voice->id;
        model.model = path(voice->model);
        model.tokens = path(QStringLiteral("tokens.txt"));
        model.dataDir = path(QStringLiteral("espeak-ng-data"));
        return model;
    }
    if (!m_kokoroLanguages.contains(voice->language))
        return std::nullopt;
    const LanguageSetup setup = m_kokoroLanguages.value(voice->language);
    model.kind = QStringLiteral("kokoro");
    // One model serves every voice of a language; another language loads
    // with its own pronunciation.
    model.key = QStringLiteral("kokoro:") + voice->language;
    model.model = path(m_kokoroModel);
    model.voices = path(QStringLiteral("voices.bin"));
    model.tokens = path(QStringLiteral("tokens.txt"));
    model.dataDir = path(QStringLiteral("espeak-ng-data"));
    model.lexicon = path(setup.lexicon);
    model.lang = setup.lang;
    model.dictDir = path(setup.dict);
    model.speaker = voice->speaker;
    return model;
}

QVariantMap VoicePacks::toMap(const Voice &voice) const {
    qint64 bytes = 0;
    if (!isInstalledCached(voice.pack))
        bytes += m_packs.value(voice.pack).size;
    if (!isInstalledCached(m_engine.id))
        bytes += m_engine.size;
    const bool kokoro = voice.pack == QStringLiteral("kokoro-v1.0") ||
                        (!voice.pack.startsWith(QStringLiteral("piper:")) && voice.reference.isEmpty());
    QString note = curatedVoiceNote(voice.id);
    if (note.isEmpty()) {
        if (!voice.grade.isEmpty())
            note = tr("grade %1").arg(voice.grade);
        else if (!voice.quality.isEmpty())
            note = voice.quality == QLatin1String("high") ? tr("high quality")
                 : voice.quality == QLatin1String("medium") ? tr("medium quality")
                 : tr("low quality");
    }
    return {{"id", voice.id},
            {"name", voice.name},
            {"title", voice.name},
            {"language", voice.language},
            {"languageName", QLocale(voice.language).nativeLanguageName()},
            {"accent", accentFor(voice.language, voice.id)},
            {"note", note},
            {"gender", voice.gender},
            {"grade", voice.grade},
            {"quality", voice.quality},
            {"recommended", voice.recommended},
            {"suggested", voice.recommended},
            {"engine", !voice.reference.isEmpty() ? QStringLiteral("Pocket TTS") : kokoro ? QStringLiteral("Kokoro") : QStringLiteral("Piper")},
            {"pack", voice.pack},
            {"kind", QStringLiteral("builtin")},
            {"installed", bytes == 0},
            {"bytes", bytes}};
}

QVariantList VoicePacks::voices(const QString &language) const {
    Q_ASSERT(QThread::currentThread() == thread());
    syncInstalledIfDirChanged();
    const QString base = baseOf(language);
    const QString region = regionOf(language);
    QList<const Voice *> found;
    for (const Voice &voice : m_voices)
        if (base.isEmpty() || baseOf(voice.language) == base)
            found.append(&voice);
    auto score = [](const Voice *voice) {
        return voice->quality.isEmpty() ? gradeRank(voice->grade) : 3 + 2 * qualityRank(voice->quality);
    };
    std::stable_sort(found.begin(), found.end(), [&](const Voice *a, const Voice *b) {
        const bool installedA = isInstalledCached(a->pack), installedB = isInstalledCached(b->pack);
        if (installedA != installedB)
            return installedA;
        const bool regionA = !region.isEmpty() && regionOf(a->language) == region;
        const bool regionB = !region.isEmpty() && regionOf(b->language) == region;
        if (regionA != regionB)
            return regionA;
        if (a->recommended != b->recommended)
            return a->recommended;
        return score(a) > score(b);
    });
    QVariantList result;
    result.reserve(found.size());
    for (const Voice *voice : found)
        result.append(toMap(*voice));
    return result;
}

QVariantMap VoicePacks::voice(const QString &id) const {
    Q_ASSERT(QThread::currentThread() == thread());
    const Voice *found = findVoice(id);
    if (!found)
        return {};
    syncInstalledIfDirChanged();
    return toMap(*found);
}

QVariantList VoicePacks::searchVoices(const QString &query, const QString &language, bool installedOnly) const {
    Q_ASSERT(QThread::currentThread() == thread());
    const QStringList words = query.toLower().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const QVariantList baseList = voices(language);
    if (words.isEmpty() && !installedOnly)
        return baseList;
    QVariantList result;
    result.reserve(baseList.size());
    for (const QVariant &value : baseList) {
        const QVariantMap map = value.toMap();
        if (installedOnly && !map.value(QStringLiteral("installed")).toBool())
            continue;
        if (!words.isEmpty()) {
            const QString hay = QStringList{map.value(QStringLiteral("name")).toString(),
                                            map.value(QStringLiteral("language")).toString(),
                                            map.value(QStringLiteral("languageName")).toString(),
                                            map.value(QStringLiteral("accent")).toString(),
                                            map.value(QStringLiteral("note")).toString(),
                                            map.value(QStringLiteral("engine")).toString(),
                                            map.value(QStringLiteral("gender")).toString(),
                                            map.value(QStringLiteral("grade")).toString(),
                                            map.value(QStringLiteral("quality")).toString()}
                                    .join(QLatin1Char(' '))
                                    .toLower();
            const bool match = std::all_of(words.cbegin(), words.cend(),
                                           [&hay](const QString &word) { return hay.contains(word); });
            if (!match)
                continue;
        }
        result.append(map);
    }
    return result;
}

QVariantList VoicePacks::languages() const {
    Q_ASSERT(QThread::currentThread() == thread());
    syncInstalledIfDirChanged();
    const bool engineHere = isInstalledCached(m_engine.id);
    struct LangInfo {
        QString code;
        QString name;
        int count = 0;
        int installed = 0;
    };
    QHash<QString, LangInfo> byBase;
    for (const Voice &voice : m_voices) {
        const QString base = baseOf(voice.language);
        if (base.isEmpty())
            continue;
        LangInfo &info = byBase[base];
        if (info.code.isEmpty()) {
            info.code = base;
            const QString native = QLocale(voice.language).nativeLanguageName();
            info.name = native.isEmpty() ? base : native;
        }
        ++info.count;
        if (engineHere && isInstalledCached(voice.pack))
            ++info.installed;
    }
    QList<LangInfo> list = byBase.values();
    std::sort(list.begin(), list.end(), [](const LangInfo &a, const LangInfo &b) {
        if ((a.installed > 0) != (b.installed > 0))
            return a.installed > 0;
        return a.name.localeAwareCompare(b.name) < 0;
    });
    QVariantList result;
    result.reserve(list.size());
    for (const LangInfo &info : std::as_const(list))
        result.append(QVariantMap{{QStringLiteral("code"), info.code},
                                  {QStringLiteral("name"), info.name},
                                  {QStringLiteral("count"), info.count},
                                  {QStringLiteral("installed"), info.installed}});
    return result;
}

QVariantMap VoicePacks::offer(const QString &language) const {
    Q_ASSERT(QThread::currentThread() == thread());
    const QVariantList candidates = voices(language);
    if (candidates.isEmpty())
        return {};
    // The first is installed, or else the best to download.
    const QVariantMap best = candidates.first().toMap();
    QStringList titles;
    if (!engineInstalled())
        titles.append(m_engine.title);
    if (!isInstalled(best.value("pack").toString()))
        titles.append(m_packs.value(best.value("pack").toString()).title);
    return {{"voice", best}, {"bytes", best.value("bytes")}, {"titles", titles}};
}

void VoicePacks::installVoice(const QString &voiceId) {
    Q_ASSERT(QThread::currentThread() == thread());
    const Voice *voice = findVoice(voiceId);
    if (!voice || busy())
        return;
    if (!supported()) {
        fail(tr("There's no built-in speech engine for this computer's processor (%1).").arg(m_architecture));
        return;
    }
    ++m_generation;
    m_queue.clear();
    if (!engineInstalled())
        m_queue.append(m_engine);
    if (!isInstalled(voice->pack))
        m_queue.append(m_packs.value(voice->pack));
    m_waitingVoice = voiceId;
    m_batchBytes = 0;
    for (const Pack &pack : std::as_const(m_queue))
        m_batchBytes += pack.size;
    m_doneBytes = 0;
    m_currentBytes = 0;
    m_problem.clear();
    emit changed();
    next();
}

void VoicePacks::installPack(const QString &packId) {
    Q_ASSERT(QThread::currentThread() == thread());
    const auto found = pack(packId);
    if (!found || busy())
        return;
    if (!supported()) {
        fail(tr("There's no built-in speech engine for this computer's processor (%1).").arg(m_architecture));
        return;
    }
    ++m_generation;
    m_queue.clear();
    if (!engineInstalled())
        m_queue.append(m_engine);
    if (found->id != m_engine.id && !isInstalled(found->id))
        m_queue.append(*found);
    if (m_queue.isEmpty())
        return;
    m_waitingVoice.clear();
    m_batchBytes = 0;
    for (const Pack &queued : std::as_const(m_queue))
        m_batchBytes += queued.size;
    m_doneBytes = 0;
    m_currentBytes = 0;
    m_problem.clear();
    emit changed();
    next();
}

double VoicePacks::progress() const {
    if (m_batchBytes <= 0)
        return 0;
    return qMin(1.0, double(m_doneBytes + m_currentBytes) / double(m_batchBytes));
}

QString VoicePacks::archivePath(const Pack &pack) const {
    const QByteArray raw = pack.sha256.trimmed().toLower();
    bool validHex = !raw.isEmpty() && raw.size() <= 128;
    if (validHex) {
        for (char ch : raw) {
            if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) {
                validHex = false;
                break;
            }
        }
    }
    const QByteArray key =
        validHex ? raw
                 : QCryptographicHash::hash((pack.id + QLatin1Char('|') + pack.url.toString()).toUtf8(),
                                            QCryptographicHash::Sha256)
                       .toHex();
    return QDir(m_directory).filePath(QStringLiteral(".downloads/") + QString::fromLatin1(key) +
                                      QStringLiteral(".tar.bz2"));
}

void VoicePacks::next() {
    if (m_queue.isEmpty()) {
        m_currentTitle.clear();
        const QString voice = std::exchange(m_waitingVoice, QString());
        emit progressChanged();
        if (!voice.isEmpty() && model(voice))
            emit ready(voice);
        return;
    }
    const Pack pack = m_queue.first();
    m_currentTitle = pack.title;
    m_currentBytes = 0;
    emit progressChanged();
    if (QFile::exists(archivePath(pack)))
        verifyAndUnpack(pack, archivePath(pack));
    else
        download(pack);
}

void VoicePacks::download(const Pack &pack) {
    if (!isValidPackDir(pack.dir) || !isAllowedDownloadUrl(pack.url, m_customManifest)) {
        fail(tr("Refused to download %1 from an untrusted source.").arg(pack.title));
        return;
    }
    const qint64 maxBytes =
        (pack.size > 0) ? (pack.size + downloadSizeSlackBytes) : downloadFallbackMaxBytes;
    QDir().mkpath(QFileInfo(archivePath(pack)).absolutePath());
    delete m_part;
    m_part = new QFile(archivePath(pack) + QStringLiteral(".part"), this);
    if (!m_part->open(QIODevice::ReadWrite)) {
        fail(tr("Couldn't save the download of %1 in %2.").arg(pack.title, m_directory));
        return;
    }
    // What came before is kept (unless already oversized), and the rest asked for.
    qint64 had = m_part->size();
    if (had > maxBytes) {
        m_part->resize(0);
        had = 0;
    }
    m_part->seek(had);
    QNetworkRequest request(pack.url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(downloadTimeoutMs);
    if (had > 0)
        request.setRawHeader("Range", "bytes=" + QByteArray::number(had) + '-');
    QNetworkReply *reply = m_network->get(request);
    m_download = reply;
    const quint64 gen = m_generation;
    auto started = std::make_shared<bool>(false);
    auto writeFailed = std::make_shared<bool>(false);
    auto abortOversized = [this, reply, pack, writeFailed] {
        *writeFailed = true;
        if (m_download == reply)
            m_download = nullptr;
        const QString partName = m_part ? m_part->fileName() : QString();
        if (m_part)
            m_part->close();
        if (!partName.isEmpty())
            QFile::remove(partName);
        reply->abort();
        fail(tr("The download of %1 exceeded its expected size.").arg(pack.title));
    };
    connect(reply, &QNetworkReply::readyRead, this,
            [this, reply, pack, had, maxBytes, gen, started, writeFailed, abortOversized] {
        if (gen != m_generation || reply != m_download || !m_part || !m_part->isOpen() || *writeFailed)
            return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status >= 400)
            return;
        if (!*started) {
            *started = true;
            // A server that ignores the range sends it all again.
            if (had > 0 && status == 200) {
                m_part->resize(0);
                m_part->seek(0);
            }
            const QVariant contentLenVar = reply->header(QNetworkRequest::ContentLengthHeader);
            if (contentLenVar.isValid()) {
                const qint64 contentLen = contentLenVar.toLongLong();
                if (contentLen > 0 && m_part->pos() + contentLen > maxBytes) {
                    abortOversized();
                    return;
                }
            }
        }
        const QByteArray chunk = reply->readAll();
        if (m_part->pos() + chunk.size() > maxBytes) {
            abortOversized();
            return;
        }
        if (!chunk.isEmpty() && m_part->write(chunk) != chunk.size()) {
            *writeFailed = true;
            if (m_download == reply)
                m_download = nullptr;
            m_part->close();
            reply->abort();
            fail(tr("Couldn't write %1: %2").arg(pack.title, m_part->errorString()));
            return;
        }
        m_currentBytes = m_part->pos();
        emit progressChanged();
    });
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, pack, had, maxBytes, gen, started, writeFailed, abortOversized] {
        reply->deleteLater();
        if (gen != m_generation || reply != m_download)
            return;
        m_download = nullptr;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (!*writeFailed && status < 400 && reply->bytesAvailable() > 0 && m_part && m_part->isOpen()) {
            if (!*started) {
                *started = true;
                if (had > 0 && status == 200) {
                    m_part->resize(0);
                    m_part->seek(0);
                }
            }
            const QByteArray chunk = reply->readAll();
            if (m_part->pos() + chunk.size() > maxBytes) {
                abortOversized();
                return;
            }
            if (!chunk.isEmpty() && m_part->write(chunk) != chunk.size()) {
                *writeFailed = true;
                m_part->close();
                fail(tr("Couldn't write %1: %2").arg(pack.title, m_part->errorString()));
                return;
            }
        }
        const qint64 partSize = m_part ? m_part->size() : 0;
        const QString partName = m_part ? m_part->fileName() : QString();
        if (m_part)
            m_part->close();
        if (*writeFailed || reply->error() == QNetworkReply::OperationCanceledError)
            return;
        if (partSize > maxBytes) {
            QFile::remove(partName);
            fail(tr("The download of %1 exceeded its expected size.").arg(pack.title));
            return;
        }
        if (status == 416 && partSize < pack.size) {
            QFile::remove(partName);
            fail(tr("The download of %1 couldn't be resumed. Try again.").arg(pack.title));
            return;
        }
        const bool complete = (status == 416 && partSize >= pack.size) ||
                              (reply->error() == QNetworkReply::NoError && status < 400 && partSize >= pack.size);
        if (!complete) {
            fail(tr("The download of %1 stopped: %2. It will pick up where it left off.")
                     .arg(pack.title, reply->errorString()));
            return;
        }
        const QString archive = archivePath(pack);
        QFile::remove(archive);
        if (!QFile::rename(partName, archive)) {
            fail(tr("Couldn't move the download of %1 into place.").arg(pack.title));
            return;
        }
        verifyAndUnpack(pack, archive);
    });
}

void VoicePacks::verifyAndUnpack(const Pack &pack, const QString &archive) {
    if (!isValidPackDir(pack.dir) || !isAllowedDownloadUrl(pack.url, m_customManifest)) {
        QFile::remove(archive);
        fail(tr("Refused to unpack %1 due to an invalid package descriptor.").arg(pack.title));
        return;
    }
    m_unpacking = true;
    m_currentBytes = pack.size;
    emit progressChanged();
    const quint64 gen = m_generation;
    {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        ++m_activeTasks;
    }
    Clothbound::startPoolTask(
        QThreadPool::globalInstance(),
        [this, self = QPointer<VoicePacks>(this), cancelled = m_cancelled, pack, archive, gen]() mutable {
            BackgroundTaskGuard scope{this, self};
            if (cancelled->load(std::memory_order_acquire))
                return;
            QFile file(archive);
            QCryptographicHash hash(QCryptographicHash::Sha256);
            if (file.open(QIODevice::ReadOnly)) {
                char buf[65536];
                while (!cancelled->load(std::memory_order_acquire)) {
                    const qint64 n = file.read(buf, sizeof(buf));
                    if (n <= 0)
                        break;
                    hash.addData(QByteArrayView(buf, qsizetype(n)));
                }
            }
            if (cancelled->load(std::memory_order_acquire))
                return;
            QByteArray digest = hash.result().toHex();
            Clothbound::invokeQueued(
                this,
                [this, self = std::move(self), pack = std::move(pack), archive = std::move(archive),
                 digest = std::move(digest), gen] {
                    if (!self || gen != m_generation)
                        return;
                    if (digest != pack.sha256) {
                        m_unpacking = false;
                        QFile::remove(archive);
                        fail(tr("The download of %1 didn't match its checksum, so it was set aside. Try again.")
                                 .arg(pack.title));
                        return;
                    }
                    // Unpacked into a unique per-attempt staging directory inside m_directory so
                    // cancel() + fast retry can never delete a live retry's extraction dir.
                    auto staging = std::make_shared<QTemporaryDir>(
                        QDir(m_directory).filePath(QStringLiteral(".unpack-") + pack.dir + QStringLiteral("-XXXXXX")));
                    if (!staging->isValid()) {
                        m_unpacking = false;
                        fail(tr("%1 couldn't be unpacked: couldn't create staging directory.").arg(pack.title));
                        return;
                    }
                    staging->setAutoRemove(false);
                    const QString aside = staging->path();
                    m_activeStaging = staging;
                    m_dirStamp = readDirStamp();

                    auto *tar = new QProcess(this);
                    m_tar = tar;
                    auto handled = std::make_shared<bool>(false);
                    connect(tar, &QProcess::errorOccurred, this,
                            [this, tar, pack, aside, staging, gen, handled](QProcess::ProcessError error) {
                                if (error != QProcess::FailedToStart || *handled)
                                    return;
                                *handled = true;
                                if (m_tar == tar)
                                    m_tar = nullptr;
                                m_dyingTars.removeAll(tar);
                                if (m_activeStaging == staging)
                                    m_activeStaging.reset();
                                tar->deleteLater();
                                scheduleTrashRemoval(aside);
                                if (gen != m_generation)
                                    return;
                                m_unpacking = false;
                                fail(tr("%1 couldn't be unpacked: tar couldn't be started.").arg(pack.title));
                            });
                    connect(tar, &QProcess::finished, this,
                            [this, tar, pack, archive, aside, staging, gen, handled](int code,
                                                                                     QProcess::ExitStatus status) {
                                if (*handled)
                                    return;
                                *handled = true;
                                if (m_tar == tar)
                                    m_tar = nullptr;
                                m_dyingTars.removeAll(tar);
                                if (m_activeStaging == staging)
                                    m_activeStaging.reset();
                                tar->deleteLater();
                                if (gen != m_generation) {
                                    scheduleTrashRemoval(aside);
                                    return;
                                }
                                m_unpacking = false;
                                const QString extracted = QDir(aside).filePath(pack.dir);
                                const QString target = QDir(m_directory).filePath(pack.dir);
                                if (code != 0 || status != QProcess::NormalExit || !QFileInfo::exists(extracted)) {
                                    scheduleTrashRemoval(aside);
                                    fail(tr("%1 couldn't be unpacked: %2")
                                             .arg(pack.title,
                                                  QString::fromLocal8Bit(tar->readAllStandardError()).trimmed()));
                                    return;
                                }
                                if (!verifyExtractedTreeSafe(extracted)) {
                                    scheduleTrashRemoval(aside);
                                    QFile::remove(archive);
                                    fail(tr("%1 contained an unsafe link and was rejected.").arg(pack.title));
                                    return;
                                }
                                // Write the sentinel before swapping into place so target is never half-installed.
                                QFile marker(extracted + QLatin1Char('/') + installedMarker);
                                const QByteArray markerData = pack.id.toUtf8() + ' ' + pack.sha256 + '\n';
                                if (!marker.open(QIODevice::WriteOnly) || marker.write(markerData) != markerData.size()) {
                                    marker.close();
                                    scheduleTrashRemoval(aside);
                                    fail(tr("Couldn't finish installing %1.").arg(pack.title));
                                    return;
                                }
                                marker.close();
                                QFile::remove(extracted + QLatin1Char('/') + legacyInstalledMarker);

                                QString backup;
                                if (QFileInfo::exists(target)) {
                                    emit aboutToRemove(pack.id);
                                    backup = QDir(m_directory)
                                                 .filePath(QStringLiteral(".backup-%1-%2-%3")
                                                               .arg(pack.dir)
                                                               .arg(QCoreApplication::applicationPid())
                                                               .arg(++m_trashSeq));
                                    if (!QDir().rename(target, backup)) {
                                        scheduleTrashRemoval(aside);
                                        fail(tr("%1 couldn't be moved into place.").arg(pack.title));
                                        return;
                                    }
                                }
                                if (!QDir().rename(extracted, target)) {
                                    if (!backup.isEmpty())
                                        QDir().rename(backup, target);
                                    m_dirStamp = readDirStamp();
                                    scheduleTrashRemoval(aside);
                                    fail(tr("%1 couldn't be moved into place.").arg(pack.title));
                                    return;
                                }
                                m_installedPacks.insert(pack.id);
                                m_dirStamp = readDirStamp();
                                if (!backup.isEmpty())
                                    scheduleTrashRemoval(backup);
                                scheduleTrashRemoval(aside);
                                QFile::remove(archive);
                                m_packMegabytes.insert(pack.id, pack.size / (1024.0 * 1024.0));
                                recomputeMegabytes();
                                measureInstalledAsync();
                                m_doneBytes += pack.size;
                                m_currentBytes = 0;
                                if (!m_queue.isEmpty())
                                    m_queue.removeFirst();
                                emit changed();
                                next();
                            });
                    tar->start(QStringLiteral("tar"),
                               {QStringLiteral("--force-local"), QStringLiteral("--no-same-owner"),
                                QStringLiteral("--no-same-permissions"), QStringLiteral("-xjf"), archive,
                                QStringLiteral("-C"), aside, QStringLiteral("--")});
                });
        });
}

void VoicePacks::fail(const QString &message) {
    m_queue.clear();
    m_waitingVoice.clear();
    m_currentTitle.clear();
    m_unpacking = false;
    m_batchBytes = 0;
    m_doneBytes = 0;
    m_currentBytes = 0;
    m_problem = message;
    emit changed();
    emit progressChanged();
    emit failed(message);
}

void VoicePacks::cancel() {
    Q_ASSERT(QThread::currentThread() == thread());
    ++m_generation;
    m_queue.clear();
    m_waitingVoice.clear();
    m_currentTitle.clear();
    m_unpacking = false;
    m_batchBytes = 0;
    m_doneBytes = 0;
    m_currentBytes = 0;
    if (m_download)
        m_download->abort();  // what came is kept, for next time
    m_download = nullptr;
    if (m_part) {
        m_part->close();
        delete m_part;
        m_part = nullptr;
    }
    if (m_tar) {
        m_dyingTars.append(m_tar);
        m_tar->kill();
        m_tar = nullptr;
    }
    emit progressChanged();
}

void VoicePacks::remove(const QString &packId) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (busy())
        return;
    const auto found = pack(packId);
    if (!found || !isValidPackDir(found->dir))
        return;
    const QString target = QDir(m_directory).filePath(found->dir);
    // Only ever inside Clothbound's own folder.
    if (!QFileInfo(target).canonicalFilePath().startsWith(QFileInfo(m_directory).canonicalFilePath() + '/'))
        return;
    emit aboutToRemove(packId);
    m_installedPacks.remove(packId);
    m_packMegabytes.remove(packId);
    recomputeMegabytes();
    const QString trashDir = QDir(m_directory)
                                 .filePath(QStringLiteral(".trash-%1-%2-%3")
                                               .arg(found->dir)
                                               .arg(QCoreApplication::applicationPid())
                                               .arg(++m_trashSeq));
    if (QDir().rename(target, trashDir)) {
        scheduleTrashRemoval(trashDir);
    } else {
        scheduleTrashRemoval(target);
    }
    m_dirStamp = readDirStamp();
    const QString archive = archivePath(*found);
    QFile::remove(archive);
    QFile::remove(archive + QStringLiteral(".part"));
    emit changed();
}

QVariantList VoicePacks::installedPacks() const {
    Q_ASSERT(QThread::currentThread() == thread());
    syncInstalledIfDirChanged();
    QVariantList result;
    QList<Pack> all;
    if (!m_engine.url.isEmpty())
        all.append(m_engine);
    for (const Pack &pack : std::as_const(m_packs))
        all.append(pack);
    std::stable_sort(all.begin(), all.end(), [](const Pack &a, const Pack &b) {
        auto rank = [](const QString &k) {
            return k == QLatin1String("engine") ? 0 : k == QLatin1String("kokoro") ? 1 : k == QLatin1String("pocket") ? 2 : 3;
        };
        if (rank(a.kind) != rank(b.kind))
            return rank(a.kind) < rank(b.kind);
        return a.title.localeAwareCompare(b.title) < 0;
    });
    for (const Pack &pack : std::as_const(all))
        if (!pack.url.isEmpty() && isInstalledCached(pack.id))
            result.append(QVariantMap{{"id", pack.id},
                                      {"kind", pack.kind},
                                      {"title", pack.title},
                                      {"megabytes", m_packMegabytes.value(pack.id, pack.size / (1024.0 * 1024.0))},
                                      {"license", pack.license},
                                      {"voiceCount", voiceCountForPack(pack.id)}});
    return result;
}

QVariantList VoicePacks::catalogPacks() const {
    Q_ASSERT(QThread::currentThread() == thread());
    syncInstalledIfDirChanged();
    QVariantList result;
    const bool engineHere = isInstalledCached(m_engine.id);
    const qint64 engineExtra = engineHere ? 0 : m_engine.size;
    QList<Pack> featured;
    for (const Pack &pack : std::as_const(m_packs))
        if (pack.kind == QLatin1String("kokoro") || pack.kind == QLatin1String("pocket"))
            featured.append(pack);
    std::stable_sort(featured.begin(), featured.end(), [](const Pack &a, const Pack &b) {
        return a.kind == QLatin1String("kokoro") && b.kind != QLatin1String("kokoro");
    });
    for (const Pack &pack : std::as_const(featured)) {
        const bool packHere = isInstalledCached(pack.id);
        const bool installed = engineHere && packHere;
        QSet<QString> langs;
        int voices = 0;
        for (const Voice &v : m_voices) {
            if (v.pack != pack.id)
                continue;
            ++voices;
            langs.insert(baseOf(v.language));
        }
        result.append(QVariantMap{{"id", pack.id},
                                  {"kind", pack.kind},
                                  {"title", pack.title},
                                  {"installed", installed},
                                  {"packInstalled", packHere},
                                  {"bytes", installed ? 0 : (packHere ? 0 : pack.size) + engineExtra},
                                  {"license", pack.license},
                                  {"voiceCount", voices},
                                  {"languageCount", int(langs.size())}});
    }
    return result;
}

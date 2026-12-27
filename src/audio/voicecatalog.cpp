#include "audio/voicecatalog.h"

#include "ai/aiservices.h"
#include "ai/openaicompatprovider.h"
#include "audio/audiocache.h"
#include "audio/responsespeech.h"
#include "reader/reader.h"
#include "audio/speech.h"
#include "audio/speechplayer.h"
#include "formats/audiopcm.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QMap>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSqlQuery>
#include <QThread>
#include <algorithm>
#include <memory>

namespace {
constexpr int sampleRate = 24000;
constexpr double estimatedCastCost = 0.005;
constexpr double estimatedDesignCost = 0.03;

// The kept list is Clothbound's own record of the voices, whatever provider
// they came from.
QJsonObject toJson(const Ai::Voice &voice) {
    QJsonObject json{{"id", voice.id},           {"name", voice.name},         {"description", voice.description},
                     {"language", voice.language}, {"accent", voice.accent},   {"gender", voice.gender},
                     {"pitch", voice.pitch},     {"persona", voice.persona}, {"designed", voice.designed},
                     {"prompt", voice.prompt}};
    if (!voice.provider.isEmpty())
        json.insert(QStringLiteral("provider"), voice.provider);
    if (!voice.baseVoice.isEmpty())
        json.insert(QStringLiteral("baseVoice"), voice.baseVoice);
    if (!voice.instructions.isEmpty())
        json.insert(QStringLiteral("instructions"), voice.instructions);
    if (voice.expires.isValid())
        json.insert("expires", voice.expires.toString(Qt::ISODate));
    return json;
}

Ai::Voice fromJson(const QJsonObject &json, const QString &fallbackProvider = {}) {
    Ai::Voice voice;
    voice.id = json.value("id").toString();
    voice.name = json.value("name").toString();
    voice.description = json.value("description").toString();
    voice.language = json.value("language").toString();
    voice.accent = json.value("accent").toString();
    voice.gender = json.value("gender").toString();
    voice.pitch = json.value("pitch").toString();
    voice.persona = json.value("persona").toString();
    voice.provider = json.value(QStringLiteral("provider")).toString();
    if (voice.provider.isEmpty())
        voice.provider = !fallbackProvider.isEmpty() ? fallbackProvider : AiServices::cloudProviderIdForVoice(voice.id);
    voice.baseVoice = json.value(QStringLiteral("baseVoice")).toString();
    voice.instructions = json.value(QStringLiteral("instructions")).toString();
    voice.designed = json.value("designed").toBool();
    voice.prompt = json.value("prompt").toString();
    voice.expires = QDateTime::fromString(json.value("expires").toString(), Qt::ISODate);
    return voice;
}

bool isCloudMultilingualVoice(const Ai::Voice &voice) {
    return !voice.designed &&
           (voice.provider == QLatin1String("openai") || voice.provider == QLatin1String("elevenlabs") ||
            AiServices::isOpenAiVoice(voice.id) || AiServices::isElevenLabsVoice(voice.id));
}
bool isNarrator(const Ai::Voice &voice) { return voice.persona.startsWith(QStringLiteral("Storyteller")); }
bool isClassic(const Ai::Voice &voice) {
    return !voice.designed && (isCloudMultilingualVoice(voice) || !voice.id.contains('-'));
}
QString baseOf(const QString &language) { return language.section('-', 0, 0).section('_', 0, 0).toLower(); }
QString regionOf(const QString &language) {
    const QString norm = QString(language).replace('_', '-');
    return norm.section('-', 1, 1).toUpper();
}
}

VoiceCatalog::VoiceCatalog(AiServices *ai, AudioCache *cache, Reader *reader, const QString &databaseConnection,
                           const QString &cacheFile, QObject *parent)
    : QObject(parent), m_ai(ai), m_cache(cache), m_reader(reader), m_connection(databaseConnection),
      m_cacheFile(cacheFile), m_player(new SpeechPlayer(sampleRate, this)) {
    if (m_reader)
        connect(m_reader, &Reader::bookChanged, this, &VoiceCatalog::resetCasting);
    connect(m_player, &SpeechPlayer::position, this, [this] {
        if (m_previewBuffering) {
            m_previewBuffering = false;
            emit previewChanged();
        }
    });
    connect(m_player, &SpeechPlayer::drained, this, [this] {
        AudioFocus::instance().release(this, AudioFocus::Kind::Preview);
        if (m_previewing.isEmpty())
            return;
        m_previewing.clear();
        m_previewBuffering = false;
        emit previewChanged();
    });
    connect(m_player, &SpeechPlayer::sinkError, this, [this](const QString &message) {
        stopPreview();
        setProblem(message);
    });
    m_lastActiveProvider = activeProviderId();
    if (m_ai) {
        connect(m_ai, &AiServices::changed, this, [this] {
            const QString nextProv = activeProviderId();
            if (nextProv == m_lastActiveProvider)
                return;
            m_lastActiveProvider = nextProv;
            if (m_refreshReply && m_loadingProvider != nextProv) {
                QPointer<Ai::Reply> obsolete = m_refreshReply;
                m_refreshReply = nullptr;
                m_loading = false;
                m_loadingProvider.clear();
                obsolete->abort();
            }
            m_problem.clear();
            emit changed();
            if (m_ai->canSpeakWithProvider(nextProv) && !m_providerFetched.value(nextProv).isValid())
                refresh(false, nextProv);
        });
    }
    migrateSchema();
    load();
}

VoiceCatalog::~VoiceCatalog() {
    AudioFocus::instance().release(this, AudioFocus::Kind::Preview);
    if (m_refreshReply)
        m_refreshReply->abort();
    if (m_studioReply)
        m_studioReply->abort();
    if (m_previewReply)
        m_previewReply->abort();
    if (m_castingReply)
        m_castingReply->abort();
    const auto forgets = std::exchange(m_forgetReplies, {});
    for (const QPointer<Ai::Reply> &reply : forgets)
        if (reply)
            reply->abort();
}

QString VoiceCatalog::castingPrompt() {
    QFile file(QStringLiteral(":/prompts/casting.md"));
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

QString VoiceCatalog::activeProviderId() const {
    const QString prov = m_ai ? m_ai->cloudVoiceProvider().trimmed().toLower() : QString();
    return prov.isEmpty() ? QStringLiteral("gemini") : prov;
}

const QList<Ai::Voice> &VoiceCatalog::activeVoices() const {
    static const QList<Ai::Voice> kEmpty;
    const auto it = m_providerVoices.constFind(activeProviderId());
    return it != m_providerVoices.cend() ? it.value() : kEmpty;
}

void VoiceCatalog::syncDefaultProviderVoice(const QString &providerId) const {
    if (!m_ai || providerId != QLatin1String("elevenlabs"))
        return;
    const auto it = m_providerVoices.constFind(providerId);
    if (it == m_providerVoices.cend())
        return;
    for (const Ai::Voice &v : it.value()) {
        if (!v.designed && !v.id.isEmpty()) {
            m_ai->setDefaultVoiceForProvider(providerId, v.id);
            return;
        }
    }
}

void VoiceCatalog::migrateSchema() {
    if (m_connection.isEmpty())
        return;
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    if (!db.isOpen())
        return;
    QSqlQuery q(db);
    q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS designed_voices (id TEXT PRIMARY KEY, name TEXT NOT NULL,"
                          " description TEXT NOT NULL, gender TEXT NOT NULL, language TEXT NOT NULL,"
                          " book_id INTEGER, made_at INTEGER NOT NULL)"));
    QSet<QString> columns;
    if (q.exec(QStringLiteral("PRAGMA table_info(designed_voices)"))) {
        while (q.next())
            columns.insert(q.value(1).toString().toLower());
    }
    if (!columns.contains(QStringLiteral("provider")))
        q.exec(QStringLiteral("ALTER TABLE designed_voices ADD COLUMN provider TEXT NOT NULL DEFAULT 'gemini'"));
    if (!columns.contains(QStringLiteral("base_voice")))
        q.exec(QStringLiteral("ALTER TABLE designed_voices ADD COLUMN base_voice TEXT NOT NULL DEFAULT ''"));
    if (!columns.contains(QStringLiteral("instructions")))
        q.exec(QStringLiteral("ALTER TABLE designed_voices ADD COLUMN instructions TEXT NOT NULL DEFAULT ''"));
}

void VoiceCatalog::hydrateDesignedVoices() {
    if (m_connection.isEmpty())
        return;
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    if (!db.isOpen())
        return;
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("SELECT id, name, description, gender, language, provider, base_voice, instructions"
                               " FROM designed_voices ORDER BY made_at DESC"))) {
        return;
    }
    OpenAiCompatProvider *oai =
        m_ai ? qobject_cast<OpenAiCompatProvider *>(m_ai->cloudProviderById(QStringLiteral("openai"))) : nullptr;
    while (q.next()) {
        const QString id = q.value(0).toString().trimmed();
        if (id.isEmpty())
            continue;
        const QString name = q.value(1).toString();
        const QString desc = q.value(2).toString();
        const QString gender = q.value(3).toString();
        const QString language = q.value(4).toString();
        QString provider = q.value(5).toString().trimmed().toLower();
        if (provider.isEmpty() || AiServices::isOpenAiVoice(id) || AiServices::isElevenLabsVoice(id))
            provider = AiServices::cloudProviderIdForVoice(id);
        const QString baseVoice = q.value(6).toString();
        const QString instructions = q.value(7).toString();

        if (provider == QLatin1String("openai") && id.startsWith(QLatin1String("openai:designed:"))) {
            if (oai)
                oai->registerDesignedPersona(id, baseVoice, instructions);
            QList<Ai::Voice> &list = m_providerVoices[QStringLiteral("openai")];
            auto existingIt = std::find_if(list.begin(), list.end(),
                                           [&id](const Ai::Voice &v) { return v.id == id; });
            if (existingIt != list.end()) {
                existingIt->designed = true;
                existingIt->provider = QStringLiteral("openai");
                if (!baseVoice.isEmpty())
                    existingIt->baseVoice = baseVoice;
                if (!instructions.isEmpty())
                    existingIt->instructions = instructions;
            } else {
                Ai::Voice v;
                v.id = id;
                v.name = name.isEmpty() ? id : name;
                v.description = desc;
                v.prompt = desc;
                v.gender = gender;
                v.language = language.isEmpty() ? QStringLiteral("en-US") : language;
                v.provider = QStringLiteral("openai");
                v.persona = QStringLiteral("Storyteller");
                v.baseVoice = baseVoice;
                v.instructions = instructions;
                v.designed = true;
                list.append(std::move(v));
            }
        }
    }
}

void VoiceCatalog::load() {
    m_providerVoices.clear();
    m_providerFetched.clear();
    QFile file(m_cacheFile);
    if (file.open(QIODevice::ReadOnly)) {
        const QJsonObject json = QJsonDocument::fromJson(file.readAll()).object();
        if (json.value(QStringLiteral("v")).toInt() == 2 && json.value(QStringLiteral("providers")).isObject()) {
            const QJsonObject providers = json.value(QStringLiteral("providers")).toObject();
            for (auto it = providers.constBegin(); it != providers.constEnd(); ++it) {
                const QString provId = it.key().trimmed().toLower();
                const QJsonObject entry = it.value().toObject();
                QList<Ai::Voice> list;
                for (const auto &value : entry.value(QStringLiteral("voices")).toArray())
                    list.append(fromJson(value.toObject(), provId));
                const QDateTime fetched = QDateTime::fromString(entry.value(QStringLiteral("fetched")).toString(),
                                                                Qt::ISODate);
                m_providerVoices.insert(provId, std::move(list));
                if (fetched.isValid())
                    m_providerFetched.insert(provId, fetched);
                syncDefaultProviderVoice(provId);
            }
        } else {
            // Transparent v1 -> v2 migration into the "gemini" provider bucket.
            QList<Ai::Voice> voices;
            for (const auto &value : json.value("voices").toArray())
                voices.append(fromJson(value.toObject(), QStringLiteral("gemini")));
            const QDateTime fetched = QDateTime::fromString(json.value("fetched").toString(), Qt::ISODate);
            if (!voices.isEmpty() || fetched.isValid()) {
                m_providerVoices.insert(QStringLiteral("gemini"), std::move(voices));
                if (fetched.isValid())
                    m_providerFetched.insert(QStringLiteral("gemini"), fetched);
            }
        }
    }
    hydrateDesignedVoices();
    emit changed();
}

void VoiceCatalog::save() const {
    if (m_cacheFile.isEmpty())
        return;
    QDir().mkpath(QFileInfo(m_cacheFile).absolutePath());
    QJsonObject providers;
    QSet<QString> keys;
    for (auto it = m_providerVoices.cbegin(); it != m_providerVoices.cend(); ++it)
        keys.insert(it.key());
    for (auto it = m_providerFetched.cbegin(); it != m_providerFetched.cend(); ++it)
        keys.insert(it.key());
    for (const QString &provId : std::as_const(keys)) {
        QJsonArray voices;
        for (const Ai::Voice &voice : m_providerVoices.value(provId))
            voices.append(toJson(voice));
        QJsonObject entry{{QStringLiteral("voices"), voices}};
        const QDateTime fetched = m_providerFetched.value(provId);
        if (fetched.isValid())
            entry.insert(QStringLiteral("fetched"), fetched.toString(Qt::ISODate));
        providers.insert(provId, entry);
    }
    QSaveFile file(m_cacheFile);
    if (file.open(QIODevice::WriteOnly)) {
        file.write(QJsonDocument(QJsonObject{{QStringLiteral("v"), 2}, {QStringLiteral("providers"), providers}})
                       .toJson(QJsonDocument::Compact));
        file.commit();
    }
}

void VoiceCatalog::setVoices(const QList<Ai::Voice> &voices) {
    setVoicesForProvider(activeProviderId(), voices);
}

void VoiceCatalog::setVoicesForProvider(const QString &providerId, const QList<Ai::Voice> &voices) {
    Q_ASSERT(QThread::currentThread() == thread());
    const QString normId = providerId.trimmed().toLower().isEmpty() ? activeProviderId()
                                                                    : providerId.trimmed().toLower();
    QList<Ai::Voice> tagged = voices;
    for (Ai::Voice &v : tagged) {
        if (v.provider.isEmpty())
            v.provider = normId;
    }
    m_providerVoices.insert(normId, std::move(tagged));
    if (!m_providerFetched.value(normId).isValid() && !voices.isEmpty())
        m_providerFetched.insert(normId, QDateTime::currentDateTime());
    syncDefaultProviderVoice(normId);
    emit changed();
}

void VoiceCatalog::setProblem(const QString &problem) {
    if (problem == m_problem)
        return;
    m_problem = problem;
    emit changed();
}

void VoiceCatalog::refresh(bool force, const QString &providerId) {
    Q_ASSERT(QThread::currentThread() == thread());
    const QString target = providerId.trimmed().isEmpty() ? activeProviderId() : providerId.trimmed().toLower();
    if (m_loading && m_loadingProvider == target)
        return;
    const QList<Ai::Voice> existing = m_providerVoices.value(target);
    const QDateTime fetched = m_providerFetched.value(target);
    if (!force && !existing.isEmpty() && fetched.isValid() &&
        fetched.secsTo(QDateTime::currentDateTime()) < 24 * 3600)
        return;
    Ai::SpeechSynthesizer *synth = m_ai ? m_ai->speechForProvider(target) : nullptr;
    if (!synth && m_ai && !m_ai->cloudProviderById(target) && target == activeProviderId())
        synth = m_ai->speech();
    if (!synth) {
        setProblem(m_ai ? m_ai->describeForProvider(target, int(Ai::Error::NoKey)) : QString());
        return;
    }
    if (m_refreshReply)
        m_refreshReply->abort();
    m_loading = true;
    m_loadingProvider = target;
    setProblem({});
    emit changed();
    Ai::Reply *reply = synth->listVoices({});
    connect(reply, &Ai::Reply::finished, reply, &QObject::deleteLater);
    m_refreshReply = reply;
    connect(reply, &Ai::Reply::finished, this, [this, reply, target] {
        if (reply != m_refreshReply)
            return;
        m_refreshReply = nullptr;
        m_loading = false;
        m_loadingProvider.clear();
        if (reply->error()) {
            if (reply->error().kind != Ai::Error::Cancelled)
                setProblem(m_ai ? m_ai->describeForProvider(target, int(reply->error().kind), reply->error().message)
                                : reply->error().message);
            emit changed();
            return;
        }
        QList<Ai::Voice> incoming = reply->voices();
        for (Ai::Voice &v : incoming) {
            if (v.provider.isEmpty())
                v.provider = target;
        }
        if (target == QLatin1String("openai")) {
            // Preserve locally persisted OpenAI designed personas across catalog refreshes.
            for (const Ai::Voice &prev : m_providerVoices.value(target)) {
                if (prev.designed) {
                    const bool dup = std::any_of(incoming.cbegin(), incoming.cend(),
                                                 [&](const Ai::Voice &v) { return v.id == prev.id; });
                    if (!dup)
                        incoming.prepend(prev);
                }
            }
        }
        m_providerFetched.insert(target, QDateTime::currentDateTime());
        m_providerVoices.insert(target, std::move(incoming));
        syncDefaultProviderVoice(target);
        save();
        emit changed();
    });
}

QVariantMap VoiceCatalog::toMap(const Ai::Voice &voice) {
    static const QRegularExpression role(QStringLiteral("\\(([^)]+)\\)"));
    static const QRegularExpression age(QStringLiteral("^(\\d+)-year-old"));
    static const QRegularExpression sentenceSplit(QStringLiteral("(?<=\\.)\\s+"));
    QVariantMap map;
    map["id"] = voice.id;
    map["name"] = voice.name.isEmpty() ? voice.id : voice.name;
    // The library numbers its voices within each accent ("Storyteller 1"),
    // so the accent is what tells them apart.
    map["title"] = !voice.designed && !isClassic(voice) && !voice.accent.isEmpty() ? voice.accent : map["name"];
    map["description"] = voice.description;
    const bool studio = voice.id.startsWith(QLatin1String("studio:"));
    const QString provider = !voice.provider.isEmpty()
                                 ? voice.provider
                                 : (studio ? QStringLiteral("studio") : AiServices::cloudProviderIdForVoice(voice.id));
    map[QStringLiteral("provider")] = provider;
    map[QStringLiteral("providerName")] =
        studio ? tr("Studio") : AiServices::displayNameForProvider(provider);
    map[QStringLiteral("baseVoice")] = voice.baseVoice;
    map[QStringLiteral("instructions")] = voice.instructions;
    const bool isGeminiClassic = isClassic(voice) && !studio && !isCloudMultilingualVoice(voice);
    const QString trait = isGeminiClassic ? Speech::classicGeminiTrait(voice.id) : QString();
    QString accent = voice.accent;
    if (accent.isEmpty())
        accent = trait;
    else if (!trait.isEmpty() && !accent.contains(trait, Qt::CaseInsensitive))
        accent += QStringLiteral(", ") + trait.toLower();
    map["language"] = voice.language;
    map["accent"] = accent;
    map["gender"] = voice.gender;
    map["pitch"] = voice.pitch;
    map["persona"] = voice.persona;
    map["role"] = role.match(voice.persona).captured(1);
    map["kind"] = studio ? QStringLiteral("studio")
                : voice.designed ? QStringLiteral("designed")
                : isClassic(voice) ? QStringLiteral("classic")
                : QStringLiteral("library");
    map["narrator"] = isNarrator(voice);
    map["age"] = age.match(voice.description).captured(1).toInt();
    map["prompt"] = voice.prompt;
    map["expires"] = voice.expires;
    // What the voice is like, without the age, place and accent shown beside it.
    QString summary = voice.designed ? voice.prompt : voice.description;
    if (!voice.designed && !studio) {
        // The catalog sets a scene for each voice ("Currently in a
        // bookstore.") and suggests uses for it ("Recommended for onboarding
        // screens"), which say nothing about how it sounds.
        QStringList sentences = summary.split(sentenceSplit, Qt::SkipEmptyParts);
        sentences.removeIf([&](const QString &sentence) {
            return age.match(sentence).hasMatch() || sentence.startsWith(QStringLiteral("Speaks with")) ||
                   sentence.startsWith(QStringLiteral("Currently")) || sentence.startsWith(QStringLiteral("Recommended"));
        });
        summary = sentences.join(' ');
    }
    const QString simplified = summary.simplified();
    map["summary"] = simplified;
    map["note"] = studio ? simplified
                : voice.designed ? simplified
                : (!simplified.isEmpty() ? simplified : tr("Moods change with the scene"));
    map["suggested"] = false;
    return map;
}

QVariantList VoiceCatalog::suggestions(const QString &language) const {
    const QList<Ai::Voice> &voices = activeVoices();
    QString base = baseOf(language);
    if (base.isEmpty())
        base = baseOf(QLocale::system().bcp47Name());
    // Narrators who speak the language, by region; within a region, the
    // ones made to tell stories first.
    QMap<QString, QList<const Ai::Voice *>> regions;
    for (const Ai::Voice &voice : voices)
        if (!voice.designed && !isClassic(voice) && isNarrator(voice) && !base.isEmpty() && baseOf(voice.language) == base)
            regions[regionOf(voice.language)].append(&voice);
    for (auto &regionVoices : regions)
        std::stable_sort(regionVoices.begin(), regionVoices.end(), [](const Ai::Voice *a, const Ai::Voice *b) {
            return a->name.startsWith(QStringLiteral("Storyteller")) && !b->name.startsWith(QStringLiteral("Storyteller"));
        });
    // A sampling of accents: the book's region, then the reader's own, then
    // the regions with the most narrators, one voice from each in turn.
    QStringList order = regions.keys();
    std::stable_sort(order.begin(), order.end(),
                     [&regions](const QString &a, const QString &b) { return regions[a].size() > regions[b].size(); });
    for (const QString &preferred : {QLocale::territoryToCode(QLocale::system().territory()), regionOf(language)})
        if (order.removeOne(preferred))
            order.prepend(preferred);
    QVariantList result;
    for (int round = 0; result.size() < 12; ++round) {
        bool any = false;
        for (const QString &region : std::as_const(order))
            if (round < regions[region].size() && result.size() < 12) {
                QVariantMap entry = toMap(*regions[region][round]);
                if (result.size() < 2)
                    entry[QStringLiteral("suggested")] = true;
                result.append(entry);
                any = true;
            }
        if (!any)
            break;
    }
    int suggestedCount = int(qMin<qsizetype>(2, result.size()));
    for (const Ai::Voice &voice : voices)
        if (isClassic(voice) && isNarrator(voice)) {
            QVariantMap entry = toMap(voice);
            const QString prov = entry.value(QStringLiteral("provider")).toString();
            if (suggestedCount < 2 && providerSupportsLanguage(prov, language)) {
                entry[QStringLiteral("suggested")] = true;
                ++suggestedCount;
            }
            result.append(entry);
        }
    return result;
}

bool VoiceCatalog::providerSupportsLanguage(const QString &providerId, const QString &language) const {
    const QString norm = providerId.trimmed().toLower();
    if (norm == QLatin1String("openai"))
        return OpenAiCompatProvider::supportsSpeechLanguage(language);
    return true;
}

QVariantList VoiceCatalog::classicVoices() const {
    QVariantList out;
    for (const Ai::Voice &voice : activeVoices())
        if (isClassic(voice))
            out.append(toMap(voice));
    return out;
}

QVariantList VoiceCatalog::castPoolForProvider(const QString &providerId) const {
    const QString normId = providerId.trimmed().toLower();
    QList<Ai::Voice> voices = m_providerVoices.value(normId);
    if (voices.isEmpty() && normId == QLatin1String("openai")) {
        voices = OpenAiCompatProvider::builtinOpenAiVoices();
    } else if (voices.isEmpty() && normId == QLatin1String("gemini") && m_ai &&
               !m_ai->cloudProviderById(QStringLiteral("gemini"))) {
        voices = activeVoices();
    }
    QVariantList out;
    for (const Ai::Voice &voice : voices) {
        if (voice.designed)
            continue;
        if (normId == QLatin1String("gemini") && !isClassic(voice))
            continue;
        out.append(toMap(voice));
    }
    return out;
}

QVariantList VoiceCatalog::designedVoices() const {
    QList<const Ai::Voice *> designed;
    for (const Ai::Voice &voice : activeVoices())
        if (voice.designed)
            designed.append(&voice);
    std::stable_sort(designed.begin(), designed.end(),
                     [](const Ai::Voice *a, const Ai::Voice *b) { return a->expires > b->expires; });
    QVariantList result;
    for (const Ai::Voice *voice : designed)
        result.append(toMap(*voice));
    return result;
}

QVariantList VoiceCatalog::search(const QString &text, const QString &language, int limit) const {
    const QStringList words = text.toLower().split(' ', Qt::SkipEmptyParts);
    const QString base = baseOf(language);
    QList<const Ai::Voice *> found;
    for (const Ai::Voice &voice : activeVoices()) {
        // The classic & multilingual voices speak every language.
        if (!base.isEmpty() && !voice.designed && !isClassic(voice) && baseOf(voice.language) != base)
            continue;
        const QString haystack = QStringList{voice.id, voice.name, voice.accent, voice.persona, voice.description,
                                             voice.language, voice.gender, voice.pitch, voice.prompt}
                                     .join(' ')
                                     .toLower();
        if (std::all_of(words.begin(), words.end(), [&haystack](const QString &word) { return haystack.contains(word); }))
            found.append(&voice);
    }
    std::stable_sort(found.begin(), found.end(),
                     [](const Ai::Voice *a, const Ai::Voice *b) { return isNarrator(*a) && !isNarrator(*b); });
    QVariantList result;
    for (const Ai::Voice *voice : found.mid(0, limit))
        result.append(toMap(*voice));
    return result;
}

QVariantMap VoiceCatalog::voice(const QString &id) const {
    for (const Ai::Voice &voice : activeVoices())
        if (voice.id == id)
            return toMap(voice);
    const QString active = activeProviderId();
    for (auto it = m_providerVoices.cbegin(); it != m_providerVoices.cend(); ++it) {
        if (it.key() == active)
            continue;
        for (const Ai::Voice &voice : it.value())
            if (voice.id == id)
                return toMap(voice);
    }
    for (const Ai::Voice &voice : m_studioVoices)
        if (voice.id == id)
            return toMap(voice);
    return {};
}

QVariantList VoiceCatalog::studioVoices() const {
    QVariantList out;
    for (int i = 0; i < m_studioVoices.size(); ++i) {
        QVariantMap entry = toMap(m_studioVoices[i]);
        if (i == 0)
            entry[QStringLiteral("suggested")] = true;
        out.append(entry);
    }
    return out;
}

void VoiceCatalog::loadStudioVoices() {
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_studioReply) {
        m_studioReply->abort();
        m_studioReply = nullptr;
    }
    Ai::SpeechSynthesizer *studio = m_ai->speechFor(QStringLiteral("studio:"));
    if (!studio) {
        m_studioVoices.clear();
        emit studioChanged();
        return;
    }
    const bool supportsStyle = studio->supportsStyle();
    const QString modelName = m_ai->localSpeechModel();
    Ai::Reply *reply = studio->listVoices(QString());
    connect(reply, &Ai::Reply::finished, reply, &QObject::deleteLater);
    m_studioReply = reply;
    connect(reply, &Ai::Reply::finished, this, [this, reply, supportsStyle, modelName] {
        if (reply != m_studioReply)
            return;
        m_studioReply = nullptr;
        m_studioVoices.clear();
        if (reply->error()) {
            if (reply->error().kind != Ai::Error::Cancelled)
                setProblem(m_ai->describe(int(reply->error().kind), reply->error().message));
            emit studioChanged();
            return;
        }
        setProblem({});
        for (Ai::Voice voice : reply->voices()) {
            voice.id = QStringLiteral("studio:") + voice.id;
            if (voice.accent.isEmpty())
                voice.accent = modelName;
            if (voice.description.isEmpty())
                voice.description = supportsStyle ? tr("On your server · follows styles") : tr("On your server");
            m_studioVoices.append(voice);
        }
        emit studioChanged();
    });
}

int VoiceCatalog::startPreview(const QString &voiceId) {
    Q_ASSERT(QThread::currentThread() == thread());
    stopPreview();
    AudioFocus::instance().claim(this, AudioFocus::Kind::Preview, [this] { stopPreview(); });
    m_previewing = voiceId;
    m_previewBuffering = true;
    emit previewChanged();
    const int track = ++m_previewTrack;
    m_player->clear();
    m_player->addTrack(track);
    m_player->play();
    return track;
}

void VoiceCatalog::synthesizePreview(int track, const QString &voiceId, const QString &words, const QString &key) {
    Ai::SpeechSynthesizer *speaker = m_ai->speechFor(voiceId);
    if (!speaker) {
        stopPreview();
        setProblem(AiServices::isBuiltinVoice(voiceId) ? tr("This built-in voice isn't downloaded yet.")
                   : AiServices::isStudioVoice(voiceId) ? tr("This Studio voice needs its model server running.")
                   : m_ai->describeFor(m_ai->providerFor(voiceId), int(Ai::Error::NoKey)));
        return;
    }
    const bool local = AiServices::isOnThisComputer(voiceId);
    const double cost = local ? 0.0 : m_ai->listeningCostFor(voiceId, qMax(0.1, words.size() / 900.0), false, false);
    if (!local && !m_ai->fitsBudget(cost)) {
        stopPreview();
        setProblem(m_ai->describe(int(Ai::Error::Budget)));
        return;
    }
    Ai::SpeechRequest request;
    request.feature = QStringLiteral("voice preview");
    request.text = words;
    request.voice = voiceId;
    request.stream = true;
    Ai::Reply *reply = speaker->synthesize(request);
    connect(reply, &Ai::Reply::finished, reply, &QObject::deleteLater);
    m_ai->track(reply, false, cost);
    m_previewReply = reply;
    auto pcm = std::make_shared<QByteArray>();
    auto resampler = std::make_shared<StreamResampler>();
    connect(reply, &Ai::Reply::audioReceived, this, [this, reply, track, pcm, resampler](const QByteArray &rawChunk) {
        if (track != m_previewTrack)
            return;
        const int srcRate = reply->sampleRate();
        QByteArray chunk = rawChunk;
        if (srcRate > 0 && srcRate != sampleRate) {
            if (resampler->srcRate() != srcRate || resampler->dstRate() != sampleRate)
                resampler->reset(srcRate, sampleRate);
            chunk = resampler->processPcm16(rawChunk);
        }
        if (chunk.isEmpty())
            return;
        *pcm += chunk;
        m_player->appendAudio(track, chunk);
    });
    connect(reply, &Ai::Reply::finished, this, [this, reply, track, pcm, resampler, key, voiceId] {
        if (track != m_previewTrack)
            return;
        const QByteArray tail = resampler->flushPcm16();
        if (!tail.isEmpty()) {
            *pcm += tail;
            m_player->appendAudio(track, tail);
        }
        m_player->finishTrack(track);
        if (reply->error()) {
            if (reply->error().kind != Ai::Error::Cancelled)
                setProblem(m_ai->describeFor(m_ai->providerFor(voiceId), int(reply->error().kind),
                                             reply->error().message));
            return;
        }
        if (!pcm->isEmpty())
            m_cache->store(key, *pcm, sampleRate);
    });
}

void VoiceCatalog::preview(const QString &voiceId, const QString &text) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (voiceId.isEmpty())
        return;
    if (!m_ai->canSpeakWith(voiceId)) {
        setProblem(AiServices::isBuiltinVoice(voiceId) ? tr("This built-in voice isn't downloaded yet.")
                   : AiServices::isStudioVoice(voiceId) ? tr("This Studio voice needs its model server running.")
                   : m_ai->describeFor(m_ai->providerFor(voiceId), int(Ai::Error::NoKey)));
        return;
    }
    QString words = Speech::speakable(text).simplified();
    if (words.isEmpty())
        words = tr("This is how the book will sound when read aloud.");
    Ai::SpeechSynthesizer *speaker = m_ai->speechFor(voiceId);
    Ai::Provider *provider = m_ai->providerFor(voiceId);
    if (!speaker || !provider) {
        setProblem(m_ai->describeFor(m_ai->providerFor(voiceId), int(Ai::Error::NoKey)));
        return;
    }
    setProblem({});
    const int track = startPreview(voiceId);
    const QString model = speaker->speechModelName(false);
    const QString key = AudioCache::keyFor(provider->id(), model, voiceId, {}, words);
    const QString file = m_cache->lookup(key);
    if (!file.isEmpty()) {
        m_cache->decode(file, sampleRate, this, [this, track, voiceId, words, key](const QByteArray &pcm, bool ok) {
            if (track != m_previewTrack)
                return;
            if (!ok) {
                m_cache->remove(key);
                synthesizePreview(track, voiceId, words, key);
                return;
            }
            m_player->appendAudio(track, pcm);
            m_player->finishTrack(track);
        });
        return;
    }
    synthesizePreview(track, voiceId, words, key);
}

void VoiceCatalog::stopPreview() {
    Q_ASSERT(QThread::currentThread() == thread());
    AudioFocus::instance().release(this, AudioFocus::Kind::Preview);
    ++m_previewTrack;
    if (m_previewReply)
        m_previewReply->abort();
    m_player->pause();
    m_player->clear();
    if (!m_previewing.isEmpty() || m_previewBuffering) {
        m_previewing.clear();
        m_previewBuffering = false;
        emit previewChanged();
    }
}

QVariantList VoiceCatalog::designPreviews() const {
    QVariantList out;
    out.reserve(m_designPreviews.size());
    for (int i = 0; i < m_designPreviews.size(); ++i) {
        const Ai::VoicePreview &p = m_designPreviews[i];
        out.append(QVariantMap{
            {QStringLiteral("index"), i},
            {QStringLiteral("generatedVoiceId"), p.generatedVoiceId},
            {QStringLiteral("durationSecs"), p.durationSecs},
            {QStringLiteral("label"), tr("Preview %1").arg(i + 1)},
        });
    }
    return out;
}

void VoiceCatalog::setCasting(const QString &state, const QString &problem) {
    m_casting = state;
    m_castingProblem = problem;
    emit castingChanged();
}

void VoiceCatalog::resetCasting() {
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_castingReply)
        m_castingReply->abort();
    stopPreview();
    m_proposal.clear();
    m_designed.clear();
    m_proposed.clear();
    m_castSampleText.clear();
    m_designPreviews.clear();
    m_selectedDesignPreview = -1;
    m_pendingDesign = {};
    m_pendingDesignProvider.clear();
    m_sample.clear();
    setCasting({});
}

void VoiceCatalog::cast(const QString &passage) {
    Q_ASSERT(QThread::currentThread() == thread());
    const QString voiceProv = activeProviderId();
    Ai::TextModel *model = m_ai->textFor(QStringLiteral("casting"));
    Ai::Provider *provider = m_ai->textProviderFor(QStringLiteral("casting"));
    Ai::VoiceDesigner *designer = m_ai->voiceDesignerFor(voiceProv);
    if (!designer && !m_ai->cloudProviderById(voiceProv))
        designer = m_ai->voiceDesigner();
    if (!designer) {
        setCasting(QStringLiteral("failed"), m_ai->describeForProvider(voiceProv, int(Ai::Error::NoKey)));
        return;
    }
    if (!model) {
        setCasting(QStringLiteral("failed"), m_ai->describe(int(Ai::Error::NoKey)));
        return;
    }
    if (provider && !provider->isLocal() && !m_ai->fitsBudget(estimatedCastCost)) {
        setCasting(QStringLiteral("failed"), m_ai->describe(int(Ai::Error::Budget)));
        return;
    }
    if (m_castingReply)
        m_castingReply->abort();
    m_castSampleText = Speech::speakable(passage).simplified().left(500);
    Ai::TextRequest request;
    request.feature = QStringLiteral("casting");
    request.effort = QStringLiteral("low");
    request.system = castingPrompt();
    QString message = QStringLiteral("Title: %1\nAuthor: %2\nLanguage: %3\n")
                          .arg(m_reader->title(), m_reader->author(), m_reader->language());
    if (!m_proposed.isEmpty())
        message += QStringLiteral("\nEarlier proposals, to differ from:\n- ") + m_proposed.join(QStringLiteral("\n- ")) + '\n';
    message += QStringLiteral("\nA passage from the book:\n\n") + passage.left(4000);
    request.messages = {{true, message}};
    request.schema = QJsonObject{
        {"type", "object"},
        {"properties", QJsonObject{{"name", QJsonObject{{"type", "string"}}},
                                   {"description", QJsonObject{{"type", "string"}}},
                                   {"gender", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"male", "female"}}}},
                                   {"language", QJsonObject{{"type", "string"}}}}},
        {"required", QJsonArray{"name", "description", "gender", "language"}},
    };
    setCasting(QStringLiteral("thinking"));
    Ai::Reply *reply = model->generate(request);
    connect(reply, &Ai::Reply::finished, reply, &QObject::deleteLater);
    m_ai->track(reply, false, estimatedCastCost);
    m_castingReply = reply;
    connect(reply, &Ai::Reply::finished, this, [this, reply] {
        if (reply != m_castingReply)
            return;
        if (reply->error()) {
            if (reply->error().kind != Ai::Error::Cancelled)
                setCasting(QStringLiteral("failed"), m_ai->describe(int(reply->error().kind), reply->error().message));
            return;
        }
        const QJsonObject json = reply->result().isEmpty()
                                     ? QJsonDocument::fromJson(reply->text().toUtf8()).object()
                                     : reply->result();
        QVariantMap proposal{{"name", json.value("name").toString().simplified().left(60)},
                             {"description", json.value("description").toString().simplified()},
                             {"gender", json.value("gender").toString()},
                             {"language", json.value("language").toString().simplified()}};
        if (proposal["description"].toString().isEmpty()) {
            setCasting(QStringLiteral("failed"), tr("No narrator came back. Try again."));
            return;
        }
        m_proposed.append(proposal["description"].toString());
        m_proposal = proposal;
        setCasting(QStringLiteral("proposed"));
    });
}

void VoiceCatalog::design(const QVariantMap &proposal) {
    Q_ASSERT(QThread::currentThread() == thread());
    const QString voiceProv = activeProviderId();
    Ai::VoiceDesigner *designer = m_ai->voiceDesignerFor(voiceProv);
    if (!designer && !m_ai->cloudProviderById(voiceProv))
        designer = m_ai->voiceDesigner();
    if (!designer) {
        setCasting(QStringLiteral("failed"), m_ai->describeForProvider(voiceProv, int(Ai::Error::NoKey)));
        return;
    }
    if (!m_ai->fitsBudget(estimatedDesignCost)) {
        setCasting(QStringLiteral("failed"), m_ai->describe(int(Ai::Error::Budget)));
        return;
    }
    Ai::VoiceDesign design;
    design.name = proposal.value("name").toString().simplified();
    design.description = proposal.value("description").toString().simplified();
    design.gender = proposal.value("gender").toString().trimmed().toLower();
    if (design.gender != QLatin1String("male") && design.gender != QLatin1String("female"))
        design.gender.clear();
    design.language = proposal.value("language").toString().trimmed();
    design.sampleText = proposal.value(QStringLiteral("sampleText")).toString().simplified();
    if (design.sampleText.isEmpty())
        design.sampleText = m_castSampleText;
    design.baseVoice = proposal.value(QStringLiteral("baseVoice")).toString().trimmed();
    if (design.description.isEmpty())
        return;
    if (design.name.isEmpty())
        design.name = tr("Narrator");
    if (m_castingReply)
        m_castingReply->abort();
    stopPreview();
    m_designPreviews.clear();
    m_selectedDesignPreview = -1;
    m_pendingDesign = design;
    m_pendingDesignProvider = voiceProv;
    m_proposal = QVariantMap{{"name", design.name},
                             {"description", design.description},
                             {"gender", design.gender},
                             {"language", design.language}};
    setCasting(QStringLiteral("designing"));
    Ai::Reply *reply = designer->design(design);
    connect(reply, &Ai::Reply::finished, reply, &QObject::deleteLater);
    m_ai->track(reply, false, estimatedDesignCost);
    m_castingReply = reply;
    const bool supportsPreview = designer->supportsPreviewSelection();
    connect(reply, &Ai::Reply::finished, this, [this, reply, design, voiceProv, supportsPreview] {
        if (reply != m_castingReply)
            return;
        if (reply->error()) {
            if (reply->error().kind != Ai::Error::Cancelled) {
                setCasting(QStringLiteral("failed"),
                           m_ai->describeForProvider(voiceProv, int(reply->error().kind), reply->error().message));
            }
            return;
        }
        const QList<Ai::VoicePreview> previews = reply->previews();
        if (supportsPreview && !previews.isEmpty()) {
            m_designPreviews = previews;
            m_selectedDesignPreview = 0;
            m_sample = previews.first().pcm;
            m_sampleRate = previews.first().sampleRate;
            setCasting(QStringLiteral("previewing"));
            previewDesignOption(0);
            return;
        }
        const Ai::Voice voice = reply->voices().value(0);
        if (voice.id.isEmpty()) {
            setCasting(QStringLiteral("failed"), tr("No voice came back from the server. Try again."));
            return;
        }
        Ai::Voice kept = voice;
        kept.designed = true;
        if (kept.provider.isEmpty())
            kept.provider = voiceProv;
        if (kept.prompt.isEmpty())
            kept.prompt = design.description;
        if (kept.name.isEmpty())
            kept.name = design.name;
        m_providerVoices[kept.provider].prepend(kept);
        save();
        emit changed();
        remember(kept, design);
        m_sample = reply->audio();
        m_sampleRate = reply->sampleRate();
        m_designed = toMap(kept);
        setCasting(QStringLiteral("designed"));
        playSample();
    });
}

void VoiceCatalog::previewDesignOption(int index) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (index < 0 || index >= m_designPreviews.size())
        return;
    m_selectedDesignPreview = index;
    const Ai::VoicePreview &opt = m_designPreviews[index];
    m_sample = opt.pcm;
    m_sampleRate = opt.sampleRate;
    emit castingChanged();
    if (m_sample.isEmpty())
        return;
    const int track = startPreview(QStringLiteral("design-preview:%1").arg(index));
    QByteArray pcm = m_sample;
    if (m_sampleRate > 0 && m_sampleRate != sampleRate)
        pcm = AudioPcm::resamplePcm16(m_sample, m_sampleRate, sampleRate);
    m_player->appendAudio(track, pcm);
    m_player->finishTrack(track);
}

void VoiceCatalog::acceptDesignPreview(int index) {
    Q_ASSERT(QThread::currentThread() == thread());
    const int chosenIdx = (index < 0) ? (m_selectedDesignPreview >= 0 ? m_selectedDesignPreview : 0) : index;
    if (chosenIdx < 0 || chosenIdx >= m_designPreviews.size())
        return;
    const QString targetProv = m_pendingDesignProvider.isEmpty() ? activeProviderId() : m_pendingDesignProvider;
    Ai::VoiceDesigner *designer = m_ai ? m_ai->voiceDesignerFor(targetProv) : nullptr;
    if (!designer) {
        setCasting(QStringLiteral("failed"), m_ai ? m_ai->describeForProvider(targetProv, int(Ai::Error::NoKey))
                                                  : QString());
        return;
    }
    m_selectedDesignPreview = chosenIdx;
    const Ai::VoicePreview chosen = m_designPreviews[chosenIdx];
    const Ai::VoiceDesign design = m_pendingDesign;
    if (m_castingReply)
        m_castingReply->abort();
    stopPreview();
    setCasting(QStringLiteral("saving"));
    Ai::Reply *reply = designer->savePreview(design, chosen.generatedVoiceId);
    if (!reply) {
        setCasting(QStringLiteral("failed"), tr("This provider doesn't support saving voice previews."));
        return;
    }
    connect(reply, &Ai::Reply::finished, reply, &QObject::deleteLater);
    m_ai->track(reply);
    m_castingReply = reply;
    connect(reply, &Ai::Reply::finished, this, [this, reply, design, chosen, targetProv] {
        if (reply != m_castingReply)
            return;
        const Ai::Voice voice = reply->voices().value(0);
        if (reply->error() || voice.id.isEmpty()) {
            if (reply->error().kind != Ai::Error::Cancelled) {
                const QString message =
                    reply->error()
                        ? m_ai->describeForProvider(targetProv, int(reply->error().kind), reply->error().message)
                        : tr("No voice came back from the server. Try again.");
                setCasting(QStringLiteral("failed"), message);
            }
            return;
        }
        Ai::Voice kept = voice;
        kept.designed = true;
        if (kept.provider.isEmpty())
            kept.provider = targetProv;
        if (kept.prompt.isEmpty())
            kept.prompt = design.description;
        if (kept.name.isEmpty())
            kept.name = design.name;
        m_providerVoices[kept.provider].prepend(kept);
        save();
        emit changed();
        remember(kept, design);
        m_sample = chosen.pcm;
        m_sampleRate = chosen.sampleRate;
        m_designPreviews.clear();
        m_selectedDesignPreview = -1;
        m_designed = toMap(kept);
        setCasting(QStringLiteral("designed"));
    });
}

void VoiceCatalog::forget(const QString &voiceId) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (voiceId.isEmpty())
        return;
    const QString voiceProv = AiServices::cloudProviderIdForVoice(voiceId);
    Ai::VoiceDesigner *designer = m_ai ? m_ai->voiceDesignerFor(voiceProv) : nullptr;
    if (!designer && m_ai && voiceProv == QLatin1String("gemini") && !m_ai->cloudProviderById(QStringLiteral("gemini")))
        designer = m_ai->voiceDesigner();
    if (!designer)
        return;
    if (m_previewing == voiceId)
        stopPreview();
    Ai::Reply *reply = designer->forget(voiceId);
    connect(reply, &Ai::Reply::finished, reply, &QObject::deleteLater);
    m_forgetReplies.removeAll(nullptr);
    m_forgetReplies.append(reply);
    connect(reply, &Ai::Reply::finished, this, [this, reply, voiceId, voiceProv] {
        m_forgetReplies.removeAll(reply);
        if (reply->error() && reply->error().kind == Ai::Error::Cancelled)
            return;
        // Gone already is as good as deleted.
        if (reply->error() && reply->error().kind != Ai::Error::NotFound) {
            setProblem(m_ai->describeForProvider(voiceProv, int(reply->error().kind), reply->error().message));
            return;
        }
        for (auto it = m_providerVoices.begin(); it != m_providerVoices.end(); ++it)
            it->removeIf([&voiceId](const Ai::Voice &voice) { return voice.id == voiceId; });
        save();
        QSqlQuery query(QSqlDatabase::database(m_connection));
        query.prepare(QStringLiteral("DELETE FROM designed_voices WHERE id = ?"));
        query.addBindValue(voiceId);
        query.exec();
        if (m_designed.value("id").toString() == voiceId)
            resetCasting();
        emit changed();
    });
}

void VoiceCatalog::remember(const Ai::Voice &voice, const Ai::VoiceDesign &design) {
    const QString provider =
        !voice.provider.isEmpty() ? voice.provider : AiServices::cloudProviderIdForVoice(voice.id);
    QSqlQuery query(QSqlDatabase::database(m_connection));
    query.prepare(QStringLiteral(
        "INSERT OR REPLACE INTO designed_voices (id, name, description, gender, language,"
        " book_id, made_at, provider, base_voice, instructions) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    query.addBindValue(voice.id);
    query.addBindValue(design.name.isEmpty() ? voice.name : design.name);
    query.addBindValue(design.description.isEmpty() ? voice.prompt : design.description);
    query.addBindValue(design.gender.isEmpty() ? voice.gender : design.gender);
    query.addBindValue(design.language.isEmpty() ? voice.language : design.language);
    query.addBindValue(m_reader ? m_reader->bookId() : 0);
    query.addBindValue(QDateTime::currentSecsSinceEpoch());
    query.addBindValue(provider.isEmpty() ? QStringLiteral("gemini") : provider);
    query.addBindValue(voice.baseVoice);
    query.addBindValue(voice.instructions);
    query.exec();
    if (provider == QLatin1String("openai") && m_ai) {
        if (auto *oai = qobject_cast<OpenAiCompatProvider *>(m_ai->cloudProviderById(QStringLiteral("openai"))))
            oai->registerDesignedPersona(voice.id, voice.baseVoice, voice.instructions);
    }
}

void VoiceCatalog::revise() {
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_proposal.isEmpty())
        return;
    stopPreview();
    m_designPreviews.clear();
    m_selectedDesignPreview = -1;
    setCasting(QStringLiteral("proposed"));
}

void VoiceCatalog::playSample() {
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_casting == QLatin1String("previewing") && m_selectedDesignPreview >= 0 &&
        m_selectedDesignPreview < m_designPreviews.size()) {
        previewDesignOption(m_selectedDesignPreview);
        return;
    }
    if (m_sample.isEmpty() || m_designed.isEmpty())
        return;
    const int track = startPreview(m_designed.value("id").toString());
    QByteArray pcm = m_sample;
    if (m_sampleRate > 0 && m_sampleRate != sampleRate)
        pcm = AudioPcm::resamplePcm16(m_sample, m_sampleRate, sampleRate);
    m_player->appendAudio(track, pcm);
    m_player->finishTrack(track);
}

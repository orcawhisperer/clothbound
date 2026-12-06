#include "ai/aiservices.h"

#include "ai/anthropicprovider.h"
#include "ai/elevenlabsprovider.h"
#include "ai/keystore.h"
#include "ai/localmodels.h"
#include "ai/openaicompatprovider.h"

#include <QFutureWatcher>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>
#include <cmath>

namespace {

QSettings settings() {
    return QSettings(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/settings.ini"),
                     QSettings::IniFormat);
}

QString defaultModelFor(Ai::Provider *provider) {
    if (!provider)
        return {};
    if (auto *oa = qobject_cast<OpenAiCompatProvider *>(provider))
        return oa->defaultTextModel();
    if (auto *an = qobject_cast<AnthropicProvider *>(provider))
        return an->defaultTextModel();
    if (Ai::TextModel *tm = provider->text())
        return tm->textModelName(false);
    return {};
}

QString currentModelFor(Ai::Provider *provider) {
    if (!provider)
        return {};
    if (Ai::TextModel *tm = provider->text())
        return tm->textModelName(false);
    return {};
}

QString maskKeyString(const QString &key) {
    const QString trimmed = key.trimmed();
    if (trimmed.isEmpty())
        return {};
    if (trimmed.size() < 12)
        return QStringLiteral("••••••••");
    return trimmed.left(4) + QStringLiteral("••••") + trimmed.right(4);
}

void applyEnvScopeHeaders(Ai::Provider *provider, bool fromEnvironment) {
    if (!provider)
        return;
    if (auto *oa = qobject_cast<OpenAiCompatProvider *>(provider)) {
        if (oa->preset() == OpenAiCompatProvider::Preset::OpenAi) {
            if (fromEnvironment) {
                oa->setOrganization(QString::fromUtf8(qgetenv("OPENAI_ORGANIZATION")));
                oa->setProject(QString::fromUtf8(qgetenv("OPENAI_PROJECT")));
            } else {
                oa->setOrganization({});
                oa->setProject({});
            }
        }
    } else if (auto *an = qobject_cast<AnthropicProvider *>(provider)) {
        an->setWorkspaceId(fromEnvironment ? QString::fromUtf8(qgetenv("ANTHROPIC_WORKSPACE_ID")) : QString());
    }
}

QString sanitizeProviderDetail(const QString &raw) {
    QString clean = raw.simplified();
    if (clean.isEmpty())
        return {};
    // Defensively scrub any leaked API key tokens before surfacing upstream text.
    static const QRegularExpression keyToken(
        QStringLiteral("\\b(?:sk-[A-Za-z0-9_-]{8,}|AIza[0-9A-Za-z_-]{10,}|xi-[A-Za-z0-9_-]{8,})\\b"));
    clean.replace(keyToken, QStringLiteral("[redacted]"));
    // Skip generic boilerplate that adds no diagnostic value over our copy.
    static const QRegularExpression genericHttp(QStringLiteral("^\\S+\\s+answered\\s+\\d{3}\\.?$"),
                                                QRegularExpression::CaseInsensitiveOption);
    if (genericHttp.match(clean).hasMatch())
        return {};
    if (clean.size() > 220)
        clean = clean.left(217).trimmed() + QStringLiteral("…");
    return clean;
}

}  // namespace

QString AiServices::envVarForProvider(const QString &providerId) {
    const QString id = providerId.trimmed().toLower();
    if (id == QLatin1String("gemini"))
        return QStringLiteral("GEMINI_API_KEY");
    if (id == QLatin1String("openai"))
        return QStringLiteral("OPENAI_API_KEY");
    if (id == QLatin1String("anthropic"))
        return QStringLiteral("ANTHROPIC_API_KEY");
    if (id == QLatin1String("openrouter"))
        return QStringLiteral("OPENROUTER_API_KEY");
    if (id == QLatin1String("elevenlabs"))
        return QStringLiteral("ELEVENLABS_API_KEY");
    return {};
}

QString AiServices::consoleUrlForProvider(const QString &providerId) {
    const QString id = providerId.trimmed().toLower();
    if (id == QLatin1String("gemini"))
        return QStringLiteral("https://aistudio.google.com/apikey");
    if (id == QLatin1String("openai"))
        return QStringLiteral("https://platform.openai.com/api-keys");
    if (id == QLatin1String("anthropic"))
        return QStringLiteral("https://console.anthropic.com/settings/keys");
    if (id == QLatin1String("openrouter"))
        return QStringLiteral("https://openrouter.ai/keys");
    if (id == QLatin1String("elevenlabs"))
        return QStringLiteral("https://elevenlabs.io/app/developers/api-keys");
    return {};
}

QString AiServices::displayNameForProvider(const QString &providerId, const Ai::Provider *provider) {
    const QString id = providerId.trimmed().toLower();
    if (id == QLatin1String("gemini"))
        return QStringLiteral("Gemini");
    if (id == QLatin1String("openai"))
        return QStringLiteral("OpenAI");
    if (id == QLatin1String("anthropic"))
        return QStringLiteral("Anthropic");
    if (id == QLatin1String("openrouter"))
        return QStringLiteral("OpenRouter");
    if (id == QLatin1String("elevenlabs"))
        return QStringLiteral("ElevenLabs");
    return provider ? provider->name() : providerId;
}

QString AiServices::cloudProviderIdForVoice(const QString &voice) {
    const QString trimmed = voice.trimmed();
    if (trimmed.isEmpty() || isOnThisComputer(trimmed))
        return {};
    if (isOpenAiVoice(trimmed))
        return QStringLiteral("openai");
    if (isElevenLabsVoice(trimmed))
        return QStringLiteral("elevenlabs");
    if (OpenAiCompatProvider::isBuiltinOpenAiVoiceName(trimmed))
        return QStringLiteral("openai");
    return QStringLiteral("gemini");
}

AiServices::AiServices(Ai::Provider *provider, KeyStore *keys, const QString &databaseConnection, QObject *parent)
    : QObject(parent), m_provider(provider), m_keys(keys), m_ledger(databaseConnection) {
    if (!databaseConnection.isEmpty())
        m_ledger.migrate();
    QSettings s = settings();
    m_budget = qMax(0.0, s.value(QStringLiteral("ai/budget"), 10.0).toDouble());
    Q_ASSERT(m_budget >= 0.0 && std::isfinite(m_budget));
    m_unlimitedBudget = s.value(QStringLiteral("ai/unlimitedBudget"), false).toBool();
    m_preset = s.value(QStringLiteral("ai/preset")).toString();
    m_localAllowLan = s.value(QStringLiteral("local/allowLan"), false).toBool();
    m_savedCloudProvider = s.value(QStringLiteral("ai/cloudProvider")).toString().trimmed().toLower();
    m_explicitCloudProvider = !m_savedCloudProvider.isEmpty();
    m_savedCloudVoiceProvider = s.value(QStringLiteral("ai/cloudVoiceProvider")).toString().trimmed().toLower();
    m_explicitCloudVoiceProvider = !m_savedCloudVoiceProvider.isEmpty();
    m_savedCloudImageProvider = s.value(QStringLiteral("ai/cloudImageProvider")).toString().trimmed().toLower();
    if (m_savedCloudImageProvider != QLatin1String("openai") && m_savedCloudImageProvider != QLatin1String("gemini"))
        m_savedCloudImageProvider.clear();
    m_openAiImageModel = s.value(QStringLiteral("ai/openAiImageModel")).toString().trimmed();
    m_openAiImageQuality = s.value(QStringLiteral("ai/openAiImageQuality")).toString().trimmed();
    m_openAiImageComplexity = s.value(QStringLiteral("ai/openAiImageComplexity")).toString().trimmed();
    const QString savedElModel = s.value(QStringLiteral("ai/elevenLabsModel")).toString().trimmed();
    m_elevenLabsModel = (savedElModel == QLatin1String("eleven_v3"))
                            ? QStringLiteral("eleven_v3")
                            : QStringLiteral("eleven_multilingual_v2");
    s.beginGroup(QStringLiteral("ai/route"));
    for (const QString &feature : s.childKeys()) {
        const QString route = s.value(feature).toString();
        if (!route.isEmpty())
            m_overrides.insert(feature, route);
    }
    s.endGroup();

    if (provider) {
        const QString primaryId = provider->id().trimmed().toLower();
        m_cloudProviderId = primaryId;
        registerCloudProvider(primaryId, provider);
    }
}

AiServices::~AiServices() {
    for (auto it = m_cloudEntries.begin(); it != m_cloudEntries.end(); ++it) {
        ++it->keyGeneration;
        if (it->keyCheckReply) {
            it->keyCheckReply->disconnect(this);
            it->keyCheckReply->abort();
            it->keyCheckReply->deleteLater();
            it->keyCheckReply.clear();
        }
    }
    ++m_localTestGen;
    if (m_localTestReply) {
        m_localTestReply->disconnect(this);
        m_localTestReply->abort();
        m_localTestReply->deleteLater();
        m_localTestReply.clear();
    }
    if (m_finder)
        m_finder->disconnect(this);
}

AiServices::CloudEntry *AiServices::activeEntry() {
    auto it = m_cloudEntries.find(m_cloudProviderId);
    return it != m_cloudEntries.end() ? &it.value() : nullptr;
}

const AiServices::CloudEntry *AiServices::activeEntry() const {
    auto it = m_cloudEntries.constFind(m_cloudProviderId);
    return it != m_cloudEntries.cend() ? &it.value() : nullptr;
}

void AiServices::applyModelOverride(const CloudEntry &entry) {
    if (!entry.provider)
        return;
    if (auto *oa = qobject_cast<OpenAiCompatProvider *>(entry.provider)) {
        oa->setTextModel(entry.modelOverride);
        if (oa->preset() == OpenAiCompatProvider::Preset::OpenAi) {
            if (!m_openAiImageModel.isEmpty())
                oa->setImageModel(m_openAiImageModel);
            if (!m_openAiImageQuality.isEmpty())
                oa->setImageQuality(m_openAiImageQuality);
            if (!m_openAiImageComplexity.isEmpty())
                oa->setImageComplexity(m_openAiImageComplexity);
        }
    } else if (auto *an = qobject_cast<AnthropicProvider *>(entry.provider)) {
        an->setTextModel(entry.modelOverride);
    } else if (auto *el = qobject_cast<ElevenLabsProvider *>(entry.provider)) {
        el->setStandardModel(m_elevenLabsModel);
    }
}

void AiServices::syncCloudVoiceProvider() {
    auto isSpeechProvider = [this](const QString &id) -> bool {
        const auto it = m_cloudEntries.constFind(id);
        return it != m_cloudEntries.cend() && it->provider && it->provider->speech() != nullptr;
    };
    auto hasSpeechKey = [this](const QString &id) -> bool {
        const auto it = m_cloudEntries.constFind(id);
        return it != m_cloudEntries.cend() && it->provider && it->provider->speech() != nullptr &&
               it->provider->hasKey();
    };

    if (m_explicitCloudVoiceProvider && isSpeechProvider(m_savedCloudVoiceProvider)) {
        m_cloudVoiceProviderId = m_savedCloudVoiceProvider;
        return;
    }
    // Keep the currently selected voice provider if it already has a key.
    if (hasSpeechKey(m_cloudVoiceProviderId))
        return;

    // Prefer the active Text AI if it supports speech and has a key, then any keyed speech provider.
    if (hasSpeechKey(m_cloudProviderId)) {
        m_cloudVoiceProviderId = m_cloudProviderId;
        return;
    }
    for (const QString &cand : {QStringLiteral("elevenlabs"), QStringLiteral("openai"), QStringLiteral("gemini")}) {
        if (hasSpeechKey(cand)) {
            m_cloudVoiceProviderId = cand;
            return;
        }
    }
    for (const QString &cand : std::as_const(m_cloudOrder)) {
        if (hasSpeechKey(cand)) {
            m_cloudVoiceProviderId = cand;
            return;
        }
    }

    // No speech provider has a key yet: keep current valid speech provider or pick a sensible default.
    if (isSpeechProvider(m_cloudVoiceProviderId))
        return;
    if (isSpeechProvider(m_cloudProviderId)) {
        m_cloudVoiceProviderId = m_cloudProviderId;
        return;
    }
    for (const QString &cand : {QStringLiteral("gemini"), QStringLiteral("openai"), QStringLiteral("elevenlabs")}) {
        if (isSpeechProvider(cand)) {
            m_cloudVoiceProviderId = cand;
            return;
        }
    }
    for (const QString &cand : std::as_const(m_cloudOrder)) {
        if (isSpeechProvider(cand)) {
            m_cloudVoiceProviderId = cand;
            return;
        }
    }
}

void AiServices::registerCloudProvider(const QString &id, Ai::Provider *provider) {
    Q_ASSERT(QThread::currentThread() == thread());
    const QString normId = id.trimmed().toLower();
    if (normId.isEmpty() || !provider)
        return;
    if (m_cloudEntries.contains(normId) && m_cloudEntries.value(normId).provider == provider)
        return;

    CloudEntry entry;
    entry.id = normId;
    entry.provider = provider;

    QSettings s = settings();
    QString savedModel = s.value(QStringLiteral("ai/cloudModel/") + normId).toString().trimmed();
    savedModel.remove(QLatin1Char('\r'));
    savedModel.remove(QLatin1Char('\n'));
    entry.modelOverride = savedModel;
    applyModelOverride(entry);

    entry.preferKeyring = s.value(QStringLiteral("ai/preferKeyring/") + normId, false).toBool();

    // A key in the environment wins by default (so CLI/scripts/agents work cleanly),
    // unless the user explicitly saved a replacement key in the system keyring.
    const QString envVar = envVarForProvider(normId);
    const QByteArray envValue = envVar.isEmpty() ? QByteArray() : qgetenv(envVar.toLatin1().constData()).trimmed();
    if (entry.preferKeyring && m_keys && !m_asyncKeyLookup) {
        entry.savedKey = m_keys->load(normId).trimmed();
        if (!entry.savedKey.isEmpty()) {
            entry.activeKey = entry.savedKey;
            provider->setKey(entry.savedKey);
            entry.fromEnvironment = false;
        }
    }
    if (entry.activeKey.isEmpty() && !envValue.isEmpty()) {
        entry.activeKey = QString::fromUtf8(envValue).trimmed();
        provider->setKey(entry.activeKey);
        entry.fromEnvironment = true;
    } else if (entry.activeKey.isEmpty() && m_keys && !m_asyncKeyLookup) {
        entry.savedKey = m_keys->load(normId).trimmed();
        entry.activeKey = entry.savedKey;
        provider->setKey(entry.savedKey);
    }
    applyEnvScopeHeaders(provider, entry.fromEnvironment);
    entry.status = provider->hasKey() ? tr("Ready") : tr("No key yet");

    if (!m_cloudOrder.contains(normId))
        m_cloudOrder.append(normId);
    m_cloudEntries.insert(normId, entry);

    if (m_keys && m_asyncKeyLookup) {
        auto it = m_cloudEntries.find(normId);
        if (it != m_cloudEntries.end())
            startKeyLookup(it.value());
    }

    bool switched = false;
    if (!m_provider) {
        m_provider = provider;
        m_cloudProviderId = normId;
        switched = true;
    } else if (provider->text() != nullptr && m_explicitCloudProvider && m_savedCloudProvider == normId &&
               m_cloudProviderId != normId) {
        // Restore the user's explicitly persisted cloud Text AI provider choice.
        m_provider = provider;
        m_cloudProviderId = normId;
        switched = true;
    } else if (provider->text() != nullptr && !m_explicitCloudProvider && !m_provider->hasKey() &&
               entry.fromEnvironment && m_cloudProviderId != normId) {
        // Auto-surface a detected environment key when no saved provider is configured,
        // without persisting over future explicit user choices.
        m_provider = provider;
        m_cloudProviderId = normId;
        switched = true;
    }
    syncCloudVoiceProvider();

    if (switched)
        emit routingChanged();
    emit changed();
}

Ai::Provider *AiServices::cloudProviderById(const QString &id) const {
    const auto it = m_cloudEntries.constFind(id.trimmed().toLower());
    return it != m_cloudEntries.cend() ? it->provider : nullptr;
}

void AiServices::startKeyLookup(CloudEntry &entry) {
    if (!m_keys || !entry.provider || (entry.fromEnvironment && !entry.preferKeyring) || entry.keyChangedHere ||
        entry.lookupStarted)
        return;
    entry.lookupStarted = true;
    if (!entry.provider->hasKey())
        entry.status = tr("Looking in your keyring…");
    const QString id = entry.id;
    auto *watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, id] {
        watcher->deleteLater();
        auto it = m_cloudEntries.find(id);
        if (it == m_cloudEntries.end())
            return;
        CloudEntry &target = it.value();
        if (target.keyChangedHere || (target.fromEnvironment && !target.preferKeyring) || !target.provider)
            return;
        const QString keyringKey = watcher->result().trimmed();
        if (target.fromEnvironment && keyringKey.isEmpty())
            return;
        target.savedKey = keyringKey;
        target.activeKey = target.savedKey;
        target.fromEnvironment = false;
        target.provider->setKey(target.savedKey);
        applyEnvScopeHeaders(target.provider, false);
        target.status = target.provider->hasKey() ? tr("Ready") : tr("No key yet");
        bool switched = false;
        if (target.provider->text() != nullptr && !m_explicitCloudProvider &&
            (!m_provider || !m_provider->hasKey()) && target.provider->hasKey() && m_cloudProviderId != id) {
            m_provider = target.provider;
            m_cloudProviderId = id;
            switched = true;
        }
        syncCloudVoiceProvider();
        if (switched)
            emit routingChanged();
        emit changed();
    });
    watcher->setFuture(m_keys->loadLater(id));
}

void AiServices::lookUpKeyIn(KeyStore *keys) {
    Q_ASSERT(QThread::currentThread() == thread());
    m_keys = keys;
    m_asyncKeyLookup = (keys != nullptr);
    if (!keys)
        return;
    for (const QString &id : std::as_const(m_cloudOrder)) {
        auto it = m_cloudEntries.find(id);
        if (it != m_cloudEntries.end())
            startKeyLookup(it.value());
    }
}

void AiServices::setCloudProvider(const QString &id) {
    Q_ASSERT(QThread::currentThread() == thread());
    const QString target = id.trimmed().toLower();
    auto it = m_cloudEntries.find(target);
    if (it == m_cloudEntries.end() || !it->provider || !it->provider->text())
        return;
    if (target == m_cloudProviderId && m_explicitCloudProvider)
        return;
    m_cloudProviderId = target;
    m_provider = it->provider;
    m_savedCloudProvider = target;
    m_explicitCloudProvider = true;
    settings().setValue(QStringLiteral("ai/cloudProvider"), target);
    syncCloudVoiceProvider();
    emit routingChanged();
    emit changed();
}

QVariantList AiServices::cloudProviders() const {
    QVariantList list;
    list.reserve(m_cloudOrder.size());
    for (const QString &id : std::as_const(m_cloudOrder)) {
        const auto it = m_cloudEntries.constFind(id);
        if (it == m_cloudEntries.cend() || !it->provider || !it->provider->text())
            continue;
        const CloudEntry &entry = it.value();
        const bool keyPresent = entry.provider->hasKey();
        const bool isConnected = entry.connected || (keyPresent && !entry.checkFailed);
        list.append(QVariantMap{
            {QStringLiteral("id"), entry.id},
            {QStringLiteral("name"), displayNameForProvider(entry.id, entry.provider)},
            {QStringLiteral("connected"), isConnected},
            {QStringLiteral("hasKey"), keyPresent},
            {QStringLiteral("verified"), entry.connected},
            {QStringLiteral("checking"), entry.checking},
            {QStringLiteral("fromEnvironment"), entry.fromEnvironment},
            {QStringLiteral("maskedKey"), maskedKeyFor(entry.id)},
            {QStringLiteral("envVar"), envVarForProvider(entry.id)},
            {QStringLiteral("consoleUrl"), consoleUrlForProvider(entry.id)},
            {QStringLiteral("supportsSpeech"), entry.provider->speech() != nullptr},
            {QStringLiteral("supportsEmbeddings"), entry.provider->embedder() != nullptr},
            {QStringLiteral("supportsImages"), entry.provider->images() != nullptr},
            {QStringLiteral("defaultModel"), defaultModelFor(entry.provider)},
            {QStringLiteral("model"), currentModelFor(entry.provider)},
        });
    }
    return list;
}

void AiServices::setCloudVoiceProvider(const QString &id) {
    Q_ASSERT(QThread::currentThread() == thread());
    const QString target = id.trimmed().toLower();
    auto it = m_cloudEntries.find(target);
    if (it == m_cloudEntries.end() || !it->provider || !it->provider->speech())
        return;
    if (target == m_cloudVoiceProviderId && m_explicitCloudVoiceProvider)
        return;
    m_cloudVoiceProviderId = target;
    m_savedCloudVoiceProvider = target;
    m_explicitCloudVoiceProvider = true;
    settings().setValue(QStringLiteral("ai/cloudVoiceProvider"), target);
    emit changed();
}

QVariantList AiServices::cloudVoiceProviders() const {
    QStringList order = {QStringLiteral("openai"), QStringLiteral("elevenlabs"), QStringLiteral("gemini")};
    for (const QString &id : std::as_const(m_cloudOrder)) {
        if (!order.contains(id))
            order.append(id);
    }
    QVariantList list;
    for (const QString &id : std::as_const(order)) {
        const auto it = m_cloudEntries.constFind(id);
        if (it == m_cloudEntries.cend() || !it->provider || !it->provider->speech())
            continue;
        const CloudEntry &entry = it.value();
        Ai::SpeechSynthesizer *synth = entry.provider->speech();
        const bool keyPresent = entry.provider->hasKey();
        const bool isConnected = entry.connected || (keyPresent && !entry.checkFailed);
        const QString stdModel = synth->speechModelName(false);
        const QString ecoModel = synth->speechModelName(true);
        const bool supportsEconomy = !ecoModel.isEmpty() && ecoModel != stdModel;
        QString ecoLabel;
        QString ecoDesc;
        if (entry.id == QLatin1String("gemini") && supportsEconomy) {
            ecoLabel = tr("Flash Lite voice");
            ecoDesc = tr("About a third cheaper than standard Gemini voices.");
        } else if (entry.id == QLatin1String("elevenlabs") && supportsEconomy) {
            ecoLabel = tr("Flash v2.5 voice");
            ecoDesc = tr("Ultra-low latency (~75 ms) at half the credit cost.");
        }
        list.append(QVariantMap{
            {QStringLiteral("id"), entry.id},
            {QStringLiteral("name"), displayNameForProvider(entry.id, entry.provider)},
            {QStringLiteral("hasKey"), keyPresent},
            {QStringLiteral("checking"), entry.checking},
            {QStringLiteral("connected"), isConnected},
            {QStringLiteral("verified"), entry.connected},
            {QStringLiteral("checkFailed"), entry.checkFailed},
            {QStringLiteral("status"), entry.status},
            {QStringLiteral("maskedKey"), maskedKeyFor(entry.id)},
            {QStringLiteral("fromEnvironment"), entry.fromEnvironment},
            {QStringLiteral("consoleUrl"), consoleUrlForProvider(entry.id)},
            {QStringLiteral("envVar"), envVarForProvider(entry.id)},
            {QStringLiteral("speechModel"), stdModel},
            {QStringLiteral("supportsDesigner"), entry.provider->voiceDesigner() != nullptr},
            {QStringLiteral("supportsEconomy"), supportsEconomy},
            {QStringLiteral("economyLabel"), ecoLabel},
            {QStringLiteral("economyDescription"), ecoDesc},
            {QStringLiteral("privacyNote"), entry.provider->privacyNote()},
        });
    }
    return list;
}

bool AiServices::hasAnyCloudSpeechKey() const {
    for (auto it = m_cloudEntries.cbegin(); it != m_cloudEntries.cend(); ++it) {
        if (it->provider && it->provider->speech() && it->provider->hasKey())
            return true;
    }
    return false;
}

void AiServices::setCloudImageProvider(const QString &id) {
    Q_ASSERT(QThread::currentThread() == thread());
    const QString target = id.trimmed().toLower();
    if (!target.isEmpty()) {
        auto it = m_cloudEntries.find(target);
        if (it == m_cloudEntries.end() || !it->provider || !it->provider->images())
            return;
    }
    if (target == m_savedCloudImageProvider)
        return;
    m_savedCloudImageProvider = target;
    QSettings s = settings();
    if (target.isEmpty())
        s.remove(QStringLiteral("ai/cloudImageProvider"));
    else
        s.setValue(QStringLiteral("ai/cloudImageProvider"), target);
    emit routingChanged();
    emit changed();
}

QVariantList AiServices::cloudImageProviders() const {
    QStringList order = {QStringLiteral("openai"), QStringLiteral("gemini")};
    for (const QString &id : std::as_const(m_cloudOrder)) {
        if (!order.contains(id))
            order.append(id);
    }
    QVariantList list;
    for (const QString &id : std::as_const(order)) {
        const auto it = m_cloudEntries.constFind(id);
        if (it == m_cloudEntries.cend() || !it->provider || !it->provider->images())
            continue;
        const CloudEntry &entry = it.value();
        Ai::ImageGenerator *gen = entry.provider->images();
        const bool keyPresent = entry.provider->hasKey();
        const bool isConnected = entry.connected || (keyPresent && !entry.checkFailed);
        list.append(QVariantMap{
            {QStringLiteral("id"), entry.id},
            {QStringLiteral("name"), displayNameForProvider(entry.id, entry.provider)},
            {QStringLiteral("hasKey"), keyPresent},
            {QStringLiteral("connected"), isConnected},
            {QStringLiteral("verified"), entry.connected},
            {QStringLiteral("imageModel"), gen->imageModelName()},
            {QStringLiteral("imageCost"), gen->imageCost()},
            {QStringLiteral("privacyNote"), entry.provider->privacyNote()},
        });
    }
    return list;
}

bool AiServices::hasAnyCloudImageKey() const {
    for (auto it = m_cloudEntries.cbegin(); it != m_cloudEntries.cend(); ++it) {
        if (it->provider && it->provider->images() && it->provider->hasKey())
            return true;
    }
    return false;
}

Ai::Provider *AiServices::imageProvider() const {
    const QString overrideRoute = overrideFor(QStringLiteral("illustrate"));
    const QString mode = preset();
    // Strict privacy boundary: never contact cloud image models in local-only mode.
    if (overrideRoute == QLatin1String("local") || (mode == QLatin1String("local") && overrideRoute.isEmpty()))
        return nullptr;

    auto readyImageProvider = [this](const QString &id) -> Ai::Provider * {
        const auto it = m_cloudEntries.constFind(id);
        if (it != m_cloudEntries.cend() && it->provider && it->provider->images() && it->provider->hasKey())
            return it->provider;
        return nullptr;
    };

    if (!m_savedCloudImageProvider.isEmpty()) {
        if (Ai::Provider *explicitProv = readyImageProvider(m_savedCloudImageProvider))
            return explicitProv;
    }
    if (m_provider && m_provider->images() && m_provider->hasKey())
        return m_provider;
    for (const QString &cand : {QStringLiteral("openai"), QStringLiteral("gemini")}) {
        if (Ai::Provider *p = readyImageProvider(cand))
            return p;
    }
    for (const QString &cand : std::as_const(m_cloudOrder)) {
        if (Ai::Provider *p = readyImageProvider(cand))
            return p;
    }
    return nullptr;
}

Ai::Provider *AiServices::imagePromptProvider() const {
    Ai::Provider *imgProv = imageProvider();
    if (!imgProv)
        return nullptr;
    // Prefer the active Text AI when configured and keyed; fall back to the
    // image provider's own text model (both OpenAI and Gemini implement text())
    // or a local model in Hybrid mode so Pictures works seamlessly even when
    // the primary Text AI has no key.
    if (m_provider && m_provider->hasKey() && m_provider->text())
        return m_provider;
    if (imgProv->text() && imgProv->hasKey())
        return imgProv;
    if (hasLocal() && m_localModels && m_localModels->text())
        return m_localModels;
    return nullptr;
}

Ai::ImageGenerator *AiServices::images() const {
    Ai::Provider *p = imageProvider();
    return p ? p->images() : nullptr;
}

QString AiServices::activeImageProviderName() const {
    if (Ai::Provider *p = imageProvider())
        return displayNameForProvider(p->id(), p);
    return {};
}

void AiServices::setElevenLabsModel(const QString &model) {
    Q_ASSERT(QThread::currentThread() == thread());
    const QString clean = model.trimmed();
    const QString next = (clean == QLatin1String("eleven_v3"))
                             ? QStringLiteral("eleven_v3")
                             : QStringLiteral("eleven_multilingual_v2");
    if (next == m_elevenLabsModel)
        return;
    m_elevenLabsModel = next;
    settings().setValue(QStringLiteral("ai/elevenLabsModel"), m_elevenLabsModel);
    if (auto *el = qobject_cast<ElevenLabsProvider *>(cloudProviderById(QStringLiteral("elevenlabs"))))
        el->setStandardModel(m_elevenLabsModel);
    emit changed();
}

QString AiServices::cloudModel() const {
    const CloudEntry *entry = activeEntry();
    return entry ? entry->modelOverride : QString();
}

void AiServices::setCloudModel(const QString &model) {
    Q_ASSERT(QThread::currentThread() == thread());
    CloudEntry *entry = activeEntry();
    if (!entry)
        return;
    QString clean = model.trimmed();
    clean.remove(QLatin1Char('\r'));
    clean.remove(QLatin1Char('\n'));
    if (clean == entry->modelOverride)
        return;
    entry->modelOverride = clean;
    applyModelOverride(*entry);
    QSettings s = settings();
    const QString key = QStringLiteral("ai/cloudModel/") + entry->id;
    if (clean.isEmpty())
        s.remove(key);
    else
        s.setValue(key, clean);
    emit changed();
}

bool AiServices::checking() const {
    const CloudEntry *entry = activeEntry();
    return entry ? entry->checking : false;
}

bool AiServices::connected() const {
    const CloudEntry *entry = activeEntry();
    return entry ? entry->connected : false;
}

bool AiServices::checkFailed() const {
    const CloudEntry *entry = activeEntry();
    return entry ? entry->checkFailed : false;
}

QString AiServices::status() const {
    const CloudEntry *entry = activeEntry();
    return entry ? entry->status : QString();
}

bool AiServices::keyFromEnvironment() const {
    const CloudEntry *entry = activeEntry();
    return entry ? entry->fromEnvironment : false;
}

QString AiServices::providerName() const {
    return displayNameForProvider(m_cloudProviderId, m_provider);
}

QString AiServices::keyLocation() const {
    if (!hasKey())
        return {};
    const CloudEntry *entry = activeEntry();
    if (entry && entry->fromEnvironment) {
        const QString envVar = envVarForProvider(entry->id);
        return tr("the %1 environment variable").arg(envVar.isEmpty() ? QStringLiteral("API") : envVar);
    }
    return m_keys ? m_keys->where() : QString();
}

QString AiServices::maskedKeyFor(const QString &providerId) const {
    const QString id = providerId.trimmed().toLower();
    const auto it = m_cloudEntries.constFind(id);
    if (it == m_cloudEntries.cend() || !it->provider || !it->provider->hasKey())
        return {};
    const CloudEntry &entry = it.value();
    QString key;
    if (entry.fromEnvironment) {
        const QString envVar = envVarForProvider(id);
        if (!envVar.isEmpty())
            key = QString::fromUtf8(qgetenv(envVar.toLatin1().constData())).trimmed();
    }
    if (key.isEmpty())
        key = !entry.activeKey.isEmpty() ? entry.activeKey.trimmed() : entry.savedKey.trimmed();
    if (key.isEmpty())
        return QStringLiteral("••••••••");
    return maskKeyString(key);
}

QString AiServices::maskedKey() const { return maskedKeyFor(m_cloudProviderId); }

QString AiServices::textModel() const {
    auto *model = m_provider ? m_provider->text() : nullptr;
    return model ? model->textModelName(false) : QString();
}

QString AiServices::speechModel() const {
    auto *model = m_provider ? m_provider->speech() : nullptr;
    return model ? model->speechModelName(false) : QString();
}

double AiServices::spentThisMonth() const {
    const QDate today = QDate::currentDate();
    const QDate monthStart(today.year(), today.month(), 1);
    const qint64 dataVer = m_ledger.dataVersion();
    const qint64 localVer = m_ledger.localVersion();
    if (m_spentCache < 0 || m_spentMonth != monthStart || dataVer < 0 || dataVer != m_spentDataVersion ||
        localVer != m_spentLocalVersion) {
        m_spentMonth = monthStart;
        m_spentDataVersion = dataVer;
        m_spentLocalVersion = localVer;
        m_spentCache = m_ledger.spentSince(monthStart);
    }
    Q_ASSERT(m_spentCache >= 0.0 && std::isfinite(m_spentCache));
    return m_spentCache;
}

void AiServices::setBudget(double budget) {
    Q_ASSERT(QThread::currentThread() == thread());
    budget = qMax(0.0, budget);
    Q_ASSERT(budget >= 0.0 && std::isfinite(budget));
    if (qFuzzyCompare(budget, m_budget))
        return;
    m_budget = budget;
    settings().setValue(QStringLiteral("ai/budget"), budget);
    emit usageChanged();
}

void AiServices::setUnlimitedBudget(bool unlimited) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (unlimited == m_unlimitedBudget)
        return;
    m_unlimitedBudget = unlimited;
    settings().setValue(QStringLiteral("ai/unlimitedBudget"), unlimited);
    emit usageChanged();
}

QVariantList AiServices::usageThisMonth() const { return m_ledger.monthByFeature(); }

void AiServices::resetUsageThisMonth() {
    Q_ASSERT(QThread::currentThread() == thread());
    m_ledger.clearMonth();
    m_spentCache = -1;
    emit usageChanged();
}

bool AiServices::fitsBudget(double cost) const {
    Q_ASSERT(QThread::currentThread() == thread());
    Q_ASSERT(m_budget >= 0.0 && std::isfinite(m_budget));
    Q_ASSERT(m_reservedUsd >= 0.0 && std::isfinite(m_reservedUsd));
    if (m_unlimitedBudget)
        return true;
    if (m_budget <= 0)
        return false;
    return spentThisMonth() + m_reservedUsd + qMax(0.0, cost) <= m_budget;
}

double AiServices::listeningCost(double minutes, bool economy, bool flex) const {
    Ai::Provider *p = cloudProviderById(cloudVoiceProvider());
    Ai::SpeechSynthesizer *model = p ? p->speech() : (m_provider ? m_provider->speech() : nullptr);
    return model ? AiUsageLedger::listeningCost(model->speechModelName(economy), minutes, QDate::currentDate(), flex) : 0;
}

double AiServices::listeningCostFor(const QString &voice, double minutes, bool economy, bool flex) const {
    if (isOnThisComputer(voice))
        return 0.0;
    Ai::Provider *p = providerFor(voice);
    Ai::SpeechSynthesizer *model = p ? p->speech() : nullptr;
    return model ? AiUsageLedger::listeningCost(model->speechModelName(economy), minutes, QDate::currentDate(), flex) : 0;
}

void AiServices::setKey(const QString &key) { setKeyFor(m_cloudProviderId, key); }

void AiServices::setKeyFor(const QString &providerId, const QString &key) {
    Q_ASSERT(QThread::currentThread() == thread());
    const QString id = providerId.trimmed().toLower();
    auto it = m_cloudEntries.find(id);
    if (it == m_cloudEntries.end() || !it->provider)
        return;
    const QString trimmed = key.trimmed();
    if (trimmed.isEmpty())
        return;
    CloudEntry &entry = it.value();
    // Bump generation BEFORE aborting any previous check reply so synchronous
    // abort->finished callbacks see the stale generation and exit immediately.
    const int generation = ++entry.keyGeneration;
    if (entry.keyCheckReply) {
        QPointer<Ai::Reply> oldReply = entry.keyCheckReply;
        entry.keyCheckReply.clear();
        oldReply->abort();
    }
    entry.keyChangedHere = true;
    entry.checking = true;
    entry.checkFailed = false;
    entry.status = tr("Checking the key…");
    emit changed();
    // Stage the candidate key via checkKey() without mutating the provider's active key
    // until validation succeeds, so concurrent requests keep using the verified key.
    Ai::Reply *reply = entry.provider->checkKey(trimmed);
    entry.keyCheckReply = reply;
    connect(reply, &Ai::Reply::finished, this, [this, reply, id, trimmed, generation] {
        reply->deleteLater();
        auto cur = m_cloudEntries.find(id);
        if (cur == m_cloudEntries.end() || !cur->provider)
            return;
        CloudEntry &target = cur.value();
        if (generation != target.keyGeneration)
            return;
        target.keyCheckReply.clear();
        if (reply->error()) {
            target.checking = false;
            target.checkFailed = true;
            if (!target.provider->hasKey())
                target.connected = false;
            target.status = describeFor(target.provider, reply->error().kind, reply->error().message);
            emit changed();
            emit keyChecked(false, target.status);
            return;
        }
        auto finish = [this, id, trimmed](bool saved, const QString &problem) {
            auto doneIt = m_cloudEntries.find(id);
            if (doneIt == m_cloudEntries.end() || !doneIt->provider)
                return;
            CloudEntry &doneEntry = doneIt.value();
            doneEntry.checking = false;
            doneEntry.checkFailed = false;
            doneEntry.activeKey = trimmed;
            doneEntry.provider->setKey(trimmed);
            if (saved) {
                doneEntry.savedKey = trimmed;
                doneEntry.preferKeyring = true;
                settings().setValue(QStringLiteral("ai/preferKeyring/") + id, true);
            }
            doneEntry.fromEnvironment = false;
            applyEnvScopeHeaders(doneEntry.provider, false);
            doneEntry.connected = true;
            doneEntry.status =
                saved ? tr("Connected")
                      : tr("Connected for now; the key couldn't be saved in your keyring (%1).").arg(problem);
            syncCloudVoiceProvider();
            if (id == m_cloudProviderId)
                emit routingChanged();
            emit changed();
            emit keyChecked(true, doneEntry.status);
        };
        if (!m_keys) {
            finish(false, tr("no keyring"));
            return;
        }
        auto *watcher = new QFutureWatcher<QPair<bool, QString>>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, id, generation, finish] {
            watcher->deleteLater();
            auto saveIt = m_cloudEntries.find(id);
            if (saveIt == m_cloudEntries.end() || generation != saveIt->keyGeneration)
                return;
            const auto [saved, problem] = watcher->result();
            finish(saved, problem);
        });
        watcher->setFuture(m_keys->saveLater(id, trimmed));
    });
}

void AiServices::forgetKey() { forgetKeyFor(m_cloudProviderId); }

void AiServices::forgetKeyFor(const QString &providerId) {
    Q_ASSERT(QThread::currentThread() == thread());
    const QString id = providerId.trimmed().toLower();
    auto it = m_cloudEntries.find(id);
    if (it == m_cloudEntries.end() || !it->provider)
        return;
    CloudEntry &entry = it.value();
    ++entry.keyGeneration;
    if (entry.keyCheckReply) {
        QPointer<Ai::Reply> oldReply = entry.keyCheckReply;
        entry.keyCheckReply.clear();
        oldReply->abort();
    }
    entry.checking = false;
    entry.checkFailed = false;
    if (m_keys)
        (void)m_keys->removeLater(id);
    entry.savedKey.clear();
    entry.activeKey.clear();
    entry.keyChangedHere = true;
    entry.preferKeyring = false;
    settings().remove(QStringLiteral("ai/preferKeyring/") + id);
    entry.provider->setKey({});
    entry.fromEnvironment = false;
    applyEnvScopeHeaders(entry.provider, false);
    entry.connected = false;
    entry.status = tr("No key yet");
    syncCloudVoiceProvider();
    if (id == m_cloudProviderId)
        emit routingChanged();
    emit changed();
}

void AiServices::check() { checkFor(m_cloudProviderId); }

void AiServices::checkFor(const QString &providerId) {
    Q_ASSERT(QThread::currentThread() == thread());
    const QString normId = providerId.trimmed().toLower();
    auto entryIt = m_cloudEntries.find(normId);
    if (entryIt == m_cloudEntries.end())
        return;
    CloudEntry *entry = &entryIt.value();
    if (!entry->provider || !entry->provider->hasKey() || entry->checking)
        return;
    const QString id = entry->id;
    const int generation = ++entry->keyGeneration;
    if (entry->keyCheckReply) {
        QPointer<Ai::Reply> oldReply = entry->keyCheckReply;
        entry->keyCheckReply.clear();
        oldReply->abort();
    }
    entry->checking = true;
    entry->checkFailed = false;
    entry->status = tr("Checking the key…");
    emit changed();
    Ai::Reply *reply = entry->provider->check();
    entry->keyCheckReply = reply;
    connect(reply, &Ai::Reply::finished, this, [this, reply, id, generation] {
        reply->deleteLater();
        auto it = m_cloudEntries.find(id);
        if (it == m_cloudEntries.end() || !it->provider)
            return;
        CloudEntry &target = it.value();
        if (generation != target.keyGeneration)
            return;
        target.keyCheckReply.clear();
        target.checking = false;
        target.connected = !reply->error();
        target.checkFailed = bool(reply->error());
        target.status = reply->error() ? describeFor(target.provider, reply->error().kind, reply->error().message)
                                       : tr("Connected");
        emit changed();
    });
}

void AiServices::track(Ai::Reply *reply, bool flex, double estimatedCost) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (!reply)
        return;
    // A reply belongs to the provider that made it (a local one costs nothing).
    Ai::Provider *maker = nullptr;
    for (QObject *p = reply->parent(); p && !maker; p = p->parent())
        maker = qobject_cast<Ai::Provider *>(p);
    const QString providerId = maker ? maker->id() : (m_provider ? m_provider->id() : QString());
    const bool isCloud = (providerId != QLatin1String("local") && providerId != QLatin1String("builtin"));

    quint64 reservationId = 0;
    if (isCloud && !reply->isFinished()) {
        double reserve = estimatedCost;
        if (reserve < 0.0) {
            const QString feat = reply->feature();
            if (feat == QLatin1String("illustrate"))
                reserve = (maker && maker->images())
                              ? maker->images()->imageCost()
                              : (m_provider && m_provider->images() ? m_provider->images()->imageCost() : 0.035);
            else if (feat == QLatin1String("listen") || feat == QLatin1String("voice design"))
                reserve = 0.01;
            else if (feat == QLatin1String("embed"))
                reserve = 0.001;
            else
                reserve = 0.01;
        }
        if (reserve > 0.0) {
            Q_ASSERT(std::isfinite(reserve));
            reservationId = m_nextReservationId++;
            m_reservations.insert(reservationId, reserve);
            m_reservedUsd += reserve;
            Q_ASSERT(m_reservedUsd >= 0.0 && std::isfinite(m_reservedUsd));
        }
    }

    auto releaseReservation = [this, reservationId]() {
        if (reservationId == 0)
            return;
        auto it = m_reservations.find(reservationId);
        if (it == m_reservations.end())
            return;
        m_reservedUsd = qMax(0.0, m_reservedUsd - it.value());
        m_reservations.erase(it);
        if (m_reservations.isEmpty())
            m_reservedUsd = 0.0;
        Q_ASSERT(m_reservedUsd >= 0.0 && std::isfinite(m_reservedUsd));
    };

    if (reservationId != 0) {
        connect(reply, &QObject::destroyed, this, [releaseReservation]() { releaseReservation(); });
    }

    connect(reply, &Ai::Reply::finished, this, [this, reply, flex, providerId, releaseReservation] {
        releaseReservation();
        const Ai::Usage usage = reply->usage();
        if (usage.inputTokens || usage.outputTokens || usage.thoughtTokens || usage.audioTokens) {
            m_ledger.record(providerId, reply->model(), reply->feature(), usage, flex);
            m_spentCache = -1;
            emit usageChanged();
        }
        if (reply->error().kind == Ai::Error::BadKey) {
            auto it = m_cloudEntries.find(providerId.trimmed().toLower());
            if (it != m_cloudEntries.end() && it->connected) {
                it->connected = false;
                it->checkFailed = true;
                it->status = describeFor(it->provider, Ai::Error::BadKey);
                emit changed();
            }
        }
    });
}

QString AiServices::describe(int errorKind, const QString &detail) const {
    return describeFor(m_provider, errorKind, detail);
}

QString AiServices::describeForProvider(const QString &providerId, int errorKind, const QString &detail) const {
    const Ai::Provider *p = cloudProviderById(providerId);
    if (p)
        return describeFor(p, errorKind, detail);
    return describeFor(m_provider, errorKind, detail);
}

QString AiServices::describeFor(const Ai::Provider *provider, int errorKind, const QString &detail) const {
    if (provider && provider->id() == QLatin1String("local")) {
        const QString who = provider->name();
        switch (Ai::Error::Kind(errorKind)) {
        case Ai::Error::None:
            return {};
        case Ai::Error::Offline:
            return tr("Can't reach %1. Make sure the model server is running.").arg(who);
        case Ai::Error::NotFound:
            return detail.isEmpty() ? tr("%1 doesn't have that model.").arg(who)
                                    : tr("%1 doesn't have that model: %2").arg(who, detail);
        case Ai::Error::BadKey:
        case Ai::Error::Refused:
            return tr("%1 rejected the request.").arg(who);
        case Ai::Error::Server:
            return detail.isEmpty() ? tr("%1 had a problem. Try again in a moment.").arg(who)
                                    : tr("%1 had a problem: %2").arg(who, detail);
        case Ai::Error::Unsupported:
            return tr("%1 can't do this.").arg(who);
        case Ai::Error::Cancelled:
            return tr("Cancelled.");
        case Ai::Error::Invalid:
            return detail.isEmpty() ? tr("%1 couldn't handle this request.").arg(who)
                                    : tr("%1 couldn't handle this request: %2").arg(who, detail);
        default:
            return detail.isEmpty() ? tr("%1 couldn't finish this request.").arg(who) : detail;
        }
    }
    const QString id = provider ? provider->id().trimmed().toLower() : m_cloudProviderId;
    const QString who = displayNameForProvider(id, provider);
    const bool isGemini = (id == QLatin1String("gemini"));
    switch (Ai::Error::Kind(errorKind)) {
    case Ai::Error::None:
        return {};
    case Ai::Error::NoKey:
        return isGemini ? tr("Add your Gemini key to use this.") : tr("Add your %1 key to use this.").arg(who);
    case Ai::Error::BadKey: {
        const QString clean = sanitizeProviderDetail(detail);
        if (!clean.isEmpty() && clean.startsWith(who, Qt::CaseInsensitive))
            return clean;
        QString base;
        if (isGemini) {
            base = tr("Gemini didn't accept the key. You can check it at aistudio.google.com/apikey.");
        } else {
            const QString url = consoleUrlForProvider(id);
            if (!url.isEmpty()) {
                const QString hostPath = url.startsWith(QLatin1String("https://")) ? url.mid(8) : url;
                base = tr("%1 didn't accept the key. You can check it at %2.").arg(who, hostPath);
            } else {
                base = tr("%1 didn't accept the key.").arg(who);
            }
        }
        return clean.isEmpty() ? base : tr("%1 (%2)").arg(base, clean);
    }
    case Ai::Error::Limited:
        return isGemini
                   ? tr("Your key has reached Gemini's limit for now. It resets later; a key with billing has higher limits.")
                   : tr("Your key has reached %1's limit for now. Try again in a moment.").arg(who);
    case Ai::Error::Budget:
        return tr("This would go past your monthly budget. You can raise it in Intelligence settings.");
    case Ai::Error::Offline:
        return isGemini ? tr("Can't reach Gemini. Check your connection.")
                        : tr("Can't reach %1. Check your connection.").arg(who);
    case Ai::Error::Refused: {
        const QString clean = sanitizeProviderDetail(detail);
        if (!clean.isEmpty())
            return isGemini ? tr("Gemini refused this request: %1").arg(clean)
                            : tr("%1 refused this request: %2").arg(who, clean);
        return isGemini ? tr("Gemini refused this request with your key.")
                        : tr("%1 refused this request with your key.").arg(who);
    }
    case Ai::Error::Server:
        return isGemini ? tr("Gemini had a problem. Try again in a moment.")
                        : tr("%1 had a problem. Try again in a moment.").arg(who);
    case Ai::Error::Unsupported:
        return tr("%1 can't do this.").arg(provider ? provider->name() : providerName());
    case Ai::Error::Cancelled:
        return tr("Cancelled.");
    case Ai::Error::NotFound:
        if (isGemini)
            return tr("Gemini no longer has this. A voice that isn't used for a year is let go.");
        return detail.isEmpty() ? tr("%1 doesn't have that model.").arg(who)
                                : tr("%1 doesn't have that model: %2").arg(who, detail);
    case Ai::Error::Invalid:
        if (isGemini)
            return detail.isEmpty() ? tr("Gemini couldn't handle this request.")
                                    : tr("Gemini couldn't handle this request: %1").arg(detail);
        return detail.isEmpty() ? tr("%1 couldn't handle this request.").arg(who)
                                : tr("%1 couldn't handle this request: %2").arg(who, detail);
    }
    return detail;
}

// --- Routing -----------------------------------------------------------------

void AiServices::setLocalModels(LocalModels *local) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_localModels)
        disconnect(m_localModels, &LocalModels::contextWindowChanged, this, &AiServices::routingChanged);
    m_localModels = local;
    if (!local)
        return;
    connect(local, &LocalModels::contextWindowChanged, this, &AiServices::routingChanged);
    QSettings s = settings();
    const QString url = s.value(QStringLiteral("local/url")).toString();
    const QUrl parsed = LocalModels::normalizeServerUrl(QUrl(url));
    if (LocalModels::isHttpUrl(parsed)) {
        LocalModels::Server server;
        server.kind = LocalModels::kindFromId(s.value(QStringLiteral("local/kind")).toString());
        server.url = parsed;
        local->configure(server, s.value(QStringLiteral("local/text")).toString(),
                         s.value(QStringLiteral("local/embedding")).toString(), s.value(QStringLiteral("local/speech")).toString());
        local->setSpeechVoices({}, LocalModels::takesInstructions(local->speechModelName(false)));
        local->queryContextWindow();
    }
    emit routingChanged();
}

bool AiServices::isCareful(const QString &feature) {
    return feature == QLatin1String("explain") || feature == QLatin1String("recap") || feature == QLatin1String("ask");
}

QString AiServices::preset() const {
    if (!m_preset.isEmpty())
        return m_preset;
    // Until chosen: hybrid once a local model is set up, the cloud before.
    return hasLocal() ? QStringLiteral("hybrid") : QStringLiteral("cloud");
}

void AiServices::setPreset(const QString &preset) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (!preset.isEmpty() && preset != QLatin1String("cloud") && preset != QLatin1String("hybrid") &&
        preset != QLatin1String("local"))
        return;
    if (preset == this->preset() && !m_preset.isEmpty())
        return;
    m_preset = preset;
    QSettings s = settings();
    if (preset.isEmpty())
        s.remove(QStringLiteral("ai/preset"));
    else
        s.setValue(QStringLiteral("ai/preset"), preset);
    emit routingChanged();
    emit changed();
}

QString AiServices::overrideFor(const QString &feature) const {
    return m_overrides.value(feature);
}

void AiServices::setOverride(const QString &feature, const QString &route) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (feature.isEmpty())
        return;
    if (!route.isEmpty() && route != QLatin1String("cloud") && route != QLatin1String("local"))
        return;
    if (m_overrides.value(feature) == route)
        return;
    QSettings s = settings();
    if (route.isEmpty()) {
        m_overrides.remove(feature);
        s.remove(QStringLiteral("ai/route/") + feature);
    } else {
        m_overrides.insert(feature, route);
        s.setValue(QStringLiteral("ai/route/") + feature, route);
    }
    emit routingChanged();
    emit changed();
}

bool AiServices::hasLocal() const { return m_localModels && m_localModels->text(); }
bool AiServices::localIsLoopback() const { return m_localModels && m_localModels->isLocal(); }
bool AiServices::localAllowedInStrictLocalMode() const { return localIsLoopback() || m_localAllowLan; }

void AiServices::setLocalAllowLan(bool allow) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (allow == m_localAllowLan)
        return;
    m_localAllowLan = allow;
    settings().setValue(QStringLiteral("local/allowLan"), allow);
    emit routingChanged();
    emit changed();
}
QString AiServices::localName() const { return m_localModels && m_localModels->isConfigured() ? m_localModels->name() : QString(); }
QString AiServices::localUrl() const {
    return m_localModels && m_localModels->isConfigured() ? m_localModels->server().url.toString() : QString();
}
QString AiServices::localTextModel() const { return m_localModels ? m_localModels->textModelName(false) : QString(); }
QString AiServices::localEmbeddingModel() const { return m_localModels ? m_localModels->embeddingModelName() : QString(); }
QString AiServices::localSpeechModel() const { return m_localModels ? m_localModels->speechModelName(false) : QString(); }
int AiServices::localContextWindow() const { return m_localModels ? m_localModels->reportedContextWindow() : 0; }

QString AiServices::friendlyModelTitle(const QString &model) {
    const QString trimmed = model.trimmed();
    if (trimmed.isEmpty())
        return {};
    static const QHash<QString, QString> known{
        {QStringLiteral("qwen3.5:2b"), QStringLiteral("Qwen3.5 2B")},
        {QStringLiteral("qwen3.5:4b"), QStringLiteral("Qwen3.5 4B")},
        {QStringLiteral("qwen3.5:9b"), QStringLiteral("Qwen3.5 9B")},
        {QStringLiteral("qwen3-embedding:0.6b"), QStringLiteral("Qwen3-Embedding 0.6B")},
        {QStringLiteral("embeddinggemma"), QStringLiteral("EmbeddingGemma")},
        {QStringLiteral("embeddinggemma:latest"), QStringLiteral("EmbeddingGemma")},
    };
    const QString lower = trimmed.toLower();
    if (known.contains(lower))
        return known.value(lower);
    if (lower.endsWith(QLatin1String(":latest")))
        return trimmed.left(trimmed.size() - 7);
    return trimmed;
}

QString AiServices::localModelsSummary() const {
    QStringList parts;
    for (const QString &raw : {localTextModel(), localEmbeddingModel(), localSpeechModel()}) {
        const QString title = friendlyModelTitle(raw);
        if (!title.isEmpty() && !parts.contains(title))
            parts.append(title);
    }
    return parts.join(QStringLiteral(" · "));
}

void AiServices::clearOverrides() {
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_overrides.isEmpty())
        return;
    m_overrides.clear();
    QSettings s = settings();
    s.remove(QStringLiteral("ai/route"));
    emit routingChanged();
    emit changed();
}

QString AiServices::routeFor(const QString &feature) const {
    const QString overrideRoute = overrideFor(feature);
    const QString mode = preset();
    if (feature == QLatin1String("illustrate")) {
        // Pictures require an image-capable cloud provider (OpenAI or Gemini)
        // and never contact cloud in strict local mode.
        return (imageProvider() && imagePromptProvider()) ? QStringLiteral("cloud") : QString();
    }
    if (feature == QLatin1String("search")) {
        Ai::Provider *provider = embedderProvider();
        if (!provider)
            return {};
        return provider == m_localModels ? QStringLiteral("local") : QStringLiteral("cloud");
    }
    const bool cloud = m_provider && m_provider->hasKey() && m_provider->text();
    const bool local = hasLocal();
    const bool strictLocalPreset = (mode == QLatin1String("local"));
    QString wanted = overrideRoute;
    if (wanted.isEmpty()) {
        if (strictLocalPreset)
            wanted = QStringLiteral("local");
        else if (mode == QLatin1String("hybrid"))
            wanted = isCareful(feature) ? QStringLiteral("cloud") : QStringLiteral("local");
        else
            wanted = QStringLiteral("cloud");
    }
    // An explicit "local" choice (preset or per-feature override) never falls back to the cloud.
    // Strict "local" ("This computer") preset also enforces loopback unless local/allowLan is enabled.
    if (wanted == QLatin1String("local") && (overrideRoute == QLatin1String("local") || strictLocalPreset)) {
        if (!local)
            return {};
        if (strictLocalPreset && !localAllowedInStrictLocalMode())
            return {};
        return wanted;
    }
    if (wanted == QLatin1String("local"))
        return local ? wanted : (cloud ? QStringLiteral("cloud") : QString());
    return cloud ? wanted : (local ? QStringLiteral("local") : QString());
}

Ai::Provider *AiServices::textProviderFor(const QString &feature) const {
    const QString route = routeFor(feature);
    if (route == QLatin1String("local"))
        return m_localModels;
    return route.isEmpty() ? nullptr : m_provider;
}

Ai::TextModel *AiServices::textFor(const QString &feature) const {
    Ai::Provider *provider = textProviderFor(feature);
    return provider ? provider->text() : nullptr;
}

Ai::Provider *AiServices::embedderProvider() const {
    const bool local = m_localModels && m_localModels->embedder();
    const bool cloud = m_provider && m_provider->hasKey() && m_provider->embedder();
    const QString overrideRoute = overrideFor(QStringLiteral("search"));
    const QString mode = preset();
    const bool strictLocalPreset = (mode == QLatin1String("local"));
    // Explicit "local" (preset or override) never sends book text to the cloud.
    // Strict "local" preset enforces loopback unless local/allowLan is explicitly opted in.
    if (overrideRoute == QLatin1String("local") || (strictLocalPreset && overrideRoute.isEmpty())) {
        if (!local)
            return nullptr;
        if (strictLocalPreset && !localAllowedInStrictLocalMode())
            return nullptr;
        return m_localModels;
    }
    if (overrideRoute == QLatin1String("cloud"))
        return cloud ? m_provider : (local ? m_localModels : nullptr);
    if (local && (mode == QLatin1String("hybrid") || !cloud))
        return m_localModels;
    return cloud ? m_provider : (local ? m_localModels : nullptr);
}

Ai::Embedder *AiServices::embedder() const {
    Ai::Provider *provider = embedderProvider();
    return provider ? provider->embedder() : nullptr;
}

QString AiServices::whereFor(const QString &feature) const {
    if (feature == QLatin1String("illustrate")) {
        Ai::Provider *imgProv = imageProvider();
        if (!imgProv || !imagePromptProvider()) {
            if (overrideFor(feature) == QLatin1String("local") || preset() == QLatin1String("local"))
                return tr("Unavailable in This computer mode (pictures need OpenAI or Gemini).");
            return tr("Not available: add an OpenAI or Gemini key.");
        }
        return tr("Sent to %1").arg(displayNameForProvider(imgProv->id(), imgProv));
    }
    Ai::Provider *provider = feature == QLatin1String("search") ? embedderProvider() : textProviderFor(feature);
    if (!provider) {
        if (preset() == QLatin1String("local") && m_localModels && m_localModels->isConfigured() &&
            !localAllowedInStrictLocalMode()) {
            return tr("Blocked in This computer mode (%1 is not on this computer).").arg(m_localModels->server().url.host());
        }
        if (feature == QLatin1String("search") && m_provider && m_provider->hasKey() && !m_provider->embedder())
            return tr("Not available: %1 doesn't provide embeddings (add a local embedding model).").arg(providerName());
        return m_cloudProviderId == QLatin1String("gemini")
                   ? tr("Not available: add a Gemini key or a local model.")
                   : tr("Not available: add a %1 key or a local model.").arg(providerName());
    }
    if (provider->isLocal())
        return tr("On this computer, with %1").arg(provider->name());
    if (provider == m_localModels)
        return tr("Sent to %1 (%2)").arg(provider->name(), m_localModels->server().url.host());
    return tr("Sent to %1").arg(provider->name());
}

void AiServices::findLocal(const QString &url) {
    Q_ASSERT(QThread::currentThread() == thread());
    auto sameEndpoint = [](const QUrl &a, const QUrl &b) {
        auto canon = [](const QUrl &u) {
            const QUrl n = LocalModels::normalizeServerUrl(u);
            QString host = n.host().toLower();
            if (host == QLatin1String("localhost") || host == QLatin1String("localhost."))
                host = QStringLiteral("127.0.0.1");
            const int port = n.port(n.scheme().toLower() == QLatin1String("https") ? 443 : 80);
            return QStringLiteral("%1://%2:%3%4").arg(n.scheme().toLower(), host).arg(port).arg(n.path());
        };
        return canon(a) == canon(b);
    };
    const QString trimmed = url.trimmed();
    QList<QUrl> extra;
    m_requestedLocalUrl.clear();
    if (!trimmed.isEmpty()) {
        const QUrl candidate = QUrl::fromUserInput(trimmed);
        if (!LocalModels::isHttpUrl(candidate)) {
            m_localError = tr("Enter an http:// or https:// address, such as localhost:11434.");
            emit localServersChanged();
            return;
        }
        m_requestedLocalUrl = LocalModels::normalizeServerUrl(candidate);
        extra.append(m_requestedLocalUrl);
    }
    if (!localUrl().isEmpty()) {
        const QUrl current(localUrl());
        if (LocalModels::isHttpUrl(current))
            extra.append(current);
    }
    if (!m_finder) {
        m_finder = new ServerFinder(this);
        connect(m_finder, &ServerFinder::finished, this, [this, sameEndpoint] {
            m_localServers.clear();
            bool matchedRequested = !m_requestedLocalUrl.isValid();
            for (const LocalModels::Server &server : m_finder->servers()) {
                m_localServers.append(QVariantMap{{QStringLiteral("kind"), LocalModels::kindId(server.kind)},
                                                  {QStringLiteral("name"), LocalModels::kindName(server.kind)},
                                                  {QStringLiteral("url"), server.url.toString()},
                                                  {QStringLiteral("textModels"), server.textModels},
                                                  {QStringLiteral("embeddingModels"), server.embeddingModels},
                                                  {QStringLiteral("speechModels"), server.speechModels},
                                                  {QStringLiteral("contextWindow"), server.contextWindow}});
                if (m_requestedLocalUrl.isValid() && sameEndpoint(server.url, m_requestedLocalUrl))
                    matchedRequested = true;
                if (m_localModels && m_localModels->isConfigured() &&
                    sameEndpoint(server.url, m_localModels->server().url)) {
                    if (server.contextWindow > 0)
                        m_localModels->setContextWindow(server.contextWindow);
                    else if (!m_localModels->textModelName(false).isEmpty() && m_localModels->reportedContextWindow() <= 0)
                        m_localModels->queryContextWindow();
                }
            }
            if (!matchedRequested)
                m_localError = tr("No compatible model server answered at %1.").arg(m_requestedLocalUrl.toString());
            else
                m_localError.clear();
            m_requestedLocalUrl.clear();
            m_findingLocal = false;
            emit localServersChanged();
        });
    }
    m_localError.clear();
    m_findingLocal = true;
    emit localServersChanged();
    m_finder->find(extra);
}

void AiServices::testLocal() {
    Q_ASSERT(QThread::currentThread() == thread());
    if (!m_localModels || !m_localModels->isConfigured())
        return;
    // Increment generation BEFORE aborting any previous check reply so a synchronous
    // finished callback cannot clobber the new test state.
    const int gen = ++m_localTestGen;
    if (m_localTestReply) {
        QPointer<Ai::Reply> oldReply = m_localTestReply;
        m_localTestReply.clear();
        oldReply->abort();
    }
    m_testingLocal = true;
    m_localError.clear();
    m_localTestResult.clear();
    emit localServersChanged();
    m_localTestClock.start();
    Ai::Reply *reply = m_localModels->check();
    m_localTestReply = reply;
    connect(reply, &Ai::Reply::finished, this, [this, reply, gen] {
        reply->deleteLater();
        if (gen != m_localTestGen)
            return;
        m_localTestReply.clear();
        m_testingLocal = false;
        if (reply->error()) {
            m_localError = describeFor(m_localModels, reply->error().kind, reply->error().message);
            m_localTestResult.clear();
        } else {
            const qint64 ms = qMax<qint64>(1, m_localTestClock.elapsed());
            m_localError.clear();
            m_localTestResult = tr("Connected · %1 ms").arg(ms);
            if (m_localModels && !m_localModels->textModelName(false).isEmpty())
                m_localModels->queryContextWindow();
        }
        emit localServersChanged();
        if (!reply->error() && !m_findingLocal)
            findLocal();
    });
}

void AiServices::useLocal(const QString &kind, const QString &url, const QString &textModel,
                          const QString &embeddingModel, const QString &speechModel) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (!m_localModels)
        return;
    const QUrl parsed = LocalModels::normalizeServerUrl(QUrl(url.trimmed()));
    if (!LocalModels::isHttpUrl(parsed))
        return;
    ++m_localTestGen;
    if (m_localTestReply)
        m_localTestReply->abort();
    m_testingLocal = false;
    m_localError.clear();
    m_localTestResult.clear();
    QSettings s = settings();
    s.setValue(QStringLiteral("local/kind"), kind);
    s.setValue(QStringLiteral("local/url"), parsed.toString());
    s.setValue(QStringLiteral("local/text"), textModel);
    s.setValue(QStringLiteral("local/embedding"), embeddingModel);
    s.setValue(QStringLiteral("local/speech"), speechModel);
    LocalModels::Server server;
    server.kind = LocalModels::kindFromId(kind);
    server.url = parsed;
    for (const QVariant &entry : std::as_const(m_localServers)) {
        const QVariantMap map = entry.toMap();
        if (map.value(QStringLiteral("url")).toString() == parsed.toString()) {
            server.contextWindow = map.value(QStringLiteral("contextWindow")).toInt();
            break;
        }
    }
    m_localModels->configure(server, textModel, embeddingModel, speechModel);
    m_localModels->setSpeechVoices({}, LocalModels::takesInstructions(speechModel));
    if (server.contextWindow <= 0 && !textModel.isEmpty())
        m_localModels->queryContextWindow();
    emit routingChanged();
    emit localServersChanged();
    emit changed();
}

void AiServices::forgetLocal() {
    Q_ASSERT(QThread::currentThread() == thread());
    ++m_localTestGen;
    if (m_localTestReply)
        m_localTestReply->abort();
    m_testingLocal = false;
    m_localError.clear();
    m_localTestResult.clear();
    QSettings s = settings();
    s.remove(QStringLiteral("local"));
    if (m_localModels)
        m_localModels->configure({}, {});
    emit routingChanged();
    emit localServersChanged();
    emit changed();
}

Ai::Provider *AiServices::providerFor(const QString &voice) const {
    if (isBuiltinVoice(voice) && m_local)
        return m_local;
    if (isStudioVoice(voice) && m_localModels)
        return m_localModels;
    const QString trimmed = voice.trimmed();
    if (isOpenAiVoice(trimmed))
        return cloudProviderById(QStringLiteral("openai"));
    if (isElevenLabsVoice(trimmed))
        return cloudProviderById(QStringLiteral("elevenlabs"));
    if (OpenAiCompatProvider::isBuiltinOpenAiVoiceName(trimmed)) {
        if (Ai::Provider *oai = cloudProviderById(QStringLiteral("openai")))
            return oai;
    }
    if (Ai::Provider *gem = cloudProviderById(QStringLiteral("gemini")))
        return gem;
    return m_provider;
}

Ai::SpeechSynthesizer *AiServices::speechFor(const QString &voice) const {
    if (isBuiltinVoice(voice))
        return m_local ? m_local->speech() : nullptr;
    if (isStudioVoice(voice)) {
        if (!m_localModels)
            return nullptr;
        if (preset() == QLatin1String("local") && !localAllowedInStrictLocalMode())
            return nullptr;
        return m_localModels->speech();
    }
    Ai::Provider *p = providerFor(voice);
    return (p && p->hasKey()) ? p->speech() : nullptr;
}

Ai::SpeechSynthesizer *AiServices::speechForProvider(const QString &providerId) const {
    Ai::Provider *p = cloudProviderById(providerId);
    return (p && p->hasKey()) ? p->speech() : nullptr;
}

Ai::VoiceDesigner *AiServices::voiceDesignerFor(const QString &providerId) const {
    Ai::Provider *p = cloudProviderById(providerId);
    return (p && p->hasKey()) ? p->voiceDesigner() : nullptr;
}

bool AiServices::canSpeakWithProvider(const QString &providerId) const {
    return speechForProvider(providerId) != nullptr;
}

bool AiServices::canDesignVoicesFor(const QString &providerId) const {
    return voiceDesignerFor(providerId) != nullptr;
}

void AiServices::setDefaultVoiceForProvider(const QString &providerId, const QString &voiceId) {
    const QString normId = providerId.trimmed().toLower();
    if (normId.isEmpty())
        return;
    if (voiceId.trimmed().isEmpty())
        m_defaultProviderVoices.remove(normId);
    else
        m_defaultProviderVoices.insert(normId, voiceId.trimmed());
}

QString AiServices::defaultVoiceForProvider(const QString &providerId) const {
    const QString normId = providerId.trimmed().toLower();
    if (const QString cached = m_defaultProviderVoices.value(normId); !cached.isEmpty())
        return cached;
    if (normId == QLatin1String("openai"))
        return QStringLiteral("openai:marin");
    if (normId == QLatin1String("elevenlabs"))
        return QStringLiteral("elevenlabs:21m00Tcm4TlvDq8ikWAM");
    if (normId == QLatin1String("gemini"))
        return QStringLiteral("sulafat");
    return {};
}

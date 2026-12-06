#pragma once

#include "ai/ai.h"
#include "ai/aiusage.h"

#include <QDate>
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <memory>

class KeyStore;
class LocalModels;
class ServerFinder;

// Clothbound's intelligence, as the window and the features see it: which
// provider serves each capability, its key, whether it works, and what it
// has cost. Features ask here for a text model or a voice; they never
// create providers. main.cpp / AppContext decides which providers exist.
class AiServices : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool hasKey READ hasKey NOTIFY changed)
    Q_PROPERTY(bool checking READ checking NOTIFY changed)
    Q_PROPERTY(bool connected READ connected NOTIFY changed)
    Q_PROPERTY(bool checkFailed READ checkFailed NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString maskedKey READ maskedKey NOTIFY changed)
    Q_PROPERTY(QString cloudProvider READ cloudProvider WRITE setCloudProvider NOTIFY changed)
    Q_PROPERTY(QString providerName READ providerName NOTIFY changed)
    Q_PROPERTY(QString privacyNote READ privacyNote NOTIFY changed)
    Q_PROPERTY(QVariantList cloudProviders READ cloudProviders NOTIFY changed)
    Q_PROPERTY(QString cloudVoiceProvider READ cloudVoiceProvider WRITE setCloudVoiceProvider NOTIFY changed)
    Q_PROPERTY(QVariantList cloudVoiceProviders READ cloudVoiceProviders NOTIFY changed)
    Q_PROPERTY(bool hasAnyCloudSpeechKey READ hasAnyCloudSpeechKey NOTIFY changed)
    Q_PROPERTY(QString cloudImageProvider READ cloudImageProvider WRITE setCloudImageProvider NOTIFY changed)
    Q_PROPERTY(QVariantList cloudImageProviders READ cloudImageProviders NOTIFY changed)
    Q_PROPERTY(bool hasAnyCloudImageKey READ hasAnyCloudImageKey NOTIFY changed)
    Q_PROPERTY(QString activeImageProviderName READ activeImageProviderName NOTIFY changed)
    Q_PROPERTY(QString elevenLabsModel READ elevenLabsModel WRITE setElevenLabsModel NOTIFY changed)
    Q_PROPERTY(QString cloudModel READ cloudModel WRITE setCloudModel NOTIFY changed)
    Q_PROPERTY(QString keyLocation READ keyLocation NOTIFY changed)
    Q_PROPERTY(bool keyFromEnvironment READ keyFromEnvironment NOTIFY changed)
    Q_PROPERTY(QString textModel READ textModel NOTIFY changed)
    Q_PROPERTY(QString speechModel READ speechModel NOTIFY changed)
    Q_PROPERTY(bool canSpeak READ canSpeak NOTIFY changed)
    Q_PROPERTY(bool canDesignVoices READ canDesignVoices NOTIFY changed)
    Q_PROPERTY(double spentThisMonth READ spentThisMonth NOTIFY usageChanged)
    Q_PROPERTY(double budget READ budget WRITE setBudget NOTIFY usageChanged)
    Q_PROPERTY(bool unlimitedBudget READ unlimitedBudget WRITE setUnlimitedBudget NOTIFY usageChanged)
    Q_PROPERTY(QVariantList usageThisMonth READ usageThisMonth NOTIFY usageChanged)
    // Where text work runs: "cloud", "hybrid" or "local".
    Q_PROPERTY(QString preset READ preset WRITE setPreset NOTIFY routingChanged)
    Q_PROPERTY(bool hasLocal READ hasLocal NOTIFY routingChanged)
    Q_PROPERTY(bool localIsLoopback READ localIsLoopback NOTIFY routingChanged)
    Q_PROPERTY(bool localAllowLan READ localAllowLan WRITE setLocalAllowLan NOTIFY routingChanged)
    Q_PROPERTY(QString localName READ localName NOTIFY routingChanged)
    Q_PROPERTY(QString localUrl READ localUrl NOTIFY routingChanged)
    Q_PROPERTY(QString localTextModel READ localTextModel NOTIFY routingChanged)
    Q_PROPERTY(QString localEmbeddingModel READ localEmbeddingModel NOTIFY routingChanged)
    Q_PROPERTY(QString localSpeechModel READ localSpeechModel NOTIFY routingChanged)
    Q_PROPERTY(int localContextWindow READ localContextWindow NOTIFY routingChanged)
    Q_PROPERTY(int overrideCount READ overrideCount NOTIFY routingChanged)
    // The servers found by findLocal(): {kind, name, url, textModels, embeddingModels, speechModels, contextWindow}.
    Q_PROPERTY(QVariantList localServers READ localServers NOTIFY localServersChanged)
    Q_PROPERTY(bool findingLocal READ findingLocal NOTIFY localServersChanged)
    Q_PROPERTY(QString localError READ localError NOTIFY localServersChanged)
    Q_PROPERTY(bool testingLocal READ testingLocal NOTIFY localServersChanged)
    Q_PROPERTY(QString localTestResult READ localTestResult NOTIFY localServersChanged)

public:
    // The key is read from `keys` before this returns, as commands need it.
    AiServices(Ai::Provider *provider, KeyStore *keys = nullptr, const QString &databaseConnection = {},
               QObject *parent = nullptr);
    ~AiServices() override;

    // Registers an additional cloud provider ("openai", "anthropic", "openrouter", ...).
    // Loads its persisted model override and any matching environment/keyring key.
    void registerCloudProvider(const QString &id, Ai::Provider *provider);
    Ai::Provider *cloudProviderById(const QString &id) const;

    // The window's way: keys arrive from `keys` when they answer, which
    // a keyring starting up (or waiting to be unlocked) can take a while to.
    void lookUpKeyIn(KeyStore *keys);

    Ai::Provider *provider() const { return m_provider; }
    Ai::TextModel *text() const { return (m_provider && m_provider->hasKey()) ? m_provider->text() : nullptr; }
    Ai::SpeechSynthesizer *speech() const { return (m_provider && m_provider->hasKey()) ? m_provider->speech() : nullptr; }

    // Built-in voices (made on this computer) beside the cloud provider.
    void setLocalSpeech(Ai::Provider *local) { m_local = local; }
    static bool isBuiltinVoice(const QString &voice) { return voice.startsWith(QStringLiteral("builtin:")); }
    // A Studio voice: made by the model server on this computer.
    static bool isStudioVoice(const QString &voice) { return voice.startsWith(QStringLiteral("studio:")); }
    static bool isOpenAiVoice(const QString &voice) { return voice.startsWith(QStringLiteral("openai:")); }
    static bool isElevenLabsVoice(const QString &voice) { return voice.startsWith(QStringLiteral("elevenlabs:")); }
    // Made here (free, one at a time): built-in and Studio voices.
    static bool isOnThisComputer(const QString &voice) { return isBuiltinVoice(voice) || isStudioVoice(voice); }
    static QString cloudProviderIdForVoice(const QString &voice);
    // Who speaks in a voice: the built-in voices for theirs, the local
    // server for Studio ones, or the matching cloud voice provider regardless
    // of the active Text AI provider.
    Ai::Provider *providerFor(const QString &voice) const;
    Ai::SpeechSynthesizer *speechFor(const QString &voice) const;
    Ai::SpeechSynthesizer *speechForProvider(const QString &providerId) const;
    Ai::VoiceDesigner *voiceDesignerFor(const QString &providerId) const;
    Q_INVOKABLE bool canSpeakWith(const QString &voice) const {
        const Ai::SpeechSynthesizer *speaker = speechFor(voice);
        return speaker && speaker->canSpeak(voice);
    }
    Q_INVOKABLE bool canSpeakWithProvider(const QString &providerId) const;
    Q_INVOKABLE bool canDesignVoicesFor(const QString &providerId) const;
    Ai::VoiceDesigner *voiceDesigner() const {
        return (m_provider && m_provider->hasKey()) ? m_provider->voiceDesigner() : nullptr;
    }
    void setDefaultVoiceForProvider(const QString &providerId, const QString &voiceId);
    QString defaultVoiceForProvider(const QString &providerId) const;
    // Pictures: decoupled cloud illustration provider (OpenAI GPT-Image or Gemini).
    // Returns nullptr in strict local mode or when Pictures is overridden to local.
    Ai::Provider *imageProvider() const;
    Ai::Provider *imagePromptProvider() const;
    Ai::ImageGenerator *images() const;

    // --- Routing: which model does a feature's text work --------------------
    // Features: "director", "casting", "define", "translate", "whoswho",
    // "cast" (quick, structured work, fine on small local models) and
    // "explain", "recap", "ask" (careful work, cloud unless local).
    void setLocalModels(LocalModels *local);
    LocalModels *localModels() const { return m_localModels; }
    Ai::TextModel *textFor(const QString &feature) const;
    Ai::Provider *textProviderFor(const QString &feature) const;
    // Finding passages by meaning: the local embedder when routed there.
    Ai::Embedder *embedder() const;
    Ai::Provider *embedderProvider() const;
    // "cloud", "local", or "" when nothing can do it.
    Q_INVOKABLE QString routeFor(const QString &feature) const;
    // For the reader: where a feature's work happens, in a few words.
    Q_INVOKABLE QString whereFor(const QString &feature) const;
    // A feature's own route ("cloud", "local", or "" to follow the preset).
    Q_INVOKABLE QString overrideFor(const QString &feature) const;
    Q_INVOKABLE void setOverride(const QString &feature, const QString &route);
    static bool isCareful(const QString &feature);
    QString preset() const;
    void setPreset(const QString &preset);
    bool hasLocal() const;
    bool localIsLoopback() const;
    bool localAllowLan() const { return m_localAllowLan; }
    void setLocalAllowLan(bool allow);
    QString localName() const;
    QString localUrl() const;
    QString localTextModel() const;
    QString localEmbeddingModel() const;
    QString localSpeechModel() const;
    Q_INVOKABLE QString localModelsSummary() const;
    static QString friendlyModelTitle(const QString &model);
    int localContextWindow() const;
    int overrideCount() const { return int(m_overrides.size()); }
    Q_INVOKABLE void clearOverrides();
    QVariantList localServers() const { return m_localServers; }
    bool findingLocal() const { return m_findingLocal; }
    QString localError() const { return m_localError; }
    bool testingLocal() const { return m_testingLocal; }
    QString localTestResult() const { return m_localTestResult; }
    // Looks for model servers on this computer (and at `url`, if given).
    Q_INVOKABLE void findLocal(const QString &url = {});
    // Tests connectivity to the currently configured local model server.
    Q_INVOKABLE void testLocal();
    // Uses a server and its models ("" for a role it won't have).
    Q_INVOKABLE void useLocal(const QString &kind, const QString &url, const QString &textModel,
                              const QString &embeddingModel, const QString &speechModel = {});
    Q_INVOKABLE void forgetLocal();

    QString cloudProvider() const { return m_cloudProviderId; }
    void setCloudProvider(const QString &id);
    QVariantList cloudProviders() const;
    QString cloudVoiceProvider() const { return m_cloudVoiceProviderId; }
    void setCloudVoiceProvider(const QString &id);
    QVariantList cloudVoiceProviders() const;
    bool hasAnyCloudSpeechKey() const;
    QString cloudImageProvider() const { return m_savedCloudImageProvider; }
    void setCloudImageProvider(const QString &id);
    QVariantList cloudImageProviders() const;
    bool hasAnyCloudImageKey() const;
    QString activeImageProviderName() const;
    QString elevenLabsModel() const { return m_elevenLabsModel; }
    void setElevenLabsModel(const QString &model);
    QString cloudModel() const;
    void setCloudModel(const QString &model);

    bool hasKey() const { return m_provider && m_provider->hasKey(); }
    bool checking() const;
    bool connected() const;
    bool checkFailed() const;
    QString status() const;
    QString maskedKey() const;
    QString providerName() const;
    QString privacyNote() const { return m_provider ? m_provider->privacyNote() : QString(); }
    QString keyLocation() const;
    bool keyFromEnvironment() const;
    QString textModel() const;
    QString speechModel() const;
    bool canSpeak() const { return speech() != nullptr; }
    bool canDesignVoices() const { return voiceDesigner() != nullptr; }
    double spentThisMonth() const;
    double budget() const { return m_budget; }
    void setBudget(double budget);
    bool unlimitedBudget() const { return m_unlimitedBudget; }
    void setUnlimitedBudget(bool unlimited);
    QVariantList usageThisMonth() const;
    Q_INVOKABLE void resetUsageThisMonth();

    // Checks a key with the active (or specified) provider, and keeps it in the keyring if it works.
    Q_INVOKABLE void setKey(const QString &key);
    Q_INVOKABLE void forgetKey();
    Q_INVOKABLE void setKeyFor(const QString &providerId, const QString &key);
    Q_INVOKABLE void forgetKeyFor(const QString &providerId);
    Q_INVOKABLE QString maskedKeyFor(const QString &providerId) const;
    Q_INVOKABLE void check();
    Q_INVOKABLE void checkFor(const QString &providerId);

    static QString envVarForProvider(const QString &providerId);
    static QString consoleUrlForProvider(const QString &providerId);
    static QString displayNameForProvider(const QString &providerId, const Ai::Provider *provider = nullptr);

    // A sentence for the reader about what went wrong.
    Q_INVOKABLE QString describe(int errorKind, const QString &detail = {}) const;
    Q_INVOKABLE QString describeForProvider(const QString &providerId, int errorKind, const QString &detail = {}) const;
    QString describeFor(const Ai::Provider *provider, int errorKind, const QString &detail = {}) const;
    Q_INVOKABLE double listeningCost(double minutes, bool economy = false, bool flex = false) const;
    Q_INVOKABLE double listeningCostFor(const QString &voice, double minutes, bool economy = false,
                                        bool flex = false) const;
    Q_INVOKABLE bool fitsBudget(double cost) const;
    double reservedBudget() const { return m_reservedUsd; }

    // Every request goes through here, so its use is counted when it ends and
    // its estimated cloud spend is reserved while in flight.
    void track(Ai::Reply *reply, bool flex = false, double estimatedCost = -1.0);
    AiUsageLedger &ledger() { return m_ledger; }

signals:
    void changed();
    void usageChanged();
    void keyChecked(bool ok, const QString &message);
    void routingChanged();
    void localServersChanged();

private:
    struct CloudEntry {
        QString id;
        Ai::Provider *provider = nullptr;
        // The key as the keyring has it, to go back to when a new one fails.
        QString savedKey;
        // The currently verified active key (kept in sync even when keyring storage fails).
        QString activeKey;
        bool fromEnvironment = false;
        bool preferKeyring = false;
        bool connected = false;
        bool checking = false;
        bool checkFailed = false;
        // A key typed or forgotten here outranks a lookup still under way.
        bool keyChangedHere = false;
        bool lookupStarted = false;
        int keyGeneration = 0;
        QPointer<Ai::Reply> keyCheckReply;
        QString status;
        QString modelOverride;
    };

    CloudEntry *activeEntry();
    const CloudEntry *activeEntry() const;
    void applyModelOverride(const CloudEntry &entry);
    void startKeyLookup(CloudEntry &entry);
    void syncCloudVoiceProvider();
    bool localAllowedInStrictLocalMode() const;

    Ai::Provider *m_provider = nullptr;
    QString m_cloudProviderId;
    QString m_savedCloudProvider;
    bool m_explicitCloudProvider = false;
    QString m_cloudVoiceProviderId;
    QString m_savedCloudVoiceProvider;
    bool m_explicitCloudVoiceProvider = false;
    QString m_savedCloudImageProvider;
    QString m_openAiImageModel;
    QString m_openAiImageQuality;
    QString m_openAiImageComplexity;
    QString m_elevenLabsModel = QStringLiteral("eleven_multilingual_v2");
    QHash<QString, QString> m_defaultProviderVoices;
    bool m_asyncKeyLookup = false;
    QHash<QString, CloudEntry> m_cloudEntries;
    QStringList m_cloudOrder;
    Ai::Provider *m_local = nullptr;
    LocalModels *m_localModels = nullptr;
    ServerFinder *m_finder = nullptr;
    QVariantList m_localServers;
    bool m_findingLocal = false;
    QUrl m_requestedLocalUrl;
    QString m_localError;
    bool m_testingLocal = false;
    QString m_localTestResult;
    int m_localTestGen = 0;
    QPointer<Ai::Reply> m_localTestReply;
    QElapsedTimer m_localTestClock;
    KeyStore *m_keys = nullptr;
    AiUsageLedger m_ledger;
    double m_budget = 10;
    bool m_unlimitedBudget = false;
    double m_reservedUsd = 0.0;
    QHash<quint64, double> m_reservations;
    quint64 m_nextReservationId = 1;
    mutable double m_spentCache = -1;
    mutable QDate m_spentMonth;
    mutable qint64 m_spentDataVersion = -1;
    mutable qint64 m_spentLocalVersion = -1;
    QString m_preset;
    bool m_localAllowLan = false;
    QHash<QString, QString> m_overrides;
};

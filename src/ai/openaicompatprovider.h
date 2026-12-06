#pragma once

#include "ai/ai.h"

#include <QHash>
#include <QNetworkAccessManager>
#include <QString>
#include <QUrl>

class QNetworkReply;

// OpenAI-compatible cloud AI provider supporting:
//   - OpenAI (`https://api.openai.com/v1`): text, vision, embeddings, TTS, GPT-Image-2.6
//   - OpenRouter (`https://openrouter.ai/api/v1`): text, vision, custom model slugs,
//     with required `HTTP-Referer` and `X-Title` headers
//   - Custom HTTPS OpenAI-compatible cloud endpoints (`setBaseUrl` strictly enforces HTTPS)
// Strictly headless-safe (QtCore + QtNetwork only).
class OpenAiCompatProvider : public Ai::Provider,
                             public Ai::TextModel,
                             public Ai::Embedder,
                             public Ai::SpeechSynthesizer,
                             public Ai::VoiceDesigner,
                             public Ai::ImageGenerator {
    Q_OBJECT

public:
    enum class Preset { OpenAi, OpenRouter, Custom };
    Q_ENUM(Preset)

    explicit OpenAiCompatProvider(Preset preset, QObject *parent = nullptr, const QUrl &endpointOverride = {});

    Preset preset() const { return m_preset; }
    QUrl baseUrl() const { return m_baseUrl; }
    // Sets a cloud endpoint URL. Strictly requires https:// with a non-empty host
    // and no embedded credentials (Authorization: Bearer header is used exclusively).
    bool setBaseUrl(const QUrl &url);
    static bool isHttpsEndpointUrl(const QUrl &url);

    // Optional model overrides (empty reverts to the preset default).
    void setTextModel(const QString &model);
    QString textModelOverride() const { return m_modelOverride; }
    QString defaultTextModel() const { return m_textModel; }
    void setEmbeddingModel(const QString &model) { m_embeddingModel = model.trimmed(); }
    void setSpeechModel(const QString &model) { m_speechModel = model.trimmed(); }
    void setImageModel(const QString &model);
    void setImageQuality(const QString &quality);
    void setImageComplexity(const QString &complexity);
    QString imageQuality() const { return m_imageQuality; }
    QString imageComplexity() const { return m_imageComplexity; }
    // Optional OpenAI organization/project scoping headers (applied when the
    // active key comes from environment configuration).
    void setOrganization(const QString &org);
    void setProject(const QString &project);

    // Bounds the maximum buffered response size for non-speech replies (clamped to
    // [1024, OpenAiWire::kMaxSpeechBodyBytes]); defaults to OpenAiWire::kMaxTextBodyBytes.
    void setMaxBodyBytes(qsizetype bytes);
    qsizetype maxBodyBytes() const { return m_maxBodyBytes; }

    QString id() const override;
    QString name() const override;
    QString privacyNote() const override;
    bool isLocal() const override { return false; }
    bool needsKey() const override { return true; }
    void setKey(const QString &key) override { m_key = key.trimmed(); }
    bool hasKey() const override { return !m_key.isEmpty(); }
    Ai::Reply *check() override;
    Ai::Reply *checkKey(const QString &candidateKey) override;

    Ai::TextModel *text() override { return this; }
    Ai::Embedder *embedder() override { return m_embeddingModel.isEmpty() ? nullptr : this; }
    Ai::SpeechSynthesizer *speech() override { return m_speechModel.isEmpty() ? nullptr : this; }
    Ai::VoiceDesigner *voiceDesigner() override {
        return (m_preset == Preset::OpenAi && !m_speechModel.isEmpty()) ? this : nullptr;
    }
    Ai::ImageGenerator *images() override {
        return (m_preset == Preset::OpenAi && !m_imageModel.isEmpty()) ? this : nullptr;
    }

    Ai::Reply *generate(const Ai::TextRequest &request) override;
    QString textModelName(bool fast) const override;
    bool supportsSchema() const override { return true; }
    int contextWindow(bool fast = false) const override;

    Ai::Reply *embed(const QStringList &texts, bool query) override;
    QString embeddingModelName() const override { return m_embeddingModel; }

    Ai::Reply *synthesize(const Ai::SpeechRequest &request) override;
    Ai::Reply *listVoices(const QString &language) override;
    QString speechModelName(bool economy) const override;
    bool supportsStyle() const override;
    bool supportsStreaming() const override { return m_preset == Preset::OpenAi && !m_speechModel.isEmpty(); }

    // Local instructions-backed Voice Designer (persisted in SQLite designed_voices
    // by VoiceCatalog and hydrated via registerDesignedPersona on startup).
    struct DesignedPersona {
        QString baseVoice;
        QString instructions;
    };
    void registerDesignedPersona(const QString &voiceId, const QString &baseVoice, const QString &instructions);
    void unregisterDesignedPersona(const QString &voiceId);
    void clearDesignedPersonas();

    Ai::Reply *design(const Ai::VoiceDesign &voice) override;
    Ai::Reply *forget(const QString &voiceId) override;

    Ai::Reply *generateImage(const Ai::ImageRequest &request) override;
    QString imageModelName() const override { return m_imageModel; }
    double imageCost() const override;

    static QJsonObject chatBody(const Ai::TextRequest &request, const QString &model, Preset preset = Preset::OpenAi);
    static QList<Ai::Voice> builtinOpenAiVoices();
    static bool isBuiltinOpenAiVoiceName(const QString &voice);
    static bool supportsSpeechLanguage(const QString &language);
    static QString pickBaseVoice(const Ai::VoiceDesign &voice);
    static QString buildPersonaInstructions(const Ai::VoiceDesign &voice);

private:
    QNetworkRequest makeRequest(const QString &path, const QString &keyOverride = {}, int timeoutMs = 90000,
                                bool jsonContentType = true) const;
    QNetworkReply *send(const QByteArray &method, const QString &path, const QJsonObject &body = {},
                        const QString &keyOverride = {}, int timeoutMs = 90000);

    QNetworkAccessManager m_network;
    Preset m_preset;
    QUrl m_baseUrl;
    QString m_key;
    QString m_organization;
    QString m_project;
    QString m_textModel;
    QString m_fastModel;
    QString m_modelOverride;
    QString m_embeddingModel;
    QString m_speechModel;
    QString m_imageModel;
    QString m_imageQuality = QStringLiteral("medium");
    QString m_imageComplexity = QStringLiteral("high");
    qsizetype m_maxBodyBytes;
    QHash<QString, DesignedPersona> m_designedPersonas;
};

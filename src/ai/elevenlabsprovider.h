#pragma once

#include "ai/ai.h"

#include <QJsonObject>
#include <QList>
#include <QNetworkAccessManager>
#include <QString>
#include <QUrl>

class QNetworkReply;

// ElevenLabs cloud speech & Voice Design provider (`https://api.elevenlabs.io/v1`).
// Supports real-time chunked 24 kHz PCM streaming (with automatic 16 kHz fallback
// for Free-tier keys), cross-clip previous_text/next_text prosody continuity,
// standard (`eleven_multilingual_v2` / `eleven_v3`) and economy (`eleven_flash_v2_5`)
// models, `/v2/voices` catalog (with `/v1/voices` fallback), and preview-before-save
// Voice Design (`/v1/text-to-voice/design` -> `/v1/text-to-voice` -> DELETE).
// Strictly headless-safe (QtCore + QtNetwork only).
class ElevenLabsProvider : public Ai::Provider,
                           public Ai::SpeechSynthesizer,
                           public Ai::VoiceDesigner {
    Q_OBJECT

public:
    static constexpr qsizetype kMaxTextBodyBytes = 4 * 1024 * 1024;
    static constexpr qsizetype kMaxSpeechBodyBytes = 32 * 1024 * 1024;

    explicit ElevenLabsProvider(QObject *parent = nullptr, const QUrl &endpointOverride = {});

    QUrl baseUrl() const { return m_baseUrl; }
    static bool isHttpsEndpointUrl(const QUrl &url);

    // Configures the standard narration model ("eleven_multilingual_v2" default,
    // or "eleven_v3" for maximum expressiveness).
    void setStandardModel(const QString &model);
    QString standardModel() const { return m_standardModel; }
    QString economyModel() const { return m_economyModel; }

    bool usePcm16Fallback() const { return m_usePcm16Fallback; }
    void setUsePcm16Fallback(bool fallback) { m_usePcm16Fallback = fallback; }

    void setMaxBodyBytes(qsizetype bytes);
    qsizetype maxBodyBytes() const { return m_maxBodyBytes; }

    QString id() const override { return QStringLiteral("elevenlabs"); }
    QString name() const override { return QStringLiteral("ElevenLabs"); }
    QString privacyNote() const override;
    bool isLocal() const override { return false; }
    bool needsKey() const override { return true; }
    void setKey(const QString &key) override;
    bool hasKey() const override { return !m_key.isEmpty(); }
    Ai::Reply *check() override;
    Ai::Reply *checkKey(const QString &candidateKey) override;

    Ai::SpeechSynthesizer *speech() override { return this; }
    Ai::VoiceDesigner *voiceDesigner() override { return this; }

    Ai::Reply *synthesize(const Ai::SpeechRequest &request) override;
    Ai::Reply *listVoices(const QString &language) override;
    QString speechModelName(bool economy) const override;
    bool supportsStyle() const override { return true; }
    bool supportsStreaming() const override { return true; }

    Ai::Reply *design(const Ai::VoiceDesign &voice) override;
    bool supportsPreviewSelection() const override { return true; }
    Ai::Reply *savePreview(const Ai::VoiceDesign &voice, const QString &generatedVoiceId) override;
    Ai::Reply *forget(const QString &voiceId) override;

    // Wire helpers exposed for unit testing.
    static bool isValidVoiceId(const QString &rawId);
    static QString stripVoicePrefix(const QString &voiceId);
    static QString buildVoiceDescription(const Ai::VoiceDesign &voice);
    static QString buildDesignSampleText(const Ai::VoiceDesign &voice);
    static QJsonObject speechBody(const Ai::SpeechRequest &request, const QString &model);
    static QJsonObject designBody(const Ai::VoiceDesign &voice, const QString &model);
    static QJsonObject savePreviewBody(const Ai::VoiceDesign &voice, const QString &generatedVoiceId);
    static QList<Ai::Voice> parseVoices(const QJsonObject &json);
    static Ai::Voice parseVoice(const QJsonObject &json);
    static Ai::Error parseError(int status, const QByteArray &body, bool operationCanceled,
                                const QString &networkErrorString = {}, int retryAfterSeconds = 0);

private:
    QUrl buildUrl(const QString &path) const;
    QNetworkReply *send(const QByteArray &method, const QString &path, const QJsonObject &body = {},
                        const QString &keyOverride = {});
    QString designModelName() const;

    QNetworkAccessManager m_network;
    QUrl m_baseUrl;
    QString m_key;
    QString m_standardModel = QStringLiteral("eleven_multilingual_v2");
    QString m_economyModel = QStringLiteral("eleven_flash_v2_5");
    bool m_usePcm16Fallback = false;
    qsizetype m_maxBodyBytes = kMaxTextBodyBytes;
};

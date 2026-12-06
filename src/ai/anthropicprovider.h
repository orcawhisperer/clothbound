#pragma once

#include "ai/ai.h"

#include <QNetworkAccessManager>
#include <QString>
#include <QUrl>

class QNetworkReply;

// Anthropic Messages API cloud provider (`https://api.anthropic.com/v1/messages`).
// Supports text streaming (SSE), multimodal base64 image vision (PDF Snip), and
// schema-guided JSON extraction via cleanText(). Returns nullptr for speech(),
// embedder(), voiceDesigner(), and images() so AiServices routes speech to
// offline voices and search to FTS5 / local embeddings.
// Strictly headless-safe (QtCore + QtNetwork only).
class AnthropicProvider : public Ai::Provider, public Ai::TextModel {
    Q_OBJECT

public:
    explicit AnthropicProvider(QObject *parent = nullptr, const QUrl &endpointOverride = {});

    QUrl baseUrl() const { return m_baseUrl; }
    void setTextModel(const QString &model);
    QString textModelOverride() const { return m_modelOverride; }
    QString defaultTextModel() const { return m_textModel; }
    // Optional Anthropic workspace header (applied when key is sourced from env).
    void setWorkspaceId(const QString &workspaceId);

    void setMaxBodyBytes(qsizetype bytes);
    qsizetype maxBodyBytes() const { return m_maxBodyBytes; }

    QString id() const override { return QStringLiteral("anthropic"); }
    QString name() const override { return QStringLiteral("Anthropic"); }
    QString privacyNote() const override;
    bool isLocal() const override { return false; }
    bool needsKey() const override { return true; }
    void setKey(const QString &key) override { m_key = key.trimmed(); }
    bool hasKey() const override { return !m_key.isEmpty(); }
    Ai::Reply *check() override;
    Ai::Reply *checkKey(const QString &candidateKey) override;

    Ai::TextModel *text() override { return this; }
    Ai::SpeechSynthesizer *speech() override { return nullptr; }
    Ai::VoiceDesigner *voiceDesigner() override { return nullptr; }
    Ai::Embedder *embedder() override { return nullptr; }
    Ai::ImageGenerator *images() override { return nullptr; }

    Ai::Reply *generate(const Ai::TextRequest &request) override;
    QString textModelName(bool fast) const override;
    bool supportsSchema() const override { return true; }
    int contextWindow(bool fast = false) const override {
        Q_UNUSED(fast);
        return 200000;
    }

    // Wire helpers exposed for unit testing.
    static QJsonObject messagesBody(const Ai::TextRequest &request, const QString &model);
    static QString cleanText(const QString &text, bool json);
    static Ai::Error parseError(int status, const QByteArray &body, bool operationCanceled,
                                const QString &networkErrorString = {}, int retryAfterSeconds = 0);

private:
    QNetworkReply *send(const QByteArray &method, const QString &path, const QJsonObject &body = {},
                        const QString &keyOverride = {});

    QNetworkAccessManager m_network;
    QUrl m_baseUrl;
    QString m_key;
    QString m_workspaceId;
    QString m_textModel = QStringLiteral("claude-sonnet-4-5");
    QString m_fastModel = QStringLiteral("claude-haiku-4-5");
    QString m_modelOverride;
    qsizetype m_maxBodyBytes;
};

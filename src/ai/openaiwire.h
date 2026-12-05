#pragma once

#include "ai/ai.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QUrl>

// Shared OpenAI-compatible wire helpers used by both LocalModels and
// OpenAiCompatProvider (plus cleanText() reused by AnthropicProvider):
//   - /v1/chat/completions request & SSE delta/usage parsing
//   - multimodal image_url data-URI content parts
//   - JSON-schema response_format & strict-schema normalization
//   - /v1/embeddings request & index-ordered vector parsing
//   - /v1/audio/speech request body
//   - incremental <think>...</think> stream filter and post-processing cleanText()
// Strictly headless-safe: depends only on QtCore / QtNetwork-free JSON & URL types.
namespace OpenAiWire {

inline constexpr qsizetype kMaxTextBodyBytes = 16 * 1024 * 1024;
inline constexpr qsizetype kMaxSpeechBodyBytes = 64 * 1024 * 1024;

struct ChatBodyOptions {
    bool includeStreamUsage = true;
    bool disableThinkingKwarg = false;
    bool strictSchema = true;
    bool normalizeStrictSchema = false;
    QString schemaName = QStringLiteral("answer");
};

struct ChatChunk {
    QString delta;
    bool done = false;
    bool hasUsage = false;
    Ai::Usage usage;
    bool hasError = false;
    Ai::Error error;
};

struct EmbeddingsResult {
    QList<QList<float>> vectors;
    Ai::Usage usage;
};

// Joins a base URL (e.g. https://api.openai.com/v1 or http://127.0.0.1:8080/proxy)
// with a relative API path (e.g. /chat/completions or /v1/chat/completions)
// without duplicating a trailing /v1 segment or introducing double slashes.
QUrl joinEndpointUrl(const QUrl &baseUrl, const QString &relativePath);

// Normalizes a JSON schema recursively for OpenAI strict structured outputs
// (ensuring object schemas specify `"additionalProperties": false`).
QJsonObject normalizeStrictSchema(const QJsonObject &schema);

// Builds an OpenAI `image_url` data-URI content part for multimodal vision.
QJsonObject imageUrlPart(const QByteArray &imageBytes, const QString &mimeType = {});

// Builds the OpenAI `messages` array (optional system message + conversation turns +
// optional image attached to the last user turn).
QJsonArray buildChatMessages(const Ai::TextRequest &request);

// Builds an OpenAI `/v1/chat/completions` request payload.
QJsonObject chatBody(const Ai::TextRequest &request, const QString &model, const ChatBodyOptions &options = {});

// Builds an OpenAI `/v1/embeddings` request payload.
QJsonObject embeddingsBody(const QStringList &inputs, const QString &model);

// Builds an OpenAI `/v1/audio/speech` request payload.
QJsonObject speechBody(const QString &model, const QString &text, const QString &voice,
                       const QString &instructions = {}, const QString &responseFormat = QStringLiteral("wav"));

// Parses one OpenAI SSE `data:` frame or a non-streaming chat completion JSON body.
ChatChunk parseChatChunk(const QByteArray &data);

// Parses an OpenAI `/v1/embeddings` JSON response, preserving requested `index` order.
EmbeddingsResult parseEmbeddingsResponse(const QJsonObject &json);

// Extracts model IDs from an OpenAI `/v1/models` (`data[].id`) or Ollama (`models[].name`) body.
QStringList parseModelIds(const QJsonObject &json);

// Maps HTTP status + OpenAI-style JSON error body + QNetworkReply::NetworkError into Ai::Error.
// `networkError` is `int(QNetworkReply::NetworkError)`; `operationCanceled` matches
// `QNetworkReply::OperationCanceledError`.
Ai::Error parseHttpError(int status, const QByteArray &body, bool operationCanceled, const QString &networkErrorString,
                         const QString &providerName, int retryAfterSeconds = 0);

// Strips reasoning `<think>...</think>` blocks and (when `json` is true) unwraps
// markdown code fences or prose around the outer JSON object.
QString cleanText(const QString &text, bool json);

// Incremental O(1) filter that strips a leading `<think>...</think>` block even
// when opening or closing tags are split across streamed SSE/NDJSON tokens.
class ThinkFilter {
public:
    QString feed(const QString &delta);
    QString flush();
    void reset();

private:
    enum State { Pending, Inside, Done };
    State m_state = Pending;
    QString m_buf;
    bool m_trimLeading = false;
};

}  // namespace OpenAiWire

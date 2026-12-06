#include "ai/anthropicprovider.h"

#include "ai/openaiwire.h"
#include "ai/sseparser.h"

#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMetaObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>

namespace {

constexpr char kAnthropicVersion[] = "2023-06-01";

bool isValidEndpointOverride(const QUrl &url) {
    if (!url.isValid() || url.isEmpty() || url.host().isEmpty() || !url.userInfo().isEmpty())
        return false;
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("https"))
        return true;
    if (scheme == QLatin1String("http")) {
        const QString host = url.host().toLower();
        if (host == QLatin1String("localhost") || host == QLatin1String("localhost."))
            return true;
        const QHostAddress addr(host);
        return !addr.isNull() && addr.isLoopback();
    }
    return false;
}

QUrl sanitizeBaseUrl(const QUrl &url) {
    QUrl clean = url.adjusted(QUrl::RemoveQuery | QUrl::RemoveFragment | QUrl::StripTrailingSlash);
    QString path = clean.path();
    while (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    clean.setPath(path);
    return clean;
}

QString normalizeImageMediaType(const QString &mimeType) {
    const QString lower = mimeType.trimmed().toLower();
    if (lower == QLatin1String("image/jpeg") || lower == QLatin1String("image/jpg"))
        return QStringLiteral("image/jpeg");
    if (lower == QLatin1String("image/webp"))
        return QStringLiteral("image/webp");
    if (lower == QLatin1String("image/gif"))
        return QStringLiteral("image/gif");
    return QStringLiteral("image/png");
}

int retryAfterFrom(const QNetworkReply *reply) {
    if (!reply)
        return 0;
    bool ok = false;
    const int secs = reply->rawHeader("Retry-After").trimmed().toInt(&ok);
    return (ok && secs > 0) ? secs : 0;
}

void mergeAnthropicUsage(Ai::Usage &target, const QJsonObject &usage) {
    if (usage.isEmpty())
        return;
    const qint64 inputRaw = usage.value(QStringLiteral("input_tokens")).toInteger(-1);
    const qint64 cacheRead = usage.value(QStringLiteral("cache_read_input_tokens")).toInteger(-1);
    const qint64 cacheCreate = usage.value(QStringLiteral("cache_creation_input_tokens")).toInteger(-1);
    if (inputRaw >= 0 || cacheRead >= 0 || cacheCreate >= 0) {
        const qint64 cached = cacheRead >= 0 ? cacheRead : target.cachedTokens;
        const qint64 uncached = (inputRaw >= 0 ? inputRaw : 0) + (cacheCreate >= 0 ? cacheCreate : 0);
        target.cachedTokens = cached;
        target.inputTokens = uncached + cached;
    }
    const qint64 outputRaw = usage.value(QStringLiteral("output_tokens")).toInteger(-1);
    if (outputRaw >= 0)
        target.outputTokens = outputRaw;
}

class ImmediateErrorReply : public Ai::Reply {
public:
    ImmediateErrorReply(Ai::Error error, QObject *parent) : Ai::Reply(parent) {
        QPointer<ImmediateErrorReply> self(this);
        QMetaObject::invokeMethod(
            this,
            [self, err = std::move(error)]() {
                if (self)
                    self->finish(err);
            },
            Qt::QueuedConnection);
    }
    void abort() override { finish({Ai::Error::Cancelled, QStringLiteral("Cancelled."), 0}); }
};

class AnthropicReply : public Ai::Reply {
public:
    enum Mode { Messages, Check };

    AnthropicReply(QNetworkReply *reply, Mode mode, const QString &model, const QString &feature, bool json,
                   qsizetype bodyCap, QObject *parent)
        : Ai::Reply(parent), m_reply(reply), m_mode(mode), m_json(json), m_bodyCap(bodyCap) {
        m_model = model;
        m_feature = feature;
        reply->setParent(this);
        connect(reply, &QNetworkReply::readyRead, this, &AnthropicReply::onReadyRead);
        connect(reply, &QNetworkReply::finished, this, &AnthropicReply::onFinished);
    }

    void abort() override {
        m_aborted = true;
        abortAndFinish({Ai::Error::Cancelled, QStringLiteral("Cancelled."), 0});
    }

private:
    void abortAndFinish(const Ai::Error &error) {
        if (m_reply) {
            m_reply->disconnect(this);
            if (m_reply->isRunning())
                m_reply->abort();
        }
        finish(error);
    }
    int status() const { return m_reply ? m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() : 0; }
    bool isHttpSuccess() const {
        const int code = status();
        return code >= 200 && code < 300;
    }
    bool streaming() const {
        return m_reply &&
               m_reply->header(QNetworkRequest::ContentTypeHeader).toString().contains(QLatin1String("event-stream"),
                                                                                       Qt::CaseInsensitive);
    }

    void onReadyRead() {
        if (m_aborted || isFinished() || !m_reply)
            return;
        const QByteArray chunk = m_reply->readAll();
        if (chunk.isEmpty())
            return;
        const int code = status();
        const bool isStream = (m_mode == Messages && code >= 200 && code < 300 && streaming());
        if (isStream) {
            m_streamingSse = true;
            m_streamBytes += chunk.size();
            if (m_streamBytes > m_bodyCap) {
                abortAndFinish({Ai::Error::Server, QStringLiteral("Anthropic response exceeded size limit."), 0});
                return;
            }
            for (const SseParser::Event &event : m_sse.feed(chunk)) {
                handleSseEvent(event);
                if (isFinished())
                    return;
            }
            if (m_sse.overflowed()) {
                abortAndFinish({Ai::Error::Server, QStringLiteral("Anthropic stream frame exceeded size limit."), 0});
            }
            return;
        }
        if (chunk.size() > m_bodyCap || m_body.size() > m_bodyCap - chunk.size()) {
            m_body.clear();
            abortAndFinish({Ai::Error::Server, QStringLiteral("Anthropic response exceeded size limit."), 0});
            return;
        }
        m_body.append(chunk);
    }

    void handleSseEvent(const SseParser::Event &event) {
        const QJsonObject data = QJsonDocument::fromJson(event.data).object();
        if (data.isEmpty())
            return;
        const QByteArray type = !event.name.isEmpty() ? event.name : data.value(QStringLiteral("type")).toString().toUtf8();
        if (type == "message_start") {
            mergeAnthropicUsage(m_usage,
                                data.value(QStringLiteral("message")).toObject().value(QStringLiteral("usage")).toObject());
        } else if (type == "content_block_delta") {
            const QJsonObject delta = data.value(QStringLiteral("delta")).toObject();
            if (delta.value(QStringLiteral("type")).toString() == QLatin1String("text_delta")) {
                const QString text = delta.value(QStringLiteral("text")).toString();
                if (!text.isEmpty()) {
                    if (m_raw.size() + text.size() > m_bodyCap) {
                        abortAndFinish({Ai::Error::Server, QStringLiteral("Anthropic response exceeded size limit."), 0});
                        return;
                    }
                    m_raw += text;
                    addText(text);
                }
            }
        } else if (type == "message_delta") {
            mergeAnthropicUsage(m_usage, data.value(QStringLiteral("usage")).toObject());
            const QString stopReason =
                data.value(QStringLiteral("delta")).toObject().value(QStringLiteral("stop_reason")).toString();
            if (!stopReason.isEmpty())
                m_seenStopReason = true;
        } else if (type == "message_stop") {
            m_streamDone = true;
        } else if (type == "error") {
            m_streamError = AnthropicProvider::parseError(500, event.data, false);
        }
    }

    void onFinished() {
        if (isFinished())
            return;
        if (m_aborted || !m_reply) {
            finish({Ai::Error::Cancelled, QStringLiteral("Cancelled."), 0});
            return;
        }
        const int code = status();
        const QByteArray tail = m_reply->readAll();

        if (code >= 300 && code < 400) {
            finish(AnthropicProvider::parseError(code, {}, false));
            return;
        }

        const bool isStream = (m_mode == Messages && isHttpSuccess() && (m_streamingSse || streaming()));
        if (isStream) {
            m_streamBytes += tail.size();
            if (m_streamBytes > m_bodyCap) {
                finish({Ai::Error::Server, QStringLiteral("Anthropic response exceeded size limit."), 0});
                return;
            }
            if (!tail.isEmpty()) {
                for (const SseParser::Event &event : m_sse.feed(tail)) {
                    handleSseEvent(event);
                    if (isFinished())
                        return;
                }
            }
            if (m_reply->error() == QNetworkReply::NoError && !m_sse.overflowed()) {
                for (const SseParser::Event &event : m_sse.finish())
                    handleSseEvent(event);
            }
            if (isFinished())
                return;
            if (m_sse.overflowed()) {
                finish({Ai::Error::Server, QStringLiteral("Anthropic stream frame exceeded size limit."), 0});
                return;
            }
            if (m_streamError) {
                finish(m_streamError);
                return;
            }
            if (m_reply->error() != QNetworkReply::NoError && !m_streamDone) {
                finish(AnthropicProvider::parseError(0, {},
                                                     m_reply->error() == QNetworkReply::OperationCanceledError,
                                                     m_reply->errorString()));
                return;
            }
            if (!m_streamDone && !m_seenStopReason) {
                finish({Ai::Error::Offline, QStringLiteral("The connection ended before the answer finished."), 0});
                return;
            }
            finalizeMessages();
            return;
        }

        if (tail.size() > m_bodyCap || m_body.size() > m_bodyCap - tail.size()) {
            m_body.clear();
            finish({Ai::Error::Server, QStringLiteral("Anthropic response exceeded size limit."), 0});
            return;
        }
        m_body.append(tail);
        const QByteArray body = std::move(m_body);
        m_body.clear();

        if (!isHttpSuccess() || m_reply->error() != QNetworkReply::NoError) {
            finish(AnthropicProvider::parseError(code >= 200 ? code : 0, body,
                                                 m_reply->error() == QNetworkReply::OperationCanceledError,
                                                 m_reply->errorString(),
                                                 code == 429 ? retryAfterFrom(m_reply) : 0));
            return;
        }

        QJsonParseError parseErr;
        const QJsonDocument doc = QJsonDocument::fromJson(body, &parseErr);
        if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
            finish({Ai::Error::Server, QStringLiteral("Anthropic returned an incomplete response."), 0});
            return;
        }
        const QJsonObject json = doc.object();

        if (m_mode == Check) {
            const QStringList ids = OpenAiWire::parseModelIds(json);
            m_result.insert(QStringLiteral("models"), QJsonArray::fromStringList(ids));
            finish();
            return;
        }

        mergeAnthropicUsage(m_usage, json.value(QStringLiteral("usage")).toObject());
        for (const QJsonValue &blockVal : json.value(QStringLiteral("content")).toArray()) {
            const QJsonObject block = blockVal.toObject();
            if (block.value(QStringLiteral("type")).toString() == QLatin1String("text")) {
                const QString text = block.value(QStringLiteral("text")).toString();
                if (!text.isEmpty()) {
                    m_raw += text;
                    addText(text);
                }
            }
        }
        finalizeMessages();
    }

    void finalizeMessages() {
        m_text = AnthropicProvider::cleanText(m_raw, m_json);
        if (m_json) {
            const QJsonDocument doc = QJsonDocument::fromJson(m_text.toUtf8());
            if (!doc.isObject()) {
                finish({Ai::Error::Invalid, QStringLiteral("The model's answer wasn't the JSON asked for."), 0});
                return;
            }
            m_result = doc.object();
        }
        finish();
    }

    QPointer<QNetworkReply> m_reply;
    Mode m_mode;
    bool m_json = false;
    qsizetype m_bodyCap = OpenAiWire::kMaxTextBodyBytes;
    bool m_aborted = false;
    bool m_streamingSse = false;
    bool m_streamDone = false;
    bool m_seenStopReason = false;
    qsizetype m_streamBytes = 0;
    QByteArray m_body;
    SseParser m_sse;
    QString m_raw;
    Ai::Error m_streamError;
};

}  // namespace

AnthropicProvider::AnthropicProvider(QObject *parent, const QUrl &endpointOverride)
    : Ai::Provider(parent),
      m_baseUrl(QStringLiteral("https://api.anthropic.com/v1")),
      m_maxBodyBytes(OpenAiWire::kMaxTextBodyBytes) {
    if (!endpointOverride.isEmpty() && isValidEndpointOverride(endpointOverride))
        m_baseUrl = sanitizeBaseUrl(endpointOverride);
}

void AnthropicProvider::setTextModel(const QString &model) {
    QString clean = model.trimmed();
    clean.remove(QLatin1Char('\r'));
    clean.remove(QLatin1Char('\n'));
    m_modelOverride = clean;
}

void AnthropicProvider::setWorkspaceId(const QString &workspaceId) {
    QString clean = workspaceId.trimmed();
    clean.remove(QLatin1Char('\r'));
    clean.remove(QLatin1Char('\n'));
    m_workspaceId = clean;
}

void AnthropicProvider::setMaxBodyBytes(qsizetype bytes) {
    m_maxBodyBytes = qBound<qsizetype>(1024, bytes, OpenAiWire::kMaxSpeechBodyBytes);
}

QString AnthropicProvider::privacyNote() const {
    return tr("Sends the text it needs to Anthropic with your key. Anthropic API requests aren't used to train its models by default.");
}

QString AnthropicProvider::textModelName(bool fast) const {
    if (!m_modelOverride.isEmpty())
        return m_modelOverride;
    return fast ? m_fastModel : m_textModel;
}

QJsonObject AnthropicProvider::messagesBody(const Ai::TextRequest &request, const QString &model) {
    // Collapse consecutive same-role messages so Anthropic's strict alternating
    // user/assistant turn requirement is always honored.
    struct Turn {
        bool fromUser = true;
        QString text;
    };
    QList<Turn> turns;
    for (const Ai::Message &m : request.messages) {
        if (!turns.isEmpty() && turns.last().fromUser == m.fromUser) {
            if (!turns.last().text.isEmpty() && !m.text.isEmpty())
                turns.last().text += QStringLiteral("\n\n");
            turns.last().text += m.text;
        } else {
            turns.append({m.fromUser, m.text});
        }
    }
    const bool hasImage = !request.imagePng.isEmpty();
    qsizetype lastUserIdx = -1;
    if (hasImage) {
        for (qsizetype i = 0; i < turns.size(); ++i)
            if (turns[i].fromUser)
                lastUserIdx = i;
    }

    const auto imageBlock = [&request] {
        return QJsonObject{
            {QStringLiteral("type"), QStringLiteral("image")},
            {QStringLiteral("source"),
             QJsonObject{{QStringLiteral("type"), QStringLiteral("base64")},
                         {QStringLiteral("media_type"), normalizeImageMediaType(request.imageMimeType)},
                         {QStringLiteral("data"), QString::fromLatin1(request.imagePng.toBase64())}}},
        };
    };

    QJsonArray messages;
    for (qsizetype i = 0; i < turns.size(); ++i) {
        const Turn &t = turns[i];
        const QString role = t.fromUser ? QStringLiteral("user") : QStringLiteral("assistant");
        if (hasImage && i == lastUserIdx) {
            QJsonArray content;
            content.append(imageBlock());
            if (!t.text.isEmpty())
                content.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                           {QStringLiteral("text"), t.text}});
            messages.append(QJsonObject{{QStringLiteral("role"), role}, {QStringLiteral("content"), content}});
        } else {
            messages.append(QJsonObject{{QStringLiteral("role"), role}, {QStringLiteral("content"), t.text}});
        }
    }
    if (hasImage && lastUserIdx < 0) {
        messages.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                                    {QStringLiteral("content"), QJsonArray{imageBlock()}}});
    }

    QJsonObject body{
        {QStringLiteral("model"), model},
        {QStringLiteral("max_tokens"), request.fast ? 2048 : 4096},
        {QStringLiteral("messages"), messages},
    };
    QString system = request.system.trimmed();
    if (!request.schema.isEmpty()) {
        const QString schemaJson = QString::fromUtf8(QJsonDocument(request.schema).toJson(QJsonDocument::Compact));
        const QString instruction =
            QStringLiteral("Respond ONLY with a single valid JSON object matching this JSON Schema (no markdown "
                           "fences or extra text):\n") +
            schemaJson;
        if (!system.isEmpty())
            system += QStringLiteral("\n\n");
        system += instruction;
    }
    if (!system.isEmpty())
        body.insert(QStringLiteral("system"), system);
    if (request.stream)
        body.insert(QStringLiteral("stream"), true);
    return body;
}

QString AnthropicProvider::cleanText(const QString &text, bool json) {
    return OpenAiWire::cleanText(text, json);
}

Ai::Error AnthropicProvider::parseError(int status, const QByteArray &body, bool operationCanceled,
                                        const QString &networkErrorString, int retryAfterSeconds) {
    // Handle Anthropic's specific 529 overloaded_error before falling back to OpenAiWire.
    const QJsonObject json = QJsonDocument::fromJson(body).object();
    const QJsonObject errObj = json.value(QStringLiteral("error")).toObject();
    const QString errType = errObj.value(QStringLiteral("type")).toString().toLower();
    if (errType == QLatin1String("overloaded_error") || status == 529) {
        const QString msg = errObj.value(QStringLiteral("message")).toString();
        return {Ai::Error::Server, msg.isEmpty() ? QStringLiteral("Anthropic is temporarily overloaded.") : msg,
                qMax(0, retryAfterSeconds)};
    }
    return OpenAiWire::parseHttpError(status, body, operationCanceled, networkErrorString,
                                      QStringLiteral("Anthropic"), retryAfterSeconds);
}

QNetworkReply *AnthropicProvider::send(const QByteArray &method, const QString &path, const QJsonObject &body,
                                       const QString &keyOverride) {
    QUrl url = OpenAiWire::joinEndpointUrl(m_baseUrl, path);
    url.setUserInfo({});
    QNetworkRequest request(url);
    const bool isGet = (method == "GET");
    if (!isGet)
        request.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    const QString effectiveKey = (keyOverride.isNull() ? m_key : keyOverride).trimmed();
    if (!effectiveKey.isEmpty())
        request.setRawHeader("x-api-key", effectiveKey.toUtf8());
    if (keyOverride.isNull() && !m_workspaceId.isEmpty())
        request.setRawHeader("anthropic-workspace-id", m_workspaceId.toUtf8());
    request.setRawHeader("anthropic-version", kAnthropicVersion);
    request.setTransferTimeout(90000);
    if (isGet)
        return m_network.get(request);
    return m_network.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
}

Ai::Reply *AnthropicProvider::check() { return checkKey(m_key); }

Ai::Reply *AnthropicProvider::checkKey(const QString &candidateKey) {
    const QString key = candidateKey.trimmed();
    if (key.isEmpty()) {
        return new ImmediateErrorReply(
            {Ai::Error::NoKey, QStringLiteral("Add your Anthropic API key first."), 0}, this);
    }
    return new AnthropicReply(send("GET", QStringLiteral("/models"), {}, key), AnthropicReply::Check, {},
                              QStringLiteral("check"), false, m_maxBodyBytes, this);
}

Ai::Reply *AnthropicProvider::generate(const Ai::TextRequest &request) {
    if (m_key.isEmpty()) {
        return new ImmediateErrorReply(
            {Ai::Error::NoKey, QStringLiteral("Add your Anthropic API key first."), 0}, this);
    }
    const QString model = textModelName(request.fast);
    const QJsonObject body = messagesBody(request, model);
    return new AnthropicReply(send("POST", QStringLiteral("/messages"), body), AnthropicReply::Messages, model,
                              request.feature, !request.schema.isEmpty(), m_maxBodyBytes, this);
}

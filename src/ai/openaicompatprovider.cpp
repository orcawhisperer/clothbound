#include "ai/openaicompatprovider.h"

#include "ai/openaiwire.h"
#include "ai/sseparser.h"
#include "formats/audiopcm.h"

#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMetaObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <algorithm>
#include <iterator>

namespace {

bool isLoopbackHttpUrl(const QUrl &url) {
    if (!url.isValid() || url.scheme().compare(QLatin1String("http"), Qt::CaseInsensitive) != 0)
        return false;
    if (!url.userInfo().isEmpty() || url.host().isEmpty())
        return false;
    const QString host = url.host().toLower();
    if (host == QLatin1String("localhost") || host == QLatin1String("localhost."))
        return true;
    const QHostAddress addr(host);
    return !addr.isNull() && addr.isLoopback();
}

QUrl sanitizeBaseUrl(const QUrl &url) {
    QUrl clean = url.adjusted(QUrl::RemoveQuery | QUrl::RemoveFragment | QUrl::StripTrailingSlash);
    QString path = clean.path();
    while (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    clean.setPath(path);
    return clean;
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

class ReadyVoicesReply : public Ai::Reply {
public:
    ReadyVoicesReply(const QList<Ai::Voice> &voices, QObject *parent) : Ai::Reply(parent) {
        m_voices = voices;
        QPointer<ReadyVoicesReply> self(this);
        QMetaObject::invokeMethod(
            this,
            [self] {
                if (self)
                    self->finish();
            },
            Qt::QueuedConnection);
    }
    void abort() override { finish({Ai::Error::Cancelled, QStringLiteral("Cancelled."), 0}); }
};

int retryAfterFrom(const QNetworkReply *reply) {
    if (!reply)
        return 0;
    bool ok = false;
    const int secs = reply->rawHeader("Retry-After").trimmed().toInt(&ok);
    return (ok && secs > 0) ? secs : 0;
}

class OpenAiCompatReply : public Ai::Reply {
public:
    enum Mode { Chat, Embed, Speech, Check };

    OpenAiCompatReply(QNetworkReply *reply, Mode mode, const QString &providerName, const QString &model,
                      const QString &feature, bool json, qsizetype textCap, qint64 estimatedInputTokens,
                      QObject *parent)
        : Ai::Reply(parent),
          m_reply(reply),
          m_mode(mode),
          m_providerName(providerName),
          m_json(json),
          m_textCap(textCap),
          m_estimatedInputTokens(estimatedInputTokens) {
        m_model = model;
        m_feature = feature;
        reply->setParent(this);
        connect(reply, &QNetworkReply::readyRead, this, &OpenAiCompatReply::onReadyRead);
        connect(reply, &QNetworkReply::finished, this, &OpenAiCompatReply::onFinished);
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
    qsizetype bodyCap() const {
        return m_mode == Speech ? OpenAiWire::kMaxSpeechBodyBytes : m_textCap;
    }

    void onReadyRead() {
        if (m_aborted || isFinished() || !m_reply)
            return;
        const QByteArray chunk = m_reply->readAll();
        if (chunk.isEmpty())
            return;
        const int code = status();
        const bool isStream = (m_mode == Chat && code >= 200 && code < 300 && streaming());
        if (isStream) {
            m_streamingSse = true;
            m_streamBytes += chunk.size();
            if (m_streamBytes > m_textCap) {
                abortAndFinish({Ai::Error::Server, QStringLiteral("%1 response exceeded size limit.").arg(m_providerName), 0});
                return;
            }
            for (const SseParser::Event &event : m_sse.feed(chunk)) {
                handleChatEvent(event.data);
                if (isFinished())
                    return;
            }
            if (m_sse.overflowed()) {
                abortAndFinish({Ai::Error::Server,
                                QStringLiteral("%1 stream frame exceeded size limit.").arg(m_providerName), 0});
            }
            return;
        }
        const qsizetype cap = (code >= 400 || code < 200) ? m_textCap : bodyCap();
        if (chunk.size() > cap || m_body.size() > cap - chunk.size()) {
            m_body.clear();
            abortAndFinish({Ai::Error::Server, QStringLiteral("%1 response exceeded size limit.").arg(m_providerName), 0});
            return;
        }
        m_body.append(chunk);
    }

    void handleChatEvent(const QByteArray &data) {
        const OpenAiWire::ChatChunk chunk = OpenAiWire::parseChatChunk(data);
        if (chunk.hasError) {
            m_streamError = chunk.error;
            if (m_streamError.message.startsWith(QLatin1String("Provider")))
                m_streamError.message.replace(0, 8, m_providerName);
            return;
        }
        if (chunk.done)
            m_streamDone = true;
        if (chunk.hasUsage)
            m_usage = chunk.usage;
        if (chunk.delta.isEmpty())
            return;
        if (m_raw.size() + chunk.delta.size() > m_textCap) {
            abortAndFinish({Ai::Error::Server, QStringLiteral("%1 response exceeded size limit.").arg(m_providerName), 0});
            return;
        }
        m_raw += chunk.delta;
        const QString filtered = m_thinkFilter.feed(chunk.delta);
        if (!filtered.isEmpty())
            addText(filtered);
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

        // Enforce ManualRedirectPolicy strictly: any 3xx is rejected without following.
        if (code >= 300 && code < 400) {
            finish(OpenAiWire::parseHttpError(code, {}, false, {}, m_providerName));
            return;
        }

        const bool isStream = (m_mode == Chat && isHttpSuccess() && (m_streamingSse || streaming()));
        if (isStream) {
            m_streamBytes += tail.size();
            if (m_streamBytes > m_textCap) {
                finish({Ai::Error::Server, QStringLiteral("%1 response exceeded size limit.").arg(m_providerName), 0});
                return;
            }
            if (!tail.isEmpty()) {
                for (const SseParser::Event &event : m_sse.feed(tail)) {
                    handleChatEvent(event.data);
                    if (isFinished())
                        return;
                }
            }
            if (m_reply->error() == QNetworkReply::NoError && !m_sse.overflowed()) {
                for (const SseParser::Event &event : m_sse.finish())
                    handleChatEvent(event.data);
            }
            if (isFinished())
                return;
            if (m_sse.overflowed()) {
                finish({Ai::Error::Server,
                        QStringLiteral("%1 stream frame exceeded size limit.").arg(m_providerName), 0});
                return;
            }
            if (m_streamError) {
                finish(m_streamError);
                return;
            }
            if (m_reply->error() != QNetworkReply::NoError && !m_streamDone) {
                finish(OpenAiWire::parseHttpError(0, {},
                                                  m_reply->error() == QNetworkReply::OperationCanceledError,
                                                  m_reply->errorString(), m_providerName));
                return;
            }
            if (!m_streamDone) {
                finish({Ai::Error::Offline, QStringLiteral("The connection ended before the answer finished."), 0});
                return;
            }
            finalizeChat();
            return;
        }

        const qsizetype cap = (code >= 400 || code < 200) ? m_textCap : bodyCap();
        if (tail.size() > cap || m_body.size() > cap - tail.size()) {
            m_body.clear();
            finish({Ai::Error::Server, QStringLiteral("%1 response exceeded size limit.").arg(m_providerName), 0});
            return;
        }
        m_body.append(tail);
        const QByteArray body = std::move(m_body);
        m_body.clear();

        if (!isHttpSuccess() || m_reply->error() != QNetworkReply::NoError) {
            finish(OpenAiWire::parseHttpError(code >= 200 ? code : 0, body,
                                              m_reply->error() == QNetworkReply::OperationCanceledError,
                                              m_reply->errorString(), m_providerName,
                                              code == 429 ? retryAfterFrom(m_reply) : 0));
            return;
        }

        switch (m_mode) {
        case Chat: {
            QJsonParseError parseErr;
            const QJsonDocument doc = QJsonDocument::fromJson(body, &parseErr);
            if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
                finish({Ai::Error::Server, QStringLiteral("%1 returned an incomplete response.").arg(m_providerName), 0});
                return;
            }
            handleChatEvent(body);
            if (isFinished())
                return;
            if (m_streamError) {
                finish(m_streamError);
                return;
            }
            finalizeChat();
            return;
        }
        case Embed: {
            QJsonParseError parseErr;
            const QJsonDocument doc = QJsonDocument::fromJson(body, &parseErr);
            if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
                finish({Ai::Error::Server, QStringLiteral("%1 returned an incomplete response.").arg(m_providerName), 0});
                return;
            }
            const OpenAiWire::EmbeddingsResult parsed = OpenAiWire::parseEmbeddingsResponse(doc.object());
            m_vectors = parsed.vectors;
            m_usage.inputTokens = parsed.usage.inputTokens > 0 ? parsed.usage.inputTokens : m_estimatedInputTokens;
            finish(m_vectors.isEmpty()
                       ? Ai::Error{Ai::Error::Invalid, QStringLiteral("No embeddings came back."), 0}
                       : Ai::Error{});
            return;
        }
        case Speech: {
            int rate = 24000;
            QByteArray pcm = AudioPcm::pcmFromWav(body, &rate, true);
            if (rate != 24000 && rate > 0 && !pcm.isEmpty())
                pcm = AudioPcm::resamplePcm16(pcm, rate, 24000);
            m_sampleRate = 24000;
            if (!pcm.isEmpty()) {
                addAudio(pcm);
                m_usage.inputTokens = m_estimatedInputTokens;
                const double seconds = double(pcm.size()) / (2.0 * 24000.0);
                m_usage.audioTokens = qMax<qint64>(1, qint64(seconds * 25.0));
            }
            finish(pcm.isEmpty() ? Ai::Error{Ai::Error::Invalid, QStringLiteral("No audio came back."), 0}
                                 : Ai::Error{});
            return;
        }
        case Check: {
            QJsonParseError parseErr;
            const QJsonDocument doc = QJsonDocument::fromJson(body, &parseErr);
            if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
                finish({Ai::Error::Server, QStringLiteral("%1 returned an incomplete response.").arg(m_providerName), 0});
                return;
            }
            const QJsonObject json = doc.object();
            const QStringList ids = OpenAiWire::parseModelIds(json);
            if (!ids.isEmpty())
                m_result.insert(QStringLiteral("models"), QJsonArray::fromStringList(ids));
            else if (json.value(QStringLiteral("data")).isObject())
                m_result.insert(QStringLiteral("auth"), json.value(QStringLiteral("data")).toObject());
            finish();
            return;
        }
        }
    }

    void finalizeChat() {
        const QString flushed = m_thinkFilter.flush();
        if (!flushed.isEmpty())
            addText(flushed);
        m_text = OpenAiWire::cleanText(m_raw, m_json);
        if (m_json) {
            const QJsonDocument document = QJsonDocument::fromJson(m_text.toUtf8());
            if (!document.isObject()) {
                finish({Ai::Error::Invalid, QStringLiteral("The model's answer wasn't the JSON asked for."), 0});
                return;
            }
            m_result = document.object();
        }
        finish();
    }

    QPointer<QNetworkReply> m_reply;
    Mode m_mode;
    QString m_providerName;
    bool m_json = false;
    qsizetype m_textCap = OpenAiWire::kMaxTextBodyBytes;
    qint64 m_estimatedInputTokens = 0;
    bool m_aborted = false;
    bool m_streamingSse = false;
    bool m_streamDone = false;
    qsizetype m_streamBytes = 0;
    QByteArray m_body;
    SseParser m_sse;
    QString m_raw;
    OpenAiWire::ThinkFilter m_thinkFilter;
    Ai::Error m_streamError;
};

}  // namespace

OpenAiCompatProvider::OpenAiCompatProvider(Preset preset, QObject *parent, const QUrl &endpointOverride)
    : Ai::Provider(parent), m_preset(preset), m_maxBodyBytes(OpenAiWire::kMaxTextBodyBytes) {
    switch (preset) {
    case Preset::OpenAi:
        m_baseUrl = QUrl(QStringLiteral("https://api.openai.com/v1"));
        m_textModel = QStringLiteral("gpt-4.1-mini");
        m_fastModel = QStringLiteral("gpt-4o-mini");
        m_embeddingModel = QStringLiteral("text-embedding-3-small");
        m_speechModel = QStringLiteral("gpt-4o-mini-tts");
        break;
    case Preset::OpenRouter:
        m_baseUrl = QUrl(QStringLiteral("https://openrouter.ai/api/v1"));
        m_textModel = QStringLiteral("openai/gpt-4.1-mini");
        m_fastModel = QStringLiteral("openai/gpt-4.1-mini");
        break;
    case Preset::Custom:
        m_textModel = QStringLiteral("gpt-4.1-mini");
        m_fastModel = QStringLiteral("gpt-4.1-mini");
        break;
    }
    if (!endpointOverride.isEmpty()) {
        if (isHttpsEndpointUrl(endpointOverride) || isLoopbackHttpUrl(endpointOverride))
            m_baseUrl = sanitizeBaseUrl(endpointOverride);
    }
}

bool OpenAiCompatProvider::isHttpsEndpointUrl(const QUrl &url) {
    if (!url.isValid() || url.isEmpty() || url.host().isEmpty())
        return false;
    if (!url.userInfo().isEmpty())
        return false;
    return url.scheme().compare(QLatin1String("https"), Qt::CaseInsensitive) == 0;
}

bool OpenAiCompatProvider::setBaseUrl(const QUrl &url) {
    if (!isHttpsEndpointUrl(url))
        return false;
    m_baseUrl = sanitizeBaseUrl(url);
    return true;
}

void OpenAiCompatProvider::setTextModel(const QString &model) {
    QString clean = model.trimmed();
    clean.remove(QLatin1Char('\r'));
    clean.remove(QLatin1Char('\n'));
    m_modelOverride = clean;
}

void OpenAiCompatProvider::setMaxBodyBytes(qsizetype bytes) {
    m_maxBodyBytes = qBound<qsizetype>(1024, bytes, OpenAiWire::kMaxSpeechBodyBytes);
}

QString OpenAiCompatProvider::id() const {
    switch (m_preset) {
    case Preset::OpenAi:
        return QStringLiteral("openai");
    case Preset::OpenRouter:
        return QStringLiteral("openrouter");
    case Preset::Custom:
        return QStringLiteral("custom");
    }
    return QStringLiteral("custom");
}

QString OpenAiCompatProvider::name() const {
    switch (m_preset) {
    case Preset::OpenAi:
        return QStringLiteral("OpenAI");
    case Preset::OpenRouter:
        return QStringLiteral("OpenRouter");
    case Preset::Custom:
        return tr("Custom cloud");
    }
    return tr("Custom cloud");
}

QString OpenAiCompatProvider::privacyNote() const {
    switch (m_preset) {
    case Preset::OpenAi:
        return tr("Sends the text it needs to OpenAI with your key. OpenAI API requests aren't used to train its models by default.");
    case Preset::OpenRouter:
        return tr("Sends the text it needs through OpenRouter to your chosen model with your key.");
    case Preset::Custom:
        return m_baseUrl.isValid() && !m_baseUrl.host().isEmpty()
                   ? tr("Sends the text it needs to %1 with your key.").arg(m_baseUrl.host())
                   : tr("Sends the text it needs to your configured HTTPS endpoint with your key.");
    }
    return {};
}

QString OpenAiCompatProvider::textModelName(bool fast) const {
    if (!m_modelOverride.isEmpty())
        return m_modelOverride;
    return fast ? m_fastModel : m_textModel;
}

int OpenAiCompatProvider::contextWindow(bool fast) const {
    const QString model = textModelName(fast).toLower();
    if (model.contains(QLatin1String("gpt-4.1")))
        return 1000000;
    if (model.contains(QLatin1String("gpt-4o")))
        return 128000;
    if (model.contains(QLatin1String("claude")))
        return 200000;
    return 128000;
}

QString OpenAiCompatProvider::speechModelName(bool economy) const {
    Q_UNUSED(economy);
    return m_speechModel;
}

bool OpenAiCompatProvider::supportsStyle() const {
    const QString lower = m_speechModel.toLower();
    return lower.contains(QLatin1String("gpt-4o")) || lower.contains(QLatin1String("instruct"));
}

QJsonObject OpenAiCompatProvider::chatBody(const Ai::TextRequest &request, const QString &model, Preset preset) {
    OpenAiWire::ChatBodyOptions opts;
    opts.includeStreamUsage = true;
    opts.disableThinkingKwarg = false;
    opts.strictSchema = (preset == Preset::OpenAi);
    opts.normalizeStrictSchema = (preset == Preset::OpenAi);
    return OpenAiWire::chatBody(request, model, opts);
}

QList<Ai::Voice> OpenAiCompatProvider::builtinOpenAiVoices() {
    struct Entry {
        const char *id;
        const char *name;
        const char *gender;
        const char *desc;
    };
    static const Entry kVoices[] = {
        {"alloy", "Alloy", "neutral", "Balanced and clear"},
        {"ash", "Ash", "male", "Warm and grounded"},
        {"ballad", "Ballad", "male", "Storytelling and lyrical"},
        {"coral", "Coral", "female", "Clear and conversational"},
        {"echo", "Echo", "male", "Calm and resonant"},
        {"fable", "Fable", "neutral", "Expressive narrator"},
        {"nova", "Nova", "female", "Bright and natural"},
        {"onyx", "Onyx", "male", "Deep and steady"},
        {"sage", "Sage", "female", "Measured and thoughtful"},
        {"shimmer", "Shimmer", "female", "Soft and gentle"},
        {"verse", "Verse", "male", "Dynamic and crisp"},
    };
    QList<Ai::Voice> out;
    out.reserve(int(std::size(kVoices)));
    for (const Entry &e : kVoices) {
        Ai::Voice v;
        v.id = QString::fromLatin1(e.id);
        v.name = QString::fromLatin1(e.name);
        v.gender = QString::fromLatin1(e.gender);
        v.description = QString::fromLatin1(e.desc);
        v.language = QStringLiteral("en-US");
        out.append(std::move(v));
    }
    return out;
}

QNetworkReply *OpenAiCompatProvider::send(const QByteArray &method, const QString &path, const QJsonObject &body,
                                          const QString &keyOverride) {
    QUrl url = OpenAiWire::joinEndpointUrl(m_baseUrl, path);
    // Guarantee credentials never ride in the URL.
    url.setUserInfo({});
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    const QString effectiveKey = (keyOverride.isNull() ? m_key : keyOverride).trimmed();
    if (!effectiveKey.isEmpty())
        request.setRawHeader("Authorization", "Bearer " + effectiveKey.toUtf8());
    if (m_preset == Preset::OpenRouter) {
        request.setRawHeader("HTTP-Referer", "https://clothbound.app");
        request.setRawHeader("X-Title", "Clothbound");
    }
    request.setTransferTimeout(90000);
    if (method == "GET")
        return m_network.get(request);
    return m_network.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
}

Ai::Reply *OpenAiCompatProvider::check() { return checkKey(m_key); }

Ai::Reply *OpenAiCompatProvider::checkKey(const QString &candidateKey) {
    if (!m_baseUrl.isValid() || m_baseUrl.host().isEmpty()) {
        return new ImmediateErrorReply(
            {Ai::Error::Invalid, QStringLiteral("Configure an HTTPS endpoint URL for %1 first.").arg(name()), 0},
            this);
    }
    const QString key = candidateKey.trimmed();
    if (key.isEmpty()) {
        return new ImmediateErrorReply(
            {Ai::Error::NoKey, QStringLiteral("Add your %1 API key first.").arg(name()), 0}, this);
    }
    const QString path =
        (m_preset == Preset::OpenRouter) ? QStringLiteral("/auth/key") : QStringLiteral("/models");
    return new OpenAiCompatReply(send("GET", path, {}, key), OpenAiCompatReply::Check, name(), {},
                                 QStringLiteral("check"), false, m_maxBodyBytes, 0, this);
}

Ai::Reply *OpenAiCompatProvider::generate(const Ai::TextRequest &request) {
    if (!m_baseUrl.isValid() || m_baseUrl.host().isEmpty()) {
        return new ImmediateErrorReply(
            {Ai::Error::Invalid, QStringLiteral("Configure an HTTPS endpoint URL for %1 first.").arg(name()), 0},
            this);
    }
    if (m_key.isEmpty()) {
        return new ImmediateErrorReply(
            {Ai::Error::NoKey, QStringLiteral("Add your %1 API key first.").arg(name()), 0}, this);
    }
    const QString model = textModelName(request.fast);
    const QJsonObject body = chatBody(request, model, m_preset);
    return new OpenAiCompatReply(send("POST", QStringLiteral("/chat/completions"), body), OpenAiCompatReply::Chat,
                                 name(), model, request.feature, !request.schema.isEmpty(), m_maxBodyBytes, 0, this);
}

Ai::Reply *OpenAiCompatProvider::embed(const QStringList &texts, bool query) {
    Q_UNUSED(query);
    if (m_embeddingModel.isEmpty()) {
        return new ImmediateErrorReply(
            {Ai::Error::Unsupported, QStringLiteral("%1 doesn't provide embeddings.").arg(name()), 0}, this);
    }
    if (!m_baseUrl.isValid() || m_baseUrl.host().isEmpty()) {
        return new ImmediateErrorReply(
            {Ai::Error::Invalid, QStringLiteral("Configure an HTTPS endpoint URL for %1 first.").arg(name()), 0},
            this);
    }
    if (m_key.isEmpty()) {
        return new ImmediateErrorReply(
            {Ai::Error::NoKey, QStringLiteral("Add your %1 API key first.").arg(name()), 0}, this);
    }
    qint64 chars = 0;
    for (const QString &t : texts)
        chars += t.size();
    const qint64 estimatedTokens = texts.isEmpty() ? 0 : qMax<qint64>(1, chars / 4);
    const QJsonObject body = OpenAiWire::embeddingsBody(texts, m_embeddingModel);
    return new OpenAiCompatReply(send("POST", QStringLiteral("/embeddings"), body), OpenAiCompatReply::Embed, name(),
                                 m_embeddingModel, QStringLiteral("embed"), false, m_maxBodyBytes, estimatedTokens,
                                 this);
}

Ai::Reply *OpenAiCompatProvider::synthesize(const Ai::SpeechRequest &request) {
    if (m_speechModel.isEmpty()) {
        return new ImmediateErrorReply(
            {Ai::Error::Unsupported, QStringLiteral("%1 doesn't provide speech synthesis.").arg(name()), 0}, this);
    }
    if (!m_baseUrl.isValid() || m_baseUrl.host().isEmpty()) {
        return new ImmediateErrorReply(
            {Ai::Error::Invalid, QStringLiteral("Configure an HTTPS endpoint URL for %1 first.").arg(name()), 0},
            this);
    }
    if (m_key.isEmpty()) {
        return new ImmediateErrorReply(
            {Ai::Error::NoKey, QStringLiteral("Add your %1 API key first.").arg(name()), 0}, this);
    }
    const QString voice = request.voice.trimmed().isEmpty() ? QStringLiteral("alloy") : request.voice.trimmed();
    const QString instructions = supportsStyle() ? request.style : QString();
    const QJsonObject body = OpenAiWire::speechBody(m_speechModel, request.text, voice, instructions);
    const qint64 estimatedTokens = request.text.isEmpty() ? 0 : qMax<qint64>(1, request.text.size() / 4);
    return new OpenAiCompatReply(send("POST", QStringLiteral("/audio/speech"), body), OpenAiCompatReply::Speech, name(),
                                 m_speechModel, request.feature, false, m_maxBodyBytes, estimatedTokens, this);
}

Ai::Reply *OpenAiCompatProvider::listVoices(const QString &language) {
    Q_UNUSED(language);
    if (m_speechModel.isEmpty())
        return new ImmediateErrorReply(
            {Ai::Error::Unsupported, QStringLiteral("%1 doesn't provide speech synthesis.").arg(name()), 0}, this);
    return new ReadyVoicesReply(builtinOpenAiVoices(), this);
}

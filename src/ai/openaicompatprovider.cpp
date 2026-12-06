#include "ai/openaicompatprovider.h"

#include "ai/openaiwire.h"
#include "ai/sseparser.h"
#include "formats/audiopcm.h"
#include "formats/tsanhandoff.h"

#include <QHostAddress>
#include <QHttpMultiPart>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QUuid>
#include <algorithm>
#include <functional>
#include <iterator>
#include <utility>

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

QString stripOpenAiPrefix(const QString &voice) {
    const QString trimmed = voice.trimmed();
    if (trimmed.startsWith(QLatin1String("openai:")))
        return trimmed.mid(7);
    return trimmed;
}

class ImmediateErrorReply : public Ai::Reply {
public:
    ImmediateErrorReply(Ai::Error error, QObject *parent) : Ai::Reply(parent) {
        QPointer<ImmediateErrorReply> self(this);
        Clothbound::invokeQueued(this, [self, err = std::move(error)]() {
            if (self)
                self->finish(err);
        });
    }
    void abort() override { finish({Ai::Error::Cancelled, QStringLiteral("Cancelled."), 0}); }
};

class ReadyVoicesReply : public Ai::Reply {
public:
    ReadyVoicesReply(const QList<Ai::Voice> &voices, QObject *parent) : Ai::Reply(parent) {
        m_voices = voices;
        QPointer<ReadyVoicesReply> self(this);
        Clothbound::invokeQueued(this, [self] {
            if (self)
                self->finish();
        });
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

QString stripHeaderNoise(const QString &value) {
    QString clean = value.trimmed();
    clean.remove(QLatin1Char('\r'));
    clean.remove(QLatin1Char('\n'));
    return clean;
}

QString sanitizeImageMime(const QString &mime) {
    const QString norm = mime.trimmed().toLower();
    if (norm == QLatin1String("image/png"))
        return QStringLiteral("image/png");
    if (norm == QLatin1String("image/webp"))
        return QStringLiteral("image/webp");
    return QStringLiteral("image/jpeg");
}

class OpenAiCompatReply : public Ai::Reply {
public:
    enum Mode { Chat, Embed, Speech, Design, Image, Check };

    OpenAiCompatReply(QNetworkReply *reply, Mode mode, const QString &providerName, const QString &model,
                      const QString &feature, bool json, qsizetype textCap, qint64 estimatedInputTokens,
                      QObject *parent, bool streamingPcm = false)
        : Ai::Reply(parent),
          m_reply(reply),
          m_mode(mode),
          m_providerName(providerName),
          m_json(json),
          m_streamingPcm(streamingPcm),
          m_textCap(textCap),
          m_estimatedInputTokens(estimatedInputTokens) {
        m_model = model;
        m_feature = feature;
        reply->setParent(this);
        connect(reply, &QNetworkReply::readyRead, this, &OpenAiCompatReply::onReadyRead);
        connect(reply, &QNetworkReply::finished, this, &OpenAiCompatReply::onFinished);
    }

    void setDesignedVoice(const Ai::Voice &voice, std::function<void(const Ai::Voice &)> onDesigned) {
        m_designedVoice = voice;
        m_onDesigned = std::move(onDesigned);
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
    bool isWavContentType() const {
        return m_reply &&
               m_reply->header(QNetworkRequest::ContentTypeHeader).toString().contains(QLatin1String("wav"),
                                                                                       Qt::CaseInsensitive);
    }
    qsizetype bodyCap() const {
        if (m_mode == Speech || m_mode == Design)
            return OpenAiWire::kMaxSpeechBodyBytes;
        if (m_mode == Image)
            return OpenAiWire::kMaxImageBodyBytes;
        return m_textCap;
    }

    void onReadyRead() {
        if (m_aborted || isFinished() || !m_reply)
            return;
        const QByteArray chunk = m_reply->readAll();
        if (chunk.isEmpty())
            return;
        const int code = status();
        const bool isSseStream = (m_mode == Chat && code >= 200 && code < 300 && streaming());
        if (isSseStream) {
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
        const bool isPcmStream = ((m_mode == Speech || m_mode == Design) && m_streamingPcm &&
                                  code >= 200 && code < 300 && !isWavContentType());
        if (isPcmStream) {
            m_emittedPcm = true;
            if (chunk.size() > OpenAiWire::kMaxSpeechBodyBytes ||
                m_streamBytes > OpenAiWire::kMaxSpeechBodyBytes - chunk.size()) {
                abortAndFinish({Ai::Error::Server, QStringLiteral("%1 response exceeded size limit.").arg(m_providerName), 0});
                return;
            }
            m_streamBytes += chunk.size();
            const QByteArray aligned = m_pcmAligner.feed(chunk);
            if (!aligned.isEmpty())
                addAudio(aligned);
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

        const bool isPcmStream = ((m_mode == Speech || m_mode == Design) && m_streamingPcm &&
                                  isHttpSuccess() && (m_emittedPcm || !isWavContentType()));
        if (isPcmStream) {
            if (m_reply->error() != QNetworkReply::NoError) {
                finish(OpenAiWire::parseHttpError(0, m_body,
                                                  m_reply->error() == QNetworkReply::OperationCanceledError,
                                                  m_reply->errorString(), m_providerName));
                return;
            }
            if (tail.size() > OpenAiWire::kMaxSpeechBodyBytes ||
                m_streamBytes > OpenAiWire::kMaxSpeechBodyBytes - tail.size()) {
                finish({Ai::Error::Server, QStringLiteral("%1 response exceeded size limit.").arg(m_providerName), 0});
                return;
            }
            m_streamBytes += tail.size();
            if (!tail.isEmpty()) {
                const QByteArray aligned = m_pcmAligner.feed(tail);
                if (!aligned.isEmpty())
                    addAudio(aligned);
            }
            m_sampleRate = 24000;
            if (m_audio.isEmpty()) {
                finish({Ai::Error::Invalid, QStringLiteral("No audio came back."), 0});
                return;
            }
            m_usage.inputTokens = m_estimatedInputTokens;
            const double seconds = double(m_audio.size()) / (2.0 * 24000.0);
            m_usage.audioTokens = qMax<qint64>(1, qint64(seconds * 25.0));
            if (m_mode == Design) {
                m_voices = {m_designedVoice};
                if (m_onDesigned)
                    m_onDesigned(m_designedVoice);
            }
            finish();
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
            // Restricted OpenAI project keys without `api.model.read` scope authenticate
            // cleanly and return 403 mentioning missing model-list scope rather than 401.
            if (m_mode == Check && code == 403 && body.contains("api.model.read")) {
                m_result.insert(QStringLiteral("scoped"), true);
                finish();
                return;
            }
            Ai::Error err = OpenAiWire::parseHttpError(code >= 200 ? code : 0, body,
                                                       m_reply->error() == QNetworkReply::OperationCanceledError,
                                                       m_reply->errorString(), m_providerName,
                                                       code == 429 ? retryAfterFrom(m_reply) : 0);
            if (m_mode == Image && code == 403 &&
                err.message.contains(QLatin1String("organization must be verified"), Qt::CaseInsensitive)) {
                err.kind = Ai::Error::BadKey;
                err.message = QStringLiteral(
                    "OpenAI requires organization verification to generate images with this key. "
                    "Verify your organization at platform.openai.com/settings/organization/general, "
                    "or switch Pictures to Gemini.");
            }
            finish(err);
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
        case Speech:
        case Design: {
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
                if (m_mode == Design) {
                    m_voices = {m_designedVoice};
                    if (m_onDesigned)
                        m_onDesigned(m_designedVoice);
                }
            }
            finish(pcm.isEmpty() ? Ai::Error{Ai::Error::Invalid, QStringLiteral("No audio came back."), 0}
                                 : Ai::Error{});
            return;
        }
        case Image: {
            const OpenAiWire::ImageResult parsed =
                OpenAiWire::parseImageResponse(body, QStringLiteral("jpeg"));
            if (!parsed.error.isEmpty() || parsed.bytes.isEmpty()) {
                finish({Ai::Error::Invalid,
                        parsed.error.isEmpty() ? QStringLiteral("No image came back from %1.").arg(m_providerName)
                                               : parsed.error,
                        0});
                return;
            }
            m_image = parsed.bytes;
            m_imageMimeType = parsed.mimeType;
            m_usage = parsed.usage;
            if (m_usage.inputTokens == 0 && m_estimatedInputTokens > 0)
                m_usage.inputTokens = m_estimatedInputTokens;
            finish();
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
    bool m_streamingPcm = false;
    bool m_emittedPcm = false;
    qsizetype m_textCap = OpenAiWire::kMaxTextBodyBytes;
    qint64 m_estimatedInputTokens = 0;
    bool m_aborted = false;
    bool m_streamingSse = false;
    bool m_streamDone = false;
    qsizetype m_streamBytes = 0;
    QByteArray m_body;
    SseParser m_sse;
    AudioPcm::PcmStreamAligner m_pcmAligner;
    QString m_raw;
    OpenAiWire::ThinkFilter m_thinkFilter;
    Ai::Error m_streamError;
    Ai::Voice m_designedVoice;
    std::function<void(const Ai::Voice &)> m_onDesigned;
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
        m_imageModel = QStringLiteral("gpt-image-2.6-sunburst");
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
    m_modelOverride = stripHeaderNoise(model);
}

void OpenAiCompatProvider::setImageModel(const QString &model) {
    const QString clean = stripHeaderNoise(model).toLower();
    if (clean == QLatin1String("gpt-image-2.6-sunburst") || clean == QLatin1String("gpt-image-2.6-flare") ||
        clean == QLatin1String("gpt-image-2.5-sunburst") || clean == QLatin1String("gpt-image-2.5-flare")) {
        m_imageModel = clean;
    } else if (m_preset == Preset::OpenAi) {
        m_imageModel = QStringLiteral("gpt-image-2.6-sunburst");
    }
}

void OpenAiCompatProvider::setImageQuality(const QString &quality) {
    const QString clean = stripHeaderNoise(quality).toLower();
    if (clean == QLatin1String("low") || clean == QLatin1String("medium") || clean == QLatin1String("high") ||
        clean == QLatin1String("xhigh") || clean == QLatin1String("max") || clean == QLatin1String("auto")) {
        m_imageQuality = clean;
    } else {
        m_imageQuality = QStringLiteral("medium");
    }
}

void OpenAiCompatProvider::setImageComplexity(const QString &complexity) {
    const QString clean = stripHeaderNoise(complexity).toLower();
    if (clean == QLatin1String("low") || clean == QLatin1String("medium") || clean == QLatin1String("high"))
        m_imageComplexity = clean;
    else
        m_imageComplexity = QStringLiteral("high");
}

void OpenAiCompatProvider::setOrganization(const QString &org) { m_organization = stripHeaderNoise(org); }

void OpenAiCompatProvider::setProject(const QString &project) { m_project = stripHeaderNoise(project); }

double OpenAiCompatProvider::imageCost() const {
    if (m_imageQuality == QLatin1String("low"))
        return 0.02;
    if (m_imageQuality == QLatin1String("high") || m_imageQuality == QLatin1String("xhigh") ||
        m_imageQuality == QLatin1String("max"))
        return 0.15;
    return 0.05;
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
        {"openai:marin", "Marin", "female", "Warm, expressive flagship narrator"},
        {"openai:cedar", "Cedar", "male", "Rich, natural flagship narrator"},
        {"openai:alloy", "Alloy", "neutral", "Balanced and clear"},
        {"openai:ash", "Ash", "male", "Warm and grounded"},
        {"openai:ballad", "Ballad", "male", "Storytelling and lyrical"},
        {"openai:coral", "Coral", "female", "Clear and conversational"},
        {"openai:echo", "Echo", "male", "Calm and resonant"},
        {"openai:fable", "Fable", "neutral", "Expressive narrator"},
        {"openai:nova", "Nova", "female", "Bright and natural"},
        {"openai:onyx", "Onyx", "male", "Deep and steady"},
        {"openai:sage", "Sage", "female", "Measured and thoughtful"},
        {"openai:shimmer", "Shimmer", "female", "Soft and gentle"},
        {"openai:verse", "Verse", "male", "Dynamic and crisp"},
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
        v.provider = QStringLiteral("openai");
        v.persona = QStringLiteral("Storyteller");
        out.append(std::move(v));
    }
    return out;
}

bool OpenAiCompatProvider::isBuiltinOpenAiVoiceName(const QString &voice) {
    const QString bare = stripOpenAiPrefix(voice).toLower();
    if (bare.isEmpty())
        return false;
    static const QLatin1String kNames[] = {
        QLatin1String("marin"), QLatin1String("cedar"),   QLatin1String("alloy"), QLatin1String("ash"),
        QLatin1String("ballad"), QLatin1String("coral"),  QLatin1String("echo"),  QLatin1String("fable"),
        QLatin1String("nova"),   QLatin1String("onyx"),   QLatin1String("sage"),  QLatin1String("shimmer"),
        QLatin1String("verse"),
    };
    for (const QLatin1String &name : kNames) {
        if (bare == name)
            return true;
    }
    return false;
}

bool OpenAiCompatProvider::supportsSpeechLanguage(const QString &language) {
    const QString base = language.trimmed().section(QLatin1Char('-'), 0, 0).section(QLatin1Char('_'), 0, 0).toLower();
    if (base.isEmpty())
        return true;
    // OpenAI gpt-4o-mini-tts reliably pronounces English, major European/Latin,
    // Cyrillic, CJK, Arabic, and Hebrew scripts, but garbles South/Southeast
    // Asian scripts such as Tamil, Telugu, Kannada, Malayalam, Bengali, and Hindi.
    static const QLatin1String kSupported[] = {
        QLatin1String("en"), QLatin1String("es"), QLatin1String("fr"), QLatin1String("de"), QLatin1String("it"),
        QLatin1String("pt"), QLatin1String("nl"), QLatin1String("pl"), QLatin1String("ru"), QLatin1String("uk"),
        QLatin1String("sv"), QLatin1String("da"), QLatin1String("no"), QLatin1String("nb"), QLatin1String("nn"),
        QLatin1String("fi"), QLatin1String("cs"), QLatin1String("sk"), QLatin1String("ro"), QLatin1String("hu"),
        QLatin1String("tr"), QLatin1String("el"), QLatin1String("id"), QLatin1String("ms"), QLatin1String("vi"),
        QLatin1String("tl"), QLatin1String("fil"), QLatin1String("ja"), QLatin1String("ko"), QLatin1String("zh"),
        QLatin1String("ar"), QLatin1String("he"), QLatin1String("ca"), QLatin1String("hr"), QLatin1String("sr"),
        QLatin1String("bg"), QLatin1String("sl"), QLatin1String("lt"), QLatin1String("lv"), QLatin1String("et"),
        QLatin1String("is"), QLatin1String("af"), QLatin1String("sw"),
    };
    for (const QLatin1String &code : kSupported) {
        if (base == code)
            return true;
    }
    return false;
}

QString OpenAiCompatProvider::pickBaseVoice(const Ai::VoiceDesign &voice) {
    const QString explicitBase = stripOpenAiPrefix(voice.baseVoice).toLower();
    if (isBuiltinOpenAiVoiceName(explicitBase))
        return explicitBase;
    const QString gender = voice.gender.trimmed().toLower();
    const QString desc = voice.description.toLower();
    if (gender == QLatin1String("male")) {
        if (desc.contains(QLatin1String("deep")) || desc.contains(QLatin1String("low")) ||
            desc.contains(QLatin1String("bass")) || desc.contains(QLatin1String("gravel")))
            return QStringLiteral("onyx");
        if (desc.contains(QLatin1String("lyrical")) || desc.contains(QLatin1String("poet")) ||
            desc.contains(QLatin1String("gentle")) || desc.contains(QLatin1String("soft")))
            return QStringLiteral("ballad");
        return QStringLiteral("cedar");
    }
    if (gender == QLatin1String("female")) {
        if (desc.contains(QLatin1String("measured")) || desc.contains(QLatin1String("thoughtful")) ||
            desc.contains(QLatin1String("calm")) || desc.contains(QLatin1String("soft")))
            return QStringLiteral("sage");
        if (desc.contains(QLatin1String("bright")) || desc.contains(QLatin1String("conversational")) ||
            desc.contains(QLatin1String("crisp")))
            return QStringLiteral("coral");
        return QStringLiteral("marin");
    }
    if (desc.contains(QLatin1String("expressive")) || desc.contains(QLatin1String("story")))
        return QStringLiteral("fable");
    return QStringLiteral("alloy");
}

QString OpenAiCompatProvider::buildPersonaInstructions(const Ai::VoiceDesign &voice) {
    QString desc = voice.description.simplified();
    if (desc.isEmpty())
        desc = QStringLiteral("Read as a clear, natural audiobook narrator.");
    const QString lang = voice.language.trimmed();
    if (!lang.isEmpty() && supportsSpeechLanguage(lang) && !desc.contains(lang, Qt::CaseInsensitive))
        return QStringLiteral("Speak in %1. %2").arg(lang, desc);
    return desc;
}

void OpenAiCompatProvider::registerDesignedPersona(const QString &voiceId, const QString &baseVoice,
                                                   const QString &instructions) {
    const QString id = voiceId.trimmed();
    if (id.isEmpty())
        return;
    const QString bareBase = stripOpenAiPrefix(baseVoice);
    m_designedPersonas.insert(
        id, DesignedPersona{bareBase.isEmpty() ? QStringLiteral("marin") : bareBase, instructions.trimmed()});
}

void OpenAiCompatProvider::unregisterDesignedPersona(const QString &voiceId) {
    m_designedPersonas.remove(voiceId.trimmed());
}

void OpenAiCompatProvider::clearDesignedPersonas() { m_designedPersonas.clear(); }

QNetworkRequest OpenAiCompatProvider::makeRequest(const QString &path, const QString &keyOverride, int timeoutMs,
                                                  bool jsonContentType) const {
    QUrl url = OpenAiWire::joinEndpointUrl(m_baseUrl, path);
    // Guarantee credentials never ride in the URL.
    url.setUserInfo({});
    QNetworkRequest request(url);
    if (jsonContentType)
        request.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    const QString effectiveKey = (keyOverride.isNull() ? m_key : keyOverride).trimmed();
    if (!effectiveKey.isEmpty())
        request.setRawHeader("Authorization", "Bearer " + effectiveKey.toUtf8());
    if (m_preset == Preset::OpenAi && keyOverride.isNull()) {
        if (!m_organization.isEmpty())
            request.setRawHeader("OpenAI-Organization", m_organization.toUtf8());
        if (!m_project.isEmpty())
            request.setRawHeader("OpenAI-Project", m_project.toUtf8());
    }
    if (m_preset == Preset::OpenRouter) {
        request.setRawHeader("HTTP-Referer", "https://clothbound.app");
        request.setRawHeader("X-Title", "Clothbound");
    }
    request.setTransferTimeout(timeoutMs);
    return request;
}

QNetworkReply *OpenAiCompatProvider::send(const QByteArray &method, const QString &path, const QJsonObject &body,
                                          const QString &keyOverride, int timeoutMs) {
    const bool isGet = (method == "GET");
    QNetworkRequest request = makeRequest(path, keyOverride, timeoutMs, !isGet);
    if (isGet)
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
    const QString requestedVoice = request.voice.trimmed();
    QString rawVoice;
    QString personaInstructions;
    if (requestedVoice.startsWith(QLatin1String("openai:designed:"))) {
        const auto it = m_designedPersonas.constFind(requestedVoice);
        if (it != m_designedPersonas.cend()) {
            rawVoice = stripOpenAiPrefix(it->baseVoice);
            personaInstructions = it->instructions;
        }
        if (rawVoice.isEmpty())
            rawVoice = QStringLiteral("marin");
    } else {
        rawVoice = stripOpenAiPrefix(requestedVoice);
        if (rawVoice.isEmpty())
            rawVoice = QStringLiteral("marin");
    }

    QString instructions;
    if (supportsStyle()) {
        const QString sceneMood = request.style.trimmed();
        if (!personaInstructions.isEmpty() && !sceneMood.isEmpty())
            instructions = personaInstructions + QStringLiteral(" For this passage: ") + sceneMood;
        else if (!personaInstructions.isEmpty())
            instructions = personaInstructions;
        else
            instructions = sceneMood;
    }

    const bool streamPcm = (m_preset == Preset::OpenAi && request.stream);
    const QString responseFormat = streamPcm ? QStringLiteral("pcm") : QStringLiteral("wav");
    const QJsonObject body = OpenAiWire::speechBody(m_speechModel, request.text, rawVoice, instructions, responseFormat);
    const qint64 estimatedTokens = request.text.isEmpty() ? 0 : qMax<qint64>(1, request.text.size() / 4);
    return new OpenAiCompatReply(send("POST", QStringLiteral("/audio/speech"), body), OpenAiCompatReply::Speech, name(),
                                 m_speechModel, request.feature, false, m_maxBodyBytes, estimatedTokens, this,
                                 streamPcm);
}

Ai::Reply *OpenAiCompatProvider::listVoices(const QString &language) {
    Q_UNUSED(language);
    if (m_speechModel.isEmpty())
        return new ImmediateErrorReply(
            {Ai::Error::Unsupported, QStringLiteral("%1 doesn't provide speech synthesis.").arg(name()), 0}, this);
    return new ReadyVoicesReply(builtinOpenAiVoices(), this);
}

Ai::Reply *OpenAiCompatProvider::design(const Ai::VoiceDesign &voice) {
    if (m_preset != Preset::OpenAi || m_speechModel.isEmpty()) {
        return new ImmediateErrorReply(
            {Ai::Error::Unsupported, QStringLiteral("%1 doesn't provide voice design.").arg(name()), 0}, this);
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
    const QString baseVoice = pickBaseVoice(voice);
    const QString instructions = buildPersonaInstructions(voice);
    const QString shortId = QUuid::createUuid().toString(QUuid::Id128).left(12);

    Ai::Voice designed;
    designed.id = QStringLiteral("openai:designed:") + shortId;
    designed.name = voice.name.simplified().isEmpty() ? tr("Narrator") : voice.name.simplified();
    designed.description = voice.description.simplified();
    designed.prompt = designed.description;
    designed.gender = voice.gender.trimmed().toLower();
    designed.language = voice.language.trimmed().isEmpty() ? QStringLiteral("en-US") : voice.language.trimmed();
    designed.provider = QStringLiteral("openai");
    designed.persona = QStringLiteral("Storyteller");
    designed.baseVoice = QStringLiteral("openai:") + baseVoice;
    designed.instructions = instructions;
    designed.designed = true;

    QString sample = voice.sampleText.simplified();
    if (sample.isEmpty())
        sample = QStringLiteral("This is how your book will sound when read aloud.");
    else if (sample.size() > 400)
        sample = sample.left(400).trimmed();

    const QJsonObject body =
        OpenAiWire::speechBody(m_speechModel, sample, baseVoice, instructions, QStringLiteral("pcm"));
    const qint64 estimatedTokens = qMax<qint64>(1, sample.size() / 4);
    auto *reply = new OpenAiCompatReply(send("POST", QStringLiteral("/audio/speech"), body), OpenAiCompatReply::Design,
                                        name(), m_speechModel, QStringLiteral("voice design"), false, m_maxBodyBytes,
                                        estimatedTokens, this, true);
    QPointer<OpenAiCompatProvider> self(this);
    reply->setDesignedVoice(designed, [self](const Ai::Voice &created) {
        if (self)
            self->registerDesignedPersona(created.id, created.baseVoice, created.instructions);
    });
    return reply;
}

Ai::Reply *OpenAiCompatProvider::forget(const QString &voiceId) {
    unregisterDesignedPersona(voiceId);
    return new ReadyVoicesReply({}, this);
}

Ai::Reply *OpenAiCompatProvider::generateImage(const Ai::ImageRequest &request) {
    if (m_preset != Preset::OpenAi || m_imageModel.isEmpty()) {
        return new ImmediateErrorReply(
            {Ai::Error::Unsupported, QStringLiteral("%1 doesn't provide image generation.").arg(name()), 0}, this);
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
    const QString prompt = request.prompt.trimmed();
    if (prompt.isEmpty()) {
        return new ImmediateErrorReply(
            {Ai::Error::Invalid, QStringLiteral("Illustration prompt is empty."), 0}, this);
    }

    constexpr int kImageTimeoutMs = 120000;
    const QString feature = request.feature.isEmpty() ? QStringLiteral("illustrate") : request.feature;
    const QString fullPrompt = OpenAiWire::imagePromptWithReferences(request);
    const qint64 estimatedTokens = qMax<qint64>(1, fullPrompt.size() / 4);

    QList<Ai::ImageRequest::ReferenceImage> validRefs;
    for (const Ai::ImageRequest::ReferenceImage &ref : request.references) {
        if (!ref.bytes.isEmpty()) {
            validRefs.append(ref);
            if (validRefs.size() >= 2)
                break;
        }
    }

    QNetworkReply *netReply = nullptr;
    if (validRefs.isEmpty()) {
        const QJsonObject body = OpenAiWire::imageGenerationBody(
            m_imageModel, request, m_imageQuality, m_imageComplexity, QStringLiteral("jpeg"), 90);
        netReply = send("POST", QStringLiteral("/images/generations"), body, {}, kImageTimeoutMs);
    } else {
        auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
        auto addField = [multiPart](const QByteArray &fieldName, const QString &value) {
            QHttpPart part;
            part.setHeader(QNetworkRequest::ContentDispositionHeader,
                           QByteArrayLiteral("form-data; name=\"") + fieldName + QByteArrayLiteral("\""));
            part.setBody(value.toUtf8());
            multiPart->append(part);
        };
        addField("model", m_imageModel);
        addField("prompt", fullPrompt);
        addField("n", QStringLiteral("1"));
        addField("size", OpenAiWire::imageSizeForAspect(request.aspectRatio));
        addField("quality", m_imageQuality);
        addField("complexity", m_imageComplexity);
        addField("output_format", QStringLiteral("jpeg"));
        addField("output_compression", QStringLiteral("90"));
        addField("background", QStringLiteral("opaque"));

        for (qsizetype i = 0; i < validRefs.size(); ++i) {
            const Ai::ImageRequest::ReferenceImage &ref = validRefs.at(i);
            const QString mime = sanitizeImageMime(ref.mimeType);
            const QByteArray ext = (mime == QLatin1String("image/png"))
                                       ? QByteArrayLiteral("png")
                                       : (mime == QLatin1String("image/webp") ? QByteArrayLiteral("webp")
                                                                              : QByteArrayLiteral("jpg"));
            QHttpPart imgPart;
            imgPart.setHeader(QNetworkRequest::ContentTypeHeader, mime.toLatin1());
            imgPart.setHeader(QNetworkRequest::ContentDispositionHeader,
                              QByteArrayLiteral("form-data; name=\"image[]\"; filename=\"ref") +
                                  QByteArray::number(i) + QByteArrayLiteral(".") + ext + QByteArrayLiteral("\""));
            imgPart.setBody(ref.bytes);
            multiPart->append(imgPart);
        }
        // Do NOT set Content-Type: application/json — Qt writes multipart/form-data; boundary=...
        QNetworkRequest netReq = makeRequest(QStringLiteral("/images/edits"), {}, kImageTimeoutMs, false);
        netReply = m_network.post(netReq, multiPart);
        multiPart->setParent(netReply);
    }

    return new OpenAiCompatReply(netReply, OpenAiCompatReply::Image, name(), m_imageModel, feature, false,
                                 m_maxBodyBytes, estimatedTokens, this);
}

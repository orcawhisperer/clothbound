#include "ai/elevenlabsprovider.h"

#include "formats/audiopcm.h"
#include "formats/tsanhandoff.h"

#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRegularExpression>
#include <QStringList>
#include <functional>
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

int retryAfterFrom(const QNetworkReply *reply) {
    if (!reply)
        return 0;
    bool ok = false;
    const int secs = reply->rawHeader("Retry-After").trimmed().toInt(&ok);
    return (ok && secs > 0) ? secs : 0;
}

qint64 characterCountFrom(const QNetworkReply *reply, qint64 fallback) {
    if (reply) {
        bool ok = false;
        const qint64 chars = reply->rawHeader("x-character-count").trimmed().toLongLong(&ok);
        if (ok && chars > 0)
            return chars;
    }
    return qMax<qint64>(0, fallback);
}

struct DetailInfo {
    QString status;
    QString message;
};

DetailInfo extractDetail(const QByteArray &body) {
    DetailInfo info;
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (doc.isObject()) {
        const QJsonObject root = doc.object();
        const QJsonValue detailVal = root.value(QStringLiteral("detail"));
        if (detailVal.isObject()) {
            const QJsonObject detailObj = detailVal.toObject();
            info.status = detailObj.value(QStringLiteral("status")).toString().trimmed().toLower();
            info.message = detailObj.value(QStringLiteral("message")).toString().trimmed();
        } else if (detailVal.isString()) {
            info.message = detailVal.toString().trimmed();
        } else if (detailVal.isArray()) {
            QStringList msgs;
            for (const QJsonValue &entry : detailVal.toArray()) {
                const QString m = entry.toObject().value(QStringLiteral("msg")).toString().trimmed();
                if (!m.isEmpty())
                    msgs.append(m);
            }
            info.message = msgs.join(QStringLiteral("; "));
        }
        if (info.message.isEmpty())
            info.message = root.value(QStringLiteral("message")).toString().trimmed();
    }
    if (info.message.isEmpty())
        info.message = QString::fromUtf8(body.left(300)).trimmed();
    return info;
}

bool isMissingPermissionsError(int code, const QByteArray &body) {
    if (code != 401 && code != 403)
        return false;
    const DetailInfo info = extractDetail(body);
    const QString lowerMsg = info.message.toLower();
    return info.status == QLatin1String("missing_permissions") ||
           info.status.contains(QLatin1String("permission")) ||
           lowerMsg.contains(QLatin1String("missing_permissions")) ||
           lowerMsg.contains(QLatin1String("user_read"));
}

bool isOutputFormatNotAllowedError(int code, const QByteArray &body) {
    if (code != 403 && code != 400 && code != 422)
        return false;
    const DetailInfo info = extractDetail(body);
    const QString lowerMsg = info.message.toLower();
    return info.status == QLatin1String("output_format_not_allowed") ||
           lowerMsg.contains(QLatin1String("output_format_not_allowed")) ||
           (code == 403 && lowerMsg.contains(QLatin1String("pcm_24000")));
}

QString titleCaseWord(const QString &word) {
    const QString trimmed = word.trimmed();
    if (trimmed.isEmpty())
        return {};
    return trimmed[0].toUpper() + trimmed.mid(1);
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

using SendFn = std::function<QNetworkReply *(const QByteArray &, const QString &, const QJsonObject &, const QString &)>;

class ElevenLabsReply : public Ai::Reply {
public:
    enum Mode { Check, Voices, Speech, Design, SavePreview, Forget };

    ElevenLabsReply(QNetworkReply *reply, Mode mode, const QString &model, const QString &feature,
                    qsizetype textCap, int sampleRate, qint64 fallbackChars,
                    QPointer<ElevenLabsProvider> provider, SendFn sender, QObject *parent)
        : Ai::Reply(parent),
          m_mode(mode),
          m_textCap(textCap),
          m_fallbackChars(fallbackChars),
          m_provider(std::move(provider)),
          m_sender(std::move(sender)) {
        m_model = model;
        m_feature = feature;
        m_sampleRate = sampleRate;
        follow(reply);
    }

    void setKeyOverride(const QString &keyOverride) { m_keyOverride = keyOverride; }
    void setRawVoiceId(const QString &rawVoiceId) { m_rawVoiceId = rawVoiceId; }
    void setRetryBody(const QJsonObject &body) { m_retryBody = body; }
    void setDesignMetadata(const Ai::VoiceDesign &design) { m_design = design; }

    void abort() override {
        m_aborted = true;
        abortAndFinish({Ai::Error::Cancelled, QStringLiteral("Cancelled."), 0});
    }

private:
    void follow(QNetworkReply *next) {
        if (m_reply) {
            m_reply->disconnect(this);
            m_reply->deleteLater();
        }
        m_reply = next;
        if (!m_reply) {
            finish({Ai::Error::Offline, QStringLiteral("Can't reach ElevenLabs."), 0});
            return;
        }
        m_reply->setParent(this);
        connect(m_reply, &QNetworkReply::readyRead, this, &ElevenLabsReply::onReadyRead);
        connect(m_reply, &QNetworkReply::finished, this, &ElevenLabsReply::onFinished);
    }

    void abortAndFinish(const Ai::Error &error) {
        if (m_reply) {
            m_reply->disconnect(this);
            if (m_reply->isRunning())
                m_reply->abort();
        }
        finish(error);
    }

    int status() const {
        return m_reply ? m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() : 0;
    }

    bool isHttpSuccess() const {
        const int code = status();
        return code >= 200 && code < 300;
    }

    qsizetype activeBodyCap(int code) const {
        if (code >= 400 || code < 200)
            return m_textCap;
        return (m_mode == Speech || m_mode == Design) ? ElevenLabsProvider::kMaxSpeechBodyBytes : m_textCap;
    }

    void onReadyRead() {
        if (m_aborted || isFinished() || !m_reply)
            return;
        const QByteArray chunk = m_reply->readAll();
        if (chunk.isEmpty())
            return;
        const int code = status();
        if (m_mode == Speech && code >= 200 && code < 300) {
            if (chunk.size() > ElevenLabsProvider::kMaxSpeechBodyBytes ||
                m_streamBytes > ElevenLabsProvider::kMaxSpeechBodyBytes - chunk.size()) {
                abortAndFinish({Ai::Error::Server, QStringLiteral("ElevenLabs response exceeded size limit."), 0});
                return;
            }
            m_streamBytes += chunk.size();
            const QByteArray aligned = m_pcmAligner.feed(chunk);
            if (!aligned.isEmpty())
                addAudio(aligned);
            return;
        }
        const qsizetype cap = activeBodyCap(code);
        if (chunk.size() > cap || m_body.size() > cap - chunk.size()) {
            m_body.clear();
            abortAndFinish({Ai::Error::Server, QStringLiteral("ElevenLabs response exceeded size limit."), 0});
            return;
        }
        m_body.append(chunk);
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

        // Enforce ManualRedirectPolicy strictly: reject all 3xx responses.
        if (code >= 300 && code < 400) {
            finish(ElevenLabsProvider::parseError(code, {}, false));
            return;
        }

        if (m_mode == Speech) {
            if (isHttpSuccess() && m_reply->error() == QNetworkReply::NoError) {
                if (tail.size() > ElevenLabsProvider::kMaxSpeechBodyBytes ||
                    m_streamBytes > ElevenLabsProvider::kMaxSpeechBodyBytes - tail.size()) {
                    finish({Ai::Error::Server, QStringLiteral("ElevenLabs response exceeded size limit."), 0});
                    return;
                }
                m_streamBytes += tail.size();
                if (!tail.isEmpty()) {
                    const QByteArray aligned = m_pcmAligner.feed(tail);
                    if (!aligned.isEmpty())
                        addAudio(aligned);
                }
                if (m_audio.isEmpty()) {
                    finish({Ai::Error::Invalid, QStringLiteral("No audio came back."), 0});
                    return;
                }
                m_usage.inputTokens = characterCountFrom(m_reply, m_fallbackChars);
                const double seconds = double(m_audio.size()) / (2.0 * double(qMax(1, m_sampleRate)));
                m_usage.audioTokens = qMax<qint64>(1, qint64(seconds * 25.0));
                finish();
                return;
            }

            if (tail.size() <= m_textCap && m_body.size() <= m_textCap - tail.size())
                m_body.append(tail);
            const QByteArray errBody = std::move(m_body);
            m_body.clear();

            // Free-tier fallback: if pcm_24000 is rejected with 403 output_format_not_allowed,
            // retry once with pcm_16000 and remember for the session.
            if (!m_retried && m_sampleRate == 24000 && m_audio.isEmpty() && m_sender &&
                isOutputFormatNotAllowedError(code, errBody)) {
                m_retried = true;
                m_sampleRate = 16000;
                m_pcmAligner.reset();
                m_streamBytes = 0;
                if (m_provider)
                    m_provider->setUsePcm16Fallback(true);
                const QString path = QStringLiteral("/v1/text-to-speech/%1/stream?output_format=pcm_16000")
                                         .arg(m_rawVoiceId);
                follow(m_sender("POST", path, m_retryBody, {}));
                return;
            }

            finish(ElevenLabsProvider::parseError(code >= 200 ? code : 0, errBody,
                                                  m_reply->error() == QNetworkReply::OperationCanceledError,
                                                  m_reply->errorString(),
                                                  code == 429 ? retryAfterFrom(m_reply) : 0));
            return;
        }

        const qsizetype cap = activeBodyCap(code);
        if (tail.size() > cap || m_body.size() > cap - tail.size()) {
            m_body.clear();
            finish({Ai::Error::Server, QStringLiteral("ElevenLabs response exceeded size limit."), 0});
            return;
        }
        m_body.append(tail);
        const QByteArray body = std::move(m_body);
        m_body.clear();

        // Scoped-key fallback for checkKey(): if /v1/user/subscription returns
        // missing_permissions / user_read error, verify via /v2/voices?page_size=1.
        if (m_mode == Check && !m_retried && m_sender && isMissingPermissionsError(code, body)) {
            m_retried = true;
            follow(m_sender("GET", QStringLiteral("/v2/voices?page_size=1"), {}, m_keyOverride));
            return;
        }

        // Catalog v2 -> v1 fallback on 404.
        if (m_mode == Voices && !m_retried && m_sender && code == 404) {
            m_retried = true;
            follow(m_sender("GET", QStringLiteral("/v1/voices"), {}, {}));
            return;
        }

        // Voice Design pcm_24000 -> pcm_16000 fallback on 403 output_format_not_allowed.
        if (m_mode == Design && !m_retried && m_sampleRate == 24000 && m_sender &&
            isOutputFormatNotAllowedError(code, body)) {
            m_retried = true;
            m_sampleRate = 16000;
            if (m_provider)
                m_provider->setUsePcm16Fallback(true);
            follow(m_sender("POST", QStringLiteral("/v1/text-to-voice/design?output_format=pcm_16000"),
                            m_retryBody, {}));
            return;
        }

        // Deleting a voice that is already gone is treated as success.
        if (m_mode == Forget && code == 404) {
            finish();
            return;
        }

        if (!isHttpSuccess() || m_reply->error() != QNetworkReply::NoError) {
            finish(ElevenLabsProvider::parseError(code >= 200 ? code : 0, body,
                                                  m_reply->error() == QNetworkReply::OperationCanceledError,
                                                  m_reply->errorString(),
                                                  code == 429 ? retryAfterFrom(m_reply) : 0));
            return;
        }

        switch (m_mode) {
        case Check: {
            QJsonParseError parseErr;
            const QJsonDocument doc = QJsonDocument::fromJson(body, &parseErr);
            if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
                finish({Ai::Error::Server, QStringLiteral("ElevenLabs returned an incomplete response."), 0});
                return;
            }
            m_result = doc.object();
            finish();
            return;
        }
        case Voices: {
            QJsonParseError parseErr;
            const QJsonDocument doc = QJsonDocument::fromJson(body, &parseErr);
            if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
                finish({Ai::Error::Server, QStringLiteral("ElevenLabs returned an incomplete response."), 0});
                return;
            }
            m_voices = ElevenLabsProvider::parseVoices(doc.object());
            finish();
            return;
        }
        case Design: {
            QJsonParseError parseErr;
            const QJsonDocument doc = QJsonDocument::fromJson(body, &parseErr);
            if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
                finish({Ai::Error::Server, QStringLiteral("ElevenLabs returned an incomplete response."), 0});
                return;
            }
            const QJsonArray previews = doc.object().value(QStringLiteral("previews")).toArray();
            for (const QJsonValue &val : previews) {
                const QJsonObject obj = val.toObject();
                const QString genId = obj.value(QStringLiteral("generated_voice_id")).toString().trimmed();
                const QByteArray b64 = obj.value(QStringLiteral("audio_base_64")).toString().toLatin1();
                QByteArray pcm = QByteArray::fromBase64(b64);
                if ((pcm.size() & 1) != 0)
                    pcm.chop(1);
                if (genId.isEmpty() || pcm.isEmpty())
                    continue;
                Ai::VoicePreview preview;
                preview.generatedVoiceId = genId;
                preview.pcm = std::move(pcm);
                preview.sampleRate = m_sampleRate;
                const double secs = obj.value(QStringLiteral("duration_secs")).toDouble(0.0);
                preview.durationSecs = secs > 0.0 ? secs
                                                  : double(preview.pcm.size()) / (2.0 * double(qMax(1, m_sampleRate)));
                m_previews.append(std::move(preview));
            }
            if (m_previews.isEmpty()) {
                finish({Ai::Error::Invalid, QStringLiteral("No voice previews came back from ElevenLabs."), 0});
                return;
            }
            m_audio = m_previews.first().pcm;
            m_sampleRate = m_previews.first().sampleRate;
            m_usage.inputTokens = characterCountFrom(m_reply, m_fallbackChars);
            m_usage.audioTokens = qMax<qint64>(1, qint64(m_previews.first().durationSecs * 25.0));
            finish();
            return;
        }
        case SavePreview: {
            QJsonParseError parseErr;
            const QJsonDocument doc = QJsonDocument::fromJson(body, &parseErr);
            if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
                finish({Ai::Error::Server, QStringLiteral("ElevenLabs returned an incomplete response."), 0});
                return;
            }
            const QJsonObject obj = doc.object();
            const QString voiceId = obj.value(QStringLiteral("voice_id")).toString().trimmed();
            if (voiceId.isEmpty()) {
                finish({Ai::Error::Invalid, QStringLiteral("ElevenLabs didn't return a voice identifier."), 0});
                return;
            }
            Ai::Voice saved;
            saved.id = QStringLiteral("elevenlabs:") + voiceId;
            saved.name = m_design.name.trimmed().isEmpty()
                             ? obj.value(QStringLiteral("name")).toString().trimmed()
                             : m_design.name.trimmed();
            if (saved.name.isEmpty())
                saved.name = voiceId;
            saved.provider = QStringLiteral("elevenlabs");
            saved.description = m_design.description.trimmed();
            saved.prompt = m_design.description.trimmed();
            saved.gender = m_design.gender.trimmed().toLower();
            saved.language = m_design.language.trimmed().isEmpty() ? QStringLiteral("en") : m_design.language.trimmed();
            saved.persona = QStringLiteral("Storyteller");
            saved.designed = true;
            m_voices = {saved};
            finish();
            return;
        }
        case Forget:
            finish();
            return;
        case Speech:
            return;
        }
    }

    QPointer<QNetworkReply> m_reply;
    Mode m_mode;
    qsizetype m_textCap = ElevenLabsProvider::kMaxTextBodyBytes;
    qint64 m_fallbackChars = 0;
    QPointer<ElevenLabsProvider> m_provider;
    SendFn m_sender;
    QString m_keyOverride;
    QString m_rawVoiceId;
    QJsonObject m_retryBody;
    Ai::VoiceDesign m_design;
    bool m_aborted = false;
    bool m_retried = false;
    qsizetype m_streamBytes = 0;
    QByteArray m_body;
    AudioPcm::PcmStreamAligner m_pcmAligner;
};

}  // namespace

ElevenLabsProvider::ElevenLabsProvider(QObject *parent, const QUrl &endpointOverride)
    : Ai::Provider(parent), m_baseUrl(QStringLiteral("https://api.elevenlabs.io/v1")) {
    if (!endpointOverride.isEmpty()) {
        if (isHttpsEndpointUrl(endpointOverride) || isLoopbackHttpUrl(endpointOverride))
            m_baseUrl = sanitizeBaseUrl(endpointOverride);
    }
}

bool ElevenLabsProvider::isHttpsEndpointUrl(const QUrl &url) {
    if (!url.isValid() || url.isEmpty() || url.host().isEmpty())
        return false;
    if (!url.userInfo().isEmpty())
        return false;
    return url.scheme().compare(QLatin1String("https"), Qt::CaseInsensitive) == 0;
}

void ElevenLabsProvider::setStandardModel(const QString &model) {
    QString clean = model.trimmed();
    clean.remove(QLatin1Char('\r'));
    clean.remove(QLatin1Char('\n'));
    if (clean == QLatin1String("eleven_v3") || clean == QLatin1String("eleven_multilingual_v2"))
        m_standardModel = clean;
    else
        m_standardModel = QStringLiteral("eleven_multilingual_v2");
}

void ElevenLabsProvider::setMaxBodyBytes(qsizetype bytes) {
    m_maxBodyBytes = qBound<qsizetype>(1024, bytes, kMaxSpeechBodyBytes);
}

QString ElevenLabsProvider::privacyNote() const {
    return tr("Sends only the passages you listen to or preview to ElevenLabs with your key.");
}

void ElevenLabsProvider::setKey(const QString &key) {
    const QString trimmed = key.trimmed();
    if (trimmed != m_key) {
        m_key = trimmed;
        m_usePcm16Fallback = false;
    }
}

QString ElevenLabsProvider::speechModelName(bool economy) const {
    return economy ? m_economyModel : m_standardModel;
}

QString ElevenLabsProvider::designModelName() const {
    return m_standardModel == QLatin1String("eleven_v3") ? QStringLiteral("eleven_ttv_v3")
                                                         : QStringLiteral("eleven_multilingual_ttv_v2");
}

bool ElevenLabsProvider::isValidVoiceId(const QString &rawId) {
    static const QRegularExpression kValidId(QStringLiteral("^[A-Za-z0-9_-]{1,128}$"));
    return kValidId.match(rawId).hasMatch();
}

QString ElevenLabsProvider::stripVoicePrefix(const QString &voiceId) {
    const QString trimmed = voiceId.trimmed();
    if (trimmed.startsWith(QLatin1String("elevenlabs:")))
        return trimmed.mid(11);
    return trimmed;
}

QString ElevenLabsProvider::buildVoiceDescription(const Ai::VoiceDesign &voice) {
    QString desc = voice.description.simplified();
    const QString gender = voice.gender.trimmed().toLower();
    if (!gender.isEmpty() && !desc.contains(gender, Qt::CaseInsensitive)) {
        if (!desc.isEmpty() && !desc.endsWith(QLatin1Char('.')))
            desc += QLatin1Char('.');
        desc += QStringLiteral(" ") + titleCaseWord(gender) + QStringLiteral(" voice.");
    }
    const QString lang = voice.language.trimmed();
    if (!lang.isEmpty() && !desc.contains(lang, Qt::CaseInsensitive)) {
        if (!desc.isEmpty() && !desc.endsWith(QLatin1Char('.')))
            desc += QLatin1Char('.');
        desc += QStringLiteral(" Language: %1.").arg(lang);
    }
    desc = desc.simplified();
    if (desc.size() < 20) {
        if (!desc.isEmpty())
            desc += QLatin1Char(' ');
        desc += QStringLiteral("Warm, natural audiobook narrator with a clear, steady storytelling voice.");
    }
    if (desc.size() > 1000)
        desc = desc.left(1000).trimmed();
    return desc;
}

QString ElevenLabsProvider::buildDesignSampleText(const Ai::VoiceDesign &voice) {
    static const QString kPadding = QStringLiteral(
        "The evening wind moved softly across the quiet harbour as lanterns came on along the stone quay, "
        "and the steady murmur of the tide settled into a calm, unhurried rhythm.");
    QString text = voice.sampleText.simplified();
    if (text.size() < 100) {
        if (!text.isEmpty()) {
            if (!text.endsWith(QLatin1Char('.')) && !text.endsWith(QLatin1Char('!')) &&
                !text.endsWith(QLatin1Char('?')))
                text += QLatin1Char('.');
            text += QLatin1Char(' ');
        }
        text += kPadding;
    }
    if (text.size() > 1000)
        text = text.left(1000).trimmed();
    return text;
}

QJsonObject ElevenLabsProvider::speechBody(const Ai::SpeechRequest &request, const QString &model) {
    QJsonObject settings{
        {QStringLiteral("stability"), 0.50},
        {QStringLiteral("similarity_boost"), 0.75},
        {QStringLiteral("style"), 0.0},
    };
    const QString style = request.style.trimmed();
    if (!style.isEmpty() && model != QLatin1String("eleven_flash_v2_5")) {
        const QString lower = style.toLower();
        const bool dramatic = lower.contains(QLatin1String("dramatic")) ||
                              lower.contains(QLatin1String("expressive")) ||
                              lower.contains(QLatin1String("intense")) ||
                              lower.contains(QLatin1String("urgent")) ||
                              lower.contains(QLatin1String("excited"));
        // eleven_v3 restricts stability to discrete buckets (0.0, 0.5, 1.0).
        if (model != QLatin1String("eleven_v3"))
            settings.insert(QStringLiteral("stability"), dramatic ? 0.38 : 0.45);
        settings.insert(QStringLiteral("style"), dramatic ? 0.35 : 0.15);
    }

    QJsonObject body{
        {QStringLiteral("text"), request.text},
        {QStringLiteral("model_id"), model},
        {QStringLiteral("voice_settings"), settings},
    };
    const QString prev = request.previousText.simplified();
    if (!prev.isEmpty())
        body.insert(QStringLiteral("previous_text"), prev.right(250));
    const QString next = request.nextText.simplified();
    if (!next.isEmpty())
        body.insert(QStringLiteral("next_text"), next.left(250));
    return body;
}

QJsonObject ElevenLabsProvider::designBody(const Ai::VoiceDesign &voice, const QString &model) {
    return QJsonObject{
        {QStringLiteral("voice_description"), buildVoiceDescription(voice)},
        {QStringLiteral("text"), buildDesignSampleText(voice)},
        {QStringLiteral("model_id"), model},
    };
}

QJsonObject ElevenLabsProvider::savePreviewBody(const Ai::VoiceDesign &voice, const QString &generatedVoiceId) {
    const QString name = voice.name.simplified().isEmpty() ? QStringLiteral("Narrator") : voice.name.simplified();
    return QJsonObject{
        {QStringLiteral("voice_name"), name.left(100)},
        {QStringLiteral("voice_description"), buildVoiceDescription(voice)},
        {QStringLiteral("generated_voice_id"), generatedVoiceId.trimmed()},
    };
}

Ai::Voice ElevenLabsProvider::parseVoice(const QJsonObject &json) {
    Ai::Voice voice;
    const QString rawId = json.value(QStringLiteral("voice_id")).toString().trimmed();
    if (rawId.isEmpty())
        return voice;
    voice.id = QStringLiteral("elevenlabs:") + rawId;
    voice.provider = QStringLiteral("elevenlabs");
    voice.name = json.value(QStringLiteral("name")).toString().trimmed();
    if (voice.name.isEmpty())
        voice.name = rawId;

    const QJsonObject labels = json.value(QStringLiteral("labels")).toObject();
    voice.gender = labels.value(QStringLiteral("gender")).toString().trimmed().toLower();
    voice.accent = titleCaseWord(labels.value(QStringLiteral("accent")).toString());

    // Prefer verified_languages locale/language, then labels.language, defaulting to "en".
    QString lang;
    const QJsonArray verifiedLangs = json.value(QStringLiteral("verified_languages")).toArray();
    for (const QJsonValue &entry : verifiedLangs) {
        const QJsonObject obj = entry.toObject();
        const QString locale = obj.value(QStringLiteral("locale")).toString().trimmed();
        const QString code = obj.value(QStringLiteral("language")).toString().trimmed();
        if (!locale.isEmpty()) {
            lang = locale;
            break;
        }
        if (!code.isEmpty() && lang.isEmpty())
            lang = code;
    }
    if (lang.isEmpty())
        lang = labels.value(QStringLiteral("language")).toString().trimmed();
    voice.language = lang.isEmpty() ? QStringLiteral("en") : lang;

    const QString category = json.value(QStringLiteral("category")).toString().trimmed().toLower();
    voice.designed = (category == QLatin1String("generated"));

    QStringList descParts;
    const QString primaryDesc = json.value(QStringLiteral("description")).toString().simplified();
    if (!primaryDesc.isEmpty())
        descParts.append(primaryDesc);
    const QString labelAge = labels.value(QStringLiteral("age")).toString().simplified();
    const QString labelDesc = labels.value(QStringLiteral("description")).toString().simplified();
    const QString useCase = labels.value(QStringLiteral("use_case")).toString().simplified();
    QStringList tags;
    for (const QString &tag : {labelAge, labelDesc, useCase}) {
        if (tag.isEmpty())
            continue;
        if (!primaryDesc.contains(tag, Qt::CaseInsensitive))
            tags.append(tag);
    }
    if (!tags.isEmpty())
        descParts.append(titleCaseWord(tags.join(QStringLiteral(", "))));
    voice.description = descParts.join(QStringLiteral(" · "));
    if (voice.designed)
        voice.prompt = !primaryDesc.isEmpty() ? primaryDesc : voice.description;

    const QString useCaseLower = useCase.toLower();
    if (category.isEmpty() || category == QLatin1String("premade") || category == QLatin1String("generated") ||
        category == QLatin1String("cloned") || category == QLatin1String("professional") ||
        useCaseLower.contains(QLatin1String("narrat")) || useCaseLower.contains(QLatin1String("audiobook")) ||
        useCaseLower.contains(QLatin1String("story"))) {
        voice.persona = QStringLiteral("Storyteller");
    } else {
        voice.persona = titleCaseWord(useCase);
    }
    return voice;
}

QList<Ai::Voice> ElevenLabsProvider::parseVoices(const QJsonObject &json) {
    QList<Ai::Voice> out;
    const QJsonArray arr = json.value(QStringLiteral("voices")).toArray();
    out.reserve(arr.size());
    for (const QJsonValue &val : arr) {
        Ai::Voice v = parseVoice(val.toObject());
        if (!v.id.isEmpty())
            out.append(std::move(v));
    }
    return out;
}

Ai::Error ElevenLabsProvider::parseError(int status, const QByteArray &body, bool operationCanceled,
                                         const QString &networkErrorString, int retryAfterSeconds) {
    const DetailInfo info = extractDetail(body);
    Ai::Error result;
    result.message = info.message;
    result.retryAfterSeconds = qMax(0, retryAfterSeconds);

    if (operationCanceled) {
        result.kind = Ai::Error::Cancelled;
        if (result.message.isEmpty())
            result.message = QStringLiteral("Cancelled.");
        return result;
    }
    if (status == 0) {
        result.kind = Ai::Error::Offline;
        if (result.message.isEmpty())
            result.message = networkErrorString.isEmpty() ? QStringLiteral("Can't reach ElevenLabs.")
                                                          : networkErrorString;
        return result;
    }
    if (status >= 300 && status < 400) {
        result.kind = Ai::Error::Refused;
        result.message = QStringLiteral("ElevenLabs returned a redirect, which is not allowed.");
        return result;
    }
    if (status == 401 || info.status == QLatin1String("invalid_api_key") ||
        info.status == QLatin1String("unauthorized")) {
        result.kind = Ai::Error::BadKey;
    } else if (status == 402 || info.status.contains(QLatin1String("quota")) ||
               info.status.contains(QLatin1String("credit"))) {
        result.kind = Ai::Error::Budget;
    } else if (status == 403) {
        if (info.status == QLatin1String("missing_permissions"))
            result.kind = Ai::Error::BadKey;
        else
            result.kind = Ai::Error::Refused;
    } else if (status == 404) {
        result.kind = Ai::Error::NotFound;
    } else if (status == 429) {
        result.kind = Ai::Error::Limited;
    } else if (status == 400 || status == 422) {
        result.kind = Ai::Error::Invalid;
    } else if (status >= 500) {
        result.kind = Ai::Error::Server;
    } else {
        result.kind = Ai::Error::Invalid;
    }
    if (result.message.isEmpty())
        result.message = QStringLiteral("ElevenLabs answered %1.").arg(status);
    return result;
}

QUrl ElevenLabsProvider::buildUrl(const QString &path) const {
    QUrl url = m_baseUrl;
    // Guarantee credentials never ride in the URL.
    url.setUserInfo({});
    QString basePath = url.path();
    while (basePath.endsWith(QLatin1Char('/')))
        basePath.chop(1);

    QString relPath = path;
    QString query;
    const qsizetype qIdx = path.indexOf(QLatin1Char('?'));
    if (qIdx >= 0) {
        relPath = path.left(qIdx);
        query = path.mid(qIdx + 1);
    }
    if (!relPath.isEmpty() && !relPath.startsWith(QLatin1Char('/')))
        relPath.prepend(QLatin1Char('/'));

    // Avoid duplicating /v1 or nesting /v1/v2 when baseUrl ends in /v1.
    if (basePath.endsWith(QLatin1String("/v1")) &&
        (relPath.startsWith(QLatin1String("/v1/")) || relPath == QLatin1String("/v1") ||
         relPath.startsWith(QLatin1String("/v2/")) || relPath == QLatin1String("/v2"))) {
        basePath.chop(3);
    }

    url.setPath(basePath + relPath);
    if (!query.isEmpty())
        url.setQuery(query);
    return url;
}

QNetworkReply *ElevenLabsProvider::send(const QByteArray &method, const QString &path, const QJsonObject &body,
                                        const QString &keyOverride) {
    QNetworkRequest request(buildUrl(path));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(90000);
    const QString effectiveKey = (keyOverride.isNull() ? m_key : keyOverride).trimmed();
    if (!effectiveKey.isEmpty())
        request.setRawHeader("xi-api-key", effectiveKey.toUtf8());
    if (method == "GET")
        return m_network.get(request);
    if (method == "DELETE")
        return m_network.deleteResource(request);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
    return m_network.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
}

Ai::Reply *ElevenLabsProvider::check() { return checkKey(m_key); }

Ai::Reply *ElevenLabsProvider::checkKey(const QString &candidateKey) {
    const QString key = candidateKey.trimmed();
    if (key.isEmpty()) {
        return new ImmediateErrorReply({Ai::Error::NoKey, QStringLiteral("Add your ElevenLabs API key first."), 0},
                                       this);
    }
    QPointer<ElevenLabsProvider> guard(this);
    SendFn sender = [guard](const QByteArray &m, const QString &p, const QJsonObject &b, const QString &k) {
        return guard ? guard->send(m, p, b, k) : nullptr;
    };
    auto *reply = new ElevenLabsReply(send("GET", QStringLiteral("/v1/user/subscription"), {}, key),
                                      ElevenLabsReply::Check, {}, QStringLiteral("check"), m_maxBodyBytes, 24000, 0,
                                      guard, std::move(sender), this);
    reply->setKeyOverride(key);
    return reply;
}

Ai::Reply *ElevenLabsProvider::listVoices(const QString &language) {
    Q_UNUSED(language);
    if (m_key.isEmpty()) {
        return new ImmediateErrorReply({Ai::Error::NoKey, QStringLiteral("Add your ElevenLabs API key first."), 0},
                                       this);
    }
    QPointer<ElevenLabsProvider> guard(this);
    SendFn sender = [guard](const QByteArray &m, const QString &p, const QJsonObject &b, const QString &k) {
        return guard ? guard->send(m, p, b, k) : nullptr;
    };
    return new ElevenLabsReply(send("GET", QStringLiteral("/v2/voices?page_size=100")), ElevenLabsReply::Voices, {},
                               QStringLiteral("voices"), m_maxBodyBytes, 24000, 0, guard, std::move(sender), this);
}

Ai::Reply *ElevenLabsProvider::synthesize(const Ai::SpeechRequest &request) {
    if (m_key.isEmpty()) {
        return new ImmediateErrorReply({Ai::Error::NoKey, QStringLiteral("Add your ElevenLabs API key first."), 0},
                                       this);
    }
    const QString rawVoiceId = stripVoicePrefix(request.voice);
    if (!isValidVoiceId(rawVoiceId)) {
        return new ImmediateErrorReply({Ai::Error::Invalid, QStringLiteral("Invalid ElevenLabs voice identifier."), 0},
                                       this);
    }
    const QString model = speechModelName(request.economy);
    const QJsonObject body = speechBody(request, model);
    const int rate = m_usePcm16Fallback ? 16000 : 24000;
    const QString fmt = m_usePcm16Fallback ? QStringLiteral("pcm_16000") : QStringLiteral("pcm_24000");
    const QString path = QStringLiteral("/v1/text-to-speech/%1/stream?output_format=%2").arg(rawVoiceId, fmt);
    QPointer<ElevenLabsProvider> guard(this);
    SendFn sender = [guard](const QByteArray &m, const QString &p, const QJsonObject &b, const QString &k) {
        return guard ? guard->send(m, p, b, k) : nullptr;
    };
    auto *reply = new ElevenLabsReply(send("POST", path, body), ElevenLabsReply::Speech, model, request.feature,
                                      m_maxBodyBytes, rate, qint64(request.text.size()), guard, std::move(sender),
                                      this);
    reply->setRawVoiceId(rawVoiceId);
    reply->setRetryBody(body);
    return reply;
}

Ai::Reply *ElevenLabsProvider::design(const Ai::VoiceDesign &voice) {
    if (m_key.isEmpty()) {
        return new ImmediateErrorReply({Ai::Error::NoKey, QStringLiteral("Add your ElevenLabs API key first."), 0},
                                       this);
    }
    const QString model = designModelName();
    const QJsonObject body = designBody(voice, model);
    const int rate = m_usePcm16Fallback ? 16000 : 24000;
    const QString fmt = m_usePcm16Fallback ? QStringLiteral("pcm_16000") : QStringLiteral("pcm_24000");
    const QString path = QStringLiteral("/v1/text-to-voice/design?output_format=%1").arg(fmt);
    const qint64 fallbackChars = qint64(body.value(QStringLiteral("text")).toString().size());
    QPointer<ElevenLabsProvider> guard(this);
    SendFn sender = [guard](const QByteArray &m, const QString &p, const QJsonObject &b, const QString &k) {
        return guard ? guard->send(m, p, b, k) : nullptr;
    };
    auto *reply = new ElevenLabsReply(send("POST", path, body), ElevenLabsReply::Design, model,
                                      QStringLiteral("voice design"), m_maxBodyBytes, rate, fallbackChars, guard,
                                      std::move(sender), this);
    reply->setRetryBody(body);
    reply->setDesignMetadata(voice);
    return reply;
}

Ai::Reply *ElevenLabsProvider::savePreview(const Ai::VoiceDesign &voice, const QString &generatedVoiceId) {
    if (m_key.isEmpty()) {
        return new ImmediateErrorReply({Ai::Error::NoKey, QStringLiteral("Add your ElevenLabs API key first."), 0},
                                       this);
    }
    const QString cleanId = generatedVoiceId.trimmed();
    if (!isValidVoiceId(cleanId)) {
        return new ImmediateErrorReply(
            {Ai::Error::Invalid, QStringLiteral("Invalid ElevenLabs preview identifier."), 0}, this);
    }
    const QJsonObject body = savePreviewBody(voice, cleanId);
    QPointer<ElevenLabsProvider> guard(this);
    SendFn sender = [guard](const QByteArray &m, const QString &p, const QJsonObject &b, const QString &k) {
        return guard ? guard->send(m, p, b, k) : nullptr;
    };
    auto *reply = new ElevenLabsReply(send("POST", QStringLiteral("/v1/text-to-voice"), body),
                                      ElevenLabsReply::SavePreview, designModelName(), QStringLiteral("voice design"),
                                      m_maxBodyBytes, 24000, 0, guard, std::move(sender), this);
    reply->setDesignMetadata(voice);
    return reply;
}

Ai::Reply *ElevenLabsProvider::forget(const QString &voiceId) {
    if (m_key.isEmpty()) {
        return new ImmediateErrorReply({Ai::Error::NoKey, QStringLiteral("Add your ElevenLabs API key first."), 0},
                                       this);
    }
    const QString rawVoiceId = stripVoicePrefix(voiceId);
    if (!isValidVoiceId(rawVoiceId)) {
        return new ImmediateErrorReply({Ai::Error::Invalid, QStringLiteral("Invalid ElevenLabs voice identifier."), 0},
                                       this);
    }
    QPointer<ElevenLabsProvider> guard(this);
    SendFn sender = [guard](const QByteArray &m, const QString &p, const QJsonObject &b, const QString &k) {
        return guard ? guard->send(m, p, b, k) : nullptr;
    };
    return new ElevenLabsReply(send("DELETE", QStringLiteral("/v1/voices/%1").arg(rawVoiceId)),
                               ElevenLabsReply::Forget, {}, {}, m_maxBodyBytes, 24000, 0, guard, std::move(sender),
                               this);
}

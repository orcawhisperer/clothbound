#include "ai/openaiwire.h"

#include <QJsonDocument>
#include <QRegularExpression>
#include <algorithm>

namespace OpenAiWire {

namespace {

QString messageRole(const Ai::Message &message) {
    return message.fromUser ? QStringLiteral("user") : QStringLiteral("assistant");
}

QString extractDeltaContent(const QJsonValue &value) {
    if (value.isString())
        return value.toString();
    if (value.isArray()) {
        QString out;
        for (const QJsonValue &partVal : value.toArray()) {
            const QJsonObject part = partVal.toObject();
            if (part.value(QStringLiteral("type")).toString() == QLatin1String("text"))
                out += part.value(QStringLiteral("text")).toString();
        }
        return out;
    }
    return {};
}

QString extractErrorMessage(const QJsonObject &json, const QByteArray &body) {
    const QJsonValue errVal = json.value(QStringLiteral("error"));
    QString message;
    if (errVal.isObject())
        message = errVal.toObject().value(QStringLiteral("message")).toString();
    else if (errVal.isString())
        message = errVal.toString();
    if (message.isEmpty())
        message = QString::fromUtf8(body.left(300)).trimmed();
    return message;
}

}  // namespace

QUrl joinEndpointUrl(const QUrl &baseUrl, const QString &relativePath) {
    QUrl url = baseUrl;
    QString base = url.path();
    while (base.endsWith(QLatin1Char('/')))
        base.chop(1);
    QString rel = relativePath;
    if (!rel.isEmpty() && !rel.startsWith(QLatin1Char('/')))
        rel.prepend(QLatin1Char('/'));
    if (base.endsWith(QLatin1String("/v1")) && rel.startsWith(QLatin1String("/v1/")))
        base.chop(3);
    url.setPath(base + rel);
    return url;
}

QJsonObject normalizeStrictSchema(const QJsonObject &schema) {
    QJsonObject out = schema;
    if (out.value(QStringLiteral("type")).toString() == QLatin1String("object")) {
        if (!out.contains(QStringLiteral("additionalProperties")))
            out.insert(QStringLiteral("additionalProperties"), false);
        if (out.value(QStringLiteral("properties")).isObject()) {
            const QJsonObject props = out.value(QStringLiteral("properties")).toObject();
            QJsonObject normalizedProps;
            for (auto it = props.constBegin(); it != props.constEnd(); ++it) {
                if (it.value().isObject())
                    normalizedProps.insert(it.key(), normalizeStrictSchema(it.value().toObject()));
                else
                    normalizedProps.insert(it.key(), it.value());
            }
            out.insert(QStringLiteral("properties"), normalizedProps);
        }
    }
    if (out.value(QStringLiteral("items")).isObject())
        out.insert(QStringLiteral("items"), normalizeStrictSchema(out.value(QStringLiteral("items")).toObject()));
    return out;
}

QJsonObject imageUrlPart(const QByteArray &imageBytes, const QString &mimeType) {
    const QString mime = mimeType.trimmed().isEmpty() ? QStringLiteral("image/png") : mimeType.trimmed();
    const QString dataUri =
        QStringLiteral("data:%1;base64,%2").arg(mime, QString::fromLatin1(imageBytes.toBase64()));
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("image_url")},
        {QStringLiteral("image_url"), QJsonObject{{QStringLiteral("url"), dataUri}}},
    };
}

QJsonArray buildChatMessages(const Ai::TextRequest &request) {
    QJsonArray messages;
    const QString system = request.system.trimmed();
    if (!system.isEmpty())
        messages.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("system")},
                                    {QStringLiteral("content"), system}});

    const bool hasImage = !request.imagePng.isEmpty();
    qsizetype lastUserIdx = -1;
    if (hasImage) {
        for (qsizetype i = 0; i < request.messages.size(); ++i)
            if (request.messages[i].fromUser)
                lastUserIdx = i;
    }

    for (qsizetype i = 0; i < request.messages.size(); ++i) {
        const Ai::Message &message = request.messages[i];
        if (hasImage && i == lastUserIdx) {
            QJsonArray content;
            if (!message.text.isEmpty())
                content.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                           {QStringLiteral("text"), message.text}});
            content.append(imageUrlPart(request.imagePng, request.imageMimeType));
            messages.append(QJsonObject{{QStringLiteral("role"), messageRole(message)},
                                        {QStringLiteral("content"), content}});
        } else {
            messages.append(QJsonObject{{QStringLiteral("role"), messageRole(message)},
                                        {QStringLiteral("content"), message.text}});
        }
    }
    if (hasImage && lastUserIdx < 0) {
        messages.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                                    {QStringLiteral("content"),
                                     QJsonArray{imageUrlPart(request.imagePng, request.imageMimeType)}}});
    }
    return messages;
}

QJsonObject chatBody(const Ai::TextRequest &request, const QString &model, const ChatBodyOptions &options) {
    QJsonObject body{
        {QStringLiteral("model"), model},
        {QStringLiteral("messages"), buildChatMessages(request)},
        {QStringLiteral("stream"), request.stream},
    };
    if (request.stream && options.includeStreamUsage)
        body.insert(QStringLiteral("stream_options"), QJsonObject{{QStringLiteral("include_usage"), true}});
    if (options.disableThinkingKwarg)
        body.insert(QStringLiteral("chat_template_kwargs"), QJsonObject{{QStringLiteral("enable_thinking"), false}});
    if (!request.schema.isEmpty()) {
        const QJsonObject schemaObj =
            options.normalizeStrictSchema ? normalizeStrictSchema(request.schema) : request.schema;
        body.insert(QStringLiteral("response_format"),
                    QJsonObject{{QStringLiteral("type"), QStringLiteral("json_schema")},
                                {QStringLiteral("json_schema"),
                                 QJsonObject{{QStringLiteral("name"),
                                              options.schemaName.isEmpty() ? QStringLiteral("answer")
                                                                           : options.schemaName},
                                             {QStringLiteral("strict"), options.strictSchema},
                                             {QStringLiteral("schema"), schemaObj}}}});
    }
    return body;
}

QJsonObject embeddingsBody(const QStringList &inputs, const QString &model) {
    return QJsonObject{
        {QStringLiteral("model"), model},
        {QStringLiteral("input"), QJsonArray::fromStringList(inputs)},
    };
}

QJsonObject speechBody(const QString &model, const QString &text, const QString &voice,
                       const QString &instructions, const QString &responseFormat) {
    QJsonObject body{
        {QStringLiteral("model"), model},
        {QStringLiteral("input"), text},
        {QStringLiteral("voice"), voice},
        {QStringLiteral("response_format"),
         responseFormat.isEmpty() ? QStringLiteral("wav") : responseFormat},
    };
    if (!instructions.isEmpty())
        body.insert(QStringLiteral("instructions"), instructions);
    return body;
}

QString imageSizeForAspect(const QString &aspectRatio) {
    const QString norm = aspectRatio.trimmed().toLower();
    if (norm == QLatin1String("1:1"))
        return QStringLiteral("1024x1024");
    if (norm == QLatin1String("3:4") || norm == QLatin1String("2:3") || norm == QLatin1String("9:16"))
        return QStringLiteral("1024x1536");
    return QStringLiteral("1536x1024");
}

QString imagePromptWithReferences(const Ai::ImageRequest &request) {
    const QString base = request.prompt.trimmed();
    if (request.references.isEmpty())
        return base;
    QStringList refNotes;
    int count = 0;
    for (const Ai::ImageRequest::ReferenceImage &ref : request.references) {
        if (ref.bytes.isEmpty())
            continue;
        ++count;
        const QString note = ref.note.simplified();
        if (!note.isEmpty())
            refNotes.append(QStringLiteral("Reference plate %1: %2.").arg(count).arg(note));
        if (count >= 2)
            break;
    }
    if (count == 0)
        return base;
    QString preamble = QStringLiteral(
        "Use the attached reference plate(s) strictly for visual continuity from earlier in the same book.\n"
        "PRESERVE identically from the reference plate(s): the characters' faces, age, build, skin tone, hair, "
        "period garments, artistic medium, linework/brushwork texture, and color palette.\n"
        "CHANGE completely for this new plate: create an entirely new scene, pose, camera framing, lighting, "
        "and background matching the brief below — do NOT copy the previous pose or layout.");
    if (!refNotes.isEmpty())
        preamble += QStringLiteral("\n") + refNotes.join(QLatin1Char(' '));
    return preamble + QStringLiteral("\n\nNew scene to illustrate:\n") + base;
}

QJsonObject imageGenerationBody(const QString &model, const Ai::ImageRequest &request, const QString &quality,
                                const QString &complexity, const QString &outputFormat, int outputCompression) {
    const QString fmt = outputFormat.trimmed().toLower().isEmpty() ? QStringLiteral("jpeg")
                                                                   : outputFormat.trimmed().toLower();
    QJsonObject body{
        {QStringLiteral("model"), model},
        {QStringLiteral("prompt"), imagePromptWithReferences(request)},
        {QStringLiteral("n"), 1},
        {QStringLiteral("size"), imageSizeForAspect(request.aspectRatio)},
        {QStringLiteral("quality"), quality.trimmed().isEmpty() ? QStringLiteral("medium") : quality.trimmed()},
        {QStringLiteral("complexity"),
         complexity.trimmed().isEmpty() ? QStringLiteral("high") : complexity.trimmed()},
        {QStringLiteral("output_format"), fmt},
        {QStringLiteral("background"), QStringLiteral("opaque")},
    };
    if (fmt == QLatin1String("jpeg") || fmt == QLatin1String("webp"))
        body.insert(QStringLiteral("output_compression"), qBound(1, outputCompression, 100));
    return body;
}

ImageResult parseImageResponse(const QByteArray &body, const QString &expectedFormat) {
    ImageResult out;
    QJsonParseError parseErr;
    const QJsonDocument doc = QJsonDocument::fromJson(body, &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
        out.error = QStringLiteral("OpenAI returned an incomplete image response.");
        return out;
    }
    const QJsonObject json = doc.object();
    const QJsonArray data = json.value(QStringLiteral("data")).toArray();
    if (data.isEmpty()) {
        out.error = QStringLiteral("No image came back from OpenAI.");
        return out;
    }
    const QJsonObject first = data.at(0).toObject();
    const QString b64 = first.value(QStringLiteral("b64_json")).toString();
    if (b64.isEmpty()) {
        out.error = QStringLiteral("No image data came back from OpenAI.");
        return out;
    }
    const auto decoded = QByteArray::fromBase64Encoding(b64.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    if (decoded.decodingStatus != QByteArray::Base64DecodingStatus::Ok || decoded.decoded.isEmpty()) {
        out.error = QStringLiteral("The image data from OpenAI was corrupted.");
        return out;
    }
    out.bytes = decoded.decoded;
    out.revisedPrompt = first.value(QStringLiteral("revised_prompt")).toString();

    // Sniff actual magic bytes so extension and MIME match payload truthfully.
    if (out.bytes.size() >= 3 && static_cast<unsigned char>(out.bytes[0]) == 0xFF &&
        static_cast<unsigned char>(out.bytes[1]) == 0xD8 && static_cast<unsigned char>(out.bytes[2]) == 0xFF) {
        out.mimeType = QStringLiteral("image/jpeg");
    } else if (out.bytes.size() >= 8 && out.bytes.startsWith("\x89PNG\r\n\x1a\n")) {
        out.mimeType = QStringLiteral("image/png");
    } else if (out.bytes.size() >= 12 && out.bytes.startsWith("RIFF") && out.bytes.mid(8, 4) == "WEBP") {
        out.mimeType = QStringLiteral("image/webp");
    } else {
        const QString fmt = expectedFormat.trimmed().toLower();
        if (fmt == QLatin1String("png"))
            out.mimeType = QStringLiteral("image/png");
        else if (fmt == QLatin1String("webp"))
            out.mimeType = QStringLiteral("image/webp");
        else
            out.mimeType = QStringLiteral("image/jpeg");
    }

    const QJsonObject usage = json.value(QStringLiteral("usage")).toObject();
    if (!usage.isEmpty()) {
        const qint64 inputTotal = usage.value(QStringLiteral("input_tokens")).toInteger();
        const qint64 outputTotal = usage.value(QStringLiteral("output_tokens")).toInteger();
        const QJsonObject inputDetails = usage.value(QStringLiteral("input_tokens_details")).toObject();
        const qint64 textIn = inputDetails.value(QStringLiteral("text_tokens")).toInteger();
        const qint64 imageIn = inputDetails.value(QStringLiteral("image_tokens")).toInteger();
        const qint64 cachedIn = inputDetails.value(QStringLiteral("cached_tokens")).toInteger();
        out.usage.inputTokens = inputTotal > 0 ? inputTotal : (textIn + imageIn);
        out.usage.imageInputTokens = qMax<qint64>(0, imageIn);
        out.usage.cachedTokens = qMax<qint64>(0, cachedIn);
        out.usage.outputTokens = qMax<qint64>(0, outputTotal);
    }
    return out;
}

ChatChunk parseChatChunk(const QByteArray &data) {
    ChatChunk out;
    const QByteArray trimmed = data.trimmed();
    if (trimmed.isEmpty())
        return out;
    if (trimmed == "[DONE]") {
        out.done = true;
        return out;
    }
    const QJsonObject json = QJsonDocument::fromJson(trimmed).object();
    if (json.isEmpty())
        return out;

    if (json.contains(QStringLiteral("error")) && !json.value(QStringLiteral("error")).isNull()) {
        out.hasError = true;
        const QJsonObject errObj = json.value(QStringLiteral("error")).toObject();
        const int code = errObj.value(QStringLiteral("code")).toInt();
        out.error = parseHttpError(code >= 400 ? code : 500, trimmed, false, {}, QStringLiteral("Provider"));
        return out;
    }

    const QJsonArray choices = json.value(QStringLiteral("choices")).toArray();
    if (!choices.isEmpty()) {
        const QJsonObject choice = choices.at(0).toObject();
        const QJsonValue finishReason = choice.value(QStringLiteral("finish_reason"));
        if (finishReason.isString() && !finishReason.toString().isEmpty())
            out.done = true;
        const QJsonObject part = choice.contains(QStringLiteral("delta"))
                                     ? choice.value(QStringLiteral("delta")).toObject()
                                     : choice.value(QStringLiteral("message")).toObject();
        out.delta = extractDeltaContent(part.value(QStringLiteral("content")));
    }

    const QJsonObject usage = json.value(QStringLiteral("usage")).toObject();
    if (!usage.isEmpty()) {
        out.hasUsage = true;
        out.usage.inputTokens = usage.value(QStringLiteral("prompt_tokens")).toInteger();
        out.usage.outputTokens = usage.value(QStringLiteral("completion_tokens")).toInteger();
        const QJsonObject promptDetails = usage.value(QStringLiteral("prompt_tokens_details")).toObject();
        if (!promptDetails.isEmpty())
            out.usage.cachedTokens = promptDetails.value(QStringLiteral("cached_tokens")).toInteger();
        const QJsonObject completionDetails = usage.value(QStringLiteral("completion_tokens_details")).toObject();
        if (!completionDetails.isEmpty())
            out.usage.thoughtTokens = completionDetails.value(QStringLiteral("reasoning_tokens")).toInteger();
    }
    return out;
}

EmbeddingsResult parseEmbeddingsResponse(const QJsonObject &json) {
    EmbeddingsResult out;
    QList<QJsonObject> items;
    for (const QJsonValue &item : json.value(QStringLiteral("data")).toArray())
        items.append(item.toObject());
    std::stable_sort(items.begin(), items.end(), [](const QJsonObject &a, const QJsonObject &b) {
        return a.value(QStringLiteral("index")).toInt() < b.value(QStringLiteral("index")).toInt();
    });
    for (const QJsonObject &item : items) {
        const QJsonArray values = item.value(QStringLiteral("embedding")).toArray();
        QList<float> vec;
        vec.reserve(values.size());
        for (const QJsonValue &v : values)
            vec.append(float(v.toDouble()));
        out.vectors.append(std::move(vec));
    }
    const QJsonObject usage = json.value(QStringLiteral("usage")).toObject();
    if (!usage.isEmpty()) {
        out.usage.inputTokens =
            usage.value(QStringLiteral("prompt_tokens")).toInteger(usage.value(QStringLiteral("total_tokens")).toInteger());
    }
    return out;
}

QStringList parseModelIds(const QJsonObject &json) {
    QStringList names;
    for (const QJsonValue &model : json.value(QStringLiteral("models")).toArray()) {
        const QString name = model.toObject().value(QStringLiteral("name")).toString();
        if (!name.isEmpty())
            names.append(name);
    }
    for (const QJsonValue &model : json.value(QStringLiteral("data")).toArray()) {
        const QString id = model.toObject().value(QStringLiteral("id")).toString();
        if (!id.isEmpty())
            names.append(id);
    }
    return names;
}

Ai::Error parseHttpError(int status, const QByteArray &body, bool operationCanceled, const QString &networkErrorString,
                         const QString &providerName, int retryAfterSeconds) {
    const QString who = providerName.isEmpty() ? QStringLiteral("Provider") : providerName;
    const QJsonObject json = QJsonDocument::fromJson(body).object();
    Ai::Error result;
    result.message = extractErrorMessage(json, body);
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
            result.message = networkErrorString.isEmpty() ? QStringLiteral("Can't reach %1.").arg(who)
                                                          : networkErrorString;
        return result;
    }
    if (status >= 300 && status < 400) {
        result.kind = Ai::Error::Refused;
        result.message = QStringLiteral("%1 returned a redirect, which is not allowed.").arg(who);
        return result;
    }
    const QString errCode = json.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString().toLower();
    const QString errType = json.value(QStringLiteral("error")).toObject().value(QStringLiteral("type")).toString().toLower();
    if (status == 401 || errCode == QLatin1String("invalid_api_key") ||
        errType == QLatin1String("authentication_error")) {
        result.kind = Ai::Error::BadKey;
    } else if (status == 429 || errCode == QLatin1String("rate_limit_exceeded") ||
               errCode == QLatin1String("insufficient_quota") || errType == QLatin1String("rate_limit_error")) {
        result.kind = Ai::Error::Limited;
    } else if (errCode == QLatin1String("moderation_blocked") || errCode == QLatin1String("content_policy_violation") ||
               errCode == QLatin1String("safety_violations") || errType == QLatin1String("image_generation_user_error")) {
        result.kind = Ai::Error::Refused;
    } else if (status == 403 || errType == QLatin1String("permission_error")) {
        result.kind = Ai::Error::Refused;
    } else if (status == 404 || errCode == QLatin1String("model_not_found") ||
               errType == QLatin1String("not_found_error")) {
        result.kind = Ai::Error::NotFound;
    } else if (status == 400 || status == 422 || errType == QLatin1String("invalid_request_error")) {
        result.kind = Ai::Error::Invalid;
    } else if (status >= 500) {
        result.kind = Ai::Error::Server;
    } else {
        result.kind = Ai::Error::Invalid;
    }
    if (result.message.isEmpty())
        result.message = QStringLiteral("%1 answered %2.").arg(who).arg(status);
    return result;
}

QString cleanText(const QString &text, bool json) {
    QString out = text;
    static const QRegularExpression thinking(QStringLiteral("<think>.*?(</think>|$)"),
                                             QRegularExpression::DotMatchesEverythingOption);
    out.remove(thinking);
    out = out.trimmed();
    if (json && !QJsonDocument::fromJson(out.toUtf8()).isObject()) {
        // Prefer an explicit fenced JSON block before scanning for outer braces.
        static const QRegularExpression fence(QStringLiteral("```(?:json)?\\s*([\\s\\S]*?)\\s*```"),
                                              QRegularExpression::CaseInsensitiveOption);
        const auto match = fence.match(out);
        if (match.hasMatch() && QJsonDocument::fromJson(match.captured(1).trimmed().toUtf8()).isObject())
            return match.captured(1).trimmed();
        // Fallback: some models say a word before or after the JSON object.
        const qsizetype open = out.indexOf(QLatin1Char('{'));
        const qsizetype close = out.lastIndexOf(QLatin1Char('}'));
        if (open >= 0 && close > open)
            out = out.mid(open, close - open + 1);
    }
    return out;
}

QString ThinkFilter::feed(const QString &delta) {
    static const QString openTag = QStringLiteral("<think>");
    static const QString closeTag = QStringLiteral("</think>");
    if (delta.isEmpty())
        return {};
    if (m_state == Done) {
        if (m_trimLeading) {
            qsizetype i = 0;
            while (i < delta.size() && delta[i].isSpace())
                ++i;
            if (i < delta.size()) {
                m_trimLeading = false;
                return delta.mid(i);
            }
            return {};
        }
        return delta;
    }
    m_buf += delta;
    if (m_state == Pending) {
        qsizetype lead = 0;
        while (lead < m_buf.size() && m_buf[lead].isSpace())
            ++lead;
        if (lead >= m_buf.size())
            return {};
        const QStringView rest = QStringView(m_buf).mid(lead);
        if (rest.startsWith(openTag)) {
            m_state = Inside;
            m_buf = m_buf.mid(lead + openTag.size());
        } else if (QStringView(openTag).startsWith(rest)) {
            return {};  // could still be a chunk-split "<think>"
        } else {
            m_state = Done;
            const QString out = m_buf.mid(lead);
            m_buf.clear();
            return out;
        }
    }
    if (m_state == Inside) {
        const qsizetype end = m_buf.indexOf(closeTag);
        if (end < 0) {
            // Keep just enough tail to match a "</think>" split across chunks.
            if (m_buf.size() > closeTag.size() - 1)
                m_buf = m_buf.right(closeTag.size() - 1);
            return {};
        }
        const QString after = m_buf.mid(end + closeTag.size());
        m_buf.clear();
        m_state = Done;
        m_trimLeading = true;
        return after.isEmpty() ? QString() : feed(after);
    }
    return {};
}

QString ThinkFilter::flush() {
    if (m_state == Pending && !m_buf.trimmed().isEmpty()) {
        m_state = Done;
        const QString out = m_buf.trimmed();
        m_buf.clear();
        return out;
    }
    return {};
}

void ThinkFilter::reset() {
    m_state = Pending;
    m_buf.clear();
    m_trimLeading = false;
}

}  // namespace OpenAiWire

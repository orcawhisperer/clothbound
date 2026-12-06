#include "ai/aiusage.h"

#include <QSqlQuery>
#include <QVariantMap>

AiUsageLedger::AiUsageLedger(const QString &connection) : m_connection(connection) {}

const QList<AiUsageLedger::Price> &AiUsageLedger::prices() {
    // Standard tier, USD per million tokens. Later entries for a model replace
    // earlier ones from their date on.
    static const QList<Price> table{
        // Google Gemini (pricing page read 2026-11-23)
        {"gemini-3.8-flash-tts", QDate(2026, 1, 1), 0.50, 9.00, 0},
        {"gemini-3.8-flash-tts", QDate(2027, 1, 1), 1.00, 18.00, 0},
        {"gemini-3.8-flash-lite-tts", QDate(2026, 1, 1), 0.50, 6.00, 0},
        {"gemini-3.8-flash-lite-tts", QDate(2027, 1, 1), 1.00, 12.00, 0},
        {"gemini-4-hydrogen", QDate(2026, 1, 1), 1.50, 7.50, 0.075},
        {"gemini-4-neon", QDate(2026, 1, 1), 3.00, 15.00, 0.15},
        {"gemini-4-carbon", QDate(2026, 1, 1), 2.00, 10.00, 0.10},
        {"gemini-4-carbon", QDate(2026, 12, 1), 4.00, 20.00, 0.20},
        {"gemini-3.5-flash-lite", QDate(2026, 1, 1), 0.30, 2.50, 0.03},
        {"gemini-3.1-flash-lite", QDate(2026, 1, 1), 0.25, 1.50, 0.025},
        {"gemini-nano-banana-2.1", QDate(2026, 1, 1), 1.50, 30.00, 0},
        // Nano Banana 2.1, as the API names it: $30 per million image tokens.
        {"gemini-3.1-flash-image", QDate(2026, 1, 1), 0.50, 30.00, 0},
        {"gemini-embedding-2", QDate(2026, 1, 1), 0.20, 0, 0},

        // OpenAI standard API pricing (GPT-Image-2.6 pricing read 2026-12-06)
        {"gpt-4.1", QDate(2025, 1, 1), 2.00, 8.00, 0.50},
        {"gpt-4.1-mini", QDate(2025, 1, 1), 0.40, 1.60, 0.10},
        {"gpt-4.1-nano", QDate(2025, 1, 1), 0.10, 0.40, 0.025},
        {"gpt-4o", QDate(2025, 1, 1), 2.50, 10.00, 1.25},
        {"gpt-4o-mini", QDate(2025, 1, 1), 0.15, 0.60, 0.075},
        {"text-embedding-3-small", QDate(2025, 1, 1), 0.02, 0.0, 0.0},
        {"text-embedding-3-large", QDate(2025, 1, 1), 0.13, 0.0, 0.0},
        {"gpt-4o-mini-tts", QDate(2025, 1, 1), 0.60, 12.00, 0.0},
        {"gpt-image-2.6", QDate(2026, 1, 1), 5.00, 30.00, 1.25, 8.00},
        {"gpt-image-2.5", QDate(2026, 1, 1), 5.00, 30.00, 1.25, 8.00},
        {"gpt-image-1.5", QDate(2025, 1, 1), 5.00, 32.00, 1.25, 8.00},
        {"gpt-image-1", QDate(2025, 1, 1), 5.00, 40.00, 1.25, 10.00},

        // Anthropic standard API pricing
        {"claude-sonnet-4-5", QDate(2025, 1, 1), 3.00, 15.00, 0.30},
        {"claude-sonnet-4.5", QDate(2025, 1, 1), 3.00, 15.00, 0.30},
        {"claude-sonnet-4", QDate(2025, 1, 1), 3.00, 15.00, 0.30},
        {"claude-haiku-4-5", QDate(2025, 1, 1), 1.00, 5.00, 0.10},
        {"claude-haiku-4.5", QDate(2025, 1, 1), 1.00, 5.00, 0.10},
        {"claude-3-5-haiku", QDate(2025, 1, 1), 0.80, 4.00, 0.08},
        {"claude-3.5-haiku", QDate(2025, 1, 1), 0.80, 4.00, 0.08},
        {"claude-opus-4", QDate(2025, 1, 1), 15.00, 75.00, 1.50},
        {"claude-opus-4-1", QDate(2025, 1, 1), 15.00, 75.00, 1.50},

        // ElevenLabs character-based TTS & Voice Design pricing (USD per 1M characters)
        {"eleven_multilingual_v2", QDate(2025, 1, 1), 220.00, 0.0, 0.0},
        {"eleven_v3", QDate(2025, 1, 1), 220.00, 0.0, 0.0},
        {"eleven_flash_v2_5", QDate(2025, 1, 1), 110.00, 0.0, 0.0},
        {"eleven_multilingual_ttv_v2", QDate(2025, 1, 1), 220.00, 0.0, 0.0},
        {"eleven_ttv_v3", QDate(2025, 1, 1), 220.00, 0.0, 0.0},
    };
    return table;
}

namespace {

double computeDollars(const AiUsageLedger::Price &price, const Ai::Usage &usage, bool flex) {
    const qint64 inputTokens = qMax<qint64>(0, usage.inputTokens);
    const qint64 cached = qBound<qint64>(0, usage.cachedTokens, inputTokens);
    const qint64 uncachedTotal = inputTokens - cached;
    const qint64 imageIn = (price.imageInput > 0.0 && usage.imageInputTokens > 0)
                               ? qBound<qint64>(0, usage.imageInputTokens, uncachedTotal)
                               : 0;
    const qint64 textIn = uncachedTotal - imageIn;
    const qint64 outputTokens = qMax<qint64>(qMax<qint64>(0, usage.outputTokens), qMax<qint64>(0, usage.audioTokens));
    const qint64 thoughtTokens = qMax<qint64>(0, usage.thoughtTokens);
    const double dollars = (textIn * price.input + imageIn * price.imageInput + cached * price.cached +
                            (outputTokens + thoughtTokens) * price.output) /
                           1e6;
    return flex ? dollars / 2.0 : dollars;
}

bool isKnownCloudModelId(const QString &normalized) {
    static const QLatin1String kPrefixes[] = {
        // Google Gemini
        QLatin1String("gemini-"),
        QLatin1String("gemini."),
        QLatin1String("imagen-"),
        QLatin1String("veo-"),
        // OpenAI
        QLatin1String("gpt-"),
        QLatin1String("chatgpt-"),
        QLatin1String("o1-"),
        QLatin1String("o3-"),
        QLatin1String("o4-"),
        QLatin1String("text-embedding-"),
        QLatin1String("tts-"),
        // Anthropic
        QLatin1String("claude-"),
        // ElevenLabs
        QLatin1String("eleven_"),
        // OpenRouter vendor slugs
        QLatin1String("openai/"),
        QLatin1String("anthropic/"),
        QLatin1String("google/"),
        QLatin1String("meta-llama/"),
        QLatin1String("mistralai/"),
        QLatin1String("deepseek/"),
        QLatin1String("qwen/"),
        QLatin1String("x-ai/"),
        QLatin1String("cohere/"),
        QLatin1String("perplexity/"),
        QLatin1String("openrouter/"),
        QLatin1String("moonshotai/"),
        QLatin1String("nvidia/"),
    };
    if (normalized == QLatin1String("o1") || normalized == QLatin1String("o3") || normalized == QLatin1String("o4"))
        return true;
    for (const QLatin1String &prefix : kPrefixes) {
        if (normalized.startsWith(prefix))
            return true;
    }
    return false;
}

AiUsageLedger::Price conservativeCloudFallback(const QString &normalized) {
    if (normalized.startsWith(QLatin1String("eleven_"))) {
        return {"cloud-elevenlabs-fallback", QDate(2025, 1, 1), 220.00, 0.0, 0.0};
    }
    if (normalized.contains(QLatin1String("image")) || normalized.contains(QLatin1String("nano-banana")) ||
        normalized.startsWith(QLatin1String("imagen-"))) {
        return {"cloud-image-fallback", QDate(2026, 1, 1), 5.00, 30.00, 1.25, 8.00};
    }
    if (normalized.contains(QLatin1String("tts")) || normalized.contains(QLatin1String("audio"))) {
        return {"cloud-tts-fallback", QDate(2026, 1, 1), 1.00, 18.00, 0.0};
    }
    if (normalized.contains(QLatin1String("embedding"))) {
        return {"cloud-embed-fallback", QDate(2026, 1, 1), 0.20, 0.0, 0.0};
    }
    if (normalized.contains(QLatin1String("opus"))) {
        return {"cloud-opus-fallback", QDate(2026, 1, 1), 15.00, 75.00, 1.50};
    }
    if (normalized.contains(QLatin1String("lite")) || normalized.contains(QLatin1String("mini")) ||
        normalized.contains(QLatin1String("nano")) || normalized.contains(QLatin1String("haiku"))) {
        return {"cloud-lite-fallback", QDate(2026, 1, 1), 0.50, 3.00, 0.05};
    }
    // Flagship conservative tier matching highest standard text pricing so model
    // rotations can never silently disable monthly budget caps.
    return {"cloud-flagship-fallback", QDate(2026, 1, 1), 4.00, 20.00, 0.20};
}

const AiUsageLedger::Price *findPriceDirect(const QString &normalized, const QDate &day) {
    const AiUsageLedger::Price *exact = nullptr;
    for (const AiUsageLedger::Price &candidate : AiUsageLedger::prices()) {
        if (normalized == QLatin1String(candidate.model) && candidate.from <= day &&
            (!exact || candidate.from > exact->from)) {
            exact = &candidate;
        }
    }
    if (exact)
        return exact;
    // Family/versioned prefix match (e.g. "gemini-4-hydrogen-002" -> "gemini-4-hydrogen",
    // "claude-sonnet-4-5-20250929" -> "claude-sonnet-4-5").
    const AiUsageLedger::Price *prefixMatch = nullptr;
    qsizetype bestLen = 0;
    for (const AiUsageLedger::Price &candidate : AiUsageLedger::prices()) {
        const QLatin1String name(candidate.model);
        if (candidate.from <= day && normalized.startsWith(name) &&
            (normalized.size() == name.size() || normalized[name.size()] == QLatin1Char('-') ||
             normalized[name.size()] == QLatin1Char('.') || normalized[name.size()] == QLatin1Char(':'))) {
            if (name.size() > bestLen ||
                (name.size() == bestLen && (!prefixMatch || candidate.from > prefixMatch->from))) {
                prefixMatch = &candidate;
                bestLen = name.size();
            }
        }
    }
    return prefixMatch;
}

const AiUsageLedger::Price *findPrice(const QString &normalized, const QDate &day) {
    if (const AiUsageLedger::Price *direct = findPriceDirect(normalized, day))
        return direct;
    // OpenRouter vendor-prefixed slugs (e.g. "openai/gpt-4.1-mini", "anthropic/claude-sonnet-4.5").
    const qsizetype slash = normalized.indexOf(QLatin1Char('/'));
    if (slash > 0 && slash + 1 < normalized.size()) {
        const QStringView vendor = QStringView(normalized).left(slash);
        if (vendor != QLatin1String("local") && vendor != QLatin1String("builtin"))
            return findPriceDirect(normalized.mid(slash + 1), day);
    }
    return nullptr;
}

QString normalizeModelName(const QString &model) {
    QString normalized = model.trimmed().toLower();
    if (normalized.startsWith(QLatin1String("models/")))
        normalized.remove(0, 7);
    return normalized;
}

}  // namespace

double AiUsageLedger::cost(const QString &model, const Ai::Usage &usage, const QDate &day, bool flex) {
    const QString normalized = normalizeModelName(model);
    if (normalized.isEmpty())
        return 0;
    if (const Price *price = findPrice(normalized, day))
        return computeDollars(*price, usage, flex);
    if (isKnownCloudModelId(normalized)) {
        const Price fallback = conservativeCloudFallback(normalized);
        return computeDollars(fallback, usage, flex);
    }
    return 0;
}

double AiUsageLedger::costForProvider(const QString &provider, const QString &model, const Ai::Usage &usage,
                                      const QDate &day, bool flex) {
    if (provider == QLatin1String("local") || provider == QLatin1String("builtin"))
        return 0;
    const QString normalized = normalizeModelName(model);
    if (const Price *price = findPrice(normalized, day))
        return computeDollars(*price, usage, flex);
    const Price fallback = conservativeCloudFallback(normalized);
    return computeDollars(fallback, usage, flex);
}

double AiUsageLedger::listeningCost(const QString &model, double minutes, const QDate &day, bool flex) {
    Ai::Usage usage;
    if (normalizeModelName(model).startsWith(QLatin1String("eleven_"))) {
        // ElevenLabs bills per character (~900 characters per minute of narration).
        usage.inputTokens = qint64(minutes * 900.0);
        usage.outputTokens = 0;
    } else {
        usage.outputTokens = qint64(minutes * 60 * 25);
        // About 4 characters a token and 900 characters a minute of narration.
        usage.inputTokens = qint64(minutes * 900 / 4);
    }
    return cost(model, usage, day, flex);
}

bool AiUsageLedger::migrate() {
    QSqlQuery query(database());
    if (!query.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS ai_usage (id INTEGER PRIMARY KEY, at INTEGER NOT NULL, provider TEXT NOT NULL,"
            " model TEXT NOT NULL, feature TEXT NOT NULL, input INTEGER NOT NULL, output INTEGER NOT NULL,"
            " cached INTEGER NOT NULL, thought INTEGER NOT NULL, audio INTEGER NOT NULL, flex INTEGER NOT NULL,"
            " cost REAL NOT NULL)")))
        return false;
    return query.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS ai_usage_at ON ai_usage (at)"));
}

void AiUsageLedger::record(const QString &provider, const QString &model, const QString &feature,
                           const Ai::Usage &usage, bool flex, const QDateTime &at) {
    QSqlQuery query(database());
    query.prepare(QStringLiteral("INSERT INTO ai_usage (at, provider, model, feature, input, output, cached, thought,"
                                 " audio, flex, cost) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    for (const QVariant &value :
         QVariantList{at.toSecsSinceEpoch(), provider, model, feature.isEmpty() ? QStringLiteral("other") : feature,
                      usage.inputTokens, usage.outputTokens, usage.cachedTokens, usage.thoughtTokens,
                      usage.audioTokens, flex ? 1 : 0, costForProvider(provider, model, usage, at.date(), flex)})
        query.addBindValue(value);
    if (query.exec())
        ++m_localVersion;
}

qint64 AiUsageLedger::dataVersion() const {
    QSqlQuery query(database());
    return query.exec(QStringLiteral("PRAGMA data_version")) && query.next() ? query.value(0).toLongLong() : -1;
}

double AiUsageLedger::spentSince(const QDate &day) const {
    QSqlQuery query(database());
    query.prepare(QStringLiteral("SELECT COALESCE(SUM(cost), 0) FROM ai_usage WHERE at >= ?"));
    query.addBindValue(QDateTime(day, QTime(0, 0)).toSecsSinceEpoch());
    query.exec();
    return query.next() ? query.value(0).toDouble() : 0;
}

QVariantList AiUsageLedger::monthByFeature(const QDate &today) const {
    QSqlQuery query(database());
    query.prepare(QStringLiteral("SELECT feature, SUM(cost), COUNT(*), SUM(audio) FROM ai_usage WHERE at >= ?"
                                 " GROUP BY feature ORDER BY SUM(cost) DESC"));
    query.addBindValue(QDateTime(QDate(today.year(), today.month(), 1), QTime(0, 0)).toSecsSinceEpoch());
    query.exec();
    QVariantList rows;
    while (query.next())
        rows.append(QVariantMap{{"feature", query.value(0)},
                                {"cost", query.value(1).toDouble()},
                                {"requests", query.value(2).toInt()},
                                {"audioMinutes", query.value(3).toDouble() / 25.0 / 60.0}});
    return rows;
}

void AiUsageLedger::clearMonth(const QDate &today) {
    QSqlQuery query(database());
    query.prepare(QStringLiteral("DELETE FROM ai_usage WHERE at >= ?"));
    query.addBindValue(QDateTime(QDate(today.year(), today.month(), 1), QTime(0, 0)).toSecsSinceEpoch());
    if (query.exec())
        ++m_localVersion;
}

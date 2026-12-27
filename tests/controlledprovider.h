#pragma once

#include "ai/ai.h"

#include <QPointer>

// Requests stay in flight until the test delivers a result or cancels them.
class ControlledReply : public Ai::Reply {
public:
    ControlledReply(QObject *parent, const QString &model, const QString &feature) : Ai::Reply(parent) {
        m_model = model;
        m_feature = feature;
    }
    void abort() override { finish({Ai::Error::Cancelled, {}}); }
    void stream(const QString &text) { addText(text); }
    void answer(const QString &text) {
        addText(text);
        finish();
    }
    void audioResult(qint64 characters) {
        m_usage.inputTokens = characters;
        addAudio(QByteArray(4800, '\0'));
        finish();
    }
    void fail(Ai::Error::Kind kind) { finish({kind, {}}); }
};

class ControlledProvider : public Ai::Provider, public Ai::TextModel, public Ai::SpeechSynthesizer {
public:
    explicit ControlledProvider(const QString &id) : m_id(id) {}
    QString id() const override { return m_id; }
    QString name() const override { return id(); }
    QString privacyNote() const override { return {}; }
    bool isLocal() const override { return false; }
    bool needsKey() const override { return false; }
    void setKey(const QString &) override {}
    bool hasKey() const override { return true; }
    Ai::Reply *check() override { return nullptr; }
    Ai::TextModel *text() override { return this; }
    QString textModelName(bool) const override { return QStringLiteral("gemini-3-flash-preview"); }
    Ai::Reply *generate(const Ai::TextRequest &request) override {
        questions.append(request);
        return pending(textModelName(request.fast), request.feature);
    }
    Ai::SpeechSynthesizer *speech() override { return this; }
    QString speechModelName(bool) const override { return QStringLiteral("eleven_multilingual_v2"); }
    Ai::Reply *listVoices(const QString &) override { return nullptr; }
    Ai::Reply *synthesize(const Ai::SpeechRequest &request) override {
        speechRequests.append(request);
        return pending(speechModelName(request.economy), request.feature);
    }
    QList<Ai::TextRequest> questions;
    QList<Ai::SpeechRequest> speechRequests;
    QList<QPointer<ControlledReply>> replies;

private:
    ControlledReply *pending(const QString &model, const QString &feature) {
        auto *reply = new ControlledReply(this, model, feature);
        replies.append(reply);
        return reply;
    }
    QString m_id;
};

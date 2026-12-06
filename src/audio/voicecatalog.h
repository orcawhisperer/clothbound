#pragma once

#include "ai/ai.h"

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QVariantList>

class AiServices;
class AudioCache;
class Reader;
class SpeechPlayer;

// The voices a book can be read in: the provider's library (fetched, then
// kept for a day), the voices the reader has designed, and a preview of any
// of them reading the book's own words. Casting proposes a narrator for the
// open book and designs it.
class VoiceCatalog : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool loading READ loading NOTIFY changed)
    Q_PROPERTY(QString problem READ problem NOTIFY changed)
    Q_PROPERTY(int count READ count NOTIFY changed)
    Q_PROPERTY(QString previewing READ previewing NOTIFY previewChanged)
    Q_PROPERTY(bool previewBuffering READ previewBuffering NOTIFY previewChanged)
    // "" (not begun), "thinking", "proposed", "designing", "previewing", "saving", "designed", or "failed".
    Q_PROPERTY(QString casting READ casting NOTIFY castingChanged)
    Q_PROPERTY(QVariantMap proposal READ proposal NOTIFY castingChanged)
    Q_PROPERTY(QVariantMap designed READ designed NOTIFY castingChanged)
    Q_PROPERTY(QString castingProblem READ castingProblem NOTIFY castingChanged)
    Q_PROPERTY(QVariantList designPreviews READ designPreviews NOTIFY castingChanged)
    Q_PROPERTY(int selectedDesignPreview READ selectedDesignPreview NOTIFY castingChanged)
    // The voices of the Studio model server on this computer, as maps.
    Q_PROPERTY(QVariantList studioVoices READ studioVoices NOTIFY studioChanged)

public:
    VoiceCatalog(AiServices *ai, AudioCache *cache, Reader *reader, const QString &databaseConnection,
                 const QString &cacheFile, QObject *parent = nullptr);
    ~VoiceCatalog() override;

    bool loading() const { return m_loading; }
    QString problem() const { return m_problem; }
    int count() const { return int(activeVoices().size()); }
    QString previewing() const { return m_previewing; }
    bool previewBuffering() const { return m_previewBuffering; }
    QString casting() const { return m_casting; }
    QVariantMap proposal() const { return m_proposal; }
    QVariantMap designed() const { return m_designed; }
    QString castingProblem() const { return m_castingProblem; }
    QVariantList designPreviews() const;
    int selectedDesignPreview() const { return m_selectedDesignPreview; }

    // Fetches the active (or specified) cloud voice provider's voices when the
    // kept list is a day old, or always when forced.
    Q_INVOKABLE void refresh(bool force = false, const QString &providerId = {});
    // Voices to offer for a book in `language` ("en", "en-GB"): narrators
    // who speak it, the best suited first, then the classic voices, which
    // speak every language.
    Q_INVOKABLE QVariantList suggestions(const QString &language) const;
    // The voices the reader has designed for the active cloud voice provider, newest first.
    Q_INVOKABLE QVariantList designedVoices() const;
    // Prebuilt/classic voices of the active cloud voice provider.
    QVariantList classicVoices() const;
    // Non-designed cast pool voices for a specific cloud provider ("gemini", "openai", "elevenlabs").
    QVariantList castPoolForProvider(const QString &providerId) const;
    // Every voice matching all the words of `text`; narrators first. With a
    // language, only voices that speak it.
    Q_INVOKABLE QVariantList search(const QString &text, const QString &language, int limit = 80) const;
    Q_INVOKABLE QVariantMap voice(const QString &id) const;
    // Whether a cloud voice provider reliably speaks `language` (e.g. OpenAI
    // gpt-4o-mini-tts garbles Indic scripts such as Tamil; Gemini/ElevenLabs handle them).
    Q_INVOKABLE bool providerSupportsLanguage(const QString &providerId, const QString &language) const;

    // A voice reading `text`: from the cache when it's been heard before.
    Q_INVOKABLE void preview(const QString &voiceId, const QString &text);
    Q_INVOKABLE void stopPreview();

    // Proposes a narrator for the open book from its details and a passage.
    Q_INVOKABLE void cast(const QString &passage);
    // Designs the proposed (or edited) narrator; it takes about half a
    // minute, and the new voice's sample plays when it's ready.
    Q_INVOKABLE void design(const QVariantMap &proposal);
    // For multi-preview providers (ElevenLabs): audition candidate preview `index`
    // without consuming a voice slot, then save only the chosen preview.
    Q_INVOKABLE void previewDesignOption(int index);
    Q_INVOKABLE void acceptDesignPreview(int index);
    Q_INVOKABLE void playSample();
    // Back to the proposal, to change the description and design again.
    Q_INVOKABLE void revise();
    Q_INVOKABLE void resetCasting();
    // Deletes a designed voice from its provider, for good.
    Q_INVOKABLE void forget(const QString &voiceId);
    QVariantList studioVoices() const;
    // Asks the Studio server which voices it has.
    Q_INVOKABLE void loadStudioVoices();

    void setVoices(const QList<Ai::Voice> &voices);
    void setVoicesForProvider(const QString &providerId, const QList<Ai::Voice> &voices);
    static QVariantMap toMap(const Ai::Voice &voice);
    static QString castingPrompt();

signals:
    void changed();
    void previewChanged();
    void castingChanged();
    void studioChanged();

private:
    friend class ClothboundTests;
    QString activeProviderId() const;
    const QList<Ai::Voice> &activeVoices() const;
    void syncDefaultProviderVoice(const QString &providerId) const;
    void migrateSchema();
    void hydrateDesignedVoices();
    void load();
    void save() const;
    void remember(const Ai::Voice &voice, const Ai::VoiceDesign &design);
    void setProblem(const QString &problem);
    void setCasting(const QString &state, const QString &problem = {});
    int startPreview(const QString &voiceId);
    void synthesizePreview(int track, const QString &voiceId, const QString &words, const QString &key);

    AiServices *m_ai;
    AudioCache *m_cache;
    Reader *m_reader;
    QString m_connection;
    QString m_cacheFile;
    QHash<QString, QList<Ai::Voice>> m_providerVoices;
    QHash<QString, QDateTime> m_providerFetched;
    QString m_lastActiveProvider;
    QString m_loadingProvider;
    QList<Ai::Voice> m_studioVoices;
    bool m_loading = false;
    QString m_problem;

    SpeechPlayer *m_player;
    QString m_previewing;
    bool m_previewBuffering = false;
    QPointer<Ai::Reply> m_refreshReply;
    QPointer<Ai::Reply> m_studioReply;
    QPointer<Ai::Reply> m_previewReply;
    int m_previewTrack = 0;

    QString m_casting;
    QVariantMap m_proposal;
    QVariantMap m_designed;
    QString m_castingProblem;
    QStringList m_proposed;  // descriptions already offered, so another differs
    QString m_castSampleText;
    QList<Ai::VoicePreview> m_designPreviews;
    int m_selectedDesignPreview = -1;
    Ai::VoiceDesign m_pendingDesign;
    QString m_pendingDesignProvider;
    QByteArray m_sample;
    int m_sampleRate = 24000;
    QPointer<Ai::Reply> m_castingReply;
    QList<QPointer<Ai::Reply>> m_forgetReplies;
};

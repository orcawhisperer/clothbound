#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QThread>
#include <QVector>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

class AudioOutputPump;

// Speech at another pace without another pitch: WSOLA (waveform-similarity
// overlap-add). Each output frame is cut from the source near where the pace
// puts it, shifted to the spot that best continues the previous frame, and
// cross-faded in; at 1× the samples pass through untouched.
class Stretcher {
public:
    static constexpr int frame = 1024;     // about 43 ms at 24 kHz
    static constexpr int hop = frame / 2;  // output advances half a frame
    static constexpr int seek = 256;       // how far either way to look for a match

    void reset(qint64 at = 0);
    // Preserves a unity-gain overlap tail at `at` across a mid-track rate change
    // so changing speed does not introduce a zero-amplitude click.
    void reseed(qint64 at, const qint16 *window, qint64 windowStart, qint64 windowLen, qint64 available);
    // Writes up to `room` samples of output from `source` (`available`
    // samples so far, `complete` when no more will come). Returns false when
    // the source is used up and the output flushed.
    bool process(const qint16 *source, qint64 available, bool complete, double rate, int room, QVector<qint16> &out);
    // Windowed variant operating on `window[0..windowLen)` covering logical track
    // samples `[windowStart, windowStart + windowLen)`.
    bool processWindow(const qint16 *window, qint64 windowStart, qint64 windowLen, qint64 available, bool complete,
                       double rate, int room, QVector<qint16> &out);
    // Crossfades the active WSOLA overlap tail smoothly into 1.0x pass-through
    // samples so switching from non-1.0x back to 1.0x has zero boundary click.
    bool hasActiveTail() const { return m_previous >= 0 && !m_flushing && !m_done && m_tail.size() == hop; }
    void finishExit(QVector<qint16> &plainOut, bool complete);
    // Where in the source the next output sample comes from.
    qint64 position() const { return qint64(m_position); }
    qint64 previous() const { return m_previous; }

private:
    double m_position = 0;
    qint64 m_previous = -1;
    QVector<float> m_tail;
    QVector<qint16> m_finalTail;
    int m_finalPos = 0;
    bool m_flushing = false;
    bool m_done = false;
};

// Stateful streaming sample-rate converter preserving fractional phase and
// filter history across chunk boundaries (zero 170 ms boundary ticks and zero
// 24 kHz <-> 44.1 kHz cumulative sample drift).
class StreamResampler {
public:
    void reset(int srcRate = 0, int dstRate = 0);
    int srcRate() const { return m_srcRate; }
    int dstRate() const { return m_dstRate; }
    void process(const float *in, qsizetype count, QVector<float> &out);
    QByteArray processPcm16(const QByteArray &pcm16);
    void flush(QVector<float> &out);
    QByteArray flushPcm16();

private:
    void runKernel(qsizetype limitExclusive, bool flushMode, QVector<float> &out);

    int m_srcRate = 0;
    int m_dstRate = 0;
    double m_phase = 0.0;
    std::vector<float> m_buf;
    bool m_started = false;
    char m_trailingByte = 0;
    bool m_hasTrailingByte = false;
};

// Narration as one continuous stream: clips ("tracks") are queued in order,
// filled as their audio arrives from the network or the cache, and played
// back to back with no gap, at the chosen pace. Both WSOLA stretching and
// QAudioSink output feeding run off the GUI thread so visual transitions or
// heavy document loads can never break playback.
class SpeechPlayer : public QObject {
    Q_OBJECT

public:
    explicit SpeechPlayer(int sampleRate = 24000, QObject *parent = nullptr);
    ~SpeechPlayer() override;

    void addTrack(int id, qint64 startSample = 0);
    void appendAudio(int id, const QByteArray &pcm);
    void finishTrack(int id);
    bool hasTrack(int id) const;
    qint64 trackSamples(int id) const;
    bool trackComplete(int id) const;
    void clear();

    void play();
    void pause();
    bool isPlaying() const;
    void setRate(double rate);
    void setMuted(bool muted);
    void setHeadless(bool headless);
    bool isHeadless() const;
    double volume() const;
    void setVolume(double volume);
    bool starved() const;
    // Everything queued has been heard (or nothing was).
    bool drainedOut() const;
    int sampleRate() const { return m_sampleRate; }

signals:
    // The audible track and the sample of it being heard.
    void position(int track, qint64 sample);
    void starvedChanged(bool starved);
    // Everything queued has been heard.
    void drained();
    void volumeChanged();
    void sinkError(const QString &message);

private:
    friend class ClothboundTests;
    friend class AudioOutputPump;
    struct PcmBlock {
        qint64 offset = 0;
        std::shared_ptr<const std::vector<qint16>> samples;
    };
    struct Track {
        int id = 0;
        // Non-CoW vector of immutable sample blocks so worker snapshots outside
        // m_mutex never share Qt QArrayData refcounts with appendAudio() reallocs.
        std::vector<PcmBlock> blocks;
        qint64 totalSamples = 0;
        char trailingByte = 0;
        bool hasTrailingByte = false;
        bool complete = false;
        qint64 startSample = 0;
    };
    struct ReadyChunk {
        QByteArray bytes;
        int trackId = 0;
        qint64 sourceStart = 0;
        double rate = 1.0;
        bool trackDone = false;
    };
    struct Mark {
        qint64 output;  // output sample where this piece starts
        int track;
        qint64 source;  // source sample it starts from
        double rate;
    };

    void startWorker(const std::unique_lock<std::mutex> &lock);
    void stopWorker();
    void workerLoop();
    void ensureAudioThread();
    void stopAudioThread();
    static void copySampleRange(const std::vector<PcmBlock> &blocks, qint64 startSample, qint64 count, qint16 *dst);
    Track *trackLocked(int id, const std::unique_lock<std::mutex> &lock);
    int trackIndexLocked(int id, const std::unique_lock<std::mutex> &lock) const;
    void setStarved(bool starved);

    const int m_sampleRate;

    // Dedicated high-priority thread owning QAudioSink, QMediaDevices, and the
    // 15 ms feed/report timer (started lazily on first non-headless play()).
    QThread m_audioThread;
    AudioOutputPump *m_pump = nullptr;  // guarded by m_mutex

    // Shared between the GUI thread, WSOLA worker thread, and audio output thread.
    mutable std::mutex m_mutex;
    std::condition_variable m_cond;
    std::thread m_worker;
    QList<Track> m_tracks;
    QList<ReadyChunk> m_ready;
    qint64 m_readySamples = 0;
    int m_workerIndex = 0;
    qint64 m_workerRead = 0;
    bool m_workerFinishedAll = true;
    quint64 m_generation = 0;
    quint64 m_rateGeneration = 0;
    quint64 m_clearGeneration = 0;
    double m_rate = 1.0;
    bool m_playing = false;
    bool m_headless = false;
    bool m_stopWorker = false;
    std::atomic_bool m_notifyPending{false};

    // State mirrors protected by m_mutex so concurrent callers never race.
    double m_volume = 1.0;
    bool m_muted = false;
    bool m_starved = false;
    bool m_drained = true;
};

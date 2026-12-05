#include "audio/speechplayer.h"

#include "audio/speech.h"
#include "formats/audiopcm.h"

#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QElapsedTimer>
#include <QMediaDevices>
#include <QMetaObject>
#include <QPointer>
#include <QSignalBlocker>
#include <QTimer>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <utility>

namespace {
bool audioProfileEnabled() {
    static const bool on = qEnvironmentVariableIntValue("CLOTHBOUND_PROFILE") > 0;
    return on;
}

const QVector<float> &window() {
    // A periodic Hann window: two of them half a frame apart sum to one, so
    // overlap-adding keeps the level steady.
    static const QVector<float> hann = [] {
        QVector<float> w(Stretcher::frame);
        for (int n = 0; n < Stretcher::frame; ++n)
            w[n] = float(0.5 - 0.5 * std::cos(2.0 * M_PI * n / Stretcher::frame));
        return w;
    }();
    return hann;
}

qint16 clip16(float value) { return qint16(std::clamp(std::lround(value), -32768L, 32767L)); }

QAudioFormat makeFormat(int rate, int channels, QAudioFormat::SampleFormat sampleFormat) {
    QAudioFormat fmt;
    fmt.setSampleRate(rate);
    fmt.setChannelCount(channels);
    fmt.setSampleFormat(sampleFormat);
    return fmt;
}

QAudioFormat negotiateFormat(const QAudioDevice &device, int requestedRate) {
    const QAudioFormat ideal = makeFormat(requestedRate, 1, QAudioFormat::Int16);
    if (device.isFormatSupported(ideal))
        return ideal;
    const QList<QAudioFormat> candidates{
        makeFormat(requestedRate, 2, QAudioFormat::Int16),
        makeFormat(48000, 1, QAudioFormat::Int16),
        makeFormat(48000, 2, QAudioFormat::Int16),
        makeFormat(44100, 1, QAudioFormat::Int16),
        makeFormat(44100, 2, QAudioFormat::Int16),
        makeFormat(requestedRate, 1, QAudioFormat::Float),
        makeFormat(requestedRate, 2, QAudioFormat::Float),
        makeFormat(48000, 2, QAudioFormat::Float),
        makeFormat(44100, 2, QAudioFormat::Float),
        device.preferredFormat(),
    };
    for (const QAudioFormat &cand : candidates) {
        if (cand.isValid() && cand.sampleRate() > 0 && cand.channelCount() > 0 &&
            (cand.sampleFormat() == QAudioFormat::Int16 || cand.sampleFormat() == QAudioFormat::Int32 ||
             cand.sampleFormat() == QAudioFormat::Float || cand.sampleFormat() == QAudioFormat::UInt8) &&
            device.isFormatSupported(cand)) {
            qWarning("SpeechPlayer: audio device '%s' does not support %d Hz mono Int16; falling back to %d Hz %d ch fmt=%d",
                     qPrintable(device.description()), requestedRate, cand.sampleRate(), cand.channelCount(),
                     int(cand.sampleFormat()));
            return cand;
        }
    }
    qWarning("SpeechPlayer: audio device '%s' has no supported PCM format for %d Hz mono Int16",
             qPrintable(device.description()), requestedRate);
    return {};
}

QByteArray convertForSink(const QByteArray &monoInt16, int srcRate, const QAudioFormat &dstFmt,
                          StreamResampler &resampler) {
    if (monoInt16.isEmpty())
        return {};
    const int dstRate = dstFmt.sampleRate();
    const int dstCh = dstFmt.channelCount();
    const auto dstSampleFmt = dstFmt.sampleFormat();
    if (dstRate == srcRate && dstCh == 1 && dstSampleFmt == QAudioFormat::Int16)
        return monoInt16;

    const qsizetype srcCount = monoInt16.size() / 2;
    if (dstRate == srcRate && dstSampleFmt == QAudioFormat::Int16) {
        QByteArray out(srcCount * dstCh * 2, Qt::Uninitialized);
        const char *srcBytes = monoInt16.constData();
        char *dstBytes = out.data();
        for (qsizetype i = 0; i < srcCount; ++i) {
            qint16 s = 0;
            std::memcpy(&s, srcBytes + i * 2, sizeof(s));
            for (int c = 0; c < dstCh; ++c)
                std::memcpy(dstBytes + (i * dstCh + c) * 2, &s, sizeof(s));
        }
        return out;
    }

    QVector<float> samples = AudioPcm::pcm16ToFloat(monoInt16);
    if (dstRate != srcRate) {
        if (resampler.srcRate() != srcRate || resampler.dstRate() != dstRate)
            resampler.reset(srcRate, dstRate);
        QVector<float> resampled;
        resampler.process(samples.constData(), samples.size(), resampled);
        samples = std::move(resampled);
    }

    const qsizetype frames = samples.size();
    switch (dstSampleFmt) {
    case QAudioFormat::Int16: {
        QByteArray out(frames * dstCh * 2, Qt::Uninitialized);
        char *dstBytes = out.data();
        for (qsizetype i = 0; i < frames; ++i) {
            const qint16 s = clip16(samples[i] * 32767.0f);
            for (int c = 0; c < dstCh; ++c)
                std::memcpy(dstBytes + (i * dstCh + c) * 2, &s, sizeof(s));
        }
        return out;
    }
    case QAudioFormat::Int32: {
        QByteArray out(frames * dstCh * 4, Qt::Uninitialized);
        char *dstBytes = out.data();
        for (qsizetype i = 0; i < frames; ++i) {
            const float clamped = std::clamp(samples[i], -1.0f, 1.0f);
            const qint32 s = qint32(std::llround(double(clamped) * 2147483647.0));
            for (int c = 0; c < dstCh; ++c)
                std::memcpy(dstBytes + (i * dstCh + c) * 4, &s, sizeof(s));
        }
        return out;
    }
    case QAudioFormat::Float: {
        QByteArray out(frames * dstCh * 4, Qt::Uninitialized);
        char *dstBytes = out.data();
        for (qsizetype i = 0; i < frames; ++i) {
            const float s = std::clamp(samples[i], -1.0f, 1.0f);
            for (int c = 0; c < dstCh; ++c)
                std::memcpy(dstBytes + (i * dstCh + c) * 4, &s, sizeof(s));
        }
        return out;
    }
    case QAudioFormat::UInt8: {
        QByteArray out(frames * dstCh, Qt::Uninitialized);
        auto *dst = reinterpret_cast<quint8 *>(out.data());
        for (qsizetype i = 0; i < frames; ++i) {
            const quint8 s = quint8(std::clamp(std::lround((samples[i] + 1.0f) * 127.5f), 0L, 255L));
            for (int c = 0; c < dstCh; ++c)
                dst[i * dstCh + c] = s;
        }
        return out;
    }
    default:
        return {};
    }
}
}  // namespace

void StreamResampler::reset(int srcRate, int dstRate) {
    m_srcRate = srcRate;
    m_dstRate = dstRate;
    m_phase = 0.0;
    m_buf.clear();
    m_started = false;
    m_trailingByte = 0;
    m_hasTrailingByte = false;
}

void StreamResampler::runKernel(qsizetype limitExclusive, bool flushMode, QVector<float> &out) {
    const double step = double(m_srcRate) / double(m_dstRate);
    const bool downsampling = (m_srcRate > m_dstRate);
    if (downsampling) {
        constexpr double kPi = 3.14159265358979323846;
        const int halfWidth = std::clamp(int(std::ceil(8.0 * step)), 8, 32);
        const double winRadius = double(halfWidth);
        const double cutoff = 0.45 * double(m_dstRate) / double(m_srcRate);
        const double omega = 2.0 * kPi * cutoff;
        const double cosOmega = std::cos(omega);
        const double sinOmega = std::sin(omega);
        const double winStep = kPi / winRadius;
        const double cosWinStep = std::cos(winStep);
        const double sinWinStep = std::sin(winStep);

        while (true) {
            if (flushMode) {
                if (m_phase >= double(limitExclusive) - 1e-9)
                    break;
            } else {
                const qsizetype center = qsizetype(std::floor(m_phase));
                if (center + halfWidth >= limitExclusive)
                    break;
            }
            const qsizetype center = qsizetype(std::floor(m_phase));
            const qsizetype kStart = center - halfWidth + 1;
            const qsizetype kEnd = center + halfWidth;

            const double d0 = double(kStart) - m_phase;
            double alpha = omega * d0;
            double sinA = std::sin(alpha);
            double cosA = std::cos(alpha);
            const double beta0 = winStep * d0;
            double sinB = std::sin(beta0);
            double cosB = std::cos(beta0);

            double sum = 0.0;
            double weightSum = 0.0;
            const qsizetype maxIdx = qsizetype(m_buf.size()) - 1;
            for (qsizetype k = kStart; k <= kEnd; ++k) {
                const double sinc = (std::abs(alpha) < 1e-7) ? 1.0 : (sinA / alpha);
                const double cos2B = 2.0 * cosB * cosB - 1.0;
                const double win = 0.42 + 0.50 * cosB + 0.08 * cos2B;
                const double w = sinc * win;
                const qsizetype clampedK = std::clamp<qsizetype>(k, 0, maxIdx);
                sum += w * double(m_buf[size_t(clampedK)]);
                weightSum += w;

                alpha += omega;
                const double nextSinA = sinA * cosOmega + cosA * sinOmega;
                const double nextCosA = cosA * cosOmega - sinA * sinOmega;
                sinA = nextSinA;
                cosA = nextCosA;

                const double nextSinB = sinB * cosWinStep + cosB * sinWinStep;
                const double nextCosB = cosB * cosWinStep - sinB * sinWinStep;
                sinB = nextSinB;
                cosB = nextCosB;
            }
            out.append((weightSum > 0.0) ? float(sum / weightSum) : 0.0f);
            m_phase += step;
        }
        return;
    }

    const qsizetype maxIdx = qsizetype(m_buf.size()) - 1;
    auto at = [this, maxIdx](qsizetype idx) -> float {
        return m_buf[size_t(std::clamp<qsizetype>(idx, 0, maxIdx))];
    };
    while (true) {
        if (flushMode) {
            if (m_phase >= double(limitExclusive) - 1e-9)
                break;
        } else {
            const qsizetype i = qsizetype(std::floor(m_phase));
            if (i + 2 >= limitExclusive)
                break;
        }
        const qsizetype i = qsizetype(std::floor(m_phase));
        const float t = float(m_phase - double(i));
        const float p0 = at(i - 1), p1 = at(i), p2 = at(i + 1), p3 = at(i + 2);
        out.append(p1 + 0.5f * t * (p2 - p0 + t * (2 * p0 - 5 * p1 + 4 * p2 - p3 + t * (3 * (p1 - p2) + p3 - p0))));
        m_phase += step;
    }
}

void StreamResampler::process(const float *in, qsizetype count, QVector<float> &out) {
    if (!in || count <= 0 || m_srcRate <= 0 || m_dstRate <= 0)
        return;
    if (m_srcRate == m_dstRate) {
        const qsizetype before = out.size();
        out.resize(before + count);
        std::memcpy(out.data() + before, in, size_t(count) * sizeof(float));
        return;
    }
    const double step = double(m_srcRate) / double(m_dstRate);
    const bool downsampling = (m_srcRate > m_dstRate);
    const qsizetype leftPad = downsampling ? (std::clamp(int(std::ceil(8.0 * step)), 8, 32) - 1) : 1;
    if (!m_started) {
        m_buf.assign(size_t(leftPad), in[0]);
        m_phase = double(leftPad);
        m_started = true;
    }
    const size_t oldSize = m_buf.size();
    m_buf.resize(oldSize + size_t(count));
    std::memcpy(m_buf.data() + oldSize, in, size_t(count) * sizeof(float));

    const qsizetype estimatedOut = qsizetype(std::ceil(double(count) * double(m_dstRate) / double(m_srcRate))) + 4;
    out.reserve(out.size() + estimatedOut);
    runKernel(qsizetype(m_buf.size()), false, out);

    const qsizetype keepFrom = qMax<qsizetype>(0, qsizetype(std::floor(m_phase)) - leftPad);
    if (keepFrom > 0 && keepFrom <= qsizetype(m_buf.size())) {
        m_buf.erase(m_buf.begin(), m_buf.begin() + keepFrom);
        m_phase -= double(keepFrom);
    }
}

void StreamResampler::flush(QVector<float> &out) {
    if (!m_started || m_buf.empty() || m_srcRate <= 0 || m_dstRate <= 0 || m_srcRate == m_dstRate) {
        reset(m_srcRate, m_dstRate);
        return;
    }
    const qsizetype realEnd = qsizetype(m_buf.size());
    const double step = double(m_srcRate) / double(m_dstRate);
    const qsizetype rightPad = (m_srcRate > m_dstRate) ? std::clamp(int(std::ceil(8.0 * step)), 8, 32) : 2;
    m_buf.insert(m_buf.end(), size_t(rightPad + 1), m_buf.back());
    runKernel(realEnd, true, out);
    reset(m_srcRate, m_dstRate);
}

QByteArray StreamResampler::processPcm16(const QByteArray &pcm16) {
    if (pcm16.isEmpty() || m_srcRate <= 0 || m_dstRate <= 0)
        return {};
    const qsizetype totalBytes = (m_hasTrailingByte ? 1 : 0) + pcm16.size();
    const qsizetype evenBytes = totalBytes & ~qsizetype(1);
    const bool nextHasTrailing = (totalBytes & 1) != 0;
    const char nextTrailing = nextHasTrailing ? pcm16.back() : 0;
    QByteArray aligned;
    if (evenBytes > 0) {
        if (!m_hasTrailingByte && evenBytes == pcm16.size()) {
            aligned = pcm16;
        } else {
            aligned.resize(evenBytes);
            qsizetype off = 0;
            if (m_hasTrailingByte) {
                aligned[0] = m_trailingByte;
                off = 1;
            }
            std::memcpy(aligned.data() + off, pcm16.constData(), size_t(evenBytes - off));
        }
    }
    m_hasTrailingByte = nextHasTrailing;
    m_trailingByte = nextTrailing;
    if (aligned.isEmpty())
        return {};
    if (m_srcRate == m_dstRate)
        return aligned;
    const QVector<float> in = AudioPcm::pcm16ToFloat(aligned);
    QVector<float> out;
    process(in.constData(), in.size(), out);
    return out.isEmpty() ? QByteArray() : AudioPcm::floatToPcm16(out);
}

QByteArray StreamResampler::flushPcm16() {
    m_hasTrailingByte = false;
    m_trailingByte = 0;
    if (!m_started || m_srcRate <= 0 || m_dstRate <= 0 || m_srcRate == m_dstRate) {
        reset(m_srcRate, m_dstRate);
        return {};
    }
    QVector<float> out;
    flush(out);
    return out.isEmpty() ? QByteArray() : AudioPcm::floatToPcm16(out);
}

void SpeechPlayer::copySampleRange(const std::vector<PcmBlock> &blocks, qint64 startSample, qint64 count, qint16 *dst) {
    if (count <= 0)
        return;
    if (blocks.empty()) {
        std::memset(dst, 0, size_t(count) * sizeof(qint16));
        return;
    }
    auto it = std::upper_bound(blocks.cbegin(), blocks.cend(), startSample,
                               [](qint64 s, const PcmBlock &b) { return s < b.offset; });
    size_t idx = (it == blocks.cbegin()) ? 0 : size_t(it - blocks.cbegin()) - 1;
    qint64 copied = 0;
    qint64 cursor = startSample;
    while (copied < count && idx < blocks.size()) {
        const auto &block = blocks[idx];
        const qint64 chunkStart = block.offset;
        const qint64 chunkSamples = block.samples ? qint64(block.samples->size()) : 0;
        if (chunkStart + chunkSamples > cursor) {
            const qint64 localStart = qMax<qint64>(0, cursor - chunkStart);
            const qint64 availInChunk = chunkSamples - localStart;
            const qint64 take = std::min(count - copied, availInChunk);
            if (take > 0) {
                std::memcpy(dst + copied, block.samples->data() + localStart, size_t(take) * sizeof(qint16));
                copied += take;
                cursor += take;
            }
        }
        ++idx;
    }
    if (copied < count)
        std::memset(dst + copied, 0, size_t(count - copied) * sizeof(qint16));
}

// Dedicated high-priority audio output driver living on SpeechPlayer::m_audioThread.
// Owns QAudioSink, QMediaDevices, and the 15 ms feed/report timer so GUI-thread
// transitions, Wayland swaps, or document loads never starve audio playback.
class AudioOutputPump : public QObject {
    Q_OBJECT

public:
    AudioOutputPump(SpeechPlayer *owner, int sampleRate, double volume, bool muted)
        : m_owner(owner), m_sampleRate(sampleRate), m_volume(volume), m_muted(muted), m_timer(this) {
        m_timer.setInterval(15);
        connect(&m_timer, &QTimer::timeout, this, [this] {
            fill();
            report();
        });
    }

public slots:
    void startPlayback(quint64 clearGen) {
        Q_ASSERT(QThread::currentThread() == thread());
        bool shouldPlay = false;
        {
            std::unique_lock<std::mutex> lock(m_owner->m_mutex);
            shouldPlay = m_owner->m_playing && !m_owner->m_headless && m_owner->m_clearGeneration == clearGen;
        }
        if (!shouldPlay)
            return;
        if (m_clearGen != clearGen) {
            m_clearGen = clearGen;
            m_consumedIndex = 0;
            m_marks.clear();
            m_writtenBytes = 0;
            m_pendingOut.clear();
            m_resampler.reset(m_sampleRate, m_sinkFormat.sampleRate());
            m_lastTrack = -1;
            m_lastSample = -1;
            m_drained = false;
            m_starved = false;
        }
        ensureSink();
        if (!m_sink || !m_out) {
            emit sinkErrorReported(SpeechPlayer::tr("No audio output device is available."));
            return;
        }
        if (m_sink->state() == QAudio::SuspendedState)
            m_sink->resume();
        m_timer.start();
        fill();
    }

    void pausePlayback() {
        Q_ASSERT(QThread::currentThread() == thread());
        m_timer.stop();
        if (m_sink)
            m_sink->suspend();
        reportStarved(false);
    }

    void resetPlayback(quint64 clearGen) {
        Q_ASSERT(QThread::currentThread() == thread());
        bool playingNow = false;
        {
            std::unique_lock<std::mutex> lock(m_owner->m_mutex);
            if (clearGen < m_owner->m_clearGeneration)
                return;
            playingNow = m_owner->m_playing && !m_owner->m_headless;
        }
        m_clearGen = clearGen;
        m_consumedIndex = 0;
        m_marks.clear();
        m_writtenBytes = 0;
        m_pendingOut.clear();
        m_resampler.reset(m_sampleRate, m_sinkFormat.sampleRate());
        m_lastTrack = -1;
        m_lastSample = -1;
        m_drained = true;
        m_starved = false;
        if (m_sink) {
            if (!playingNow) {
                m_timer.stop();
                releaseSink();
            } else {
                // Invalidate m_out BEFORE reset()/start(): Qt 6's PipeWire backend
                // destroys the old QIODevice during reset() and synchronously emits
                // stateChanged(IdleState) before start() returns. Block re-entrant
                // signal callbacks until the new QIODevice is assigned, then fill.
                m_out = nullptr;
                m_resetting = true;
                {
                    const QSignalBlocker blocker(m_sink);
                    m_sink->reset();
                    m_out = m_sink->start();
                }
                m_resetting = false;
                if (m_sink && m_out && m_out->isOpen()) {
                    m_timer.start();
                    fill();
                } else {
                    releaseSink();
                }
            }
        } else if (!playingNow) {
            m_timer.stop();
        } else {
            ensureSink();
            if (m_sink && m_out && m_out->isOpen()) {
                m_timer.start();
                fill();
            }
        }
    }

    void setVolume(double volume) {
        Q_ASSERT(QThread::currentThread() == thread());
        Q_ASSERT(volume >= 0.0 && volume <= 1.0);
        m_volume = volume;
        if (m_sink && !m_muted)
            m_sink->setVolume(m_volume);
    }

    void setMuted(bool muted) {
        Q_ASSERT(QThread::currentThread() == thread());
        m_muted = muted;
        if (m_sink)
            m_sink->setVolume(m_muted ? 0.0 : m_volume);
    }

    void onWorkerReady() {
        Q_ASSERT(QThread::currentThread() == thread());
        m_owner->m_notifyPending.store(false, std::memory_order_release);
        if (m_owner->isPlaying())
            fill();
    }

    void shutdown() {
        Q_ASSERT(QThread::currentThread() == thread());
        m_timer.stop();
        releaseSink();
        m_devices.reset();
    }

signals:
    void positionReported(quint64 clearGen, int track, qint64 sample);
    void starvedReported(quint64 clearGen, bool starved);
    void drainedReported(quint64 clearGen);
    void sinkErrorReported(const QString &message);

private:
    void ensureSink() {
        if (m_sink)
            return;
        if (!m_devices) {
            m_devices = std::make_unique<QMediaDevices>();
            connect(m_devices.get(), &QMediaDevices::audioOutputsChanged, this, &AudioOutputPump::handleOutputsChanged);
        }
        const QAudioDevice device = QMediaDevices::defaultAudioOutput();
        if (device.isNull())
            return;
        const QAudioFormat format = negotiateFormat(device, m_sampleRate);
        if (!format.isValid())
            return;
        m_outputDevice = device;
        m_sinkFormat = format;
        m_bytesPerFrame = qMax(1, format.bytesPerFrame());
        m_passthroughFormat = (format.sampleRate() == m_sampleRate && format.channelCount() == 1 &&
                               format.sampleFormat() == QAudioFormat::Int16);
        m_resampler.reset(m_sampleRate, format.sampleRate());
        m_sink = new QAudioSink(device, format, this);
        // Half a second queued in the sink on a dedicated HighPriority audio
        // thread: rides out system load spikes without PipeWire/PulseAudio
        // underruns while suspend()/reset() keep pause/skip instant and
        // report() subtracts buffered samples for exact sentence highlight sync.
        const qint64 reqBytes = qMax<qint64>(m_bytesPerFrame, format.bytesForDuration(500000));
        m_sink->setBufferSize(reqBytes);
        m_sink->setVolume(m_muted ? 0.0 : m_volume);
        connect(m_sink, &QAudioSink::stateChanged, this, [this](QAudio::State state) {
            if (!m_sink || m_resetting)
                return;
            if (audioProfileEnabled() && state == QAudio::IdleState && m_owner->isPlaying()) {
                fprintf(stderr, "PROFILE audio_idle buf_bytes=%lld free_bytes=%lld\n",
                        static_cast<long long>(m_sink->bufferSize()), static_cast<long long>(m_sink->bytesFree()));
                fflush(stderr);
            }
            if (state == QAudio::StoppedState && m_sink->error() != QAudio::NoError) {
                // Never delete m_sink synchronously from inside its own stateChanged signal.
                if (!m_recoveryPending) {
                    m_recoveryPending = true;
                    QMetaObject::invokeMethod(this, &AudioOutputPump::recoverFromSinkError, Qt::QueuedConnection);
                }
                return;
            }
            if (state == QAudio::ActiveState)
                m_recovered = false;
            if (state == QAudio::IdleState && m_owner->isPlaying()) {
                fill();
                report();
            }
        });
        m_out = nullptr;
        m_resetting = true;
        {
            const QSignalBlocker blocker(m_sink);
            m_out = m_sink->start();
        }
        m_resetting = false;
        if (!m_out || !m_out->isOpen()) {
            releaseSink();
            return;
        }
        if (audioProfileEnabled()) {
            fprintf(stderr, "PROFILE audio_sink device=\"%s\" req_bytes=%lld actual_bytes=%lld rate=%d\n",
                    qPrintable(device.description()), static_cast<long long>(reqBytes),
                    static_cast<long long>(m_sink->bufferSize()), m_sampleRate);
            fflush(stderr);
        }
    }

    void rewindToAudible() {
        Q_ASSERT(QThread::currentThread() == thread());
        int trackId = m_lastTrack;
        qint64 sample = qMax<qint64>(0, m_lastSample);
        if (m_sink && !m_marks.isEmpty()) {
            const qint64 buffered = sinkBytesToSourceSamples(qMax<qint64>(0, m_sink->bufferSize() - m_sink->bytesFree()));
            const qint64 audible = qMax<qint64>(0, sinkBytesToSourceSamples(m_writtenBytes) - buffered);
            bool matched = false;
            for (int i = int(m_marks.size()) - 1; i >= 0; --i) {
                if (m_marks[i].output <= audible) {
                    const SpeechPlayer::Mark &mark = m_marks[i];
                    trackId = mark.track;
                    sample = qMax<qint64>(0, mark.source + qint64((audible - mark.output) * mark.rate));
                    matched = true;
                    break;
                }
            }
            if (!matched) {
                trackId = m_marks.first().track;
                sample = qMax<qint64>(0, m_marks.first().source);
            }
        } else if (!m_marks.isEmpty()) {
            trackId = m_marks.first().track;
            sample = qMax<qint64>(0, m_marks.first().source);
        }
        if (trackId < 0)
            return;
        std::unique_lock<std::mutex> lock(m_owner->m_mutex);
        if (m_owner->m_clearGeneration != m_clearGen)
            return;
        const int idx = m_owner->trackIndexLocked(trackId, lock);
        if (idx < 0)
            return;
        const SpeechPlayer::Track &t = m_owner->m_tracks[idx];
        if (t.blocks.empty() && t.totalSamples == 0)
            return;
        m_owner->m_workerIndex = idx;
        m_owner->m_workerRead = std::clamp<qint64>(sample, 0, t.totalSamples);
        m_owner->m_ready.clear();
        m_owner->m_readySamples = 0;
        m_owner->m_workerFinishedAll = false;
        ++m_owner->m_generation;
        m_consumedIndex = idx;
        m_owner->m_cond.notify_one();
    }

    void recoverFromSinkError() {
        Q_ASSERT(QThread::currentThread() == thread());
        m_recoveryPending = false;
        if (!m_sink)
            return;
        const bool shouldRetry = m_owner->isPlaying() && !m_owner->isHeadless() && !m_recovered;
        if (shouldRetry)
            rewindToAudible();
        // Always release the dead QAudioSink so future play() calls recreate a fresh sink.
        releaseSink();
        m_marks.clear();
        m_writtenBytes = 0;
        m_pendingOut.clear();
        m_resampler.reset(m_sampleRate, m_sinkFormat.sampleRate());
        if (shouldRetry) {
            m_recovered = true;
            ensureSink();
            if (m_sink && m_out && m_out->isOpen()) {
                fill();
                return;
            }
            releaseSink();
        }
        m_recovered = false;
        pausePlayback();
        emit sinkErrorReported(SpeechPlayer::tr("Audio output stopped working."));
    }

    void releaseSink() {
        m_pendingOut.clear();
        m_resampler.reset(m_sampleRate, m_sinkFormat.sampleRate());
        m_out = nullptr;
        m_recoveryPending = false;
        if (!m_sink)
            return;
        QAudioSink *sink = m_sink;
        m_sink = nullptr;
        sink->disconnect(this);
        sink->stop();
        delete sink;
    }

    void handleOutputsChanged() {
        if (!m_sink)
            return;
        const QAudioDevice current = QMediaDevices::defaultAudioOutput();
        if (current == m_outputDevice && m_sink->error() == QAudio::NoError)
            return;
        const bool wasPlaying = m_owner->isPlaying() && !m_owner->isHeadless();
        if (wasPlaying)
            rewindToAudible();
        releaseSink();
        m_marks.clear();
        m_writtenBytes = 0;
        if (wasPlaying) {
            ensureSink();
            if (m_sink && m_out && m_out->isOpen())
                fill();
        }
    }

    bool flushPending() {
        while (!m_pendingOut.isEmpty() && m_out && m_out->isOpen()) {
            const qint64 n = m_out->write(m_pendingOut.constData(), m_pendingOut.size());
            if (n <= 0)
                return false;
            m_pendingOut.remove(0, n);
            m_writtenBytes += n;
            if (m_sink && m_sink->error() == QAudio::NoError)
                m_recovered = false;
        }
        return m_pendingOut.isEmpty();
    }

    void reportStarved(bool starved) {
        if (starved == m_starved)
            return;
        m_starved = starved;
        if (audioProfileEnabled() && starved && m_sink) {
            fprintf(stderr, "PROFILE audio_starved buf_bytes=%lld free_bytes=%lld state=%d\n",
                    static_cast<long long>(m_sink->bufferSize()), static_cast<long long>(m_sink->bytesFree()),
                    int(m_sink->state()));
            fflush(stderr);
        }
        emit starvedReported(m_clearGen, starved);
    }

    qint64 sinkBytesToSourceSamples(qint64 bytes) const {
        if (m_passthroughFormat)
            return bytes / 2;
        const qint64 frames = bytes / qMax(1, m_bytesPerFrame);
        return qint64(double(frames) * double(m_sampleRate) / double(qMax(1, m_sinkFormat.sampleRate())));
    }

    void fill() {
        Q_ASSERT(QThread::currentThread() == thread());
        Q_ASSERT(m_sampleRate > 0 && m_bytesPerFrame > 0 && m_writtenBytes >= 0 && m_consumedIndex >= 0);
        if (!m_out || !m_out->isOpen() || !m_sink || m_resetting)
            return;
        {
            std::unique_lock<std::mutex> lock(m_owner->m_mutex);
            if (!m_owner->m_playing || m_owner->m_headless || m_owner->m_clearGeneration != m_clearGen)
                return;
        }
        if (!flushPending())
            return;
        qint64 room = sinkBytesToSourceSamples(m_sink->bytesFree());
        bool poppedAny = false;
        for (;;) {
            SpeechPlayer::ReadyChunk chunk;
            {
                std::unique_lock<std::mutex> lock(m_owner->m_mutex);
                if (!m_owner->m_playing || m_owner->m_headless || m_owner->m_clearGeneration != m_clearGen ||
                    m_owner->m_ready.isEmpty())
                    break;
                if (room <= 0 && !m_owner->m_ready.first().bytes.isEmpty())
                    break;
                chunk = m_owner->m_ready.takeFirst();
                Q_ASSERT((chunk.bytes.size() & 1) == 0);
                m_owner->m_readySamples = qMax<qint64>(0, m_owner->m_readySamples - chunk.bytes.size() / 2);
                Q_ASSERT(m_owner->m_readySamples >= 0);
            }
            poppedAny = true;
            m_drained = false;
            bool partialWrite = false;
            if (!chunk.bytes.isEmpty()) {
                m_marks.append({sinkBytesToSourceSamples(m_writtenBytes), chunk.trackId, chunk.sourceStart, chunk.rate});
                const QByteArray outBytes =
                    m_passthroughFormat ? chunk.bytes : convertForSink(chunk.bytes, m_sampleRate, m_sinkFormat, m_resampler);
                const qint64 bytes = outBytes.size();
                if (!m_out || !m_out->isOpen()) {
                    m_pendingOut.append(outBytes);
                    partialWrite = true;
                    break;
                }
                const qint64 wrote = bytes > 0 ? m_out->write(outBytes.constData(), bytes) : 0;
                if (wrote > 0) {
                    m_writtenBytes += wrote;
                    if (m_sink && m_sink->error() == QAudio::NoError)
                        m_recovered = false;
                }
                if (wrote < bytes) {
                    const qint64 offset = qMax<qint64>(0, wrote);
                    m_pendingOut.append(outBytes.constData() + offset, bytes - offset);
                    partialWrite = true;
                }
                room -= sinkBytesToSourceSamples(qMax<qint64>(0, wrote));
            }
            if (chunk.trackDone) {
                std::unique_lock<std::mutex> lock(m_owner->m_mutex);
                if (m_owner->m_clearGeneration == m_clearGen)
                    ++m_consumedIndex;
            }
            if (partialWrite)
                break;
        }
        if (poppedAny) {
            std::unique_lock<std::mutex> lock(m_owner->m_mutex);
            m_owner->m_cond.notify_one();
        }
    }

    void report() {
        Q_ASSERT(QThread::currentThread() == thread());
        if (!m_sink)
            return;
        bool allConsumed = false;
        bool playingNow = false;
        {
            std::unique_lock<std::mutex> lock(m_owner->m_mutex);
            if (m_owner->m_clearGeneration != m_clearGen)
                return;
            allConsumed = m_owner->m_ready.isEmpty() && m_owner->m_workerFinishedAll &&
                          m_consumedIndex >= m_owner->m_tracks.size();
            playingNow = m_owner->m_playing;
        }
        const qint64 buffered = sinkBytesToSourceSamples(qMax<qint64>(0, m_sink->bufferSize() - m_sink->bytesFree()));
        const qint64 audible = qMax<qint64>(0, sinkBytesToSourceSamples(m_writtenBytes) - buffered);
        for (int i = int(m_marks.size()) - 1; i >= 0; --i)
            if (m_marks[i].output <= audible) {
                const SpeechPlayer::Mark &mark = m_marks[i];
                const qint64 sample = mark.source + qint64((audible - mark.output) * mark.rate);
                if (mark.track != m_lastTrack || sample != m_lastSample) {
                    m_lastTrack = mark.track;
                    m_lastSample = sample;
                    emit positionReported(m_clearGen, mark.track, sample);
                }
                break;
            }
        // Only prune marks strictly behind the currently audible mark so small
        // streaming chunks can never evict the mark being heard right now.
        while (m_marks.size() > 1 && m_marks[1].output <= audible)
            m_marks.removeFirst();

        const bool empty = (buffered <= 0 || m_sink->state() == QAudio::IdleState) && m_pendingOut.isEmpty();
        const bool drainedNow = empty && allConsumed;
        if (drainedNow)
            m_marks.clear();

        // Prune fully heard tracks from the front of m_tracks once audible has moved past them
        // (keeping tracks currently in the sink buffer intact for lossless device-switch rewind).
        {
            std::unique_lock<std::mutex> lock(m_owner->m_mutex);
            if (m_owner->m_clearGeneration == m_clearGen) {
                while (m_consumedIndex > 0 && !m_owner->m_tracks.isEmpty()) {
                    const int frontId = m_owner->m_tracks.first().id;
                    bool referenced = false;
                    if (!drainedNow) {
                        for (const SpeechPlayer::Mark &mk : std::as_const(m_marks)) {
                            if (mk.track == frontId) {
                                referenced = true;
                                break;
                            }
                        }
                        if (!referenced) {
                            for (const SpeechPlayer::ReadyChunk &rc : std::as_const(m_owner->m_ready)) {
                                if (rc.trackId == frontId) {
                                    referenced = true;
                                    break;
                                }
                            }
                        }
                        if (!referenced && m_marks.isEmpty())
                            referenced = true;
                    }
                    if (referenced)
                        break;
                    m_owner->m_tracks.removeFirst();
                    m_owner->m_workerIndex = qMax(0, m_owner->m_workerIndex - 1);
                    --m_consumedIndex;
                }
            }
        }

        if (drainedNow) {
            reportStarved(false);
            if (!m_drained) {
                m_drained = true;
                emit drainedReported(m_clearGen);
            }
        } else {
            reportStarved(playingNow && empty);
        }
    }

    SpeechPlayer *m_owner;
    int m_sampleRate;
    double m_volume;
    bool m_muted;
    QTimer m_timer;
    std::unique_ptr<QMediaDevices> m_devices;
    QAudioDevice m_outputDevice;
    QAudioFormat m_sinkFormat;
    int m_bytesPerFrame = 2;
    bool m_passthroughFormat = true;
    StreamResampler m_resampler;
    QPointer<QAudioSink> m_sink;
    QPointer<QIODevice> m_out;
    QByteArray m_pendingOut;
    QList<SpeechPlayer::Mark> m_marks;
    qint64 m_writtenBytes = 0;
    int m_consumedIndex = 0;
    int m_lastTrack = -1;
    qint64 m_lastSample = -1;
    quint64 m_clearGen = 0;
    bool m_recovered = false;
    bool m_resetting = false;
    bool m_recoveryPending = false;
    bool m_drained = true;
    bool m_starved = false;
};

void Stretcher::reset(qint64 at) {
    m_position = double(at);
    m_previous = -1;
    m_tail = QVector<float>(hop, 0.f);
    m_finalTail.clear();
    m_finalPos = 0;
    m_flushing = false;
    m_done = false;
}

void Stretcher::reseed(qint64 at, const qint16 *windowPtr, qint64 windowStart, qint64 windowLen, qint64 available) {
    if (!windowPtr || at < hop || at + hop > available || at < windowStart || at + hop > windowStart + windowLen) {
        reset(at);
        return;
    }
    const QVector<float> &w = window();
    m_position = double(at);
    m_previous = at - hop;
    m_tail.resize(hop);
    const qint64 rel = at - windowStart;
    for (int n = 0; n < hop; ++n)
        m_tail[n] = w[hop + n] * float(windowPtr[rel + n]);
    m_finalTail.clear();
    m_finalPos = 0;
    m_flushing = false;
    m_done = false;
}

void Stretcher::finishExit(QVector<qint16> &plainOut, bool complete) {
    if (!hasActiveTail())
        return;
    const QVector<float> &w = window();
    const int blendLen = std::min<int>(hop, int(plainOut.size()));
    for (int n = 0; n < blendLen; ++n)
        plainOut[n] = clip16(m_tail[n] + w[n] * float(plainOut[n]));
    if (blendLen < hop && complete) {
        plainOut.reserve(plainOut.size() + (hop - blendLen));
        for (int n = blendLen; n < hop; ++n)
            plainOut.append(clip16(m_tail[n]));
    }
    reset(qint64(m_position));
}

bool Stretcher::process(const qint16 *source, qint64 available, bool complete, double rate, int room,
                        QVector<qint16> &out) {
    return processWindow(source, 0, available, available, complete, rate, room, out);
}

bool Stretcher::processWindow(const qint16 *windowPtr, qint64 windowStart, qint64 windowLen, qint64 available,
                              bool complete, double rate, int room, QVector<qint16> &out) {
    if (m_done)
        return false;
    if (m_tail.size() != hop)
        m_tail = QVector<float>(hop, 0.f);

    auto sampleAt = [&](qint64 idx) -> qint16 {
        const qint64 rel = idx - windowStart;
        return (windowPtr && rel >= 0 && rel < windowLen) ? windowPtr[rel] : qint16(0);
    };

    auto drainFinal = [&]() -> bool {
        const int take = std::min(room, int(m_finalTail.size()) - m_finalPos);
        if (take > 0) {
            const qsizetype before = out.size();
            out.resize(before + take);
            std::memcpy(out.data() + before, m_finalTail.constData() + m_finalPos, size_t(take) * sizeof(qint16));
            m_finalPos += take;
            room -= take;
        }
        if (m_finalPos >= m_finalTail.size()) {
            m_done = true;
            return false;
        }
        return true;
    };

    if (m_flushing)
        return drainFinal();

    const QVector<float> &w = window();
    while (room >= hop) {
        const qint64 target = qint64(m_position + 0.5);
        if (!complete && target + seek + frame > available)
            return true;
        if (complete && target + frame > available) {
            // The source is spent: blend any remaining samples cleanly instead
            // of dropping the last ~53 ms of speech.
            m_finalTail.clear();
            m_finalPos = 0;
            m_flushing = true;
            if (m_previous < 0) {
                const qint64 start = std::clamp<qint64>(target, 0, available);
                const qint64 rem = available - start;
                m_finalTail.resize(rem);
                for (qint64 k = 0; k < rem; ++k)
                    m_finalTail[k] = sampleAt(start + k);
            } else {
                const qint64 rem = std::max<qint64>(0, available - target);
                m_finalTail.reserve(int(std::max<qint64>(hop, rem)));
                for (int n = 0; n < hop; ++n) {
                    const float incoming = n < rem ? w[n] * float(sampleAt(target + n)) : 0.f;
                    m_finalTail.append(clip16(m_tail[n] + incoming));
                }
                if (rem > hop) {
                    const qint64 extra = rem - hop;
                    for (qint64 k = 0; k < extra; ++k) {
                        const float fade = 1.0f - float(k) / float(extra);
                        m_finalTail.append(clip16(fade * float(sampleAt(target + hop + k))));
                    }
                }
            }
            return drainFinal();
        }
        const qint64 lo = std::max<qint64>(0, target - seek);
        const qint64 hi = std::min<qint64>(available - frame, target + seek);
        qint64 best = std::clamp(target, lo, hi);
        if (m_previous >= 0 && hi >= lo) {
            // The new frame should start where it best continues the last
            // one: compare its first half with what naturally followed, using
            // an exact sliding-window squared-energy prefix sum (O(1) energy
            // per candidate, zero floating-point drift) and coarse-to-fine search.
            const qint64 natural = m_previous + hop;
            if (natural + hop <= available) {
                const qint64 spanLen = hi - lo + hop;
                std::int64_t sqPrefix[2 * seek + hop + 2];
                sqPrefix[0] = 0;
                sqPrefix[1] = 0;
                for (qint64 i = 0; i < spanLen; ++i) {
                    const std::int64_t v = sampleAt(lo + i);
                    sqPrefix[i + 2] = sqPrefix[i] + v * v;
                }
                float ref[hop / 2];
                for (int k = 0; k < hop / 2; ++k)
                    ref[k] = float(sampleAt(natural + 2 * k));

                auto scoreAt = [&](qint64 candidate) -> float {
                    const qint64 c = candidate - lo;
                    const std::int64_t energy = sqPrefix[c + hop] - sqPrefix[c];
                    if (energy <= 0)
                        return 0.f;
                    float dot = 0.f;
                    const qint64 rel = candidate - windowStart;
                    if (windowPtr && rel >= 0 && rel + hop <= windowLen) {
                        const qint16 *candPtr = windowPtr + rel;
                        for (int k = 0; k < hop / 2; ++k)
                            dot += ref[k] * float(candPtr[2 * k]);
                    } else {
                        for (int k = 0; k < hop / 2; ++k)
                            dot += ref[k] * float(sampleAt(candidate + 2 * k));
                    }
                    return dot / std::sqrt(float(energy));
                };

                float bestScore = -1e30f;
                qint64 bestCoarse = best;
                for (qint64 candidate = lo; candidate <= hi; candidate += 2) {
                    const float score = scoreAt(candidate);
                    if (score > bestScore) {
                        bestScore = score;
                        bestCoarse = candidate;
                    }
                }
                best = bestCoarse;
                for (qint64 candidate : {bestCoarse - 1, bestCoarse + 1}) {
                    if (candidate >= lo && candidate <= hi) {
                        const float score = scoreAt(candidate);
                        if (score > bestScore) {
                            bestScore = score;
                            best = candidate;
                        }
                    }
                }
            }
        }
        for (int n = 0; n < hop; ++n)
            out.append(clip16(m_tail[n] + w[n] * float(sampleAt(best + n))));
        for (int n = 0; n < hop; ++n)
            m_tail[n] = w[hop + n] * float(sampleAt(best + hop + n));
        m_previous = best;
        m_position += hop * rate;
        room -= hop;
    }
    return true;
}

SpeechPlayer::SpeechPlayer(int sampleRate, QObject *parent) : QObject(parent), m_sampleRate(sampleRate) {
    m_muted = qEnvironmentVariableIsSet("CLOTHBOUND_MUTE") || qEnvironmentVariableIsSet("DOGEAR_MUTE");
}

SpeechPlayer::~SpeechPlayer() {
    stopWorker();
    stopAudioThread();
}

void SpeechPlayer::ensureAudioThread() {
    Q_ASSERT(QThread::currentThread() == thread());
    double initialVolume = 1.0;
    bool initialMuted = false;
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        if (m_pump)
            return;
        initialVolume = m_volume;
        initialMuted = m_muted;
    }
    auto *pump = new AudioOutputPump(this, m_sampleRate, initialVolume, initialMuted);
    pump->moveToThread(&m_audioThread);
    connect(
        pump, &AudioOutputPump::positionReported, this,
        [this](quint64 clearGen, int track, qint64 sample) {
            quint64 currentGen = 0;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                currentGen = m_clearGeneration;
            }
            if (clearGen == currentGen)
                emit position(track, sample);
        },
        Qt::QueuedConnection);
    connect(
        pump, &AudioOutputPump::starvedReported, this,
        [this](quint64 clearGen, bool starved) {
            quint64 currentGen = 0;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                currentGen = m_clearGeneration;
            }
            if (clearGen == currentGen)
                setStarved(starved);
        },
        Qt::QueuedConnection);
    connect(
        pump, &AudioOutputPump::drainedReported, this,
        [this](quint64 clearGen) {
            bool shouldEmit = false;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                if (clearGen == m_clearGeneration && !m_drained) {
                    m_drained = true;
                    shouldEmit = true;
                }
            }
            if (shouldEmit)
                emit drained();
        },
        Qt::QueuedConnection);
    connect(
        pump, &AudioOutputPump::sinkErrorReported, this,
        [this](const QString &message) {
            pause();
            emit sinkError(message);
        },
        Qt::QueuedConnection);
    m_audioThread.setObjectName(QStringLiteral("ClothboundAudio"));
    m_audioThread.start(QThread::HighPriority);
    bool syncVolume = false;
    bool syncMuted = false;
    double curVolume = initialVolume;
    bool curMuted = initialMuted;
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        Q_ASSERT(!m_pump);
        m_pump = pump;
        if (!qFuzzyCompare(1.0 + m_volume, 1.0 + initialVolume)) {
            syncVolume = true;
            curVolume = m_volume;
        }
        if (m_muted != initialMuted) {
            syncMuted = true;
            curMuted = m_muted;
        }
    }
    if (syncVolume)
        QMetaObject::invokeMethod(pump, [pump, curVolume] { pump->setVolume(curVolume); }, Qt::QueuedConnection);
    if (syncMuted)
        QMetaObject::invokeMethod(pump, [pump, curMuted] { pump->setMuted(curMuted); }, Qt::QueuedConnection);
}

void SpeechPlayer::stopAudioThread() {
    Q_ASSERT(QThread::currentThread() == thread());
    AudioOutputPump *pump = nullptr;
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        pump = std::exchange(m_pump, nullptr);
    }
    if (!pump)
        return;
    if (m_audioThread.isRunning()) {
        QMetaObject::invokeMethod(pump, &AudioOutputPump::shutdown, Qt::BlockingQueuedConnection);
        m_audioThread.quit();
        m_audioThread.wait();
    }
    delete pump;
}

void SpeechPlayer::startWorker(const std::unique_lock<std::mutex> &lock) {
    Q_ASSERT(lock.mutex() == &m_mutex && lock.owns_lock());
    Q_UNUSED(lock);
    if (m_worker.joinable())
        return;
    m_stopWorker = false;
    m_worker = std::thread(&SpeechPlayer::workerLoop, this);
}

void SpeechPlayer::stopWorker() {
    std::thread worker;
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_stopWorker = true;
        ++m_generation;
        m_cond.notify_all();
        worker = std::move(m_worker);
    }
    if (worker.joinable())
        worker.join();
}

void SpeechPlayer::workerLoop() {
    Stretcher stretcher;
    quint64 localGen = 0;
    quint64 localRateGen = 0;
    bool stretcherInited = false;
    int stretcherTrackId = -1;
    bool needReseed = false;
    bool exitCrossfade = false;
    const qint64 targetReadySamples = qMax<qint64>(Stretcher::frame * 4, m_sampleRate);
    const int chunkRoom = Stretcher::hop * 8;
    QVector<qint16> windowBuf;

    for (;;) {
        std::vector<PcmBlock> blocksSnap;
        qint64 available = 0;
        bool complete = false;
        double rate = 1.0;
        int trackId = 0;
        qint64 readPos = 0;
        quint64 gen = 0;
        quint64 rateGen = 0;
        bool doReseed = false;
        bool doExitCrossfade = false;

        {
            std::unique_lock<std::mutex> lock(m_mutex);
            for (;;) {
                if (m_stopWorker)
                    return;
                Q_ASSERT(m_workerIndex >= 0 && m_workerIndex <= m_tracks.size());
                Q_ASSERT(m_workerRead >= 0);
                Q_ASSERT(m_readySamples >= 0);
                Q_ASSERT(!m_ready.isEmpty() || m_readySamples == 0);
                Q_ASSERT(m_rate >= 0.25 && m_rate <= 4.0);
                if (localGen != m_generation) {
                    localGen = m_generation;
                    localRateGen = m_rateGeneration;
                    stretcherInited = false;
                    stretcherTrackId = -1;
                    needReseed = false;
                    exitCrossfade = false;
                } else if (localRateGen != m_rateGeneration) {
                    localRateGen = m_rateGeneration;
                    const bool sameTrackPos = stretcherInited && m_workerIndex < m_tracks.size() &&
                                              stretcherTrackId == m_tracks[m_workerIndex].id &&
                                              stretcher.position() == m_workerRead;
                    if (qFuzzyCompare(m_rate, 1.0)) {
                        needReseed = false;
                        if (sameTrackPos && stretcher.hasActiveTail()) {
                            // Crossfade WSOLA's live overlap tail smoothly into 1.0x pass-through.
                            exitCrossfade = true;
                        } else {
                            stretcherInited = false;
                            stretcherTrackId = -1;
                            exitCrossfade = false;
                        }
                    } else {
                        exitCrossfade = false;
                        if (sameTrackPos) {
                            // Continuing seamlessly on the same track position: preserve live WSOLA tail.
                            needReseed = false;
                        } else {
                            // Rewound or switching from 1.0x into WSOLA: reseed unity-gain Hann tail cleanly.
                            needReseed = true;
                            stretcherInited = false;
                        }
                    }
                }
                const bool canWork = m_playing && !m_headless && m_readySamples < targetReadySamples &&
                                     m_workerIndex < m_tracks.size();
                if (canWork) {
                    const Track &t = m_tracks[m_workerIndex];
                    const qint64 avail = t.totalSamples;
                    const bool plain = qFuzzyCompare(m_rate, 1.0);
                    if (plain) {
                        if (!exitCrossfade || stretcherTrackId != t.id || !stretcher.hasActiveTail()) {
                            stretcherInited = false;
                            stretcherTrackId = -1;
                            needReseed = false;
                            exitCrossfade = false;
                        }
                    } else if (!stretcherInited && !needReseed) {
                        stretcher.reset(m_workerRead);
                        stretcherInited = true;
                        stretcherTrackId = t.id;
                    }
                    bool hasData = false;
                    if (plain) {
                        if (exitCrossfade)
                            hasData = t.complete || (avail - m_workerRead >= Stretcher::hop);
                        else
                            hasData = (avail > m_workerRead) || t.complete;
                    } else {
                        const qint64 targetUpper = (needReseed ? m_workerRead : stretcher.position()) + 1;
                        hasData = t.complete || (targetUpper + Stretcher::seek + Stretcher::frame <= avail);
                    }
                    if (hasData) {
                        blocksSnap = t.blocks;
                        available = avail;
                        complete = t.complete;
                        rate = m_rate;
                        trackId = t.id;
                        readPos = m_workerRead;
                        gen = m_generation;
                        rateGen = m_rateGeneration;
                        doReseed = needReseed && !plain;
                        doExitCrossfade = plain && exitCrossfade;
                        if (doReseed) {
                            stretcherTrackId = t.id;
                            stretcherInited = true;
                            needReseed = false;
                        }
                        break;
                    }
                }
                m_cond.wait(lock);
            }
        }

        // Run WSOLA / pass-through completely off the GUI thread without holding m_mutex.
        Q_ASSERT(available >= 0 && readPos >= 0);
        const bool plain = qFuzzyCompare(rate, 1.0);
        QVector<qint16> out;
        qint64 sourceStart = 0;
        qint64 newReadPos = readPos;
        bool more = true;

        if (plain) {
            sourceStart = readPos;
            const qint64 n = std::min<qint64>(chunkRoom, qMax<qint64>(0, available - readPos));
            if (n > 0) {
                out.resize(n);
                copySampleRange(blocksSnap, readPos, n, out.data());
                newReadPos = readPos + n;
            }
            if (doExitCrossfade)
                stretcher.finishExit(out, complete);
            more = !(complete && newReadPos >= available);
        } else {
            const qint64 curPos = doReseed ? readPos : stretcher.position();
            const qint64 prevPos = doReseed ? ((readPos >= Stretcher::hop) ? (readPos - Stretcher::hop) : -1)
                                            : stretcher.previous();
            const qint64 hops = chunkRoom / Stretcher::hop;
            const qint64 maxTarget = qint64(double(curPos) + double(hops) * Stretcher::hop * rate + 2.0);
            qint64 winStart = qMax<qint64>(0, curPos - Stretcher::seek);
            if (prevPos >= 0)
                winStart = qMin(winStart, prevPos);
            if (doReseed)
                winStart = qMin(winStart, qMax<qint64>(0, readPos - Stretcher::hop));
            qint64 winEnd =
                qMin(available, qMax(maxTarget + Stretcher::seek + Stretcher::frame,
                                     prevPos >= 0 ? prevPos + Stretcher::frame : 0));
            if (complete && curPos + Stretcher::frame > available)
                winEnd = available;
            if (winEnd < winStart)
                winEnd = winStart;
            const qint64 winLen = winEnd - winStart;
            windowBuf.resize(qsizetype(winLen));
            if (winLen > 0)
                copySampleRange(blocksSnap, winStart, winLen, windowBuf.data());
            if (doReseed)
                stretcher.reseed(readPos, windowBuf.constData(), winStart, winLen, available);
            sourceStart = stretcher.position();
            more = stretcher.processWindow(windowBuf.constData(), winStart, winLen, available, complete, rate,
                                           chunkRoom, out);
            newReadPos = stretcher.position();
        }

        QByteArray bytes;
        if (!out.isEmpty())
            bytes = QByteArray(reinterpret_cast<const char *>(out.constData()), int(out.size() * 2));
        Q_ASSERT((bytes.size() & 1) == 0);

        AudioOutputPump *pumpToNotify = nullptr;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            if (m_stopWorker)
                return;
            if (gen != m_generation || rateGen != m_rateGeneration)
                continue;
            Q_ASSERT(m_workerIndex >= 0 && m_workerIndex < m_tracks.size());
            if (doExitCrossfade) {
                stretcherInited = false;
                stretcherTrackId = -1;
                exitCrossfade = false;
            }
            if (!bytes.isEmpty() || !more) {
                m_ready.append({std::move(bytes), trackId, sourceStart, plain ? 1.0 : rate, !more});
                m_readySamples += out.size();
                Q_ASSERT(m_readySamples >= 0);
                pumpToNotify = m_pump;
            }
            if (!more) {
                ++m_workerIndex;
                m_workerRead = (m_workerIndex < m_tracks.size()) ? m_tracks[m_workerIndex].startSample : 0;
                stretcherInited = false;
                stretcherTrackId = -1;
                needReseed = false;
                exitCrossfade = false;
                if (m_workerIndex >= m_tracks.size())
                    m_workerFinishedAll = true;
            } else {
                m_workerRead = newReadPos;
                if (out.isEmpty())
                    m_cond.wait_for(lock, std::chrono::milliseconds(15));
            }
        }

        if (pumpToNotify && !m_notifyPending.exchange(true, std::memory_order_acq_rel))
            QMetaObject::invokeMethod(pumpToNotify, &AudioOutputPump::onWorkerReady, Qt::QueuedConnection);
    }
}

SpeechPlayer::Track *SpeechPlayer::trackLocked(int id, const std::unique_lock<std::mutex> &lock) {
    Q_ASSERT(lock.mutex() == &m_mutex && lock.owns_lock());
    Q_UNUSED(lock);
    for (Track &t : m_tracks)
        if (t.id == id)
            return &t;
    return nullptr;
}

int SpeechPlayer::trackIndexLocked(int id, const std::unique_lock<std::mutex> &lock) const {
    Q_ASSERT(lock.mutex() == &m_mutex && lock.owns_lock());
    Q_UNUSED(lock);
    for (int i = 0; i < m_tracks.size(); ++i)
        if (m_tracks[i].id == id)
            return i;
    return -1;
}

void SpeechPlayer::addTrack(int id, qint64 startSample) {
    std::unique_lock<std::mutex> lock(m_mutex);
    if (trackLocked(id, lock))
        return;
    Track t;
    t.id = id;
    t.startSample = qMax<qint64>(0, startSample);
    Q_ASSERT(t.startSample >= 0);
    const bool nextForWorker = (m_workerIndex == m_tracks.size());
    m_tracks.append(t);
    if (nextForWorker)
        m_workerRead = t.startSample;
    m_workerFinishedAll = false;
    m_drained = false;
    Q_ASSERT(m_workerIndex >= 0 && m_workerIndex <= m_tracks.size());
    m_cond.notify_one();
}

void SpeechPlayer::appendAudio(int id, const QByteArray &pcm) {
    if (pcm.isEmpty())
        return;
    std::unique_lock<std::mutex> lock(m_mutex);
    if (Track *t = trackLocked(id, lock)) {
        const qsizetype totalBytes = (t->hasTrailingByte ? 1 : 0) + pcm.size();
        const qsizetype evenBytes = totalBytes & ~qsizetype(1);
        const bool nextHasTrailing = (totalBytes & 1) != 0;
        const char nextTrailing = nextHasTrailing ? pcm.back() : 0;
        if (evenBytes > 0) {
            auto block = std::make_shared<std::vector<qint16>>(size_t(evenBytes / 2));
            auto *dst = reinterpret_cast<char *>(block->data());
            qsizetype written = 0;
            if (t->hasTrailingByte) {
                dst[0] = t->trailingByte;
                written = 1;
            }
            std::memcpy(dst + written, pcm.constData(), size_t(evenBytes - written));
            const qint64 blockSamples = qint64(block->size());
            t->blocks.push_back({t->totalSamples, std::move(block)});
            t->totalSamples += blockSamples;
            Q_ASSERT(t->totalSamples >= 0);
            m_cond.notify_one();
        }
        t->hasTrailingByte = nextHasTrailing;
        t->trailingByte = nextTrailing;
    }
}

void SpeechPlayer::finishTrack(int id) {
    std::unique_lock<std::mutex> lock(m_mutex);
    if (Track *t = trackLocked(id, lock)) {
        t->complete = true;
        m_cond.notify_one();
    }
}

bool SpeechPlayer::hasTrack(int id) const {
    std::unique_lock<std::mutex> lock(m_mutex);
    return trackIndexLocked(id, lock) >= 0;
}

qint64 SpeechPlayer::trackSamples(int id) const {
    std::unique_lock<std::mutex> lock(m_mutex);
    const int idx = trackIndexLocked(id, lock);
    return idx >= 0 ? m_tracks[idx].totalSamples : 0;
}

bool SpeechPlayer::trackComplete(int id) const {
    std::unique_lock<std::mutex> lock(m_mutex);
    const int idx = trackIndexLocked(id, lock);
    return idx >= 0 ? m_tracks[idx].complete : false;
}

void SpeechPlayer::clear() {
    quint64 clearGen = 0;
    AudioOutputPump *pump = nullptr;
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_tracks.clear();
        m_ready.clear();
        m_readySamples = 0;
        m_workerIndex = 0;
        m_workerRead = 0;
        m_workerFinishedAll = true;
        m_drained = true;
        ++m_generation;
        clearGen = ++m_clearGeneration;
        pump = m_pump;
        Q_ASSERT(m_tracks.isEmpty() && m_ready.isEmpty() && m_readySamples == 0);
        Q_ASSERT(m_workerIndex == 0 && m_workerRead == 0 && m_workerFinishedAll);
        m_cond.notify_one();
    }
    setStarved(false);
    if (pump) {
        QMetaObject::invokeMethod(
            pump, [pump, clearGen] { pump->resetPlayback(clearGen); }, Qt::QueuedConnection);
    }
}

bool SpeechPlayer::isPlaying() const {
    std::unique_lock<std::mutex> lock(m_mutex);
    return m_playing;
}

void SpeechPlayer::setHeadless(bool headless) {
    bool needAudioThread = false;
    bool startNow = false;
    AudioOutputPump *pumpToPause = nullptr;
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        const bool wasHeadless = m_headless;
        m_headless = headless;
        if (wasHeadless && !headless && m_playing) {
            needAudioThread = (m_pump == nullptr);
            startNow = true;
        } else if (!wasHeadless && headless) {
            pumpToPause = m_pump;
        }
        m_cond.notify_one();
    }
    if (pumpToPause) {
        QMetaObject::invokeMethod(pumpToPause, &AudioOutputPump::pausePlayback, Qt::QueuedConnection);
        setStarved(false);
    }
    if (!startNow)
        return;
    if (needAudioThread && QThread::currentThread() == thread())
        ensureAudioThread();
    quint64 clearGen = 0;
    AudioOutputPump *pump = nullptr;
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        if (m_headless || !m_playing)
            return;
        startWorker(lock);
        clearGen = m_clearGeneration;
        pump = m_pump;
        m_cond.notify_one();
    }
    if (pump) {
        QMetaObject::invokeMethod(
            pump, [pump, clearGen] { pump->startPlayback(clearGen); }, Qt::QueuedConnection);
    }
}

bool SpeechPlayer::isHeadless() const {
    std::unique_lock<std::mutex> lock(m_mutex);
    return m_headless;
}

void SpeechPlayer::play() {
    bool needAudioThread = false;
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        if (m_headless) {
            m_playing = true;
            return;
        }
        needAudioThread = (m_pump == nullptr);
    }
    if (needAudioThread && QThread::currentThread() == thread())
        ensureAudioThread();
    quint64 clearGen = 0;
    AudioOutputPump *pump = nullptr;
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        if (m_headless) {
            m_playing = true;
            return;
        }
        m_playing = true;
        startWorker(lock);
        clearGen = m_clearGeneration;
        pump = m_pump;
        m_cond.notify_one();
    }
    if (pump) {
        QMetaObject::invokeMethod(
            pump, [pump, clearGen] { pump->startPlayback(clearGen); }, Qt::QueuedConnection);
    }
}

void SpeechPlayer::pause() {
    AudioOutputPump *pump = nullptr;
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_playing = false;
        pump = m_pump;
        m_cond.notify_one();
    }
    if (pump)
        QMetaObject::invokeMethod(pump, &AudioOutputPump::pausePlayback, Qt::QueuedConnection);
    setStarved(false);
}

void SpeechPlayer::setMuted(bool muted) {
    AudioOutputPump *pump = nullptr;
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_muted = muted;
        pump = m_pump;
    }
    if (pump)
        QMetaObject::invokeMethod(pump, [pump, muted] { pump->setMuted(muted); }, Qt::QueuedConnection);
}

double SpeechPlayer::volume() const {
    std::unique_lock<std::mutex> lock(m_mutex);
    return m_volume;
}

void SpeechPlayer::setVolume(double volume) {
    if (!std::isfinite(volume))
        return;
    const double clamped = std::clamp(volume, 0.0, 1.0);
    AudioOutputPump *pump = nullptr;
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        if (qFuzzyCompare(1.0 + clamped, 1.0 + m_volume))
            return;
        m_volume = clamped;
        pump = m_pump;
    }
    if (pump)
        QMetaObject::invokeMethod(pump, [pump, clamped] { pump->setVolume(clamped); }, Qt::QueuedConnection);
    if (QThread::currentThread() == thread())
        emit volumeChanged();
    else
        QMetaObject::invokeMethod(this, &SpeechPlayer::volumeChanged, Qt::QueuedConnection);
}

bool SpeechPlayer::starved() const {
    std::unique_lock<std::mutex> lock(m_mutex);
    return m_starved;
}

bool SpeechPlayer::drainedOut() const {
    std::unique_lock<std::mutex> lock(m_mutex);
    return m_drained;
}

void SpeechPlayer::setRate(double rate) {
    if (!std::isfinite(rate))
        return;
    const double clamped = std::clamp(rate, 0.25, 4.0);
    std::unique_lock<std::mutex> lock(m_mutex);
    if (qFuzzyCompare(clamped, m_rate))
        return;
    // Discard buffered output produced at the old rate and rewind the worker
    // cursor to the exact first unplayed source sample so nothing is skipped.
    if (!m_ready.isEmpty()) {
        const ReadyChunk &first = m_ready.first();
        Q_ASSERT(first.sourceStart >= 0);
        const int idx = trackIndexLocked(first.trackId, lock);
        if (idx >= 0) {
            m_workerIndex = idx;
            m_workerRead = first.sourceStart;
        }
        m_ready.clear();
        m_readySamples = 0;
    }
    m_rate = clamped;
    ++m_rateGeneration;
    if (m_workerIndex < m_tracks.size())
        m_workerFinishedAll = false;
    Q_ASSERT(m_rate >= 0.25 && m_rate <= 4.0);
    Q_ASSERT(m_workerIndex >= 0 && m_workerIndex <= m_tracks.size());
    Q_ASSERT(m_workerRead >= 0 && m_readySamples == 0);
    m_cond.notify_one();
}

void SpeechPlayer::setStarved(bool starved) {
    bool changed = false;
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        if (starved != m_starved) {
            m_starved = starved;
            changed = true;
        }
    }
    if (!changed)
        return;
    if (QThread::currentThread() == thread()) {
        emit starvedChanged(starved);
    } else {
        QMetaObject::invokeMethod(
            this,
            [this] {
                bool current = false;
                {
                    std::unique_lock<std::mutex> lock(m_mutex);
                    current = m_starved;
                }
                emit starvedChanged(current);
            },
            Qt::QueuedConnection);
    }
}

#include "speechplayer.moc"

#pragma once

#include <QByteArray>
#include <QVector>

// Pure leaf PCM / WAV audio utilities (zero QtMultimedia, AI, or Audio deps).
// Provides strict RIFF/WAVE validation, stereo-to-mono downmixing, PCM16/float
// conversion, and Blackman-windowed sinc anti-aliased resampling.
namespace AudioPcm {

// Rejects obvious non-PCM containers or HTTP/JSON/HTML error bodies when
// raw PCM fallback is permitted.
bool looksLikeNonPcmContainerOrText(const QByteArray &bytes);

// Extracts 16-bit little-endian mono PCM samples from a WAV payload (downmixing
// stereo to mono). When `strict` is true, requires a valid RIFF/WAVE header,
// 16-bit PCM format (audioFormat == 1 or WAVE_FORMAT_EXTENSIBLE PCM subformat),
// 1-2 channels, valid sample rate (1..384000 Hz), and a data chunk.
QByteArray pcmFromWav(const QByteArray &wav, int *sampleRate = nullptr, bool strict = false);

// Wraps 16-bit little-endian PCM bytes in a canonical 44-byte RIFF/WAVE header.
QByteArray wavFromPcm16(const QByteArray &pcm, int sampleRate, int channels = 1);

// Decodes 16-bit little-endian signed PCM bytes into normalized [-1, 1] floats.
QVector<float> pcm16ToFloat(const QByteArray &pcm);

// Encodes normalized [-1, 1] floats into 16-bit little-endian signed PCM bytes.
QByteArray floatToPcm16(const QVector<float> &samples);

// Resamples mono float audio between arbitrary positive sample rates:
// Blackman-windowed sinc low-pass anti-aliasing filter when downsampling
// (fromRate > toRate), and Catmull-Rom cubic interpolation when upsampling.
QVector<float> resample(const QVector<float> &samples, int fromRate, int toRate);

// Convenience pipeline: PCM16 -> float -> resample -> PCM16.
QByteArray resamplePcm16(const QByteArray &pcm, int fromRate, int toRate);

// Maintains 2-byte (16-bit mono PCM) sample alignment across arbitrary chunked
// TCP/HTTP reads without extra allocations on already-aligned chunks.
class PcmStreamAligner {
public:
    // Appends raw bytes and returns the largest even-byte slice ready for 16-bit PCM playback.
    QByteArray feed(const QByteArray &chunk) {
        if (chunk.isEmpty())
            return {};
        QByteArray out;
        if (m_hasCarry) {
            out.reserve(chunk.size() + 1);
            out.append(m_carry);
            out.append(chunk);
            m_hasCarry = false;
        } else {
            out = chunk;
        }
        if ((out.size() & 1) != 0) {
            m_carry = out.back();
            m_hasCarry = true;
            out.chop(1);
        }
        return out;
    }

    void reset() {
        m_hasCarry = false;
        m_carry = 0;
    }

private:
    bool m_hasCarry = false;
    char m_carry = 0;
};

}  // namespace AudioPcm

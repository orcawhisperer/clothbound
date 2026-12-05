#pragma once

// The parts of sherpa-onnx's C API (https://github.com/k2-fsa/sherpa-onnx,
// sherpa-onnx/c-api/c-api.h at v1.13.8, Apache-2.0, Copyright Xiaomi
// Corporation) that Clothbound's built-in voices use. The library itself is
// downloaded on first use and loaded at run time; these declarations must
// match its version exactly, which is checked before it's used.

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace SherpaOnnx {

constexpr const char *version = "1.13.8";

struct VitsModelConfig {
    const char *model;
    const char *lexicon;
    const char *tokens;
    const char *data_dir;
    float noise_scale;
    float noise_scale_w;
    float length_scale;
    const char *dict_dir;
};

struct MatchaModelConfig {
    const char *acoustic_model;
    const char *vocoder;
    const char *lexicon;
    const char *tokens;
    const char *data_dir;
    float noise_scale;
    float length_scale;
    const char *dict_dir;
};

struct KokoroModelConfig {
    const char *model;
    const char *voices;
    const char *tokens;
    const char *data_dir;
    float length_scale;
    const char *dict_dir;
    const char *lexicon;
    const char *lang;
};

struct KittenModelConfig {
    const char *model;
    const char *voices;
    const char *tokens;
    const char *data_dir;
    float length_scale;
};

struct ZipvoiceModelConfig {
    const char *tokens;
    const char *encoder;
    const char *decoder;
    const char *vocoder;
    const char *data_dir;
    const char *lexicon;
    float feat_scale;
    float t_shift;
    float target_rms;
    float guidance_scale;
};

struct PocketModelConfig {
    const char *lm_flow;
    const char *lm_main;
    const char *encoder;
    const char *decoder;
    const char *text_conditioner;
    const char *vocab_json;
    const char *token_scores_json;
    int32_t voice_embedding_cache_capacity;
};

struct SupertonicModelConfig {
    const char *duration_predictor;
    const char *text_encoder;
    const char *vector_estimator;
    const char *vocoder;
    const char *tts_json;
    const char *unicode_indexer;
    const char *voice_style;
};

struct OfflineTtsModelConfig {
    VitsModelConfig vits;
    int32_t num_threads;
    int32_t debug;
    const char *provider;
    MatchaModelConfig matcha;
    KokoroModelConfig kokoro;
    KittenModelConfig kitten;
    ZipvoiceModelConfig zipvoice;
    PocketModelConfig pocket;
    SupertonicModelConfig supertonic;
};

struct OfflineTtsConfig {
    OfflineTtsModelConfig model;
    const char *rule_fsts;
    int32_t max_num_sentences;
    const char *rule_fars;
    float silence_scale;
};

struct GeneratedAudio {
    const float *samples;
    int32_t n;
    int32_t sample_rate;
};

struct GenerationConfig {
    float silence_scale;
    float speed;
    int32_t sid;
    const float *reference_audio;
    int32_t reference_audio_len;
    int32_t reference_sample_rate;
    const char *reference_text;
    int32_t num_steps;
    const char *extra;
};

struct OfflineTts;

// C ABI layout guards matching sherpa-onnx/c-api/c-api.h at v1.13.8.
static_assert(std::is_standard_layout_v<VitsModelConfig> && std::is_trivially_copyable_v<VitsModelConfig>);
static_assert(std::is_standard_layout_v<MatchaModelConfig> && std::is_trivially_copyable_v<MatchaModelConfig>);
static_assert(std::is_standard_layout_v<KokoroModelConfig> && std::is_trivially_copyable_v<KokoroModelConfig>);
static_assert(std::is_standard_layout_v<KittenModelConfig> && std::is_trivially_copyable_v<KittenModelConfig>);
static_assert(std::is_standard_layout_v<ZipvoiceModelConfig> && std::is_trivially_copyable_v<ZipvoiceModelConfig>);
static_assert(std::is_standard_layout_v<PocketModelConfig> && std::is_trivially_copyable_v<PocketModelConfig>);
static_assert(std::is_standard_layout_v<SupertonicModelConfig> && std::is_trivially_copyable_v<SupertonicModelConfig>);
static_assert(std::is_standard_layout_v<OfflineTtsModelConfig> && std::is_trivially_copyable_v<OfflineTtsModelConfig>);
static_assert(std::is_standard_layout_v<OfflineTtsConfig> && std::is_trivially_copyable_v<OfflineTtsConfig>);
static_assert(std::is_standard_layout_v<GeneratedAudio> && std::is_trivially_copyable_v<GeneratedAudio>);
static_assert(std::is_standard_layout_v<GenerationConfig> && std::is_trivially_copyable_v<GenerationConfig>);

#if defined(__LP64__) || defined(_LP64)
static_assert(sizeof(VitsModelConfig) == 56);
static_assert(offsetof(VitsModelConfig, noise_scale) == 32);
static_assert(offsetof(VitsModelConfig, dict_dir) == 48);
static_assert(sizeof(MatchaModelConfig) == 56);
static_assert(sizeof(KokoroModelConfig) == 64);
static_assert(offsetof(KokoroModelConfig, dict_dir) == 40);
static_assert(sizeof(KittenModelConfig) == 40);
static_assert(sizeof(ZipvoiceModelConfig) == 64);
static_assert(sizeof(PocketModelConfig) == 64);
static_assert(offsetof(PocketModelConfig, voice_embedding_cache_capacity) == 56);
static_assert(sizeof(SupertonicModelConfig) == 56);
static_assert(sizeof(OfflineTtsModelConfig) == 416);
static_assert(offsetof(OfflineTtsModelConfig, num_threads) == 56);
static_assert(offsetof(OfflineTtsModelConfig, provider) == 64);
static_assert(offsetof(OfflineTtsModelConfig, matcha) == 72);
static_assert(offsetof(OfflineTtsModelConfig, kokoro) == 128);
static_assert(offsetof(OfflineTtsModelConfig, pocket) == 296);
static_assert(offsetof(OfflineTtsModelConfig, supertonic) == 360);
static_assert(sizeof(OfflineTtsConfig) == 448);
static_assert(offsetof(OfflineTtsConfig, rule_fsts) == 416);
static_assert(offsetof(OfflineTtsConfig, max_num_sentences) == 424);
static_assert(offsetof(OfflineTtsConfig, rule_fars) == 432);
static_assert(offsetof(OfflineTtsConfig, silence_scale) == 440);
static_assert(sizeof(GeneratedAudio) == 16);
static_assert(offsetof(GeneratedAudio, n) == 8);
static_assert(offsetof(GeneratedAudio, sample_rate) == 12);
static_assert(sizeof(GenerationConfig) == 56);
static_assert(offsetof(GenerationConfig, reference_audio) == 16);
static_assert(offsetof(GenerationConfig, reference_text) == 32);
static_assert(offsetof(GenerationConfig, num_steps) == 40);
static_assert(offsetof(GenerationConfig, extra) == 48);
#endif

extern "C" {
// Called as audio is made; returning 0 stops the generation.
using ProgressCallback = int32_t (*)(const float *samples, int32_t n, float progress, void *arg);

using CreateOfflineTts = const OfflineTts *(*)(const OfflineTtsConfig *config);
using DestroyOfflineTts = void (*)(const OfflineTts *tts);
using GenerateWithConfig = const GeneratedAudio *(*)(const OfflineTts *tts, const char *text,
                                                     const GenerationConfig *config, ProgressCallback callback,
                                                     void *arg);
using DestroyGeneratedAudio = void (*)(const GeneratedAudio *audio);
using SampleRate = int32_t (*)(const OfflineTts *tts);
using NumSpeakers = int32_t (*)(const OfflineTts *tts);
using VersionString = const char *(*)();
}  // extern "C"

}  // namespace SherpaOnnx

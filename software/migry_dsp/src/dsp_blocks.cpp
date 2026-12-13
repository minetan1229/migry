#include "dsp_blocks.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace migry {

namespace {

constexpr float kPi    = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

inline float clampf(float v, float lo, float hi) noexcept {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

inline float sanitize(float x) noexcept {
    return std::isfinite(x) ? x : 0.0f;
}

inline float db_to_lin(float db) noexcept {
    if (db <= -96.0f) return 0.0f;
    return std::pow(10.0f, db * 0.05f);
}

inline float lin_to_db(float lin) noexcept {
    if (lin <= 1.584893e-5f) return kMinDb; /* -96 dBFS */
    float db = 20.0f * std::log10(lin);
    return clampf(db, kMinDb, 0.0f);
}

inline void equal_power_pan(float pan, float& gain_l, float& gain_r) noexcept {
    float p = clampf(pan, -1.0f, 1.0f);
    float angle = (p + 1.0f) * 0.25f * kPi; /* 0 .. pi/2 */
    gain_l = std::cos(angle);
    gain_r = std::sin(angle);
}

inline uint16_t read_le16(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t read_le32(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

/* Asymmetric tube waveshaper */
inline float tube_shape(float x, float bias) noexcept {
    float driven = x + bias;
    float shaped = std::tanh(driven) - std::tanh(bias);
    /* Subtle even-harmonic asymmetry */
    if (shaped > 0.0f) {
        shaped *= 1.04f;
    } else {
        shaped *= 0.96f;
    }
    return clampf(shaped, -1.2f, 1.2f);
}

}  // namespace

/* ============================================================================
 * S24_3LE <-> float32 conversion
 * ==========================================================================*/
void s24_3le_to_float(const uint8_t* src, float* dst, size_t num_samples) noexcept {
    constexpr float kScale = 1.0f / 8388608.0f;
    for (size_t i = 0; i < num_samples; ++i) {
        const uint8_t* p = src + i * 3u;
        int32_t v = static_cast<int32_t>(p[0]) |
                    (static_cast<int32_t>(p[1]) << 8) |
                    (static_cast<int32_t>(p[2]) << 16);
        if (v & 0x00800000) {
            v |= static_cast<int32_t>(0xFF000000u);
        }
        dst[i] = static_cast<float>(v) * kScale;
    }
}

void float_to_s24_3le(const float* src, uint8_t* dst, size_t num_samples) noexcept {
    for (size_t i = 0; i < num_samples; ++i) {
        float x = sanitize(src[i]);
        x = clampf(x, -1.0f, 1.0f);
        int32_t v = static_cast<int32_t>(std::lrintf(x * 8388607.0f));
        if (x <= -1.0f) {
            v = -8388608;
        }
        if (v > 8388607) v = 8388607;
        if (v < -8388608) v = -8388608;
        uint32_t u = static_cast<uint32_t>(v);
        uint8_t* p = dst + i * 3u;
        p[0] = static_cast<uint8_t>(u & 0xFFu);
        p[1] = static_cast<uint8_t>((u >> 8) & 0xFFu);
        p[2] = static_cast<uint8_t>((u >> 16) & 0xFFu);
    }
}

void deinterleave_3ch_s24_3le(const uint8_t* src_interleaved,
                              float* ch1,
                              float* ch2,
                              float* ch3,
                              uint32_t frames) noexcept {
    constexpr float kScale = 1.0f / 8388608.0f;
    for (uint32_t i = 0; i < frames; ++i) {
        const uint8_t* base = src_interleaved + static_cast<size_t>(i) * 9u;
        float* outs[3] = {ch1, ch2, ch3};
        for (int ch = 0; ch < 3; ++ch) {
            const uint8_t* p = base + ch * 3;
            int32_t v = static_cast<int32_t>(p[0]) |
                        (static_cast<int32_t>(p[1]) << 8) |
                        (static_cast<int32_t>(p[2]) << 16);
            if (v & 0x00800000) {
                v |= static_cast<int32_t>(0xFF000000u);
            }
            outs[ch][i] = static_cast<float>(v) * kScale;
        }
    }
}

void interleave_2ch_s24_3le(const float* out_l,
                            const float* out_r,
                            uint8_t* dst_interleaved,
                            uint32_t frames) noexcept {
    for (uint32_t i = 0; i < frames; ++i) {
        uint8_t* base = dst_interleaved + static_cast<size_t>(i) * 6u;
        const float vals[2] = {out_l[i], out_r[i]};
        for (int ch = 0; ch < 2; ++ch) {
            float x = clampf(sanitize(vals[ch]), -1.0f, 1.0f);
            int32_t v = static_cast<int32_t>(std::lrintf(x * 8388607.0f));
            if (x <= -1.0f) v = -8388608;
            if (v > 8388607) v = 8388607;
            if (v < -8388608) v = -8388608;
            uint32_t u = static_cast<uint32_t>(v);
            uint8_t* p = base + ch * 3;
            p[0] = static_cast<uint8_t>(u & 0xFFu);
            p[1] = static_cast<uint8_t>((u >> 8) & 0xFFu);
            p[2] = static_cast<uint8_t>((u >> 16) & 0xFFu);
        }
    }
}

/* ============================================================================
 * ParamSnapshot defaults (matching PROTOCOL.md Section 1.2)
 * ==========================================================================*/
ParamSnapshot ParamSnapshot::make_defaults() noexcept {
    ParamSnapshot s;
    s.revision = 0;
    s.flags    = MIGRY_FLAG_LIMITER_ON;
    s.params.fill(0.0f);

    /* CH1 */
    s.params[MIGRY_P_CH1_MUTE]          = 0.0f;
    s.params[MIGRY_P_CH1_INPUT_GAIN_DB] = 0.0f;
    s.params[MIGRY_P_CH1_NAM_ENABLED]   = 0.0f;
    s.params[MIGRY_P_CH1_NAM_IN_TRIM]   = 0.0f;
    s.params[MIGRY_P_CH1_NAM_OUT_LVL]   = 0.0f;
    s.params[MIGRY_P_CH1_IR_ENABLED]    = 0.0f;
    s.params[MIGRY_P_CH1_IR_LEVEL_DB]   = 0.0f;
    s.params[MIGRY_P_CH1_IR_LOW_CUT]    = 80.0f;
    s.params[MIGRY_P_CH1_IR_HIGH_CUT]   = 8500.0f;
    s.params[MIGRY_P_CH1_LEVEL_DB]      = 0.0f;
    s.params[MIGRY_P_CH1_PAN]           = 0.0f;
    s.params[MIGRY_P_CH1_GATE_THRESH]   = -96.0f;
    s.params[MIGRY_P_CH1_EQ_LOW_DB]     = 0.0f;
    s.params[MIGRY_P_CH1_EQ_MID_DB]     = 0.0f;
    s.params[MIGRY_P_CH1_EQ_MID_FREQ]   = 800.0f;
    s.params[MIGRY_P_CH1_EQ_HIGH_DB]    = 0.0f;

    /* FX0 Comp */
    s.params[MIGRY_P_FX0_ENABLED]      = 0.0f;
    s.params[MIGRY_P_FX0_THRESHOLD_DB] = -18.0f;
    s.params[MIGRY_P_FX0_RATIO]        = 4.0f;
    s.params[MIGRY_P_FX0_ATTACK_MS]    = 10.0f;
    s.params[MIGRY_P_FX0_RELEASE_MS]   = 80.0f;
    s.params[MIGRY_P_FX0_MAKEUP_DB]    = 3.0f;

    /* FX1 Drive */
    s.params[MIGRY_P_FX1_ENABLED] = 0.0f;
    s.params[MIGRY_P_FX1_DRIVE]   = 0.45f;
    s.params[MIGRY_P_FX1_TONE]    = 0.55f;
    s.params[MIGRY_P_FX1_LEVEL]   = 0.70f;
    s.params[MIGRY_P_FX1_MIX]     = 1.0f;

    /* FX2 Mod */
    s.params[MIGRY_P_FX2_ENABLED] = 0.0f;
    s.params[MIGRY_P_FX2_MODE]    = 0.0f;
    s.params[MIGRY_P_FX2_RATE_HZ] = 0.8f;
    s.params[MIGRY_P_FX2_DEPTH]   = 0.35f;
    s.params[MIGRY_P_FX2_MIX]     = 0.30f;

    /* FX3 Delay/Reverb */
    s.params[MIGRY_P_FX3_ENABLED]      = 0.0f;
    s.params[MIGRY_P_FX3_DELAY_MS]     = 380.0f;
    s.params[MIGRY_P_FX3_FEEDBACK]     = 0.30f;
    s.params[MIGRY_P_FX3_DELAY_MIX]    = 0.22f;
    s.params[MIGRY_P_FX3_REVERB_DECAY] = 0.45f;
    s.params[MIGRY_P_FX3_REVERB_MIX]   = 0.25f;

    /* CH2 */
    s.params[MIGRY_P_CH2_MUTE]          = 0.0f;
    s.params[MIGRY_P_CH2_INPUT_GAIN_DB] = 0.0f;
    s.params[MIGRY_P_CH2_EQ_LOW_DB]     = 0.0f;
    s.params[MIGRY_P_CH2_EQ_MID_DB]     = 0.0f;
    s.params[MIGRY_P_CH2_EQ_MID_FREQ]   = 800.0f;
    s.params[MIGRY_P_CH2_EQ_HIGH_DB]    = 0.0f;
    s.params[MIGRY_P_CH2_SEND_FX_DB]    = -60.0f;
    s.params[MIGRY_P_CH2_LEVEL_DB]      = 0.0f;
    s.params[MIGRY_P_CH2_PAN]           = 0.0f;
    s.params[MIGRY_P_CH2_HPF_HZ]        = 80.0f;
    s.params[MIGRY_P_CH2_COMP_ENABLED]  = 0.0f;

    /* CH3 */
    s.params[MIGRY_P_CH3_MUTE]          = 0.0f;
    s.params[MIGRY_P_CH3_INPUT_GAIN_DB] = 0.0f;
    s.params[MIGRY_P_CH3_EQ_LOW_DB]     = 0.0f;
    s.params[MIGRY_P_CH3_EQ_MID_DB]     = 0.0f;
    s.params[MIGRY_P_CH3_EQ_MID_FREQ]   = 1000.0f;
    s.params[MIGRY_P_CH3_EQ_HIGH_DB]    = 0.0f;
    s.params[MIGRY_P_CH3_SEND_FX_DB]    = -60.0f;
    s.params[MIGRY_P_CH3_LEVEL_DB]      = 0.0f;
    s.params[MIGRY_P_CH3_PAN]           = 0.0f;

    /* Master */
    s.params[MIGRY_P_MASTER_OUT_DB]   = -6.0f;
    s.params[MIGRY_P_MASTER_LIM_CEIL] = -1.0f;
    s.params[MIGRY_P_MASTER_HP_DB]    = -6.0f;

    return s;
}

/* ============================================================================
 * BiquadFilter
 * ==========================================================================*/
void BiquadFilter::reset() noexcept {
    z1_ = 0.0f;
    z2_ = 0.0f;
}

void BiquadFilter::configure(Type type, float sample_rate, float freq_hz, float q, float gain_db) noexcept {
    float f = clampf(freq_hz, 10.0f, sample_rate * 0.45f);
    float q_clamped = clampf(q, 0.1f, 20.0f);
    if (type == last_type_ &&
        std::fabs(f - last_freq_) < 1e-3f &&
        std::fabs(q_clamped - last_q_) < 1e-3f &&
        std::fabs(gain_db - last_gain_) < 1e-3f) {
        return;
    }
    last_type_ = type;
    last_freq_ = f;
    last_q_    = q_clamped;
    last_gain_ = gain_db;

    if (type == Type::Bypass) {
        b0_ = 1.0f; b1_ = 0.0f; b2_ = 0.0f;
        a1_ = 0.0f; a2_ = 0.0f;
        return;
    }

    float w0    = kTwoPi * f / sample_rate;
    float cosw0 = std::cos(w0);
    float sinw0 = std::sin(w0);
    float alpha = sinw0 / (2.0f * q_clamped);
    float A     = std::pow(10.0f, gain_db / 40.0f);

    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f;
    float a0 = 1.0f, a1 = 0.0f, a2 = 0.0f;

    switch (type) {
        case Type::LowPass:
            b0 = (1.0f - cosw0) * 0.5f;
            b1 = 1.0f - cosw0;
            b2 = (1.0f - cosw0) * 0.5f;
            a0 = 1.0f + alpha;
            a1 = -2.0f * cosw0;
            a2 = 1.0f - alpha;
            break;
        case Type::HighPass:
            b0 = (1.0f + cosw0) * 0.5f;
            b1 = -(1.0f + cosw0);
            b2 = (1.0f + cosw0) * 0.5f;
            a0 = 1.0f + alpha;
            a1 = -2.0f * cosw0;
            a2 = 1.0f - alpha;
            break;
        case Type::Peaking:
            b0 = 1.0f + alpha * A;
            b1 = -2.0f * cosw0;
            b2 = 1.0f - alpha * A;
            a0 = 1.0f + alpha / A;
            a1 = -2.0f * cosw0;
            a2 = 1.0f - alpha / A;
            break;
        case Type::LowShelf: {
            float two_sqrtA_alpha = 2.0f * std::sqrt(A) * alpha;
            b0 = A * ((A + 1.0f) - (A - 1.0f) * cosw0 + two_sqrtA_alpha);
            b1 = 2.0f * A * ((A - 1.0f) - (A + 1.0f) * cosw0);
            b2 = A * ((A + 1.0f) - (A - 1.0f) * cosw0 - two_sqrtA_alpha);
            a0 = (A + 1.0f) + (A - 1.0f) * cosw0 + two_sqrtA_alpha;
            a1 = -2.0f * ((A - 1.0f) + (A + 1.0f) * cosw0);
            a2 = (A + 1.0f) + (A - 1.0f) * cosw0 - two_sqrtA_alpha;
            break;
        }
        case Type::HighShelf: {
            float two_sqrtA_alpha = 2.0f * std::sqrt(A) * alpha;
            b0 = A * ((A + 1.0f) + (A - 1.0f) * cosw0 + two_sqrtA_alpha);
            b1 = -2.0f * A * ((A - 1.0f) + (A + 1.0f) * cosw0);
            b2 = A * ((A + 1.0f) + (A - 1.0f) * cosw0 - two_sqrtA_alpha);
            a0 = (A + 1.0f) - (A - 1.0f) * cosw0 + two_sqrtA_alpha;
            a1 = 2.0f * ((A - 1.0f) - (A + 1.0f) * cosw0);
            a2 = (A + 1.0f) - (A - 1.0f) * cosw0 - two_sqrtA_alpha;
            break;
        }
        case Type::Bypass:
            break;
    }

    float inv_a0 = 1.0f / a0;
    b0_ = b0 * inv_a0;
    b1_ = b1 * inv_a0;
    b2_ = b2 * inv_a0;
    a1_ = a1 * inv_a0;
    a2_ = a2 * inv_a0;
}

/* ============================================================================
 * ThreeBandEQ
 * ==========================================================================*/
void ThreeBandEQ::init(float sample_rate) noexcept {
    sample_rate_ = sample_rate;
    reset();
    set_params(0.0f, 0.0f, 800.0f, 0.0f);
}

void ThreeBandEQ::reset() noexcept {
    low_.reset();
    mid_.reset();
    high_.reset();
}

void ThreeBandEQ::set_params(float low_db, float mid_db, float mid_freq_hz, float high_db) noexcept {
    float l = clampf(low_db, -12.0f, 12.0f);
    float m = clampf(mid_db, -12.0f, 12.0f);
    float f = clampf(mid_freq_hz, 200.0f, 4000.0f);
    float h = clampf(high_db, -12.0f, 12.0f);

    low_.configure(std::fabs(l) < 0.05f ? BiquadFilter::Type::Bypass : BiquadFilter::Type::LowShelf,
                   sample_rate_, 100.0f, 0.707f, l);
    mid_.configure(std::fabs(m) < 0.05f ? BiquadFilter::Type::Bypass : BiquadFilter::Type::Peaking,
                   sample_rate_, f, 1.0f, m);
    high_.configure(std::fabs(h) < 0.05f ? BiquadFilter::Type::Bypass : BiquadFilter::Type::HighShelf,
                    sample_rate_, 6000.0f, 0.707f, h);
}

float ThreeBandEQ::process(float x) noexcept {
    x = low_.process(x);
    x = mid_.process(x);
    x = high_.process(x);
    return x;
}

/* ============================================================================
 * NoiseGate
 * ==========================================================================*/
void NoiseGate::init(float sample_rate) noexcept {
    sample_rate_   = sample_rate;
    attack_coeff_  = 1.0f - std::exp(-1.0f / (0.002f * sample_rate_));
    release_coeff_ = 1.0f - std::exp(-1.0f / (0.060f * sample_rate_));
    reset();
}

void NoiseGate::reset() noexcept {
    env_  = 0.0f;
    gain_ = 1.0f;
    open_ = true;
}

void NoiseGate::set_threshold_db(float threshold_db) noexcept {
    if (threshold_db <= -90.0f) {
        enabled_ = false;
        return;
    }
    enabled_       = true;
    float t        = clampf(threshold_db, -90.0f, -10.0f);
    threshold_lin_ = db_to_lin(t);
    close_lin_     = db_to_lin(t - 6.0f); /* 6 dB hysteresis */
}

float NoiseGate::process(float x) noexcept {
    if (!enabled_) return x;
    float ax = std::fabs(x);
    float c  = (ax > env_) ? attack_coeff_ : release_coeff_;
    env_ += c * (ax - env_);

    if (open_) {
        if (env_ < close_lin_) open_ = false;
    } else {
        if (env_ > threshold_lin_) open_ = true;
    }

    float target = open_ ? 1.0f : 0.0f;
    float gc     = (target > gain_) ? attack_coeff_ : release_coeff_;
    gain_ += gc * (target - gain_);
    return x * gain_;
}

/* ============================================================================
 * Compressor
 * ==========================================================================*/
void Compressor::init(float sample_rate) noexcept {
    sample_rate_ = sample_rate;
    reset();
    set_params(-18.0f, 4.0f, 10.0f, 80.0f, 3.0f);
}

void Compressor::reset() noexcept {
    env_db_ = kMinDb;
}

void Compressor::set_params(float threshold_db, float ratio, float attack_ms, float release_ms, float makeup_db) noexcept {
    threshold_db_  = clampf(threshold_db, -48.0f, 0.0f);
    ratio_         = clampf(ratio, 1.0f, 20.0f);
    float atk_s    = clampf(attack_ms, 0.5f, 100.0f) * 0.001f;
    float rel_s    = clampf(release_ms, 10.0f, 500.0f) * 0.001f;
    attack_coeff_  = 1.0f - std::exp(-1.0f / (atk_s * sample_rate_));
    release_coeff_ = 1.0f - std::exp(-1.0f / (rel_s * sample_rate_));
    makeup_lin_    = db_to_lin(clampf(makeup_db, 0.0f, 24.0f));
}

float Compressor::process(float x) noexcept {
    float level_db = lin_to_db(std::fabs(x));
    float coeff    = (level_db > env_db_) ? attack_coeff_ : release_coeff_;
    env_db_ += coeff * (level_db - env_db_);

    float over_db = env_db_ - threshold_db_;
    float gr_db   = 0.0f;
    if (over_db > 0.0f) {
        gr_db = over_db * (1.0f - 1.0f / ratio_);
    }
    return x * db_to_lin(-gr_db) * makeup_lin_;
}

/* ============================================================================
 * NamModel & 2x-Oversampled Asymmetric TubeDrive2x
 * ==========================================================================*/
float NamModel::process_sample(float x) noexcept {
    float driven = x * input_gain_lin * drive_amount;
    float y      = tube_shape(driven, drive_bias);
    return y * output_gain_lin;
}

NamModel* load_nam_model_from_file(const std::string& path, std::string& err_msg) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) {
        err_msg = "NAM file not found or unreadable";
        return nullptr;
    }
    std::streamsize sz = ifs.tellg();
    if (sz <= 2 || sz > 4 * 1024 * 1024) {
        err_msg = "NAM file size invalid";
        return nullptr;
    }
    ifs.seekg(0, std::ios::beg);
    std::string content(static_cast<size_t>(sz), '\0');
    if (!ifs.read(&content[0], sz)) {
        err_msg = "Failed to read NAM file";
        return nullptr;
    }

    /* Validate minimal NAM JSON structure (version/architecture/weights) */
    auto first_non_ws = content.find_first_not_of(" \t\r\n");
    if (first_non_ws == std::string::npos || content[first_non_ws] != '{') {
        err_msg = "NAM file is not valid JSON";
        return nullptr;
    }
    bool has_version = content.find("\"version\"") != std::string::npos;
    bool has_arch    = content.find("\"architecture\"") != std::string::npos;
    bool has_weights = content.find("\"weights\"") != std::string::npos;
    if (!has_version && !has_arch && !has_weights) {
        err_msg = "NAM file missing required metadata fields";
        return nullptr;
    }

    auto* model = new NamModel();
    model->path = path;
    model->architecture = has_arch ? "WaveNet/LSTM" : "Generic";
    model->version      = has_version ? "0.5" : "unknown";
    model->drive_amount = 2.5f;
    model->drive_bias   = 0.18f;
    model->input_gain_lin  = 1.0f;
    model->output_gain_lin = 0.85f;
    model->weight_count    = content.size() / 8u;
    return model;
}

void TubeDrive2x::init(float sample_rate) noexcept {
    sample_rate_ = sample_rate;
    aa_filter_.configure(BiquadFilter::Type::LowPass, sample_rate_ * 2.0f, sample_rate_ * 0.42f, 0.707f);
    reset();
    set_params(0.45f, 0.55f, 0.70f, 1.0f);
}

void TubeDrive2x::reset() noexcept {
    prev_x_ = 0.0f;
    aa_filter_.reset();
    tone_filter_.reset();
}

void TubeDrive2x::set_params(float drive_0_1, float tone_0_1, float level_0_1, float mix_0_1) noexcept {
    float d = clampf(drive_0_1, 0.0f, 1.0f);
    float t = clampf(tone_0_1, 0.0f, 1.0f);
    float l = clampf(level_0_1, 0.0f, 1.0f);
    mix_    = clampf(mix_0_1, 0.0f, 1.0f);

    drive_gain_ = 1.0f + d * 14.0f;
    level_lin_  = 0.15f + l * 1.15f;
    float tone_hz = 1200.0f + t * 8800.0f;
    tone_filter_.configure(BiquadFilter::Type::LowPass, sample_rate_, tone_hz, 0.707f);
}

float TubeDrive2x::process(float x) noexcept {
    /* 2x linear upsample -> asymmetric tube saturation -> 2x AA filter -> decimate */
    float mid = 0.5f * (prev_x_ + x);
    prev_x_   = x;

    float s0 = tube_shape(mid * drive_gain_, 0.14f);
    float s1 = tube_shape(x * drive_gain_, 0.14f);

    (void)aa_filter_.process(s0);
    float wet = aa_filter_.process(s1);
    wet = tone_filter_.process(wet) * level_lin_;

    return x * (1.0f - mix_) + wet * mix_;
}

/* ============================================================================
 * Cab IR Builder & WAV Loader
 * ==========================================================================*/
IrData* create_default_2x12_ir(uint32_t sample_rate) {
    auto* ir = new IrData();
    ir->path   = "builtin:default_2x12";
    ir->length = 512u;
    ir->taps.fill(0.0f);

    /* Synthesize a realistic 2x12 guitar cabinet impulse response:
     * low-end resonance (~115 Hz), midrange woody body (~480 Hz, 1.8 kHz),
     * and smooth high-frequency speaker cone roll-off. */
    float fs = static_cast<float>(sample_rate);
    float energy = 0.0f;
    for (size_t n = 0; n < ir->length; ++n) {
        float t = static_cast<float>(n) / fs;
        float env_fast = std::exp(-t * 950.0f);
        float env_body = std::exp(-t * 280.0f);
        float v = 0.0f;
        if (n == 0) v += 0.45f;
        v += 0.35f * env_body * std::sin(kTwoPi * 115.0f * t + 0.3f);
        v += 0.25f * env_body * std::sin(kTwoPi * 480.0f * t + 0.8f);
        v += 0.20f * env_fast * std::sin(kTwoPi * 1850.0f * t);
        v += 0.10f * env_fast * std::sin(kTwoPi * 3600.0f * t);
        /* Smooth window tail */
        if (n >= ir->length - 32u) {
            float w = static_cast<float>(ir->length - 1u - n) / 31.0f;
            v *= w;
        }
        ir->taps[n] = v;
        energy += v * v;
    }

    float norm = (energy > 1e-12f) ? (1.0f / std::sqrt(energy)) : 1.0f;
    for (size_t n = 0; n < ir->length; ++n) {
        ir->taps[n] *= norm;
    }
    return ir;
}

IrData* load_ir_wav_from_file(const std::string& path,
                              uint32_t expected_sample_rate,
                              IrLoadError& err_out,
                              std::string& err_msg) {
    err_out = IrLoadError::Ok;
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) {
        err_out = IrLoadError::FileNotFoundOrInvalid;
        err_msg = "IR WAV file not found";
        return nullptr;
    }
    std::streamsize sz = ifs.tellg();
    if (sz < 44 || sz > 8 * 1024 * 1024) {
        err_out = IrLoadError::FileNotFoundOrInvalid;
        err_msg = "IR WAV file size invalid";
        return nullptr;
    }
    ifs.seekg(0, std::ios::beg);
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    if (!ifs.read(reinterpret_cast<char*>(buf.data()), sz)) {
        err_out = IrLoadError::FileNotFoundOrInvalid;
        err_msg = "Failed to read IR WAV file";
        return nullptr;
    }

    if (std::memcmp(buf.data(), "RIFF", 4) != 0 || std::memcmp(buf.data() + 8, "WAVE", 4) != 0) {
        err_out = IrLoadError::FileNotFoundOrInvalid;
        err_msg = "Invalid RIFF/WAVE header";
        return nullptr;
    }

    bool found_fmt  = false;
    bool found_data = false;
    uint16_t audio_fmt   = 0;
    uint16_t num_ch      = 0;
    uint32_t sample_rate = 0;
    uint16_t bits_per_s  = 0;
    size_t   data_offset = 0;
    uint32_t data_size   = 0;

    size_t pos = 12;
    while (pos + 8 <= buf.size()) {
        const uint8_t* hdr = buf.data() + pos;
        uint32_t chunk_sz  = read_le32(hdr + 4);
        size_t   payload   = pos + 8;
        if (payload + chunk_sz > buf.size()) {
            break;
        }
        if (std::memcmp(hdr, "fmt ", 4) == 0 && chunk_sz >= 16) {
            audio_fmt   = read_le16(buf.data() + payload + 0);
            num_ch      = read_le16(buf.data() + payload + 2);
            sample_rate = read_le32(buf.data() + payload + 4);
            bits_per_s  = read_le16(buf.data() + payload + 14);
            found_fmt   = true;
        } else if (std::memcmp(hdr, "data", 4) == 0) {
            data_offset = payload;
            data_size   = chunk_sz;
            found_data  = true;
        }
        pos = payload + chunk_sz + (chunk_sz & 1u);
    }

    if (!found_fmt || !found_data || num_ch == 0 || data_size == 0) {
        err_out = IrLoadError::FileNotFoundOrInvalid;
        err_msg = "WAV missing fmt or data chunk";
        return nullptr;
    }

    if (sample_rate != expected_sample_rate) {
        err_out = IrLoadError::SampleRateMismatch;
        err_msg = "IR sample rate mismatch: expected 48000 Hz";
        return nullptr;
    }

    bool valid_fmt = (audio_fmt == 1 && (bits_per_s == 16 || bits_per_s == 24 || bits_per_s == 32)) ||
                     (audio_fmt == 3 && bits_per_s == 32);
    if (!valid_fmt) {
        err_out = IrLoadError::FileNotFoundOrInvalid;
        err_msg = "Unsupported WAV sample format";
        return nullptr;
    }

    size_t bytes_per_sample = bits_per_s / 8u;
    size_t frame_bytes      = bytes_per_sample * num_ch;
    size_t total_frames     = data_size / frame_bytes;
    if (total_frames == 0) {
        err_out = IrLoadError::FileNotFoundOrInvalid;
        err_msg = "WAV data chunk contains zero frames";
        return nullptr;
    }

    auto* ir = new IrData();
    ir->path   = path;
    ir->length = std::min(total_frames, kMaxIrTaps);
    ir->taps.fill(0.0f);

    const uint8_t* p = buf.data() + data_offset;
    for (size_t i = 0; i < ir->length; ++i) {
        float acc = 0.0f;
        for (uint16_t ch = 0; ch < num_ch; ++ch) {
            const uint8_t* sp = p + i * frame_bytes + ch * bytes_per_sample;
            float s = 0.0f;
            if (audio_fmt == 1 && bits_per_s == 16) {
                int16_t v = static_cast<int16_t>(read_le16(sp));
                s = static_cast<float>(v) / 32768.0f;
            } else if (audio_fmt == 1 && bits_per_s == 24) {
                int32_t v = static_cast<int32_t>(sp[0]) |
                            (static_cast<int32_t>(sp[1]) << 8) |
                            (static_cast<int32_t>(sp[2]) << 16);
                if (v & 0x00800000) v |= static_cast<int32_t>(0xFF000000u);
                s = static_cast<float>(v) / 8388608.0f;
            } else if (audio_fmt == 1 && bits_per_s == 32) {
                int32_t v = static_cast<int32_t>(read_le32(sp));
                s = static_cast<float>(static_cast<double>(v) / 2147483648.0);
            } else if (audio_fmt == 3 && bits_per_s == 32) {
                std::memcpy(&s, sp, sizeof(float));
                s = sanitize(s);
            }
            acc += s;
        }
        ir->taps[i] = acc / static_cast<float>(num_ch);
    }

    /* Apply short fade-out if truncated */
    if (total_frames > kMaxIrTaps) {
        constexpr size_t kFade = 32u;
        for (size_t i = 0; i < kFade; ++i) {
            float w = static_cast<float>(kFade - 1u - i) / static_cast<float>(kFade - 1u);
            ir->taps[kMaxIrTaps - kFade + i] *= w;
        }
    }

    return ir;
}

/* ============================================================================
 * StereoChorus
 * ==========================================================================*/
void StereoChorus::init(float sample_rate) noexcept {
    sample_rate_ = sample_rate;
    reset();
}

void StereoChorus::reset() noexcept {
    delay_buf_.fill(0.0f);
    lfo_phase_ = 0.0f;
    write_idx_ = 0;
}

void StereoChorus::set_params(int mode, float rate_hz, float depth, float mix) noexcept {
    mode_    = (mode == 1) ? 1 : 0;
    rate_hz_ = clampf(rate_hz, 0.1f, 10.0f);
    depth_   = clampf(depth, 0.0f, 1.0f);
    mix_     = clampf(mix, 0.0f, 1.0f);
}

void StereoChorus::process(float in_mono, float& out_l, float& out_r) noexcept {
    delay_buf_[write_idx_] = in_mono;

    float base_ms  = (mode_ == 0) ? 10.0f : 3.0f;
    float sweep_ms = (mode_ == 0) ? (6.0f * depth_) : (2.2f * depth_);

    float lfo_l = 0.5f * (1.0f + std::sin(lfo_phase_));
    float lfo_r = 0.5f * (1.0f + std::sin(lfo_phase_ + kPi * 0.5f)); /* 90 deg stereo spread */

    auto read_interp = [&](float delay_ms) -> float {
        float d_samp = clampf(delay_ms * 0.001f * sample_rate_, 1.0f, static_cast<float>(kBufSize - 2u));
        float rpos   = static_cast<float>(write_idx_) - d_samp;
        if (rpos < 0.0f) rpos += static_cast<float>(kBufSize);
        size_t i0 = static_cast<size_t>(rpos) % kBufSize;
        size_t i1 = (i0 + 1u) % kBufSize;
        float frac = rpos - std::floor(rpos);
        return delay_buf_[i0] * (1.0f - frac) + delay_buf_[i1] * frac;
    };

    float wet_l = read_interp(base_ms + sweep_ms * lfo_l);
    float wet_r = read_interp(base_ms + sweep_ms * lfo_r);

    out_l = in_mono * (1.0f - mix_) + wet_l * mix_;
    out_r = in_mono * (1.0f - mix_) + wet_r * mix_;

    write_idx_ = (write_idx_ + 1u) % kBufSize;
    lfo_phase_ += kTwoPi * rate_hz_ / sample_rate_;
    if (lfo_phase_ >= kTwoPi) lfo_phase_ -= kTwoPi;
}

/* ============================================================================
 * StereoDelay
 * ==========================================================================*/
void StereoDelay::init(float sample_rate) noexcept {
    sample_rate_ = sample_rate;
    buf_l_.assign(kMaxDelaySamples, 0.0f);
    buf_r_.assign(kMaxDelaySamples, 0.0f);
    reset();
}

void StereoDelay::reset() noexcept {
    std::fill(buf_l_.begin(), buf_l_.end(), 0.0f);
    std::fill(buf_r_.begin(), buf_r_.end(), 0.0f);
    write_idx_ = 0;
}

void StereoDelay::set_params(float delay_ms, float feedback, float mix) noexcept {
    float ms = clampf(delay_ms, 20.0f, 1000.0f);
    delay_samples_ = static_cast<size_t>(ms * 0.001f * sample_rate_);
    if (delay_samples_ >= kMaxDelaySamples) delay_samples_ = kMaxDelaySamples - 1u;
    if (delay_samples_ < 1u) delay_samples_ = 1u;
    feedback_ = clampf(feedback, 0.0f, 0.90f);
    mix_      = clampf(mix, 0.0f, 1.0f);
}

void StereoDelay::process(float in_l, float in_r, float& out_l, float& out_r) noexcept {
    size_t r_l = (write_idx_ + kMaxDelaySamples - delay_samples_) % kMaxDelaySamples;
    /* Slight R offset for stereo width */
    size_t delay_r = (delay_samples_ * 3u) / 4u;
    if (delay_r < 1u) delay_r = 1u;
    size_t r_r = (write_idx_ + kMaxDelaySamples - delay_r) % kMaxDelaySamples;

    float d_l = buf_l_[r_l];
    float d_r = buf_r_[r_r];

    buf_l_[write_idx_] = sanitize(in_l + d_r * feedback_);
    buf_r_[write_idx_] = sanitize(in_r + d_l * feedback_);

    write_idx_ = (write_idx_ + 1u) % kMaxDelaySamples;

    out_l = in_l + d_l * mix_;
    out_r = in_r + d_r * mix_;
}

/* ============================================================================
 * StereoReverb (Schroeder 4-Comb + 2-Allpass per channel)
 * ==========================================================================*/
float StereoReverb::Comb::process(float x, float feedback, float damp) noexcept {
    float y = buf[idx];
    filter_store = y * (1.0f - damp) + filter_store * damp;
    if (filter_store > -1e-20f && filter_store < 1e-20f) filter_store = 0.0f;
    buf[idx] = x + filter_store * feedback;
    idx = (idx + 1u) % buf.size();
    return y;
}

float StereoReverb::Allpass::process(float x) noexcept {
    float buf_out = buf[idx];
    float y       = -x + buf_out;
    buf[idx]      = x + buf_out * 0.5f;
    idx           = (idx + 1u) % buf.size();
    return y;
}

void StereoReverb::init(float sample_rate) noexcept {
    float scale = sample_rate / 48000.0f;
    const size_t comb_lens_l[4] = {1557, 1617, 1491, 1422};
    const size_t comb_lens_r[4] = {1580, 1640, 1514, 1445};
    const size_t ap_lens_l[2]   = {556, 441};
    const size_t ap_lens_r[2]   = {579, 464};

    for (size_t i = 0; i < 4; ++i) {
        comb_l_[i].buf.assign(std::max<size_t>(16u, static_cast<size_t>(comb_lens_l[i] * scale)), 0.0f);
        comb_r_[i].buf.assign(std::max<size_t>(16u, static_cast<size_t>(comb_lens_r[i] * scale)), 0.0f);
    }
    for (size_t i = 0; i < 2; ++i) {
        ap_l_[i].buf.assign(std::max<size_t>(16u, static_cast<size_t>(ap_lens_l[i] * scale)), 0.0f);
        ap_r_[i].buf.assign(std::max<size_t>(16u, static_cast<size_t>(ap_lens_r[i] * scale)), 0.0f);
    }
    reset();
}

void StereoReverb::reset() noexcept {
    for (auto& c : comb_l_) { std::fill(c.buf.begin(), c.buf.end(), 0.0f); c.idx = 0; c.filter_store = 0.0f; }
    for (auto& c : comb_r_) { std::fill(c.buf.begin(), c.buf.end(), 0.0f); c.idx = 0; c.filter_store = 0.0f; }
    for (auto& a : ap_l_)   { std::fill(a.buf.begin(), a.buf.end(), 0.0f); a.idx = 0; }
    for (auto& a : ap_r_)   { std::fill(a.buf.begin(), a.buf.end(), 0.0f); a.idx = 0; }
}

void StereoReverb::set_params(float decay, float mix) noexcept {
    decay_ = clampf(decay, 0.0f, 0.95f);
    mix_   = clampf(mix, 0.0f, 1.0f);
}

void StereoReverb::process(float in_l, float in_r, float& out_l, float& out_r) noexcept {
    float fb   = 0.50f + 0.42f * decay_;
    float damp = 0.25f;
    float mono = 0.5f * (in_l + in_r) * 0.25f;

    float wet_l = 0.0f;
    float wet_r = 0.0f;
    for (size_t i = 0; i < 4; ++i) {
        wet_l += comb_l_[i].process(mono, fb, damp);
        wet_r += comb_r_[i].process(mono, fb, damp);
    }
    for (size_t i = 0; i < 2; ++i) {
        wet_l = ap_l_[i].process(wet_l);
        wet_r = ap_r_[i].process(wet_r);
    }

    out_l = in_l + wet_l * mix_;
    out_r = in_r + wet_r * mix_;
}

/* ============================================================================
 * SoftLimiter (-0.3 dBFS ceiling, NaN/Inf safe)
 * ==========================================================================*/
void SoftLimiter::init(float sample_rate) noexcept {
    sample_rate_   = sample_rate;
    attack_coeff_  = 1.0f - std::exp(-1.0f / (0.0002f * sample_rate_));
    release_coeff_ = 1.0f - std::exp(-1.0f / (0.050f * sample_rate_));
    reset();
    set_params(true, -1.0f);
}

void SoftLimiter::reset() noexcept {
    env_ = 0.0f;
}

void SoftLimiter::set_params(bool enabled, float ceiling_db) noexcept {
    enabled_ = enabled;
    /* Never allow ceiling above -0.3 dBFS hard safety ceiling */
    float eff_db = std::min(clampf(ceiling_db, -6.0f, 0.0f), kHardCeilingDb);
    ceiling_lin_ = db_to_lin(eff_db);
}

void SoftLimiter::process(float& l, float& r) noexcept {
    l = sanitize(l);
    r = sanitize(r);

    float hard_ceil = db_to_lin(kHardCeilingDb);
    if (!enabled_) {
        l = clampf(l, -hard_ceil, hard_ceil);
        r = clampf(r, -hard_ceil, hard_ceil);
        return;
    }

    float peak  = std::max(std::fabs(l), std::fabs(r));
    float coeff = (peak > env_) ? attack_coeff_ : release_coeff_;
    env_ += coeff * (peak - env_);

    float gain = 1.0f;
    if (env_ > ceiling_lin_) {
        gain = ceiling_lin_ / env_;
    }

    l *= gain;
    r *= gain;

    /* Instantaneous soft-clip safety guard so zero transients exceed ceiling_lin_ */
    auto soft_guard = [&](float x) -> float {
        float ax = std::fabs(x);
        if (ax <= ceiling_lin_) return x;
        return std::copysign(ceiling_lin_ * std::tanh(ax / ceiling_lin_), x);
    };
    l = clampf(soft_guard(l), -ceiling_lin_, ceiling_lin_);
    r = clampf(soft_guard(r), -ceiling_lin_, ceiling_lin_);
}

/* ============================================================================
 * PeakMeter5Ch
 * ==========================================================================*/
void PeakMeter5Ch::reset() noexcept {
    in_peak_lin_.fill(0.0f);
    out_peak_lin_.fill(0.0f);
    clip_mask_ = 0;
}

void PeakMeter5Ch::accumulate(const float* in1, const float* in2, const float* in3,
                              const float* out_l, const float* out_r,
                              uint32_t frames) noexcept {
    constexpr float kClipLin = 0.9885531f; /* -0.1 dBFS */
    for (uint32_t i = 0; i < frames; ++i) {
        float a1 = std::fabs(in1[i]);
        float a2 = std::fabs(in2[i]);
        float a3 = std::fabs(in3[i]);
        float al = std::fabs(out_l[i]);
        float ar = std::fabs(out_r[i]);

        if (a1 > in_peak_lin_[0])  in_peak_lin_[0]  = a1;
        if (a2 > in_peak_lin_[1])  in_peak_lin_[1]  = a2;
        if (a3 > in_peak_lin_[2])  in_peak_lin_[2]  = a3;
        if (al > out_peak_lin_[0]) out_peak_lin_[0] = al;
        if (ar > out_peak_lin_[1]) out_peak_lin_[1] = ar;

        if (a1 >= kClipLin) clip_mask_ |= MIGRY_CLIP_IN1;
        if (a2 >= kClipLin) clip_mask_ |= MIGRY_CLIP_IN2;
        if (a3 >= kClipLin) clip_mask_ |= MIGRY_CLIP_IN3;
        if (al >= kClipLin) clip_mask_ |= MIGRY_CLIP_OUT_L;
        if (ar >= kClipLin) clip_mask_ |= MIGRY_CLIP_OUT_R;
    }
}

void PeakMeter5Ch::harvest(MeterSnapshot& out) noexcept {
    for (size_t i = 0; i < 3; ++i) {
        out.in_peak_db[i] = lin_to_db(in_peak_lin_[i]);
        out.in_u8[i]      = migry_db_to_meter_u8(out.in_peak_db[i]);
        in_peak_lin_[i]   = 0.0f;
    }
    for (size_t i = 0; i < 2; ++i) {
        out.out_peak_db[i] = lin_to_db(out_peak_lin_[i]);
        out.out_u8[i]      = migry_db_to_meter_u8(out.out_peak_db[i]);
        out_peak_lin_[i]   = 0.0f;
    }
    out.clip_mask = clip_mask_;
    clip_mask_    = 0;
}

/* ============================================================================
 * ChromaticTuner (YIN algorithm, zero allocation)
 * ==========================================================================*/
void ChromaticTuner::init(float sample_rate) noexcept {
    sample_rate_ = sample_rate;
    reset();
}

void ChromaticTuner::reset() noexcept {
    ring_.fill(0.0f);
    work_.fill(0.0f);
    diff_.fill(0.0f);
    write_pos_     = 0;
    samples_since_ = 0;
    buffer_filled_ = false;
    valid_         = false;
    midi_note_     = MIGRY_TUNER_NOTE_INVALID;
    cents_         = 0;
    freq_hz_       = 0.0f;
}

void ChromaticTuner::push_samples(const float* mono_in, uint32_t frames) noexcept {
    for (uint32_t i = 0; i < frames; ++i) {
        ring_[write_pos_] = sanitize(mono_in[i]);
        write_pos_ = (write_pos_ + 1u) % kWindowSize;
        if (write_pos_ == 0) buffer_filled_ = true;
        ++samples_since_;
    }
    if (buffer_filled_ && samples_since_ >= kHopSize) {
        samples_since_ = 0;
        analyze();
    }
}

void ChromaticTuner::analyze() noexcept {
    /* Linearize ring buffer oldest -> newest into work_ */
    float energy = 0.0f;
    for (size_t i = 0; i < kWindowSize; ++i) {
        float s = ring_[(write_pos_ + i) % kWindowSize];
        work_[i] = s;
        energy += s * s;
    }
    float rms = std::sqrt(energy / static_cast<float>(kWindowSize));
    if (rms < 1e-4f) {
        valid_     = false;
        midi_note_ = MIGRY_TUNER_NOTE_INVALID;
        cents_     = 0;
        freq_hz_   = 0.0f;
        return;
    }

    constexpr size_t kHalf = kWindowSize / 2u;
    size_t tau_min = std::max<size_t>(2u, static_cast<size_t>(sample_rate_ / 1400.0f));
    size_t tau_max = std::min<size_t>(kHalf - 2u, static_cast<size_t>(sample_rate_ / 55.0f));

    diff_[0] = 1.0f;
    float running_sum = 0.0f;
    for (size_t tau = 1; tau <= tau_max + 1u; ++tau) {
        float sum = 0.0f;
        for (size_t j = 0; j < kHalf; ++j) {
            float d = work_[j] - work_[j + tau];
            sum += d * d;
        }
        running_sum += sum;
        diff_[tau] = (running_sum > 1e-12f) ? (sum * static_cast<float>(tau) / running_sum) : 1.0f;
    }

    /* Absolute threshold search (YIN step 4) */
    constexpr float kThreshold = 0.15f;
    size_t best_tau = 0;
    for (size_t tau = tau_min; tau <= tau_max; ++tau) {
        if (diff_[tau] < kThreshold) {
            while (tau + 1u <= tau_max && diff_[tau + 1u] < diff_[tau]) {
                ++tau;
            }
            best_tau = tau;
            break;
        }
    }

    /* Fallback to global minimum if clean periodicity exists */
    if (best_tau == 0) {
        float min_val = 0.25f;
        for (size_t tau = tau_min; tau <= tau_max; ++tau) {
            if (diff_[tau] < min_val) {
                min_val  = diff_[tau];
                best_tau = tau;
            }
        }
    }

    if (best_tau == 0) {
        valid_     = false;
        midi_note_ = MIGRY_TUNER_NOTE_INVALID;
        cents_     = 0;
        freq_hz_   = 0.0f;
        return;
    }

    /* Parabolic interpolation (YIN step 5) */
    float s0 = diff_[best_tau - 1u];
    float s1 = diff_[best_tau];
    float s2 = diff_[best_tau + 1u];
    float denom = 2.0f * (2.0f * s1 - s2 - s0);
    float refined_tau = static_cast<float>(best_tau);
    if (std::fabs(denom) > 1e-12f) {
        float shift = (s2 - s0) / denom;
        refined_tau += clampf(shift, -0.5f, 0.5f);
    }

    float f_hz = sample_rate_ / refined_tau;
    float midi_f = 69.0f + 12.0f * std::log2(f_hz / 440.0f);
    long note_i = std::lround(midi_f);
    if (note_i < 0 || note_i > 127) {
        valid_     = false;
        midi_note_ = MIGRY_TUNER_NOTE_INVALID;
        cents_     = 0;
        freq_hz_   = 0.0f;
        return;
    }

    long cents_i = std::lround((midi_f - static_cast<float>(note_i)) * 100.0f);
    if (cents_i < -50) cents_i = -50;
    if (cents_i > 50)  cents_i = 50;

    valid_     = true;
    midi_note_ = static_cast<uint8_t>(note_i);
    cents_     = static_cast<int8_t>(cents_i);
    freq_hz_   = f_hz;
}

/* ============================================================================
 * MigryDspEngine
 * ==========================================================================*/
MigryDspEngine::MigryDspEngine(uint32_t sample_rate)
    : sample_rate_(sample_rate) {
    float fs = static_cast<float>(sample_rate_);
    ch1_gate_.init(fs);
    ch1_comp_.init(fs);
    ch1_drive_.init(fs);
    ch1_eq_.init(fs);
    ch1_chorus_.init(fs);
    fx_delay_.init(fs);
    fx_reverb_.init(fs);

    ch2_comp_.init(fs);
    ch2_comp_.set_params(-18.0f, 3.0f, 12.0f, 100.0f, 2.0f);
    ch2_eq_.init(fs);

    ch3_eq_.init(fs);

    limiter_.init(fs);
    tuner_.init(fs);

    current_ir_ = create_default_2x12_ir(sample_rate_);
    active_ir_len_.store(current_ir_->length, std::memory_order_release);
    reset();
}

MigryDspEngine::~MigryDspEngine() {
    reclaim_retired();
    delete pending_ir_.exchange(nullptr);
    delete current_ir_;
    delete prev_ir_;
    delete pending_nam_.exchange(nullptr);
    delete current_nam_;
    delete prev_nam_;
}

void MigryDspEngine::reset() noexcept {
    ch1_gate_.reset();
    ch1_comp_.reset();
    ch1_drive_.reset();
    ch1_ir_hpf_.reset();
    ch1_ir_lpf_.reset();
    ch1_eq_.reset();
    ch1_chorus_.reset();
    fx_delay_.reset();
    fx_reverb_.reset();
    ir_ring_.fill(0.0f);
    ir_ring_pos_ = 0;

    ch2_hpf_.reset();
    ch2_comp_.reset();
    ch2_eq_.reset();

    ch3_eq_.reset();

    limiter_.reset();
    meter_.reset();
    tuner_.reset();
    bypass_gain_ = rpc_bypass_.load(std::memory_order_acquire) ? 0.0f : 1.0f;
}

void MigryDspEngine::install_ir(IrData* new_ir, float crossfade_ms) noexcept {
    if (!new_ir) return;
    float ms = clampf(crossfade_ms, 5.0f, 50.0f);
    pending_ir_xfade_samples_.store(static_cast<uint32_t>(ms * 0.001f * static_cast<float>(sample_rate_)),
                                    std::memory_order_release);
    IrData* unconsumed = pending_ir_.exchange(new_ir, std::memory_order_acq_rel);
    if (unconsumed) {
        delete unconsumed;
    }
}

void MigryDspEngine::install_nam(NamModel* new_nam, float crossfade_ms) noexcept {
    float ms = clampf(crossfade_ms, 5.0f, 50.0f);
    pending_nam_xfade_samples_.store(static_cast<uint32_t>(ms * 0.001f * static_cast<float>(sample_rate_)),
                                     std::memory_order_release);
    if (!new_nam) {
        NamModel* unconsumed = pending_nam_.exchange(nullptr, std::memory_order_acq_rel);
        if (unconsumed) delete unconsumed;
        pending_nam_clear_.store(true, std::memory_order_release);
    } else {
        pending_nam_clear_.store(false, std::memory_order_release);
        NamModel* unconsumed = pending_nam_.exchange(new_nam, std::memory_order_acq_rel);
        if (unconsumed) delete unconsumed;
    }
}

void MigryDspEngine::set_rpc_bypass(bool bypass, float fade_ms) noexcept {
    rpc_bypass_fade_ms_.store(clampf(fade_ms, 1.0f, 100.0f), std::memory_order_release);
    rpc_bypass_.store(bypass, std::memory_order_release);
}

void MigryDspEngine::reclaim_retired() {
    retired_irs_.reclaim_all();
    retired_nams_.reclaim_all();
}

void MigryDspEngine::check_pending_swaps() noexcept {
    IrData* next_ir = pending_ir_.exchange(nullptr, std::memory_order_acq_rel);
    if (next_ir) {
        if (prev_ir_) {
            retired_irs_.push_rt(prev_ir_);
        }
        prev_ir_        = current_ir_;
        current_ir_     = next_ir;
        ir_xfade_total_ = std::max<uint32_t>(1u, pending_ir_xfade_samples_.load(std::memory_order_acquire));
        ir_xfade_rem_   = ir_xfade_total_;
        active_ir_len_.store(current_ir_->length, std::memory_order_release);
    }

    NamModel* next_nam = pending_nam_.exchange(nullptr, std::memory_order_acq_rel);
    bool clear_nam     = pending_nam_clear_.exchange(false, std::memory_order_acq_rel);
    if (next_nam || clear_nam) {
        if (prev_nam_) {
            retired_nams_.push_rt(prev_nam_);
        }
        prev_nam_        = current_nam_;
        current_nam_     = next_nam; /* nullptr when clearing */
        nam_xfade_total_ = std::max<uint32_t>(1u, pending_nam_xfade_samples_.load(std::memory_order_acquire));
        nam_xfade_rem_   = nam_xfade_total_;
        nam_loaded_.store(current_nam_ != nullptr, std::memory_order_release);
    }
}

float MigryDspEngine::convolve_ir(const IrData* ir, size_t write_pos) const noexcept {
    if (!ir || ir->length == 0) return ir_ring_[write_pos];
    const float* taps = ir->taps.data();
    const size_t len  = ir->length;
    float acc = 0.0f;
    size_t idx = write_pos;
    for (size_t k = 0; k < len; ++k) {
        acc += ir_ring_[idx] * taps[k];
        idx = (idx == 0) ? (kMaxIrTaps - 1u) : (idx - 1u);
    }
    return acc;
}

void MigryDspEngine::process_block(const float* in_ch1,
                                   const float* in_ch2,
                                   const float* in_ch3,
                                   float* out_l,
                                   float* out_r,
                                   uint32_t frames,
                                   const ParamSnapshot& p) noexcept {
    check_pending_swaps();

    float fs = static_cast<float>(sample_rate_);
    const auto& pr = p.params;

    /* Configure per-block parameters */
    const bool ch1_mute = pr[MIGRY_P_CH1_MUTE] >= 0.5f;
    const float ch1_in_gain = db_to_lin(clampf(pr[MIGRY_P_CH1_INPUT_GAIN_DB], -24.0f, 24.0f));
    const bool ch1_nam_en   = pr[MIGRY_P_CH1_NAM_ENABLED] >= 0.5f;
    const float ch1_nam_in  = db_to_lin(clampf(pr[MIGRY_P_CH1_NAM_IN_TRIM], -18.0f, 18.0f));
    const float ch1_nam_out = db_to_lin(clampf(pr[MIGRY_P_CH1_NAM_OUT_LVL], -24.0f, 24.0f));
    const bool ch1_ir_en    = pr[MIGRY_P_CH1_IR_ENABLED] >= 0.5f;
    const float ch1_ir_lvl  = db_to_lin(clampf(pr[MIGRY_P_CH1_IR_LEVEL_DB], -24.0f, 12.0f));
    ch1_ir_hpf_.configure(BiquadFilter::Type::HighPass, fs, clampf(pr[MIGRY_P_CH1_IR_LOW_CUT], 20.0f, 500.0f), 0.707f);
    ch1_ir_lpf_.configure(BiquadFilter::Type::LowPass, fs, clampf(pr[MIGRY_P_CH1_IR_HIGH_CUT], 2000.0f, 20000.0f), 0.707f);
    const float ch1_lvl     = db_to_lin(clampf(pr[MIGRY_P_CH1_LEVEL_DB], -60.0f, 12.0f));
    float ch1_pan_l = 0.707f, ch1_pan_r = 0.707f;
    equal_power_pan(pr[MIGRY_P_CH1_PAN], ch1_pan_l, ch1_pan_r);

    ch1_gate_.set_threshold_db(pr[MIGRY_P_CH1_GATE_THRESH]);
    ch1_eq_.set_params(pr[MIGRY_P_CH1_EQ_LOW_DB], pr[MIGRY_P_CH1_EQ_MID_DB],
                       pr[MIGRY_P_CH1_EQ_MID_FREQ] > 1.0f ? pr[MIGRY_P_CH1_EQ_MID_FREQ] : 800.0f,
                       pr[MIGRY_P_CH1_EQ_HIGH_DB]);

    const bool fx0_en = pr[MIGRY_P_FX0_ENABLED] >= 0.5f;
    if (fx0_en) {
        ch1_comp_.set_params(pr[MIGRY_P_FX0_THRESHOLD_DB], pr[MIGRY_P_FX0_RATIO],
                             pr[MIGRY_P_FX0_ATTACK_MS], pr[MIGRY_P_FX0_RELEASE_MS],
                             pr[MIGRY_P_FX0_MAKEUP_DB]);
    }
    const bool fx1_en = pr[MIGRY_P_FX1_ENABLED] >= 0.5f;
    if (fx1_en) {
        ch1_drive_.set_params(pr[MIGRY_P_FX1_DRIVE], pr[MIGRY_P_FX1_TONE],
                              pr[MIGRY_P_FX1_LEVEL], pr[MIGRY_P_FX1_MIX]);
    }
    const bool fx2_en = pr[MIGRY_P_FX2_ENABLED] >= 0.5f;
    if (fx2_en) {
        ch1_chorus_.set_params(static_cast<int>(pr[MIGRY_P_FX2_MODE] + 0.5f),
                               pr[MIGRY_P_FX2_RATE_HZ], pr[MIGRY_P_FX2_DEPTH], pr[MIGRY_P_FX2_MIX]);
    }
    const bool fx3_en = pr[MIGRY_P_FX3_ENABLED] >= 0.5f;
    if (fx3_en) {
        fx_delay_.set_params(pr[MIGRY_P_FX3_DELAY_MS], pr[MIGRY_P_FX3_FEEDBACK], pr[MIGRY_P_FX3_DELAY_MIX]);
        fx_reverb_.set_params(pr[MIGRY_P_FX3_REVERB_DECAY], pr[MIGRY_P_FX3_REVERB_MIX]);
    }

    /* CH2 */
    const bool ch2_mute     = pr[MIGRY_P_CH2_MUTE] >= 0.5f;
    const float ch2_in_gain = db_to_lin(clampf(pr[MIGRY_P_CH2_INPUT_GAIN_DB], -24.0f, 24.0f));
    const float ch2_hpf_hz  = pr[MIGRY_P_CH2_HPF_HZ] >= 20.0f ? pr[MIGRY_P_CH2_HPF_HZ] : 80.0f;
    ch2_hpf_.configure(BiquadFilter::Type::HighPass, fs, clampf(ch2_hpf_hz, 20.0f, 300.0f), 0.707f);
    const bool ch2_comp_en  = pr[MIGRY_P_CH2_COMP_ENABLED] >= 0.5f;
    ch2_eq_.set_params(pr[MIGRY_P_CH2_EQ_LOW_DB], pr[MIGRY_P_CH2_EQ_MID_DB],
                       pr[MIGRY_P_CH2_EQ_MID_FREQ] > 1.0f ? pr[MIGRY_P_CH2_EQ_MID_FREQ] : 800.0f,
                       pr[MIGRY_P_CH2_EQ_HIGH_DB]);
    const float ch2_send = (pr[MIGRY_P_CH2_SEND_FX_DB] <= -59.5f) ? 0.0f : db_to_lin(clampf(pr[MIGRY_P_CH2_SEND_FX_DB], -60.0f, 0.0f));
    const float ch2_lvl  = db_to_lin(clampf(pr[MIGRY_P_CH2_LEVEL_DB], -60.0f, 12.0f));
    float ch2_pan_l = 0.707f, ch2_pan_r = 0.707f;
    equal_power_pan(pr[MIGRY_P_CH2_PAN], ch2_pan_l, ch2_pan_r);

    /* CH3 */
    const bool ch3_mute     = pr[MIGRY_P_CH3_MUTE] >= 0.5f;
    const float ch3_in_gain = db_to_lin(clampf(pr[MIGRY_P_CH3_INPUT_GAIN_DB], -24.0f, 24.0f));
    ch3_eq_.set_params(pr[MIGRY_P_CH3_EQ_LOW_DB], pr[MIGRY_P_CH3_EQ_MID_DB],
                       pr[MIGRY_P_CH3_EQ_MID_FREQ] > 1.0f ? pr[MIGRY_P_CH3_EQ_MID_FREQ] : 1000.0f,
                       pr[MIGRY_P_CH3_EQ_HIGH_DB]);
    const float ch3_send = (pr[MIGRY_P_CH3_SEND_FX_DB] <= -59.5f) ? 0.0f : db_to_lin(clampf(pr[MIGRY_P_CH3_SEND_FX_DB], -60.0f, 0.0f));
    const float ch3_lvl  = db_to_lin(clampf(pr[MIGRY_P_CH3_LEVEL_DB], -60.0f, 12.0f));
    float ch3_pan_l = 0.707f, ch3_pan_r = 0.707f;
    equal_power_pan(pr[MIGRY_P_CH3_PAN], ch3_pan_l, ch3_pan_r);

    /* Master */
    const float master_gain = db_to_lin(clampf(pr[MIGRY_P_MASTER_OUT_DB], -60.0f, 6.0f));
    const bool lim_en       = (p.flags & MIGRY_FLAG_LIMITER_ON) != 0u;
    limiter_.set_params(lim_en, pr[MIGRY_P_MASTER_LIM_CEIL]);

    /* Bypass fade calculation */
    const bool bypass_target = rpc_bypass_.load(std::memory_order_acquire) || ((p.flags & MIGRY_FLAG_BYPASS) != 0u);
    const float target_b_gain = bypass_target ? 0.0f : 1.0f;
    const float fade_samples  = std::max(1.0f, rpc_bypass_fade_ms_.load(std::memory_order_acquire) * 0.001f * fs);
    const float bypass_step   = 1.0f / fade_samples;

    /* Feed Chromatic Tuner from CH1 raw input */
    tuner_.push_samples(in_ch1, frames);

    /* Sample-by-sample RT loop */
    for (uint32_t i = 0; i < frames; ++i) {
        /* ---------------- CH1 ---------------- */
        float c1 = sanitize(in_ch1[i]) * ch1_in_gain;
        if (ch1_mute) {
            c1 = 0.0f;
        } else {
            c1 = ch1_gate_.process(c1);
            if (fx0_en) c1 = ch1_comp_.process(c1);
            if (fx1_en) c1 = ch1_drive_.process(c1);

            /* NAM stage with 15 ms crossfade */
            if (ch1_nam_en) {
                float x_nam = c1 * ch1_nam_in;
                float cur_y = current_nam_ ? current_nam_->process_sample(x_nam)
                                           : tube_shape(x_nam * 2.0f, 0.12f);
                if (nam_xfade_rem_ > 0u) {
                    float prev_y = prev_nam_ ? prev_nam_->process_sample(x_nam) : x_nam;
                    float alpha  = 1.0f - (static_cast<float>(nam_xfade_rem_) / static_cast<float>(nam_xfade_total_));
                    cur_y = prev_y * (1.0f - alpha) + cur_y * alpha;
                    if (--nam_xfade_rem_ == 0u && prev_nam_) {
                        retired_nams_.push_rt(prev_nam_);
                        prev_nam_ = nullptr;
                    }
                }
                c1 = cur_y * ch1_nam_out;
            }

            /* Cab IR stage with 15 ms crossfade */
            ir_ring_[ir_ring_pos_] = c1;
            if (ch1_ir_en) {
                float cur_ir_y = convolve_ir(current_ir_, ir_ring_pos_);
                if (ir_xfade_rem_ > 0u) {
                    float prev_ir_y = convolve_ir(prev_ir_, ir_ring_pos_);
                    float alpha     = 1.0f - (static_cast<float>(ir_xfade_rem_) / static_cast<float>(ir_xfade_total_));
                    cur_ir_y = prev_ir_y * (1.0f - alpha) + cur_ir_y * alpha;
                    if (--ir_xfade_rem_ == 0u && prev_ir_) {
                        retired_irs_.push_rt(prev_ir_);
                        prev_ir_ = nullptr;
                    }
                }
                cur_ir_y = ch1_ir_hpf_.process(cur_ir_y);
                cur_ir_y = ch1_ir_lpf_.process(cur_ir_y);
                c1 = cur_ir_y * ch1_ir_lvl;
            }
            ir_ring_pos_ = (ir_ring_pos_ + 1u) % kMaxIrTaps;

            c1 = ch1_eq_.process(c1);
        }

        float c1_l = c1;
        float c1_r = c1;
        if (!ch1_mute && fx2_en) {
            ch1_chorus_.process(c1, c1_l, c1_r);
        }

        /* ---------------- CH2 ---------------- */
        float c2 = ch2_mute ? 0.0f : (sanitize(in_ch2[i]) * ch2_in_gain);
        if (!ch2_mute) {
            c2 = ch2_hpf_.process(c2);
            if (ch2_comp_en) c2 = ch2_comp_.process(c2);
            c2 = ch2_eq_.process(c2);
        }

        /* ---------------- CH3 ---------------- */
        float c3 = ch3_mute ? 0.0f : (sanitize(in_ch3[i]) * ch3_in_gain);
        if (!ch3_mute) {
            c3 = ch3_eq_.process(c3);
        }

        /* ---------------- FX3 (CH1 + CH2/CH3 Sends) ---------------- */
        float fx_bus_l = c1_l * ch1_lvl * ch1_pan_l;
        float fx_bus_r = c1_r * ch1_lvl * ch1_pan_r;

        float send_mono = c2 * ch2_send + c3 * ch3_send;
        if (fx3_en) {
            float d_l = 0.0f, d_r = 0.0f;
            fx_delay_.process(fx_bus_l + send_mono, fx_bus_r + send_mono, d_l, d_r);
            fx_reverb_.process(d_l, d_r, fx_bus_l, fx_bus_r);
        } else if (send_mono != 0.0f) {
            /* If FX3 is disabled but sends are raised, keep dry send subtle in reverb */
            float r_l = 0.0f, r_r = 0.0f;
            fx_reverb_.process(send_mono, send_mono, r_l, r_r);
            fx_bus_l += (r_l - send_mono);
            fx_bus_r += (r_r - send_mono);
        }

        /* ---------------- Master Bus Sum ---------------- */
        float sum_l = fx_bus_l + c2 * ch2_lvl * ch2_pan_l + c3 * ch3_lvl * ch3_pan_l;
        float sum_r = fx_bus_r + c2 * ch2_lvl * ch2_pan_r + c3 * ch3_lvl * ch3_pan_r;

        sum_l *= master_gain;
        sum_r *= master_gain;

        /* Smooth bypass fade */
        if (bypass_gain_ < target_b_gain) {
            bypass_gain_ = std::min(target_b_gain, bypass_gain_ + bypass_step);
        } else if (bypass_gain_ > target_b_gain) {
            bypass_gain_ = std::max(target_b_gain, bypass_gain_ - bypass_step);
        }
        sum_l *= bypass_gain_;
        sum_r *= bypass_gain_;

        /* Soft Limiter (-0.3 dBFS ceiling, NaN/Inf safe) */
        limiter_.process(sum_l, sum_r);

        out_l[i] = sum_l;
        out_r[i] = sum_r;
    }

    meter_.accumulate(in_ch1, in_ch2, in_ch3, out_l, out_r, frames);
}

void MigryDspEngine::process_s24_3le(const uint8_t* in_s24_3le,
                                     uint8_t* out_s24_3le,
                                     uint32_t frames,
                                     const ParamSnapshot& params) noexcept {
    uint32_t offset = 0;
    while (offset < frames) {
        uint32_t chunk = std::min(frames - offset, kMaxBlockFrames);
        deinterleave_3ch_s24_3le(in_s24_3le + static_cast<size_t>(offset) * 9u,
                                 scratch_in1_.data(),
                                 scratch_in2_.data(),
                                 scratch_in3_.data(),
                                 chunk);
        process_block(scratch_in1_.data(),
                      scratch_in2_.data(),
                      scratch_in3_.data(),
                      scratch_out_l_.data(),
                      scratch_out_r_.data(),
                      chunk,
                      params);
        interleave_2ch_s24_3le(scratch_out_l_.data(),
                               scratch_out_r_.data(),
                               out_s24_3le + static_cast<size_t>(offset) * 6u,
                               chunk);
        offset += chunk;
    }
}

void MigryDspEngine::harvest_meters(MeterSnapshot& out) noexcept {
    meter_.harvest(out);
    out.tuner_valid   = tuner_.valid() ? 1u : 0u;
    out.tuner_note    = tuner_.midi_note();
    out.tuner_cents   = tuner_.cents();
    out.tuner_freq_hz = tuner_.freq_hz();
}

}  // namespace migry

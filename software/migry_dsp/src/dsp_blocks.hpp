#ifndef MIGRY_DSP_BLOCKS_HPP
#define MIGRY_DSP_BLOCKS_HPP

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "migry_shm_ipc.h"

namespace migry {

constexpr uint32_t kDefaultSampleRate = 48000u;
constexpr uint32_t kMaxBlockFrames    = 512u;
constexpr size_t   kMaxIrTaps         = 2048u;
constexpr float    kMinDb             = -96.0f;
constexpr float    kHardCeilingDb     = -0.3f;

/* ============================================================================
 * S24_3LE <-> float32 conversion (zero allocation)
 * ==========================================================================*/
void s24_3le_to_float(const uint8_t* src, float* dst, size_t num_samples) noexcept;
void float_to_s24_3le(const float* src, uint8_t* dst, size_t num_samples) noexcept;

void deinterleave_3ch_s24_3le(const uint8_t* src_interleaved,
                              float* ch1,
                              float* ch2,
                              float* ch3,
                              uint32_t frames) noexcept;

void interleave_2ch_s24_3le(const float* out_l,
                            const float* out_r,
                            uint8_t* dst_interleaved,
                            uint32_t frames) noexcept;

/* ============================================================================
 * Parameter & Meter snapshots (plain POD, RT-safe copy)
 * ==========================================================================*/
struct ParamSnapshot {
    uint32_t revision = 0;
    uint32_t flags    = MIGRY_FLAG_LIMITER_ON;
    std::array<float, MIGRY_MAX_PARAMS> params{};

    static ParamSnapshot make_defaults() noexcept;
};

struct MeterSnapshot {
    std::array<float, 3>   in_peak_db  = {kMinDb, kMinDb, kMinDb};
    std::array<float, 2>   out_peak_db = {kMinDb, kMinDb};
    std::array<uint8_t, 3> in_u8       = {0, 0, 0};
    std::array<uint8_t, 2> out_u8      = {0, 0};
    uint32_t clip_mask                 = 0;
    uint8_t  tuner_valid               = 0;
    uint8_t  tuner_note                = MIGRY_TUNER_NOTE_INVALID;
    int8_t   tuner_cents               = 0;
    float    tuner_freq_hz             = 0.0f;
    uint8_t  cpu_load_pct              = 0;
    uint32_t xrun_count                = 0;
    uint64_t dsp_heartbeat_ms          = 0;
};

/* ============================================================================
 * Biquad Filter (Direct Form II Transposed, denormal-safe)
 * ==========================================================================*/
class BiquadFilter {
public:
    enum class Type {
        Bypass,
        LowPass,
        HighPass,
        LowShelf,
        HighShelf,
        Peaking
    };

    void reset() noexcept;
    void configure(Type type, float sample_rate, float freq_hz, float q, float gain_db = 0.0f) noexcept;
    inline float process(float x) noexcept {
        float y = b0_ * x + z1_;
        z1_ = b1_ * x - a1_ * y + z2_;
        z2_ = b2_ * x - a2_ * y;
        if (z1_ > -1e-20f && z1_ < 1e-20f) z1_ = 0.0f;
        if (z2_ > -1e-20f && z2_ < 1e-20f) z2_ = 0.0f;
        return y;
    }

private:
    Type  last_type_ = Type::Bypass;
    float last_freq_ = -1.0f;
    float last_q_    = -1.0f;
    float last_gain_ = 1e9f;

    float b0_ = 1.0f, b1_ = 0.0f, b2_ = 0.0f;
    float a1_ = 0.0f, a2_ = 0.0f;
    float z1_ = 0.0f, z2_ = 0.0f;
};

/* ============================================================================
 * 3-Band EQ (100 Hz Low Shelf + Parametric Mid Q=1.0 + 6 kHz High Shelf)
 * ==========================================================================*/
class ThreeBandEQ {
public:
    void init(float sample_rate) noexcept;
    void reset() noexcept;
    void set_params(float low_db, float mid_db, float mid_freq_hz, float high_db) noexcept;
    float process(float x) noexcept;

private:
    float sample_rate_ = static_cast<float>(kDefaultSampleRate);
    BiquadFilter low_;
    BiquadFilter mid_;
    BiquadFilter high_;
};

/* ============================================================================
 * Noise Gate (Envelope follower with hysteresis)
 * ==========================================================================*/
class NoiseGate {
public:
    void init(float sample_rate) noexcept;
    void reset() noexcept;
    void set_threshold_db(float threshold_db) noexcept;
    float process(float x) noexcept;

private:
    float sample_rate_   = static_cast<float>(kDefaultSampleRate);
    float threshold_lin_ = 0.0f;
    float close_lin_     = 0.0f;
    float env_           = 0.0f;
    float gain_          = 1.0f;
    bool  open_          = true;
    bool  enabled_       = false;
    float attack_coeff_  = 0.01f;
    float release_coeff_ = 0.001f;
};

/* ============================================================================
 * Feed-Forward Compressor
 * ==========================================================================*/
class Compressor {
public:
    void init(float sample_rate) noexcept;
    void reset() noexcept;
    void set_params(float threshold_db, float ratio, float attack_ms, float release_ms, float makeup_db) noexcept;
    float process(float x) noexcept;

private:
    float sample_rate_   = static_cast<float>(kDefaultSampleRate);
    float threshold_db_  = -18.0f;
    float ratio_         = 4.0f;
    float attack_coeff_  = 0.01f;
    float release_coeff_ = 0.001f;
    float makeup_lin_    = 1.0f;
    float env_db_        = kMinDb;
};

/* ============================================================================
 * NAM Hook & 2x-Oversampled Asymmetric Tube Amp/Drive
 * ==========================================================================*/
struct NamModel {
    std::string path;
    std::string architecture;
    std::string version;
    float input_gain_lin  = 1.0f;
    float output_gain_lin = 1.0f;
    float drive_bias      = 0.15f;
    float drive_amount    = 2.2f;
    float tone_cutoff_hz  = 6500.0f;
    size_t weight_count   = 0;

    /* Clean virtual hook for future NeuralAmpModelerCore drop-in subclass */
    virtual ~NamModel() = default;
    virtual float process_sample(float x) noexcept;
};

/* Non-RT loader for .nam files (returns nullptr and fills err_msg on failure) */
NamModel* load_nam_model_from_file(const std::string& path, std::string& err_msg);

class TubeDrive2x {
public:
    void init(float sample_rate) noexcept;
    void reset() noexcept;
    void set_params(float drive_0_1, float tone_0_1, float level_0_1, float mix_0_1) noexcept;
    float process(float x) noexcept;

private:
    float sample_rate_ = static_cast<float>(kDefaultSampleRate);
    float drive_gain_  = 1.0f;
    float level_lin_   = 0.7f;
    float mix_         = 1.0f;
    float prev_x_      = 0.0f;
    BiquadFilter aa_filter_;   /* 2x oversample anti-aliasing lowpass */
    BiquadFilter tone_filter_; /* Post-clip tone control */
};

/* ============================================================================
 * Cab IR Convolver (Direct FIR + WAV Loader + Default 2x12 Cab IR)
 * ==========================================================================*/
struct IrData {
    std::string path;
    std::array<float, kMaxIrTaps> taps{};
    size_t length = 0;
};

enum class IrLoadError {
    Ok = 0,
    FileNotFoundOrInvalid = -32001,
    SampleRateMismatch    = -32002
};

/* Non-RT builders/loaders */
IrData* create_default_2x12_ir(uint32_t sample_rate = kDefaultSampleRate);
IrData* load_ir_wav_from_file(const std::string& path,
                              uint32_t expected_sample_rate,
                              IrLoadError& err_out,
                              std::string& err_msg);

/* ============================================================================
 * Stereo Chorus / Flanger (FX2)
 * ==========================================================================*/
class StereoChorus {
public:
    static constexpr size_t kBufSize = 2048u;

    void init(float sample_rate) noexcept;
    void reset() noexcept;
    void set_params(int mode, float rate_hz, float depth, float mix) noexcept;
    void process(float in_mono, float& out_l, float& out_r) noexcept;

private:
    float sample_rate_ = static_cast<float>(kDefaultSampleRate);
    int   mode_        = 0;
    float rate_hz_     = 0.8f;
    float depth_       = 0.35f;
    float mix_         = 0.30f;
    float lfo_phase_   = 0.0f;
    size_t write_idx_  = 0;
    std::array<float, kBufSize> delay_buf_{};
};

/* ============================================================================
 * Stereo Delay (FX3a)
 * ==========================================================================*/
class StereoDelay {
public:
    static constexpr size_t kMaxDelaySamples = 52800u; /* 1.1 s @ 48 kHz */

    void init(float sample_rate) noexcept;
    void reset() noexcept;
    void set_params(float delay_ms, float feedback, float mix) noexcept;
    void process(float in_l, float in_r, float& out_l, float& out_r) noexcept;

private:
    float sample_rate_    = static_cast<float>(kDefaultSampleRate);
    size_t delay_samples_ = 18240u;
    float feedback_       = 0.30f;
    float mix_            = 0.22f;
    size_t write_idx_     = 0;
    std::vector<float> buf_l_;
    std::vector<float> buf_r_;
};

/* ============================================================================
 * Stereo Reverb (FX3b: Schroeder 4-Comb + 2-Allpass per channel)
 * ==========================================================================*/
class StereoReverb {
public:
    void init(float sample_rate) noexcept;
    void reset() noexcept;
    void set_params(float decay, float mix) noexcept;
    void process(float in_l, float in_r, float& out_l, float& out_r) noexcept;

private:
    struct Comb {
        std::vector<float> buf;
        size_t idx = 0;
        float filter_store = 0.0f;
        float process(float x, float feedback, float damp) noexcept;
    };
    struct Allpass {
        std::vector<float> buf;
        size_t idx = 0;
        float process(float x) noexcept;
    };

    float decay_ = 0.45f;
    float mix_   = 0.25f;
    std::array<Comb, 4>    comb_l_{};
    std::array<Comb, 4>    comb_r_{};
    std::array<Allpass, 2> ap_l_{};
    std::array<Allpass, 2> ap_r_{};
};

/* ============================================================================
 * Soft Limiter (-0.3 dBFS ceiling, NaN/Inf safe)
 * ==========================================================================*/
class SoftLimiter {
public:
    void init(float sample_rate) noexcept;
    void reset() noexcept;
    void set_params(bool enabled, float ceiling_db) noexcept;
    void process(float& l, float& r) noexcept;

private:
    float sample_rate_   = static_cast<float>(kDefaultSampleRate);
    bool  enabled_       = true;
    float ceiling_lin_   = 0.96605088f; /* -0.3 dBFS */
    float env_           = 0.0f;
    float attack_coeff_  = 0.1f;
    float release_coeff_ = 0.0005f;
};

/* ============================================================================
 * 5-Channel Peak Meter
 * ==========================================================================*/
class PeakMeter5Ch {
public:
    void reset() noexcept;
    void accumulate(const float* in1, const float* in2, const float* in3,
                    const float* out_l, const float* out_r,
                    uint32_t frames) noexcept;
    void harvest(MeterSnapshot& out) noexcept;

private:
    std::array<float, 3> in_peak_lin_{};
    std::array<float, 2> out_peak_lin_{};
    uint32_t clip_mask_ = 0;
};

/* ============================================================================
 * YIN Chromatic Tuner (Pre-allocated, zero alloc in process)
 * ==========================================================================*/
class ChromaticTuner {
public:
    static constexpr size_t kWindowSize = 2048u;
    static constexpr size_t kHopSize    = 1024u;

    void init(float sample_rate) noexcept;
    void reset() noexcept;
    void push_samples(const float* mono_in, uint32_t frames) noexcept;

    bool    valid() const noexcept { return valid_; }
    uint8_t midi_note() const noexcept { return midi_note_; }
    int8_t  cents() const noexcept { return cents_; }
    float   freq_hz() const noexcept { return freq_hz_; }

private:
    void analyze() noexcept;

    float sample_rate_ = static_cast<float>(kDefaultSampleRate);
    std::array<float, kWindowSize> ring_{};
    std::array<float, kWindowSize> work_{};
    std::array<float, kWindowSize / 2> diff_{};
    size_t write_pos_      = 0;
    size_t samples_since_  = 0;
    bool   buffer_filled_  = false;

    bool    valid_     = false;
    uint8_t midi_note_ = MIGRY_TUNER_NOTE_INVALID;
    int8_t  cents_     = 0;
    float   freq_hz_   = 0.0f;
};

/* ============================================================================
 * Lock-Free Single-Producer / Single-Consumer Pointer Retire Queue
 * ==========================================================================*/
template <typename T, size_t Capacity = 64>
class RetireQueue {
public:
    bool push_rt(T* ptr) noexcept {
        if (!ptr) return true;
        size_t head = head_.load(std::memory_order_relaxed);
        size_t next = (head + 1u) % Capacity;
        if (next == tail_.load(std::memory_order_acquire)) {
            return false; /* Full (should never happen in normal operation) */
        }
        slots_[head] = ptr;
        head_.store(next, std::memory_order_release);
        return true;
    }

    void reclaim_all() {
        size_t tail = tail_.load(std::memory_order_relaxed);
        size_t head = head_.load(std::memory_order_acquire);
        while (tail != head) {
            delete slots_[tail];
            slots_[tail] = nullptr;
            tail = (tail + 1u) % Capacity;
        }
        tail_.store(tail, std::memory_order_release);
    }

private:
    std::array<T*, Capacity> slots_{};
    std::atomic<size_t> head_{0};
    std::atomic<size_t> tail_{0};
};

/* ============================================================================
 * Complete 3-Channel migry v6.0 Real-Time DSP Engine
 * ==========================================================================*/
class MigryDspEngine {
public:
    explicit MigryDspEngine(uint32_t sample_rate = kDefaultSampleRate);
    ~MigryDspEngine();

    MigryDspEngine(const MigryDspEngine&) = delete;
    MigryDspEngine& operator=(const MigryDspEngine&) = delete;

    void reset() noexcept;

    /* Real-time audio processing (ZERO heap allocation) */
    void process_block(const float* in_ch1,
                       const float* in_ch2,
                       const float* in_ch3,
                       float* out_l,
                       float* out_r,
                       uint32_t frames,
                       const ParamSnapshot& params) noexcept;

    /* Convenience wrapper for S24_3LE interleaved 3in -> 2out */
    void process_s24_3le(const uint8_t* in_s24_3le,
                         uint8_t* out_s24_3le,
                         uint32_t frames,
                         const ParamSnapshot& params) noexcept;

    /* Harvest peak meters + tuner telemetry into MeterSnapshot (RT-safe) */
    void harvest_meters(MeterSnapshot& out) noexcept;

    /* Non-RT atomic resource installers (called from RPC worker thread) */
    void install_ir(IrData* new_ir, float crossfade_ms = 15.0f) noexcept;
    void install_nam(NamModel* new_nam, float crossfade_ms = 15.0f) noexcept;
    void set_rpc_bypass(bool bypass, float fade_ms = 10.0f) noexcept;
    void reclaim_retired();

    /* Status queries (thread-safe) */
    uint32_t sample_rate() const noexcept { return sample_rate_; }
    bool     is_bypassed() const noexcept { return rpc_bypass_.load(std::memory_order_acquire); }
    bool     is_nam_loaded() const noexcept { return nam_loaded_.load(std::memory_order_acquire); }
    size_t   active_ir_samples() const noexcept { return active_ir_len_.load(std::memory_order_acquire); }

private:
    float convolve_ir(const IrData* ir, size_t write_pos) const noexcept;
    void  check_pending_swaps() noexcept;

    uint32_t sample_rate_;

    /* Pre-allocated scratch buffers for S24_3LE wrapper */
    std::array<float, kMaxBlockFrames> scratch_in1_{};
    std::array<float, kMaxBlockFrames> scratch_in2_{};
    std::array<float, kMaxBlockFrames> scratch_in3_{};
    std::array<float, kMaxBlockFrames> scratch_out_l_{};
    std::array<float, kMaxBlockFrames> scratch_out_r_{};

    /* CH1 blocks */
    NoiseGate    ch1_gate_;
    Compressor   ch1_comp_;
    TubeDrive2x  ch1_drive_;
    BiquadFilter ch1_ir_hpf_;
    BiquadFilter ch1_ir_lpf_;
    ThreeBandEQ  ch1_eq_;
    StereoChorus ch1_chorus_;
    StereoDelay  fx_delay_;
    StereoReverb fx_reverb_;

    /* Cab IR circular buffer */
    std::array<float, kMaxIrTaps> ir_ring_{};
    size_t ir_ring_pos_ = 0;

    /* Lock-free atomic IR swap with 15 ms crossfade */
    IrData*              current_ir_ = nullptr;
    IrData*              prev_ir_    = nullptr;
    std::atomic<IrData*> pending_ir_{nullptr};
    std::atomic<uint32_t> pending_ir_xfade_samples_{720u};
    uint32_t             ir_xfade_total_ = 0;
    uint32_t             ir_xfade_rem_   = 0;
    RetireQueue<IrData>  retired_irs_;
    std::atomic<size_t>  active_ir_len_{0};

    /* Lock-free atomic NAM swap with 15 ms crossfade */
    NamModel*              current_nam_ = nullptr;
    NamModel*              prev_nam_    = nullptr;
    std::atomic<NamModel*> pending_nam_{nullptr};
    std::atomic<bool>      pending_nam_clear_{false};
    std::atomic<uint32_t>  pending_nam_xfade_samples_{720u};
    uint32_t               nam_xfade_total_ = 0;
    uint32_t               nam_xfade_rem_   = 0;
    RetireQueue<NamModel>  retired_nams_;
    std::atomic<bool>      nam_loaded_{false};

    /* CH2 blocks */
    BiquadFilter ch2_hpf_;
    Compressor   ch2_comp_;
    ThreeBandEQ  ch2_eq_;

    /* CH3 blocks */
    ThreeBandEQ  ch3_eq_;

    /* Master, Meter & Tuner */
    SoftLimiter    limiter_;
    PeakMeter5Ch   meter_;
    ChromaticTuner tuner_;

    /* Smooth bypass fade state */
    std::atomic<bool>  rpc_bypass_{false};
    std::atomic<float> rpc_bypass_fade_ms_{10.0f};
    float              bypass_gain_ = 1.0f;
};

}  // namespace migry

#endif  // MIGRY_DSP_BLOCKS_HPP

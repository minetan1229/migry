#include "audio_backend.hpp"
#include "dsp_blocks.hpp"

#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>
#include <vector>

#ifdef MIGRY_ENABLE_ALSA
#include <alsa/asoundlib.h>
#endif

namespace migry {

namespace {

constexpr float kTwoPi = 6.28318530717958647692f;

/* ============================================================================
 * Real-Time-Paced Dummy Software Backend (works everywhere without ALSA)
 * ==========================================================================*/
class DummyAudioBackend final : public AudioBackend {
public:
    bool open(const AudioConfig& cfg, std::string& /*err_msg*/) override {
        cfg_ = cfg;
        in_buf_.assign(static_cast<size_t>(cfg_.period_frames) * 3u * 3u, 0u);
        out_buf_.assign(static_cast<size_t>(cfg_.period_frames) * 2u * 3u, 0u);
        ch1_.assign(cfg_.period_frames, 0.0f);
        ch2_.assign(cfg_.period_frames, 0.0f);
        ch3_.assign(cfg_.period_frames, 0.0f);
        phase_ = 0.0f;
        return true;
    }

    int run_loop(const std::atomic<bool>& stop_flag,
                 const AudioProcessCallback& callback) override {
        using clock = std::chrono::steady_clock;
        auto period_ns = std::chrono::nanoseconds(
            (static_cast<int64_t>(cfg_.period_frames) * 1000000000LL) /
            static_cast<int64_t>(cfg_.sample_rate));

        auto next_wake = clock::now() + period_ns;
        const float phase_inc = (cfg_.dummy_sine_hz > 0.0f)
                                    ? (kTwoPi * cfg_.dummy_sine_hz / static_cast<float>(cfg_.sample_rate))
                                    : 0.0f;

        while (!stop_flag.load(std::memory_order_acquire)) {
            if (cfg_.dummy_sine_hz > 0.0f) {
                for (uint32_t i = 0; i < cfg_.period_frames; ++i) {
                    float s = 0.25f * std::sin(phase_);
                    phase_ += phase_inc;
                    if (phase_ >= kTwoPi) phase_ -= kTwoPi;
                    /* Pack CH1=s, CH2=0, CH3=0 into S24_3LE */
                    uint8_t* frame_p = in_buf_.data() + static_cast<size_t>(i) * 9u;
                    float_to_s24_3le(&s, frame_p, 1u);
                    std::memset(frame_p + 3u, 0, 6u);
                }
            } else {
                std::memset(in_buf_.data(), 0, in_buf_.size());
            }

            callback(in_buf_.data(), out_buf_.data(), cfg_.period_frames, 0u);

            std::this_thread::sleep_until(next_wake);
            next_wake += period_ns;
            auto now = clock::now();
            if (next_wake < now - period_ns * 4) {
                next_wake = now + period_ns;
            }
        }
        return 0;
    }

    void close() noexcept override {}

    const char* backend_name() const noexcept override { return "dummy"; }

private:
    AudioConfig          cfg_;
    std::vector<uint8_t> in_buf_;
    std::vector<uint8_t> out_buf_;
    std::vector<float>   ch1_;
    std::vector<float>   ch2_;
    std::vector<float>   ch3_;
    float                phase_ = 0.0f;
};

#ifdef MIGRY_ENABLE_ALSA
/* ============================================================================
 * Direct ALSA Backend (hw:migry, 48 kHz, S24_3LE, 3in / 2out)
 * ==========================================================================*/
class AlsaAudioBackend final : public AudioBackend {
public:
    ~AlsaAudioBackend() override { close(); }

    bool open(const AudioConfig& cfg, std::string& err_msg) override {
        close();
        cfg_ = cfg;

        if (!open_stream(&capture_, cfg_.device_name, SND_PCM_STREAM_CAPTURE, 3u, err_msg)) {
            close();
            return false;
        }
        if (!open_stream(&playback_, cfg_.device_name, SND_PCM_STREAM_PLAYBACK, 2u, err_msg)) {
            close();
            return false;
        }

        in_buf_.assign(static_cast<size_t>(cfg_.period_frames) * 3u * 3u, 0u);
        out_buf_.assign(static_cast<size_t>(cfg_.period_frames) * 2u * 3u, 0u);
        return true;
    }

    int run_loop(const std::atomic<bool>& stop_flag,
                 const AudioProcessCallback& callback) override {
        if (!capture_ || !playback_) return -1;

        /* Prime playback with 1 silent period before entering loop */
        std::memset(out_buf_.data(), 0, out_buf_.size());
        (void)snd_pcm_prepare(capture_);
        (void)snd_pcm_prepare(playback_);
        (void)snd_pcm_writei(playback_, out_buf_.data(), cfg_.period_frames);

        while (!stop_flag.load(std::memory_order_acquire)) {
            uint32_t xruns = 0;

            snd_pcm_sframes_t r = snd_pcm_readi(capture_, in_buf_.data(), cfg_.period_frames);
            if (r == -EPIPE) {
                ++xruns;
                snd_pcm_prepare(capture_);
                std::memset(in_buf_.data(), 0, in_buf_.size());
            } else if (r == -ESTRPIPE) {
                while ((r = snd_pcm_resume(capture_)) == -EAGAIN && !stop_flag.load()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                if (r < 0) snd_pcm_prepare(capture_);
                ++xruns;
                std::memset(in_buf_.data(), 0, in_buf_.size());
            } else if (r < 0) {
                if (r == -EINTR) continue;
                ++xruns;
                snd_pcm_prepare(capture_);
                std::memset(in_buf_.data(), 0, in_buf_.size());
            }

            callback(in_buf_.data(), out_buf_.data(), cfg_.period_frames, xruns);

            snd_pcm_sframes_t w = snd_pcm_writei(playback_, out_buf_.data(), cfg_.period_frames);
            if (w == -EPIPE) {
                snd_pcm_prepare(playback_);
            } else if (w == -ESTRPIPE) {
                while ((w = snd_pcm_resume(playback_)) == -EAGAIN && !stop_flag.load()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                if (w < 0) snd_pcm_prepare(playback_);
            } else if (w < 0 && w != -EINTR) {
                snd_pcm_prepare(playback_);
            }
        }
        return 0;
    }

    void close() noexcept override {
        if (capture_) {
            snd_pcm_drop(capture_);
            snd_pcm_close(capture_);
            capture_ = nullptr;
        }
        if (playback_) {
            snd_pcm_drop(playback_);
            snd_pcm_close(playback_);
            playback_ = nullptr;
        }
    }

    const char* backend_name() const noexcept override { return "alsa"; }

private:
    bool open_stream(snd_pcm_t** handle,
                     const std::string& dev,
                     snd_pcm_stream_t dir,
                     unsigned int channels,
                     std::string& err_msg) {
        int rc = snd_pcm_open(handle, dev.c_str(), dir, 0);
        if (rc < 0) {
            err_msg = std::string("snd_pcm_open(") + dev + ") failed: " + snd_strerror(rc);
            return false;
        }

        snd_pcm_hw_params_t* hw = nullptr;
        snd_pcm_hw_params_alloca(&hw);
        snd_pcm_hw_params_any(*handle, hw);

        auto check = [&](int err, const char* step) -> bool {
            if (err < 0) {
                err_msg = std::string("ALSA ") + step + " failed: " + snd_strerror(err);
                return false;
            }
            return true;
        };

        unsigned int rate = cfg_.sample_rate;
        snd_pcm_uframes_t period = cfg_.period_frames;
        unsigned int periods = cfg_.periods;

        if (!check(snd_pcm_hw_params_set_access(*handle, hw, SND_PCM_ACCESS_RW_INTERLEAVED), "set_access")) return false;
        if (!check(snd_pcm_hw_params_set_format(*handle, hw, SND_PCM_FORMAT_S24_3LE), "set_format(S24_3LE)")) return false;
        if (!check(snd_pcm_hw_params_set_channels(*handle, hw, channels), "set_channels")) return false;
        if (!check(snd_pcm_hw_params_set_rate_near(*handle, hw, &rate, nullptr), "set_rate")) return false;
        if (rate != cfg_.sample_rate) {
            err_msg = "ALSA device does not support 48000 Hz";
            return false;
        }
        if (!check(snd_pcm_hw_params_set_period_size_near(*handle, hw, &period, nullptr), "set_period_size")) return false;
        if (!check(snd_pcm_hw_params_set_periods_near(*handle, hw, &periods, nullptr), "set_periods")) return false;
        if (!check(snd_pcm_hw_params(*handle, hw), "hw_params")) return false;

        return true;
    }

    AudioConfig          cfg_;
    snd_pcm_t*           capture_  = nullptr;
    snd_pcm_t*           playback_ = nullptr;
    std::vector<uint8_t> in_buf_;
    std::vector<uint8_t> out_buf_;
};
#endif

}  // namespace

std::unique_ptr<AudioBackend> create_audio_backend(const AudioConfig& cfg, std::string& err_msg) {
    if (cfg.use_dummy) {
        return std::make_unique<DummyAudioBackend>();
    }
#ifdef MIGRY_ENABLE_ALSA
    (void)err_msg;
    return std::make_unique<AlsaAudioBackend>();
#else
    err_msg = "ALSA support was not compiled in; pass --dummy to run software backend";
    return nullptr;
#endif
}

}  // namespace migry

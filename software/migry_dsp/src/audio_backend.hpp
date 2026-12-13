#ifndef MIGRY_AUDIO_BACKEND_HPP
#define MIGRY_AUDIO_BACKEND_HPP

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace migry {

struct AudioConfig {
    std::string device_name   = "hw:migry";
    uint32_t    sample_rate   = 48000u;
    uint32_t    period_frames = 128u;
    uint32_t    periods       = 2u;
    bool        use_dummy     = false;
    float       dummy_sine_hz = 0.0f; /* 0.0 = silence, >0 = CH1 test sine */
};

/* Called on RT audio thread for each period:
 * in_s24_3le:  frames * 3 * 3 bytes (3ch interleaved S24_3LE)
 * out_s24_3le: frames * 2 * 3 bytes (2ch interleaved S24_3LE)
 * xruns_delta: number of XRUN events recovered before this block */
using AudioProcessCallback = std::function<void(const uint8_t* in_s24_3le,
                                                uint8_t* out_s24_3le,
                                                uint32_t frames,
                                                uint32_t xruns_delta)>;

class AudioBackend {
public:
    virtual ~AudioBackend() = default;

    virtual bool open(const AudioConfig& cfg, std::string& err_msg) = 0;
    virtual int  run_loop(const std::atomic<bool>& stop_flag,
                          const AudioProcessCallback& callback) = 0;
    virtual void close() noexcept = 0;
    virtual const char* backend_name() const noexcept = 0;
};

/* Factory returning ALSA backend (if compiled & !cfg.use_dummy) or Dummy backend */
std::unique_ptr<AudioBackend> create_audio_backend(const AudioConfig& cfg, std::string& err_msg);

}  // namespace migry

#endif  // MIGRY_AUDIO_BACKEND_HPP

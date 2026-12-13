#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <sys/mman.h>

#include "audio_backend.hpp"
#include "dsp_blocks.hpp"
#include "migry_shm_ipc.h"
#include "rpc_server.hpp"
#include "shm_ipc.hpp"

namespace {

std::atomic<bool> g_stop{false};

void signal_handler(int /*sig*/) {
    g_stop.store(true, std::memory_order_release);
}

uint64_t monotonic_ms() noexcept {
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

void print_usage(const char* prog) {
    std::cout
        << "migry-dsp v6.0 — Real-Time 3ch Audio DSP Engine\n"
        << "Usage: " << prog << " [options]\n"
        << "  --device <name>     ALSA PCM device (default: hw:migry)\n"
        << "  --period <frames>   Period size in frames (default: 128, range 32..512)\n"
        << "  --shm-name <name>   POSIX shared memory name (default: /migry_rt)\n"
        << "  --socket <path>     Unix Domain Socket path (default: /run/migry-dsp.sock)\n"
        << "  --dummy             Use real-time-paced software dummy audio backend\n"
        << "  --dummy-sine <hz>   Optional CH1 sine test frequency in dummy mode\n"
        << "  --no-mlock          Do not call mlockall(MCL_CURRENT | MCL_FUTURE)\n"
        << "  --help              Show this help\n";
}

}  // namespace

int main(int argc, char** argv) {
    migry::AudioConfig audio_cfg;
    std::string shm_name   = MIGRY_SHM_NAME;
    std::string sock_path  = "/run/migry-dsp.sock";
    bool        do_mlock   = true;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "--device" && i + 1 < argc) {
            audio_cfg.device_name = argv[++i];
        } else if (arg == "--period" && i + 1 < argc) {
            long p = std::strtol(argv[++i], nullptr, 10);
            if (p < 32 || p > static_cast<long>(migry::kMaxBlockFrames)) {
                std::cerr << "[migry-dsp] Invalid --period (must be 32.." << migry::kMaxBlockFrames << ")\n";
                return 2;
            }
            audio_cfg.period_frames = static_cast<uint32_t>(p);
        } else if (arg == "--shm-name" && i + 1 < argc) {
            shm_name = argv[++i];
        } else if (arg == "--socket" && i + 1 < argc) {
            sock_path = argv[++i];
        } else if (arg == "--dummy") {
            audio_cfg.use_dummy = true;
        } else if (arg == "--dummy-sine" && i + 1 < argc) {
            audio_cfg.dummy_sine_hz = std::strtof(argv[++i], nullptr);
        } else if (arg == "--no-mlock") {
            do_mlock = false;
        } else {
            std::cerr << "[migry-dsp] Unknown argument: " << arg << "\n";
            print_usage(argv[0]);
            return 2;
        }
    }

    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);
    std::signal(SIGPIPE, SIG_IGN);

    if (do_mlock) {
        if (::mlockall(MCL_CURRENT | MCL_FUTURE) != 0) {
            std::cerr << "[migry-dsp] Warning: mlockall failed (errno=" << errno
                      << "); continuing without memory lock\n";
        }
    }

    std::string err_msg;
    migry::ShmIpc shm;
    if (!shm.open_or_create(shm_name, audio_cfg.sample_rate, audio_cfg.period_frames, err_msg)) {
        std::cerr << "[migry-dsp] SHM init failed: " << err_msg << "\n";
        return 1;
    }

    migry::MigryDspEngine engine(audio_cfg.sample_rate);
    migry::RpcServer rpc(engine, &shm);
    if (!rpc.start(sock_path, err_msg)) {
        std::cerr << "[migry-dsp] RPC server start failed: " << err_msg << "\n";
        return 1;
    }

    auto backend = migry::create_audio_backend(audio_cfg, err_msg);
    if (!backend) {
        std::cerr << "[migry-dsp] Backend creation failed: " << err_msg << "\n";
        rpc.stop();
        return 1;
    }

    if (!backend->open(audio_cfg, err_msg)) {
        std::cerr << "[migry-dsp] Audio open failed: " << err_msg << "\n";
        rpc.stop();
        return 1;
    }

    std::cout << "[migry-dsp] Running (backend=" << backend->backend_name()
              << ", device=" << audio_cfg.device_name
              << ", rate=" << audio_cfg.sample_rate
              << ", period=" << audio_cfg.period_frames
              << ", shm=" << shm_name
              << ", sock=" << sock_path << ")\n";

    migry::ParamSnapshot cached_params = migry::ParamSnapshot::make_defaults();
    (void)shm.read_params_rt(cached_params);

    const double period_us = (static_cast<double>(audio_cfg.period_frames) * 1e6) /
                             static_cast<double>(audio_cfg.sample_rate);
    uint64_t last_meter_ms = monotonic_ms();
    uint32_t total_xruns   = 0;
    double   cpu_ema       = 0.0;

    int rc = backend->run_loop(
        g_stop,
        [&](const uint8_t* in_s24, uint8_t* out_s24, uint32_t frames, uint32_t xruns_delta) {
            auto t0 = std::chrono::steady_clock::now();

            total_xruns += xruns_delta;
            (void)shm.read_params_rt(cached_params);
            engine.process_s24_3le(in_s24, out_s24, frames, cached_params);

            auto t1 = std::chrono::steady_clock::now();
            double proc_us = std::chrono::duration<double, std::micro>(t1 - t0).count();
            double pct = (period_us > 0.0) ? (proc_us / period_us) * 100.0 : 0.0;
            if (pct > 100.0) pct = 100.0;
            cpu_ema = cpu_ema * 0.9 + pct * 0.1;

            uint64_t now_ms = monotonic_ms();
            if (now_ms - last_meter_ms >= 50u) { /* 20 Hz telemetry */
                last_meter_ms = now_ms;
                migry::MeterSnapshot m;
                engine.harvest_meters(m);
                m.cpu_load_pct     = static_cast<uint8_t>(cpu_ema + 0.5);
                m.xrun_count       = total_xruns;
                m.dsp_heartbeat_ms = now_ms;
                shm.write_meters_rt(m);
            }
        });

    std::cout << "[migry-dsp] Shutting down cleanly...\n";
    backend->close();
    rpc.stop();
    shm.close(false);
    return rc;
}

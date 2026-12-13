#define _GNU_SOURCE

#include <alsa/asoundlib.h>
#include <errno.h>
#include <getopt.h>
#include <math.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define SAMPLE_RATE        48000U
#define CAP_CHANNELS       3U
#define PLAY_CHANNELS      2U
#define BYTES_PER_SAMPLE   3U /* SND_PCM_FORMAT_S24_3LE */
#define DEFAULT_DEVICE     "hw:CARD=migry,DEV=0"
#define DEFAULT_PERIOD     64UL
#define DEFAULT_PERIODS    2U
#define DEFAULT_DURATION   1800U
#define DEFAULT_RT_PRIO    80
#define REPORT_INTERVAL_NS 10000000000ULL /* 10 seconds */

static volatile sig_atomic_t g_stop = 0;

static void handle_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static inline uint64_t monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static inline int32_t unpack_s24_3le(const uint8_t *p) {
    uint32_t u = (uint32_t)p[0] |
                 ((uint32_t)p[1] << 8) |
                 ((uint32_t)p[2] << 16);
    if (u & 0x00800000U) {
        u |= 0xFF000000U;
    }
    return (int32_t)u;
}

static inline void pack_s24_3le(uint8_t *p, float sample) {
    if (sample > 1.0f) {
        sample = 1.0f;
    } else if (sample < -1.0f) {
        sample = -1.0f;
    }
    long v = lrintf(sample * 8388607.0f);
    if (v > 8388607L) {
        v = 8388607L;
    } else if (v < -8388608L) {
        v = -8388608L;
    }
    uint32_t u = (uint32_t)(int32_t)v;
    p[0] = (uint8_t)(u & 0xFFU);
    p[1] = (uint8_t)((u >> 8) & 0xFFU);
    p[2] = (uint8_t)((u >> 16) & 0xFFU);
}

typedef struct {
    const char *device;
    snd_pcm_uframes_t period_size;
    unsigned int periods;
    unsigned int duration_sec;
    int cpu_core;
    int rt_prio;
    unsigned int dsp_load;
} config_t;

static void print_usage(const char *prog) {
    fprintf(stderr,
            "Usage: %s [options]\n"
            "  --device <name>     ALSA PCM device (default: %s)\n"
            "  --period <frames>   Period size in frames, e.g. 64 or 128 (default: %lu)\n"
            "  --periods <count>   Number of periods (default: %u)\n"
            "  --duration <sec>    Test duration in seconds (default: %u)\n"
            "  --cpu <core>        Pin thread to CPU core (optional, e.g. 2)\n"
            "  --dsp-load <iters>  Dummy multiply iterations per frame (default: 0)\n"
            "  --rt-prio <prio>    SCHED_FIFO priority 1-99 (default: %d)\n"
            "  --help              Show this help\n",
            prog, DEFAULT_DEVICE, DEFAULT_PERIOD, DEFAULT_PERIODS,
            DEFAULT_DURATION, DEFAULT_RT_PRIO);
}

static int parse_args(int argc, char **argv, config_t *cfg) {
    cfg->device       = DEFAULT_DEVICE;
    cfg->period_size  = DEFAULT_PERIOD;
    cfg->periods      = DEFAULT_PERIODS;
    cfg->duration_sec = DEFAULT_DURATION;
    cfg->cpu_core     = -1;
    cfg->rt_prio      = DEFAULT_RT_PRIO;
    cfg->dsp_load     = 0;

    static const struct option long_opts[] = {
        {"device",   required_argument, NULL, 'd'},
        {"period",   required_argument, NULL, 'p'},
        {"periods",  required_argument, NULL, 'n'},
        {"duration", required_argument, NULL, 't'},
        {"cpu",      required_argument, NULL, 'c'},
        {"dsp-load", required_argument, NULL, 'l'},
        {"rt-prio",  required_argument, NULL, 'r'},
        {"help",     no_argument,       NULL, 'h'},
        {NULL,       0,                 NULL,  0 }
    };

    int opt;
    while ((opt = getopt_long(argc, argv, "d:p:n:t:c:l:r:h", long_opts, NULL)) != -1) {
        char *end = NULL;
        errno = 0;
        switch (opt) {
            case 'd':
                cfg->device = optarg;
                break;
            case 'p': {
                unsigned long val = strtoul(optarg, &end, 10);
                if (errno != 0 || end == optarg || *end != '\0' || val == 0) {
                    fprintf(stderr, "Error: invalid --period '%s'\n", optarg);
                    return -1;
                }
                cfg->period_size = (snd_pcm_uframes_t)val;
                break;
            }
            case 'n': {
                unsigned long val = strtoul(optarg, &end, 10);
                if (errno != 0 || end == optarg || *end != '\0' || val < 2) {
                    fprintf(stderr, "Error: invalid --periods '%s' (must be >= 2)\n", optarg);
                    return -1;
                }
                cfg->periods = (unsigned int)val;
                break;
            }
            case 't': {
                unsigned long val = strtoul(optarg, &end, 10);
                if (errno != 0 || end == optarg || *end != '\0' || val == 0) {
                    fprintf(stderr, "Error: invalid --duration '%s'\n", optarg);
                    return -1;
                }
                cfg->duration_sec = (unsigned int)val;
                break;
            }
            case 'c': {
                long val = strtol(optarg, &end, 10);
                if (errno != 0 || end == optarg || *end != '\0' || val < 0) {
                    fprintf(stderr, "Error: invalid --cpu '%s'\n", optarg);
                    return -1;
                }
                cfg->cpu_core = (int)val;
                break;
            }
            case 'l': {
                unsigned long val = strtoul(optarg, &end, 10);
                if (errno != 0 || end == optarg || *end != '\0') {
                    fprintf(stderr, "Error: invalid --dsp-load '%s'\n", optarg);
                    return -1;
                }
                cfg->dsp_load = (unsigned int)val;
                break;
            }
            case 'r': {
                long val = strtol(optarg, &end, 10);
                if (errno != 0 || end == optarg || *end != '\0' || val < 1 || val > 99) {
                    fprintf(stderr, "Error: invalid --rt-prio '%s' (must be 1-99)\n", optarg);
                    return -1;
                }
                cfg->rt_prio = (int)val;
                break;
            }
            case 'h':
                print_usage(argv[0]);
                return 1;
            default:
                print_usage(argv[0]);
                return -1;
        }
    }
    return 0;
}

static void configure_realtime(const config_t *cfg) {
    if (cfg->cpu_core >= 0) {
        cpu_set_t cpuset;
        CPU_ZERO(&cpuset);
        CPU_SET(cfg->cpu_core, &cpuset);
        if (sched_setaffinity(0, sizeof(cpuset), &cpuset) != 0) {
            fprintf(stderr, "[WARN] sched_setaffinity(cpu=%d) failed: %s\n",
                    cfg->cpu_core, strerror(errno));
        } else {
            printf("[RT] Pinned to CPU core %d\n", cfg->cpu_core);
        }
    }

    if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0) {
        fprintf(stderr, "[WARN] mlockall(MCL_CURRENT|MCL_FUTURE) failed: %s\n",
                strerror(errno));
    } else {
        printf("[RT] mlockall(MCL_CURRENT | MCL_FUTURE) enabled\n");
    }

    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = cfg->rt_prio;
    if (sched_setscheduler(0, SCHED_FIFO, &sp) != 0) {
        fprintf(stderr, "[WARN] sched_setscheduler(SCHED_FIFO, prio=%d) failed: %s\n",
                cfg->rt_prio, strerror(errno));
    } else {
        printf("[RT] SCHED_FIFO enabled (priority=%d)\n", cfg->rt_prio);
    }
}

static int configure_pcm(snd_pcm_t *handle,
                         const char *label,
                         unsigned int channels,
                         snd_pcm_uframes_t *period_size_io,
                         unsigned int *periods_io,
                         bool is_playback) {
    snd_pcm_hw_params_t *hw = NULL;
    snd_pcm_sw_params_t *sw = NULL;
    int err;

    snd_pcm_hw_params_alloca(&hw);
    snd_pcm_sw_params_alloca(&sw);

    if ((err = snd_pcm_hw_params_any(handle, hw)) < 0) {
        fprintf(stderr, "[ERR] %s: hw_params_any: %s\n", label, snd_strerror(err));
        return err;
    }
    if ((err = snd_pcm_hw_params_set_access(handle, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0) {
        fprintf(stderr, "[ERR] %s: set_access(RW_INTERLEAVED): %s\n", label, snd_strerror(err));
        return err;
    }
    if ((err = snd_pcm_hw_params_set_format(handle, hw, SND_PCM_FORMAT_S24_3LE)) < 0) {
        fprintf(stderr, "[ERR] %s: set_format(S24_3LE): %s\n", label, snd_strerror(err));
        return err;
    }

    unsigned int rate = SAMPLE_RATE;
    if ((err = snd_pcm_hw_params_set_rate_near(handle, hw, &rate, 0)) < 0) {
        fprintf(stderr, "[ERR] %s: set_rate_near(%u): %s\n", label, SAMPLE_RATE, snd_strerror(err));
        return err;
    }
    if (rate != SAMPLE_RATE) {
        fprintf(stderr, "[ERR] %s: sample rate mismatch (requested %u, got %u)\n",
                label, SAMPLE_RATE, rate);
        return -EINVAL;
    }

    if ((err = snd_pcm_hw_params_set_channels(handle, hw, channels)) < 0) {
        fprintf(stderr, "[ERR] %s: set_channels(%u): %s\n", label, channels, snd_strerror(err));
        return err;
    }

    snd_pcm_uframes_t period_size = *period_size_io;
    if ((err = snd_pcm_hw_params_set_period_size_near(handle, hw, &period_size, 0)) < 0) {
        fprintf(stderr, "[ERR] %s: set_period_size_near(%lu): %s\n",
                label, (unsigned long)period_size, snd_strerror(err));
        return err;
    }

    unsigned int periods = *periods_io;
    if ((err = snd_pcm_hw_params_set_periods_near(handle, hw, &periods, 0)) < 0) {
        fprintf(stderr, "[ERR] %s: set_periods_near(%u): %s\n", label, periods, snd_strerror(err));
        return err;
    }

    if ((err = snd_pcm_hw_params(handle, hw)) < 0) {
        fprintf(stderr, "[ERR] %s: hw_params apply: %s\n", label, snd_strerror(err));
        return err;
    }

    if ((err = snd_pcm_sw_params_current(handle, sw)) < 0) {
        fprintf(stderr, "[ERR] %s: sw_params_current: %s\n", label, snd_strerror(err));
        return err;
    }
    if ((err = snd_pcm_sw_params_set_avail_min(handle, sw, period_size)) < 0) {
        fprintf(stderr, "[ERR] %s: set_avail_min: %s\n", label, snd_strerror(err));
        return err;
    }
    if (is_playback) {
        snd_pcm_uframes_t start_thresh = period_size * (snd_pcm_uframes_t)periods;
        if ((err = snd_pcm_sw_params_set_start_threshold(handle, sw, start_thresh)) < 0) {
            fprintf(stderr, "[ERR] %s: set_start_threshold: %s\n", label, snd_strerror(err));
            return err;
        }
    }
    if ((err = snd_pcm_sw_params(handle, sw)) < 0) {
        fprintf(stderr, "[ERR] %s: sw_params apply: %s\n", label, snd_strerror(err));
        return err;
    }

    *period_size_io = period_size;
    *periods_io     = periods;

    printf("[ALSA] %s configured: %u Hz, S24_3LE, %u ch, period=%lu frames, periods=%u (buffer=%lu frames)\n",
           label, rate, channels, (unsigned long)period_size, periods,
           (unsigned long)(period_size * periods));
    return 0;
}

static int prefill_playback(snd_pcm_t *play,
                            const uint8_t *silence_buf,
                            snd_pcm_uframes_t period_size,
                            unsigned int periods) {
    for (unsigned int i = 0; i < periods; i++) {
        snd_pcm_sframes_t written = 0;
        while ((snd_pcm_uframes_t)written < period_size) {
            snd_pcm_sframes_t r = snd_pcm_writei(
                play,
                silence_buf + (size_t)written * PLAY_CHANNELS * BYTES_PER_SAMPLE,
                period_size - (snd_pcm_uframes_t)written);
            if (r == -EAGAIN) {
                continue;
            }
            if (r < 0) {
                return (int)r;
            }
            written += r;
        }
    }
    return 0;
}

static int recover_pcm(snd_pcm_t *handle, int err, uint64_t *xrun_counter) {
    if (err == -EPIPE) {
        (*xrun_counter)++;
        return snd_pcm_prepare(handle);
    }
    if (err == -ESTRPIPE) {
        int r;
        while ((r = snd_pcm_resume(handle)) == -EAGAIN) {
            struct timespec ts = {0, 1000000L}; /* 1 ms */
            nanosleep(&ts, NULL);
        }
        if (r < 0) {
            r = snd_pcm_prepare(handle);
        }
        return r;
    }
    return err;
}

volatile float g_dsp_dummy_sink = 0.0f;

static void process_dsp(const uint8_t *cap_buf,
                        uint8_t *play_buf,
                        snd_pcm_uframes_t frames,
                        unsigned int dsp_load) {
    const float inv_scale = 1.0f / 8388608.0f;
    float acc = 0.0f;

    for (snd_pcm_uframes_t i = 0; i < frames; i++) {
        const uint8_t *in_frame = cap_buf + (size_t)i * CAP_CHANNELS * BYTES_PER_SAMPLE;
        uint8_t *out_frame      = play_buf + (size_t)i * PLAY_CHANNELS * BYTES_PER_SAMPLE;

        float ch1 = (float)unpack_s24_3le(in_frame + 0 * BYTES_PER_SAMPLE) * inv_scale;
        float ch2 = (float)unpack_s24_3le(in_frame + 1 * BYTES_PER_SAMPLE) * inv_scale;
        float ch3 = (float)unpack_s24_3le(in_frame + 2 * BYTES_PER_SAMPLE) * inv_scale;

        float l = 0.5f * ch1 + 0.5f * ch2;
        float r = 0.5f * ch1 + 0.5f * ch3;

        if (dsp_load > 0U) {
            float d = l * 0.9997f + r * 0.0003f;
            for (unsigned int k = 0; k < dsp_load; k++) {
                d = d * 0.99991f + 0.00009f * ch1;
            }
            acc += d;
        }

        pack_s24_3le(out_frame + 0 * BYTES_PER_SAMPLE, l);
        pack_s24_3le(out_frame + 1 * BYTES_PER_SAMPLE, r);
    }

    if (dsp_load > 0U) {
        g_dsp_dummy_sink = acc;
    }
}

int main(int argc, char **argv) {
    config_t cfg;
    int parse_rc = parse_args(argc, argv, &cfg);
    if (parse_rc != 0) {
        return (parse_rc > 0) ? 0 : 2;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    printf("=== migry v6.0 Step 1 ALSA Duplex Soak Test ===\n");
    printf("Device=%s Period=%lu Periods=%u Duration=%us CPU=%d DSP-Load=%u RT-Prio=%d\n",
           cfg.device, (unsigned long)cfg.period_size, cfg.periods,
           cfg.duration_sec, cfg.cpu_core, cfg.dsp_load, cfg.rt_prio);
    fflush(stdout);

    configure_realtime(&cfg);

    snd_pcm_t *cap  = NULL;
    snd_pcm_t *play = NULL;
    int err;

    if ((err = snd_pcm_open(&cap, cfg.device, SND_PCM_STREAM_CAPTURE, 0)) < 0) {
        fprintf(stderr, "[ERR] Cannot open capture device '%s': %s\n",
                cfg.device, snd_strerror(err));
        return 2;
    }
    if ((err = snd_pcm_open(&play, cfg.device, SND_PCM_STREAM_PLAYBACK, 0)) < 0) {
        fprintf(stderr, "[ERR] Cannot open playback device '%s': %s\n",
                cfg.device, snd_strerror(err));
        snd_pcm_close(cap);
        return 2;
    }

    snd_pcm_uframes_t cap_period  = cfg.period_size;
    unsigned int      cap_periods = cfg.periods;
    snd_pcm_uframes_t play_period  = cfg.period_size;
    unsigned int      play_periods = cfg.periods;

    if (configure_pcm(cap, "Capture", CAP_CHANNELS, &cap_period, &cap_periods, false) < 0 ||
        configure_pcm(play, "Playback", PLAY_CHANNELS, &play_period, &play_periods, true) < 0) {
        snd_pcm_close(play);
        snd_pcm_close(cap);
        return 2;
    }

    if (cap_period != play_period) {
        fprintf(stderr, "[ERR] Period size mismatch: capture=%lu, playback=%lu\n",
                (unsigned long)cap_period, (unsigned long)play_period);
        snd_pcm_close(play);
        snd_pcm_close(cap);
        return 2;
    }

    snd_pcm_uframes_t period_size = cap_period;
    size_t cap_bytes  = (size_t)period_size * CAP_CHANNELS * BYTES_PER_SAMPLE;
    size_t play_bytes = (size_t)period_size * PLAY_CHANNELS * BYTES_PER_SAMPLE;

    uint8_t *cap_buf     = (uint8_t *)calloc(1, cap_bytes);
    uint8_t *play_buf    = (uint8_t *)calloc(1, play_bytes);
    uint8_t *silence_buf = (uint8_t *)calloc(1, play_bytes);
    if (!cap_buf || !play_buf || !silence_buf) {
        fprintf(stderr, "[ERR] Failed to allocate audio buffers\n");
        free(cap_buf);
        free(play_buf);
        free(silence_buf);
        snd_pcm_close(play);
        snd_pcm_close(cap);
        return 2;
    }

    if ((err = snd_pcm_prepare(cap)) < 0 || (err = snd_pcm_prepare(play)) < 0) {
        fprintf(stderr, "[ERR] snd_pcm_prepare failed: %s\n", snd_strerror(err));
        goto cleanup_error;
    }

    if ((err = prefill_playback(play, silence_buf, period_size, play_periods)) < 0) {
        fprintf(stderr, "[ERR] Playback prefill failed: %s\n", snd_strerror(err));
        goto cleanup_error;
    }

    if ((err = snd_pcm_start(cap)) < 0 && err != -EBADFD) {
        fprintf(stderr, "[ERR] Capture start failed: %s\n", snd_strerror(err));
        goto cleanup_error;
    }

    const uint64_t start_ns    = monotonic_ns();
    const uint64_t duration_ns = (uint64_t)cfg.duration_sec * 1000000000ULL;
    uint64_t next_report_ns    = start_ns + REPORT_INTERVAL_NS;

    uint64_t cap_xruns  = 0;
    uint64_t play_xruns = 0;

    uint64_t total_loops    = 0;
    uint64_t total_proc_ns  = 0;
    uint64_t total_max_ns   = 0;

    uint64_t win_loops      = 0;
    uint64_t win_proc_ns    = 0;
    uint64_t win_max_ns     = 0;

    printf("[RUN] Starting soak test for %u seconds (budget=%.1f us/period)...\n",
           cfg.duration_sec, ((double)period_size * 1e6) / (double)SAMPLE_RATE);
    fflush(stdout);

    while (!g_stop) {
        uint64_t now_ns = monotonic_ns();
        if (now_ns - start_ns >= duration_ns) {
            break;
        }

        /* 1. Capture one full period */
        snd_pcm_uframes_t frames_read = 0;
        bool cap_failed = false;
        while (frames_read < period_size && !g_stop) {
            snd_pcm_sframes_t r = snd_pcm_readi(
                cap,
                cap_buf + (size_t)frames_read * CAP_CHANNELS * BYTES_PER_SAMPLE,
                period_size - frames_read);
            if (r == -EAGAIN) {
                continue;
            }
            if (r < 0) {
                int rec = recover_pcm(cap, (int)r, &cap_xruns);
                if (rec < 0) {
                    fprintf(stderr, "[ERR] Capture unrecoverable error: %s\n", snd_strerror(rec));
                    cap_failed = true;
                    break;
                }
                frames_read = 0;
                continue;
            }
            frames_read += (snd_pcm_uframes_t)r;
        }
        if (cap_failed || g_stop) {
            if (cap_failed) {
                cap_xruns++;
            }
            break;
        }

        /* Measure active loop processing time (DSP + playback write) */
        uint64_t t_proc_start = monotonic_ns();

        /* 2. DSP 3in -> 2out mixing + optional dummy multiply load */
        process_dsp(cap_buf, play_buf, period_size, cfg.dsp_load);

        /* 3. Playback one full period */
        snd_pcm_uframes_t frames_written = 0;
        bool play_failed = false;
        while (frames_written < period_size && !g_stop) {
            snd_pcm_sframes_t w = snd_pcm_writei(
                play,
                play_buf + (size_t)frames_written * PLAY_CHANNELS * BYTES_PER_SAMPLE,
                period_size - frames_written);
            if (w == -EAGAIN) {
                continue;
            }
            if (w < 0) {
                int rec = recover_pcm(play, (int)w, &play_xruns);
                if (rec < 0) {
                    fprintf(stderr, "[ERR] Playback unrecoverable error: %s\n", snd_strerror(rec));
                    play_failed = true;
                    break;
                }
                /* Re-prime playback buffer after XRUN recovery */
                (void)prefill_playback(play, silence_buf, period_size, play_periods - 1U);
                frames_written = 0;
                continue;
            }
            frames_written += (snd_pcm_uframes_t)w;
        }
        if (play_failed) {
            play_xruns++;
            break;
        }

        uint64_t t_proc_end = monotonic_ns();
        uint64_t proc_ns    = t_proc_end - t_proc_start;

        total_loops++;
        total_proc_ns += proc_ns;
        if (proc_ns > total_max_ns) {
            total_max_ns = proc_ns;
        }

        win_loops++;
        win_proc_ns += proc_ns;
        if (proc_ns > win_max_ns) {
            win_max_ns = proc_ns;
        }

        if (t_proc_end >= next_report_ns) {
            double elapsed_s = (double)(t_proc_end - start_ns) / 1e9;
            double win_avg_us = (win_loops > 0) ? ((double)win_proc_ns / (double)win_loops) / 1000.0 : 0.0;
            double win_max_us = (double)win_max_ns / 1000.0;
            printf("[STAT] t=%6.1fs/%us | cap_xrun=%llu play_xrun=%llu | win_avg=%.1f us win_max=%.1f us | loops=%llu\n",
                   elapsed_s, cfg.duration_sec,
                   (unsigned long long)cap_xruns, (unsigned long long)play_xruns,
                   win_avg_us, win_max_us, (unsigned long long)total_loops);
            fflush(stdout);

            win_loops   = 0;
            win_proc_ns = 0;
            win_max_ns  = 0;
            next_report_ns += REPORT_INTERVAL_NS;
            while (next_report_ns <= t_proc_end) {
                next_report_ns += REPORT_INTERVAL_NS;
            }
        }
    }

    uint64_t end_ns    = monotonic_ns();
    double elapsed_s   = (double)(end_ns - start_ns) / 1e9;
    double avg_us      = (total_loops > 0) ? ((double)total_proc_ns / (double)total_loops) / 1000.0 : 0.0;
    double max_us      = (double)total_max_ns / 1000.0;
    uint64_t sum_xruns = cap_xruns + play_xruns;
    bool passed        = (sum_xruns == 0ULL) && (!g_stop || elapsed_s >= (double)cfg.duration_sec);

    printf("\n=== SOAK TEST RESULT ===\n");
    printf("STATUS=%s\n", passed ? "PASS" : "FAIL");
    printf("ELAPSED_SEC=%.1f\n", elapsed_s);
    printf("TOTAL_LOOPS=%llu\n", (unsigned long long)total_loops);
    printf("CAP_XRUN=%llu\n", (unsigned long long)cap_xruns);
    printf("PLAY_XRUN=%llu\n", (unsigned long long)play_xruns);
    printf("TOTAL_XRUN=%llu\n", (unsigned long long)sum_xruns);
    printf("AVG_LOOP_US=%.2f\n", avg_us);
    printf("MAX_LOOP_US=%.2f\n", max_us);
    fflush(stdout);

    snd_pcm_drop(play);
    snd_pcm_drop(cap);
    snd_pcm_close(play);
    snd_pcm_close(cap);
    free(cap_buf);
    free(play_buf);
    free(silence_buf);

    return (sum_xruns == 0ULL && passed) ? 0 : 1;

cleanup_error:
    free(cap_buf);
    free(play_buf);
    free(silence_buf);
    snd_pcm_close(play);
    snd_pcm_close(cap);
    return 2;
}

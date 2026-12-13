#ifndef MIGRY_SHM_IPC_H
#define MIGRY_SHM_IPC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#include <atomic>
using migry_atomic_u32 = std::atomic<uint32_t>;
#else
#include <stdatomic.h>
typedef _Atomic uint32_t migry_atomic_u32;
#endif

#define MIGRY_SHM_NAME     "/migry_rt"
#define MIGRY_SHM_MAGIC    0x4D475259u  /* 'MGRY' */
#define MIGRY_SHM_VERSION  1u
#define MIGRY_MAX_PARAMS   128u

/* ParamBlock flags bitmask */
#define MIGRY_FLAG_BYPASS        (1u << 0)
#define MIGRY_FLAG_TUNER_ACTIVE  (1u << 1)
#define MIGRY_FLAG_LIMITER_ON    (1u << 2)

/* MeterBlock clip_mask bitmask */
#define MIGRY_CLIP_IN1           (1u << 0)
#define MIGRY_CLIP_IN2           (1u << 1)
#define MIGRY_CLIP_IN3           (1u << 2)
#define MIGRY_CLIP_OUT_L         (1u << 3)
#define MIGRY_CLIP_OUT_R         (1u << 4)

/* Tuner invalid MIDI note sentinel */
#define MIGRY_TUNER_NOTE_INVALID 0xFFu

/* Writer: migry-ctrl / Reader: migry-dsp (RT thread) */
typedef struct __attribute__((aligned(64))) {
    migry_atomic_u32 seq;               /* SeqLock: even=stable, odd=writing */
    uint32_t         revision;          /* State JSON revision */
    uint32_t         flags;             /* bit0=bypass, bit1=tuner_active, bit2=limiter_on */
    uint32_t         reserved;
    float            params[MIGRY_MAX_PARAMS];
} migry_param_block_t;

/* Writer: migry-dsp (RT thread) / Reader: migry-ctrl */
typedef struct __attribute__((aligned(64))) {
    migry_atomic_u32 seq;               /* SeqLock: even=stable, odd=writing */
    float            in_peak_db[3];     /* CH1, CH2, CH3 (-96.0 .. 0.0 dBFS) */
    float            out_peak_db[2];    /* OUT_L, OUT_R  (-96.0 .. 0.0 dBFS) */
    uint32_t         clip_mask;         /* bit0..2=IN1..3, bit3..4=OUT_L/R */
    uint8_t          tuner_valid;       /* 0=no signal, 1=locked */
    uint8_t          tuner_note;        /* MIDI note 0..127 (0xFF=invalid) */
    int8_t           tuner_cents;       /* -50 .. +50 cents */
    uint8_t          cpu_load_pct;      /* 0 .. 100 % */
    float            tuner_freq_hz;     /* Detected pitch frequency (Hz) */
    uint32_t         xrun_count;        /* Cumulative ALSA XRUN count since start */
    uint64_t         dsp_heartbeat_ms;  /* Monotonic ms timestamp (watchdog) */
} migry_meter_block_t;

typedef struct {
    uint32_t            magic;          /* MIGRY_SHM_MAGIC */
    uint32_t            version;        /* MIGRY_SHM_VERSION */
    uint32_t            sample_rate;    /* 48000 */
    uint32_t            period_frames;  /* 64 or 128 */
    uint8_t             _pad[48];       /* 64-byte cacheline alignment */
    migry_param_block_t param_block;
    migry_meter_block_t meter_block;
} migry_shm_layout_t;

/* Compile-time ABI layout verification (PROTOCOL.md Section 4.1) */
#if defined(__cplusplus)
static_assert(sizeof(migry_atomic_u32) == 4, "migry_atomic_u32 must be 4 bytes");
static_assert(alignof(migry_param_block_t) == 64, "migry_param_block_t must be 64-byte aligned");
static_assert(sizeof(migry_param_block_t) == 576, "migry_param_block_t must be 576 bytes");
static_assert(alignof(migry_meter_block_t) == 64, "migry_meter_block_t must be 64-byte aligned");
static_assert(sizeof(migry_meter_block_t) == 64, "migry_meter_block_t must be 64 bytes");
static_assert(offsetof(migry_shm_layout_t, param_block) == 64, "param_block must start at offset 64");
static_assert(offsetof(migry_shm_layout_t, meter_block) == 640, "meter_block must start at offset 640");
static_assert(sizeof(migry_shm_layout_t) == 704, "migry_shm_layout_t must be 704 bytes");
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(migry_atomic_u32) == 4, "migry_atomic_u32 must be 4 bytes");
_Static_assert(_Alignof(migry_param_block_t) == 64, "migry_param_block_t must be 64-byte aligned");
_Static_assert(sizeof(migry_param_block_t) == 576, "migry_param_block_t must be 576 bytes");
_Static_assert(_Alignof(migry_meter_block_t) == 64, "migry_meter_block_t must be 64-byte aligned");
_Static_assert(sizeof(migry_meter_block_t) == 64, "migry_meter_block_t must be 64 bytes");
_Static_assert(offsetof(migry_shm_layout_t, param_block) == 64, "param_block must start at offset 64");
_Static_assert(offsetof(migry_shm_layout_t, meter_block) == 640, "meter_block must start at offset 640");
_Static_assert(sizeof(migry_shm_layout_t) == 704, "migry_shm_layout_t must be 704 bytes");
#endif

/* ParamBlock.params[0..127] fixed index allocation (PROTOCOL.md Section 1.2 & 4.1) */
enum {
    /* 0..15: CH1 Basic, NAM, IR, Gate & Tone EQ */
    MIGRY_P_CH1_MUTE          = 0,   /* 0.0=active, 1.0=muted */
    MIGRY_P_CH1_INPUT_GAIN_DB = 1,   /* -24.0 .. +24.0 dB (default 0.0) */
    MIGRY_P_CH1_NAM_ENABLED   = 2,   /* 0.0 / 1.0 */
    MIGRY_P_CH1_NAM_IN_TRIM   = 3,   /* -18.0 .. +18.0 dB (default 0.0) */
    MIGRY_P_CH1_NAM_OUT_LVL   = 4,   /* -24.0 .. +24.0 dB (default 0.0) */
    MIGRY_P_CH1_IR_ENABLED    = 5,   /* 0.0 / 1.0 */
    MIGRY_P_CH1_IR_LEVEL_DB   = 6,   /* -24.0 .. +12.0 dB (default 0.0) */
    MIGRY_P_CH1_IR_LOW_CUT    = 7,   /* 20.0 .. 500.0 Hz (default 80.0) */
    MIGRY_P_CH1_IR_HIGH_CUT   = 8,   /* 2000.0 .. 20000.0 Hz (default 8500.0) */
    MIGRY_P_CH1_LEVEL_DB      = 9,   /* -60.0 .. +12.0 dB (default 0.0) */
    MIGRY_P_CH1_PAN           = 10,  /* -1.0 .. +1.0 (default 0.0) */
    MIGRY_P_CH1_GATE_THRESH   = 11,  /* -96.0 .. -20.0 dB (default -96.0 = off) */
    MIGRY_P_CH1_EQ_LOW_DB     = 12,  /* -12.0 .. +12.0 dB (default 0.0) */
    MIGRY_P_CH1_EQ_MID_DB     = 13,  /* -12.0 .. +12.0 dB (default 0.0) */
    MIGRY_P_CH1_EQ_MID_FREQ   = 14,  /* 200.0 .. 4000.0 Hz (default 800.0) */
    MIGRY_P_CH1_EQ_HIGH_DB    = 15,  /* -12.0 .. +12.0 dB (default 0.0) */

    /* 16..23: CH1 FX0 Compressor */
    MIGRY_P_FX0_ENABLED       = 16,  /* 0.0 / 1.0 */
    MIGRY_P_FX0_THRESHOLD_DB  = 17,  /* -48.0 .. 0.0 dB (default -18.0) */
    MIGRY_P_FX0_RATIO         = 18,  /* 1.0 .. 20.0 (default 4.0) */
    MIGRY_P_FX0_ATTACK_MS     = 19,  /* 0.5 .. 100.0 ms (default 10.0) */
    MIGRY_P_FX0_RELEASE_MS    = 20,  /* 10.0 .. 500.0 ms (default 80.0) */
    MIGRY_P_FX0_MAKEUP_DB     = 21,  /* 0.0 .. 24.0 dB (default 3.0) */

    /* 24..31: CH1 FX1 Drive */
    MIGRY_P_FX1_ENABLED       = 24,  /* 0.0 / 1.0 */
    MIGRY_P_FX1_DRIVE         = 25,  /* 0.0 .. 1.0 (default 0.45) */
    MIGRY_P_FX1_TONE          = 26,  /* 0.0 .. 1.0 (default 0.55) */
    MIGRY_P_FX1_LEVEL         = 27,  /* 0.0 .. 1.0 (default 0.70) */
    MIGRY_P_FX1_MIX           = 28,  /* 0.0 .. 1.0 (default 1.0) */

    /* 32..39: CH1 FX2 Mod (Stereo Chorus/Flanger) */
    MIGRY_P_FX2_ENABLED       = 32,  /* 0.0 / 1.0 */
    MIGRY_P_FX2_MODE          = 33,  /* 0=Chorus, 1=Flanger (default 0) */
    MIGRY_P_FX2_RATE_HZ       = 34,  /* 0.1 .. 10.0 Hz (default 0.8) */
    MIGRY_P_FX2_DEPTH         = 35,  /* 0.0 .. 1.0 (default 0.35) */
    MIGRY_P_FX2_MIX           = 36,  /* 0.0 .. 1.0 (default 0.30) */

    /* 40..47: CH1 FX3 Delay & Reverb */
    MIGRY_P_FX3_ENABLED       = 40,  /* 0.0 / 1.0 */
    MIGRY_P_FX3_DELAY_MS      = 41,  /* 20.0 .. 1000.0 ms (default 380.0) */
    MIGRY_P_FX3_FEEDBACK      = 42,  /* 0.0 .. 0.90 (default 0.30) */
    MIGRY_P_FX3_DELAY_MIX     = 43,  /* 0.0 .. 1.0 (default 0.22) */
    MIGRY_P_FX3_REVERB_DECAY  = 44,  /* 0.0 .. 0.95 (default 0.45) */
    MIGRY_P_FX3_REVERB_MIX    = 45,  /* 0.0 .. 1.0 (default 0.25) */

    /* 48..63: CH2 Vocal/Acoustic EQ, HPF, Comp & Mix */
    MIGRY_P_CH2_MUTE          = 48,  /* 0.0 / 1.0 */
    MIGRY_P_CH2_INPUT_GAIN_DB = 49,  /* -24.0 .. +24.0 dB (default 0.0) */
    MIGRY_P_CH2_EQ_LOW_DB     = 50,  /* -12.0 .. +12.0 dB (default 0.0) */
    MIGRY_P_CH2_EQ_MID_DB     = 51,  /* -12.0 .. +12.0 dB (default 0.0) */
    MIGRY_P_CH2_EQ_MID_FREQ   = 52,  /* 200.0 .. 4000.0 Hz (default 800.0) */
    MIGRY_P_CH2_EQ_HIGH_DB    = 53,  /* -12.0 .. +12.0 dB (default 0.0) */
    MIGRY_P_CH2_SEND_FX_DB    = 54,  /* -60.0 .. 0.0 dB (default -60.0) */
    MIGRY_P_CH2_LEVEL_DB      = 55,  /* -60.0 .. +12.0 dB (default 0.0) */
    MIGRY_P_CH2_PAN           = 56,  /* -1.0 .. +1.0 (default 0.0) */
    MIGRY_P_CH2_HPF_HZ        = 57,  /* 20.0 .. 300.0 Hz (default 80.0) */
    MIGRY_P_CH2_COMP_ENABLED  = 58,  /* 0.0 / 1.0 (default 0.0) */

    /* 64..79: CH3 Aux/Backing EQ & Mix */
    MIGRY_P_CH3_MUTE          = 64,  /* 0.0 / 1.0 */
    MIGRY_P_CH3_INPUT_GAIN_DB = 65,  /* -24.0 .. +24.0 dB (default 0.0) */
    MIGRY_P_CH3_EQ_LOW_DB     = 66,  /* -12.0 .. +12.0 dB (default 0.0) */
    MIGRY_P_CH3_EQ_MID_DB     = 67,  /* -12.0 .. +12.0 dB (default 0.0) */
    MIGRY_P_CH3_EQ_MID_FREQ   = 68,  /* 200.0 .. 4000.0 Hz (default 1000.0) */
    MIGRY_P_CH3_EQ_HIGH_DB    = 69,  /* -12.0 .. +12.0 dB (default 0.0) */
    MIGRY_P_CH3_SEND_FX_DB    = 70,  /* -60.0 .. 0.0 dB (default -60.0) */
    MIGRY_P_CH3_LEVEL_DB      = 71,  /* -60.0 .. +12.0 dB (default 0.0) */
    MIGRY_P_CH3_PAN           = 72,  /* -1.0 .. +1.0 (default 0.0) */

    /* 80..95: Master */
    MIGRY_P_MASTER_OUT_DB     = 80,  /* -60.0 .. +6.0 dB (default -6.0) */
    MIGRY_P_MASTER_LIM_CEIL   = 81,  /* -6.0 .. 0.0 dBFS (default -1.0) */
    MIGRY_P_MASTER_HP_DB      = 82   /* -60.0 .. 0.0 dB (default -6.0) */
    /* 96..127: Phase 2/3 extension reserved */
};

/* Linear meter mapping matching PROTOCOL.md Section 3.2: -96 dBFS -> 0, 0 dBFS -> 255 */
static inline uint8_t migry_db_to_meter_u8(float db) {
    if (db <= -96.0f) {
        return 0u;
    }
    if (db >= 0.0f) {
        return 255u;
    }
    float scaled = ((db + 96.0f) / 96.0f) * 255.0f + 0.5f;
    if (scaled < 0.0f) {
        return 0u;
    }
    if (scaled > 255.0f) {
        return 255u;
    }
    return (uint8_t)scaled;
}

#endif /* MIGRY_SHM_IPC_H */

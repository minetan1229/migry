# migry-dsp (`software/migry_dsp/`)

Real-time C++17 3-channel audio DSP engine for **migry v6.0** on Raspberry Pi 4B (`48 kHz / 24-bit S24_3LE`, 3ch IN / 2ch OUT, zero heap allocations on the real-time audio thread).

## Architecture

- **Audio Thread (`SCHED_FIFO`, CPU 2/3)**:
  - Reads interleaved `S24_3LE` 3ch capture frames (`hw:migry` via ALSA direct or `--dummy` real-time software backend).
  - Lock-free wait-free SeqLock read of `migry_param_block_t` from POSIX shared memory (`/dev/shm/migry_rt`).
  - Fixed 3-channel signal path:
    - **CH1 (Guitar/Bass)**: Input Gain → Chromatic Tuner tap → Noise Gate → FX0 Compressor → FX1 2x-Oversampled Asymmetric Tube Drive → NAM (`NamHook` with 15 ms atomic crossfade) → Cab IR Convolver (built-in 2x12 cab IR or loaded 48 kHz WAV with 15 ms atomic crossfade + HPF/LPF) → 3-Band EQ → FX2 Stereo Chorus/Flanger → FX3 Stereo Delay + Stereo Reverb → Level/Pan.
    - **CH2 (Vocal/Acoustic)**: Input Gain → HPF → Optional Compressor → 3-Band EQ → FX3 Send → Level/Pan.
    - **CH3 (Aux/Backing)**: Input Gain → 3-Band EQ → FX3 Send → Level/Pan.
    - **Master Bus**: 3ch stereo sum → Master Gain → Smooth Bypass Fade → Soft Limiter (`-0.3 dBFS` ceiling, NaN/Inf safe).
  - Writes 20 Hz peak meters (`in1..3`, `out_l/r`), clip mask, YIN chromatic tuner (`note`, `cents`, `freq_hz`), CPU load, XRUN count, and monotonic heartbeat to `migry_meter_block_t` via lock-free SeqLock.
- **Non-RT Worker Thread (`SCHED_OTHER`)**:
  - Serves newline-delimited JSON-RPC 2.0 on `/run/migry-dsp.sock` (`load_nam`, `load_ir`, `set_bypass`, `get_status`).
  - Performs all `.nam` / `.wav` file I/O and memory allocation off the RT thread, swapping pointers atomically and reclaiming retired instances safely.

## Build & Install

```bash
cmake -S software/migry_dsp -B build_dsp -DCMAKE_BUILD_TYPE=Release
cmake --build build_dsp -j
ctest --test-dir build_dsp --output-on-failure
sudo cmake --install build_dsp   # Installs /usr/local/bin/migry-dsp
```

ALSA (`libasound2-dev`) is auto-detected by CMake (`MIGRY_ENABLE_ALSA`). When absent, `migry-dsp` builds cleanly with the `--dummy` software backend.

## CLI Options

```text
--device <name>     ALSA PCM device (default: hw:migry)
--period <frames>   Period size in frames (default: 128, range 32..512)
--shm-name <name>   POSIX shared memory name (default: /migry_rt)
--socket <path>     Unix Domain Socket path (default: /run/migry-dsp.sock)
--dummy             Run real-time-paced software dummy backend (no ALSA required)
--dummy-sine <hz>   Generate CH1 test sine wave in dummy mode
--no-mlock          Skip mlockall(MCL_CURRENT | MCL_FUTURE)
```

## Shared Memory Parameter Map (`include/migry_shm_ipc.h`)

| Index Range | Section |
| :--- | :--- |
| `0..15` | CH1 Mute, Input Gain, NAM, IR, Level, Pan, Gate, 3-Band EQ |
| `16..23` | CH1 FX0 Compressor (`enabled`, `threshold_db`, `ratio`, `attack_ms`, `release_ms`, `makeup_db`) |
| `24..31` | CH1 FX1 Drive (`enabled`, `drive`, `tone`, `level`, `mix`) |
| `32..39` | CH1 FX2 Mod (`enabled`, `mode`, `rate_hz`, `depth`, `mix`) |
| `40..47` | CH1 FX3 Delay/Reverb (`enabled`, `delay_ms`, `feedback`, `delay_mix`, `reverb_decay`, `reverb_mix`) |
| `48..63` | CH2 Mute, Input Gain, 3-Band EQ, FX Send, Level, Pan, HPF, Comp |
| `64..79` | CH3 Mute, Input Gain, 3-Band EQ, FX Send, Level, Pan |
| `80..95` | Master Output Level, Limiter Ceiling, Headphone Level |
| `96..127` | Reserved for Phase 2/3 |

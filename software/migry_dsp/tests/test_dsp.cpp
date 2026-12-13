#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <vector>

#include "dsp_blocks.hpp"
#include "migry_shm_ipc.h"
#include "rpc_server.hpp"
#include "shm_ipc.hpp"

namespace {

int g_passed = 0;
int g_failed = 0;

#define CHECK(cond, msg)                                                              \
    do {                                                                              \
        if (cond) {                                                                   \
            ++g_passed;                                                               \
        } else {                                                                      \
            ++g_failed;                                                               \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " << (msg)    \
                      << " (" #cond ")\n";                                            \
        }                                                                             \
    } while (0)

void write_le16(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void write_le32(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

bool write_test_wav_24bit(const std::string& path, uint32_t sample_rate, const std::vector<float>& samples) {
    std::vector<uint8_t> data_bytes(samples.size() * 3u);
    migry::float_to_s24_3le(samples.data(), data_bytes.data(), samples.size());

    uint32_t data_sz = static_cast<uint32_t>(data_bytes.size());
    uint32_t riff_sz = 36u + data_sz;

    std::vector<uint8_t> wav;
    wav.reserve(44u + data_sz);
    wav.insert(wav.end(), {'R', 'I', 'F', 'F'});
    write_le32(wav, riff_sz);
    wav.insert(wav.end(), {'W', 'A', 'V', 'E'});
    wav.insert(wav.end(), {'f', 'm', 't', ' '});
    write_le32(wav, 16u);                  /* PCM fmt chunk size */
    write_le16(wav, 1u);                   /* PCM integer */
    write_le16(wav, 1u);                   /* Mono */
    write_le32(wav, sample_rate);          /* Sample rate */
    write_le32(wav, sample_rate * 3u);     /* Byte rate */
    write_le16(wav, 3u);                   /* Block align */
    write_le16(wav, 24u);                  /* Bits per sample */
    wav.insert(wav.end(), {'d', 'a', 't', 'a'});
    write_le32(wav, data_sz);
    wav.insert(wav.end(), data_bytes.begin(), data_bytes.end());

    std::ofstream ofs(path, std::ios::binary);
    if (!ofs.is_open()) return false;
    ofs.write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
    return ofs.good();
}

std::string send_uds_rpc(const std::string& sock_path, const std::string& req_json) {
    int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return "";

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, sock_path.c_str(), sizeof(addr.sun_path) - 1u);

    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return "";
    }

    std::string payload = req_json + "\n";
    ssize_t w = ::send(fd, payload.data(), payload.size(), 0);
    if (w <= 0) {
        ::close(fd);
        return "";
    }

    std::string resp;
    char buf[512];
    while (true) {
        ssize_t r = ::recv(fd, buf, sizeof(buf), 0);
        if (r <= 0) break;
        resp.append(buf, static_cast<size_t>(r));
        if (resp.find('\n') != std::string::npos) break;
    }
    ::close(fd);
    while (!resp.empty() && (resp.back() == '\n' || resp.back() == '\r')) {
        resp.pop_back();
    }
    return resp;
}

/* 1. SHM ABI & POSIX shm SeqLock round-trip */
void test_shm_ipc() {
    std::cout << "[TEST] SHM layout & POSIX SeqLock round-trip...\n";
    CHECK(MIGRY_SHM_MAGIC == 0x4D475259u, "SHM magic matches 'MGRY'");
    CHECK(MIGRY_SHM_VERSION == 1u, "SHM version is 1");
    CHECK(sizeof(migry_shm_layout_t) == 704u, "SHM layout is 704 bytes");

    std::string shm_name = "/migry_rt_test_" + std::to_string(::getpid());
    std::string err;

    migry::ShmIpc server_shm;
    CHECK(server_shm.open_or_create(shm_name, 48000u, 128u, err), "SHM open_or_create succeeds");
    CHECK(server_shm.raw() != nullptr && server_shm.raw()->magic == MIGRY_SHM_MAGIC, "SHM header magic valid");

    migry::ShmIpc client_shm;
    CHECK(client_shm.attach_existing(shm_name, err), "SHM attach_existing succeeds");

    /* Write params from client, read from server RT thread */
    auto p_in = migry::ParamSnapshot::make_defaults();
    p_in.revision = 42u;
    p_in.flags    = MIGRY_FLAG_LIMITER_ON | MIGRY_FLAG_TUNER_ACTIVE;
    p_in.params[MIGRY_P_FX1_DRIVE]     = 0.77f;
    p_in.params[MIGRY_P_MASTER_OUT_DB] = -3.5f;
    client_shm.write_params(p_in);

    migry::ParamSnapshot p_out;
    CHECK(server_shm.read_params_rt(p_out), "RT SeqLock read_params_rt succeeds");
    CHECK(p_out.revision == 42u, "Param revision matches");
    CHECK(p_out.flags == p_in.flags, "Param flags match");
    CHECK(std::fabs(p_out.params[MIGRY_P_FX1_DRIVE] - 0.77f) < 1e-6f, "FX1 drive param round-trip");
    CHECK(std::fabs(p_out.params[MIGRY_P_MASTER_OUT_DB] - (-3.5f)) < 1e-6f, "Master out dB round-trip");

    /* Write meters from server RT thread, read from client */
    migry::MeterSnapshot m_in;
    m_in.in_peak_db       = {-12.0f, -24.0f, -96.0f};
    m_in.out_peak_db      = {-6.0f, -6.5f};
    m_in.clip_mask        = MIGRY_CLIP_IN1;
    m_in.tuner_valid      = 1u;
    m_in.tuner_note       = 69u;
    m_in.tuner_cents      = -1;
    m_in.tuner_freq_hz    = 439.75f;
    m_in.cpu_load_pct     = 28u;
    m_in.xrun_count       = 0u;
    m_in.dsp_heartbeat_ms = 123456u;
    server_shm.write_meters_rt(m_in);

    migry::MeterSnapshot m_out;
    CHECK(client_shm.read_meters(m_out), "SeqLock read_meters succeeds");
    CHECK(std::fabs(m_out.in_peak_db[0] - (-12.0f)) < 1e-5f, "Meter in1 dB matches");
    CHECK(m_out.tuner_note == 69u && m_out.tuner_cents == -1, "Meter tuner matches");
    CHECK(m_out.cpu_load_pct == 28u && m_out.dsp_heartbeat_ms == 123456u, "Meter sys matches");
    CHECK(migry_db_to_meter_u8(-96.0f) == 0u, "Meter u8 -96 dBFS == 0");
    CHECK(migry_db_to_meter_u8(0.0f) == 255u, "Meter u8 0 dBFS == 255");
    CHECK(migry_db_to_meter_u8(-48.0f) == 128u, "Meter u8 -48 dBFS == 128");

    client_shm.close(false);
    server_shm.close(true);
}

/* 2. S24_3LE <-> float32 exactness */
void test_s24_3le_conversion() {
    std::cout << "[TEST] S24_3LE <-> float32 conversion exactness...\n";
    const float inputs[7] = {
        0.0f,
        0.5f,
        -0.5f,
        0.99999988f,
        -1.0f,
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity()
    };
    uint8_t packed[7 * 3] = {};
    float unpacked[7]     = {};

    migry::float_to_s24_3le(inputs, packed, 7);
    migry::s24_3le_to_float(packed, unpacked, 7);

    CHECK(unpacked[0] == 0.0f, "0.0 exact");
    CHECK(std::fabs(unpacked[1] - 0.5f) < 1e-6f, "+0.5 exact within 24-bit LSB");
    CHECK(std::fabs(unpacked[2] - (-0.5f)) < 1e-6f, "-0.5 exact within 24-bit LSB");
    CHECK(std::fabs(unpacked[3] - 1.0f) < 1e-5f, "+1.0 exact within 24-bit LSB");
    CHECK(std::fabs(unpacked[4] - (-1.0f)) < 1e-6f, "-1.0 exact");
    CHECK(std::isfinite(unpacked[5]) && unpacked[5] == 0.0f, "NaN sanitized to 0.0");
    CHECK(std::isfinite(unpacked[6]) && unpacked[6] == 0.0f, "Inf sanitized to 0.0");

    /* 3ch deinterleave + 2ch interleave check */
    constexpr uint32_t kN = 4;
    float src3[kN * 3] = {
        0.1f, 0.2f, 0.3f,
        -0.1f, -0.2f, -0.3f,
        0.5f, -0.5f, 0.25f,
        0.0f, 0.75f, -0.75f
    };
    uint8_t raw3[kN * 9] = {};
    migry::float_to_s24_3le(src3, raw3, kN * 3);

    float c1[kN], c2[kN], c3[kN];
    migry::deinterleave_3ch_s24_3le(raw3, c1, c2, c3, kN);
    CHECK(std::fabs(c1[2] - 0.5f) < 1e-6f, "Deinterleave CH1 matches");
    CHECK(std::fabs(c2[2] - (-0.5f)) < 1e-6f, "Deinterleave CH2 matches");
    CHECK(std::fabs(c3[3] - (-0.75f)) < 1e-6f, "Deinterleave CH3 matches");

    uint8_t raw2[kN * 6] = {};
    migry::interleave_2ch_s24_3le(c1, c2, raw2, kN);
    float out2[kN * 2] = {};
    migry::s24_3le_to_float(raw2, out2, kN * 2);
    CHECK(std::fabs(out2[4] - 0.5f) < 1e-6f && std::fabs(out2[5] - (-0.5f)) < 1e-6f,
          "Interleave 2ch matches");
}

/* 3. Full 3ch DSP chain: NaN/Inf freedom, limiter ceiling, bypass, atomic IR swap */
void test_dsp_chain() {
    std::cout << "[TEST] Full 3ch DSP chain (limiter, bypass, atomic IR swap)...\n";
    migry::MigryDspEngine engine(48000u);
    auto params = migry::ParamSnapshot::make_defaults();

    /* Enable every stage and drive hard to test stability & limiter ceiling */
    params.flags = MIGRY_FLAG_LIMITER_ON;
    params.params[MIGRY_P_CH1_INPUT_GAIN_DB] = 18.0f;
    params.params[MIGRY_P_CH1_GATE_THRESH]   = -60.0f;
    params.params[MIGRY_P_FX0_ENABLED]       = 1.0f;
    params.params[MIGRY_P_FX1_ENABLED]       = 1.0f;
    params.params[MIGRY_P_FX1_DRIVE]         = 1.0f;
    params.params[MIGRY_P_CH1_NAM_ENABLED]   = 1.0f;
    params.params[MIGRY_P_CH1_IR_ENABLED]    = 1.0f;
    params.params[MIGRY_P_FX2_ENABLED]       = 1.0f;
    params.params[MIGRY_P_FX3_ENABLED]       = 1.0f;
    params.params[MIGRY_P_CH1_LEVEL_DB]      = 12.0f;
    params.params[MIGRY_P_CH2_LEVEL_DB]      = 6.0f;
    params.params[MIGRY_P_CH2_SEND_FX_DB]    = -6.0f;
    params.params[MIGRY_P_CH2_COMP_ENABLED]  = 1.0f;
    params.params[MIGRY_P_CH3_LEVEL_DB]      = 6.0f;
    params.params[MIGRY_P_MASTER_OUT_DB]     = 6.0f;
    params.params[MIGRY_P_MASTER_LIM_CEIL]   = 0.0f; /* Engine enforces -0.3 dBFS ceiling */

    constexpr uint32_t kBlk = 128u;
    std::vector<float> in1(kBlk), in2(kBlk), in3(kBlk), out_l(kBlk), out_r(kBlk);
    const float ceiling_lin = std::pow(10.0f, -0.3f / 20.0f) + 1e-4f;

    bool all_finite  = true;
    float max_out    = 0.0f;
    for (int blk = 0; blk < 40; ++blk) {
        for (uint32_t i = 0; i < kBlk; ++i) {
            float t = static_cast<float>(blk * kBlk + i) / 48000.0f;
            in1[i] = 0.9f * std::sin(2.0f * 3.14159265f * 220.0f * t);
            in2[i] = 0.5f * std::sin(2.0f * 3.14159265f * 440.0f * t);
            in3[i] = 0.5f * std::sin(2.0f * 3.14159265f * 330.0f * t);
        }
        engine.process_block(in1.data(), in2.data(), in3.data(), out_l.data(), out_r.data(), kBlk, params);
        for (uint32_t i = 0; i < kBlk; ++i) {
            if (!std::isfinite(out_l[i]) || !std::isfinite(out_r[i])) all_finite = false;
            max_out = std::max(max_out, std::max(std::fabs(out_l[i]), std::fabs(out_r[i])));
        }
    }
    CHECK(all_finite, "Full 3ch chain produces zero NaN/Inf");
    CHECK(max_out > 0.1f, "Full 3ch chain produces non-zero audio");
    CHECK(max_out <= ceiling_lin, "Soft limiter enforces <= -0.3 dBFS ceiling");

    /* Bypass silence test */
    engine.set_rpc_bypass(true, 5.0f);
    for (int blk = 0; blk < 10; ++blk) {
        engine.process_block(in1.data(), in2.data(), in3.data(), out_l.data(), out_r.data(), kBlk, params);
    }
    float bypass_peak = 0.0f;
    for (uint32_t i = 0; i < kBlk; ++i) {
        bypass_peak = std::max(bypass_peak, std::max(std::fabs(out_l[i]), std::fabs(out_r[i])));
    }
    CHECK(bypass_peak < 1e-6f, "Bypass smoothly fades output to silence");

    /* Unbypass pass test */
    engine.set_rpc_bypass(false, 5.0f);
    for (int blk = 0; blk < 10; ++blk) {
        engine.process_block(in1.data(), in2.data(), in3.data(), out_l.data(), out_r.data(), kBlk, params);
    }
    float unbypass_peak = 0.0f;
    for (uint32_t i = 0; i < kBlk; ++i) {
        unbypass_peak = std::max(unbypass_peak, std::max(std::fabs(out_l[i]), std::fabs(out_r[i])));
    }
    CHECK(unbypass_peak > 0.1f, "Unbypass restores audio output");

    /* Atomic IR swap test */
    auto* dirac_ir = new migry::IrData();
    dirac_ir->path    = "test:dirac";
    dirac_ir->length  = 16u;
    dirac_ir->taps.fill(0.0f);
    dirac_ir->taps[0] = 1.0f;
    engine.install_ir(dirac_ir, 15.0f);
    for (int blk = 0; blk < 15; ++blk) {
        engine.process_block(in1.data(), in2.data(), in3.data(), out_l.data(), out_r.data(), kBlk, params);
    }
    engine.reclaim_retired();
    CHECK(engine.active_ir_samples() == 16u, "Atomic IR swap updated active IR length");

    /* Harvest meters */
    migry::MeterSnapshot m;
    engine.harvest_meters(m);
    CHECK(m.in_u8[0] > 100u && m.out_u8[0] > 100u, "5ch peak meter reports active signal");
}

/* 4. Chromatic Tuner accuracy */
void test_chromatic_tuner() {
    std::cout << "[TEST] Chromatic tuner accuracy (440 Hz A4, 82.41 Hz E2, silence)...\n";
    migry::ChromaticTuner tuner;
    tuner.init(48000.0f);

    /* Feed 440.0 Hz sine (A4 = MIDI 69) */
    std::vector<float> buf(4096);
    for (size_t i = 0; i < buf.size(); ++i) {
        buf[i] = 0.5f * std::sin(2.0f * 3.14159265358979f * 440.0f * static_cast<float>(i) / 48000.0f);
    }
    tuner.push_samples(buf.data(), static_cast<uint32_t>(buf.size()));
    CHECK(tuner.valid(), "Tuner locks on 440 Hz sine");
    CHECK(tuner.midi_note() == 69u, "440 Hz detected as MIDI 69 (A4)");
    CHECK(std::abs(static_cast<int>(tuner.cents())) <= 2, "440 Hz error within +-2 cents");

    /* Feed 82.4069 Hz sine (Low E2 = MIDI 40) */
    tuner.reset();
    for (size_t i = 0; i < buf.size(); ++i) {
        buf[i] = 0.5f * std::sin(2.0f * 3.14159265358979f * 82.4069f * static_cast<float>(i) / 48000.0f);
    }
    tuner.push_samples(buf.data(), static_cast<uint32_t>(buf.size()));
    CHECK(tuner.valid(), "Tuner locks on 82.41 Hz E2");
    CHECK(tuner.midi_note() == 40u, "82.41 Hz detected as MIDI 40 (E2)");
    CHECK(std::abs(static_cast<int>(tuner.cents())) <= 2, "82.41 Hz error within +-2 cents");

    /* Feed silence */
    std::fill(buf.begin(), buf.end(), 0.0f);
    tuner.push_samples(buf.data(), static_cast<uint32_t>(buf.size()));
    CHECK(!tuner.valid() && tuner.midi_note() == MIGRY_TUNER_NOTE_INVALID,
          "Silence reports tuner invalid (0xFF)");
}

/* 5. Unix Domain Socket JSON-RPC integration test */
void test_rpc_server() {
    std::cout << "[TEST] Unix Domain Socket JSON-RPC (load_ir, load_nam, set_bypass, errors)...\n";
    std::string pid_s     = std::to_string(::getpid());
    std::string sock_path = "/tmp/migry_dsp_test_" + pid_s + ".sock";
    std::string ir48_path = "/tmp/migry_test_ir48_" + pid_s + ".wav";
    std::string ir44_path = "/tmp/migry_test_ir44_" + pid_s + ".wav";
    std::string nam_path  = "/tmp/migry_test_amp_" + pid_s + ".nam";

    /* Create test IR WAVs (48 kHz and 44.1 kHz) and test NAM JSON */
    std::vector<float> ir_samps(256, 0.0f);
    ir_samps[0] = 0.8f;
    ir_samps[1] = -0.2f;
    CHECK(write_test_wav_24bit(ir48_path, 48000u, ir_samps), "Created 48 kHz test WAV");
    CHECK(write_test_wav_24bit(ir44_path, 44100u, ir_samps), "Created 44.1 kHz test WAV");
    {
        std::ofstream ofs(nam_path);
        ofs << "{\"version\":\"0.5.2\",\"architecture\":\"WaveNet\",\"weights\":[0.1,-0.2,0.3]}";
    }

    migry::MigryDspEngine engine(48000u);
    migry::RpcServer server(engine, nullptr);
    std::string err;
    CHECK(server.start(sock_path, err), "RpcServer starts on Unix Domain Socket");

    /* load_ir valid 48 kHz */
    std::string r1 = send_uds_rpc(
        sock_path,
        "{\"jsonrpc\":\"2.0\",\"id\":102,\"method\":\"load_ir\",\"params\":{\"path\":\"" + ir48_path +
            "\",\"crossfade_ms\":15,\"revision\":43}}");
    CHECK(r1.find("\"status\":\"loaded\"") != std::string::npos &&
              r1.find("\"samples\":256") != std::string::npos &&
              r1.find("\"revision\":43") != std::string::npos,
          "load_ir 48 kHz returns loaded + samples=256");

    /* load_ir sample rate mismatch -> -32002 */
    std::string r2 = send_uds_rpc(
        sock_path,
        "{\"jsonrpc\":\"2.0\",\"id\":103,\"method\":\"load_ir\",\"params\":{\"path\":\"" + ir44_path +
            "\",\"crossfade_ms\":15,\"revision\":44}}");
    CHECK(r2.find("\"code\":-32002") != std::string::npos, "load_ir 44.1 kHz returns -32002");

    /* load_ir missing file -> -32001 */
    std::string r3 = send_uds_rpc(
        sock_path,
        "{\"jsonrpc\":\"2.0\",\"id\":104,\"method\":\"load_ir\",\"params\":{\"path\":\"/tmp/does_not_exist_migry.wav\"}}");
    CHECK(r3.find("\"code\":-32001") != std::string::npos, "load_ir missing returns -32001");

    /* load_nam valid */
    std::string r4 = send_uds_rpc(
        sock_path,
        "{\"jsonrpc\":\"2.0\",\"id\":101,\"method\":\"load_nam\",\"params\":{\"path\":\"" + nam_path +
            "\",\"crossfade_ms\":15,\"revision\":45}}");
    CHECK(r4.find("\"status\":\"loaded\"") != std::string::npos &&
              r4.find("\"revision\":45") != std::string::npos,
          "load_nam valid returns loaded");

    /* load_nam unload ("") */
    std::string r5 = send_uds_rpc(
        sock_path,
        "{\"jsonrpc\":\"2.0\",\"id\":105,\"method\":\"load_nam\",\"params\":{\"path\":\"\",\"revision\":46}}");
    CHECK(r5.find("\"status\":\"unloaded\"") != std::string::npos, "load_nam empty path unloads");

    /* set_bypass true */
    std::string r6 = send_uds_rpc(
        sock_path,
        "{\"jsonrpc\":\"2.0\",\"id\":106,\"method\":\"set_bypass\",\"params\":{\"bypass\":true,\"fade_ms\":10,\"revision\":47}}");
    CHECK(r6.find("\"status\":\"ok\"") != std::string::npos &&
              r6.find("\"bypass\":true") != std::string::npos &&
              engine.is_bypassed(),
          "set_bypass true updates engine");

    /* get_status */
    std::string r7 = send_uds_rpc(
        sock_path,
        "{\"jsonrpc\":\"2.0\",\"id\":107,\"method\":\"get_status\",\"params\":{}}");
    CHECK(r7.find("\"sample_rate\":48000") != std::string::npos &&
              r7.find("\"bypass\":true") != std::string::npos,
          "get_status returns engine telemetry");

    /* Unknown method -> -32601 */
    std::string r8 = send_uds_rpc(
        sock_path,
        "{\"jsonrpc\":\"2.0\",\"id\":108,\"method\":\"unknown_op\",\"params\":{}}");
    CHECK(r8.find("\"code\":-32601") != std::string::npos, "Unknown method returns -32601");

    /* Malformed JSON -> -32600 */
    std::string r9 = send_uds_rpc(sock_path, "{broken_json");
    CHECK(r9.find("\"code\":-32600") != std::string::npos, "Malformed JSON returns -32600");

    server.stop();

    ::unlink(ir48_path.c_str());
    ::unlink(ir44_path.c_str());
    ::unlink(nam_path.c_str());
    ::unlink(sock_path.c_str());
}

}  // namespace

int main() {
    test_shm_ipc();
    test_s24_3le_conversion();
    test_dsp_chain();
    test_chromatic_tuner();
    test_rpc_server();

    std::cout << "\n========================================\n"
              << "migry_dsp tests: " << g_passed << " passed, " << g_failed << " failed\n"
              << "========================================\n";
    return (g_failed == 0) ? 0 : 1;
}

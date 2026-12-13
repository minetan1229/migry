#include "shm_ipc.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace migry {

ShmIpc::~ShmIpc() {
    close(false);
}

bool ShmIpc::open_or_create(const std::string& shm_name,
                            uint32_t sample_rate,
                            uint32_t period_frames,
                            std::string& err_msg) {
    close(false);
    shm_name_ = shm_name;

    fd_ = ::shm_open(shm_name_.c_str(), O_CREAT | O_RDWR, 0660);
    if (fd_ < 0) {
        err_msg = std::string("shm_open failed: ") + std::strerror(errno);
        return false;
    }

    if (::ftruncate(fd_, static_cast<off_t>(sizeof(migry_shm_layout_t))) != 0) {
        err_msg = std::string("ftruncate failed: ") + std::strerror(errno);
        ::close(fd_);
        fd_ = -1;
        return false;
    }

    void* ptr = ::mmap(nullptr, sizeof(migry_shm_layout_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
    if (ptr == MAP_FAILED) {
        err_msg = std::string("mmap failed: ") + std::strerror(errno);
        ::close(fd_);
        fd_ = -1;
        return false;
    }

    layout_ = static_cast<migry_shm_layout_t*>(ptr);

    bool needs_init = (layout_->magic != MIGRY_SHM_MAGIC || layout_->version != MIGRY_SHM_VERSION);
    if (needs_init) {
        std::memset(static_cast<void*>(layout_), 0, sizeof(migry_shm_layout_t));
        layout_->magic         = MIGRY_SHM_MAGIC;
        layout_->version       = MIGRY_SHM_VERSION;
        layout_->sample_rate   = sample_rate;
        layout_->period_frames = period_frames;
        layout_->param_block.seq.store(0u, std::memory_order_release);
        layout_->meter_block.seq.store(0u, std::memory_order_release);
        write_params(ParamSnapshot::make_defaults());
        MeterSnapshot m;
        write_meters_rt(m);
    } else {
        layout_->sample_rate   = sample_rate;
        layout_->period_frames = period_frames;
    }

    return true;
}

bool ShmIpc::attach_existing(const std::string& shm_name, std::string& err_msg) {
    close(false);
    shm_name_ = shm_name;

    fd_ = ::shm_open(shm_name_.c_str(), O_RDWR, 0660);
    if (fd_ < 0) {
        err_msg = std::string("shm_open(existing) failed: ") + std::strerror(errno);
        return false;
    }

    void* ptr = ::mmap(nullptr, sizeof(migry_shm_layout_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
    if (ptr == MAP_FAILED) {
        err_msg = std::string("mmap failed: ") + std::strerror(errno);
        ::close(fd_);
        fd_ = -1;
        return false;
    }

    layout_ = static_cast<migry_shm_layout_t*>(ptr);
    if (layout_->magic != MIGRY_SHM_MAGIC || layout_->version != MIGRY_SHM_VERSION) {
        err_msg = "SHM magic/version mismatch";
        close(false);
        return false;
    }
    return true;
}

void ShmIpc::close(bool unlink_shm) noexcept {
    if (layout_) {
        ::munmap(layout_, sizeof(migry_shm_layout_t));
        layout_ = nullptr;
    }
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    if (unlink_shm && !shm_name_.empty()) {
        ::shm_unlink(shm_name_.c_str());
    }
}

bool ShmIpc::read_params_rt(ParamSnapshot& out) const noexcept {
    if (!layout_) return false;
    const auto& pb = layout_->param_block;

    uint32_t s1 = pb.seq.load(std::memory_order_acquire);
    if ((s1 & 1u) != 0u) {
        /* Writer in progress: never spin in RT thread, retain previous cached values */
        return false;
    }

    ParamSnapshot tmp;
    tmp.revision = pb.revision;
    tmp.flags    = pb.flags;
    std::memcpy(tmp.params.data(), pb.params, sizeof(pb.params));

    std::atomic_thread_fence(std::memory_order_acquire);
    uint32_t s2 = pb.seq.load(std::memory_order_acquire);
    if (s1 != s2) {
        return false;
    }

    out = tmp;
    return true;
}

void ShmIpc::write_params(const ParamSnapshot& in) noexcept {
    if (!layout_) return;
    auto& pb = layout_->param_block;

    uint32_t s = pb.seq.load(std::memory_order_relaxed);
    if ((s & 1u) != 0u) ++s;
    pb.seq.store(s + 1u, std::memory_order_release); /* Odd = writing */
    std::atomic_thread_fence(std::memory_order_release);

    pb.revision = in.revision;
    pb.flags    = in.flags;
    pb.reserved = 0u;
    std::memcpy(pb.params, in.params.data(), sizeof(pb.params));

    std::atomic_thread_fence(std::memory_order_release);
    pb.seq.store(s + 2u, std::memory_order_release); /* Even = stable */
}

void ShmIpc::write_meters_rt(const MeterSnapshot& in) noexcept {
    if (!layout_) return;
    auto& mb = layout_->meter_block;

    uint32_t s = mb.seq.load(std::memory_order_relaxed);
    if ((s & 1u) != 0u) ++s;
    mb.seq.store(s + 1u, std::memory_order_release); /* Odd = writing */
    std::atomic_thread_fence(std::memory_order_release);

    mb.in_peak_db[0]    = in.in_peak_db[0];
    mb.in_peak_db[1]    = in.in_peak_db[1];
    mb.in_peak_db[2]    = in.in_peak_db[2];
    mb.out_peak_db[0]   = in.out_peak_db[0];
    mb.out_peak_db[1]   = in.out_peak_db[1];
    mb.clip_mask        = in.clip_mask;
    mb.tuner_valid      = in.tuner_valid;
    mb.tuner_note       = in.tuner_note;
    mb.tuner_cents      = in.tuner_cents;
    mb.cpu_load_pct     = in.cpu_load_pct;
    mb.tuner_freq_hz    = in.tuner_freq_hz;
    mb.xrun_count       = in.xrun_count;
    mb.dsp_heartbeat_ms = in.dsp_heartbeat_ms;

    std::atomic_thread_fence(std::memory_order_release);
    mb.seq.store(s + 2u, std::memory_order_release); /* Even = stable */
}

bool ShmIpc::read_meters(MeterSnapshot& out) const noexcept {
    if (!layout_) return false;
    const auto& mb = layout_->meter_block;

    for (int attempt = 0; attempt < 4; ++attempt) {
        uint32_t s1 = mb.seq.load(std::memory_order_acquire);
        if ((s1 & 1u) != 0u) continue;

        MeterSnapshot tmp;
        tmp.in_peak_db[0]    = mb.in_peak_db[0];
        tmp.in_peak_db[1]    = mb.in_peak_db[1];
        tmp.in_peak_db[2]    = mb.in_peak_db[2];
        tmp.out_peak_db[0]   = mb.out_peak_db[0];
        tmp.out_peak_db[1]   = mb.out_peak_db[1];
        tmp.in_u8[0]         = migry_db_to_meter_u8(tmp.in_peak_db[0]);
        tmp.in_u8[1]         = migry_db_to_meter_u8(tmp.in_peak_db[1]);
        tmp.in_u8[2]         = migry_db_to_meter_u8(tmp.in_peak_db[2]);
        tmp.out_u8[0]        = migry_db_to_meter_u8(tmp.out_peak_db[0]);
        tmp.out_u8[1]        = migry_db_to_meter_u8(tmp.out_peak_db[1]);
        tmp.clip_mask        = mb.clip_mask;
        tmp.tuner_valid      = mb.tuner_valid;
        tmp.tuner_note       = mb.tuner_note;
        tmp.tuner_cents      = mb.tuner_cents;
        tmp.cpu_load_pct     = mb.cpu_load_pct;
        tmp.tuner_freq_hz    = mb.tuner_freq_hz;
        tmp.xrun_count       = mb.xrun_count;
        tmp.dsp_heartbeat_ms = mb.dsp_heartbeat_ms;

        std::atomic_thread_fence(std::memory_order_acquire);
        uint32_t s2 = mb.seq.load(std::memory_order_acquire);
        if (s1 == s2) {
            out = tmp;
            return true;
        }
    }
    return false;
}

}  // namespace migry

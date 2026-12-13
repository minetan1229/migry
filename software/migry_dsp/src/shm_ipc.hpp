#ifndef MIGRY_SHM_IPC_HPP
#define MIGRY_SHM_IPC_HPP

#include <cstdint>
#include <string>

#include "dsp_blocks.hpp"
#include "migry_shm_ipc.h"

namespace migry {

class ShmIpc {
public:
    ShmIpc() = default;
    ~ShmIpc();

    ShmIpc(const ShmIpc&) = delete;
    ShmIpc& operator=(const ShmIpc&) = delete;

    /* Create or attach to POSIX shared memory (/migry_rt by default) */
    bool open_or_create(const std::string& shm_name,
                        uint32_t sample_rate,
                        uint32_t period_frames,
                        std::string& err_msg);

    /* Attach to an existing SHM segment (for external readers/tests) */
    bool attach_existing(const std::string& shm_name, std::string& err_msg);

    void close(bool unlink_shm = false) noexcept;

    bool is_open() const noexcept { return layout_ != nullptr; }
    const migry_shm_layout_t* raw() const noexcept { return layout_; }

    /* Lock-free, wait-free RT SeqLock read (never spins if writer holds odd seq) */
    bool read_params_rt(ParamSnapshot& out) const noexcept;

    /* SeqLock writer for params (initialization / migry-ctrl / tests) */
    void write_params(const ParamSnapshot& in) noexcept;

    /* Lock-free RT SeqLock write for 20 Hz telemetry */
    void write_meters_rt(const MeterSnapshot& in) noexcept;

    /* SeqLock reader for meters (tests / RPC get_status) */
    bool read_meters(MeterSnapshot& out) const noexcept;

private:
    std::string         shm_name_;
    int                 fd_     = -1;
    migry_shm_layout_t* layout_ = nullptr;
};

}  // namespace migry

#endif  // MIGRY_SHM_IPC_HPP

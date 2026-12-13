#ifndef MIGRY_RPC_SERVER_HPP
#define MIGRY_RPC_SERVER_HPP

#include <atomic>
#include <string>
#include <thread>

#include "dsp_blocks.hpp"
#include "shm_ipc.hpp"

namespace migry {

class RpcServer {
public:
    RpcServer(MigryDspEngine& engine, ShmIpc* shm = nullptr);
    ~RpcServer();

    RpcServer(const RpcServer&) = delete;
    RpcServer& operator=(const RpcServer&) = delete;

    bool start(const std::string& socket_path, std::string& err_msg);
    void stop();

    /* Exposed for direct unit testing if needed */
    std::string handle_request(const std::string& line);

private:
    void worker_loop();
    void handle_client(int client_fd);

    MigryDspEngine&   engine_;
    ShmIpc*           shm_       = nullptr;
    std::string       sock_path_;
    int               listen_fd_ = -1;
    std::atomic<bool> running_{false};
    std::thread       worker_;
};

}  // namespace migry

#endif  // MIGRY_RPC_SERVER_HPP

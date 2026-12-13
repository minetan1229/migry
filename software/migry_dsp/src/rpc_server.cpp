#include "rpc_server.hpp"

#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <sstream>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace migry {

namespace {

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8u);
    for (char c : s) {
        switch (c) {
            case '\"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:   out += c; break;
        }
    }
    return out;
}

std::string make_error_json(const std::string& id_raw, int code, const std::string& msg) {
    std::ostringstream oss;
    oss << "{\"jsonrpc\":\"2.0\",\"id\":" << (id_raw.empty() ? "null" : id_raw)
        << ",\"error\":{\"code\":" << code
        << ",\"message\":\"" << json_escape(msg) << "\"}}";
    return oss.str();
}

/* Lightweight zero-dependency JSON field extractors for JSON-RPC 2.0 objects */
void skip_ws(const std::string& s, size_t& pos) {
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n')) {
        ++pos;
    }
}

bool parse_json_string(const std::string& s, size_t& pos, std::string& out) {
    skip_ws(s, pos);
    if (pos >= s.size() || s[pos] != '\"') return false;
    ++pos;
    out.clear();
    while (pos < s.size()) {
        char c = s[pos++];
        if (c == '\"') return true;
        if (c == '\\') {
            if (pos >= s.size()) return false;
            char esc = s[pos++];
            switch (esc) {
                case '\"': out += '\"'; break;
                case '\\': out += '\\'; break;
                case '/':  out += '/';  break;
                case 'n':  out += '\n'; break;
                case 'r':  out += '\r'; break;
                case 't':  out += '\t'; break;
                default:   out += esc;  break;
            }
        } else {
            out += c;
        }
    }
    return false;
}

/* Skip any JSON value starting at pos */
bool skip_json_value(const std::string& s, size_t& pos) {
    skip_ws(s, pos);
    if (pos >= s.size()) return false;
    char c = s[pos];
    if (c == '\"') {
        std::string dummy;
        return parse_json_string(s, pos, dummy);
    }
    if (c == '{' || c == '[') {
        char close_ch = (c == '{') ? '}' : ']';
        int depth = 0;
        bool in_str = false;
        while (pos < s.size()) {
            char ch = s[pos++];
            if (in_str) {
                if (ch == '\\' && pos < s.size()) { ++pos; }
                else if (ch == '\"') { in_str = false; }
            } else {
                if (ch == '\"') { in_str = true; }
                else if (ch == c) { ++depth; }
                else if (ch == close_ch) {
                    if (--depth == 0) return true;
                }
            }
        }
        return false;
    }
    /* Primitive: number, true, false, null */
    size_t start = pos;
    while (pos < s.size() && s[pos] != ',' && s[pos] != '}' && s[pos] != ']' &&
           s[pos] != ' ' && s[pos] != '\t' && s[pos] != '\r' && s[pos] != '\n') {
        ++pos;
    }
    return pos > start;
}

/* Extract raw value substring of a top-level key inside a JSON object substring */
bool find_object_field(const std::string& obj, const std::string& target_key, std::string& raw_val) {
    size_t pos = 0;
    skip_ws(obj, pos);
    if (pos >= obj.size() || obj[pos] != '{') return false;
    ++pos;

    while (pos < obj.size()) {
        skip_ws(obj, pos);
        if (pos < obj.size() && obj[pos] == '}') return false;

        std::string key;
        if (!parse_json_string(obj, pos, key)) return false;

        skip_ws(obj, pos);
        if (pos >= obj.size() || obj[pos] != ':') return false;
        ++pos;
        skip_ws(obj, pos);

        size_t val_start = pos;
        if (!skip_json_value(obj, pos)) return false;
        size_t val_end = pos;

        if (key == target_key) {
            raw_val = obj.substr(val_start, val_end - val_start);
            return true;
        }

        skip_ws(obj, pos);
        if (pos < obj.size() && obj[pos] == ',') {
            ++pos;
            continue;
        }
        if (pos < obj.size() && obj[pos] == '}') return false;
        return false;
    }
    return false;
}

bool extract_string_field(const std::string& obj, const std::string& key, std::string& out) {
    std::string raw;
    if (!find_object_field(obj, key, raw)) return false;
    size_t p = 0;
    return parse_json_string(raw, p, out);
}

bool extract_double_field(const std::string& obj, const std::string& key, double& out) {
    std::string raw;
    if (!find_object_field(obj, key, raw)) return false;
    char* endp = nullptr;
    double v = std::strtod(raw.c_str(), &endp);
    if (endp == raw.c_str() || !std::isfinite(v)) return false;
    out = v;
    return true;
}

bool extract_bool_field(const std::string& obj, const std::string& key, bool& out) {
    std::string raw;
    if (!find_object_field(obj, key, raw)) return false;
    if (raw == "true")  { out = true;  return true; }
    if (raw == "false") { out = false; return true; }
    return false;
}

bool is_valid_json_object_syntax(const std::string& s) {
    size_t pos = 0;
    skip_ws(s, pos);
    if (pos >= s.size() || s[pos] != '{') return false;
    if (!skip_json_value(s, pos)) return false;
    skip_ws(s, pos);
    return pos == s.size();
}

}  // namespace

RpcServer::RpcServer(MigryDspEngine& engine, ShmIpc* shm)
    : engine_(engine), shm_(shm) {}

RpcServer::~RpcServer() {
    stop();
}

bool RpcServer::start(const std::string& socket_path, std::string& err_msg) {
    stop();
    sock_path_ = socket_path;

    if (sock_path_.size() >= sizeof(sockaddr_un::sun_path)) {
        err_msg = "Unix socket path too long";
        return false;
    }

    ::unlink(sock_path_.c_str());

    listen_fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (listen_fd_ < 0) {
        err_msg = std::string("socket(AF_UNIX) failed: ") + std::strerror(errno);
        return false;
    }

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, sock_path_.c_str(), sizeof(addr.sun_path) - 1u);

    if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        err_msg = std::string("bind(") + sock_path_ + ") failed: " + std::strerror(errno);
        ::close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }

    ::chmod(sock_path_.c_str(), 0660);

    if (::listen(listen_fd_, 8) != 0) {
        err_msg = std::string("listen failed: ") + std::strerror(errno);
        ::close(listen_fd_);
        listen_fd_ = -1;
        ::unlink(sock_path_.c_str());
        return false;
    }

    running_.store(true, std::memory_order_release);
    worker_ = std::thread(&RpcServer::worker_loop, this);
    return true;
}

void RpcServer::stop() {
    running_.store(false, std::memory_order_release);
    if (worker_.joinable()) {
        worker_.join();
    }
    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
    if (!sock_path_.empty()) {
        ::unlink(sock_path_.c_str());
        sock_path_.clear();
    }
    engine_.reclaim_retired();
}

void RpcServer::worker_loop() {
    /* Ensure worker thread runs at normal non-RT priority (SCHED_OTHER) */
    sched_param sp{};
    sp.sched_priority = 0;
    ::pthread_setschedparam(::pthread_self(), SCHED_OTHER, &sp);

    while (running_.load(std::memory_order_acquire)) {
        engine_.reclaim_retired();

        pollfd pfd{};
        pfd.fd     = listen_fd_;
        pfd.events = POLLIN;
        int rc = ::poll(&pfd, 1, 50);
        if (rc <= 0) {
            continue;
        }
        if (pfd.revents & POLLIN) {
            int cfd = ::accept(listen_fd_, nullptr, nullptr);
            if (cfd >= 0) {
                handle_client(cfd);
                ::close(cfd);
            }
        }
    }
}

void RpcServer::handle_client(int client_fd) {
    /* Set a modest read timeout so a stalled client cannot block shutdown */
    timeval tv{};
    tv.tv_sec  = 1;
    tv.tv_usec = 0;
    ::setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    std::string rx_buf;
    char chunk[1024];

    while (running_.load(std::memory_order_acquire)) {
        ssize_t n = ::recv(client_fd, chunk, sizeof(chunk), 0);
        if (n <= 0) {
            break;
        }
        rx_buf.append(chunk, static_cast<size_t>(n));
        if (rx_buf.size() > 65536u) {
            std::string err = make_error_json("null", -32600, "Request too large") + "\n";
            (void)::send(client_fd, err.data(), err.size(), MSG_NOSIGNAL);
            break;
        }

        size_t nl_pos = std::string::npos;
        while ((nl_pos = rx_buf.find('\n')) != std::string::npos) {
            std::string line = rx_buf.substr(0, nl_pos);
            rx_buf.erase(0, nl_pos + 1u);
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            if (line.empty()) continue;

            std::string resp = handle_request(line) + "\n";
            size_t sent = 0;
            while (sent < resp.size()) {
                ssize_t w = ::send(client_fd, resp.data() + sent, resp.size() - sent, MSG_NOSIGNAL);
                if (w <= 0) return;
                sent += static_cast<size_t>(w);
            }
        }
    }
}

std::string RpcServer::handle_request(const std::string& line) {
    if (!is_valid_json_object_syntax(line)) {
        return make_error_json("null", -32600, "Invalid JSON-RPC request");
    }

    std::string id_raw;
    (void)find_object_field(line, "id", id_raw);
    if (id_raw.empty()) id_raw = "null";

    std::string method;
    if (!extract_string_field(line, "method", method)) {
        return make_error_json(id_raw, -32600, "Missing or invalid method");
    }

    std::string params_obj = "{}";
    (void)find_object_field(line, "params", params_obj);

    if (method == "load_nam") {
        auto t0 = std::chrono::steady_clock::now();
        std::string path;
        if (!extract_string_field(params_obj, "path", path)) {
            return make_error_json(id_raw, -32600, "Missing params.path");
        }
        double xfade_ms = 15.0;
        (void)extract_double_field(params_obj, "crossfade_ms", xfade_ms);
        double rev_d = 0.0;
        (void)extract_double_field(params_obj, "revision", rev_d);
        uint32_t rev = static_cast<uint32_t>(rev_d >= 0.0 ? rev_d : 0.0);

        if (path.empty()) {
            engine_.install_nam(nullptr, static_cast<float>(xfade_ms));
            std::ostringstream oss;
            oss << "{\"jsonrpc\":\"2.0\",\"id\":" << id_raw
                << ",\"result\":{\"status\":\"unloaded\",\"load_time_ms\":0.0,\"revision\":" << rev << "}}";
            return oss.str();
        }

        std::string err_msg;
        NamModel* model = load_nam_model_from_file(path, err_msg);
        if (!model) {
            return make_error_json(id_raw, -32001, err_msg.empty() ? "NAM file not found or invalid format" : err_msg);
        }

        engine_.install_nam(model, static_cast<float>(xfade_ms));
        double load_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

        std::ostringstream oss;
        oss << std::fixed << std::setprecision(1);
        oss << "{\"jsonrpc\":\"2.0\",\"id\":" << id_raw
            << ",\"result\":{\"status\":\"loaded\",\"load_time_ms\":" << load_ms
            << ",\"revision\":" << rev << "}}";
        return oss.str();
    }

    if (method == "load_ir") {
        auto t0 = std::chrono::steady_clock::now();
        std::string path;
        if (!extract_string_field(params_obj, "path", path)) {
            return make_error_json(id_raw, -32600, "Missing params.path");
        }
        double xfade_ms = 15.0;
        (void)extract_double_field(params_obj, "crossfade_ms", xfade_ms);
        double rev_d = 0.0;
        (void)extract_double_field(params_obj, "revision", rev_d);
        uint32_t rev = static_cast<uint32_t>(rev_d >= 0.0 ? rev_d : 0.0);

        IrData* ir = nullptr;
        if (path.empty()) {
            ir = create_default_2x12_ir(engine_.sample_rate());
        } else {
            IrLoadError err_code = IrLoadError::Ok;
            std::string err_msg;
            ir = load_ir_wav_from_file(path, engine_.sample_rate(), err_code, err_msg);
            if (!ir) {
                return make_error_json(id_raw, static_cast<int>(err_code),
                                       err_msg.empty() ? "IR WAV file not found or invalid format" : err_msg);
            }
        }

        size_t samples = ir->length;
        engine_.install_ir(ir, static_cast<float>(xfade_ms));
        double load_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

        std::ostringstream oss;
        oss << std::fixed << std::setprecision(1);
        oss << "{\"jsonrpc\":\"2.0\",\"id\":" << id_raw
            << ",\"result\":{\"status\":\"loaded\",\"samples\":" << samples
            << ",\"load_time_ms\":" << load_ms
            << ",\"revision\":" << rev << "}}";
        return oss.str();
    }

    if (method == "set_bypass") {
        bool bypass = false;
        if (!extract_bool_field(params_obj, "bypass", bypass)) {
            return make_error_json(id_raw, -32600, "Missing or invalid params.bypass");
        }
        double fade_ms = 10.0;
        (void)extract_double_field(params_obj, "fade_ms", fade_ms);
        double rev_d = 0.0;
        (void)extract_double_field(params_obj, "revision", rev_d);
        uint32_t rev = static_cast<uint32_t>(rev_d >= 0.0 ? rev_d : 0.0);

        engine_.set_rpc_bypass(bypass, static_cast<float>(fade_ms));

        std::ostringstream oss;
        oss << "{\"jsonrpc\":\"2.0\",\"id\":" << id_raw
            << ",\"result\":{\"status\":\"ok\",\"bypass\":" << (bypass ? "true" : "false")
            << ",\"revision\":" << rev << "}}";
        return oss.str();
    }

    if (method == "get_status") {
        MeterSnapshot m;
        if (shm_ && shm_->is_open()) {
            (void)shm_->read_meters(m);
        }
        std::ostringstream oss;
        oss << "{\"jsonrpc\":\"2.0\",\"id\":" << id_raw
            << ",\"result\":{\"status\":\"ok\""
            << ",\"sample_rate\":" << engine_.sample_rate()
            << ",\"bypass\":" << (engine_.is_bypassed() ? "true" : "false")
            << ",\"nam_loaded\":" << (engine_.is_nam_loaded() ? "true" : "false")
            << ",\"ir_samples\":" << engine_.active_ir_samples()
            << ",\"xrun_count\":" << m.xrun_count
            << ",\"cpu_load_pct\":" << static_cast<unsigned>(m.cpu_load_pct)
            << "}}";
        return oss.str();
    }

    return make_error_json(id_raw, -32601, "Method not found");
}

}  // namespace migry

#pragma once
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <openssl/sha.h>
#include <openssl/evp.h>

// macOS does not define MSG_NOSIGNAL; we use SO_NOSIGPIPE on accepted sockets instead
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

class WebSocketBroadcaster {
private:
    int port_;
    int server_fd_{-1};
    std::atomic<bool> running_{false};
    std::thread accept_thread_;

    std::mutex clients_mtx_;
    std::vector<int> client_fds_;

    static std::string base64_encode(const unsigned char* input, int length) {
        std::string output(4 * ((length + 2) / 3), '\0');
        int out_len = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(output.data()), input, length);
        output.resize(out_len);
        return output;
    }

    static std::string compute_accept_key(std::string_view client_key) {
        static constexpr std::string_view kMagicGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
        std::string combined;
        combined.reserve(client_key.size() + kMagicGuid.size());
        combined.append(client_key);
        combined.append(kMagicGuid);

        unsigned char sha1_digest[SHA_DIGEST_LENGTH];
        SHA1(reinterpret_cast<const unsigned char*>(combined.data()), combined.size(), sha1_digest);
        return base64_encode(sha1_digest, SHA_DIGEST_LENGTH);
    }

    bool perform_handshake(int client_fd) {
        char req_buf[2048];
        ssize_t n = recv(client_fd, req_buf, sizeof(req_buf) - 1, 0);
        if (n <= 0) return false;
        req_buf[n] = '\0';

        std::string_view req(req_buf, static_cast<size_t>(n));
        const std::string_view key_header = "Sec-WebSocket-Key: ";
        size_t pos = req.find(key_header);
        if (pos == std::string_view::npos) return false;

        size_t key_start = pos + key_header.size();
        size_t key_end = req.find("\r\n", key_start);
        if (key_end == std::string_view::npos) return false;

        std::string_view client_key = req.substr(key_start, key_end - key_start);
        std::string accept_key = compute_accept_key(client_key);

        std::string response =
            "HTTP/1.1 101 Switching Protocols\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Accept: " + accept_key + "\r\n\r\n";

        ssize_t sent = send(client_fd, response.data(), response.size(), MSG_NOSIGNAL);
        return sent == static_cast<ssize_t>(response.size());
    }

    void accept_loop() {
        while (running_.load(std::memory_order_acquire)) {
            sockaddr_in client_addr{};
            socklen_t addr_len = sizeof(client_addr);
            int client_fd = accept(server_fd_, reinterpret_cast<sockaddr*>(&client_addr), &addr_len);
            if (client_fd < 0) {
                if (!running_.load(std::memory_order_acquire)) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }

#ifdef SO_NOSIGPIPE
            int no_sigpipe = 1;
            setsockopt(client_fd, SOL_SOCKET, SO_NOSIGPIPE, &no_sigpipe, sizeof(no_sigpipe));
#endif

            if (perform_handshake(client_fd)) {
                std::lock_guard<std::mutex> lock(clients_mtx_);
                client_fds_.push_back(client_fd);
            } else {
                close(client_fd);
            }
        }
    }

public:
    explicit WebSocketBroadcaster(int port = 8080) : port_(port) {}

    ~WebSocketBroadcaster() {
        stop();
    }

    bool start() {
        server_fd_ = socket(AF_INET, SOCK_STREAM, 0);
        if (server_fd_ < 0) return false;

        int opt = 1;
        setsockopt(server_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = INADDR_ANY;
        addr.sin_port = htons(port_);

        if (::bind(server_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
            close(server_fd_);
            server_fd_ = -1;
            return false;
        }

        if (listen(server_fd_, 128) < 0) {
            close(server_fd_);
            server_fd_ = -1;
            return false;
        }

        running_.store(true, std::memory_order_release);
        accept_thread_ = std::thread(&WebSocketBroadcaster::accept_loop, this);
        return true;
    }

    void stop() {
        if (!running_.exchange(false, std::memory_order_acq_rel)) return;

        if (server_fd_ >= 0) {
            shutdown(server_fd_, SHUT_RDWR);
            close(server_fd_);
            server_fd_ = -1;
        }

        if (accept_thread_.joinable()) {
            accept_thread_.join();
        }

        std::lock_guard<std::mutex> lock(clients_mtx_);
        for (int fd : client_fds_) {
            close(fd);
        }
        client_fds_.clear();
    }

    // Encodes an RFC 6455 unmasked server text frame (opcode 0x81) and fans out to all clients
    size_t broadcast(std::string_view payload) {
        std::vector<uint8_t> frame;
        frame.reserve(payload.size() + 10);

        frame.push_back(0x81); // FIN=1, Opcode=0x1 (Text frame)
        if (payload.size() <= 125) {
            frame.push_back(static_cast<uint8_t>(payload.size()));
        } else if (payload.size() <= 65535) {
            frame.push_back(126);
            frame.push_back(static_cast<uint8_t>((payload.size() >> 8) & 0xFF));
            frame.push_back(static_cast<uint8_t>(payload.size() & 0xFF));
        } else {
            frame.push_back(127);
            for (int shift = 56; shift >= 0; shift -= 8) {
                frame.push_back(static_cast<uint8_t>((payload.size() >> shift) & 0xFF));
            }
        }
        frame.insert(frame.end(), payload.begin(), payload.end());

        std::lock_guard<std::mutex> lock(clients_mtx_);
        size_t delivered = 0;
        for (auto it = client_fds_.begin(); it != client_fds_.end();) {
            ssize_t sent = send(*it, frame.data(), frame.size(), MSG_NOSIGNAL);
            if (sent == static_cast<ssize_t>(frame.size())) {
                ++delivered;
                ++it;
            } else {
                close(*it);
                it = client_fds_.erase(it);
            }
        }
        return delivered;
    }

    size_t client_count() {
        std::lock_guard<std::mutex> lock(clients_mtx_);
        return client_fds_.size();
    }
};
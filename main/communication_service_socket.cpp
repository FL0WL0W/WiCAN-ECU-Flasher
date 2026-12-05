#include "communication_service_socket.h"
#include "lwip/sockets.h"
#include <fcntl.h>
#include <cerrno>
#include <stdexcept>
namespace {
void nonblocking(int socket) {
    int flags = fcntl(socket, F_GETFL, 0);
    if (flags < 0 || fcntl(socket, F_SETFL, flags | O_NONBLOCK) < 0)
        throw std::runtime_error("cannot set socket nonblocking");
}
}
CommunicationService_Socket::CommunicationService_Socket(uint16_t port) {
    listener_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener_ < 0) throw std::runtime_error("cannot create SLCAN socket");
    try {
        int enabled = 1;
        setsockopt(listener_, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled));
        sockaddr_in address{};
        address.sin_family = AF_INET; address.sin_port = htons(port);
        address.sin_addr.s_addr = htonl(INADDR_ANY);
        if (bind(listener_, reinterpret_cast<sockaddr *>(&address), sizeof(address)) < 0 || listen(listener_, 1) < 0)
            throw std::runtime_error("cannot listen on SLCAN socket");
        socklen_t length = sizeof(address);
        if (getsockname(listener_, reinterpret_cast<sockaddr *>(&address), &length) < 0)
            throw std::runtime_error("cannot read SLCAN socket port");
        port_ = ntohs(address.sin_port);
        nonblocking(listener_);
    } catch (...) { close(listener_); listener_ = -1; throw; }
}
CommunicationService_Socket::~CommunicationService_Socket() {
    if (client_ >= 0) close(client_);
    if (listener_ >= 0) close(listener_);
}
bool CommunicationService_Socket::Ready() {
    std::lock_guard<std::mutex> lock(mutex_); return client_ >= 0 && !overflow_;
}
void CommunicationService_Socket::Send(const void *data, size_t length) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (client_ < 0 || overflow_) return;
    // A slow reader is disconnected instead of silently losing CAN records.
    if (length > 16384 - pending_.size()) { overflow_ = true; return; }
    pending_.append(static_cast<const char *>(data), length);
}
void CommunicationService_Socket::disconnect() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (client_ >= 0) close(client_);
        client_ = -1; pending_.clear(); overflow_ = false;
    }
    if (disconnected) disconnected();
}
void CommunicationService_Socket::poll() {
    int incoming = accept(listener_, nullptr, nullptr);
    if (incoming >= 0) {
        if (client_ >= 0) close(incoming);
        else {
            try { nonblocking(incoming); }
            catch (...) { close(incoming); throw; }
            int enabled = 1;
            setsockopt(incoming, IPPROTO_TCP, TCP_NODELAY, &enabled, sizeof(enabled));
            setsockopt(incoming, SOL_SOCKET, SO_KEEPALIVE, &enabled, sizeof(enabled));
            std::lock_guard<std::mutex> lock(mutex_); client_ = incoming;
        }
    }
    if (client_ < 0) return;
    bool failed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        failed = overflow_;
        if (!failed && !pending_.empty()) {
            int written = send(client_, pending_.data(), pending_.size(), 0);
            if (written > 0) pending_.erase(0, written);
            else if (written == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) failed = true;
        }
    }
    if (failed) { disconnect(); return; }
    char buffer[512];
    int count = recv(client_, buffer, sizeof(buffer), 0);
    if (count > 0) Receive(buffer, count);
    else if (count == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) disconnect();
}

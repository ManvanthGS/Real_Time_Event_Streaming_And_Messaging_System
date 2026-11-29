#pragma once

#include "transport/itransport.hpp"
#include "network/socket.hpp"
#include "protocol/framing.hpp"

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace messaging {

// ---------------------------------------------------------------------------
// TcpTransport — Implementation of ITransport over TCP Sockets.
//
// Encapsulates Socket connection establishment, length-prefixed framing,
// thread-safe sending, topic subscription management, and message dispatching.
//
// Key Features:
// 1. Thread-safe publishing: multiple threads can publish concurrently.
// 2. Flexible event handling: supports both dedicated background thread (start)
//    and polling from caller thread (poll).
// 3. Callback dispatch: routes incoming messages to registered topic handlers.
// ---------------------------------------------------------------------------
class TcpTransport : public ITransport
{
  public:
    TcpTransport();
    ~TcpTransport() override;

    // Non-copyable, non-movable
    TcpTransport(const TcpTransport&) = delete;
    TcpTransport& operator=(const TcpTransport&) = delete;
    TcpTransport(TcpTransport&&) = delete;
    TcpTransport& operator=(TcpTransport&&) = delete;

    bool connect(const std::string& host, int port) override;
    void disconnect() override;
    bool is_connected() const override;

    bool publish(const std::string& topic, const std::vector<uint8_t>& payload) override;
    bool publish(const std::string& topic, const std::string& message) override;

    bool subscribe(const std::string& topic, MessageCallback callback) override;
    bool unsubscribe(const std::string& topic) override;

    int poll(int timeout_ms = 0) override;
    bool start() override;
    void stop() override;

    SocketHandle get_raw_handle() const;

  private:
    void background_loop();
    void dispatch(const ParsedMessage& msg);

    std::unique_ptr<Socket> m_socket;
    std::unique_ptr<FramedSocket> m_framed;

    std::mutex m_sendMutex;
    std::mutex m_subMutex;
    std::unordered_map<std::string, std::vector<MessageCallback>> m_callbacks;

    std::atomic<bool> m_connected{false};
    std::atomic<bool> m_running{false};
    std::thread m_workerThread;
};

} // namespace messaging

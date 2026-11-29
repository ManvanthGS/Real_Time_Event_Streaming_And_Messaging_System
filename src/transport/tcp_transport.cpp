#include "transport/tcp_transport.hpp"
#include "network/common.hpp"

#ifndef _WIN32
#include <sys/select.h>
#endif

#include <algorithm>
#include <iostream>

namespace messaging {

TcpTransport::TcpTransport()
    : m_socket(nullptr)
    , m_framed(nullptr)
{
}

TcpTransport::~TcpTransport()
{
    disconnect();
}

bool TcpTransport::connect(const std::string& host, int port)
{
    disconnect();

    auto sock = std::make_unique<Socket>();
    if (!sock->create() || !sock->connect(host, port))
    {
        return false;
    }

    m_socket = std::move(sock);
    m_framed = std::make_unique<FramedSocket>(*m_socket);
    m_connected = true;
    return true;
}

void TcpTransport::disconnect()
{
    if (!m_connected.exchange(false) && !m_socket)
    {
        return;
    }

    stop();

    std::lock_guard<std::mutex> lock(m_sendMutex);
    if (m_socket)
    {
        m_socket->close();
    }
    m_framed.reset();
    m_socket.reset();

    {
        std::lock_guard<std::mutex> sub_lock(m_subMutex);
        m_callbacks.clear();
    }
}

bool TcpTransport::is_connected() const
{
    return m_connected && m_socket && m_socket->is_valid();
}

bool TcpTransport::publish(const std::string& topic, const std::vector<uint8_t>& payload)
{
    if (!is_connected())
    {
        return false;
    }

    std::lock_guard<std::mutex> lock(m_sendMutex);
    if (!m_framed)
    {
        return false;
    }
    return m_framed->send_message(MessageType::PUBLISH, topic, payload);
}

bool TcpTransport::publish(const std::string& topic, const std::string& message)
{
    std::vector<uint8_t> payload(message.begin(), message.end());
    return publish(topic, payload);
}

bool TcpTransport::subscribe(const std::string& topic, MessageCallback callback)
{
    if (!is_connected())
    {
        return false;
    }

    bool need_wire_sub = false;
    {
        std::lock_guard<std::mutex> lock(m_subMutex);
        auto& cbs = m_callbacks[topic];
        if (cbs.empty())
        {
            need_wire_sub = true;
        }
        cbs.push_back(std::move(callback));
    }

    if (need_wire_sub)
    {
        std::lock_guard<std::mutex> lock(m_sendMutex);
        if (!m_framed)
        {
            return false;
        }
        return m_framed->send_message(MessageType::SUBSCRIBE, topic, "");
    }

    return true;
}

bool TcpTransport::unsubscribe(const std::string& topic)
{
    std::lock_guard<std::mutex> lock(m_subMutex);
    return m_callbacks.erase(topic) > 0;
}

int TcpTransport::poll(int timeout_ms)
{
    if (!is_connected() || !m_socket || !m_framed)
    {
        return -1;
    }

    SocketHandle handle = m_socket->get_handle();
    if (!IS_VALIDSOCKET(handle))
    {
        return -1;
    }

    fd_set read_fds;
    FD_ZERO(&read_fds);
    FD_SET(handle, &read_fds);

    timeval tv{};
    timeval* tv_ptr = nullptr;
    if (timeout_ms >= 0)
    {
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        tv_ptr = &tv;
    }

    int sel = select(static_cast<int>(handle) + 1, &read_fds, nullptr, nullptr, tv_ptr);
    if (sel < 0)
    {
        // Error or interrupted
        return is_connected() ? 0 : -1;
    }
    if (sel == 0)
    {
        // Timeout: no data ready
        return 0;
    }

    if (FD_ISSET(handle, &read_fds))
    {
        ParsedMessage msg;
        if (!m_framed->recv_message(msg))
        {
            disconnect();
            return -1;
        }

        dispatch(msg);
        return 1;
    }

    return 0;
}

bool TcpTransport::start()
{
    if (!is_connected())
    {
        return false;
    }
    if (m_running.exchange(true))
    {
        return true; // Already running
    }

    m_workerThread = std::thread(&TcpTransport::background_loop, this);
    return true;
}

void TcpTransport::stop()
{
    if (!m_running.exchange(false))
    {
        return;
    }

    if (m_workerThread.joinable())
    {
        m_workerThread.join();
    }
}

SocketHandle TcpTransport::get_raw_handle() const
{
    return m_socket ? m_socket->get_handle() : INVALID_SOCKET;
}

void TcpTransport::background_loop()
{
    while (m_running && m_connected)
    {
        int res = poll(100); // 100ms periodic timeout to check m_running
        if (res < 0)
        {
            m_connected = false;
            break;
        }
    }
    m_running = false;
}

void TcpTransport::dispatch(const ParsedMessage& msg)
{
    if (msg.type != MessageType::DATA)
    {
        return;
    }

    std::vector<MessageCallback> targets;
    {
        std::lock_guard<std::mutex> lock(m_subMutex);
        auto it = m_callbacks.find(msg.topic);
        if (it != m_callbacks.end())
        {
            targets = it->second;
        }
    }

    // Execute callbacks outside lock (Snapshot pattern)
    for (const auto& cb : targets)
    {
        if (cb)
        {
            cb(msg.topic, msg.payload);
        }
    }
}

} // namespace messaging

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// ---------------------------------------------------------------------------
// ITransport — Abstract Transport Interface
//
// Core abstraction decoupling high-level application logic (Producers,
// Consumers, Market Data Feed Handlers) from the low-level communication
// protocol (TCP Broker, UDP Multicast, Shared Memory IPC, etc.).
//
// DESIGN PRINCIPLES:
// 1. Protocol-Agnostic: Callers publish and subscribe to topics without caring
//    whether bytes travel via TCP sockets, UDP datagrams, or kernel-bypass queues.
// 2. Dual Dispatch Support:
//    - Asynchronous / Callback-driven: Register callbacks per topic via subscribe().
//    - Background or Polled execution: Run in background thread via start(),
//      or drive explicitly on the calling thread via poll().
// 3. Zero Protocol Leakage: No socket file descriptors, IP headers, or framing
//    internals leak above this interface.
// ---------------------------------------------------------------------------

namespace messaging {

/// Callback invoked when a message arrives for a subscribed topic.
/// Parameters: topic, payload bytes.
using MessageCallback = std::function<void(const std::string& topic, const std::vector<uint8_t>& payload)>;

class ITransport
{
  public:
    virtual ~ITransport() = default;

    /// Connect to the transport endpoint.
    /// For TCP: host and port specify the broker address.
    /// For UDP Multicast (Phase 5): host can be multicast IP, port is multicast port.
    virtual bool connect(const std::string& host, int port) = 0;

    /// Gracefully disconnect and clean up connection resources.
    virtual void disconnect() = 0;

    /// Check if transport is currently connected and healthy.
    virtual bool is_connected() const = 0;

    /// Publish binary payload to a topic.
    virtual bool publish(const std::string& topic, const std::vector<uint8_t>& payload) = 0;

    /// Convenience overload: Publish text message to a topic.
    virtual bool publish(const std::string& topic, const std::string& message) = 0;

    /// Subscribe to a topic with a callback handler.
    virtual bool subscribe(const std::string& topic, MessageCallback callback) = 0;

    /// Unsubscribe from a topic.
    virtual bool unsubscribe(const std::string& topic) = 0;

    /// Process incoming network events on the calling thread.
    /// Returns number of messages dispatched, or -1 on error/disconnect.
    /// Useful for single-threaded or event-loop driven applications.
    virtual int poll(int timeout_ms = 0) = 0;

    /// Start a dedicated background thread to read and dispatch incoming messages.
    virtual bool start() = 0;

    /// Stop the background receiver thread.
    virtual void stop() = 0;
};

} // namespace messaging

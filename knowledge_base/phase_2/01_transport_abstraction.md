# Transport Abstraction in Real-Time Messaging Systems

> **TL;DR:** High-performance messaging systems must not tightly couple business logic to low-level socket primitives. By introducing an `ITransport` abstraction layer, application code (Producers and Consumers) can publish and subscribe to topics seamlessly, whether the underlying bytes travel over a centralized TCP broker, brokerless UDP multicast, or inter-process shared memory (IPC).

---

## 1. Why Transport Abstraction?

In Phase 1, our `producer` and `consumer` executables directly interacted with low-level networking types:

```cpp
// Phase 1: Tight Coupling
Socket sock;
sock.create();
sock.connect("127.0.0.1", 9000);
FramedSocket framed(sock);
framed.send_message(MessageType::PUBLISH, "BTC_USD", "100.50");
```

This direct dependency violates the **Dependency Inversion Principle (DIP)**:
1. **Protocol Rigidity:** If we want to switch from TCP to UDP Multicast in Phase 5, every single producer and consumer would require major code rewrites.
2. **Leaky Abstractions:** Application code had to understand socket file descriptors, IP addresses, ports, framing headers, and connection retries.
3. **Testing Friction:** It was impossible to mock the network layer for automated unit tests without spinning up real TCP sockets.

By introducing the `ITransport` interface in Phase 2:

```cpp
// Phase 2: Decoupled via ITransport
std::unique_ptr<ITransport> transport = std::make_unique<TcpTransport>();
transport->connect("127.0.0.1", 9000);
transport->publish("BTC_USD", "100.50");
```

The application now only cares about **what** it wants to send, not **how** bytes are packaged or transmitted across the wire.

---

## 2. Dynamic vs. Static Polymorphism on the Hot Path

One of the most critical debates in low-latency C++ systems design is whether to use **dynamic polymorphism** (virtual functions and vtables) or **static polymorphism** (C++ templates and concepts).

### Dynamic Polymorphism (Object-Oriented Interfaces)
```cpp
class ITransport {
public:
    virtual ~ITransport() = default;
    virtual bool publish(const std::string& topic, const std::vector<uint8_t>& payload) = 0;
};
```
* **Pros:** Clean separation of header interface from implementation. Dynamic runtime switching (e.g. passing `--transport tcp` or `--transport udp` at startup). Fast compilation times.
* **Cons:** 
  1. *vtable pointer indirection:* Each virtual call dereferences `this->vptr` ($\approx$ 1–3 ns).
  2. *Inlining barrier:* The compiler cannot inline the function across the virtual boundary, resulting in function call overhead (saving registers to the stack) and missed loop vectorization opportunities.

### Is the Virtual Call Overhead Significant in TCP?
In Phase 2, the system uses standard kernel TCP sockets. Consider the latency budget:
* Virtual method dispatch: $\approx$ **2 nanoseconds**
* Linux `send()` / `recv()` system call: $\approx$ **150 – 300 nanoseconds**
* Kernel TCP/IP stack traversal: $\approx$ **2,000 – 5,000 nanoseconds**
* Physical network / loopback transmission: $\approx$ **5,000 – 20,000 nanoseconds**

The virtual method dispatch accounts for **less than 0.05%** of total round-trip time. It is completely negligible compared to operating system syscall overhead.

### Static Polymorphism (C++20 Concepts for Phase 5 & 7)
In later phases (Kernel Bypass / DPDK), where system calls are eliminated and latency drops into the sub-microsecond range, we can transition from virtual interfaces to C++20 Concepts:

```cpp
template <typename T>
concept Transport = requires(T t, const std::string& topic, const std::vector<uint8_t>& payload) {
    { t.publish(topic, payload) } -> std::same_as<bool>;
};

template <Transport T>
class FastPublisher {
    T m_transport; // Zero vtable, fully inlined
};
```

---

## 3. Event Dispatch Models: Push (Callbacks) vs. Pull (Polling)

An effective transport abstraction must support both execution models:

### 1. Push Model (Callback / Observer)
The consumer registers a lambda or function pointer. When data arrives, the transport immediately invokes the callback:
```cpp
transport->subscribe("ORDERS", [](const std::string& topic, const std::vector<uint8_t>& payload) {
    process_order(payload);
});
transport->start(); // Runs background receiver thread
```
* **Best for:** GUI applications, multi-threaded worker nodes, event-driven microservices.
* **Gotcha:** Callbacks run on the background receiver thread. If the callback performs heavy processing or acquires locks, it can delay the receipt of subsequent network packets.

### 2. Pull / Polling Model (Reactor Loop)
The consumer controls the execution thread and explicitly drains events:
```cpp
while (running) {
    int events = transport->poll(10); // Process available messages with 10ms timeout
}
```
* **Best for:** Game loops, deterministic trading engines, single-threaded high-throughput reactors where thread-switching overhead must be strictly zero.

Our `ITransport` and `TcpTransport` support **both** paradigms: `start()` for background thread dispatch, and `poll()` for caller-thread execution.

---

## 4. Concurrency & The Snapshot Pattern in `TcpTransport`

Inside `TcpTransport`, thread safety requires careful lock management:

1. **Concurrent Publishing:** Multiple application threads may invoke `publish()` simultaneously. A dedicated `m_sendMutex` ensures that message frames are written contiguously without packet tearing or interleaving.
2. **Safe Callback Dispatch (Deadlock Prevention):** If a user callback calls `subscribe()` or `publish()` from inside the callback, holding a mutex during callback execution would cause an immediate **deadlock**.

To eliminate this risk, `TcpTransport` uses the **Snapshot Pattern**:

```cpp
void TcpTransport::dispatch(const ParsedMessage& msg)
{
    std::vector<MessageCallback> targets;
    {
        // 1. Snapshot callback list under lock
        std::lock_guard<std::mutex> lock(m_subMutex);
        auto it = m_callbacks.find(msg.topic);
        if (it != m_callbacks.end()) {
            targets = it->second;
        }
    } // 2. Mutex is released BEFORE user code runs!

    // 3. Safe invocation outside the lock
    for (const auto& cb : targets) {
        cb(msg.topic, msg.payload);
    }
}
```

---

## 5. Summary & Key Takeaways

1. **Decoupling is Essential:** High-level publishers and consumers should never interact directly with raw sockets or network framing.
2. **Abstraction Cost is Contextual:** A 2ns vtable lookup is irrelevant when calling 300ns OS syscalls, but becomes relevant in kernel-bypass environments.
3. **Dual Execution Models:** Supporting both callback dispatch (`start()`) and polling loops (`poll()`) provides flexibility for both multi-threaded and single-threaded architectures.
4. **Always Protect Against Callback Re-entrancy:** Never hold internal transport locks while executing external user-supplied callbacks.

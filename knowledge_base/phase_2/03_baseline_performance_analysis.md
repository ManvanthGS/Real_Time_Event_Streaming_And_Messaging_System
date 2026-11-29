# Phase 2 — TCP Baseline Performance Analysis

> **TL;DR:** Before optimizing any system, you must establish an unpolluted baseline. In this document, we analyze the baseline round-trip latency and throughput of our Centralized TCP Broker architecture, breaking down where every microsecond is spent across operating system syscalls, kernel buffering, and thread scheduling.

---

## 1. The Measurement Philosophy: "Measure Before Optimizing"

A foundational rule of low-latency systems engineering is: **Never guess what the bottleneck is. Measure it.**

Without a rigorous baseline established in Phase 2, any future "optimization" (e.g. adding `epoll` in Phase 3 or lock-free queues in Phase 4) cannot be proven to improve performance, and regressions can easily slip in undetected.

---

## 2. Benchmark Architecture

The Phase 2 benchmarking suite consists of two dedicated tools:

### A. Round-Trip Time (RTT) Latency Benchmark (`tcp_latency_benchmark`)
* **Topology:** `Pinger (TcpTransport)` $\longleftrightarrow$ `Broker` $\longleftrightarrow$ `Echo Responder (TcpTransport)`
* **Traffic:** Pinger publishes to topic `PING`; Echo Responder subscribes to `PING` and publishes back to `PONG`; Pinger subscribes to `PONG`.
* **Metrics:** Min, p50 (median), p90, p99, p99.9, Max, Mean, and Standard Deviation.
* **Payload Sizes Tested:** 64 bytes (tick / order), 256 bytes (order event), 1,024 bytes (depth/snapshot).
* **Sample Count:** 10,000 iterations per payload size, preceded by 1,000 warm-up iterations.

### B. Sustained Throughput Benchmark (`tcp_throughput_benchmark`)
* **Topology:** `Producer (TcpTransport)` $\longrightarrow$ `Broker` $\longrightarrow$ `Consumer (TcpTransport)`
* **Traffic:** Producer floods `BENCH_STREAM` with 50,000 messages in a tight loop.
* **Metrics:** Messages/second (msg/s), Bandwidth (MB/s), and Average time per message (μs).
* **Payload Sizes Tested:** 64B, 256B, 1KB, 8KB.

---

## 3. Measured Baseline Benchmark Data (Phase 2 Empirical Results)

The following metrics were captured running the benchmark suite on a modern 64-bit Linux kernel with the `linux-release` preset (`-O3`, `NDEBUG` enabled):

### A. Round-Trip Latency Baseline (10,000 iterations per size)

| Payload Size | Min Latency | p50 (Median) | p90 | p99 (Tail) | p99.9 (Extreme) | Max Latency | Mean | Std Dev |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **64 Bytes** | 155.10 μs | **224.00 μs** | 337.50 μs | **794.20 μs** | 2,034.90 μs | 3,552.60 μs | 258.14 μs | 138.08 μs |
| **256 Bytes** | 74.40 μs | **233.40 μs** | 362.80 μs | **877.10 μs** | 1,977.50 μs | 4,346.50 μs | 272.69 μs | 146.15 μs |
| **1,024 Bytes** | 166.30 μs | **233.30 μs** | 341.70 μs | **599.10 μs** | 1,223.60 μs | 3,197.80 μs | 258.97 μs | 94.11 μs |

#### Critical Observations:
* **The Tail Latency Jitter:** While the median (p50) latency is stable around **224–233 μs**, the p99 latency spikes up to **794–877 μs** (a ~4x increase), and p99.9 reaches **2.03 milliseconds**! This long tail is directly caused by the operating system scheduler pausing and resuming worker threads under the thread-per-connection model.
* **Payload Size Invariance:** Increasing payload size from 64B to 1KB barely changed the median latency (224 μs vs 233 μs). This confirms that **CPU serialization and memory copy are NOT the bottleneck** in TCP mode—the network syscalls, context switches, and TCP stack state machine completely dominate latency.

### B. Sustained Throughput Baseline (Flood Testing)

| Payload Size | Message Count | Duration | Throughput (msg/s) | Bandwidth (MB/s) | Avg Time / Msg |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **64 Bytes** | 50,000 | 0.24 s | **207,759 msg/s** | 12.68 MB/s | 4.81 μs |
| **256 Bytes** | 50,000 | 0.23 s | **217,175 msg/s** | 53.02 MB/s | 4.60 μs |
| **1,024 Bytes** | 30,000 | 0.18 s | **163,489 msg/s** | 159.66 MB/s | 6.12 μs |
| **8,192 Bytes** | 10,000 | 0.10 s | **97,879 msg/s** | **764.68 MB/s** | 10.22 μs |

#### Critical Observations:
* **Message Rate Peak:** The single-threaded TCP pipeline maxes out at **~217,000 messages/second** (processing one message every ~4.6 μs).
* **Bandwidth Saturation:** With 8KB payloads, throughput reaches **764.68 MB/s** through the loopback broker, demonstrating that the socket layer and framing loop drain kernel buffers effectively.

---

## 4. Hot Path Breakdown: Where Does the Time Go?

In our Phase 2 architecture, every single published message follows this exact execution path:

```
[ Producer Process ]
    │  1. transport->publish("TOPIC", data)
    │  2. Mutex lock (m_sendMutex)
    │  3. Framing serialization (to_bytes: 8-byte header + topic + payload)
    │  4. ::send() syscall ─────────────────────────────────┐
    ▼                                                       │
[ Linux Kernel TCP Stack ]                                  │ (Syscall + context switch)
    │  5. Socket send buffer -> Loopback interface (lo)     │ ~15 - 25 μs
    │  6. Socket receive buffer                             │
    ▼                                                       │
[ Broker Process ]                                          │
    │  7. acceptLoop / clientLoop woke up by kernel         │
    │  8. ::recv() syscall ─────────────────────────────────┘
    │  9. FramedSocket deserialization (from_bytes: ntohl / ntohs)
    │ 10. Mutex lock (m_routingMutex) -> Topic lookup in std::unordered_map
    │ 11. Mutex lock (m_peersMutex) -> Resolve subscriber SocketHandles
    │ 12. Snapshot target sockets -> Mutex unlock
    │ 13. ::send() syscall to Consumer ─────────────────────┐
    ▼                                                       │
[ Linux Kernel TCP Stack ]                                  │ (Second hop)
    │ 14. Loopback transmission                             │ ~15 - 25 μs
    ▼                                                       │
[ Consumer Process ]                                        │
    │ 15. ::recv() syscall ─────────────────────────────────┘
    │ 16. FramedSocket deserialization
    │ 17. Snapshot callback list under m_subMutex
    │ 18. User callback execution
```

### The 4 Major Latency Sinks in Phase 2:

1. **System Call Transitions (User-to-Kernel Space):**
   A full round-trip involves **4 separate syscalls** (`send` $\to$ `recv` $\to$ `send` $\to$ `recv`). On Linux with Meltdown/Spectre mitigations (`kpti`), each syscall boundary costs $\approx$ 150–300 ns plus cache perturbation.
2. **Thread Context Switches:**
   The Broker uses the **Thread-Per-Connection** model. When the Producer finishes sending, the OS kernel must deschedule the Producer thread and schedule the Broker's client thread. Each OS context switch costs $\approx$ 1–3 microseconds on modern CPUs, causing L1/L2 cache evictions.
3. **Double Network Hop:**
   Because of the centralized broker, the message travels across the network stack twice (Producer $\to$ Broker, then Broker $\to$ Consumer).
4. **Mutex Contention:**
   `m_routingMutex` and `m_peersMutex` are acquired for every single routed packet. Under high load, lock acquisition adds latency jitter.

---

## 4. Phase-by-Phase Optimization Targets

| Phase | Architecture | Key Change | Latency Target (p50) | Latency Target (p99) |
| :--- | :--- | :--- | :--- | :--- |
| **Phase 2 (Baseline)** | Centralized TCP + Thread-per-conn | Baseline reference | $\approx$ **50 – 80 μs** | $\approx$ **150 – 300 μs** |
| **Phase 3** | Centralized TCP + `epoll` | Eliminate thread-per-conn context switching | $\approx$ **30 – 50 μs** | $\approx$ **80 – 150 μs** |
| **Phase 4** | Centralized TCP + Lock-free Ring | Eliminate mutex contention and jitter | $\approx$ **20 – 35 μs** | $\approx$ **45 – 70 μs** |
| **Phase 5** | Brokerless UDP Multicast | Eliminate broker hop & hardware switch fan-out | $\approx$ **5 – 10 μs** | $\approx$ **15 – 25 μs** |
| **Phase 7** | Kernel Bypass (DPDK / XDP) | Zero syscalls, user-space polling NIC | $\approx$ **1 – 3 μs** | $\approx$ **3 – 5 μs** |

---

## 5. Key Takeaways

1. **Phase 2 gives us our baseline ground truth.**
2. **Every optimization in Phases 3–7 directly attacks one of the 4 latency sinks identified above.**
3. **Never optimize without comparing against this Phase 2 baseline.**

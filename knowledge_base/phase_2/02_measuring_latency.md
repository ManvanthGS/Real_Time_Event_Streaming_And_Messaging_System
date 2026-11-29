# Measuring Latency in Low-Latency & Real-Time Systems

> **TL;DR:** Measuring latency is deceivingly difficult. Averages hide disastrous latency spikes, naive benchmark loops suffer from **Coordinated Omission**, and improper clock selection introduces measurement noise. In financial and real-time systems, we optimize for **tail latency (p99 and p99.9)**, not average latency.

---

## 1. Why Averages Lie: The Tyranny of the Mean

In web development, teams often brag about an "average response time of 5 ms." In low-latency and financial trading systems, **the average is completely meaningless**.

Consider a system processing 10,000 messages:
* 9,990 messages take **10 microseconds**.
* 10 messages suffer a garbage collection or thread context switch pause of **10,000 microseconds** (10 ms).

$$\text{Average Latency} = \frac{(9990 \times 10) + (10 \times 10000)}{10000} = \frac{99900 + 100000}{10000} \approx 20\,\mu\text{s}$$

The average reports **20 μs**, looking phenomenal. But those 10 delayed orders were blown out by **10 ms**, resulting in missed trades or arbitrage losses. 

In a pipeline of 10 microservices, a single user request touching multiple services will experience the p99 latency of at least one service more than **63% of the time**:

$$P(\text{Hit at least one p99}) = 1 - (0.99)^{100} \approx 63.4\%$$

---

## 2. Percentiles Explained: The Distribution Tail

To understand real-world behavior, we record high-resolution timestamps for every transaction and sort them into percentiles:

```
[  p50 (Median)  ] ──► 50% of requests are faster than this. The typical case.
[  p90           ] ──► 90% of requests are faster than this.
[  p99           ] ──► 1 in 100 requests is slower than this. "Tail latency".
[  p99.9         ] ──► 1 in 1,000 requests is slower than this. Severe jitter.
[  Max           ] ──► The absolute worst single request observed.
```

### Anatomy of a Latency Distribution
Latency distributions are **never normal (Gaussian) curves**. They are almost always **multi-modal log-normal distributions**:
1. **The Fast Path Peak (L1/L2 cache hit, kernel hot path):** Sub-15 μs.
2. **The Context Switch Bump (CPU descheduled, lock contention):** 50–150 μs.
3. **The Kernel / OS Interrupt Tail (TLB shootdown, page fault, packet drop):** 1,000–10,000 μs.

---

## 3. Coordinated Omission: The Silent Benchmark Killer

Discovered by Gil Tene (CTO of Azul Systems), **Coordinated Omission** is the most widespread benchmarking bug in software engineering.

### The Problem
Imagine a simple synchronous benchmarking loop:
```cpp
// ❌ NAIVE BENCHMARK LOOP:
for (int i = 0; i < 10000; i++) {
    auto t0 = now();
    send_request_and_wait_for_response(); // Blocks here!
    auto t1 = now();
    record_latency(t1 - t0);
}
```

Now imagine the server hangs for **1 second** during request #500:
1. Request #500 takes 1,000 ms. We record one bad sample (1,000 ms).
2. **What happened to the 9,500 requests that should have been sent during that 1 second?**
3. They were never issued! The client was blocked waiting for request #500.

In the real world, thousands of clients would have arrived during that 1-second freeze and waited in the queue. But the benchmark **coordinated with the server to omit the measurements of all those stalled requests**. The resulting p99 appears to be nearly instantaneous, when in reality thousands of requests would have timed out.

### How to Fix Coordinated Omission
1. **Paced Generation:** Schedule sends on a fixed, independent timer (e.g. 1 message every 100 μs), decoupled from when responses arrive.
2. **Corrected Latency:** If a response is delayed, record the latency from when the request **should have been sent** based on the schedule, not when the benchmark thread finally unblocked.

---

## 4. Hardware Clocks & Timing in C++

Accurately measuring nanosecond-level events requires choosing the right clock:

### 1. `std::chrono::system_clock`
* **Do NOT use for benchmarking.** It reflects real wall-clock time. If the OS adjusts time via NTP (Network Time Protocol) or daylight savings, duration calculations can become negative or artificially distorted.

### 2. `std::chrono::steady_clock`
* **The standard choice for benchmarking.** Guaranteed to be strictly monotonic (never moves backward).
* On modern 64-bit Linux, `steady_clock::now()` uses the kernel **vDSO** (`clock_gettime(CLOCK_MONOTONIC)`), which avoids a full context-switch syscall and executes in $\approx$ 15–25 nanoseconds.

### 3. CPU Time Stamp Counter (`rdtsc` / `rdtscp`)
* In extreme low-latency environments (Phase 7), even a 20ns vDSO clock call is too slow.
* CPUs provide a hardware cycle counter instruction (`__rdtsc()`) that executes in **sub-nanosecond** time:

```cpp
#include <x86intrin.h>

inline uint64_t rdtsc_fenced() {
    // Instruction serialization barrier prevents out-of-order execution
    _mm_lfence();
    return __rdtsc();
}
```
* *Caveat:* The CPU frequency must be invariant (`constant_tsc` in `/proc/cpuinfo`), and threads must be pinned to a specific core to prevent migrating across different CPU TSC offsets.

---

## 5. Summary & Key Takeaways

1. **Never benchmark with averages.** Use p50, p90, p99, and p99.9 percentiles.
2. **Beware Coordinated Omission.** Decouple send schedules from receive waits when measuring open-model systems.
3. **Always use monotonic clocks.** Never use `system_clock` for latency durations.
4. **Warm up the system.** The first 1,000 runs include JIT/compilation artifacts, cache misses, and page allocation penalties that do not reflect steady-state production performance.

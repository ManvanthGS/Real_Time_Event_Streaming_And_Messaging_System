# Real-Time Event Streaming and Messaging System

> A from-scratch C++ pub/sub messaging broker built for low-latency real-time scenarios.
> Built with the dual goal of **learning every layer** and **achieving measurable performance**.

---

## Overview

This project implements a TCP-based pub/sub messaging system in C++ with no third-party
networking or serialization libraries. Every layer — from BSD sockets to the binary wire
protocol — is built and understood from first principles.

**Target use cases:** Market data streaming, order routing, strategy event buses, real-time analytics.

**Design philosophy:** *Learn by building. Measure before optimizing. Never guess.*

---

## Project Status

| Phase | Goal | Status |
|---|---|---|
| **Phase 0** | Foundation — fix all correctness bugs | ✅ Complete |
| **Phase 1** | Broker core — topic routing (SUBSCRIBE / PUBLISH / DATA) | ✅ Complete |
| **Phase 2** | Transport abstraction & Baseline TCP Benchmarking | ✅ **Complete** |
| **Phase 3** | TCP Optimization: Event Loops (`epoll`/`IOCP`) | 🔲 Next |
| **Phase 4** | TCP Optimization: Lock-Free Ring Buffers | 🔲 Planned |
| **Phase 5** | Brokerless Strategy: UDP Multicast | 🔲 Planned |
| **Phase 6** | UDP Reliability Layer (Sequence numbers, NAKs) | 🔲 Planned |
| **Phase 7** | Kernel Bypass (DPDK / XDP) | 🔲 Planned |

---

## ✅ Phase 0 — What Was Built & Fixed

Phase 0 audited the initial skeleton and fixed **6 critical correctness bugs** before any
feature work began. The principle: *make it correct first, then make it fast*.

### Bugs Fixed

| # | Bug | Severity | Root Cause | Fix |
|---|---|---|---|---|
| 1 | **Data race in `receiveLoop`** | 🔴 Critical (UB) | Mutex released before socket access; another thread could free the socket in the gap | Changed peer map from `unique_ptr` → `shared_ptr`. Take a copy (bumping ref-count) while locked, then use it after releasing the mutex. The socket lives as long as the copy exists. |
| 2 | **No TCP message framing** | 🔴 Critical | TCP is a byte stream — `recv()` returns arbitrary byte counts, splitting or merging messages silently | New `FramedSocket` class + `recv_exact()`. Always reads exactly `sizeof(header)` bytes, parses the `length` field, then reads exactly that many body bytes. |
| 3 | **Broadcast holds global mutex during I/O** | 🔴 Critical | `send()` is blocking; holding the lock for all sends starves every other thread | Snapshot `shared_ptr` vector under lock (microseconds), release lock, then do all sends outside it. |
| 4 | **Thread-per-connection model** | 🟡 Scalability | One OS thread per peer — 8 MB stack each, context-switch overhead, no graceful join | **Acknowledged** — will be replaced with an epoll/IOCP event loop in Phase 2. |
| 5 | **Partial `send()` unhandled** | 🔴 Critical | `send()` can return fewer bytes than requested (kernel buffer full); return value was ignored | New `send_all()` retry loop that keeps sending until all bytes are queued or an error occurs. |
| 6 | **No endian-safe serialization** | 🔴 Critical | Multi-byte header fields written in host byte order (little-endian on x86) — garbage on cross-platform communication | `MessageHeader::to_bytes()` / `from_bytes()` using `htonl`/`ntohs`. All wire values are now big-endian regardless of host CPU. |

### New Components Added

#### `FramedSocket` (`include/protocol/framing.hpp`)

Wraps a `Socket` with the project's length-prefix framing protocol.

```
Wire Frame:
┌──────────────────────────────────────────────────────────┐
│  length       (uint32, 4 bytes, network byte order)      │  ← total frame size
│  type         (uint16, 2 bytes, network byte order)      │  ← MessageType enum
│  topic_length (uint16, 2 bytes, network byte order)      │  ← topic byte count
├──────────────────────────────────────────────────────────┤
│  topic        (topic_length bytes, UTF-8)                │
├──────────────────────────────────────────────────────────┤
│  payload      (remaining bytes)                          │
└──────────────────────────────────────────────────────────┘
```

- `send_message()` — builds a single contiguous frame buffer and calls `send_all()` (one syscall)
- `recv_message()` — calls `recv_exact()` twice: once for the 8-byte header, once for the body
- Header validation before allocation: rejects frames with `length > 64 MB` or inconsistent `topic_length`

#### `Socket::send_all()` / `Socket::recv_exact()`

```cpp
// send_all: retries until all N bytes are sent or an error occurs
bool Socket::send_all(const std::vector<uint8_t>& data);

// recv_exact: loops until exactly `size` bytes are accumulated
bool Socket::recv_exact(std::vector<uint8_t>& buffer, size_t size);
```

Both are the correct low-level primitives for working with a TCP byte stream.

#### Endian-Safe `MessageHeader`

```cpp
// Serialize to network byte order — the only correct way to put a header on the wire
void MessageHeader::to_bytes(std::vector<uint8_t>& buf) const;

// Deserialize from network byte order back to host integers
static MessageHeader MessageHeader::from_bytes(const uint8_t* data);
```

### Files Changed in Phase 0

| File | Change |
|---|---|
| `include/protocol/message.hpp` | Added `to_bytes()` / `from_bytes()` with `htonl`/`ntohs` |
| `include/protocol/framing.hpp` | **New** — `FramedSocket` and `ParsedMessage` |
| `src/protocol/framing.cpp` | **New** — framing implementation |
| `include/network/socket.hpp` | Added `send_all()`, `recv_exact()` |
| `src/network/socket.cpp` | Implemented `send_all()`, `recv_exact()` |
| `include/network/messaging_node.hpp` | `unique_ptr` → `shared_ptr` for peer map |
| `src/network/messaging_node.cpp` | Fixed Bugs 1, 2, 3 with annotated before/after comments |
| `CMakeLists.txt` | Added `src/protocol/framing.cpp` to build |
| `docs/DESIGN.md` | **New** — living design document |
| `knowledge_base/` | **New** — 138 KB of reference documentation |

### Knowledge Base Created

All concepts learned in Phase 0 are documented in `knowledge_base/phase_0/`:

| Document | Topic | Size |
|---|---|---|
| `01_tcp_stream_semantics.md` | TCP byte stream, 3 framing strategies, `recv_exact`, Nagle's algorithm | 16 KB |
| `02_data_races_and_mutex_scope.md` | Data races, UB, mutex scope, `shared_ptr` ownership, snapshot pattern | 31 KB |
| `03_partial_io_handling.md` | Kernel send/recv buffers, `SO_SNDBUF`, retry loops, blocking vs. non-blocking | 39 KB |
| `04_network_byte_order.md` | Endianness, `htonl` family, struct padding, aliasing, Protobuf comparison | 25 KB |
| `05_thread_per_connection_problem.md` | OS thread costs, C10K problem, context switching, epoll preview | 27 KB |

---

## ✅ Phase 1 — Broker Core & Pub/Sub Routing

Phase 1 introduced the core messaging functionality, replacing the initial P2P `MessagingNode` with a dedicated centralized `Broker` architecture.

### What Was Built

1. **Broker Core (`broker.cpp`)**: A centralized routing engine that accepts connections and routes messages. 
2. **O(1) Topic Routing**: Implemented an `std::unordered_map<std::string, std::vector<SocketHandle>>` to act as the topic registry. When a `PUBLISH` message is received, the broker performs an O(1) hash lookup to instantly find all subscribers.
3. **Dedicated Executables**: Code was decoupled into three distinct binaries to model a real environment:
   - `broker`: The central routing node.
   - `producer`: CLI tool to connect and `PUBLISH` to a topic.
   - `consumer`: CLI tool to connect, `SUBSCRIBE`, and listen to a topic.
4. **Snapshot Fan-out**: Mutex contention was minimized during topic broadcast. The broker locks the routing table just long enough to copy the list of active subscribers into a local `std::vector`, releases the lock, and then iterates the local copy to dispatch I/O (which can block).

### Knowledge Base Entries Created (Phase 1)

Concepts learned during Phase 1 are detailed in `knowledge_base/phase_1/`:
- `01_pubsub_model.md`: Decoupling benefits, topic fan-out, and delivery semantics.
- `02_hash_tables_for_routing.md`: `std::unordered_map` internals, O(1) lookup, and cache locality.
- `03_binary_protocol_design.md`: Hand-rolled binary overhead vs JSON/Protobuf, and our framing spec.

---

## ✅ Phase 2 — Transport Abstraction & Baseline Benchmarking

Phase 2 decoupled application logic from the underlying network protocols and established our ground-truth performance baseline.

### What Was Built in Phase 2

1. **Transport Abstraction (`ITransport`)**: Created a protocol-agnostic abstract interface (`include/transport/itransport.hpp`) providing `connect()`, `disconnect()`, `publish()`, `subscribe()`, `poll()`, and `start()`.
2. **`TcpTransport` Implementation**: Encapsulated TCP socket management, framed binary serialization, thread-safe publishing, and topic callback routing.
3. **Decoupled Producers and Consumers**: Refactored `producer_main.cpp` and `consumer_main.cpp` to code directly against `ITransport` rather than raw sockets or framing adapters.
4. **Clean Broker Lifecycle**: Fixed the blocking accept loop in `Broker` using a non-blocking `select()` timeout check, making `Broker::stop()` cleanly joinable in under 100ms.
5. **High-Precision Benchmarking Suite**:
   - `tcp_latency_benchmark`: Measures round-trip time (RTT) across 10,000 iterations per payload size, calculating min, p50, p90, p99, p99.9, and max.
   - `tcp_throughput_benchmark`: Stresses the broker with continuous streams of up to 50,000 messages to measure sustained msg/s and MB/s bandwidth.

### Phase 2 Empirical Baseline Performance

**Latency Baseline (`linux-release`, -O3, 10,000 runs):**
| Payload Size | Min Latency | p50 (Median) | p90 | p99 (Tail) | p99.9 | Mean |
|---|---|---|---|---|---|---|
| **64 Bytes** | 155.10 μs | **224.00 μs** | 337.50 μs | **794.20 μs** | 2,034.90 μs | 258.14 μs |
| **256 Bytes** | 74.40 μs | **233.40 μs** | 362.80 μs | **877.10 μs** | 1,977.50 μs | 272.69 μs |
| **1,024 Bytes** | 166.30 μs | **233.30 μs** | 341.70 μs | **599.10 μs** | 1,223.60 μs | 258.97 μs |

**Throughput Baseline (`linux-release`, -O3):**
| Payload Size | Count | Throughput | Bandwidth | Avg Time/Msg |
|---|---|---|---|---|
| **64 Bytes** | 50,000 | **207,759 msg/s** | 12.68 MB/s | 4.81 μs |
| **256 Bytes** | 50,000 | **217,175 msg/s** | 53.02 MB/s | 4.60 μs |
| **1,024 Bytes** | 30,000 | **163,489 msg/s** | 159.66 MB/s | 6.12 μs |
| **8,192 Bytes** | 10,000 | **97,879 msg/s** | **764.68 MB/s** | 10.22 μs |

### Knowledge Base Entries Created (Phase 2)

- `01_transport_abstraction.md`: `ITransport` design, dynamic vs static polymorphism, push vs pull event dispatching.
- `02_measuring_latency.md`: Latency distributions, p50/p90/p99 percentiles, Coordinated Omission, monotonic clocks vs rdtsc.
- `03_baseline_performance_analysis.md`: Empirical Phase 2 results, syscall overhead, context switch bottlenecks, optimization targets.

---

## Architecture

### Current (Phase 2)

```
┌──────────────────────────────────────────────────────────┐
│  Producer CLI    Consumer CLI                            │
├──────────────────────────────────────────────────────────┤
│  Transport Abstraction — ITransport                      │
├──────────────────────────────────────────────────────────┤
│  Transport Driver — TcpTransport                         │
├──────────────────────────────────────────────────────────┤
│  Broker Core — Topic Registry (unordered_map), Routing    │
├──────────────────────────────────────────────────────────┤
│  Protocol Layer — FramedSocket, MessageHeader             │
├──────────────────────────────────────────────────────────┤
│  Network Layer — Socket (RAII, blocking TCP)              │
├──────────────────────────────────────────────────────────┤
│  Platform Layer — Linux / Windows compile-time selection │
└──────────────────────────────────────────────────────────┘
```

### Target (Dual-Mode Platform)

```
┌─────────────────────────────────────────────────────────┐
│                    Application Layer                     │
│               Producer CLI    Consumer CLI               │
├─────────────────────────────────────────────────────────┤
│                Transport Abstraction (ITransport)        │
├──────────────────────────────┬──────────────────────────┤
│    Strategy A: TCP Broker    │ Strategy B: Brokerless   │
│   (Centralized, WAN/Cloud)   │   (UDP Multicast, LAN)   │
├──────────────────────────────┼──────────────────────────┤
│   epoll/IOCP Event Loop      │ Sequence Numbers & NAKs  │
│   Lock-Free Ring Buffers     │ Zero-Copy UDP Sockets    │
├──────────────────────────────┴──────────────────────────┤
│                    Platform Layer                        │
│     Standard OS Network Stack or Kernel Bypass (DPDK)    │
└─────────────────────────────────────────────────────────┘
```

---

## Wire Protocol

```
Message Types:
  SUBSCRIBE (1)  Client → Broker  Subscribe to a topic
  PUBLISH   (2)  Client → Broker  Publish a message to a topic
  DATA      (3)  Broker → Client  Deliver a message to subscribers
```

All multi-byte integer fields are transmitted in **network byte order** (big-endian).
The `length` field always includes the 8-byte header itself.

---

## Build

### Requirements

- CMake 3.20+
- C++20 compiler: GCC 11+, Clang 13+, or MSVC 19.29+
- Linux: no additional dependencies
- Windows: WinSock2 (Windows SDK — linked automatically via `ws2_32`)

### Build & Run

#### Using CMake Presets (Recommended)
```bash
# Debug Build (with debug logging and test suite)
cmake --preset linux-debug
cmake --build --preset linux-debug -j

# Release Build (optimized -O3 for benchmarking)
cmake --preset linux-release
cmake --build --preset linux-release -j

# Run Unit & Integration Tests
./build/linux-debug/tests/messaging_system_tests

# Run Baseline Benchmarks (Release Mode)
./build/linux-release/benchmarks/tcp_latency_benchmark
./build/linux-release/benchmarks/tcp_throughput_benchmark

# Run the Pub/Sub System
# Terminal 1: Broker
./build/linux-debug/broker 9000

# Terminal 2: Consumer
./build/linux-debug/consumer 127.0.0.1 9000 BTC_USD

# Terminal 3: Producer
./build/linux-debug/producer 127.0.0.1 9000 BTC_USD
> price=105.2
```

---

## Performance Goals & Roadmap

| Metric | Phase 2 Baseline (Measured) | Phase 3 Target (`epoll`) | Phase 5 Target (UDP Multicast) | Phase 7 Target (DPDK) |
|---|---|---|---|---|
| **p50 Latency** | **224.0 μs** | < 50 μs | < 10 μs | < 2 μs |
| **p99 Tail Latency** | **794.2 μs** | < 150 μs | < 25 μs | < 5 μs |
| **Throughput** | **217K msg/s** | > 500K msg/s | > 2M msg/s | > 10M msg/s |
| **Max Connections** | ~100 (Thread/Conn) | 10,000+ | Unlimited (Hardware) | Hardware Line Rate |

---

## Cross-Platform Design

All platform differences are resolved at **compile time** (`#ifdef _WIN32`) — zero runtime cost:

| Feature | Linux | Windows |
|---|---|---|
| Socket type | `int` | `SOCKET` |
| Socket close | `::close()` | `closesocket()` |
| Error code | `errno` | `WSAGetLastError()` |
| WinSock init | N/A | `WinsockContext` RAII auto-init |
| I/O multiplexing (Phase 3) | `epoll` | IOCP |
| High-res timer (Phase 5) | `clock_gettime(CLOCK_MONOTONIC)` | `QueryPerformanceCounter` |

---

## Repository Structure

```
├── include/
│   ├── broker/
│   │   └── broker.hpp          # Centralized Broker with O(1) routing
│   ├── network/
│   │   ├── common.hpp          # Cross-platform socket types & logging
│   │   └── socket.hpp          # RAII BSD Socket with send_all/recv_exact
│   ├── protocol/
│   │   ├── message.hpp         # MessageHeader + endian-safe serialization
│   │   └── framing.hpp         # FramedSocket + ParsedMessage adapter
│   └── transport/
│       ├── itransport.hpp      # ITransport abstract interface [Phase 2]
│       └── tcp_transport.hpp   # TcpTransport implementation [Phase 2]
├── src/
│   ├── app/
│   │   ├── broker_main.cpp     # Broker executable
│   │   ├── consumer_main.cpp   # Consumer executable (uses ITransport)
│   │   └── producer_main.cpp   # Producer executable (uses ITransport)
│   ├── broker/
│   │   └── broker.cpp          # Topic registry & fan-out engine
│   ├── network/
│   │   └── socket.cpp          # RAII BSD Socket implementation
│   ├── protocol/
│   │   └── framing.cpp         # Framing adapter implementation
│   └── transport/
│       └── tcp_transport.cpp   # TcpTransport driver implementation
├── benchmarks/
│   ├── stats_helper.hpp        # Percentile calculation engine (p50, p90, p99, p99.9)
│   ├── tcp_latency_benchmark.cpp    # Round-trip latency benchmark
│   └── tcp_throughput_benchmark.cpp # Sustained throughput & bandwidth benchmark
├── tests/
│   ├── test_app.cpp            # Basic sanity tests
│   └── test_transport.cpp      # Unit & integration tests for ITransport
├── docs/
│   └── DESIGN.md               # Living design document
├── knowledge_base/
│   ├── 00_index.md             # Master index + glossary
│   ├── phase_0/                # 5 foundation bug fix articles
│   ├── phase_1/                # 3 pub/sub and binary protocol articles
│   └── phase_2/                # 3 transport abstraction & benchmarking articles
├── scripts/
│   ├── build.sh / build.ps1    # Automated preset builders
│   └── run_all.sh / run_all.ps1# Multi-node launch scripts
├── CMakeLists.txt
└── CMakePresets.json
```

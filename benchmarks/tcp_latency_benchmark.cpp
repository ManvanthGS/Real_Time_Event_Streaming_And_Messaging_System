#include "broker/broker.hpp"
#include "stats_helper.hpp"
#include "transport/tcp_transport.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

static constexpr int BENCH_PORT = 19991;

void run_latency_test(size_t payload_size, size_t iterations, size_t warmup)
{
    std::cout << "\n>>> Running Latency Benchmark: Payload = " << payload_size 
              << " bytes, Iterations = " << iterations << " (Warmup = " << warmup << ") <<<\n";

    // Prepare fixed payload with padding
    std::vector<uint8_t> base_payload(payload_size, 'X');

    // 1. Setup Echo Responder (Pong)
    messaging::TcpTransport echo_transport;
    if (!echo_transport.connect("127.0.0.1", BENCH_PORT))
    {
        std::cerr << "Failed to connect echo responder\n";
        return;
    }

    echo_transport.subscribe("PING", [&](const std::string&, const std::vector<uint8_t>& payload) {
        echo_transport.publish("PONG", payload);
    });
    echo_transport.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // 2. Setup Pinger
    messaging::TcpTransport ping_transport;
    if (!ping_transport.connect("127.0.0.1", BENCH_PORT))
    {
        std::cerr << "Failed to connect pinger\n";
        return;
    }

    std::mutex mtx;
    std::condition_variable cv;
    std::atomic<bool> pong_received{false};

    ping_transport.subscribe("PONG", [&](const std::string&, const std::vector<uint8_t>&) {
        pong_received = true;
        cv.notify_one();
    });
    ping_transport.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    std::vector<double> samples_us;
    samples_us.reserve(iterations);

    size_t total_runs = warmup + iterations;
    for (size_t i = 0; i < total_runs; ++i)
    {
        pong_received = false;
        auto start = std::chrono::steady_clock::now();

        ping_transport.publish("PING", base_payload);

        std::unique_lock<std::mutex> lock(mtx);
        cv.wait(lock, [&]() { return pong_received.load(); });

        auto end = std::chrono::steady_clock::now();
        double elapsed_us = std::chrono::duration<double, std::micro>(end - start).count();

        if (i >= warmup)
        {
            samples_us.push_back(elapsed_us);
        }
    }

    auto stats = benchmark::LatencyStats::compute(samples_us);
    stats.print("TCP Round-Trip Latency (" + std::to_string(payload_size) + " bytes)");

    ping_transport.disconnect();
    echo_transport.disconnect();
}

int main(int argc, char* argv[])
{
    std::cout << "======================================================\n";
    std::cout << "  Phase 2: TCP Baseline Latency Benchmark (RTT)\n";
    std::cout << "======================================================\n";

    // Launch in-process Broker for testing
    Broker broker;
    broker.start(BENCH_PORT);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    // Test with typical financial/event message sizes
    run_latency_test(64, 10000, 1000);   // Small event (e.g. quote tick, order fill)
    run_latency_test(256, 10000, 1000);  // Medium event (order action, telemetry)
    run_latency_test(1024, 10000, 1000); // 1KB payload

    broker.stop();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    return 0;
}

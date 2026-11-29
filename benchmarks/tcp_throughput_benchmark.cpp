#include "broker/broker.hpp"
#include "transport/tcp_transport.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

static constexpr int BENCH_PORT = 19992;

void run_throughput_test(size_t payload_size, size_t message_count)
{
    std::cout << "\n>>> Running Throughput Benchmark: Payload = " << payload_size 
              << " bytes, Count = " << message_count << " messages <<<\n";

    std::vector<uint8_t> payload(payload_size, 'A');

    // 1. Setup Consumer
    messaging::TcpTransport consumer;
    if (!consumer.connect("127.0.0.1", BENCH_PORT))
    {
        std::cerr << "Failed to connect consumer\n";
        return;
    }

    std::mutex mtx;
    std::condition_variable cv;
    std::atomic<size_t> received_count{0};

    consumer.subscribe("BENCH_STREAM", [&](const std::string&, const std::vector<uint8_t>&) {
        size_t current = ++received_count;
        if (current == message_count)
        {
            std::lock_guard<std::mutex> lock(mtx);
            cv.notify_one();
        }
    });

    consumer.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // 2. Setup Producer
    messaging::TcpTransport producer;
    if (!producer.connect("127.0.0.1", BENCH_PORT))
    {
        std::cerr << "Failed to connect producer\n";
        return;
    }

    std::cout << "  Publishing " << message_count << " messages..." << std::flush;
    auto start_time = std::chrono::steady_clock::now();

    for (size_t i = 0; i < message_count; ++i)
    {
        if (!producer.publish("BENCH_STREAM", payload))
        {
            std::cerr << "Publish failed at message " << i << "\n";
            break;
        }
    }

    // Wait until all messages are received by consumer
    {
        std::unique_lock<std::mutex> lock(mtx);
        cv.wait(lock, [&]() { return received_count.load() >= message_count; });
    }
    auto end_time = std::chrono::steady_clock::now();

    double total_sec = std::chrono::duration<double>(end_time - start_time).count();
    double msg_per_sec = static_cast<double>(message_count) / total_sec;
    double total_mb = static_cast<double>(message_count * payload_size) / (1024.0 * 1024.0);
    double mb_per_sec = total_mb / total_sec;
    double avg_us_per_msg = (total_sec / static_cast<double>(message_count)) * 1e6;

    std::cout << " Done!\n";
    std::cout << "------------------------------------------------------\n";
    std::cout << std::fixed << std::setprecision(2);
    std::cout << "  Duration:          " << total_sec << " seconds\n";
    std::cout << "  Messages/sec:      " << msg_per_sec << " msg/s\n";
    std::cout << "  Bandwidth:         " << mb_per_sec << " MB/s\n";
    std::cout << "  Avg Time/msg:      " << avg_us_per_msg << " us\n";
    std::cout << "------------------------------------------------------\n";

    producer.disconnect();
    consumer.disconnect();
}

int main(int argc, char* argv[])
{
    std::cout << "======================================================\n";
    std::cout << "  Phase 2: TCP Baseline Throughput Benchmark\n";
    std::cout << "======================================================\n";

    Broker broker;
    broker.start(BENCH_PORT);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    // Warm-up
    run_throughput_test(64, 5000);

    // Baseline throughput tests
    run_throughput_test(64, 50000);   // Small messages (64B)
    run_throughput_test(256, 50000);  // Medium messages (256B)
    run_throughput_test(1024, 30000); // 1KB messages
    run_throughput_test(8192, 10000); // 8KB messages

    broker.stop();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    return 0;
}

#include <gtest/gtest.h>
#include "broker/broker.hpp"
#include "transport/tcp_transport.hpp"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class TransportIntegrationTest : public ::testing::Test
{
  protected:
    static constexpr int TEST_PORT = 19123;
    Broker broker;

    void SetUp() override
    {
        broker.start(TEST_PORT);
        // Short sleep to allow broker listener to bind
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    void TearDown() override
    {
        broker.stop();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
};

TEST_F(TransportIntegrationTest, ConnectAndDisconnect)
{
    messaging::TcpTransport transport;
    EXPECT_FALSE(transport.is_connected());

    EXPECT_TRUE(transport.connect("127.0.0.1", TEST_PORT));
    EXPECT_TRUE(transport.is_connected());

    transport.disconnect();
    EXPECT_FALSE(transport.is_connected());
}

TEST_F(TransportIntegrationTest, PublishAndSubscribeSingleClient)
{
    messaging::TcpTransport sub_transport;
    ASSERT_TRUE(sub_transport.connect("127.0.0.1", TEST_PORT));

    std::mutex mtx;
    std::condition_variable cv;
    bool received = false;
    std::string received_topic;
    std::string received_payload;

    bool sub_ok = sub_transport.subscribe("ORDERS", [&](const std::string& topic, const std::vector<uint8_t>& payload) {
        std::lock_guard<std::mutex> lock(mtx);
        received = true;
        received_topic = topic;
        received_payload = std::string(payload.begin(), payload.end());
        cv.notify_one();
    });
    ASSERT_TRUE(sub_ok);

    // Start background receiver
    ASSERT_TRUE(sub_transport.start());

    // Give broker time to register subscription
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // Publisher
    messaging::TcpTransport pub_transport;
    ASSERT_TRUE(pub_transport.connect("127.0.0.1", TEST_PORT));
    ASSERT_TRUE(pub_transport.publish("ORDERS", "BUY AAPL 100"));

    // Wait for message
    std::unique_lock<std::mutex> lock(mtx);
    bool completed = cv.wait_for(lock, std::chrono::seconds(2), [&]() { return received; });

    EXPECT_TRUE(completed);
    EXPECT_EQ(received_topic, "ORDERS");
    EXPECT_EQ(received_payload, "BUY AAPL 100");

    pub_transport.disconnect();
    sub_transport.disconnect();
}

TEST_F(TransportIntegrationTest, TopicFiltering)
{
    messaging::TcpTransport sub_transport;
    ASSERT_TRUE(sub_transport.connect("127.0.0.1", TEST_PORT));

    std::atomic<int> orders_count{0};
    std::atomic<int> quotes_count{0};

    ASSERT_TRUE(sub_transport.subscribe("ORDERS", [&](const std::string&, const std::vector<uint8_t>&) {
        orders_count++;
    }));

    ASSERT_TRUE(sub_transport.subscribe("QUOTES", [&](const std::string&, const std::vector<uint8_t>&) {
        quotes_count++;
    }));

    ASSERT_TRUE(sub_transport.start());
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    messaging::TcpTransport pub_transport;
    ASSERT_TRUE(pub_transport.connect("127.0.0.1", TEST_PORT));

    ASSERT_TRUE(pub_transport.publish("ORDERS", "order-1"));
    ASSERT_TRUE(pub_transport.publish("ORDERS", "order-2"));
    ASSERT_TRUE(pub_transport.publish("TRADES", "trade-1")); // Nobody subscribed

    std::this_thread::sleep_for(std::chrono::milliseconds(150));

    EXPECT_EQ(orders_count.load(), 2);
    EXPECT_EQ(quotes_count.load(), 0);

    pub_transport.disconnect();
    sub_transport.disconnect();
}

TEST_F(TransportIntegrationTest, PollMethodDelivery)
{
    messaging::TcpTransport sub_transport;
    ASSERT_TRUE(sub_transport.connect("127.0.0.1", TEST_PORT));

    bool received = false;
    std::string received_msg;
    ASSERT_TRUE(sub_transport.subscribe("TICK", [&](const std::string&, const std::vector<uint8_t>& payload) {
        received = true;
        received_msg = std::string(payload.begin(), payload.end());
    }));

    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    messaging::TcpTransport pub_transport;
    ASSERT_TRUE(pub_transport.connect("127.0.0.1", TEST_PORT));
    ASSERT_TRUE(pub_transport.publish("TICK", "tick_data_123"));

    // Poll explicitly instead of background thread
    int dispatched = 0;
    for (int i = 0; i < 20 && !received; ++i)
    {
        int res = sub_transport.poll(100);
        if (res > 0)
        {
            dispatched += res;
            break;
        }
    }

    EXPECT_TRUE(received);
    EXPECT_EQ(received_msg, "tick_data_123");
    EXPECT_GE(dispatched, 1);

    pub_transport.disconnect();
    sub_transport.disconnect();
}

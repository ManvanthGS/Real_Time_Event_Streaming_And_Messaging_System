#include "transport/tcp_transport.hpp"
#include <iostream>
#include <memory>
#include <string>

int main(int argc, char* argv[])
{
    if (argc < 4)
    {
        std::cerr << "Usage: consumer <ip> <port> <topic>\n";
        return 1;
    }

    std::string ip = argv[1];
    int port = std::stoi(argv[2]);
    std::string topic = argv[3];

    std::unique_ptr<messaging::ITransport> transport = std::make_unique<messaging::TcpTransport>();
    if (!transport->connect(ip, port))
    {
        std::cerr << "Failed to connect to broker at " << ip << ":" << port << "\n";
        return 1;
    }

    // Register callback for the subscribed topic
    bool sub_ok = transport->subscribe(topic, [](const std::string& top, const std::vector<uint8_t>& payload) {
        std::string text(payload.begin(), payload.end());
        std::cout << "[" << top << "] " << text << "\n" << std::flush;
    });

    if (!sub_ok)
    {
        std::cerr << "Failed to send subscribe request.\n";
        return 1;
    }

    std::cout << "Subscribed to [" << topic << "]. Waiting for messages...\n";

    // Run event loop to pump incoming messages
    while (transport->is_connected())
    {
        int res = transport->poll(500); // 500ms timeout check
        if (res < 0)
        {
            break; // Disconnected
        }
    }

    std::cout << "Disconnected from broker.\n";
    return 0;
}

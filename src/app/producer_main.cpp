#include "transport/tcp_transport.hpp"
#include <iostream>
#include <memory>
#include <string>

int main(int argc, char* argv[])
{
    if (argc < 4)
    {
        std::cerr << "Usage: producer <ip> <port> <topic>\n";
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

    std::cout << "Connected. Type messages to publish to [" << topic << "]. Type 'quit' to exit.\n";

    std::string line;
    while (true)
    {
        std::cout << "> ";
        if (!std::getline(std::cin, line) || line == "quit")
        {
            break;
        }

        if (line.empty())
        {
            continue;
        }

        if (!transport->publish(topic, line))
        {
            std::cerr << "Connection to broker lost.\n";
            break;
        }
    }

    transport->disconnect();
    return 0;
}

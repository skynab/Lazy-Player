#pragma once
#include <filesystem>
#include <memory>
#include <string>

namespace lazy {

class Player;

struct ServerOptions {
    int port = 7780;              // 0 picks any free port
    bool share = false;           // false: only this computer can connect
    bool trustThisComputer = true;  // tests turn this off to act like another device
};

// Serves the web interface, the API and the audio file.
class Server {
public:
    Server(Player& player, std::filesystem::path track, ServerOptions options);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    bool start();  // false if the port is not available
    void stop();
    int port() const;
    const std::string& pairingCode() const;
    std::string shareUrl() const;  // "" when not sharing or not on a network

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lazy

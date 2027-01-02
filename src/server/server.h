#pragma once
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace lazy {

class Catalog;
class Player;

struct ServerOptions {
    int port = 7780;     // other devices use the next port; 0 picks any free ports
    bool share = false;  // turn sharing on for this run, whatever was saved
    std::string version;  // shown on the About page
    std::filesystem::path sharingFile;  // remembers paired devices and the sharing switch; "" for nowhere
    std::filesystem::path convertedFolder;  // for copies of tracks that browsers cannot play
    std::string shareAddress = "0.0.0.0";  // where other devices connect; tests stay on this computer
    // Reading and changing "start with Windows". Empty where that is not possible.
    std::function<bool()> startsWithSystem;
    std::function<bool(bool)> setStartWithSystem;
    bool announce = true;  // let other copies of Lazy Player find this one while sharing
};

// Serves the web interface, the API, and the music itself.
//
// This computer and other devices use separate ports. Only the first one has the
// host's own controls, and it cannot be reached from the network. The second one
// is open only while sharing is on.
class Server {
public:
    Server(Player& player, Catalog& catalog, ServerOptions options);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    bool start();  // false if the port is not available
    void stop();
    int port() const;

    bool streaming() const;  // true while another program or device is probably playing
    int sharePort() const;  // 0 when not sharing
    std::string pairingCode() const;  // "" if devices need a password instead
    // A word for the host's own menus, in the language its window last used.
    std::string word(const std::string& english) const;
    std::string shareUrl() const;  // "" when not sharing or not on a network

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lazy

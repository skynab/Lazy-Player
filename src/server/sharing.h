#pragma once
#include "server/http.h"  // first: it must come before windows.h

#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "server/access.h"
#include "server/discovery.h"
#include "server/listener.h"
#include "server/server.h"

namespace lazy {

// The port for other devices, which is open only while sharing is on, and the devices that
// may use it.
class Sharing {
public:
    // "routes" gives a new port the requests it answers.
    Sharing(const ServerOptions& options, std::function<void(Listener&)> routes);

    bool start();
    void stop();
    void set(bool on);  // also remembers it
    bool remembered() const;  // true if it was on when Lazy Player was last used
    int port() const;  // 0 when not sharing
    std::vector<std::string> urls() const;
    std::string code() const { return access_.code(); }  // "" if a password is needed instead
    json state() const;

    static std::string tokenOf(const httplib::Request& req);
    static void setToken(httplib::Response& res, const std::string& token);
    bool isPaired(const std::string& token) { return access_.isPaired(token); }

    void deviceRoutes(httplib::Server& http);
    void hostRoutes(httplib::Server& http, const SendState& sendState);

private:
    struct Saved {
        bool on = false;
        std::vector<Device> devices;
        std::string passwordHash;
    };
    static Saved read(const std::filesystem::path& file);
    Sharing(const ServerOptions& options, std::function<void(Listener&)> routes, Saved saved);
    void save(const std::vector<Device>& devices, const std::string& passwordHash) const;
    std::string pairingLink() const;

    const ServerOptions& options_;
    const std::function<void(Listener&)> routes_;
    const std::string instanceId_ = randomId();

    std::mutex switchMutex_;  // held while sharing is being turned on or off
    mutable std::mutex mutex_;  // guards the members below
    std::unique_ptr<Listener> shared_;
    std::unique_ptr<Announcer> announcer_;
    std::string problem_;  // why sharing could not be turned on, or ""
    bool remembered_ = false;  // the sharing switch, as saved
    mutable std::vector<std::string> addresses_;
    mutable std::chrono::steady_clock::time_point addressesRead_{};

    Access access_;
};

}  // namespace lazy

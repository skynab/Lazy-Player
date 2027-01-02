#pragma once
#include "server/http.h"  // first: it must come before windows.h

#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <string>

#include "core/health.h"

namespace lazy {

class Catalog;
class Player;

// File health: the only requests that change music files. Only for the host's own port.
class HealthApi {
public:
    HealthApi(Player& player, Catalog& catalog, SendState sendState);
    void routes(httplib::Server& http);
    void cancelPlans() { cancelled_ = true; }  // for good, when the server stops

private:
    void sendHealth(httplib::Response& res) const;
    void sendPlan(const httplib::Request& req, httplib::Response& res);
    void applyItems(const httplib::Request& req, httplib::Response& res);
    bool startWork(std::function<WorkResult(Library&, const Library::Progress&, const Relocated&)> work);

    Player& player_;
    Catalog& catalog_;
    const SendState sendState_;

    mutable std::mutex mutex_;  // guards the members below
    std::optional<FilePlan> plan_;  // what the page showed last
    std::string planId_;
    std::optional<WorkResult> lastWork_;
    std::atomic<bool> cancelled_ = false;
};

}  // namespace lazy

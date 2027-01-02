#include "server/health_api.h"

#include <exception>
#include <filesystem>
#include <map>
#include <set>
#include <system_error>
#include <utility>

#include "audio/player.h"
#include "core/text.h"
#include "server/access.h"
#include "server/catalog.h"

namespace lazy {
namespace {

std::optional<FilePlan> makePlan(const Library& l, const std::string& tool, const std::string& option,
                                 bool rename, const Cancel& cancel) {
    static const std::map<std::string, Layout> layouts = {
        {"artist-album", Layout::ArtistAlbum}, {"album", Layout::Album}, {"genre", Layout::Genre},
        {"artist", Layout::Artist}, {"songs", Layout::Songs}};
    if (tool == "duplicates") return planDuplicates(l, cancel);
    if (tool == "rename") return planLayout(l, Layout::Keep, true, cancel);
    if (tool == "names") return planNames(l, cancel);
    if (tool == "tags") return planMissingTags(l, cancel);
    if (tool == "covers") return planCovers(l, false, cancel);
    if (tool == "embed") return planCovers(l, true, cancel);
    if (tool == "forget") return planForget(l);
    if (const auto it = layouts.find(option); tool == "organise" && it != layouts.end())
        return planLayout(l, it->second, rename, cancel);
    return std::nullopt;
}

}  // namespace

HealthApi::HealthApi(Player& player, Catalog& catalog, SendState sendState)
    : player_(player), catalog_(catalog), sendState_(std::move(sendState)) {}

void HealthApi::sendHealth(httplib::Response& res) const {
    const auto body = catalog_.read([](const Library& l) {
        const auto last = l.lastBatch();
        const auto removed = l.removedFiles();
        std::uintmax_t bytes = 0;
        for (const auto& file : removed) {
            std::error_code error;
            const auto size = std::filesystem::file_size(fromUtf8(file.target), error);
            if (!error) bytes += size;
        }
        json out{{"undo", nullptr}, {"removed", {{"files", removed.size()}, {"bytes", bytes}, {"folder", kRemovedFolder}}}};
        if (!last.empty()) out["undo"] = {{"tool", last[0].tool}, {"time", last[0].time}, {"changes", last.size()}};
        return out;
    });
    json out = body;
    std::scoped_lock lock(mutex_);
    out["result"] = nullptr;
    if (lastWork_) {
        json failed = json::array();
        for (const auto& f : lastWork_->failed) failed.push_back({{"path", f.path}, {"reason", f.reason}});
        out["result"] = {{"tool", lastWork_->tool}, {"undone", lastWork_->undone}, {"done", lastWork_->done},
                         {"stopped", lastWork_->stopped}, {"failed", failed}};
    }
    send(res, out);
}

void HealthApi::sendPlan(const httplib::Request& req, httplib::Response& res) {
    const auto body = json::parse(req.body, nullptr, false);
    if (catalog_.status().running) return fail(res, 409, "Lazy Player is still going through your files. Try again in a moment.");
    auto made = catalog_.aside([&](const Library& l) {
        return makePlan(l, field<std::string>(body, "tool").value_or(""), field<std::string>(body, "option").value_or(""),
                        field<bool>(body, "rename").value_or(false), cancelled_);
    });
    if (!made || cancelled_) return fail(res, 400, "This cannot be changed here");
    json items = json::array();
    for (const auto& item : made->items) {
        items.push_back({{"from", item.from}, {"to", item.to}, {"sure", item.sure}, {"files", item.files}});
        if (made->tool != "names") continue;
        // A song can need both another artist and another album name, and is still one file.
        std::set<std::int64_t> tracks;
        for (const auto& step : item.steps) tracks.insert(step.track);
        items.back()["tracks"] = tracks;
    }
    std::scoped_lock lock(mutex_);
    plan_ = std::move(made);
    planId_ = randomId();
    send(res, {{"id", planId_}, {"items", std::move(items)}, {"leftOut", plan_->leftOut}});
}

bool HealthApi::startWork(std::function<WorkResult(Library&, const Library::Progress&, const Relocated&)> work) {
    return catalog_.startWork([this, work = std::move(work)](Library& l, const Library::Progress& progress) {
        {
            std::scoped_lock lock(mutex_);
            lastWork_.reset();
        }
        WorkResult result;
        result.stopped = true;  // in case the library fails halfway
        player_.releaseFiles(true);
        try {
            result = work(l, progress, [this](std::int64_t track, std::int64_t now, const std::string& path) {
                player_.relocate(track, now, fromUtf8(path));
            });
        } catch (const std::exception&) {
        }
        player_.releaseFiles(false);
        std::scoped_lock lock(mutex_);
        lastWork_ = std::move(result);
    });
}

// Does the part of the last plan that a person has agreed to, and nothing else.
void HealthApi::applyItems(const httplib::Request& req, httplib::Response& res) {
    const auto body = json::parse(req.body, nullptr, false);
    FilePlan chosen;
    {
        std::scoped_lock lock(mutex_);
        if (!plan_ || field<std::string>(body, "id") != planId_)
            return fail(res, 409, "This list is out of date. Look again.");
        chosen.tool = plan_->tool;
        std::set<std::int64_t> wanted;
        for (const auto i : idList(body, "items")) wanted.insert(i);
        for (const auto i : wanted)
            if (i >= 0 && static_cast<std::size_t>(i) < plan_->items.size())
                chosen.items.push_back(plan_->items[static_cast<std::size_t>(i)]);
    }
    if (chosen.items.empty()) return fail(res, 400, "Nothing was chosen");
    const bool started = startWork([chosen = std::move(chosen)](Library& l, const auto& progress, const auto& relocated) {
        return applyPlan(l, chosen, progress, relocated);
    });
    if (!started) return fail(res, 409, "Lazy Player is still going through your files. Try again in a moment.");
    {
        std::scoped_lock lock(mutex_);
        plan_.reset();
    }
    sendState_(true, res);
}

void HealthApi::routes(httplib::Server& http) {
    http.Get("/api/health", [this](const auto&, auto& res) { sendHealth(res); });
    http.Post("/api/health/plan", [this](const auto& req, auto& res) { sendPlan(req, res); });
    http.Post("/api/health/apply", [this](const auto& req, auto& res) { applyItems(req, res); });
    http.Post("/api/health/(undo|delete)", [this](const auto& req, auto& res) {
        const bool undo = req.matches[1] == "undo";
        const bool started = startWork([undo](Library& l, const auto& progress, const auto& relocated) {
            return undo ? undoLast(l, progress, relocated) : deleteRemoved(l, progress);
        });
        if (!started) return fail(res, 409, "Lazy Player is still going through your files. Try again in a moment.");
        sendState_(true, res);
    });
    http.Post("/api/health/stop", [this](const auto&, auto& res) {
        catalog_.stopWork();
        sendState_(true, res);
    });
}

}  // namespace lazy

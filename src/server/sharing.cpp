#include "server/sharing.h"

#include <qrcodegen.hpp>

#include <utility>

#include "core/files.h"
#include "core/text.h"
#include "server/network.h"

namespace lazy {
namespace {

constexpr const char* kCookie = "lazyplayer";

// A QR code as a picture, with the white border that cameras need.
std::string qrPicture(const std::string& text) {
    const auto qr = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
    const auto size = std::to_string(qr.getSize() + 8);
    std::string path;
    for (int y = 0; y < qr.getSize(); ++y)
        for (int x = 0; x < qr.getSize(); ++x)
            if (qr.getModule(x, y))
                path += "M" + std::to_string(x + 4) + " " + std::to_string(y + 4) + "h1v1h-1z";
    return "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 " + size + " " + size +
           "\" shape-rendering=\"crispEdges\"><path fill=\"#fff\" d=\"M0 0h" + size + "v" + size +
           "H0z\"/><path d=\"" + path + "\"/></svg>";
}

}  // namespace

Sharing::Saved Sharing::read(const std::filesystem::path& file) {
    Saved out;
    if (file.empty()) return out;
    try {
        const auto saved = json::parse(readFile(file));
        out.on = saved.at("on").get<bool>();
        if (saved.contains("password")) out.passwordHash = saved["password"].get<std::string>();
        for (const auto& d : saved.at("devices")) {
            Device device{d.at("id").get<std::string>(), d.at("name").get<std::string>(),
                          d.at("token").get<std::string>(), d.at("seen").get<std::int64_t>()};
            if (device.token.size() == 64) out.devices.push_back(std::move(device));
        }
    } catch (const json::exception&) {
        // Without a readable file, sharing is off and devices have to pair again.
        return {};
    }
    return out;
}

Sharing::Sharing(const ServerOptions& options, std::function<void(Listener&)> routes)
    : Sharing(options, std::move(routes), read(options.sharingFile)) {}

Sharing::Sharing(const ServerOptions& options, std::function<void(Listener&)> routes, Saved saved)
    : options_(options), routes_(std::move(routes)), remembered_(saved.on),
      access_(std::move(saved.devices),
              [this](const std::vector<Device>& devices, const std::string& hash) { save(devices, hash); },
              std::move(saved.passwordHash)) {}

bool Sharing::remembered() const {
    std::scoped_lock lock(mutex_);
    return remembered_;
}

// Called by "access" while it is locked, so this must not use it.
void Sharing::save(const std::vector<Device>& devices, const std::string& passwordHash) const {
    if (options_.sharingFile.empty()) return;
    json list = json::array();
    for (const auto& d : devices)
        list.push_back({{"id", d.id}, {"name", d.name}, {"token", d.token}, {"seen", d.seen}});
    std::scoped_lock lock(mutex_);
    json saved{{"on", remembered_}, {"devices", list}};
    if (!passwordHash.empty()) saved["password"] = passwordHash;
    writeFile(options_.sharingFile, saved.dump());
}

bool Sharing::start() {
    std::scoped_lock switching(switchMutex_);
    {
        std::scoped_lock lock(mutex_);
        if (shared_) return true;
    }
    auto listener = std::make_unique<Listener>(true);
    routes_(*listener);
    const int port = options_.port == 0 ? 0 : options_.port + 1;
    const bool ok = listener->listen(options_.shareAddress, port);
    std::unique_ptr<Announcer> announce;
    if (ok && options_.announce) announce = std::make_unique<Announcer>(computerName(), instanceId_, listener->port);
    std::scoped_lock lock(mutex_);
    problem_ = ok ? "" : "Port " + std::to_string(port) + " is used by another program, so sharing could not start.";
    if (!ok) return false;
    shared_ = std::move(listener);
    announcer_ = std::move(announce);
    return true;
}

// Returns when every device has been disconnected.
void Sharing::stop() {
    std::scoped_lock switching(switchMutex_);
    std::unique_ptr<Listener> listener;
    std::unique_ptr<Announcer> announce;
    {
        std::scoped_lock lock(mutex_);
        listener = std::move(shared_);
        announce = std::move(announcer_);
        problem_.clear();
    }
    if (!listener) return;
    listener->http.stop();
    listener->thread.join();
}

void Sharing::set(bool on) {
    if (on) start();
    else stop();
    {
        std::scoped_lock lock(mutex_);
        remembered_ = on && shared_;
    }
    access_.save();
}

int Sharing::port() const {
    std::scoped_lock lock(mutex_);
    return shared_ ? shared_->port : 0;
}

// Every address other devices could use, the most likely one first.
std::vector<std::string> Sharing::urls() const {
    std::scoped_lock lock(mutex_);
    std::vector<std::string> out;
    if (!shared_) return out;
    // Looking them up takes a moment, and they seldom change.
    const auto now = std::chrono::steady_clock::now();
    if (addressesRead_ == std::chrono::steady_clock::time_point{} || now - addressesRead_ > std::chrono::seconds(5)) {
        addresses_ = localAddresses();
        addressesRead_ = now;
    }
    for (const auto& address : addresses_)
        out.push_back("http://" + address + ":" + std::to_string(shared_->port));
    return out;
}

// Opens the page and pairs in one step. The code is after the "#", so browsers
// do not send it to the server or keep it in the address of other requests. If there is a
// password, it only opens the page, which then asks for that.
std::string Sharing::pairingLink() const {
    const auto all = urls();
    if (all.empty()) return "";
    const auto code = access_.code();
    return all[0] + (code.empty() ? "/" : "/#/pair/" + code);
}

json Sharing::state() const {
    json devices = json::array();
    for (const auto& d : access_.devices()) devices.push_back({{"id", d.id}, {"name", d.name}, {"seen", d.seen}});
    json body{{"on", port() != 0}, {"urls", urls()}, {"code", access_.code()}, {"devices", devices},
              {"password", access_.hasPassword()}};
    std::scoped_lock lock(mutex_);
    body["problem"] = problem_;
    return body;
}

std::string Sharing::tokenOf(const httplib::Request& req) {
    return cookieValue(req.get_header_value("Cookie"), kCookie);
}

// Renewed on use, because browsers forget cookies after about a year.
void Sharing::setToken(httplib::Response& res, const std::string& token) {
    res.set_header("Set-Cookie",
                   std::string(kCookie) + "=" + token + "; Path=/; Max-Age=31536000; HttpOnly; SameSite=Strict");
}

void Sharing::deviceRoutes(httplib::Server& http) {
    // Anyone may ask, so that the page knows what to ask for.
    http.Get("/api/pair", [this](const auto&, auto& res) { send(res, {{"password", access_.hasPassword()}}); });
    http.Post("/api/pair", [this](const auto& req, auto& res) {
        const auto code = field<std::string>(json::parse(req.body, nullptr, false), "code");
        if (!code) return fail(res, 400, "A code is required");
        const auto token = access_.pair(*code, deviceName(req.get_header_value("User-Agent")));
        if (!token && access_.hasPassword()) return fail(res, 403, "Wrong password. After five tries, wait one minute.");
        if (!token) return fail(res, 403, "Wrong code. After five tries, wait one minute.");
        setToken(res, *token);
        res.status = 204;
    });
}

void Sharing::hostRoutes(httplib::Server& http, const SendState& sendState) {
    http.Post("/api/sharing/(on|off)", [this, sendState](const auto& req, auto& res) {
        set(req.matches[1] == "on");
        sendState(true, res);
    });
    http.Post("/api/sharing/remove", [this, sendState](const auto& req, auto& res) {
        access_.remove(field<std::string>(json::parse(req.body, nullptr, false), "id").value_or(""));
        sendState(true, res);
    });
    http.Post("/api/sharing/password", [this, sendState](const auto& req, auto& res) {
        const auto password = field<std::string>(json::parse(req.body, nullptr, false), "password");
        if (!password) return fail(res, 400, "Enter a password");
        const auto length = decodeUtf8(*password).size();
        if (length && (length < 6 || length > 100)) return fail(res, 400, "The password must have 6 to 100 characters");
        access_.setPassword(*password);
        sendState(true, res);
    });
    http.Get("/api/sharing/qr", [this](const auto&, auto& res) {
        const auto link = pairingLink();
        if (link.empty()) return fail(res, 404, "Sharing is off");
        res.set_header("Cache-Control", "no-store");
        res.set_content(qrPicture(link), "image/svg+xml");
    });
    http.Get("/api/hosts", [this](const auto&, auto& res) {
        json list = json::array();
        for (const auto& h : findHosts(std::chrono::milliseconds(1500)))
            if (h.id != instanceId_) list.push_back({{"name", h.name}, {"url", h.url}});
        send(res, list);
    });
}

}  // namespace lazy

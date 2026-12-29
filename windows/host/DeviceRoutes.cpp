#include <winsock2.h>
#include "HostInternal.h"
#include "SettingsStore.h"
#include <ctime>

namespace tv::host_detail {
namespace {
void saveDevices(HostState& state) {
    if (state.test) return;
    settings::update([&](MutJsonVal root) { state.devices.write(root.addArr("devices")); });
}

void replyDevices(HostState& state, Res& res) {
    auto doc = MutJsonDoc::object();
    state.devices.write(doc.root().addArr("devices"));
    auto can = doc.root().addArr("can"); // what this host can enforce
    for (const char* p : {"sound", "input", "clipboard", "files"}) can.push(p);
    reply(res, doc);
}
} // namespace

std::string deviceKeyLocked(const HostState& state, bool direct, const std::string& owner) {
    if (direct) return "direct";
    const auto has = [&](const std::vector<std::string>& ips) { return std::find(ips.begin(), ips.end(), owner) != ips.end(); };
    if (has(state.net.selfIps)) return state.net.selfIps.front();
    for (const auto& peer : state.net.peers)
        if (has(peer.ips)) return peer.ips.front();
    return owner;
}

std::string deviceKey(HostState& state, bool direct, const std::string& owner) {
    std::lock_guard lock(state.mutex);
    return deviceKeyLocked(state, direct, owner);
}

void seeDevice(HostState& state, const std::string& key) {
    if (key.empty()) return;
    std::string name = key == "direct" ? "Direct Network" : key;
    if (key != "direct") {
        std::lock_guard lock(state.mutex);
        for (const auto& peer : state.net.peers) {
            if (std::find(peer.ips.begin(), peer.ips.end(), key) == peer.ips.end()) continue;
            name = !peer.name.empty() ? peer.name : !peer.dns.empty() ? peer.dns : key;
        }
    }
    state.devices.see(key, name, int64_t(std::time(nullptr)));
    saveDevices(state);
}

void registerDeviceRoutes(http::Server& srv, bool isDirect, HostState& state) {
    srv.Get("/api/devices", [&state, isDirect](const Req& r, Res& res) {
        if (!nativeClient(r, res)) return;
        if (isDirect) return replyError(res, "Tailnet access required.", 403);
        replyDevices(state, res);
    });
    srv.Post("/api/devices", [&state, isDirect](const Req& r, Res& res) {
        if (!nativeClient(r, res)) return;
        if (isDirect) return replyError(res, "Tailnet access required.", 403);
        if (state.devices.limited(deviceKey(state, false, peerIP(r))))
            return replyError(res, "This device has limits, so it cannot change them.", 403);
        auto doc = parseBody(r.body);
        if (!doc || !doc.root().isObject() || !doc.root()["address"].isString() || !doc.root()["off"].isArray())
            return replyError(res, "Expected an address and a list", 400);
        std::vector<std::string> off;
        bool known = true;
        doc.root()["off"].forEachArray([&](JsonVal item) {
            if (item.isString() && Devices::validName(item.str())) off.push_back(item.str());
            else known = false;
        });
        if (!known) return replyError(res, "Unknown permission", 400);
        if (!state.devices.setOff(doc.root().str("address"), off)) return replyError(res, "Not found", 404);
        saveDevices(state);
        syncSessions(state);
        replyDevices(state, res);
    });
}
} // namespace tv::host_detail

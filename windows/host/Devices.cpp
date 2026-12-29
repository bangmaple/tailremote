#include "Devices.h"
#include <algorithm>

namespace tv {

bool Devices::validName(std::string_view p) {
    return p == "sound" || p == "input" || p == "microphone" || p == "camera" || p == "clipboard" || p == "files";
}

// Forgets the oldest device without restrictions first, so filling the list cannot lift one.
void Devices::trimLocked() {
    while (devices_.size() > kMax) {
        auto victim = std::min_element(devices_.begin(), devices_.end(), [](const Device& a, const Device& b) {
            return std::make_pair(!a.off.empty(), a.seen) < std::make_pair(!b.off.empty(), b.seen);
        });
        devices_.erase(victim);
    }
}

void Devices::see(const std::string& address, const std::string& name, int64_t now) {
    if (address.empty()) return;
    std::lock_guard lock(mutex_);
    auto it = std::find_if(devices_.begin(), devices_.end(), [&](const Device& d) { return d.address == address; });
    if (it == devices_.end()) {
        devices_.push_back({address, name, now, unknownOff_});
        trimLocked();
        return;
    }
    it->name = name;
    it->seen = now;
}

bool Devices::setOff(const std::string& address, const std::vector<std::string>& off) {
    std::lock_guard lock(mutex_);
    for (auto& d : devices_) {
        if (d.address != address) continue;
        d.off.clear();
        for (const auto& p : off)
            if (validName(p) && std::find(d.off.begin(), d.off.end(), p) == d.off.end()) d.off.push_back(p);
        return true;
    }
    return false;
}

bool Devices::blocked(const std::string& address, std::string_view permission) const {
    if (address.empty()) return false; // this computer
    std::lock_guard lock(mutex_);
    for (const auto& d : devices_)
        if (d.address == address) return std::find(d.off.begin(), d.off.end(), permission) != d.off.end();
    return std::find(unknownOff_.begin(), unknownOff_.end(), permission) != unknownOff_.end();
}

bool Devices::limited(const std::string& address) const {
    std::lock_guard lock(mutex_);
    return std::any_of(devices_.begin(), devices_.end(), [&](const Device& d) { return d.address == address && !d.off.empty(); });
}

void Devices::load(JsonVal array, bool damaged) {
    std::lock_guard lock(mutex_);
    devices_.clear();
    unknownOff_.clear();
    if (damaged) unknownOff_ = {"sound", "input", "microphone", "camera", "clipboard", "files"};
    array.forEachArray([&](JsonVal item) {
        Device d{item.str("address"), item.str("name"), item.i64("seen"), {}};
        item["off"].forEachArray([&](JsonVal p) {
            if (p.isString() && validName(p.str())) d.off.push_back(p.str());
        });
        if (!d.address.empty()) devices_.push_back(std::move(d));
    });
    trimLocked();
}

void Devices::write(MutJsonVal array) const {
    std::vector<Device> sorted;
    {
        std::lock_guard lock(mutex_);
        sorted = devices_;
    }
    std::stable_sort(sorted.begin(), sorted.end(), [](const Device& a, const Device& b) { return a.seen > b.seen; });
    for (const auto& d : sorted) {
        auto row = array.pushObj();
        row.set("address", d.address).set("name", d.name).set("seen", d.seen);
        auto off = row.addArr("off");
        for (const auto& p : d.off) off.push(p);
    }
}
} // namespace tv

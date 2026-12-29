#pragma once
#include "Json.h"
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace tv {

// Devices that connected, and what each one may not do. Thread safe.
class Devices {
public:
    static constexpr size_t kMax = 64;
    static bool validName(std::string_view permission);

    void see(const std::string& address, const std::string& name, int64_t now);
    bool setOff(const std::string& address, const std::vector<std::string>& off); // false if unknown
    bool blocked(const std::string& address, std::string_view permission) const;

    void load(JsonVal array);
    void write(MutJsonVal array) const; // newest first

private:
    struct Device {
        std::string address, name;
        int64_t seen = 0;
        std::vector<std::string> off;
    };
    void trimLocked();

    mutable std::mutex mutex_;
    std::vector<Device> devices_;
};
} // namespace tv

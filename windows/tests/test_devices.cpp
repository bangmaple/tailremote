#include "Devices.h"
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace tv;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                        \
        }                                                                        \
    } while (0)

static std::string dump(const Devices& d) {
    auto doc = MutJsonDoc::object();
    d.write(doc.root().addArr("devices"));
    return doc.dump();
}

int main() {
    CHECK(Devices::validName("files") && !Devices::validName("shell"));
    Devices d;
    d.see("", "nobody", 1);
    CHECK(!d.setOff("", {}));
    d.see("100.64.0.1", "laptop", 10);
    d.see("direct", "Direct Network", 20);
    CHECK(!d.setOff("100.64.0.9", {"input"}));
    CHECK(d.setOff("100.64.0.1", {"input", "input", "bogus", "files"}));
    CHECK(d.blocked("100.64.0.1", "input") && d.blocked("100.64.0.1", "files"));
    CHECK(!d.blocked("100.64.0.1", "sound") && !d.blocked("direct", "input"));
    CHECK(d.limited("100.64.0.1") && !d.limited("direct") && !d.limited(""));
    CHECK(dump(d).find("\"address\":\"direct\"") < dump(d).find("\"address\":\"100.64.0.1\""));
    CHECK(dump(d).find("\"off\":[\"input\",\"files\"]") != std::string::npos);
    d.see("100.64.0.1", "laptop", 30); // a new connection keeps the switches
    CHECK(d.blocked("100.64.0.1", "input"));

    for (int i = 0; i < 100; ++i) d.see("10.0.0." + std::to_string(i), "x", 100 + i);
    CHECK(d.blocked("100.64.0.1", "input")); // restricted devices are forgotten last
    CHECK(!d.setOff("direct", {}));
    size_t rows = 0;
    const auto all = dump(d);
    for (auto at = all.find("\"seen\""); at != std::string::npos; at = all.find("\"seen\"", at + 1)) ++rows;
    CHECK(rows == Devices::kMax);

    Devices loaded;
    auto doc = JsonDoc::parse(all);
    CHECK(static_cast<bool>(doc));
    loaded.load(doc.root()["devices"]);
    CHECK(dump(loaded) == all);

    Devices damaged;
    auto empty = JsonDoc::parse("{}");
    damaged.load(empty.root()["devices"], true);
    CHECK(damaged.blocked("100.64.0.7", "input") && !damaged.blocked("", "input"));
    damaged.see("100.64.0.7", "phone", 1);
    CHECK(damaged.blocked("100.64.0.7", "sound") && damaged.setOff("100.64.0.7", {}));
    CHECK(!damaged.blocked("100.64.0.7", "sound"));
    std::puts("devices ok");
    return 0;
}

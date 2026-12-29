#include "AiControl.h"
#include "input/Gamepad.h"
#include <cstdio>
#include <cstdlib>

using namespace tv;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                        \
        }                                                                        \
    } while (0)

int main() {
    // pad 2, connected, buttons 0x1001, lt 10, rt 255, lx -32768, ly 32767, rx 1, ry -2
    const uint8_t frame[15] = {0x24, 2, 1, 0x01, 0x10, 10, 255, 0x00, 0x80, 0xff, 0x7f, 1, 0, 0xfe, 0xff};
    GamepadFrame out;
    CHECK(decodeGamepadFrame(frame, sizeof(frame), out));
    CHECK(out.pad == 2 && out.connected && out.report.buttons == 0x1001);
    CHECK(out.report.lt == 10 && out.report.rt == 255);
    CHECK(out.report.lx == -32768 && out.report.ly == 32767 && out.report.rx == 1 && out.report.ry == -2);
    CHECK(!decodeGamepadFrame(frame, 14, out));
    CHECK(!decodeGamepadFrame(nullptr, 15, out));
    uint8_t bad[15] = {0x24, 4, 1};
    CHECK(!decodeGamepadFrame(bad, sizeof(bad), out));
    bad[1] = 0;
    bad[2] = 2;
    CHECK(!decodeGamepadFrame(bad, sizeof(bad), out));

    uint8_t idle[15] = {0x24, 0, 1, 0, 0, 0, 0, 0x10, 0x00}; // small stick drift
    CHECK(AiControl::isIdlePad(idle, sizeof(idle)));
    idle[3] = 1;
    CHECK(!AiControl::isIdlePad(idle, sizeof(idle)));
    CHECK(!AiControl::isIdlePad(frame, sizeof(frame)));

    Gamepads pads;
    if (!Gamepads::available()) {
        pads.apply(out); // without the driver a frame does nothing
        pads.releaseAll();
    }
    std::printf("gamepad ok, bus %s\n", Gamepads::available() ? "present" : "absent");
    return 0;
}

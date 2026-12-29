#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace tv {

// One gamepad uplink frame (0x24). `report` has the layout of XINPUT_GAMEPAD.
struct GamepadFrame {
    uint8_t pad = 0;
    bool connected = false;
    struct Report {
        uint16_t buttons = 0;
        uint8_t lt = 0, rt = 0;
        int16_t lx = 0, ly = 0, rx = 0, ry = 0;
    } report;
};

bool decodeGamepadFrame(const uint8_t* data, size_t len, GamepadFrame& out);

// The virtual Xbox 360 pads of one session, plugged into an installed ViGEmBus.
// Never installs anything. Closing the bus handle also removes the pads.
class Gamepads {
public:
    Gamepads() = default;
    ~Gamepads();
    Gamepads(const Gamepads&) = delete;
    Gamepads& operator=(const Gamepads&) = delete;

    static bool available(); // the bus is present and answers
    void apply(const GamepadFrame& frame);
    void releaseAll();

private:
    void* bus_ = nullptr;
    unsigned long serial_[4] = {};
};

} // namespace tv

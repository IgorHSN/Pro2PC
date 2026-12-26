// Minimal ViGEmBus driver client: one virtual Xbox 360 controller with rumble feedback.
#pragma once

#include <functional>
#include <memory>
#include <string>

#include "mapping.h"

namespace s2 {

class VirtualXboxPad {
public:
    using RumbleHandler = std::function<void(uint8_t large, uint8_t small)>;

    VirtualXboxPad();
    ~VirtualXboxPad();
    VirtualXboxPad(const VirtualXboxPad&) = delete;
    VirtualXboxPad& operator=(const VirtualXboxPad&) = delete;

    // Plugs in the virtual controller. On failure, error explains why.
    bool PlugIn(RumbleHandler onRumble, std::wstring& error);
    void Unplug();
    bool Submit(const XboxReport& report);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace s2

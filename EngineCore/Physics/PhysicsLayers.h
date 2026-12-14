#pragma once

#include <cstdint>

namespace fps::physics {

namespace ObjectLayers {
    static constexpr uint16_t kStaticWorld = 0;
    static constexpr uint16_t kDynamic     = 1;
    static constexpr uint16_t kPlayer      = 2;
    static constexpr uint16_t kHitbox      = 3;
    static constexpr uint16_t kNumLayers   = 4;
}

namespace BroadPhaseLayers {
    static constexpr uint8_t kNonMoving = 0;
    static constexpr uint8_t kMoving    = 1;
    static constexpr uint8_t kHitbox    = 2;
    static constexpr uint8_t kNumLayers = 3;
}

} // namespace fps::physics

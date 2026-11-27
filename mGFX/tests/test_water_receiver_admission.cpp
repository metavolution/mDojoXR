#include "mgfx/WaterReceiverSurface.h"
#include <cmath>
#include <limits>
#include <iostream>
#include <stdexcept>

int main() try {
    if (mgfx::waterReceiverIorSupported(1.0f) ||
        mgfx::waterReceiverIorSupported(MGFX_WATER_REFRACTION_IOR_EXCLUSIVE_MIN) ||
        mgfx::waterReceiverIorSupported(std::numeric_limits<float>::quiet_NaN()) ||
        mgfx::waterReceiverIorSupported(std::numeric_limits<float>::infinity()) ||
        !mgfx::waterReceiverIorSupported(std::nextafter(MGFX_WATER_REFRACTION_IOR_EXCLUSIVE_MIN,
                                                        std::numeric_limits<float>::infinity())) ||
        !mgfx::waterReceiverIorSupported(3.0f) ||
        mgfx::waterReceiverIorSupported(std::nextafter(3.0f, std::numeric_limits<float>::infinity())))
        throw std::runtime_error("receiver IOR boundary mismatch");
    mgfx::WaterReceiverSurface surface;
    surface.extinctionPerMetre = mgfx::math::vec3(0.f);
    if (mgfx::waterReceiverHasExtinction(surface))
        throw std::runtime_error("zero extinction must be neutral");
    for (int channel = 0; channel < 3; ++channel) {
        surface.extinctionPerMetre = mgfx::math::vec3(0.f);
        surface.extinctionPerMetre[channel] = 0.000001f;
        if (!mgfx::waterReceiverHasExtinction(surface))
            throw std::runtime_error("nonzero channel must retain receiver");
    }
    // Validation rejects negative/nonfinite values before this predicate.
    surface.extinctionPerMetre = mgfx::math::vec3(0.1f, 0.2f, 0.3f);
    if (!mgfx::waterReceiverHasExtinction(surface))
        throw std::runtime_error("absorbing receiver must be retained");
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}

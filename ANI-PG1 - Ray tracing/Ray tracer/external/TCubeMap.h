// TCubeMap.h
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>

#include "../src/math/vec3.h"

class TCubeMap {
public:
    TCubeMap() = default;

    /// Načte 6 stěn cubemapy (cubeIndices_0..5.png, cubeWeights_0..5.png) z daného adresáře
    /// (např. "scenes/BTF/cubemaps/081/0256"). Vyhodí std::runtime_error při chybě.
    explicit TCubeMap(const std::filesystem::path& cubemapDir);

    void loadCubemaps(const std::filesystem::path& cubemapDir);

    [[nodiscard]] bool isLoaded() const noexcept { return _cmSize > 0; }
    [[nodiscard]] int getSize() const noexcept { return _cmSize; }

    /// Vyhledání 3 vrcholů trojúhelníku a barycentrických vah pro jednotkový lokální směr (z = cos(theta)).
    void interpolateDir(const vec3& dirLocal,
                        std::array<float, 3>& weights,
                        std::array<int, 3>& index) const noexcept;

    /// Kompatibilní rozhraní pro sférické úhly [rad].
    void interpolateCM(float theta, float phi,
                       std::array<float, 3>& weights,
                       std::array<int, 3>& index) const noexcept;

private:
    int _cmSize = 0;
    std::array<std::vector<std::uint8_t>, 6> _cubeIndices{};
    std::array<std::vector<std::uint8_t>, 6> _cubeWeights{};
};
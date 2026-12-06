// TCubeMap.cpp
#include "TCubeMap.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <stdexcept>
#include <string>

#include "stb_image.h"

namespace {
std::vector<std::uint8_t> loadPngRgb(const std::filesystem::path& file, int& outW, int& outH) {
    int w = 0;
    int h = 0;
    int channels = 0;

    // Cubemapy vyžadují orientaci shora dolů (stejně jako lodepng),
    // pojistka proti případnému globálnímu převrácení jinde v rendereru
    stbi_set_flip_vertically_on_load(0);

    // Vynutí 3 kanály (RGB)
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> data(
        stbi_load(file.string().c_str(), &w, &h, &channels, 3),
        &stbi_image_free
    );

    if (!data) {
        const char* reason = stbi_failure_reason();
        throw std::runtime_error(
            std::format("TCubeMap: failed to load '{}' ({})",
                        file.string(), reason ? reason : "unknown error"));
    }
    if (w <= 0 || w != h) {
        throw std::runtime_error(
            std::format("TCubeMap: cubemap face '{}' must be non-empty square ({}x{})",
                        file.string(), w, h));
    }

    outW = w;
    outH = h;

    const std::size_t byteCount = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 3u;
    std::vector<std::uint8_t> rgb(byteCount);
    std::memcpy(rgb.data(), data.get(), byteCount);
    return rgb;
}
} // namespace

TCubeMap::TCubeMap(const std::filesystem::path& cubemapDir) {
    loadCubemaps(cubemapDir);
}

void TCubeMap::loadCubemaps(const std::filesystem::path& cubemapDir) {
    int detectedSize = 0;
    std::array<std::vector<std::uint8_t>, 6> indices;
    std::array<std::vector<std::uint8_t>, 6> weights;

    for (int face = 0; face < 6; ++face) {
        int wIdx = 0, hIdx = 0;
        const auto idxPath = cubemapDir / std::format("cubeIndices_{}.png", face);
        indices[face] = loadPngRgb(idxPath, wIdx, hIdx);

        int wWgt = 0, hWgt = 0;
        const auto wgtPath = cubemapDir / std::format("cubeWeights_{}.png", face);
        weights[face] = loadPngRgb(wgtPath, wWgt, hWgt);

        if (wIdx != wWgt || hIdx != hWgt) {
            throw std::runtime_error(
                std::format("TCubeMap: dimension mismatch on face {} in '{}'", face, cubemapDir.string()));
        }
        if (face == 0) {
            detectedSize = wIdx;
        } else if (wIdx != detectedSize) {
            throw std::runtime_error(
                std::format("TCubeMap: inconsistent face size on face {} in '{}'", face, cubemapDir.string()));
        }
    }

    _cmSize = detectedSize;
    _cubeIndices = std::move(indices);
    _cubeWeights = std::move(weights);
}

void TCubeMap::interpolateDir(const vec3& dirLocal,
                              std::array<float, 3>& weights,
                              std::array<int, 3>& index) const noexcept {
    if (_cmSize <= 0) {
        weights = { 0.0f, 0.0f, 0.0f };
        index = { 0, 0, 0 };
        return;
    }

    const float vx = dirLocal.x;
    const float vy = dirLocal.y;
    const float vz = dirLocal.z;

    const float absX = std::abs(vx);
    const float absY = std::abs(vy);
    const float absZ = std::abs(vz);

    int mainAxis = 4;
    float s = 0.0f;
    float t = 0.0f;

    if (absX >= absY && absX >= absZ) {
        if (vx >= 0.0f) {
            mainAxis = 0;
            t = -vy / absX;
            s = -vz / absX;
        } else {
            mainAxis = 1;
            t = -vy / absX;
            s =  vz / absX;
        }
    } else if (absY >= absZ && absY >= absX) {
        if (vy >= 0.0f) {
            mainAxis = 2;
            s =  vx / absY;
            t =  vz / absY;
        } else {
            mainAxis = 3;
            s =  vx / absY;
            t = -vz / absY;
        }
    } else {
        if (vz >= 0.0f) {
            mainAxis = 4;
            s =  vx / absZ;
            t = -vy / absZ;
        } else {
            mainAxis = 5;
            s = -vx / absZ;
            t = -vy / absZ;
        }
    }

    const int maxCoord = _cmSize - 1;
    const int is = std::clamp(static_cast<int>(std::floor(maxCoord * ((s + 1.0f) * 0.5f))), 0, maxCoord);
    const int it = std::clamp(static_cast<int>(std::floor(maxCoord * ((t + 1.0f) * 0.5f))), 0, maxCoord);

    const std::size_t pixelBase = (static_cast<std::size_t>(it) * static_cast<std::size_t>(_cmSize) +
                                   static_cast<std::size_t>(is)) * 3u;

    for (int i = 0; i < 3; ++i) {
        index[i]   = static_cast<int>(_cubeIndices[mainAxis][pixelBase + i]);
        weights[i] = static_cast<float>(_cubeWeights[mainAxis][pixelBase + i]) / 255.0f;
    }
}

void TCubeMap::interpolateCM(float theta, float phi,
                             std::array<float, 3>& weights,
                             std::array<int, 3>& index) const noexcept {
    const float sinTheta = std::sin(theta);
    const vec3 vActual(
        sinTheta * std::cos(phi),
        sinTheta * std::sin(phi),
        std::cos(theta)
    );
    interpolateDir(vActual, weights, index);
}
// cBtf.h
#pragma once

#include <array>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "TBIG.h"
#include "TCubeMap.h"
#include "../math/vec3.h"

enum class eBtfSamplingType {
    Unknown,
    BonnCubemap,      // 81x81, 111x111 nebo 151x151 s barycentrickou interpolací přes TCubeMap
    UtiaSightex61x60  // ÚTIA SIGHTEX azimutově uniformní vzorkování (např. 61x60)
};

class cBtf {
public:
    /// Konstruktor přebírá načtený TBIG a volitelně parametry z původních interpolátorů.
    /// `cubemapDir` může ukazovat přímo na stěny cubemapy (např. "scenes/BTF/cubemaps/081/0256")
    /// nebo na kořenovou složku ("scenes/BTF/cubemaps").
    explicit cBtf(TBIG&& big,
                  const std::filesystem::path& cubemapDir = {},
                  float shininess = 0.0f,
                  float attenuation = 0.0f,
                  float step_p = 30.0f,
                  std::string btfID = {});

    /// Hlavní dotaz z path traceru (v lokálním prostoru tečné báze t, b, n; z = cos(theta)):
    /// brdfVal = mat._btf->lookup(uv.x, uv.y, lightLocal, viewLocal);
    [[nodiscard]] vec3 lookup(float u, float v,
                              const vec3& lightLocal,
                              const vec3& viewLocal) const noexcept;

    /// Původní rozhraní interpolátorů pro celočíselné souřadnice texelu (y, x) a sférické úhly [rad]
    void getPixel(int y, int x,
                  float theta_i, float phi_i,
                  float theta_v, float phi_v,
                  float RGB[]) const noexcept;

    /// Původní metoda pro přímé čtení naměřeného snímku `imgIdx` bez úhlové interpolace
    void getPixelMeasured(int y, int x, int imgIdx, float RGB[]) const noexcept;

    [[nodiscard]] bool isValid() const noexcept;
    [[nodiscard]] eBtfSamplingType getSamplingType() const noexcept { return _samplingType; }
    [[nodiscard]] const TBIG& getBig() const noexcept { return _big; }

private:
    struct SphericalDir {
        float theta = 0.0f; // [rad]
        float phi   = 0.0f; // [rad]
    };

    [[nodiscard]] static SphericalDir cartesianToSpherical(const vec3& dirLocal) noexcept;

    /// Čtení texelu pro konkrétní index snímku `which` (s prostorovou bilineární filtrací)
    [[nodiscard]] vec3 sampleSpatialBilinear(float u, float v, int which) const noexcept;

    /// Větev 1: BTF s barycentrickou cubemapou (81x81 / 111x111 / 151x151)
    [[nodiscard]] vec3 lookupCubemapAngles(float u, float v,
                                           float theta_i, float phi_i,
                                           float theta_v, float phi_v,
                                           bool useBilinearUV) const noexcept;

    /// Větev 2: ÚTIA SIGHTEX azimutově uniformní BTF (61x60)
    [[nodiscard]] vec3 lookupUtiaSightexAngles(float u, float v,
                                               float theta_i, float phi_i,
                                               float theta_v, float phi_v,
                                               bool useBilinearUV) const noexcept;

    static std::filesystem::path resolveCubemapDir(const std::filesystem::path& hint, int ndir);

    // --- Funkce použité v původních interpolátorech, jejichž definice nebyla dodána ---

    // NEBYLO DANO: Analytický výpočet Fresnelova spekulárního odlesku (BTFinterpolation_81x81.cpp)
    void getFresnel(float theta_i, float phi_i,
                    float theta_v, float phi_v,
                    float shininessVal, float attenuationVal,
                    const float specColorVal[3],
                    float outRGB[3]) const noexcept;

    // NEBYLO DANO: Útlum jasu při nízkých elevacích (BTFinterpolate_61x60.cpp i BTFinterpolation_81x81.cpp)
    void attenuateElevations(float theta_i, float RGB[3]) const noexcept;

private:
    TBIG _big;
    eBtfSamplingType _samplingType = eBtfSamplingType::Unknown;
    std::unique_ptr<TCubeMap> _cubeMap;

    // --- Společné vlastnosti z TBIG a obou interpolátorů ---
    std::string _btfID;
    int   nimg       = 0;
    int   nr         = 0;      // výška textury (height)
    int   nc         = 0;      // šířka textury (width)
    int   planes     = 0;      // počet spektrálních kanálů (spectra)
    int   dataFormat = 0;      // 1 = čtení z TBIG, 2 = čtení z externí cache
    float DPI        = 0.0f;
    float ppmm       = 0.0f;
    float pixSize    = 0.0f;
    float r2d        = 0.0f;

    // --- Parametry spekulární složky ---
    float shininess   = 0.0f;  // > 0 aktivuje odstranění naměřeného odlesku a přidání Fresnelova modelu
    float attenuation = 0.0f;

    // NEBYLO DANO: Barva spekulárního odlesku pro getFresnel (BTFinterpolation_81x81.cpp)
    float specColor[3] = { 0.0f, 0.0f, 0.0f };

    // --- Parametry pro BTFinterpolation_81x81 ---
    int nillu = 0;             // počet směrů osvětlení (81 / 111 / 151)
    int nview = 0;             // počet směrů pohledu (81 / 111 / 151)

    // NEBYLO DANO: Tabulka úhlů a indexů zrcadlového odrazu anglesUBO[viewPos][8] (BTFinterpolation_81x81.cpp)
    std::vector<std::array<int, 9>> anglesUBO;

    // --- Parametry pro Render_BTFuniform (61x60) ---
    int   ntv    = 0;          // počet elevací kamery (5: 15°, 30°, 45°, 60°, 75°)
    int   nti    = 0;          // počet elevací světla (6: 0°, 15°, 30°, 45°, 60°, 75°)
    float step_t = 0.0f;       // krok elevace [deg] (15.0f)
    float step_p = 0.0f;       // krok azimutu [deg] (30.0f pro 61x60)
    int   np     = 0;          // počet azimutů na prstenec (360 / step_p = 12)
    int   ni     = 0;          // celkový počet směrů světla (1 + np * (nti - 1) = 61)
    int   nv     = 0;          // celkový počet směrů kamery (np * ntv = 60)

    // NEBYLO DANO: Struktura / třída `cache` pro větev dataFormat == 2 (BTFinterpolate_61x60.cpp)
    void* cache = nullptr;
};
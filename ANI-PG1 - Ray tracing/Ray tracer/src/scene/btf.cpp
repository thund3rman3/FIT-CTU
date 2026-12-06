// cBtf.cpp
#include "btf.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <stdexcept>

namespace {
constexpr float kPi = 3.14159265358979323846f;
} // namespace

std::filesystem::path cBtf::resolveCubemapDir(const std::filesystem::path& hint, int ndir) {
    namespace fs = std::filesystem;

    if (!hint.empty() && fs::exists(hint / "cubeIndices_0.png")) {
        return hint;
    }

    const fs::path base = hint.empty() ? fs::path("scenes/BTF/cubemaps") : hint;
    const auto ndirFolder = std::format("{:03d}", ndir);

    const fs::path cand256 = base / ndirFolder / "0256";
    if (fs::exists(cand256 / "cubeIndices_0.png")) {
        return cand256;
    }

    const fs::path cand1024 = base / ndirFolder / "1024";
    if (fs::exists(cand1024 / "cubeIndices_0.png")) {
        return cand1024;
    }

    return hint.empty() ? cand256 : hint;
}

cBtf::cBtf(TBIG&& big,
           const std::filesystem::path& cubemapDir,
           float shininessVal,
           float attenuationVal,
           float stepPVal,
           std::string btfIDVal)
    : _big(std::move(big)),
      _btfID(std::move(btfIDVal)),
      shininess(shininessVal),
      attenuation(attenuationVal)
{
    if (!_big.isLoaded()) {
        throw std::runtime_error("cBtf: TBIG instance is not loaded");
    }

    this->nimg       = static_cast<int>(_big.get_images());
    this->nr         = static_cast<int>(_big.get_height());
    this->nc         = static_cast<int>(_big.get_width());
    this->planes     = static_cast<int>(_big.get_spectra());
    this->dataFormat = 1;
    this->r2d        = 180.0f / kPi;

    // Pokud .big soubor nemá vyplněné DPI / ppmm, použijí se výchozí hodnoty z Render_BTFuniform
    this->DPI     = (_big.get_dpi()  > 0.0f) ? _big.get_dpi()  : 420.8272f;
    this->ppmm    = (_big.get_ppmm() > 0.0f) ? _big.get_ppmm() : 16.568f;
    this->pixSize = (this->ppmm > 0.0f) ? (1000.0f / this->ppmm) : 0.0f;

    if (_btfID.empty()) {
        _btfID = _big.get_name();
    }

    // Parametry úhlové mřížky pro uniformní BTF (Render_BTFuniform)
    const float effectiveStepP = (stepPVal > 0.0f) ? stepPVal : 30.0f;
    const int candidateNtv     = 5;
    const int candidateNti     = 6;
    const int candidateNp      = static_cast<int>(360.0f / effectiveStepP);
    const int candidateNi      = 1 + candidateNp * (candidateNti - 1);
    const int candidateNv      = candidateNp * candidateNtv;

    if (this->nimg == candidateNi * candidateNv) {
        _samplingType = eBtfSamplingType::UtiaSightex61x60;
        this->ntv     = candidateNtv;
        this->nti     = candidateNti;
        this->step_t  = 15.0f;
        this->step_p  = effectiveStepP;
        this->np      = candidateNp;
        this->ni      = candidateNi;
        this->nv      = candidateNv;
        return;
    }

    // Čtvercová mřížka směrů ndir x ndir podporovaná TCubeMap (81, 111, 151)
    const int ndir = static_cast<int>(std::llround(std::sqrt(static_cast<double>(this->nimg))));
    if (ndir * ndir == this->nimg && (ndir == 81 || ndir == 111 || ndir == 151)) {
        _samplingType = eBtfSamplingType::BonnCubemap;
        this->nillu   = ndir;
        this->nview   = ndir;

        const auto resolvedDir = resolveCubemapDir(cubemapDir, ndir);
        _cubeMap = std::make_unique<TCubeMap>(resolvedDir);
        return;
    }

    throw std::runtime_error(
        std::format("cBtf: unsupported BTF image count {} in '{}'",
                    this->nimg, _big.get_path().string()));
}

bool cBtf::isValid() const noexcept {
    if (!_big.isLoaded() || _samplingType == eBtfSamplingType::Unknown) {
        return false;
    }
    if (_samplingType == eBtfSamplingType::BonnCubemap) {
        return _cubeMap && _cubeMap->isLoaded();
    }
    return true;
}

cBtf::SphericalDir cBtf::cartesianToSpherical(const vec3& dirLocal) noexcept {
    const float cosTheta = std::clamp(dirLocal.z, 0.0f, 1.0f);
    const float theta = std::acos(cosTheta);

    float phi = std::atan2(dirLocal.y, dirLocal.x);
    if (phi < 0.0f) {
        phi += 2.0f * kPi;
    }
    return { theta, phi };
}

vec3 cBtf::lookup(float u, float v,
                  const vec3& lightLocal,
                  const vec3& viewLocal) const noexcept {
    if (!isValid()) {
        return vec3(0.0f);
    }

    if (lightLocal.z <= 0.0f || viewLocal.z <= 0.0f) {
        return vec3(0.0f);
    }

    const SphericalDir lightSph = cartesianToSpherical(lightLocal);
    const SphericalDir viewSph  = cartesianToSpherical(viewLocal);

    switch (_samplingType) {
        case eBtfSamplingType::BonnCubemap:
            return lookupCubemapAngles(u, v, lightSph.theta, lightSph.phi,
                                       viewSph.theta, viewSph.phi, true);

        case eBtfSamplingType::UtiaSightex61x60:
            return lookupUtiaSightexAngles(u, v, lightSph.theta, lightSph.phi,
                                           viewSph.theta, viewSph.phi, true);

        default:
            return vec3(0.0f);
    }
}

void cBtf::getPixel(int y, int x,
                    float theta_i, float phi_i,
                    float theta_v, float phi_v,
                    float RGB[]) const noexcept {
    if (!RGB) {
        return;
    }

    vec3 res(0.0f);
    if (isValid()) {
        if (_samplingType == eBtfSamplingType::BonnCubemap) {
            res = lookupCubemapAngles(static_cast<float>(x), static_cast<float>(y),
                                      theta_i, phi_i, theta_v, phi_v, false);
        } else if (_samplingType == eBtfSamplingType::UtiaSightex61x60) {
            res = lookupUtiaSightexAngles(static_cast<float>(x), static_cast<float>(y),
                                          theta_i, phi_i, theta_v, phi_v, false);
        }
    }

    RGB[0] = res[0];
    RGB[1] = res[1];
    RGB[2] = res[2];
}

void cBtf::getPixelMeasured(int y, int x, int imgIdx, float RGB[]) const noexcept {
    if (!RGB || nc <= 0 || nr <= 0) {
        return;
    }

    const int irow = ((y % nr) + nr) % nr;
    const int jcol = ((x % nc) + nc) % nc;

    if (dataFormat == 1) {
        const vec3 px = _big.get_pixel(0, irow, jcol, imgIdx);
        RGB[0] = px[0];
        RGB[1] = px[1];
        RGB[2] = px[2];
    } else if (dataFormat == 2) {
        // NEBYLO DANO: Volání `cache->getPixel(imgIdx, irow, jcol, RGB)` (třída cache nebyla dodána)
        (void)cache;
        RGB[0] = RGB[1] = RGB[2] = 0.0f;
    }
}

vec3 cBtf::sampleSpatialBilinear(float u, float v, int which) const noexcept {
    if (nc <= 0 || nr <= 0) {
        return vec3(0.0f);
    }

    const float uWrap = u - std::floor(u);
    const float vWrap = v - std::floor(v);

    const float fx = uWrap * static_cast<float>(nc) - 0.5f;
    const float fy = vWrap * static_cast<float>(nr) - 0.5f;

    const int ix0 = static_cast<int>(std::floor(fx));
    const int iy0 = static_cast<int>(std::floor(fy));

    const float tx = fx - static_cast<float>(ix0);
    const float ty = fy - static_cast<float>(iy0);

    const auto wrapCoord = [](int c, int size) noexcept {
        const int r = c % size;
        return r < 0 ? r + size : r;
    };

    const int x0 = wrapCoord(ix0, nc);
    const int x1 = wrapCoord(ix0 + 1, nc);
    const int y0 = wrapCoord(iy0, nr);
    const int y1 = wrapCoord(iy0 + 1, nr);

    const vec3 c00 = _big.get_pixel(0, y0, x0, which);
    const vec3 c10 = _big.get_pixel(0, y0, x1, which);
    const vec3 c01 = _big.get_pixel(0, y1, x0, which);
    const vec3 c11 = _big.get_pixel(0, y1, x1, which);

    const vec3 c0 = c00 * (1.0f - tx) + c10 * tx;
    const vec3 c1 = c01 * (1.0f - tx) + c11 * tx;
    return c0 * (1.0f - ty) + c1 * ty;
}

vec3 cBtf::lookupCubemapAngles(float u, float v,
                               float theta_i, float phi_i,
                               float theta_v, float phi_v,
                               bool useBilinearUV) const noexcept {
    std::array<int, 3> i_index{};
    std::array<float, 3> i_weight{};
    std::array<int, 3> v_index{};
    std::array<float, 3> v_weight{};

    // Indexy a barycentrické váhy směrů osvětlení a pohledu z TCubeMap
    _cubeMap->interpolateCM(theta_i, phi_i, i_weight, i_index);
    _cubeMap->interpolateCM(theta_v, phi_v, v_weight, v_index);

    int illuPos[9];
    int viewPos[9];
    float texWeights[9];
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            const int k = i * 3 + j;
            illuPos[k]    = i_index[i];
            viewPos[k]    = v_index[j];
            texWeights[k] = i_weight[i] * v_weight[j];
        }
    }

    const int irow = useBilinearUV ? 0 : (((static_cast<int>(v) % nr) + nr) % nr);
    const int jcol = useBilinearUV ? 0 : (((static_cast<int>(u) % nc) + nc) % nc);

    float RGB[3] = { 0.0f, 0.0f, 0.0f };

    for (int i = 0; i < 9; ++i) {
        if (texWeights[i] <= 0.0f) {
            continue;
        }

        // Odstranění naměřeného spekulárního odlesku (pokud je aktivní shininess > 0 a existuje anglesUBO)
        if (shininess > 0.0f &&
            static_cast<std::size_t>(viewPos[i]) < anglesUBO.size() &&
            anglesUBO[viewPos[i]][8] == illuPos[i]) {
            illuPos[i] += 1;
            if (illuPos[i] == nillu) {
                illuPos[i] -= 2;
            }
        }

        const int which = nillu * viewPos[i] + illuPos[i];
        const vec3 aux = useBilinearUV
            ? sampleSpatialBilinear(u, v, which)
            : _big.get_pixel(0, irow, jcol, which);

        for (int isp = 0; isp < 3; ++isp) {
            RGB[isp] += texWeights[i] * aux[isp];
        }
    }

    // Přidání analytického spekulárního odlesku pomocí Fresnelovy rovnice
    if (shininess > 0.0f) {
        float aux[3] = { 0.0f, 0.0f, 0.0f };
        getFresnel(theta_i, phi_i, theta_v, phi_v, shininess, attenuation, specColor, aux);
        RGB[0] += aux[0];
        RGB[1] += aux[1];
        RGB[2] += aux[2];
    }

    attenuateElevations(theta_i, RGB);
    return vec3(RGB[0], RGB[1], RGB[2]);
}

vec3 cBtf::lookupUtiaSightexAngles(float u, float v,
                                   float theta_i, float phi_i,
                                   float theta_v, float phi_v,
                                   bool useBilinearUV) const noexcept {
    const float theta_i_BKP = theta_i;
    (void)theta_v;
    (void)phi_i;
    (void)phi_v;

    // Převod na stupně a normalizace azimutu do [0, 360)
    theta_i *= r2d;
    theta_v *= r2d;
    phi_i   *= r2d;
    phi_v   *= r2d;

    while (phi_i < 0.0f) phi_i += 360.0f;
    while (phi_i >= 360.0f) phi_i -= 360.0f;
    while (phi_v < 0.0f) phi_v += 360.0f;
    while (phi_v >= 360.0f) phi_v -= 360.0f;

    int iti[2] = { 0, 0 }, itv[2] = { 0, 0 }, ipi[2] = { 0, 0 }, ipv[2] = { 0, 0 };
    float wti[2] = { 0.0f, 0.0f }, wtv[2] = { 0.0f, 0.0f }, wpi[2] = { 0.0f, 0.0f }, wpv[2] = { 0.0f, 0.0f };
    float sum = 0.0f;

    iti[0] = static_cast<int>(std::floor(theta_i / step_t));
    iti[1] = iti[0] + 1;
    itv[0] = static_cast<int>(std::floor(theta_v / step_t)) - 1;
    itv[1] = itv[0] + 1;

    wti[1] = theta_i - step_t * static_cast<float>(iti[0]);
    wti[0] = step_t * static_cast<float>(iti[1]) - theta_i;
    sum = wti[0] + wti[1];
    wti[0] /= sum;
    wti[1] /= sum;

    wtv[1] = theta_v - step_t * static_cast<float>(itv[0] + 1);
    wtv[0] = step_t * static_cast<float>(itv[1] + 1) - theta_v;
    sum = wtv[0] + wtv[1];
    wtv[0] /= sum;
    wtv[1] /= sum;

    // Nízké elevace kamery (tv < 15°)
    if (itv[0] < 0) {
        itv[0] = 0;
        itv[1] = 0;
        wtv[0] = 1.0f;
        wtv[1] = 0.0f;
    }
    // Vysoké elevace (ti, tv > 75°)
    if (iti[0] > nti - 2) {
        iti[0] = nti - 1;
        iti[1] = iti[0];
        wti[0] = 1.0f;
        wti[1] = 0.0f;
    }
    if (itv[0] > ntv - 2) {
        itv[1] = itv[0];
        wtv[0] = 1.0f;
        wtv[1] = 0.0f;
    }
    if (itv[0] >= ntv) {
        itv[0] = ntv - 1;
        itv[1] = ntv - 1;
        wtv[0] = 1.0f;
        wtv[1] = 0.0f;
    }

    ipi[0] = static_cast<int>(std::floor(phi_i / step_p));
    ipi[1] = ipi[0] + 1;
    ipv[0] = static_cast<int>(std::floor(phi_v / step_p));
    ipv[1] = ipv[0] + 1;

    wpi[1] = phi_i - step_p * static_cast<float>(ipi[0]);
    wpi[0] = step_p * static_cast<float>(ipi[1]) - phi_i;
    sum = wpi[0] + wpi[1];
    wpi[0] /= sum;
    wpi[1] /= sum;

    wpv[1] = phi_v - step_p * static_cast<float>(ipv[0]);
    wpv[0] = step_p * static_cast<float>(ipv[1]) - phi_v;
    sum = wpv[0] + wpv[1];
    wpv[0] /= sum;
    wpv[1] /= sum;

    if (ipi[1] >= np) ipi[1] %= np;
    if (ipv[1] >= np) ipv[1] %= np;
    ipi[0] %= np;
    ipv[0] %= np;

    // Texturové mapování při celočíselném volání getPixel(y, x, ...)
    const float dpiScale = this->DPI / 502.728230f;
    const int irow = useBilinearUV ? 0 : (((static_cast<int>(dpiScale * v) % nr) + nr) % nr);
    const int jcol = useBilinearUV ? 0 : (((static_cast<int>(dpiScale * u) % nc) + nc) % nc);

    float RGB[3] = { 0.0f, 0.0f, 0.0f };
    const int activePlanes = std::min(planes, 3);

    if (dataFormat == 1) {
        for (int j = 0; j < 2; ++j) {
            for (int l = 0; l < 2; ++l) {
                for (int i = 0; i < 2; ++i) {
                    for (int k = 0; k < 2; ++k) {
                        const float weight = wti[i] * wtv[j] * wpi[k] * wpv[l];
                        if (weight <= 0.0f) {
                            continue;
                        }

                        int idx = 0;
                        const int idxCam = np * ni * itv[j] + ni * ipv[l];
                        if (iti[i] == 0) {
                            idx = idxCam;
                        } else {
                            idx = idxCam + 1 + np * (iti[i] - 1) + ipi[k];
                        }

                        // Odstranění naměřeného spekulárního odlesku
                        if (shininess > 0.0f) {
                            int a = ipi[k];
                            int b = ipv[l];
                            if (b < a) {
                                b += np;
                            }
                            if (iti[i] + 1 == itv[j] && (b - a) == np / 2) {
                                idx--;
                            }
                        }

                        const vec3 aux = useBilinearUV
                            ? sampleSpatialBilinear(u, v, idx)
                            : _big.get_pixel(0, irow, jcol, idx);

                        for (int isp = 0; isp < activePlanes; ++isp) {
                            RGB[isp] += aux[isp] * weight;
                        }
                    }
                }
            }
        }
    }

    attenuateElevations(theta_i_BKP, RGB);
    return vec3(RGB[0], RGB[1], RGB[2]);
}

void cBtf::getFresnel(float theta_i, float phi_i,
                      float theta_v, float phi_v,
                      float shininessVal, float attenuationVal,
                      const float specColorVal[3],
                      float outRGB[3]) const noexcept {
    // NEBYLO DANO: Definice funkce getFresnel v dodaných souborech chybí -> ponecháno prázdné.
    (void)theta_i;
    (void)phi_i;
    (void)theta_v;
    (void)phi_v;
    (void)shininessVal;
    (void)attenuationVal;
    (void)specColorVal;
    (void)outRGB;
}

void cBtf::attenuateElevations(float theta_i, float RGB[3]) const noexcept {
    // NEBYLO DANO: Definice funkce attenuateElevations v dodaných souborech chybí -> ponecháno prázdné.
    (void)theta_i;
    (void)RGB;
}
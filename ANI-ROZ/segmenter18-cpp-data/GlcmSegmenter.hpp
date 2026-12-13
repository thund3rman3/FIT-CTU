#pragma once
#include <vector>
#include <array>
#include <cmath>
#include <algorithm>
#include <numeric>
#include <cstdint>
#include <functional>

namespace texture_seg {

enum class ColorSpace { RGB, LAB };
enum class QuantizationType { UNIFORM, GLOBAL_EQUAL_PROB };

struct SegmenterConfig {
    int numClasses = 6;                 // Počet shluků K pro K-means
    int Ng = 16;                        // Počet šedých úrovní (experimentuj: 8, 16, 32)
    int windowSize = 21;                // Velikost posuvného okna (liché číslo: 17, 21, 25, 31)
    int stride = 2;                     // Krok posunu okna (1 = max přesnost, 2-4 = rychlé)
    int distance = 1;                   // Vzdálenost d v GLCM (1 nebo 2)
    ColorSpace colorSpace = ColorSpace::LAB;
    QuantizationType quantType = QuantizationType::GLOBAL_EQUAL_PROB;

    // Výběr Haralickových příznaků (každý přidá průměr + rozpětí přes 4 směry = 2 čísla)
    bool useF1_ASM = true;              // Homogenita / energie
    bool useF2_Contrast = true;         // Lokální kontrast
    bool useF3_Correlation = true;      // Lineární struktury (žilnatina, směrovost)
    bool useF4_Variance = false;        // Rozptyl
    bool useF5_IDM = true;              // Lokální hladkost (Inverse Difference Moment)
    bool useF9_Entropy = true;          // Neuspořádanost / složitost

    bool includeColorStats = true;      // Přidat lokální průměr a std kanálů (klíčové pro mozaiky!)
    double spatialWeight = 0.35;        // Váha souřadnic (x, y) pro kompaktnost regionů (0.0 = vypnuto)
    int smoothRadius = 3;               // Poloměr majority filtru pro dohlazení hranic (0 = vypnuto)
};

// Jednoduchý adaptér pro vstupní RGB obrázek (0..255, row-major, 3 kanály)
struct ImageRGB {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> data; // velikost width * height * 3
};

struct FeatureGrid {
    int gridW = 0;
    int gridH = 0;
    std::vector<std::vector<double>> features; // [gridW * gridH][D]
};

struct SegmentationResult {
    int width = 0;
    int height = 0;
    std::vector<int> classMap;          // Label třídy [0 .. K-1] pro každý pixel
    std::vector<uint8_t> boundaryMask;  // 255 = dělicí linie, 0 = pozadí (jako mask12_1.png)
};

// Typ callbacku pro tvůj existující K-means:
// Vstup: matice vzorků [N x D] (už standardizovaná!), počet shluků K
// Výstup: vektor labelů [N] v rozsahu 0 .. K-1
using KMeansCallback = std::function<std::vector<int>(const std::vector<std::vector<double>>& features, int K)>;

class GlcmUnsupervisedSegmenter {
public:
    explicit GlcmUnsupervisedSegmenter(SegmenterConfig cfg = {}) : cfg_(cfg) {}

    FeatureGrid extractFeatures(const ImageRGB& img) const {
        const int W = img.width;
        const int H = img.height;
        const int stride = std::max(1, cfg_.stride);

        // 1. Převod barevného prostoru (RGB nebo CIELAB) -> 3 kanály v rozsahu [0, 255]
        std::vector<std::array<double, 3>> channels(static_cast<size_t>(W) * H);
        convertColorSpace(img, channels);

        // 2. Globální kvantizace jasového kanálu (0 = R nebo L*) na 0 .. Ng-1
        std::vector<int> qLuma = quantizeChannel(channels, 0, W, H);

        // 3. Extrakce lokálních příznaků v posuvném okně
        FeatureGrid grid;
        grid.gridW = (W + stride - 1) / stride;
        grid.gridH = (H + stride - 1) / stride;
        const int numSamples = grid.gridW * grid.gridH;

        grid.features.resize(static_cast<size_t>(numSamples));
        for (int gy = 0; gy < grid.gridH; ++gy) {
            int cy = std::min(gy * stride + stride / 2, H - 1);
            for (int gx = 0; gx < grid.gridW; ++gx) {
                int cx = std::min(gx * stride + stride / 2, W - 1);
                grid.features[static_cast<size_t>(gy) * grid.gridW + gx] =
                    extractWindowFeatures(qLuma, channels, W, H, cx, cy);
            }
        }

        // 4. Z-score standardizace příznaků (mu = 0, sigma = 1) - NUTNÉ před K-means!
        standardizeFeatures(grid.features);

        // 5. Přidání navážených prostorových souřadnic (x, y) pro potlačení rozbitých ostrůvků
        if (cfg_.spatialWeight > 0.0) {
            for (int gy = 0; gy < grid.gridH; ++gy) {
                double ny = (static_cast<double>(gy) / std::max(1, grid.gridH - 1) - 0.5) * 2.0 * cfg_.spatialWeight;
                for (int gx = 0; gx < grid.gridW; ++gx) {
                    double nx = (static_cast<double>(gx) / std::max(1, grid.gridW - 1) - 0.5) * 2.0 * cfg_.spatialWeight;
                    auto& vec = grid.features[static_cast<size_t>(gy) * grid.gridW + gx];
                    vec.push_back(nx);
                    vec.push_back(ny);
                }
            }
        }

        return grid;
    }

    SegmentationResult segment(const ImageRGB& img, const KMeansCallback& kmeansFn) const {
        const int W = img.width;
        const int H = img.height;
        const int stride = std::max(1, cfg_.stride);

        FeatureGrid grid = extractFeatures(img);

        // 6. Zavolání tvého K-means shlukovače
        std::vector<int> gridLabels = kmeansFn(grid.features, cfg_.numClasses);

        // 7. Rekonstrukce mapy tříd v plném rozlišení W x H
        SegmentationResult res;
        res.width = W;
        res.height = H;
        res.classMap.resize(static_cast<size_t>(W) * H, 0);

        for (int y = 0; y < H; ++y) {
            int gy = std::min(y / stride, grid.gridH - 1);
            for (int x = 0; x < W; ++x) {
                int gx = std::min(x / stride, grid.gridW - 1);
                res.classMap[static_cast<size_t>(y) * W + x] =
                    gridLabels[static_cast<size_t>(gy) * grid.gridW + gx];
            }
        }

        // 8. Post-processing: majority filtr pro ostré a čisté hranice segmentů
        if (cfg_.smoothRadius > 0) {
            res.classMap = majorityFilter(res.classMap, W, H, cfg_.numClasses, cfg_.smoothRadius);
        }

        // 9. Vykreslení dělicích linií (jako mask12_1.png)
        res.boundaryMask = extractBoundaries(res.classMap, W, H);
        return res;
    }

    static std::vector<int> majorityFilter(const std::vector<int>& map, int W, int H, int K, int radius) {
        std::vector<int> out(static_cast<size_t>(W) * H);
        std::vector<int> counts(static_cast<size_t>(K), 0);

        for (int y = 0; y < H; ++y) {
            int y0 = std::max(0, y - radius);
            int y1 = std::min(H - 1, y + radius);
            for (int x = 0; x < W; ++x) {
                int x0 = std::max(0, x - radius);
                int x1 = std::min(W - 1, x + radius);
                std::fill(counts.begin(), counts.end(), 0);

                for (int ny = y0; ny <= y1; ++ny) {
                    for (int nx = x0; nx <= x1; ++nx) {
                        int lbl = map[static_cast<size_t>(ny) * W + nx];
                        if (lbl >= 0 && lbl < K) counts[static_cast<size_t>(lbl)]++;
                    }
                }
                int bestLbl = map[static_cast<size_t>(y) * W + x];
                int bestCnt = -1;
                for (int k = 0; k < K; ++k) {
                    if (counts[static_cast<size_t>(k)] > bestCnt) {
                        bestCnt = counts[static_cast<size_t>(k)];
                        bestLbl = k;
                    }
                }
                out[static_cast<size_t>(y) * W + x] = bestLbl;
            }
        }
        return out;
    }

    static std::vector<uint8_t> extractBoundaries(const std::vector<int>& map, int W, int H) {
        std::vector<uint8_t> mask(static_cast<size_t>(W) * H, 0);
        for (int y = 0; y < H - 1; ++y) {
            for (int x = 0; x < W - 1; ++x) {
                int cur = map[static_cast<size_t>(y) * W + x];
                if (cur != map[static_cast<size_t>(y) * W + (x + 1)] ||
                    cur != map[static_cast<size_t>(y + 1) * W + x]) {
                    mask[static_cast<size_t>(y) * W + x] = 255;
                }
            }
        }
        return mask;
    }

private:
    SegmenterConfig cfg_;

    void convertColorSpace(const ImageRGB& img, std::vector<std::array<double, 3>>& out) const {
        const int N = img.width * img.height;
        for (int idx = 0; idx < N; ++idx) {
            double r = img.data[static_cast<size_t>(idx) * 3 + 0];
            double g = img.data[static_cast<size_t>(idx) * 3 + 1];
            double b = img.data[static_cast<size_t>(idx) * 3 + 2];

            if (cfg_.colorSpace == ColorSpace::RGB) {
                out[static_cast<size_t>(idx)] = {r, g, b};
            } else {
                // sRGB -> Linear RGB -> XYZ (D65) -> CIELAB
                auto lin = [](double c) {
                    c /= 255.0;
                    return (c <= 0.04045) ? (c / 12.92) : std::pow((c + 0.055) / 1.055, 2.4);
                };
                double rl = lin(r), gl = lin(g), bl = lin(b);
                double X = (0.4124564 * rl + 0.3575761 * gl + 0.1804375 * bl) / 0.95047;
                double Y = (0.2126729 * rl + 0.7151522 * gl + 0.0721750 * bl) / 1.00000;
                double Z = (0.0193339 * rl + 0.1191920 * gl + 0.9503041 * bl) / 1.08883;

                auto f = [](double t) {
                    return (t > 0.008856) ? std::cbrt(t) : (7.787 * t + 16.0 / 116.0);
                };
                double fx = f(X), fy = f(Y), fz = f(Z);
                double L = (116.0 * fy - 16.0) * 2.55; // škálováno na [0, 255]
                double a = 500.0 * (fx - fy) + 128.0;
                double b_ch = 200.0 * (fy - fz) + 128.0;
                out[static_cast<size_t>(idx)] = {L, a, b_ch};
            }
        }
    }

    std::vector<int> quantizeChannel(const std::vector<std::array<double, 3>>& ch, int cIdx, int W, int H) const {
        const int N = W * H;
        const int Ng = cfg_.Ng;
        std::vector<int> q(static_cast<size_t>(N), 0);

        if (cfg_.quantType == QuantizationType::UNIFORM) {
            for (int i = 0; i < N; ++i) {
                int v = static_cast<int>(std::floor(ch[static_cast<size_t>(i)][cIdx] * Ng / 256.0));
                q[static_cast<size_t>(i)] = std::clamp(v, 0, Ng - 1);
            }
        } else {
            // Globální equal-probability kvantizace přes celý obraz (Haralick 1973)
            std::array<int, 256> hist{};
            std::vector<int> bins(static_cast<size_t>(N));
            for (int i = 0; i < N; ++i) {
                int b = std::clamp(static_cast<int>(std::round(ch[static_cast<size_t>(i)][cIdx])), 0, 255);
                bins[static_cast<size_t>(i)] = b;
                hist[static_cast<size_t>(b)]++;
            }
            std::array<int, 256> lut{};
            int cumSum = 0;
            for (int b = 0; b < 256; ++b) {
                cumSum += hist[static_cast<size_t>(b)];
                int level = static_cast<int>(std::floor((static_cast<double>(cumSum) / N) * Ng));
                lut[static_cast<size_t>(b)] = std::clamp(level, 0, Ng - 1);
            }
            for (int i = 0; i < N; ++i) {
                q[static_cast<size_t>(i)] = lut[static_cast<size_t>(bins[static_cast<size_t>(i)])];
            }
        }
        return q;
    }

    std::vector<double> extractWindowFeatures(
        const std::vector<int>& qImg,
        const std::vector<std::array<double, 3>>& channels,
        int W, int H, int cx, int cy) const
    {
        const int half = cfg_.windowSize / 2;
        const int x0 = std::max(0, cx - half);
        const int y0 = std::max(0, cy - half);
        const int x1 = std::min(W, cx + half + 1);
        const int y1 = std::min(H, cy + half + 1);

        const int Ng = cfg_.Ng;
        const int d = cfg_.distance;
        const int offsets[4][2] = {{d, 0}, {d, -d}, {0, -d}, {-d, -d}}; // 0°, 45°, 90°, 135°

        // Ukládáme hodnoty vybraných příznaků pro 4 úhly
        int activeFeats = (cfg_.useF1_ASM ? 1 : 0) + (cfg_.useF2_Contrast ? 1 : 0) +
                          (cfg_.useF3_Correlation ? 1 : 0) + (cfg_.useF4_Variance ? 1 : 0) +
                          (cfg_.useF5_IDM ? 1 : 0) + (cfg_.useF9_Entropy ? 1 : 0);
        std::vector<std::array<double, 4>> featAngles(static_cast<size_t>(activeFeats));

        std::vector<double> P(static_cast<size_t>(Ng) * Ng, 0.0);
        std::vector<double> px(static_cast<size_t>(Ng), 0.0);

        for (int a = 0; a < 4; ++a) {
            std::fill(P.begin(), P.end(), 0.0);
            int R = 0;
            int dx = offsets[a][0], dy = offsets[a][1];

            for (int y = y0; y < y1; ++y) {
                int ny = y + dy;
                if (ny < y0 || ny >= y1) continue;
                for (int x = x0; x < x1; ++x) {
                    int nx = x + dx;
                    if (nx < x0 || nx >= x1) continue;
                    int i = qImg[static_cast<size_t>(y) * W + x];
                    int j = qImg[static_cast<size_t>(ny) * W + nx];
                    P[static_cast<size_t>(i) * Ng + j] += 1.0;
                    P[static_cast<size_t>(j) * Ng + i] += 1.0; // Symetrická matice podle Haralicka
                    R += 2;
                }
            }

            if (R > 0) {
                for (double& val : P) val /= static_cast<double>(R);
            }

            // Marginální rozdělení px (díky symetrii platí px == py, mux == muy, sigmax == sigmay)
            std::fill(px.begin(), px.end(), 0.0);
            for (int i = 0; i < Ng; ++i) {
                for (int j = 0; j < Ng; ++j) {
                    px[static_cast<size_t>(i)] += P[static_cast<size_t>(i) * Ng + j];
                }
            }
            double mu = 0.0;
            for (int i = 0; i < Ng; ++i) mu += i * px[static_cast<size_t>(i)];

            double var = 0.0;
            for (int i = 0; i < Ng; ++i) var += (i - mu) * (i - mu) * px[static_cast<size_t>(i)];

            double f1_asm = 0.0, f2_con = 0.0, f3_num = 0.0, f4_var = 0.0, f5_idm = 0.0, f9_ent = 0.0;
            for (int i = 0; i < Ng; ++i) {
                for (int j = 0; j < Ng; ++j) {
                    double p = P[static_cast<size_t>(i) * Ng + j];
                    if (p <= 0.0) continue;
                    double diff = static_cast<double>(i - j);
                    f1_asm += p * p;
                    f2_con += (diff * diff) * p;
                    f3_num += (i - mu) * (j - mu) * p;
                    f4_var += (i - mu) * (i - mu) * p;
                    f5_idm += p / (1.0 + diff * diff);
                    f9_ent -= p * std::log(p);
                }
            }
            double f3_cor = (var > 1e-12) ? (f3_num / var) : 1.0;

            int fIdx = 0;
            if (cfg_.useF1_ASM)         featAngles[static_cast<size_t>(fIdx++)][a] = f1_asm;
            if (cfg_.useF2_Contrast)    featAngles[static_cast<size_t>(fIdx++)][a] = f2_con;
            if (cfg_.useF3_Correlation) featAngles[static_cast<size_t>(fIdx++)][a] = f3_cor;
            if (cfg_.useF4_Variance)    featAngles[static_cast<size_t>(fIdx++)][a] = f4_var;
            if (cfg_.useF5_IDM)         featAngles[static_cast<size_t>(fIdx++)][a] = f5_idm;
            if (cfg_.useF9_Entropy)     featAngles[static_cast<size_t>(fIdx++)][a] = f9_ent;
        }

        // Agregace přes 4 směry: průměr a rozpětí (rotační invariance podle Haralicka)
        std::vector<double> out;
        out.reserve(static_cast<size_t>(activeFeats) * 2 + 6);
        for (const auto& vals : featAngles) {
            double mean = (vals[0] + vals[1] + vals[2] + vals[3]) * 0.25;
            double minV = std::min({vals[0], vals[1], vals[2], vals[3]});
            double maxV = std::max({vals[0], vals[1], vals[2], vals[3]});
            out.push_back(mean);
            out.push_back(maxV - minV);
        }

        // Doplnění lokálních spektrálních (barevných) rysů v okně
        if (cfg_.includeColorStats) {
            int count = (x1 - x0) * (y1 - y0);
            for (int c = 0; c < 3; ++c) {
                double sum = 0.0, sqSum = 0.0;
                for (int y = y0; y < y1; ++y) {
                    for (int x = x0; x < x1; ++x) {
                        double v = channels[static_cast<size_t>(y) * W + x][c];
                        sum += v;
                        sqSum += v * v;
                    }
                }
                double cMean = sum / std::max(1, count);
                double cStd = std::sqrt(std::max(0.0, (sqSum / std::max(1, count)) - cMean * cMean));
                out.push_back(cMean);
                out.push_back(cStd);
            }
        }
        return out;
    }

    static void standardizeFeatures(std::vector<std::vector<double>>& X) {
        if (X.empty() || X[0].empty()) return;
        const size_t N = X.size();
        const size_t D = X[0].size();

        for (size_t d = 0; d < D; ++d) {
            double mean = 0.0;
            for (size_t i = 0; i < N; ++i) mean += X[i][d];
            mean /= static_cast<double>(N);

            double var = 0.0;
            for (size_t i = 0; i < N; ++i) {
                double diff = X[i][d] - mean;
                var += diff * diff;
            }
            double stdDev = std::sqrt(var / static_cast<double>(N));
            if (stdDev < 1e-12) stdDev = 1.0;

            for (size_t i = 0; i < N; ++i) {
                X[i][d] = (X[i][d] - mean) / stdDev;
            }
        }
    }
};

} // namespace texture_seg

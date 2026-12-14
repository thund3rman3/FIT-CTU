#pragma once

#include "Maths.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace texture_seg {

enum class ColorSpace { RGB, LAB, YCBCR };
enum class QuantizationType { UNIFORM, GLOBAL_EQUAL_PROB };

struct GlcmConfig {
    float spatialWeight = 0.35f; // Add feature weight for spatial coordinates
                                 // (x, y) (0.0 = disabled)

    int Ng = 64; // Number of gray levels: 8, 16, 32,64,128,256
    int windowSize =
        21;           // Size of the moving window (odd numbers: 17, 21, 25, 31)
    int stride = 2;   // Step of moving window for next feature extraction (1 =
                      // dense, 2 = half, 4 = quarter)
    int distance = 1; // Distance d in GLCM (1 or 2)
    int smoothRadius = 3; // Radius of majority filter (0 = off)
    ColorSpace colorSpace = ColorSpace::LAB; // RGB, LAB, or YCBCR
    QuantizationType quantType = QuantizationType::GLOBAL_EQUAL_PROB;

    // Haralicks features (each adds mean + range across 4 directions)
    bool useF1_ASM = true;         // Homogeneity / energy
    bool useF2_Contrast = true;    // Local contrast
    bool useF3_Correlation = true; // Linear structures / directionality
    bool useF4_Variance = false;   // Variance
    bool useF5_IDM = true;         // Local smoothness
    bool useF9_Entropy = true;     // Entropy / complexity
    bool includeColorStats = true; // Local mean and std of color channels
};

struct ImageFloatRGB {
    std::vector<std::array<float, 3>> data;
    int width = 0;
    int height = 0;
};

struct FeatureGrid {
    std::vector<std::vector<float>> features; // [gridW * gridH][D]
    int gridW = 0;
    int gridH = 0;
};

class GlcmFeatureExtractor {
  public:
    explicit GlcmFeatureExtractor(const GlcmConfig &cfg) : cfg_(cfg) {};

   FeatureGrid extract(ImageFloatRGB &img) const {
        const int W = img.width;
        const int H = img.height;
        const int stride = std::max(1, cfg_.stride);
        const int Ng = cfg_.Ng;

        convert_color_space(img);
        const std::vector<int> qLuma = quantize_luma(img);

        // Precompute squared differences and inverse squared differences for f2
        // and f5
        std::vector<float> diffSqLut(Ng);
        std::vector<float> invDiffSqLut(Ng);
        for (int d = 0; d < Ng; ++d) {
            const float d2 = static_cast<float>(d * d);
            diffSqLut[d] = d2;
            invDiffSqLut[d] = 1.0f / (1.0f + d2);
        }

        // Intergral images for local mean and std of color channels (if enabled)
        std::vector<double> intSum[3];
        std::vector<double> intSqSum[3];
        if (cfg_.includeColorStats) {
            build_integral_images(img, intSum, intSqSum);
        }

        FeatureGrid grid;
        grid.gridW = (W + stride - 1) / stride;
        grid.gridH = (H + stride - 1) / stride;
        grid.features.resize(static_cast<std::size_t>(grid.gridW) * grid.gridH);

#pragma omp parallel
        {
            // Buffer for GLCM probabilities and marginal probabilities
            std::vector<float> P(static_cast<std::size_t>(Ng) * Ng, 0.0f);
            std::vector<float> px(Ng, 0.0f);

#pragma omp for schedule(dynamic, 4)
            for (int gy = 0; gy < grid.gridH; ++gy) {
                const int cy = std::min(gy * stride + stride / 2, H - 1);
                for (int gx = 0; gx < grid.gridW; ++gx) {
                    const int cx = std::min(gx * stride + stride / 2, W - 1);
                    grid.features[static_cast<std::size_t>(gy) * grid.gridW +
                                  gx] =
                        extract_window(qLuma, W, H, cx, cy, diffSqLut,
                                       invDiffSqLut, intSum, intSqSum, P, px);
                }
            }
        }

        standardize(grid.features);
        append_spatial_coords(grid);
        return grid;
    }

   

  private:
    GlcmConfig cfg_;

    void convert_color_space(ImageFloatRGB &img) const {
        if (cfg_.colorSpace == ColorSpace::RGB)
            return;

        const int N = img.width * img.height;
#pragma omp parallel for schedule(static)
        for (int idx = 0; idx < N; ++idx) {
            auto &px = img.data[idx];
            const float r = px[0];
            const float g = px[1];
            const float b = px[2];

            if (cfg_.colorSpace == ColorSpace::YCBCR) {
                px[0] = 0.299f * r + 0.587f * g + 0.114f * b;
                px[1] = 128.0f - 0.168736f * r - 0.331264f * g + 0.500000f * b;
                px[2] = 128.0f + 0.500000f * r - 0.418688f * g - 0.081312f * b;
            } else {
                float L = 0.0f, a = 0.0f, b_ch = 0.0f;
                rgb_to_lab_pixel(r, g, b, L, a, b_ch);
                px[0] = L * 2.55f;
                px[1] = a + 128.0f;
                px[2] = b_ch + 128.0f;
            }
        }
    }

    static void build_integral_images(const ImageFloatRGB &img,
                                      std::vector<double> intSum[3],
                                      std::vector<double> intSqSum[3]) {
        const int W = img.width;
        const int H = img.height;
        const int stride = W + 1;
        const std::size_t sz = static_cast<std::size_t>(stride) * (H + 1);

        for (int c = 0; c < 3; ++c) {
            intSum[c].assign(sz, 0.0);
            intSqSum[c].assign(sz, 0.0);
        }

        for (int y = 0; y < H; ++y) {
            double rowSum[3] = {0.0, 0.0, 0.0};
            double rowSq[3] = {0.0, 0.0, 0.0};
            for (int x = 0; x < W; ++x) {
                const auto &px = img.data[y * W + x];
                const int cur = (y + 1) * stride + (x + 1);
                const int prevRow = y * stride + (x + 1);
                for (int c = 0; c < 3; ++c) {
                    const double v = px[c];
                    rowSum[c] += v;
                    rowSq[c] += v * v;
                    intSum[c][cur] = intSum[c][prevRow] + rowSum[c];
                    intSqSum[c][cur] = intSqSum[c][prevRow] + rowSq[c];
                }
            }
        }
    }

    std::vector<int> quantize_luma(const ImageFloatRGB &img) const {
        const int N = img.width * img.height;
        const int Ng = cfg_.Ng;
        const float scaleUniform = static_cast<float>(Ng) / 256.0f;
        std::vector<int> q(N, 0);

        if (cfg_.quantType == QuantizationType::UNIFORM) {
#pragma omp parallel for schedule(static)
            for (int i = 0; i < N; ++i) {
                const auto &px = img.data[i];
                const float luma =
                    (cfg_.colorSpace == ColorSpace::RGB)
                        ? (0.299f * px[0] + 0.587f * px[1] + 0.114f * px[2])
                        : px[0];
                const int v = static_cast<int>(std::floor(luma * scaleUniform));
                q[i] = std::clamp(v, 0, Ng - 1);
            }
            return q;
        }

        std::array<int, 256> hist{};
        std::vector<uint8_t> bins(N, 0);
        for (int i = 0; i < N; ++i) {
            const auto &px = img.data[i];
            const float luma =
                (cfg_.colorSpace == ColorSpace::RGB)
                    ? (0.299f * px[0] + 0.587f * px[1] + 0.114f * px[2])
                    : px[0];
            const int b =
                std::clamp(static_cast<int>(std::lround(luma)), 0, 255);
            bins[i] = static_cast<uint8_t>(b);
            hist[b]++;
        }

        std::array<int, 256> lut{};
        int cumSum = 0;
        const float invN_Ng = static_cast<float>(Ng) / static_cast<float>(N);
        for (int b = 0; b < 256; ++b) {
            cumSum += hist[b];
            const int level = static_cast<int>(
                std::floor(static_cast<float>(cumSum) * invN_Ng));
            lut[b] = std::clamp(level, 0, Ng - 1);
        }

#pragma omp parallel for schedule(static)
        for (int i = 0; i < N; ++i) {
            q[i] = lut[bins[i]];
        }
        return q;
    }

    // Computes GLCM feature vector for a window centered at (cx, cy)
    std::vector<float> extract_window(const std::vector<int> &qImg, int W,
                                      int H, int cx, int cy,
                                      const std::vector<float> &diffSqLut,
                                      const std::vector<float> &invDiffSqLut,
                                      const std::vector<double> intSum[3],
                                      const std::vector<double> intSqSum[3],
                                      std::vector<float> &P,
                                      std::vector<float> &px) const {
        // Define window boundaries
        const int half = cfg_.windowSize / 2;
        const int x0 = std::max(0, cx - half);
        const int y0 = std::max(0, cy - half);
        const int x1 = std::min(W, cx + half + 1);
        const int y1 = std::min(H, cy + half + 1);

        const int Ng = cfg_.Ng;
        const int d = cfg_.distance;
        constexpr int DIRECTIONS_CNT = 4; // right, up-right, up, up-left
        const int directions[DIRECTIONS_CNT][2] = {
            {d, 0}, {d, -d}, {0, -d}, {-d, -d}};

        // Feature values for 4 angles (0, 45, 90, 135 degrees)
        std::array<std::array<float, DIRECTIONS_CNT>, 6> featAngles{};

        for (int angle = 0; angle < DIRECTIONS_CNT; ++angle) {
            std::memset(P.data(), 0,
                        static_cast<std::size_t>(Ng) * Ng * sizeof(float));
            int pairs = 0;
            const int dx = directions[angle][0];
            const int dy = directions[angle][1];

            const int ys = std::max(y0, y0 - dy);
            const int ye = std::min(y1, y1 - dy);
            const int xs = std::max(x0, x0 - dx);
            const int xe = std::min(x1, x1 - dx);

            for (int y = ys; y < ye; ++y) {
                const int *rowCur = &qImg[y * W];
                const int *rowNbr = &qImg[(y + dy) * W + dx];
                for (int x = xs; x < xe; ++x) {
                    const int i = rowCur[x];
                    const int j = rowNbr[x];
                    P[i * Ng + j] += 1.0f;
                    pairs++;
                }
            }

            if (pairs == 0)
                continue;

            // Normalization of GLCM and computation of marginal probabilities
            // Compute marginal probabilities px[i] = sum_j P[i][j]
            const float invTwoPairs = 0.5f / static_cast<float>(pairs);
            std::memset(px.data(), 0,
                        static_cast<std::size_t>(Ng) * sizeof(float));

            for (int i = 0; i < Ng; ++i) {
                const float diag =
                    (P[i * Ng + i] + P[i * Ng + i]) * invTwoPairs;
                P[i * Ng + i] = diag;
                px[i] += diag;
                for (int j = i + 1; j < Ng; ++j) {
                    const float pSym =
                        (P[i * Ng + j] + P[j * Ng + i]) * invTwoPairs;
                    P[i * Ng + j] = pSym;
                    px[i] += pSym;
                    px[j] += pSym;
                }
            }

            float mu = 0.0f;
            for (int i = 0; i < Ng; ++i)
                mu += static_cast<float>(i) * px[i];

            float var = 0.0f;
            for (int i = 0; i < Ng; ++i) {
                const float dm = static_cast<float>(i) - mu;
                var += dm * dm * px[i];
            }

            // Pass through half of the GLCM matrix (diagonal and upper
            // triangle) to compute features
            float f1_asm = 0.0f, f2_con = 0.0f, f3_num = 0.0f, f4_var = 0.0f,
                  f5_idm = 0.0f, f9_ent = 0.0f;

            // Compute Haralick features
            for (int i = 0; i < Ng; ++i) {
                const float im = static_cast<float>(i) - mu;
                const float im2 = im * im;

                // Diagonal element (i == j, diff == 0)
                const float pDiag = P[i * Ng + i];
                if (pDiag > 0.0f) {
                    f1_asm += pDiag * pDiag;
                    f3_num += im2 * pDiag;
                    f4_var += im2 * pDiag;
                    f5_idm += pDiag; // 1 / (1 + 0) == 1
                    if (cfg_.useF9_Entropy)
                        f9_ent -= pDiag * std::log(pDiag);
                }

                // Off-diagonal elements (j > i, counted 2x due to symmetry)
                for (int j = i + 1; j < Ng; ++j) {
                    const float p = P[i * Ng + j];
                    if (p <= 0.0f)
                        continue;
                    const float twoP = 2.0f * p;
                    const int dIdx = j - i;
                    const float jm = static_cast<float>(j) - mu;

                    f1_asm += 2.0f * p * p;
                    f2_con += diffSqLut[dIdx] * twoP;
                    f3_num += im * jm * twoP;
                    if (cfg_.useF4_Variance)
                        f4_var += (im2 + jm * jm) * p;
                    f5_idm += invDiffSqLut[dIdx] * twoP;
                    if (cfg_.useF9_Entropy)
                        f9_ent -= twoP * std::log(p);
                }
            }

            const float f3_cor = (var > 1e-12f) ? (f3_num / var) : 1.0f;

            int featureIdx = 0;
            if (cfg_.useF1_ASM)
                featAngles[featureIdx++][angle] = f1_asm;
            if (cfg_.useF2_Contrast)
                featAngles[featureIdx++][angle] = f2_con;
            if (cfg_.useF3_Correlation)
                featAngles[featureIdx++][angle] = f3_cor;
            if (cfg_.useF4_Variance)
                featAngles[featureIdx++][angle] = f4_var;
            if (cfg_.useF5_IDM)
                featAngles[featureIdx++][angle] = f5_idm;
            if (cfg_.useF9_Entropy)
                featAngles[featureIdx++][angle] = f9_ent;
        }

        const int activeFeatsCnt =
            (cfg_.useF1_ASM ? 1 : 0) + (cfg_.useF2_Contrast ? 1 : 0) +
            (cfg_.useF3_Correlation ? 1 : 0) + (cfg_.useF4_Variance ? 1 : 0) +
            (cfg_.useF5_IDM ? 1 : 0) + (cfg_.useF9_Entropy ? 1 : 0);

        std::vector<float> out; // feature vector for this window
        out.reserve(activeFeatsCnt * 2 + 8);
        // Compute mean and variance of the marginal distribution
        for (int f = 0; f < activeFeatsCnt; ++f) {
            const auto &vals = featAngles[f];
            const float meanOneFeatureFromAngles =
                (vals[0] + vals[1] + vals[2] + vals[3]) * 0.25f;
            const float minV = std::min({vals[0], vals[1], vals[2], vals[3]});
            const float maxV = std::max({vals[0], vals[1], vals[2], vals[3]});
            out.push_back(meanOneFeatureFromAngles);
            out.push_back(maxV - minV);
        }

        // O(1) local color statistics using integral images
        if (cfg_.includeColorStats) {
            const int count = std::max(1, (x1 - x0) * (y1 - y0));
            const double invCount = 1.0 / static_cast<double>(count);
            const int iStride = W + 1;
            const int idxA = y0 * iStride + x0;
            const int idxB = y0 * iStride + x1;
            const int idxC = y1 * iStride + x0;
            const int idxD = y1 * iStride + x1;

            for (int c = 0; c < 3; ++c) {
                const double sumImageChannel =
                    intSum[c][idxD] - intSum[c][idxB] - intSum[c][idxC] +
                    intSum[c][idxA];
                const double sq = intSqSum[c][idxD] - intSqSum[c][idxB] -
                                  intSqSum[c][idxC] + intSqSum[c][idxA];
                const double meanImageChannel = sumImageChannel * invCount;
                const double stdDevImageChannel = std::max(
                    0.0, sq * invCount - meanImageChannel * meanImageChannel);
                out.push_back(static_cast<float>(meanImageChannel));
                out.push_back(
                    static_cast<float>(std::sqrt(stdDevImageChannel)));
            }
        }
        return out;
    }

    static void standardize(std::vector<std::vector<float>> &featureVector) {
        if (featureVector.empty() || featureVector[0].empty())
            return;
        const std::size_t GRID_SIZE = featureVector.size();
        const std::size_t FEATURE_DIMS = featureVector[0].size();
        const float invN = 1.0f / static_cast<float>(GRID_SIZE);

        for (std::size_t featureDim = 0; featureDim < FEATURE_DIMS;
             ++featureDim) {
            // Compute mean and variance for this feature dimension
            float mean = 0.0f;
            for (std::size_t i = 0; i < GRID_SIZE; ++i)
                mean += featureVector[i][featureDim];
            mean *= invN;

            float var = 0.0f;
            for (std::size_t i = 0; i < GRID_SIZE; ++i) {
                const float diff = featureVector[i][featureDim] - mean;
                var += diff * diff;
            }

            float stdDev = std::sqrt(var * invN);
            const float invStd = (stdDev < 1e-12f) ? 1.0f : (1.0f / stdDev);

            // Apply standardization on feature: (value - mean) / stdDev
            for (std::size_t i = 0; i < GRID_SIZE; ++i)
                featureVector[i][featureDim] =
                    (featureVector[i][featureDim] - mean) * invStd;
        }
    }

    /*adds the normalized coordinates (nx, ny) multiplied by spatialWeight
     to each feature vector on the grid, so that K-means
     takes into account not only texture and color similarity,
     but also the spatial proximity of the points.*/
    void append_spatial_coords(FeatureGrid &grid) const {
        if (cfg_.spatialWeight <= 0.0f)
            return;
        const float invH =
            1.0f / static_cast<float>(std::max(1, grid.gridH - 1));
        const float invW =
            1.0f / static_cast<float>(std::max(1, grid.gridW - 1));
#pragma omp parallel for schedule(static)
        for (int gy = 0; gy < grid.gridH; ++gy) {
            const float ny = (static_cast<float>(gy) * invH - 0.5f) * 2.0f *
                             cfg_.spatialWeight;
            for (int gx = 0; gx < grid.gridW; ++gx) {
                const float nx = (static_cast<float>(gx) * invW - 0.5f) * 2.0f *
                                 cfg_.spatialWeight;
                auto &vec = grid.features[gy * grid.gridW + gx];
                vec.push_back(nx);
                vec.push_back(ny);
            }
        }
    }
};

} // namespace texture_seg

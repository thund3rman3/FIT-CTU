#pragma once

#include "Maths.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace texture_seg {

enum class ColorSpace { RGB, LAB, YCBCR };
enum class QuantizationType { UNIFORM, GLOBAL_EQUAL_PROB };

struct GlcmConfig {
    float spatialWeight = 0.75f; // Add feature weight for spatial coordinates
                                // (x, y) (0.0 = disabled)

    int Ng = 64;         // Number of gray levels: 8, 16, 32,64,128,256
    int windowSize = 21; // Size of the moving window
    // WS -> (odd numbers: 5,9,13,17, 21, 25,
    // 31,35,39,43,47,51,55,59,63,67,71,75,79,83,87,91,95)
    int stride = 2;   // Step of moving window for next feature extraction (1 =
                      // dense, 2 = half, 4 = quarter)
    int distance = 1; // Distance d in GLCM (1 or 2)
    int smoothRadius = 3; // Radius of majority filter (0 = off)
    int illum_radius = static_cast<int>(
        windowSize *
        1.5f); // Radius for local illumination normalization (0 = off)
    ColorSpace colorSpace = ColorSpace::LAB; // RGB, LAB, or YCBCR
    QuantizationType quantType =
        QuantizationType::GLOBAL_EQUAL_PROB; // UNIFORM or GLOBAL_EQUAL_PROB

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
    // [height][width][3] v float (po převodu barevného prostoru)
    std::vector<std::vector<std::array<float, 3>>> data;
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

        convert_color_space(img);
        if (cfg_.illum_radius > 0)
            normalize_illumination_log(img, cfg_.illum_radius);
        // normalize_illumination(img, cfg_.illum_radius);

        const std::vector<int> qLuma = quantize_luma(img);

        FeatureGrid grid;
        grid.gridW = (W + stride - 1) / stride;
        grid.gridH = (H + stride - 1) / stride;
        grid.features.resize(grid.gridW *
                             grid.gridH); // grid of feature vectors

#pragma omp parallel for schedule(dynamic, 4)
        for (int gy = 0; gy < grid.gridH; ++gy) {
            const int cy = std::min(gy * stride + stride / 2, H - 1);
            for (int gx = 0; gx < grid.gridW; ++gx) {
                const int cx = std::min(gx * stride + stride / 2, W - 1);
                grid.features[gy * grid.gridW + gx] =
                    extract_window(qLuma, img, cx, cy);
            }
        }

        standardize(grid.features);
        append_spatial_coords(grid);
        return grid;
    }

  private:
    GlcmConfig cfg_;

    void convert_color_space(ImageFloatRGB &img) const {
#pragma omp parallel for schedule(static)
        for (int y = 0; y < img.height; ++y) {
            for (int x = 0; x < img.width; ++x) {
                auto &px = img.data[y][x];
                const float r = px[0];
                const float g = px[1];
                const float b = px[2];

                if (cfg_.colorSpace == ColorSpace::RGB) {
                    continue; // Already in RGB
                } else if (cfg_.colorSpace == ColorSpace::YCBCR) {
                    const float Y = 0.299f * r + 0.587f * g + 0.114f * b;
                    const float Cb =
                        128.0f - 0.168736f * r - 0.331264f * g + 0.500000f * b;
                    const float Cr =
                        128.0f + 0.500000f * r - 0.418688f * g - 0.081312f * b;
                    px = {Y, Cb, Cr};
                } else if (cfg_.colorSpace == ColorSpace::LAB) {
                    float L = 0.0f, a = 0.0f, b_ch = 0.0f;
                    rgb_to_lab_pixel(static_cast<float>(r),
                                     static_cast<float>(g),
                                     static_cast<float>(b), L, a, b_ch);
                    px = {L * 2.55f, a + 128.0f, b_ch + 128.0f};
                }
            }
        }
    }

    // Changes the illumination of the image to have a local mean of 128 in a
    // window of given radius.
    void normalize_illumination_log(ImageFloatRGB &img, int radius) const {
        const int W = img.width;
        const int H = img.height;
        std::vector<float> logL(W * H, 0.0f);

        // 1. Ln(L + 1) for each pixel (to avoid log(0))
#pragma omp parallel for schedule(static)
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                const auto &px = img.data[y][x];
                const float luma =
                    (cfg_.colorSpace == ColorSpace::RGB)
                        ? (0.299f * px[0] + 0.587f * px[1] + 0.114f * px[2])
                        : px[0];
                logL[y * W + x] = std::log(std::max(0.0f, luma) + 1.0f);
            }
        }

        // 2. Subtract local mean of ln(L + 1) from each pixel and scale to [0,
        // 255]
#pragma omp parallel for schedule(static)
        for (int y = 0; y < H; ++y) {
            const int y0 = std::max(0, y - radius);
            const int y1 = std::min(H - 1, y + radius);
            for (int x = 0; x < W; ++x) {
                const int x0 = std::max(0, x - radius);
                const int x1 = std::min(W - 1, x + radius);

                float sum = 0.0f;
                int cnt = 0;
                for (int ny = y0; ny <= y1; ny += 2) {
                    for (int nx = x0; nx <= x1; nx += 2) {
                        sum += logL[ny * W + nx];
                        cnt++;
                    }
                }

                const float localMean = sum / std::max(1, cnt);
                const float diff = logL[y * W + x] - localMean;
                const float normLuma =
                    std::clamp(128.0f + diff * 128.0f, 0.0f, 255.0f);

                if (cfg_.colorSpace == ColorSpace::RGB) {
                    // Remap RGB channels to maintain the same luma after
                    // normalization
                    const auto &px = img.data[y][x];
                    const float oldLuma =
                        0.299f * px[0] + 0.587f * px[1] + 0.114f * px[2];
                    const float scale =
                        (oldLuma > 1e-3f) ? (normLuma / oldLuma) : 1.0f;
                    img.data[y][x] = {std::clamp(px[0] * scale, 0.0f, 255.0f),
                                      std::clamp(px[1] * scale, 0.0f, 255.0f),
                                      std::clamp(px[2] * scale, 0.0f, 255.0f)};
                } else {
                    // For LAB or YCBCR, just set the first channel (luma) to
                    // the normalized value
                    img.data[y][x][0] = normLuma;
                }
            }
        }
    }

    static void normalize_illumination(ImageFloatRGB &img, int radius = 16) {
        const int W = img.width;
        const int H = img.height;
        std::vector<float> origL(W * H);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                origL[y * W + x] = img.data[y][x][0];

#pragma omp parallel for schedule(static)
        for (int y = 0; y < H; ++y) {
            const int y0 = std::max(0, y - radius);
            const int y1 = std::min(H - 1, y + radius);
            for (int x = 0; x < W; ++x) {
                const int x0 = std::max(0, x - radius);
                const int x1 = std::min(W - 1, x + radius);
                float sum = 0.0f;
                int cnt = 0;
                for (int ny = y0; ny <= y1; ny += 2) {
                    for (int nx = x0; nx <= x1; nx += 2) {
                        sum += origL[ny * W + nx];
                        cnt++;
                    }
                }
                const float localMean = sum / std::max(1, cnt);
                img.data[y][x][0] = std::clamp(
                    origL[y * W + x] - localMean + 128.0f, 0.0f, 255.0f);
            }
        }
    }

    std::vector<int> quantize_luma(const ImageFloatRGB &img) const {
        int W = img.width;
        int H = img.height;
        const int N = W * H;
        const float scaleUniform = static_cast<float>(cfg_.Ng) / 256.0f;
        std::vector<int> q(N, 0);

        if (cfg_.quantType == QuantizationType::UNIFORM) {
#pragma omp parallel for schedule(static)
            for (int y = 0; y < H; ++y) {
                for (int x = 0; x < W; ++x) {
                    if (cfg_.colorSpace == ColorSpace::RGB) {
                        float luma = 0.299f * img.data[y][x][0] +
                                     0.587f * img.data[y][x][1] +
                                     0.114f * img.data[y][x][2];
                        q[y * W + x] =
                            static_cast<int>(std::floor(luma * scaleUniform));
                    } else {
                        const int v = static_cast<int>(
                            std::floor(img.data[y][x][0] * scaleUniform));
                        q[y * W + x] = std::clamp(v, 0, cfg_.Ng - 1);
                    }
                }
            }
            return q;
        }

        std::array<int, 256> hist{};
        std::vector<int> bins(N, 0);
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                const int idx = y * W + x;
                int b = 0;
                const float luma = (cfg_.colorSpace == ColorSpace::RGB)
                                       ? (0.299f * img.data[y][x][0] +
                                          0.587f * img.data[y][x][1] +
                                          0.114f * img.data[y][x][2])
                                       : img.data[y][x][0];
                b = std::clamp(static_cast<int>(std::round(luma)), 0, 255);
                bins[idx] = b;
                hist[b]++;
            }
        }

        std::array<int, 256> lut{};
        int cumSum = 0;
        const float invN_Ng =
            static_cast<float>(cfg_.Ng) / static_cast<float>(N);
        for (int b = 0; b < 256; ++b) {
            cumSum += hist[b];
            const int level = static_cast<int>(
                std::floor(static_cast<float>(cumSum) * invN_Ng));
            lut[b] = std::clamp(level, 0, cfg_.Ng - 1);
        }
#pragma omp parallel for schedule(static)
        for (int i = 0; i < N; ++i) {
            q[i] = lut[bins[i]];
        }
        return q;
    }

    // Computes GLCM feature vector for a window centered at (cx, cy)
    std::vector<float> extract_window(const std::vector<int> &qImg,
                                      const ImageFloatRGB &img, int cx,
                                      int cy) const {
        // Define window boundaries
        int W = img.width;
        int H = img.height;
        const int half = cfg_.windowSize / 2;
        const int x0 = std::max(0, cx - half);
        const int y0 = std::max(0, cy - half);
        const int x1 = std::min(W, cx + half + 1);
        const int y1 = std::min(H, cy + half + 1);

        const int Ng = cfg_.Ng;
        const int d = cfg_.distance;
        const int DIRECTIONS_CNT = 4; // right, up-right, up, up-left
        const int directions[DIRECTIONS_CNT][2] = {
            {d, 0}, {d, -d}, {0, -d}, {-d, -d}}; // right, up-right, up, up-left

        const int activeFeatsCnt =
            (cfg_.useF1_ASM ? 1 : 0) + (cfg_.useF2_Contrast ? 1 : 0) +
            (cfg_.useF3_Correlation ? 1 : 0) + (cfg_.useF4_Variance ? 1 : 0) +
            (cfg_.useF5_IDM ? 1 : 0) + (cfg_.useF9_Entropy ? 1 : 0);

        // Feature values for 4 angles (0, 45, 90, 135 degrees)
        std::vector<std::array<float, DIRECTIONS_CNT>> featAngles(
            activeFeatsCnt);
        std::vector<float> P(Ng * Ng, 0.0f); // GLCM + normalize
        std::vector<float> px(Ng, 0.0f); // Marginal probabilities for row sums

        for (int angle = 0; angle < DIRECTIONS_CNT; ++angle) {
            std::fill(P.begin(), P.end(), 0.0f);
            int R = 0;
            const int dx = directions[angle][0], dy = directions[angle][1];

            // Compute GLCM and R for this direction
            for (int y = y0; y < y1; ++y) {
                const int ny = y + dy;
                if (ny < y0 || ny >= y1)
                    continue;
                for (int x = x0; x < x1; ++x) {
                    const int nx = x + dx;
                    if (nx < x0 || nx >= x1)
                        continue;
                    const int i = qImg[y * W + x];
                    const int j = qImg[ny * W + nx];
                    P[i * Ng + j] += 1.0f;
                    P[j * Ng + i] += 1.0f;
                    R += 2;
                }
            }

            if (R > 0) {
                for (float &val : P) // Normalize GLCM
                    val /= static_cast<float>(R);
            }

            // Compute marginal probabilities px[i] = sum_j P[i][j]
            std::fill(px.begin(), px.end(), 0.0f);
            for (int i = 0; i < Ng; ++i)
                for (int j = 0; j < Ng; ++j)
                    px[i] += P[i * Ng + j];
            // Compute mean and variance of the marginal distribution
            float mu = 0.0f;
            float var = 0.0f;
            for (int i = 0; i < Ng; ++i)
                mu += i * px[i];
            for (int i = 0; i < Ng; ++i)
                var += (i - mu) * (i - mu) * px[i];

            // Compute Haralick features
            float f1_asm = 0.0f, f2_con = 0.0f, f3_num = 0.0f, f4_var = 0.0f,
                  f5_idm = 0.0f, f9_ent = 0.0f;
            for (int i = 0; i < Ng; ++i) {
                for (int j = 0; j < Ng; ++j) {
                    const float p = P[i * Ng + j];
                    if (p <= 0.0f)
                        continue;
                    const float diff = static_cast<float>(i - j);
                    f1_asm += p * p;
                    f2_con += (diff * diff) * p;
                    f3_num += (i - mu) * (j - mu) * p;
                    f4_var += (i - mu) * (i - mu) * p;
                    f5_idm += p / (1.0f + diff * diff);
                    f9_ent -= p * std::log(p);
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

        std::vector<float> out; // feature vector for this window
        out.reserve(activeFeatsCnt * 2 + 6);
        for (const auto &vals : featAngles) {
            float meanOneFeatureFromAngles = 0.0f;
            for (int angle = 0; angle < DIRECTIONS_CNT; ++angle)
                meanOneFeatureFromAngles += vals[angle];
            meanOneFeatureFromAngles /= static_cast<float>(DIRECTIONS_CNT);

            const float minV = *std::min_element(vals.begin(), vals.end());
            const float maxV = *std::max_element(vals.begin(), vals.end());
            out.push_back(meanOneFeatureFromAngles);
            out.push_back(maxV - minV); // range
        }

        if (cfg_.includeColorStats) {
            const int count = (x1 - x0) * (y1 - y0);
            // Get rid of luminance channel if color space is not RGB
            int c = cfg_.colorSpace == ColorSpace::RGB ? 0 : 1;
            for (; c < 3; ++c) {
                float sumImageChannel = 0.0f, sqSumImageChannel = 0.0f;
                for (int y = y0; y < y1; ++y) {
                    for (int x = x0; x < x1; ++x) {
                        const float v = img.data[y][x][c];
                        sumImageChannel += v;
                        sqSumImageChannel += v * v;
                    }
                }
                const float meanImageChannel =
                    sumImageChannel / std::max(1, count);
                const float stdDevImageChannel = std::sqrt(
                    std::max(0.0f, (sqSumImageChannel / std::max(1, count)) -
                                       meanImageChannel * meanImageChannel));
                out.push_back(meanImageChannel);
                out.push_back(stdDevImageChannel);
            }
        }
        return out;
    }

    static void standardize(std::vector<std::vector<float>> &featureVector) {
        if (featureVector.empty() || featureVector[0].empty())
            return;
        const std::size_t GRID_SIZE = featureVector.size();
        const std::size_t FEATURE_DIMS = featureVector[0].size();

        for (std::size_t featureDim = 0; featureDim < FEATURE_DIMS;
             ++featureDim) {
            // Compute mean and variance for this feature dimension
            float mean = 0.0;
            float var = 0.0;
            for (std::size_t i = 0; i < GRID_SIZE; ++i)
                mean += featureVector[i][featureDim];
            mean /= static_cast<float>(GRID_SIZE);

            for (std::size_t i = 0; i < GRID_SIZE; ++i) {
                const float diff = featureVector[i][featureDim] - mean;
                var += diff * diff;
            }

            float stdDev = std::sqrt(var / static_cast<float>(GRID_SIZE));
            if (stdDev < 1e-12)
                stdDev = 1.0;
            // Apply standardization on feature: (value - mean) / stdDev
            for (std::size_t i = 0; i < GRID_SIZE; ++i)
                featureVector[i][featureDim] =
                    (featureVector[i][featureDim] - mean) / stdDev;
        }
    }

    /*adds the normalized coordinates (nx, ny) multiplied by spatialWeight
     to each feature vector on the grid, so that K-means
     takes into account not only texture and color similarity,
     but also the spatial proximity of the points.*/
    void append_spatial_coords(FeatureGrid &grid) const {
        if (cfg_.spatialWeight <= 0.0)
            return;
#pragma omp parallel for schedule(dynamic, 4)
        for (int gy = 0; gy < grid.gridH; ++gy) {
            const float ny =
                (static_cast<float>(gy) / std::max(1, grid.gridH - 1) - 0.5f) *
                2.0f * cfg_.spatialWeight;
            for (int gx = 0; gx < grid.gridW; ++gx) {
                const float nx =
                    (static_cast<float>(gx) / std::max(1, grid.gridW - 1) -
                     0.5f) *
                    2.0f * cfg_.spatialWeight;
                auto &vec = grid.features[gy * grid.gridW + gx];
                vec.push_back(nx);
                vec.push_back(ny);
            }
        }
    }
};

} // namespace texture_seg

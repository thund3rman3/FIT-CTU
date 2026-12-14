#pragma once

#include "DyXML_wrapper.h"
#include "GlcmFeatures.hpp"
#include "Pres2.h"
#include "PresInfo.h"
#include "RuntimeLog.h"
#include "Segmenter.h"
#include "TBAlloc.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

class MySegmenter : public Segmenter {
  public:
    MySegmenter() = default;

    int features(DyXML_wrapper &par) override {
        if (nr <= 0 || nc <= 0 || nimg < 3 || !img) {
            segmenter_logging::error("ERROR: MySegmenter::features: RGB image "
                                     "(3 channels) is required.\n");
            return -1;
        }

        texture_seg::GlcmConfig run_cfg = cfg_;
        float neigh = 0.0f;
        par.get_val_opt(neigh, "neigh", 0.0f);
        if (neigh != 0.0f)
            run_cfg.spatialWeight = 0.0;

        texture_seg::ImageFloatRGB rgb = build_rgb_image();
        const texture_seg::FeatureGrid grid =
            texture_seg::GlcmFeatureExtractor(run_cfg).extract(rgb);
        if (grid.features.empty() || grid.features[0].empty()) {
            segmenter_logging::error("ERROR: MySegmenter::features: extracted "
                                     "feature vector is empty.\n");
            return -1;
        }

        if (store_features(grid, run_cfg.stride) !=
            0) // save to Segmenter::feat vector
            return -1;

        return save_optional_features(
            par); // save features to file if requested
    }

    int postprocessing(DyXML_wrapper &par) override {
        if (thematic_map(par) !=
            0) // save final segmentation to Segmenter::final vector
            return -1;

        apply_majority_smoothing();

        float min_area_f = 0.0f;
        int single = 0;
        par.select("postprocessing");
        par.get_val_opt(min_area_f, "min_area", 0.0f, "Minimum region area:");
        par.get_val_opt(single, "single", 0, "Distinct regions? (0/1)");
        par.back();

        return discard_small_regions(nr, nc, final, min_area_f, single);
    }

  private:
    texture_seg::GlcmConfig cfg_;

    static uint8_t to_u8(float v) {
        if (!std::isfinite(v))
            return 0;
        return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 255.0f)));
    }

    texture_seg::ImageFloatRGB build_rgb_image() const {
        texture_seg::ImageFloatRGB rgb_float;
        rgb_float.width = nc;
        rgb_float.height = nr;
        rgb_float.data.assign(nr, std::vector<std::array<float, 3>>(nc));

#pragma omp parallel for schedule(static)
        for (int r = 0; r < nr; ++r) {
            for (int c = 0; c < nc; ++c) {
                rgb_float.data[r][c] = {
                    static_cast<float>(to_u8(img[0][r][c])),
                    static_cast<float>(to_u8(img[1][r][c])),
                    static_cast<float>(to_u8(img[2][r][c]))};
            }
        }
        return rgb_float;
    }

    int store_features(const texture_seg::FeatureGrid &grid, int stride) {
        nfeat = static_cast<int>(grid.features[0].size());
        if (!vr_alloc(feat, 0, nfeat - 1, 0, nr - 1, 0, nc - 1))
            return -1;

#pragma omp parallel for schedule(static)
        for (int r = 0; r < nr; ++r) {
            const int gy = std::min(r / stride, grid.gridH - 1);
            for (int c = 0; c < nc; ++c) {
                const int gx = std::min(c / stride, grid.gridW - 1);
                const std::vector<float> &vec =
                    grid.features[gy * grid.gridW + gx];
                for (int f = 0; f < nfeat; ++f)
                    feat[f][r][c] = vec[f];
            }
        }
        return 0;
    }

    int save_optional_features(DyXML_wrapper &par) const {
        const char *filename = nullptr;
        int key = PRES_WRITE_KEY_PNG;
        par.get_str_opt(filename, "FeatFile", nullptr,
                        "Enter name of features:");
        par.get_val_opt(key, "FeatType", PRES_WRITE_KEY_PNG,
                        "Enter features format code:");
        if (!filename)
            return 0;

        int w = nc;
        int h = nr;
        int ncolour = nfeat - 1;
        int nlev = 255;
        return pres2(key, feat, &w, &h, &ncolour, &nlev, filename);
    }

    void apply_majority_smoothing() const {
        const int radius = cfg_.smoothRadius;
        if (radius <= 0 || nclust <= 0)
            return;

        const int K = nclust + 1;
        std::vector<int> src(nr * nc); // temporary copy of final segmentation
        for (int r = 0; r < nr; ++r)
            for (int c = 0; c < nc; ++c)
                src[r * nc + c] = final[r][c];

#pragma omp parallel
        {
            std::vector<int> counts(K, 0);
#pragma omp for schedule(static)
            // make window around each pixel
            for (int y = 0; y < nr; ++y) {
                const int y0 = std::max(0, y - radius);
                const int y1 = std::min(nr - 1, y + radius);

                for (int x = 0; x < nc; ++x) {
                    const int x0 = std::max(0, x - radius);
                    const int x1 = std::min(nc - 1, x + radius);
                    std::fill(counts.begin(), counts.end(), 0);
                    // find all labels in the window and count them
                    for (int ny = y0; ny <= y1; ++ny) {
                        for (int nx = x0; nx <= x1; ++nx) {
                            const int lbl = src[ny * nc + nx];
                            if (lbl >= 0 && lbl < K)
                                counts[lbl]++;
                        }
                    }
                    int bestLbl = src[y * nc + x];
                    int bestCnt = -1;
                    // find the most frequent label in the window
                    for (int k = 0; k < K; ++k) {
                        if (counts[k] > bestCnt) {
                            bestCnt = counts[k];
                            bestLbl = k;
                        }
                    }
                    final[y][x] = bestLbl;
                }
            }
        }
    }
};

/* CVUT 2023 - main file */
/* segmenter v1.6 */

#include "ConfigurationInput.h"
#include "DyXML_wrapper.h"
#include "GlcmSegmenter.hpp"
#include "Pres2.h"
#include "PresInfo.h"
#include "RuntimeLog.h"
#include "Segmenter.h"
#include "TBAlloc.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <vector>

// Experimentální nastavení GLCM segmentace (úpravy přímo zde bez zásahu do XML)
static texture_seg::SegmenterConfig make_glcm_config(int nimg, float xml_neigh) {
    texture_seg::SegmenterConfig cfg;
    cfg.Ng = 16;                  // Počet šedých úrovní: 8, 16, 32
    cfg.windowSize = 21;          // Velikost posuvného okna (liché: 17, 21, 25, 31)
    cfg.stride = 2;               // Krok okna (1 = max přesnost, 2-4 = rychlé)
    cfg.distance = 1;             // Vzdálenost d v GLCM (1 nebo 2)
    cfg.colorSpace = (nimg >= 3) ? texture_seg::ColorSpace::LAB
                                 : texture_seg::ColorSpace::RGB;
    cfg.quantType = texture_seg::QuantizationType::GLOBAL_EQUAL_PROB;

    cfg.useF1_ASM = true;         // Homogenita / energie
    cfg.useF2_Contrast = true;    // Lokální kontrast
    cfg.useF3_Correlation = true; // Směrová struktura
    cfg.useF4_Variance = false;   // Rozptyl
    cfg.useF5_IDM = true;         // Lokální hladkost
    cfg.useF9_Entropy = true;     // Entropie / složitost

    cfg.includeColorStats = true; // Průměr a std barevných kanálů v okně
    cfg.spatialWeight = (xml_neigh == 0.0f) ? 0.35 : 0.0; // Váha (x, y)
    cfg.smoothRadius = 3;         // Poloměr majority filtru (0 = vypnuto)
    return cfg;
}

// Derive your own segmenter class
class MySegmenter : public Segmenter {
  public:
    int features(DyXML_wrapper &par) override;
    int postprocessing(DyXML_wrapper &par) override;
};

int MySegmenter::features(DyXML_wrapper &par) {
    if (nr <= 0 || nc <= 0 || nimg <= 0 || !img) {
        segmenter_logging::error(
            "ERROR: MySegmenter::features: input image is not loaded.\n");
        return -1;
    }

    float neigh = 0.0f;
    par.get_val_opt(neigh, "neigh", 0.0f);
    const texture_seg::SegmenterConfig cfg = make_glcm_config(nimg, neigh);

    // Convert VR image [nimg][nr][nc] to row-major ImageRGB
    texture_seg::ImageRGB rgb;
    rgb.width = nc;
    rgb.height = nr;
    rgb.data.resize(static_cast<std::size_t>(nr) * nc * 3);

    auto to_u8 = [](float v) -> uint8_t {
        if (!std::isfinite(v))
            return 0;
        const long rounded = std::lround(std::clamp(v, 0.0f, 255.0f));
        return static_cast<uint8_t>(rounded);
    };

    for (int r = 0; r < nr; ++r) {
        for (int c = 0; c < nc; ++c) {
            const std::size_t dst =
                (static_cast<std::size_t>(r) * nc + c) * 3;
            if (nimg >= 3) {
                rgb.data[dst + 0] = to_u8(img[0][r][c]);
                rgb.data[dst + 1] = to_u8(img[1][r][c]);
                rgb.data[dst + 2] = to_u8(img[2][r][c]);
            } else {
                const uint8_t gray = to_u8(img[0][r][c]);
                rgb.data[dst + 0] = gray;
                rgb.data[dst + 1] = gray;
                rgb.data[dst + 2] = gray;
            }
        }
    }

    texture_seg::GlcmUnsupervisedSegmenter glcm(cfg);
    const texture_seg::FeatureGrid grid = glcm.extractFeatures(rgb);
    if (grid.features.empty() || grid.features[0].empty()) {
        segmenter_logging::error(
            "ERROR: MySegmenter::features: extracted feature vector is empty.\n");
        return -1;
    }

    nfeat = static_cast<int>(grid.features[0].size());
    if (!vr_alloc(feat, 0, nfeat - 1, 0, nr - 1, 0, nc - 1))
        return -1;

    for (int r = 0; r < nr; ++r) {
        const int gy = std::min(r / cfg.stride, grid.gridH - 1);
        for (int c = 0; c < nc; ++c) {
            const int gx = std::min(c / cfg.stride, grid.gridW - 1);
            const auto &vec =
                grid.features[static_cast<std::size_t>(gy) * grid.gridW + gx];
            for (int f = 0; f < nfeat; ++f)
                feat[f][r][c] = static_cast<float>(vec[static_cast<std::size_t>(f)]);
        }
    }

    const char *filename = nullptr;
    int key = PRES_WRITE_KEY_PNG;
    par.get_str_opt(filename, "FeatFile", nullptr, "Enter name of features:");
    par.get_val_opt(key, "FeatType", PRES_WRITE_KEY_PNG,
                    "Enter features format code:");
    if (filename) {
        int ncolour = nfeat - 1, nlev = 255;
        return pres2(key, feat, &nc, &nr, &ncolour, &nlev, filename);
    }

    return 0;
}

int MySegmenter::postprocessing(DyXML_wrapper &par) {
    if (thematic_map(par) != 0)
        return -1;

    const int smooth_radius = make_glcm_config(nimg, 0.0f).smoothRadius;
    float min_area_f = 0.0f;
    int single = 0;

    par.select("postprocessing");
    par.get_val_opt(min_area_f, "min_area", 0.0f, "Minimum region area:");
    par.get_val_opt(single, "single", 0, "Distinct regions? (0/1)");
    par.back();

    if (smooth_radius > 0 && nclust > 0) {
        std::vector<int> class_map(static_cast<std::size_t>(nr) * nc);
        for (int r = 0; r < nr; ++r)
            for (int c = 0; c < nc; ++c)
                class_map[static_cast<std::size_t>(r) * nc + c] = final[r][c];

        class_map = texture_seg::GlcmUnsupervisedSegmenter::majorityFilter(
            class_map, nc, nr, nclust + 1, smooth_radius);

        for (int r = 0; r < nr; ++r)
            for (int c = 0; c < nc; ++c)
                final[r][c] = class_map[static_cast<std::size_t>(r) * nc + c];
    }

    const int min_area = (min_area_f < 1.0f)
                             ? static_cast<int>(nr * nc * min_area_f)
                             : static_cast<int>(min_area_f);
    if (min_area > 0 || single != 0) {
        int **temp = nullptr;
        if (!vr_alloc(temp, 0, nr - 1, 0, nc - 1))
            return -1;
        distinct_regions(nr, nc, final, temp, min_area, single, 2, 1);
        vr_free(final, 0, nr - 1, 0, nc - 1);
        final = temp;
    }

    return 0;
}

// Main function - maintains processing loop and parameters
int main(int argc, char *argv[]) {
    segmenter_startup::ConsoleEncoding console_encoding;
    segmenter_logging::start();
    try {
        const auto log_path = std::filesystem::absolute("segmenter-run.log");
        segmenter_logging::info(
            "C++ segmenter\nStarted in: %s\n",
            segmenter_port::to_utf8(std::filesystem::current_path()).c_str());
        std::filesystem::path config;
        const auto selection =
            segmenter_startup::select_configuration(argc, argv, config);
        if (selection != segmenter_startup::Selection::selected)
            return selection == segmenter_startup::Selection::cancelled ? 0 : 1;

        // Dataset packages carry their own relative input and output paths.
        std::filesystem::current_path(config.parent_path());
        segmenter_logging::info(
            "\nParameters: %s\nData/output base directory: %s\nRuntime log: "
            "%s\n",
            segmenter_port::to_utf8(config).c_str(),
            segmenter_port::to_utf8(std::filesystem::current_path()).c_str(),
            segmenter_port::to_utf8(log_path).c_str());
        const auto started = std::chrono::steady_clock::now();

        const std::string config_name = config.filename().string();
        DyXML_wrapper par(config_name.c_str(),
                          "Segmenter"); // load the selected XML
        if (par.get_state() != IOPOK) {
            segmenter_logging::error("ERROR: parameter file could not be "
                                     "loaded. No images were processed.\n");
            return 1;
        }

        par.init_runs(); // initialize default parameters
        segmenter_logging::info("Configured runs: %d\n", par.get_nrun());
        int completed = 0;
        while (par.next_run()) { // main loop over all computation runs
            segmenter_logging::info("\nRun %d/%d (XML section run_!%d)\n",
                                    completed + 1, par.get_nrun(),
                                    par.get_run());
            MySegmenter seg; // instance of the overriden class
            if (seg.run(par) != 0) {
                segmenter_logging::error(
                    "ERROR: run failed. Successfully completed images: %d.\n",
                    completed);
                return 1;
            }
            ++completed;
        }
        if (completed == 0 || completed != par.get_nrun()) {
            segmenter_logging::error(
                "ERROR: completed %d of %d configured runs. Check the run "
                "sections in the XML.\n",
                completed, par.get_nrun());
            return 1;
        }
        const double seconds = std::chrono::duration<double>(
                                   std::chrono::steady_clock::now() - started)
                                   .count();
        segmenter_logging::info(
            "\nSUCCESS: processed and saved %d image(s) in %.2f s.\n",
            completed, seconds);
    } catch (const std::exception &error) {
        segmenter_logging::error("ERROR: %s\n", error.what());
        return 1;
    }
    return 0;
}
/* CVUT 2023 - segmenter implementation file */
/* segmenter v1.6 */

#include <algorithm>
#include <chrono>
#include <map>

#include "Global.h"
#include "KMeans.h"
#include "Pres2.h"
#include "RuntimeLog.h"
#include "Segmenter.h"
#include "TBAlloc.h"

////  Segmenter class definition  ////

// Constructor - initializes variables
Segmenter::Segmenter() {
    img = NULL;
    feat = NULL;
    probs = NULL;
    final = NULL;
    nr = 0;
    nc = 0;
    nimg = 0;
    nfeat = 0;
    nclust = 0;
}

// Destructor - frees memory
Segmenter::~Segmenter() {
    vr_free(img, 0, nimg - 1, 0, nr - 1, 0, nc - 1);
    vr_free(feat, 0, nfeat - 1, 0, nr - 1, 0, nc - 1);
    vr_free(probs, 0, nclust - 1, 0, nr - 1, 0, nc - 1);
    vr_free(final, 0, nr - 1, 0, nc - 1);
}

// Main method - calls appropriate functions
int Segmenter::run(DyXML_wrapper &par) {

    // load parameters
    if (par.get_val_req(nr, "nr", "Enter input images size (NR x NC):") != 0 ||
        par.get_val_req(nc, "nc") != 0 || nr <= 0 || nc <= 0) {
        segmenter_logging::error(
            "ERROR: valid positive image dimensions nr and nc are required.\n");
        return -1;
    }

    // execute sequence
    const auto step = [&](int number, const char *name,
                          int (Segmenter::*method)(DyXML_wrapper &)) {
        segmenter_logging::info("[%d/6] %s ...\n", number, name);
        const auto started = std::chrono::steady_clock::now();
        const int status = (this->*method)(par);
        const double seconds = std::chrono::duration<double>(
                                  std::chrono::steady_clock::now() - started)
                                  .count();
        if (status != 0)
            segmenter_logging::error("ERROR: %s failed (status %d).\n", name,
                                     status);
        else
            segmenter_logging::info("[%d/6] %s OK (%.2f s).\n", number, name,
                                    seconds);
        return status;
    };

    if (step(1, "Load input image", &Segmenter::load_img) != 0)
        return -1;
    if (step(2, "Compute features", &Segmenter::features) != 0)
        return -1;
    segmenter_logging::info("  Features per pixel: %d\n", nfeat);
    if (step(3, "Reduce feature space (optional PCA)",
             &Segmenter::reduce_space) != 0)
        return -1;
    if (step(4, "K-means clustering", &Segmenter::clustering) != 0)
        return -1;
    if (step(5, "Build segmentation and postprocess",
             &Segmenter::postprocessing) != 0)
        return -1;
    if (step(6, "Save results", &Segmenter::save_final) != 0)
        return -1;

    return 0;
}

// Loads input image
int Segmenter::load_img(DyXML_wrapper &par) {
    int key, ncolour, nlev;
    const char *filename;

    // load parameters
    if (par.get_str_req(filename, "ImgFile", "Enter name of image:") != 0)
        return -1;
    par.get_val_opt(key, "ImgType", PRES_READ_KEY_PNG,
                    "Enter image format code:");
    if (par.get_val_opt(nimg, "planes", 3, "Number of planes:") != 0 ||
        nimg <= 0)
        return -1;

    // allocate input image array
    if (!vr_alloc(img, 0, nimg - 1, 0, nr - 1, 0, nc - 1))
        return -1;

    // load input image
    ncolour = nimg - 1;
    nlev = 255;
    return pres2(key, img, &nc, &nr, &ncolour, &nlev, filename);
}

// Computes features from the input image
int Segmenter::features(DyXML_wrapper &par) {
    float sigma, ***temp = NULL;
    const char *filename;
    int d, key, rgb2lab;

    // load parameters
    par.select("features");
    par.get_val_opt(sigma, "sigma", 1.0f, "Sigma:");
    par.get_val_opt(d, "win", 3, "Window size:");
    par.get_val_opt(rgb2lab, "rgb2lab", 0, "Convert from RGB into Lab? (0/1)");
    par.back();

    if (rgb2lab) {
        if (nimg != 3) {
            segmenter_logging::error(
                "ERROR: rgb2lab requires planes=3 (got %d).\n", nimg);
            return -1;
        }
        // allocate temporary image array
        if (!vr_alloc(temp, 0, nimg - 1, 0, nr - 1, 0, nc - 1))
            return -1;
        // copy input to temporary
        for (int i = 0; i < nimg; i++)
            for (int r = 0; r < nr; r++)
                for (int c = 0; c < nc; c++)
                    temp[i][r][c] = img[i][r][c];
        // convert to Lab
        imgRGB2Lab(temp, nr, nc);
    }

    // feature vector size is the same as the number of planes of input image
    nfeat = nimg;
    // allocate input image array
    if (!vr_alloc(feat, 0, nfeat - 1, 0, nr - 1, 0, nc - 1)) {
        vr_free(temp, 0, nimg - 1, 0, nr - 1, 0, nc - 1);
        return -1;
    }

    // blur the features
    const int blur_status =
        gaussian_blur(sigma, d, nr, nc, nimg, (temp) ? temp : img, feat);

    // free temporary image array
    vr_free(temp, 0, nimg - 1, 0, nr - 1, 0, nc - 1);
    if (blur_status != 0)
        return -1;

    // load optional parameters
    par.get_str_opt(filename, "FeatFile", NULL, "Enter name of features:");
    par.get_val_opt(key, "FeatType", PRES_WRITE_KEY_PNG,
                    "Enter features format code:");
    // save features as image
    if (filename) {
        int ncolour = nfeat - 1, nlev = 255;
        return pres2(key, feat, &nc, &nr, &ncolour, &nlev, filename);
    }

    return 0;
}

// Calculates clusters in the feature space
int Segmenter::clustering(DyXML_wrapper &par) {
    int i, r, c, niter, norm, gpu;
    float neigh;

    // load parameters
    if (par.get_val_req(nclust, "clusters", "Enter number of clusters:") != 0 ||
        nclust <= 0)
        return -1;
    par.get_val_opt(niter, "iterations", 100,
                    "Enter maximum number of iterations:");
    par.get_val_opt(neigh, "neigh", 0.0f,
                    "Enter neighbourhood weight (0 .. w/o neighbourhood):");
    par.get_val_opt(norm, "norm", 0, "Normalize values? (0/1):");
    par.get_val_opt(gpu, "gpu", 1, "Use GPU (CUDA) if available? (0/1):");

    // allocate probability maps array and initialize
    if (!vr_alloc(probs, 0, nclust - 1, 0, nr - 1, 0, nc - 1))
        return -1;

    // instance of kmeans class
    KMeans kmeans(nclust, nr, nc, nfeat + ((neigh != 0) ? 2 : 0));
    kmeans.use_gpu = (gpu != 0);

    // copy features into the kmeans object
    for (r = 0; r < nr; r++)
        for (c = 0; c < nc; c++)
            for (i = 0; i < nfeat; i++)
                kmeans.arr[i][r][c] = feat[i][r][c];
    // optional spatial feature - image coordinates
    if (neigh != 0)
        for (r = 0; r < nr; r++)
            for (c = 0; c < nc; c++) {
                kmeans.arr[nfeat][r][c] =
                    neigh * r / (float)std::max(1, nr - 1);
                kmeans.arr[nfeat + 1][r][c] =
                    neigh * c / (float)std::max(1, nc - 1);
            }

    // run K-means
    segmenter_logging::info(
        "  Clusters: %d; feature dimensions: %d; maximum iterations: %d\n",
        nclust, nfeat + ((neigh != 0) ? 2 : 0), niter);
    if (kmeans.initialize(norm) != 0 || kmeans.compute(niter) != 0)
        return -1;

    // copy result into probability maps array
    for (r = 0; r < nr; r++)
        for (c = 0; c < nc; c++)
            probs[(kmeans.ind[r][c] < 0) ? 0 : kmeans.ind[r][c]][r][c] = 1;

    return 0;
}

// Reduce feature space by KL-transformation
int Segmenter::reduce_space(DyXML_wrapper &par) {
    const char *filename;
    float ***temp;
    int kl, key;

    // load parameters
    par.get_val_opt(kl, "kl_trans", 0,
                    "Feature vector size after KL trans. (0=no trans; <0 "
                    "reduce the size):");

    if (kl == 0) {
        segmenter_logging::info("  PCA disabled.\n");
        return 0;
    }
    if (kl < 0)
        kl += nfeat;
    if (kl <= 0 || kl > nfeat) {
        segmenter_logging::error("ERROR: kl_trans must be in <1..%d> or in "
                                 "<-%d..-1> (got reduced size %d).\n",
                                 nfeat, nfeat - 1, kl);
        return -1;
    }

    // allocate temporary array
    if (!vr_alloc(temp, 0, kl - 1, 0, nr - 1, 0, nc - 1))
        return -1;
    // compute KL transormation
    if (kl_trans(feat, temp, nr, nc, nfeat, kl) != 0) {
        vr_free(temp, 0, kl - 1, 0, nr - 1, 0, nc - 1);
        return -1;
    }
    // swap and free temporary array
    vr_free(feat, 0, nfeat - 1, 0, nr - 1, 0, nc - 1);
    feat = temp;
    nfeat = kl;

    // load optional parameters
    par.get_str_opt(filename, "KLFile", NULL,
                    "Enter name of reduced features:");
    par.get_val_opt(key, "KLType", PRES_WRITE_KEY_PNG,
                    "Enter reduced features format code:");
    // save features as image
    if (filename) {
        int ncolour = nfeat - 1, nlev = 255;
        return pres2(key, feat, &nc, &nr, &ncolour, &nlev, filename);
    }

    return 0;
}

// Obtains segmentation from probability maps
int Segmenter::thematic_map(DyXML_wrapper &par) {
    float max, th, sigma, ***temp;
    int i, r, c, m, d;

    // load parameters
    par.select("thematic");
    par.get_val_opt(th, "prob_thresh", 0.0f, "Min. prob. threshold:");
    par.get_val_opt(sigma, "sigma", 1.0f, "Sigma:");
    par.get_val_opt(d, "win", 0, "Window size:");
    par.back();

    if (d > 0 && sigma > 0) {
        // allocate temporary array
        if (!vr_alloc(temp, 0, nclust - 1, 0, nr - 1, 0, nc - 1))
            return -1;
        // blur probability maps
        if (gaussian_blur(sigma, d, nr, nc, nclust, probs, temp) != 0) {
            vr_free(temp, 0, nclust - 1, 0, nr - 1, 0, nc - 1);
            return -1;
        }
        // swap and free temporary array
        vr_free(probs, 0, nclust - 1, 0, nr - 1, 0, nc - 1);
        probs = temp;
    }

    // allocate array for final segmentation
    vr_free(final, 0, nr - 1, 0, nc - 1);
    if (!vr_alloc(final, 0, nr - 1, 0, nc - 1))
        return -1;

    // obtain thematic map
    for (r = 0; r < nr; r++)
        for (c = 0; c < nc; c++) {
            m = 0;
            max = 0;
            for (i = 0; i < nclust; i++)
                if (probs[i][r][c] > max) {
                    max = probs[i][r][c];
                    m = i + 1;
                }
            final[r][c] = (max >= th) ? m : 0;
        }

    return 0;
}

// Simple postprocessing - discards small regions
int Segmenter::postprocessing(DyXML_wrapper &par) {
    int single = 0;
    float f = 0.0f;

    // obtain thematic map
    if (thematic_map(par) != 0)
        return -1;

    // load parameters
    par.select("postprocessing");
    par.get_val_opt(f, "min_area", 0.0f, "Minimum region area:");
    par.get_val_opt(single, "single", 0, "Distinct regions? (0/1)");
    par.back();

    return discard_small_regions(nr, nc, final, f, single);
}

// Saves final segmentation and optionally saves image(s) with borders
int Segmenter::save_final(DyXML_wrapper &par) {
    int **temp, key, key2, ncolour, nlev;
    const char *filename;
    float level;

    // load parameters
    if (par.get_str_req(filename, "OutFile", "Enter name of output:") != 0)
        return -1;
    par.get_val_opt(key, "OutType", PRES_WRITE_KEY_PNG,
                    "Enter image format code:");

    // save final segmentation
    ncolour = 0;
    nlev = nclust;
    if (pres2op(key, &final, &nc, &nr, &ncolour, &nlev, filename, 0) !=
        IMGIO_OK)
        return -1;
    std::map<int, std::size_t> label_counts;
    for (int r = 0; r < nr; r++)
        for (int c = 0; c < nc; c++)
            ++label_counts[final[r][c]];
    segmenter_logging::info(
        "  Segmentation: %d x %d pixels; %zu distinct labels.\n", nc, nr,
        label_counts.size());
    for (const auto &label : label_counts)
        segmenter_logging::info("    Label %d: %zu pixels\n", label.first,
                                label.second);
    if (!label_counts.empty() && label_counts.rbegin()->first > 255)
        segmenter_logging::error("WARNING: labels above 255 are saturated in "
                                 "the saved 8-bit image (max label %d).\n",
                                 label_counts.rbegin()->first);

    // load optional parameters
    par.get_val_opt(key2, "ImgType", PRES_READ_KEY_PNG);
    par.get_str_opt(filename, "IwBFile", NULL,
                    "Enter name of image with borders:");
    par.get_val_opt(level, "level", 0.5f, "Image borders level [-1..+1]:");

    // allocate temporary image array
    vr_alloc(temp, 0, nr - 1, 0, nc - 1);

    // compute segmentation borders (optionally save input image with borders)
    if (image_borders(nr, nc, nimg, final, temp, level, img,
                      pres_get_writekey(key2), filename) != IMGIO_OK) {
        vr_free(temp, 0, nr - 1, 0, nc - 1);
        return -1;
    }

    // load optional parameter
    par.get_str_opt(filename, "EdgeFile", NULL, "Enter name of image borders:");

    // optionally save border image
    ncolour = 0;
    nlev = 255;
    const int status =
        filename ? pres2op(key, &temp, &nc, &nr, &ncolour, &nlev, filename, 0)
                 : IMGIO_OK;

    // free temporary array
    vr_free(temp, 0, nr - 1, 0, nc - 1);

    return status;
}
/* CVUT 2023 - segmenter implementation file */
/* segmenter v1.6 */

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <map>

#include "Global.h"
#include "KMeans.h"
#include "Maths.h"
#include "Pres2.h"
#include "RuntimeLog.h"
#include "Segmenter.h"
#include "TBAlloc.h"

// Computes gaussian blur (separable: two 1-D passes, borders normalised by the
// valid weights, which gives the same result as the full 2-D kernel)
int gaussian_blur(float sigma, int d, int nr, int nc, int np, float ***in,
                  float ***out) {
    if (!(sigma > 0.0f) || d < 0 || nr <= 0 || nc <= 0 || np <= 0 || !in ||
        !out) {
        segmenter_logging::error(
            "ERROR: gaussian_blur: invalid parameters (sigma=%g, win=%d).\n",
            sigma, d);
        return -1;
    }

    float *w = nullptr;
    float ***tmp = nullptr;
    if (!vr_alloc(w, -d, d) ||
        !vr_alloc(tmp, 0, np - 1, 0, nr - 1, 0, nc - 1)) {
        vr_free(w, -d, d);
        vr_free(tmp, 0, np - 1, 0, nr - 1, 0, nc - 1);
        return -1;
    }
    for (int i = -d; i <= d; i++)
        w[i] = (float)exp(-0.5 * pow(i / (double)sigma, 2));

    for (int p = 0; p < np; p++) {
        // horizontal pass: in -> tmp
        for (int r = 0; r < nr; r++)
            for (int c = 0; c < nc; c++) {
                double acc = 0, norm = 0;
                for (int k = std::max(-d, -c); k <= std::min(d, nc - 1 - c);
                     k++) {
                    acc += w[k] * in[p][r][c + k];
                    norm += w[k];
                }
                tmp[p][r][c] = (float)(acc / norm);
            }
        // vertical pass: tmp -> out
        for (int r = 0; r < nr; r++)
            for (int c = 0; c < nc; c++) {
                double acc = 0, norm = 0;
                for (int k = std::max(-d, -r); k <= std::min(d, nr - 1 - r);
                     k++) {
                    acc += w[k] * tmp[p][r + k][c];
                    norm += w[k];
                }
                out[p][r][c] = (float)(acc / norm);
            }
    }

    vr_free(w, -d, d);
    vr_free(tmp, 0, np - 1, 0, nr - 1, 0, nc - 1);

    return 0;
}

// Auxiliary buffer functions
static void push(int &head, int &tail, int size, int *br, int *bc, int r,
                 int c) {
    (void)head;
    if (tail >= size) {
        segmenter_logging::error("ERROR: regbuf overflow! (%d,%d)\n", r, c);
        return;
    }
    br[tail] = r;
    bc[tail] = c;
    tail++;
}
static int pop(int &head, int &tail, int size, int *br, int *bc, int &r,
               int &c) {
    (void)size;
    if (tail <= head)
        return -1;
    r = br[head];
    c = bc[head];
    head++;
    return 0;
}

// Finds disjoint regions and discards small of them
int distinct_regions(int nr, int nc, int **in, int **out, int min_area,
                     int single, int w4, int w8) {
    int i, j, r, c, rr, cc, n, k = 0, l = 0, head = 0, tail = 0,
                               size = 2 * nr * nc;
    int *br, *bc, *map;

    vr_alloc(br, 0, size);
    vr_alloc(bc, 0, size);
    vr_alloc(map, 0, size);

    for (i = 0; i < size; i++)
        map[i] = INT_MIN;
    for (r = 0; r < nr; r++)
        for (c = 0; c < nc; c++)
            out[r][c] = INT_MIN;

    for (r = 0; r < nr; r++)
        for (c = 0; c < nc; c++)
            if (out[r][c] == INT_MIN) {
                n = 0;
                k++;
                j = in[r][c];
                push(head, tail, size, br, bc, r, c);
                out[r][c] = k;
                while (!pop(head, tail, size, br, bc, rr, cc)) {
                    n++;
                    if (rr > 0 && out[rr - 1][cc] == INT_MIN &&
                        in[rr - 1][cc] == j) {
                        out[rr - 1][cc] = k;
                        push(head, tail, size, br, bc, rr - 1, cc);
                    }
                    if (rr + 1 < nr && out[rr + 1][cc] == INT_MIN &&
                        in[rr + 1][cc] == j) {
                        out[rr + 1][cc] = k;
                        push(head, tail, size, br, bc, rr + 1, cc);
                    }
                    if (cc > 0 && out[rr][cc - 1] == INT_MIN &&
                        in[rr][cc - 1] == j) {
                        out[rr][cc - 1] = k;
                        push(head, tail, size, br, bc, rr, cc - 1);
                    }
                    if (cc + 1 < nc && out[rr][cc + 1] == INT_MIN &&
                        in[rr][cc + 1] == j) {
                        out[rr][cc + 1] = k;
                        push(head, tail, size, br, bc, rr, cc + 1);
                    }
                }
                if (n < min_area)
                    map[k] = INT_MIN;
                else if (single)
                    map[k] = l++;
                else
                    map[k] = j;
            }

    tail = 0;
    head = 0;
    for (r = 0; r < nr; r++)
        for (c = 0; c < nc; c++) {
            if (out[r][c] != INT_MIN)
                out[r][c] = map[out[r][c]];
            if (out[r][c] == INT_MIN)
                push(head, tail, size, br, bc, r, c);
        }
    l = tail;

    while (!pop(head, tail, size, br, bc, r, c)) {

        for (i = 0; i < k; i++)
            map[i] = 0;

        if (r > 0 && out[r - 1][c] >= 0)
            map[out[r - 1][c]] += w4;
        if (r + 1 < nr && out[r + 1][c] >= 0)
            map[out[r + 1][c]] += w4;
        if (c > 0 && out[r][c - 1] >= 0)
            map[out[r][c - 1]] += w4;
        if (c + 1 < nc && out[r][c + 1] >= 0)
            map[out[r][c + 1]] += w4;

        if (r > 0 && c > 0 && out[r - 1][c - 1] >= 0)
            map[out[r - 1][c - 1]] += w8;
        if (r + 1 < nr && c > 0 && out[r + 1][c - 1] >= 0)
            map[out[r + 1][c - 1]] += w8;
        if (r > 0 && c + 1 < nc && out[r - 1][c + 1] >= 0)
            map[out[r - 1][c + 1]] += w8;
        if (r + 1 < nr && c + 1 < nc && out[r + 1][c + 1] >= 0)
            map[out[r + 1][c + 1]] += w8;

        n = 0;
        j = INT_MIN;
        for (i = 0; i < k; i++)
            if (n < map[i]) {
                n = map[i];
                j = i;
            }
        if (j >= 0)
            out[r][c] = -j - 1;
        else
            push(head, tail, size, br, bc, r, c);

        if (l == head) {
            for (i = head; i < tail; i++) {
                br[i - head] = br[i];
                bc[i - head] = bc[i];
            }
            tail = tail - head;
            head = 0;
            l = tail;
            for (r = 0; r < nr; r++)
                for (c = 0; c < nc; c++)
                    if (out[r][c] < 0 && out[r][c] != INT_MIN)
                        out[r][c] = -out[r][c] - 1;
        }
    }

    vr_free(br, 0, size);
    vr_free(bc, 0, size);
    vr_free(map, 0, size);

    return k;
}

// Computes image borders and optionally saves input image with embedded borders
int image_borders(int nr, int nc, int nimg, int **final, int **out, float level,
                  float ***img, int key, const char *filename) {
    int r, c, k, l, nlev = 255, ncol = nimg - 1;
    float ***arr;

    vr_alloc(arr, 0, nimg - 1, 0, nr - 1, 0, nc - 1);

    for (r = 0; r < nr; r++)
        for (c = 0; c < nc; c++) {

            if (!(k = final[r][c]) || (r > 0 && final[r - 1][c] != k) ||
                (r < nr - 1 && final[r + 1][c] != k) ||
                (c > 0 && final[r][c - 1] != k) ||
                (c < nc - 1 && final[r][c + 1] != k)) {

                for (l = 0; l < nimg; l++)
                    arr[l][r][c] = static_cast<float>(
                        static_cast<int>((1 - fabs(level)) * img[l][r][c] +
                                         256 * ((level < 0) ? ((k) ? -level / 2 : -level)
                                                            : 0)));
                for (l = 0; l < nimg; l++)
                    if (arr[l][r][c] > nlev)
                        nlev = static_cast<int>(arr[l][r][c]);
                out[r][c] = (k) ? 255 : 1;

            } else {
                out[r][c] = 0;
                for (l = 0; l < nimg; l++)
                    arr[l][r][c] = static_cast<float>(
                        static_cast<int>((1 - fabs(level)) * img[l][r][c] +
                                         256 * ((level < 0) ? 0 : level)));
            }
        }

    const int status =
        filename ? pres2(key, arr, &nc, &nr, &ncol, &nlev, filename) : IMGIO_OK;

    vr_free(arr, 0, nimg - 1, 0, nr - 1, 0, nc - 1);

    return status;
}

// Compute KL-transformation (PCA); the output is NOT mean-centred (projection
// of the raw features)
static int kl_trans(float ***in, float ***out, int nr, int nc, int n0, int n1,
                    int ofs = 0) {
    double tmp, **tr = NULL, *m = NULL, **s = NULL, *d = NULL, *e = NULL,
                **s2 = NULL;
    int rot = 0, r, c, i, j, status = 0;
    const double ndat = (double)nr * nc;

    if (n0 < 1 || n1 < 1 || n0 < n1 || n0 < n1 + ofs) {
        segmenter_logging::error(
            "ERROR: kl_trans: invalid sizes n0=%d n1=%d ofs=%d\n", n0, n1, ofs);
        return -1;
    }

    if (!vr_alloc(tr, 0, n0, 0, n0) || !vr_alloc(m, 0, n0) ||
        !vr_alloc(s, 0, n0, 0, n0) || !vr_alloc(d, 0, n0) ||
        !vr_alloc(e, 0, n0) || !vr_alloc(s2, 0, n0, 0, n0))
        status = -1;

    if (!status) {
        for (i = 0; i < n0; i++)
            for (r = 0; r < nr; r++) {
                tmp = 0;
                for (c = 0; c < nc; c++)
                    tmp += in[i][r][c];
                m[i] += tmp;
            }
        for (i = 0; i < n0; i++)
            m[i] /= ndat;

        for (r = 0; r < nr; r++) {
            for (i = 0; i < n0; i++)
                for (j = i; j < n0; j++)
                    s2[i][j] = 0;
            for (c = 0; c < nc; c++) {
                for (i = 0; i < n0; i++)
                    d[i] = in[i][r][c] - m[i];
                for (i = 0; i < n0; i++)
                    for (j = i; j < n0; j++)
                        s2[i][j] += d[i] * d[j];
            }
            for (i = 0; i < n0; i++)
                for (j = i; j < n0; j++)
                    s[i + 1][j + 1] += s2[i][j];
        }
        for (i = 1; i <= n0; i++)
            for (j = i; j <= n0; j++)
                s[i][j] /= std::max(1.0, ndat - 1);
        for (i = 1; i <= n0; i++)
            for (j = 1; j < i; j++)
                s[i][j] = s[j][i];

        if (jacobi(s, n0, e, tr, &rot) != 0) {
            segmenter_logging::error(
                "ERROR: kl_trans: eigen decomposition did not converge.\n");
            status = -1;
        }
    }

    if (!status) {
        eigsrt(e, tr, n0);

        segmenter_logging::info("  PCA eigenvalues:");
        for (i = 1; i <= n0; i++)
            segmenter_logging::info(" %g", e[i]);
        segmenter_logging::info("\n");

        for (r = 0; r < nr; r++)
            for (c = 0; c < nc; c++) {
                for (i = 1; i <= n0; i++)
                    d[i] = in[i - 1][r][c];
                for (i = 1; i <= n1; i++) {
                    tmp = 0;
                    for (j = 1; j <= n0; j++)
                        tmp += d[j] * tr[j][i + ofs];
                    out[i - 1][r][c] = (float)tmp;
                }
            }
    }

    vr_free(s2, 0, n0, 0, n0);
    vr_free(e, 0, n0);
    vr_free(d, 0, n0);
    vr_free(s, 0, n0, 0, n0);
    vr_free(m, 0, n0);
    vr_free(tr, 0, n0, 0, n0);

    return status;
}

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
    int **temp, min_area, single;
    float f;

    // obtain thematic map
    if (thematic_map(par) != 0)
        return -1;

    // load parameters
    par.select("postprocessing");
    par.get_val_opt(f, "min_area", 0.0f, "Minimum region area:");
    par.get_val_opt(single, "single", 0, "Distinct regions? (0/1)");
    par.back();

    if (f < 1)
        min_area = (int)(nr * nc * f);
    else
        min_area = (int)f;

    // allocate temporary array
    vr_alloc(temp, 0, nr - 1, 0, nc - 1);
    // discard small regions
    distinct_regions(nr, nc, final, temp, min_area, single, 2, 1);
    // swap and free temporary array
    vr_free(final, 0, nr - 1, 0, nc - 1);
    final = temp;

    return 0;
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
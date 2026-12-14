#pragma once

#include <algorithm>
#include <climits>
#include <cmath>

#include "Global.h"
#include "Maths.h"
#include "Pres2.h"
#include "RuntimeLog.h"
#include "TBAlloc.h"

// Computes gaussian blur (separable: two 1-D passes, borders normalised by the
// valid weights, which gives the same result as the full 2-D kernel)
inline int gaussian_blur(float sigma, int d, int nr, int nc, int np,
                         float ***in, float ***out) {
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
        w[i] = (float)exp(-0.5 * pow(i / (float)sigma, 2));

    for (int p = 0; p < np; p++) {
        // horizontal pass: in -> tmp
        for (int r = 0; r < nr; r++)
            for (int c = 0; c < nc; c++) {
                float acc = 0, norm = 0;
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
                float acc = 0, norm = 0;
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

namespace segmenter_utils_detail {

inline void push(int &head, int &tail, int size, int *br, int *bc, int r,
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

inline int pop(int &head, int &tail, int size, int *br, int *bc, int &r,
               int &c) {
    (void)size;
    if (tail <= head)
        return -1;
    r = br[head];
    c = bc[head];
    head++;
    return 0;
}

} // namespace segmenter_utils_detail

// Finds disjoint regions and discards small of them
inline int distinct_regions(int nr, int nc, int **in, int **out, int min_area,
                            int single, int w4, int w8) {
    using segmenter_utils_detail::pop;
    using segmenter_utils_detail::push;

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

// Discards regions smaller than min_area_f (fraction if < 1, else pixel count)
inline int discard_small_regions(int nr, int nc, int **&final_map,
                                 float min_area_f, int single) {
    const int min_area = (min_area_f < 1.0f)
                             ? static_cast<int>(nr * nc * min_area_f)
                             : static_cast<int>(min_area_f);
    if (min_area <= 0 && single == 0)
        return 0;

    int **temp = nullptr;
    if (!vr_alloc(temp, 0, nr - 1, 0, nc - 1))
        return -1;
    distinct_regions(nr, nc, final_map, temp, min_area, single, 2, 1);
    vr_free(final_map, 0, nr - 1, 0, nc - 1);
    final_map = temp;
    return 0;
}

// Computes image borders and optionally saves input image with embedded borders
inline int image_borders(int nr, int nc, int nimg, int **final, int **out,
                         float level, float ***img, int key,
                         const char *filename) {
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
                    arr[l][r][c] = static_cast<float>(static_cast<int>(
                        (1 - fabs(level)) * img[l][r][c] +
                        256 * ((level < 0) ? ((k) ? -level / 2 : -level) : 0)));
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
inline int kl_trans(float ***in, float ***out, int nr, int nc, int n0, int n1,
                    int ofs = 0) {
    float tmp, **tr = NULL, *m = NULL, **s = NULL, *d = NULL, *e = NULL,
               **s2 = NULL;
    int rot = 0, r, c, i, j, status = 0;
    const float ndat = (float)nr * nc;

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
                s[i][j] /= std::max(1.0f, ndat - 1);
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

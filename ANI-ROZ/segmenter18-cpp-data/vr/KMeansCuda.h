/* GPU (CUDA) implementation of the K-means loop.
 * Plain C++ header: it can be included from ordinary .cpp files, no CUDA
 * headers needed. */

#ifndef SEGMENTER_PORT_KMEANS_CUDA_H
#define SEGMENTER_PORT_KMEANS_CUDA_H

#include <string>

struct KMeansCudaStats {
    int iterations = 0;   // executed assignment steps
    int last_changed = 0; // pixel assignments changed in the last step
    float milliseconds =
        0; // GPU time of the loop (without host<->device copies)
};

/* Runs K-means on the GPU.
 *   points   [nm][n_pixels]  planar layout (plane j starts at points + j *
 * n_pixels) weights  [nm]            per-dimension weights of the distance
 *   centers  [nk][nm]        in: initial centres, out: final centres
 *   labels   [n_pixels]      in: previous labels (-1 = none), out: cluster
 * index per pixel counts   [nk]            out: cluster cardinalities Returns 0
 * = OK, 1 = no usable CUDA device (caller should fall back to the CPU), -1 =
 * error (message in `error`). */
int kmeans_cuda(const float *points, int n_pixels, int nm, int nk,
                const float *weights, float *centers, int *labels, int *counts,
                int max_iterations, KMeansCudaStats &stats, std::string &error);

#endif // SEGMENTER_PORT_KMEANS_CUDA_H
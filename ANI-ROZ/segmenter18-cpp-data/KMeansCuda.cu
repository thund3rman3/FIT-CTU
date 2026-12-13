/* CUDA K-means for the portable segmenter (replaces the pixel loop of KMeans::compute). */

#include "KMeansCuda.h"

#include <algorithm>
#include <cfloat>
#include <stdexcept>
#include <string>

#include <cuda_runtime.h>

namespace {

constexpr int kThreadsPerBlock = 256;

#define CUDA_CHECK(call) cuda_check((call), #call, __FILE__, __LINE__)

void cuda_check(cudaError_t status, const char *call, const char *file, int line) {
  if (status != cudaSuccess)
    throw std::runtime_error(std::string("CUDA error: ") + cudaGetErrorString(status) +
                             " in " + call + " (" + file + ":" + std::to_string(line) + ")");
}

// RAII wrappers: nothing leaks when a CUDA call throws in the middle of the run.
template <typename T>
class DeviceBuffer {
  T *ptr_ = nullptr;
 public:
  explicit DeviceBuffer(size_t count) {
    CUDA_CHECK(cudaMalloc(reinterpret_cast<void **>(&ptr_), count * sizeof(T)));
    CUDA_CHECK(cudaMemset(ptr_, 0, count * sizeof(T)));
  }
  ~DeviceBuffer() { if (ptr_) cudaFree(ptr_); }
  DeviceBuffer(const DeviceBuffer &) = delete;
  DeviceBuffer &operator=(const DeviceBuffer &) = delete;
  T *get() const { return ptr_; }
};

class Event {
  cudaEvent_t event_ = nullptr;
 public:
  Event() { CUDA_CHECK(cudaEventCreate(&event_)); }
  ~Event() { if (event_) cudaEventDestroy(event_); }
  Event(const Event &) = delete;
  Event &operator=(const Event &) = delete;
  cudaEvent_t get() const { return event_; }
};

// One thread = one pixel. Centres and weights are staged in shared memory
// (all threads of a block read the same values); falls back to global memory when they do not fit.
// Only one atomicAdd per block is used to count changed assignments.
__global__ void assign_kernel(const float *__restrict__ points,
                              const float *__restrict__ g_centers,
                              const float *__restrict__ g_weights,
                              int *__restrict__ labels, int *__restrict__ changed_total,
                              int n_pixels, int nm, int nk, bool use_shared) {
  extern __shared__ float smem[];
  const float *centers = g_centers;
  const float *weights = g_weights;
  if (use_shared) {
    for (int t = threadIdx.x; t < nk * nm; t += blockDim.x) smem[t] = g_centers[t];
    for (int t = threadIdx.x; t < nm; t += blockDim.x) smem[nk * nm + t] = g_weights[t];
    __syncthreads();
    centers = smem;
    weights = smem + nk * nm;
  }

  const int i = blockIdx.x * blockDim.x + threadIdx.x;
  int changed = 0;
  if (i < n_pixels) {
    int best = 0;
    float best_distance = FLT_MAX;
    for (int k = 0; k < nk; ++k) {
      float distance = 0.0f;
      for (int d = 0; d < nm; ++d) {
        const float difference = points[static_cast<size_t>(d) * n_pixels + i] - centers[k * nm + d];
        distance += weights[d] * difference * difference;
      }
      if (distance < best_distance) {  // strict: ties go to the lower index, as on the CPU
        best_distance = distance;
        best = k;
      }
    }
    if (labels[i] != best) {
      labels[i] = best;
      changed = 1;
    }
  }
  // executed by every thread of the block (no early return before this point)
  const int block_changed = __syncthreads_count(changed);
  if (threadIdx.x == 0 && block_changed) atomicAdd(changed_total, block_changed);
}

// Grid-stride loop; each block accumulates into shared memory first and flushes once
// (instead of n global atomics per pixel).
__global__ void accumulate_kernel(const float *__restrict__ points,
                                  const int *__restrict__ labels,
                                  float *__restrict__ g_sums, int *__restrict__ g_counts,
                                  int n_pixels, int nm, int nk, bool use_shared) {
  extern __shared__ float smem[];
  float *sums = g_sums;
  int *counts = g_counts;
  int *s_counts = reinterpret_cast<int *>(smem + nk * nm);
  if (use_shared) {
    for (int t = threadIdx.x; t < nk * nm; t += blockDim.x) smem[t] = 0.0f;
    for (int t = threadIdx.x; t < nk; t += blockDim.x) s_counts[t] = 0;
    __syncthreads();
    sums = smem;
    counts = s_counts;
  }

  const int stride = gridDim.x * blockDim.x;
  for (int i = blockIdx.x * blockDim.x + threadIdx.x; i < n_pixels; i += stride) {
    const int k = labels[i];
    if (k < 0 || k >= nk) continue;
    atomicAdd(&counts[k], 1);
    for (int d = 0; d < nm; ++d)
      atomicAdd(&sums[k * nm + d], points[static_cast<size_t>(d) * n_pixels + i]);
  }

  if (use_shared) {
    __syncthreads();
    for (int t = threadIdx.x; t < nk * nm; t += blockDim.x)
      if (smem[t] != 0.0f) atomicAdd(&g_sums[t], smem[t]);
    for (int t = threadIdx.x; t < nk; t += blockDim.x)
      if (s_counts[t] != 0) atomicAdd(&g_counts[t], s_counts[t]);
  }
}

// One thread per (cluster, dimension); an empty cluster keeps its old centre.
__global__ void finalize_kernel(float *centers, const float *sums, const int *counts,
                                int nm, int nk) {
  const int t = blockIdx.x * blockDim.x + threadIdx.x;
  if (t >= nk * nm) return;
  const int count = counts[t / nm];
  if (count > 0) centers[t] = sums[t] / static_cast<float>(count);
}

}  // namespace

int kmeans_cuda(const float *points, int n_pixels, int nm, int nk,
                const float *weights, float *centers, int *labels, int *counts,
                int max_iterations, KMeansCudaStats &stats, std::string &error) {
  stats = KMeansCudaStats();
  if (!points || !weights || !centers || !labels || !counts ||
      n_pixels <= 0 || nm <= 0 || nk <= 0 || max_iterations <= 0) {
    error = "kmeans_cuda: invalid parameters";
    return -1;
  }

  try {
    int device_count = 0;
    if (cudaGetDeviceCount(&device_count) != cudaSuccess || device_count == 0) {
      cudaGetLastError();  // clear the sticky error
      error = "no CUDA device found";
      return 1;
    }

    int device = 0, shared_limit = 0, sm_count = 0;
    CUDA_CHECK(cudaGetDevice(&device));
    CUDA_CHECK(cudaDeviceGetAttribute(&shared_limit, cudaDevAttrMaxSharedMemoryPerBlock, device));
    CUDA_CHECK(cudaDeviceGetAttribute(&sm_count, cudaDevAttrMultiProcessorCount, device));

    const size_t centers_count = static_cast<size_t>(nk) * nm;
    const size_t assign_shared_bytes = (centers_count + nm) * sizeof(float);
    const size_t accumulate_shared_bytes = centers_count * sizeof(float) + nk * sizeof(int);
    const bool assign_shared = assign_shared_bytes <= static_cast<size_t>(shared_limit);
    const bool accumulate_shared = accumulate_shared_bytes <= static_cast<size_t>(shared_limit);

    DeviceBuffer<float> d_points(static_cast<size_t>(n_pixels) * nm);
    DeviceBuffer<float> d_centers(centers_count);
    DeviceBuffer<float> d_weights(nm);
    DeviceBuffer<float> d_sums(centers_count);
    DeviceBuffer<int> d_labels(n_pixels);
    DeviceBuffer<int> d_counts(nk);
    DeviceBuffer<int> d_changed(1);

    CUDA_CHECK(cudaMemcpy(d_points.get(), points, static_cast<size_t>(n_pixels) * nm * sizeof(float), cudaMemcpyHostToDevice));
    CUDA_CHECK(cudaMemcpy(d_centers.get(), centers, centers_count * sizeof(float), cudaMemcpyHostToDevice));
    CUDA_CHECK(cudaMemcpy(d_weights.get(), weights, nm * sizeof(float), cudaMemcpyHostToDevice));
    CUDA_CHECK(cudaMemcpy(d_labels.get(), labels, static_cast<size_t>(n_pixels) * sizeof(int), cudaMemcpyHostToDevice));

    const int blocks_assign = (n_pixels + kThreadsPerBlock - 1) / kThreadsPerBlock;
    const int blocks_accumulate = std::max(1, std::min(blocks_assign, 8 * sm_count));
    const int blocks_finalize = static_cast<int>((centers_count + kThreadsPerBlock - 1) / kThreadsPerBlock);

    Event start, stop;
    CUDA_CHECK(cudaEventRecord(start.get(), 0));

    for (int iteration = 0; iteration < max_iterations; ++iteration) {
      CUDA_CHECK(cudaMemset(d_changed.get(), 0, sizeof(int)));
      assign_kernel<<<blocks_assign, kThreadsPerBlock, assign_shared ? assign_shared_bytes : 0>>>(
          d_points.get(), d_centers.get(), d_weights.get(), d_labels.get(), d_changed.get(),
          n_pixels, nm, nk, assign_shared);
      CUDA_CHECK(cudaGetLastError());

      int changed = 0;  // synchronous copy = the only host<->device sync of the iteration
      CUDA_CHECK(cudaMemcpy(&changed, d_changed.get(), sizeof(int), cudaMemcpyDeviceToHost));
      stats.iterations = iteration + 1;
      stats.last_changed = changed;
      if (changed == 0) break;  // converged: centres would not change

      CUDA_CHECK(cudaMemset(d_sums.get(), 0, centers_count * sizeof(float)));
      CUDA_CHECK(cudaMemset(d_counts.get(), 0, nk * sizeof(int)));
      accumulate_kernel<<<blocks_accumulate, kThreadsPerBlock, accumulate_shared ? accumulate_shared_bytes : 0>>>(
          d_points.get(), d_labels.get(), d_sums.get(), d_counts.get(), n_pixels, nm, nk, accumulate_shared);
      CUDA_CHECK(cudaGetLastError());
      finalize_kernel<<<blocks_finalize, kThreadsPerBlock>>>(
          d_centers.get(), d_sums.get(), d_counts.get(), nm, nk);
      CUDA_CHECK(cudaGetLastError());
    }

    CUDA_CHECK(cudaEventRecord(stop.get(), 0));
    CUDA_CHECK(cudaEventSynchronize(stop.get()));
    CUDA_CHECK(cudaEventElapsedTime(&stats.milliseconds, start.get(), stop.get()));

    CUDA_CHECK(cudaMemcpy(centers, d_centers.get(), centers_count * sizeof(float), cudaMemcpyDeviceToHost));
    CUDA_CHECK(cudaMemcpy(labels, d_labels.get(), static_cast<size_t>(n_pixels) * sizeof(int), cudaMemcpyDeviceToHost));
    CUDA_CHECK(cudaMemcpy(counts, d_counts.get(), nk * sizeof(int), cudaMemcpyDeviceToHost));
    return 0;
  } catch (const std::exception &e) {
    error = e.what();
    return -1;
  }
}
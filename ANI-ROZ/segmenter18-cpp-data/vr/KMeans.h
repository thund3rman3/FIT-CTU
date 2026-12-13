/* K-means interface preserved from the VR-based segmenter. */

#ifndef SEGMENTER_PORT_KMEANS_H
#define SEGMENTER_PORT_KMEANS_H

class KMeans {
 public:
  float **centers;   // [nk][nm]
  float **values;    // per-cluster sums [nk][nm]
  float *weights;
  int *card;

  int nk, nr, nc, nm;
  float ***arr;
  int **ind;

  KMeans(int nk, int nr, int nc, int nm);
  ~KMeans();

  bool use_gpu = true;     // use CUDA when the build has it and a device exists; otherwise CPU

  int initialize(int norm);
  int compute(int np);     // dispatcher: GPU if possible, else CPU
  int compute_cpu(int np);
  int compute_gpu(int np); // 0 = OK, 1 = GPU unavailable (CPU fallback), -1 = error
};

#endif  // SEGMENTER_PORT_KMEANS_H
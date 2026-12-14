/* CVUT 2023 - segmenter header file */
/* segmenter v1.6 */

#ifndef SEGMENTER_H
#define SEGMENTER_H

#include "DyXML_wrapper.h"
#include "SegmenterUtils.hpp"

class Segmenter {

  protected:
    float ***img;   // input image data  [0..nimg-1][0..nr-1][0..nc-1]
    float ***feat;  // feature values  [0..nfeat-1][0..nr-1][0..nc-1]
    float ***probs; // probabilistic maps (can be 0/1)
                    // [0..nclust-1][0..nr-1][0..nc-1]
    int **final;    // final segmentation - index map  [0..nr-1][0..nc-1]

    int nr, nc; // size rows, columns of the image
    int nimg;   // number of input image planes
    int nfeat;  // feature vector length
    int nclust; // number of clusters

  public:
    // Constructor - initializes variables
    Segmenter();
    // Destructor - frees memory
    virtual ~Segmenter();
    // The object owns raw arrays, so copying is forbidden
    Segmenter(const Segmenter &) = delete;
    Segmenter &operator=(const Segmenter &) = delete;

    // Main method - calls appropriate functions
    int run(DyXML_wrapper &par);
    // Loads input image
    int load_img(DyXML_wrapper &par);

    // Reduce feature space by KL-transformation
    int reduce_space(DyXML_wrapper &par);
    // Saves final segmentation and optionally saves image(s) with borders
    int save_final(DyXML_wrapper &par);
    // Obtains segmentation from probability maps
    int thematic_map(DyXML_wrapper &par);

    // Computes features from the input image
    virtual int features(DyXML_wrapper &par);
    // Calculates clusters in the feature space
    virtual int clustering(DyXML_wrapper &par);
    // Simple postprocessing - discards small regions
    virtual int postprocessing(DyXML_wrapper &par);
};

#endif // SEGMENTER_H
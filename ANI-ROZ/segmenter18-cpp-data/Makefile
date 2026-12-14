# Portable CVUT segmenter makefile
#   make              CPU-only build
#   make CUDA=1       build with the CUDA K-means (needs nvcc; CUDA_HOME, CUDA_ARCH are overridable)

CXX ?= g++
CXXFLAGS ?= -std=c++23 -O2 -fopenmp -Wall -Wextra -pedantic

NVCC ?= nvcc
CUDA_HOME ?= /usr/local/cuda
CUDA_ARCH ?= native

SOURCES = main.cpp Segmenter.cpp PortableVR.cpp
EXTRA_OBJ =
EXTRA_FLAGS =
EXTRA_LIBS =

ifeq ($(CUDA),1)
EXTRA_OBJ = KMeansCuda.o
EXTRA_FLAGS = -DSEGMENTER_USE_CUDA
EXTRA_LIBS = -L$(CUDA_HOME)/lib64 -lcudart
endif

all: segmenter

KMeansCuda.o: KMeansCuda.cu vr/KMeansCuda.h
	$(NVCC) -std=c++20 -O2 -arch=$(CUDA_ARCH) -Ivr -c $< -o $@

segmenter: $(SOURCES) $(EXTRA_OBJ) Segmenter.h ConfigurationInput.h RuntimeLog.h $(wildcard vr/*.h)
	$(CXX) $(CXXFLAGS) $(EXTRA_FLAGS) -o $@ $(SOURCES) $(EXTRA_OBJ) -Ivr -Ithird_party/stb $(EXTRA_LIBS) -lm

clean:
	rm -f segmenter *.o
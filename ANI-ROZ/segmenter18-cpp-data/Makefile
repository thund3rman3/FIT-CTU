# Portable CVUT segmenter makefile

CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -pedantic

all: segmenter

segmenter: main.cpp Segmenter.cpp PortableVR.cpp Segmenter.h ConfigurationInput.h RuntimeLog.h $(wildcard vr/*.h)
	$(CXX) $(CXXFLAGS) -o $@ main.cpp Segmenter.cpp PortableVR.cpp -Ivr -Ithird_party/stb -lm

clean:
	rm -f segmenter *.o

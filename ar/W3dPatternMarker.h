#ifndef W3D_PATTERN_MARKER_H
#define W3D_PATTERN_MARKER_H

#include <vector>

enum { W3dPlainMarker = 16, W3dCubeFirstFace = 17, W3dCubeFaceCount = 6,
       W3dCubeLock = 23, W3dMaxVisibleCubeFaces = 3 };

inline bool W3dIsCubeFace(int id) {
    return id >= W3dCubeFirstFace && id < W3dCubeFirstFace + W3dCubeFaceCount;
}

struct W3dPatternMarker {
    int id, area;
    float corners[8];
};

// Returns one planar marker or up to three distinct cube faces, largest first.
int W3dFindPatternMarkers(const std::vector<unsigned char>& gray, int width, int height,
                          int lockedId, W3dPatternMarker markers[W3dMaxVisibleCubeFaces]);

// Finds the S60 white L in a black square. The original strip provides an
// optional ID. Returns the marker ID and corners in printed clockwise order.
int W3dFindPatternMarker(const std::vector<unsigned char>& gray, int width, int height,
                         int lockedId, float corners[8]);

#endif

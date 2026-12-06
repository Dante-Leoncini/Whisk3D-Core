#ifndef W3D_QR_TRACKING_H
#define W3D_QR_TRACKING_H

#include <vector>
#include "objects/CameraBase.h"

struct quirc;

// The marker spans two metres on the world XZ plane. Top-left is (-1, 0, -1).
bool W3dQrCameraPose(const float corners[8], int width, int height, CameraBase& camera);

class W3dQrTracking {
public:
    W3dQrTracking();
    ~W3dQrTracking();
    bool Update(const std::vector<unsigned char>& rgba, int width, int height, CameraBase& camera);
    bool HasAnchor() const { return modules != 0 || patternId != 0; }

private:
    W3dQrTracking(const W3dQrTracking&);
    W3dQrTracking& operator=(const W3dQrTracking&);
    bool TrackQr(int scanWidth, int scanHeight, int width, int height,
                 const CameraBase* previous, CameraBase& pose);
    bool TrackPattern(const std::vector<unsigned char>& rgba, int scanWidth, int scanHeight,
                      int width, int height, const CameraBase* previous, CameraBase& pose);
    quirc* scanner;
    int scanW, scanH, modules, patternId;
    int lastScanW, lastScanH;
    float lastCorners[8];
    unsigned idleFrames, missingFrames, plainFrames;
    bool hasPose, hasPendingRotation;
    CameraBase lastPose;
    Quaternion pendingRotation;
    std::vector<unsigned char> fingerprint;
    std::vector<unsigned char> gray;
};
#endif

#ifndef W3D_COLOR_MAPPING_H
#define W3D_COLOR_MAPPING_H

#include <string>
#include <vector>
#include "edit/W3dFalloff.h"

struct JVal;

enum TextureInterpolation {
    TextureLinear, TextureConstant, TextureEase, TextureCardinal, TextureBSpline, TextureInterpolationCount
};

struct TextureControlPoint {
    float x, rgba[4];
    W3dCurveHandle handles[2];
    int segment, handleMode;
    TextureControlPoint(float position = 0.0f, float value = 0.0f);
};

struct W3dColorMapping {
    int interpolation;
    std::vector<TextureControlPoint> points[4];

    explicit W3dColorMapping(int channels = 0);
};

W3dFalloff W3dColorCurve(const W3dColorMapping& mapping, int channel);
void W3dSampleColorRamp(const W3dColorMapping& mapping, int channel, float x, float rgba[4]);
void W3dColorTable(const W3dColorMapping& mapping, bool curve, float table[256][4]);
void W3dWriteColorPoints(std::string& json, const W3dColorMapping& mapping, bool curve,
                         void (*number)(std::string&, float));
void W3dReadColorPoints(JVal* points, W3dColorMapping& mapping, bool curve);

#endif

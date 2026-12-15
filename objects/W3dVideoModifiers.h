#ifndef W3D_VIDEO_MODIFIERS_H
#define W3D_VIDEO_MODIFIERS_H

#include "render/ColorMapping.h"
#include "objects/WrittenShader.h"
#include <string>
#include <vector>

class Object;
class Video2D;
struct JVal;

enum W3dVideoEffect {
    VideoExposure, VideoContrast, VideoSaturation, VideoGrayscale, VideoInvert,
    VideoFlipX, VideoFlipY, VideoMask, VideoChroma, VideoWhiteBalance,
    VideoGrain, VideoBloom, VideoCurve, VideoRamp, VideoShader, VideoEffectCount
};

// Channels 0..4 belong to the element. Each modifier gets a separate range.
// Four mapping channels, with up to 128 points and eight values per point.
enum { MediaStride = 8192, MediaPoints = 64 };
inline int MediaPointField(int channel, int index) { return MediaPoints + (channel * 128 + index) * 8; }

struct W3dVideoModifier {
    int type;
    float amount;
    bool enabled;
    std::string maskPath;
    bool maskCanvas;
    float maskX, maskY, maskRotation, maskScaleX, maskScaleY;

    // Stable animation address. Reordering the stack never changes the curve owner.
    int id;
    float params[5], color[4];
    bool option;
    W3dColorMapping mapping;
    std::string shader;
    std::string shaderName;
    std::vector<W3dShaderInput> inputs;
    std::vector<float> values;

    explicit W3dVideoModifier(int effect = VideoExposure);
    bool operator==(const W3dVideoModifier& other) const;
    bool SetShader(const std::string& text, std::string& error);
    int Channel(int field) const { return id * MediaStride + field; }
    bool NumberColor(int field) const;
    float* Number(int field);
    float Get(int field) const;
    void Set(int field, float value);
    void Limits(int field, float& lo, float& hi) const;
    const char* Label(int field) const;
    bool Timed() const;
};
enum { MediaColor = 8, MediaInput = 16, MediaEnabled = 48, MediaOption, MediaCanvas };
inline bool MediaColorChannel(int channel) {
    const int field = channel % MediaStride;
    return channel >= MediaStride && ((field >= MediaPoints && field % 8 == 4) || field == MediaColor || (field >= MediaInput && field < MediaEnabled && field % 4 == 0));
}
const char* W3dVideoEffectName(int type);
const W3dVideoModifier* W3dVideoChannel(const Object* object, int channel);
void W3dVideoAnimate(Object* object, int channel, float value);
const char* W3dGlitchSource();
class Image2D;
extern bool (*W3dImageFrameForEditor)(Image2D*, unsigned&, int&, int&);
typedef std::vector<W3dVideoModifier> W3dVideoModifierStack;

const W3dVideoModifierStack& W3dVideoModifiers(const Object* object);
void W3dSetVideoModifiers(Object* object, const W3dVideoModifierStack& stack);
void W3dReadVideoModifiers(Object* object, JVal* values);
void W3dVideoEffectLimits(int type, float& minimum, float& maximum);

// Installed by the desktop editor. A handled frame can have a zero texture when its source fails.
extern bool (*W3dVideoFrameForEditor)(Video2D*, unsigned&, int&, int&);

#endif

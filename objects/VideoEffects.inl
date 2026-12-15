// Part of Objects.cpp. Keep the serialized type numbers and curve fields stable.
#include "render/PostProcess.h"
#include "objects/ShaderCPU.h"
#include <algorithm>

bool (*W3dImageFrameForEditor)(Image2D*, unsigned&, int&, int&) = NULL;

const char* W3dGlitchSource() {
    return
#include "GlitchSource.inl"
    ;
}

const char* W3dVideoEffectName(int type) {
    static const char* names[] = {
        "Exposure", "Contrast", "Saturation", "Grayscale", "Invert colors", "Flip horizontally",
        "Flip vertically", "Mask", "Chroma Key", "White Balance", "Noise", "Bloom",
        "RGB Curves", "Color Ramp", "Shader"
    };
    return type >= 0 && type < VideoEffectCount ? names[type] : "";
}

W3dVideoModifier::W3dVideoModifier(int effect)
    : type(effect), amount(effect == VideoContrast || effect == VideoSaturation ? 1.25f : 1.0f),
      enabled(true), maskCanvas(false), maskX(0), maskY(0), maskRotation(0), maskScaleX(1), maskScaleY(1),
      id(0), option(false), mapping(effect == VideoCurve ? 4 : effect == VideoRamp ? 1 : 0) {
    std::fill(params, params + 5, 0.0f);
    std::fill(color, color + 4, 1.0f);
    if (effect == VideoChroma) {
        color[0] = color[2] = 0;
        params[0] = 0.14f; params[1] = 0.12f; params[2] = 0.85f;
    } else if (effect == VideoBloom || effect == VideoGrain) {
        W3dPostEffect post;
        W3dPostDefaults(post, effect == VideoBloom ? W3dPostBloom : W3dPostGrain);
        amount = post.v[0];
        std::copy(post.v + 1, post.v + 6, params);
        option = post.opt;
    }
}

bool W3dVideoModifier::SetShader(const std::string& text, std::string& error) {
    if (text.empty()) {
        shader.clear();
        shaderName.clear();
        inputs.clear();
        values.clear();
        error.clear();
        return true;
    }
    std::vector<W3dShaderInput> declarations;
    std::string vs, fs;
    if (text.size() > 65536) { error = "Shader exceeds 64 KiB"; return false; }
    if (!W3dShaderSplit(text, vs, fs, declarations, error, false)) return false;
    for (size_t i = 0; i < declarations.size(); ++i)
        if (declarations[i].type == W3dShaderTexture) { error = "Use w3d_Texture(uv) for the clip"; return false; }
    W3dVertCPU* check = W3dFragmentCompile(fs, declarations, error);
    if (!check) return false;
    W3dVertCPUDelete(check);
    shader = text;
    inputs.swap(declarations);
    values.resize(inputs.size() * 4);
    for (size_t i = 0; i < inputs.size(); ++i)
        std::copy(inputs[i].defaults, inputs[i].defaults + 4, &values[4 * i]);
    return true;
}

bool W3dVideoModifier::Timed() const {
    if (!enabled || amount == 0) return false;
    if (type == VideoGrain) return true;
    if (type != VideoShader) return false;
    if (shader == W3dGlitchSource()) return values.size() >= 8 && values[0] > 0 && values[4] != 0;
    return shader.find("w3d_time") != std::string::npos;
}

bool W3dVideoModifier::operator==(const W3dVideoModifier& o) const {
    if (id != o.id || type != o.type || amount != o.amount || enabled != o.enabled ||
        maskPath != o.maskPath || maskCanvas != o.maskCanvas || maskX != o.maskX || maskY != o.maskY ||
        maskRotation != o.maskRotation || maskScaleX != o.maskScaleX || maskScaleY != o.maskScaleY ||
        option != o.option || !std::equal(params, params + 5, o.params) || !std::equal(color, color + 4, o.color) ||
        shader != o.shader || shaderName != o.shaderName || values != o.values || mapping.interpolation != o.mapping.interpolation) return false;
    if (type != VideoCurve && type != VideoRamp) return true;
    for (int c = 0; c < 4; ++c) {
        if (mapping.points[c].size() != o.mapping.points[c].size()) return false;
        for (size_t i = 0; i < mapping.points[c].size(); ++i) {
            const TextureControlPoint& a = mapping.points[c][i];
            const TextureControlPoint& b = o.mapping.points[c][i];
            if (a.x != b.x || !std::equal(a.rgba, a.rgba + 4, b.rgba) ||
                a.segment != b.segment || a.handleMode != b.handleMode) return false;
            for (int h = 0; h < 2; ++h)
                if (a.handles[h].manual != b.handles[h].manual || a.handles[h].dx != b.handles[h].dx ||
                    a.handles[h].dy != b.handles[h].dy) return false;
        }
    }
    return true;
}

bool W3dVideoModifier::NumberColor(int field) const {
    if (field >= MediaPoints) return type == VideoRamp && field % 8 >= 4;
    if (field == MediaColor) return true;
    const int n = (field - MediaInput) / 4;
    return field >= MediaInput && n < (int)inputs.size() && inputs[n].type == W3dShaderColor;
}
float* W3dVideoModifier::Number(int field) {
    if (field >= MediaPoints) {
        const int index = (field - MediaPoints) / 8;
        const int channel = index / 128, point = index % 128;
        if (channel >= 4 || point >= (int)mapping.points[channel].size()) return NULL;
        TextureControlPoint& p = mapping.points[channel][point];
        if (field % 8 == 0) return &p.x;
        if (type == VideoCurve && field % 8 == 1) return p.rgba;
        if (type == VideoRamp && field % 8 >= 4) return p.rgba + field % 8 - 4;
        return NULL;
    }
    if (!field) return &amount;
    if (field >= 1 && field <= 5) {
        if (type != VideoMask) return &params[field - 1];
        float* mask[] = {&maskX, &maskY, &maskRotation, &maskScaleX, &maskScaleY};
        return mask[field - 1];
    }
    if (field >= MediaColor && field < MediaColor + 4) return color + field - MediaColor;
    if (field >= MediaInput && field - MediaInput < (int)values.size()) return &values[field - MediaInput];
    return NULL;
}
float W3dVideoModifier::Get(int field) const {
    if (field == MediaEnabled) return enabled;
    if (field == MediaOption) return option;
    if (field == MediaCanvas) return maskCanvas;
    const float* number = const_cast<W3dVideoModifier*>(this)->Number(field);
    return number ? *number : 0;
}
void W3dVideoModifier::Set(int field, float value) {
    if (field == MediaEnabled) enabled = value >= 0.5f;
    else if (field == MediaOption) option = value >= 0.5f;
    else if (field == MediaCanvas) maskCanvas = value >= 0.5f;
    else if (float* number = Number(field)) {
        float lo, hi;
        Limits(field, lo, hi);
        *number = (std::max)(lo, (std::min)(hi, value));
    }
}

void W3dVideoModifier::Limits(int field, float& lo, float& hi) const {
    lo = 0; hi = 1;
    if (field >= MediaPoints) return;
    if (!field) W3dVideoEffectLimits(type, lo, hi);
    else if (field >= MediaInput && !NumberColor(field)) {
        if (shader == W3dGlitchSource()) hi = field == MediaInput ? 100 : 120;
        else { lo = -10000; hi = 10000; }
    } else if (field < MediaColor) {
        if (type == VideoMask) {
            if (field <= 2) { lo = -10; hi = 10; }
            else if (field == 3) { lo = -360; hi = 360; }
            else { lo = 0.01f; hi = 20; }
        } else if (type == VideoBloom && field == 4) { lo = 1; hi = 10; }
        else if (type == VideoBloom && field == 5) lo = -1;
        else if (type == VideoGrain && field == 1) { lo = 1; hi = 64; }
    }
}
const char* W3dVideoModifier::Label(int field) const {
    if (field >= MediaPoints) return field % 8 == 0 ? "Position" : type == VideoRamp ? "Color" : "Value";
    if (field == MediaEnabled) return "Enabled";
    if (field == MediaOption) return type == VideoBloom ? "Simplify in viewport" : "Color";
    if (field == MediaCanvas) return "Lock mask to canvas";
    if (field >= MediaInput) {
        const int i = (field - MediaInput) / 4;
        if (shader == W3dGlitchSource()) return i == 0 ? "Intensity (%)" : "Speed";
        return i < (int)inputs.size() ? inputs[i].name.c_str() : "";
    }
    if (field >= MediaColor) return type == VideoWhiteBalance ? "White Value" : type == VideoChroma ? "Key Color" : "Color";
    if (!field && type == VideoShader) return "Factor";
    if (!field) return type == VideoBloom || type == VideoGrain ? "Intensity" : "Amount";
    if (field > 5) return "";
    static const char* mask[] = {"Position X", "Position Y", "Rotation", "Scale X", "Scale Y"};
    static const char* bloom[] = {"Threshold", "Soft Knee", "Clamp", "Diffusion", "Anamorphic Ratio"};
    static const char* key[] = {"Tolerance", "Softness", "Despill", "", ""};
    return type == VideoMask ? mask[field - 1] : type == VideoBloom ? bloom[field - 1] :
           type == VideoChroma ? key[field - 1] : type == VideoGrain && field == 1 ? "Size" : "";
}

const W3dVideoModifier* W3dVideoChannel(const Object* object, int channel) {
    const W3dVideoModifierStack& stack = W3dVideoModifiers(object);
    for (size_t i = 0; i < stack.size(); ++i)
        if (stack[i].id == channel / MediaStride) return &stack[i];
    return NULL;
}
void W3dVideoAnimate(Object* object, int channel, float value) {
    if (const W3dVideoModifier* effect = W3dVideoChannel(object, channel))
        const_cast<W3dVideoModifier*>(effect)->Set(channel % MediaStride, value);
}

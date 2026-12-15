#ifndef W3D_CLIP_TIMING_H
#define W3D_CLIP_TIMING_H

namespace w3dEngine {
// Absolute mixer sample numbers. Signed values allow playback to begin halfway
// through a transition whose first sample predates the current audio session.
struct W3dClipFade {
    long long start, middle, end;
    W3dClipFade() : start(0), middle(0), end(0) {}
    float Gain(long long sample) const {
        if (sample <= start) return 0.0f;
        if (sample >= end) return 1.0f;
        if (sample < middle) return 0.5f * (float)(sample - start) / (float)(middle - start);
        return 0.5f + 0.5f * (float)(sample - middle) / (float)(end - middle);
    }
};

struct W3dClipTiming {
    long long end;
    W3dClipFade in, out;
    W3dClipTiming() : end(0) {}
    bool Fading(long long first, long long after) const {
        return (in.end > first && in.start < after) || (out.end > first && out.start < after);
    }
};

void W3dSoundClipVolume(int voice, float volume, const W3dClipTiming& timing);
}
#endif

#ifndef W3D_STRIP_H
#define W3D_STRIP_H

#include <string>
#include <vector>

class Object;
struct JVal;

// Frame intervals are half-open. Source and animation offset are independent of the strip length.
struct W3dStrip {
    int start, end, source, animationOffset, channel, fadeIn;
    float fade;
    bool outlinerOrder;
    bool detachedAudio;
    bool movieAudio;
    bool muted;
    bool hidden;
    bool adjustment;

    W3dStrip() : start(1), end(2), source(0), animationOffset(0), channel(1), fadeIn(0),
                 fade(0.5f), outlinerOrder(true), detachedAudio(false), movieAudio(false), muted(false), hidden(false), adjustment(false) {}
    bool Contains(float frame) const { return frame >= start && frame < end; }
};

struct W3dStripRow {
    Object* object;
    W3dStrip strip;
    W3dStripRow(Object* o, const W3dStrip& s) : object(o), strip(s) {}
};

const W3dStrip* W3dStripOf(const Object* object);
void W3dSetStrip(Object* object, const W3dStrip* strip);
void W3dReadStrip(Object* object, JVal* value);
std::string W3dStripJson(const W3dStrip& strip);
void W3dCollectStrips(Object* root, std::vector<W3dStripRow>& strips);
bool W3dStripVisible(const Object* object);
bool W3dStripVisibleBranch(const Object* object);
bool W3dStripIsImagePlane(const Object* object);
bool W3dStripCanOverlap(const Object* a, const Object* b);
// A shared start or end allows a full-width fade. Identical spans have no direction.
inline bool W3dStripPrecedes(const W3dStrip& a, const W3dStrip& b) {
    return a.start < b.start || (a.start == b.start && a.end < b.end);
}
inline bool W3dStripCrossfade(const W3dStrip& a, const W3dStrip& b) {
    return a.channel == b.channel && a.end > b.start && a.end <= b.end && W3dStripPrecedes(a, b);
}
float W3dStripFade(const W3dStrip& outgoing, const W3dStrip& incoming, float frame);
int W3dStripAnimationFrame(const Object* object, int frame);
bool W3dStripAny();
extern bool (*W3dStripReadAudio)(const std::string&, std::vector<unsigned char>&);
extern void (*W3dStripPrepareAudio)();

#endif

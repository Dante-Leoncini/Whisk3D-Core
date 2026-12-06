#include "ar/W3dPatternMarker.h"
#include "ar/W3dQrTracking.h"
#include <math.h>
#include <stdio.h>

namespace {
const int width = 480;
const int height = 360;
const float focal = height / (2.f * tanf(46.f * 3.14159265f / 360.f));

CameraBase LookAt(const Vector3& position) {
    CameraBase camera;
    camera.pos = position;
    const Vector3 back = position.Normalized();
    const Vector3 right = Vector3::Cross(Vector3(0, 1, 0), back).Normalized();
    const Vector3 up = Vector3::Cross(back, right);
    Matrix4 basis;
    for (int axis = 0; axis < 3; ++axis) {
        basis.m[axis] = right[axis];
        basis.m[4 + axis] = up[axis];
        basis.m[8 + axis] = back[axis];
    }
    camera.rot = Quaternion::FromMatrix(basis);
    return camera;
}

bool PrintedInk(int face, float u, float v, unsigned labels) {
    // Coordinates in millimetres from the unscaled printable net.
    if (u >= 10 && u < 38 && v >= 10 && v < 38)
        return !(u >= 17 && v >= 17 && v < 31 && (u < 24 || (u < 31 && v < 24)));
    if (!(labels & (1u << face)) || v < 3 || v >= 7) return false;
    const int codes[] = {3, 5, 6, 9, 10, 12};
    for (int i = 0; i < 4; ++i) {
        const float left = 10.7f + 7 * i;
        if ((codes[face] & (1 << i)) && u >= left && u < left + 5.6f) return true;
    }
    return false;
}

void RenderCube(const CameraBase& camera, unsigned labels, unsigned visible,
                std::vector<unsigned char>& gray, std::vector<unsigned char>& rgba,
                float frontScale = 1.f, unsigned shaded = 0,
                int mislabeled = -1, int readAs = -1) {
    // Axes of the printed net after folding. Positive v points down the print.
    const Vector3 normal[] = {Vector3(0,0,1), Vector3(1,0,0), Vector3(0,0,-1),
                              Vector3(-1,0,0), Vector3(0,1,0), Vector3(0,-1,0)};
    const Vector3 right[] = {Vector3(1,0,0), Vector3(0,0,-1), Vector3(-1,0,0),
                             Vector3(0,0,1), Vector3(1,0,0), Vector3(1,0,0)};
    const Vector3 down[] = {Vector3(0,-1,0), Vector3(0,-1,0), Vector3(0,-1,0),
                            Vector3(0,-1,0), Vector3(0,0,1), Vector3(0,0,-1)};
    gray.assign(width * height, 235);
    for (int face = 0; face < 6; ++face) {
        const float distance = normal[face].Dot(camera.pos) - 1.f;
        if (distance <= 0 || !(visible & (1u << face))) continue;
        for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
            const Vector3 ray = camera.rot * Vector3((x - width*.5f)/focal, (height*.5f - y)/focal, -1);
            const float towards = -ray.Dot(normal[face]);
            if (towards <= 0) continue;
            const Vector3 p = camera.pos + ray * (distance / towards) - normal[face];
            const float u = (p.Dot(right[face]) + 1.f) * 24.f;
            const float v = (p.Dot(down[face]) + 1.f) * 24.f;
            if (u < 0 || v < 0 || u >= 48 || v >= 48) continue;
            const float scale = face == 0 ? frontScale : 1.f;
            const bool ink = PrintedInk(face == mislabeled ? readAs : face,
                                        24.f + (u - 24.f) / scale,
                                        24.f + (v - 24.f) / scale, labels);
            const bool shadow = (shaded & (1u << face)) != 0;
            gray[y * width + x] = ink ? (shadow ? 12 : 24) : (shadow ? 72 : 250);
        }
    }
    rgba.assign(width * height * 4, 255);
    for (size_t i = 0; i < gray.size(); ++i)
        rgba[4*i] = rgba[4*i+1] = rgba[4*i+2] = gray[i];
}

bool CheckPose(const CameraBase& read, const CameraBase& expected) {
    const Quaternion& a = read.rot;
    const Quaternion& b = expected.rot;
    const float agreement = fabsf(a.x*b.x + a.y*b.y + a.z*b.z + a.w*b.w);
    const float distance = (read.pos + Vector3(0,1,0) - expected.pos).Length();
    printf("orientation %.5f, camera distance error %.3f\n", agreement, distance);
    return agreement > .995f && distance < .30f;
}

unsigned DetectedFaces(const std::vector<unsigned char>& gray) {
    W3dPatternMarker markers[W3dMaxVisibleCubeFaces];
    const int count = W3dFindPatternMarkers(gray, width, height, 0, markers);
    unsigned seen = 0;
    for (int i = 0; i < count; ++i)
        if (W3dIsCubeFace(markers[i].id)) seen |= 1u << (markers[i].id - W3dCubeFirstFace);
    return seen;
}
}

int main() {
    const unsigned all = (1u << 6) - 1;
    const unsigned threeFaces = (1u << 0) | (1u << 1) | (1u << 4);
    const CameraBase expected = LookAt(Vector3(3.7f, 3.0f, 5.f));
    std::vector<unsigned char> gray, rgba;
    RenderCube(expected, all, all, gray, rgba);
    const unsigned seen = DetectedFaces(gray);
    printf("detected cube faces: %u (expected %u)\n", seen, threeFaces);
    W3dQrTracking tracker;
    CameraBase found;
    bool passed = seen == threeFaces;
    if (tracker.Update(rgba, width, height, found)) passed = CheckPose(found, expected) && passed;
    else passed = false;

    // A biased measurement of the largest face should have less influence when
    // the other two faces contribute observations to the fit.
    W3dQrTracking frontOnly, allFaces;
    CameraBase frontPose, combinedPose;
    RenderCube(expected, all, 1u, gray, rgba, .9f);
    const bool trackedFront = frontOnly.Update(rgba, width, height, frontPose);
    RenderCube(expected, all, all, gray, rgba, .9f);
    const bool trackedCube = allFaces.Update(rgba, width, height, combinedPose);
    if (trackedFront && trackedCube) {
        const Vector3 origin = expected.pos - Vector3(0,1,0);
        const float singleError = (frontPose.pos - origin).Length();
        const float combinedError = (combinedPose.pos - origin).Length();
        printf("camera error with biased front: one face %.3f, three faces %.3f\n", singleError, combinedError);
        if (DetectedFaces(gray) != threeFaces || combinedError >= singleError * .9f) passed = false;
    } else {
        passed = false;
    }

    // Each face alone must recover the same physical axes, even on the lower half.
    const CameraBase otherSide = LookAt(Vector3(-3.7f, -3.0f, -5.f));
    for (int face = 0; face < 6; ++face) {
        const unsigned onlyFace = 1u << face;
        const CameraBase& expectedSide = (threeFaces & onlyFace) ? expected : otherSide;
        RenderCube(expectedSide, all, onlyFace, gray, rgba);
        W3dQrTracking single;
        const bool tracked = single.Update(rgba, width, height, found);
        printf("face %d: %s\n", face + 1, tracked ? "tracked" : "missing");
        if (DetectedFaces(gray) != onlyFace || !tracked || !CheckPose(found, expectedSide)) passed = false;
    }

    // A top-lit cube still has legible codes on its darker sides.
    RenderCube(expected, all, all, gray, rgba, 1.f, (1u << 0) | (1u << 1));
    const unsigned seenInShadow = DetectedFaces(gray);
    printf("detected in side shadow: %u (expected %u)\n", seenInShadow, threeFaces);
    W3dQrTracking mixedLight;
    if (seenInShadow != threeFaces || !mixedLight.Update(rgba, width, height, found) ||
        !CheckPose(found, expected)) passed = false;

    // The top and front can be covered, leaving only one dark lateral face.
    const CameraBase sideView = LookAt(Vector3(5.2f, .15f, .35f));
    RenderCube(sideView, all, 1u << 1, gray, rgba, 1.f, 1u << 1);
    W3dQrTracking sideOnly;
    if (DetectedFaces(gray) != (1u << 1) || !sideOnly.Update(rgba, width, height, found) ||
        !CheckPose(found, sideView)) passed = false;
    for (int i = 0; i < 6; ++i)
        if (!mixedLight.Update(rgba, width, height, found)) passed = false;
    if (!CheckPose(found, sideView)) passed = false;

    // Wrong label on the largest square: the two correctly decoded faces
    // agree on a cube, even on the first frame.
    W3dQrTracking consensus;
    RenderCube(expected, all, all, gray, rgba, 1.f, 0, 0, 2);
    if (!consensus.Update(rgba, width, height, found) || !CheckPose(found, expected))
        passed = false;

    // One stationary cube is uncovered face by face. A plausible wrong label
    // on the lateral face must not rotate the anchored model on later frames.
    W3dQrTracking handoff;
    RenderCube(expected, all, 1u, gray, rgba);
    if (!handoff.Update(rgba, width, height, found) || !CheckPose(found, expected))
        passed = false;
    RenderCube(expected, all, 1u << 1, gray, rgba, 1.f, 1u << 1, 1, 3);
    for (int i = 0; i < 5; ++i)
        if (!handoff.Update(rgba, width, height, found) || !CheckPose(found, expected))
            passed = false;
    RenderCube(expected, all, all, gray, rgba);
    if (DetectedFaces(gray) != threeFaces || !handoff.Update(rgba, width, height, found) ||
        !CheckPose(found, expected)) passed = false;

    // A frame with unreadable face labels must not permanently lock the cube to a plane.
    W3dQrTracking recovery;
    RenderCube(expected, 0, all, gray, rgba);
    const bool hadPlanarPose = recovery.Update(rgba, width, height, found);
    // The code on the largest square is still unreadable. The other faces can anchor the cube.
    RenderCube(expected, all & ~1u, all, gray, rgba);
    const bool recovered = recovery.Update(rgba, width, height, found);
    return hadPlanarPose && recovered && CheckPose(found, expected) && passed ? 0 : 1;
}

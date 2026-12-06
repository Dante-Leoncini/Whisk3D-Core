#include "ar/W3dQrTracking.h"
#include "ar/W3dPatternMarker.h"
#include "quirc.h"
#include <algorithm>
#include <math.h>

namespace {
const float kFov = 46.0f;
const float kPi = 3.14159265359f;
const float kMarkerMetres = 2.0f;
const int kScanLimit = 480;

struct ScanRect {
    int x, y, w, h;
};

void FillGray(const std::vector<unsigned char>& rgba, int width, int height, int scanW, int scanH,
              const ScanRect& rect, std::vector<unsigned char>& gray) {
    gray.resize((size_t)rect.w * rect.h);
    int sourceX[kScanLimit];
    for (int x = 0; x < rect.w; ++x) sourceX[x] = ((x + rect.x) * width / scanW) * 4;
    unsigned char* dst = &gray[0];
    for (int y = 0; y < rect.h; ++y) {
        const unsigned char* row = &rgba[(size_t)((y + rect.y) * height / scanH) * width * 4];
        for (int x = 0; x < rect.w; ++x) {
            const unsigned char* p = row + sourceX[x];
            *dst++ = (unsigned char)((77 * p[0] + 150 * p[1] + 29 * p[2]) >> 8);
        }
    }
}

ScanRect AroundMarker(const float corners[8], int w, int h) {
    float x0 = corners[0], x1 = corners[0], y0 = corners[1], y1 = corners[1];
    for (int i = 2; i < 8; i += 2) {
        x0 = std::min(x0, corners[i]); x1 = std::max(x1, corners[i]);
        y0 = std::min(y0, corners[i + 1]); y1 = std::max(y1, corners[i + 1]);
    }
    const int pad = std::max(12, (int)(std::max(x1 - x0, y1 - y0) * 0.5f));
    const int x = std::max(0, (int)x0 - pad), y = std::max(0, (int)y0 - pad);
    const ScanRect result = {x, y, std::min(w, (int)x1 + pad + 1) - x,
                                  std::min(h, (int)y1 + pad + 1) - y};
    return result;
}

// Faces are front, right, back, left, top, bottom in the marker's net.
const Vector3 kFaceNormal[W3dCubeFaceCount] = {
    Vector3(0,0,1), Vector3(1,0,0), Vector3(0,0,-1), Vector3(-1,0,0), Vector3(0,1,0), Vector3(0,-1,0)
};
const Vector3 kFaceRight[W3dCubeFaceCount] = {
    Vector3(1,0,0), Vector3(0,0,-1), Vector3(-1,0,0), Vector3(0,0,1), Vector3(1,0,0), Vector3(1,0,0)
};

void FromCubeFace(int face, CameraBase& camera) {
    const Vector3& normal = kFaceNormal[face];
    const Vector3& right = kFaceRight[face];
    const Vector3 down = Vector3::Cross(right, normal);
    Matrix4 faceToCube;
    for (int i = 0; i < 3; ++i) {
        faceToCube.m[i] = right[i];
        faceToCube.m[i + 4] = normal[i];
        faceToCube.m[i + 8] = down[i];
    }
    const Quaternion basis = Quaternion::FromMatrix(faceToCube);
    // The 28 mm marker sits at the center of a 48 mm face. The virtual
    // cube is two units across and its origin is at the cube's center.
    camera.pos = normal + basis * (camera.pos * (28.0f / 48.0f));
    camera.rot = basis * camera.rot;
}

float RotationAgreement(const Quaternion& a, const Quaternion& b) {
    return fabsf(a.w*b.w + a.x*b.x + a.y*b.y + a.z*b.z);
}

bool ConsistentCubePose(const CameraBase& reference, const CameraBase& next) {
    return RotationAgreement(reference.rot,next.rot) > .85f &&
        (reference.pos - next.pos).Length() < .4f * reference.pos.Length() + .25f;
}

struct MarkerCorner {
    Vector3 world;
    float x, y, weight;
};

struct CubeObservation {
    int face;
    float area;
    CameraBase plane;
    CameraBase cube;
    MarkerCorner corners[4];
};

void SetFace(CubeObservation& observation, int face) {
    observation.face = face;
    observation.cube = observation.plane;
    FromCubeFace(face, observation.cube);
    const Vector3& normal = kFaceNormal[face];
    const Vector3& right = kFaceRight[face];
    const Vector3 down = Vector3::Cross(right, normal);
    const float half = 28.0f / 48.0f;
    for (int i = 0; i < 4; ++i)
        observation.corners[i].world = normal + right * ((i == 1 || i == 2) ? half : -half)
                                             + down * (i >= 2 ? half : -half);
}

bool SolvePoseStep(float system[6][7]) {
    for (int i=0; i<6; ++i) {
        int pivot = i;
        for (int j=i+1; j<6; ++j)
            if (fabsf(system[j][i]) > fabsf(system[pivot][i])) pivot = j;
        if (fabsf(system[pivot][i]) < 1e-7f) return false;
        for (int k=i; k<7; ++k) std::swap(system[i][k],system[pivot][k]);
        const float divisor = system[i][i];
        for (int k=i; k<7; ++k) system[i][k] /= divisor;
        for (int j=0; j<6; ++j) {
            if (j == i) continue;
            const float factor = system[j][i];
            for (int k=i; k<7; ++k) system[j][k] -= factor * system[i][k];
        }
    }
    return true;
}

float PoseError(const CameraBase& camera, const MarkerCorner* corners, int count) {
    const Matrix4 view = camera.ViewMatrix();
    float error = 0;
    for (int i=0; i<count; ++i) {
        const Vector3 p = view * corners[i].world;
        if (p.z >= -.02f) return 1e10f;
        const float x = corners[i].x + p.x / p.z, y = corners[i].y + p.y / p.z;
        error += corners[i].weight * (x*x + y*y);
    }
    return error;
}

float FaceErrorPixels(const CameraBase& pose, const CubeObservation& face, float focal) {
    // A pose cannot observe a marker on the back of a face.
    if (kFaceNormal[face.face].Dot(pose.pos) <= 1.0f) return 1e6f;
    return sqrtf(PoseError(pose, face.corners, 4) / (4.f * face.corners[0].weight)) * focal;
}

// Refine the pose against the observed marker corners.
// The small image-space solve is bounded, including on old phones.
void RefinePose(CameraBase& camera, const MarkerCorner* corners, int count, float focal) {
    float error = PoseError(camera, corners, count);
    for (int iteration=0; iteration<4; ++iteration) {
        const Matrix4 view = camera.ViewMatrix();
        float system[6][7] = {};
        for (int i=0; i<count; ++i) {
            const Vector3 p = view * corners[i].world;
            if (p.z >= -.02f) return;
            const float inv = -1.0f / p.z, u = p.x * inv, v = p.y * inv;
            const float errX = corners[i].x - u, errY = corners[i].y - v;
            const float delta = focal * std::max(fabsf(errX),fabsf(errY));
            const float weight = corners[i].weight / std::max(1.f, delta / 3.f);
            const float dx[] = {inv,0,u*inv, u*v,-1-u*u,-v};
            const float dy[] = {0,inv,v*inv, 1+v*v,-u*v,u};
            for (int j=0; j<6; ++j) {
                for (int k=0; k<6; ++k) system[j][k] += weight * (dx[j]*dx[k] + dy[j]*dy[k]);
                system[j][6] += weight * (dx[j]*errX + dy[j]*errY);
            }
        }
        for (int i=0; i<6; ++i) system[i][i] += .0001f;
        if (!SolvePoseStep(system)) return;
        const Vector3 translation(system[0][6],system[1][6],system[2][6]);
        const Vector3 rotation(system[3][6],system[4][6],system[5][6]);
        const float step = .5f / std::max(1.0f, rotation.Length() * 4.0f);
        const Quaternion delta(1,rotation.x*step,rotation.y*step,rotation.z*step);
        CameraBase next = camera;
        next.rot = (camera.rot * delta.Normalized().Inverted()).Normalized();
        next.pos -= next.rot * (translation * (step * 2.0f));
        const float nextError = PoseError(next, corners, count);
        if (nextError >= error) break;
        camera = next;
        error = nextError;
    }
}

void StabilizePose(const CameraBase* previous, CameraBase& next, const MarkerCorner* corners,
                   int count, float focal, float scanFocal) {
    if (!previous) {
        RefinePose(next, corners, count, focal);
        return;
    }
    float totalWeight = 0;
    for (int i=0; i<count; ++i) totalWeight += corners[i].weight;
    const float toScanPixels = scanFocal / sqrtf(totalWeight);
    const float oldError = PoseError(*previous, corners, count);
    const float oldRms = sqrtf(oldError) * toScanPixels;
    const float deadBand = count == 4 ? 1.15f : .85f;
    // Keep the anchored model steady when the old pose already fits the image.
    // This also covers a face briefly dropping out of a multi-face solve.
    if (oldRms < deadBand) {
        next = *previous;
        return;
    }

    const float independentError = PoseError(next, corners, count);
    if (oldRms < 14.f) {
        CameraBase fromPrevious = *previous;
        RefinePose(fromPrevious, corners, count, focal);
        const float continuedError = PoseError(fromPrevious, corners, count);
        // A near-frontal or distant square can have two plausible poses.
        // Prefer the continuation when their reprojection errors are close.
        if (continuedError <= independentError + .35f / (toScanPixels * toScanPixels))
            next = fromPrevious;
        else RefinePose(next, corners, count, focal);
    } else {
        RefinePose(next, corners, count, focal);
    }

    const float newError = PoseError(next, corners, count);
    const float motion = sqrtf(std::max(0.0f, oldError - newError)) * toScanPixels;
    if (motion < deadBand || (sqrtf(newError) * toScanPixels > 3.0f && newError > oldError * .45f)) {
        next = *previous;
        return;
    }
    // Slow in the noise band and quick when the projected corners really move.
    const float gain = .12f + .76f * std::min(1.f, (motion - deadBand) / 6.f);
    const Vector3 oldCenter = previous->rot.Inverted() * -previous->pos;
    const Vector3 newCenter = next.rot.Inverted() * -next.pos;
    const Vector3 center = oldCenter * (1.f - gain) + newCenter * gain;
    next.rot = Quaternion::Slerp(previous->rot, next.rot, gain);
    next.pos = next.rot * -center;
}

bool FitCube(CubeObservation* faces, int count, const CameraBase* previous,
             float focal, float scanFocal, CameraBase& pose) {
    if (!count) return false;
    if (previous) {
        for (int i = 0; i < count; ++i) {
            CubeObservation& face = faces[i];
            // On a handoff, glare can change two bits of the label while the
            // outline still reprojects on a face we already know.
            if (FaceErrorPixels(*previous, face, scanFocal) < 7.f) continue;
            CubeObservation alternative = face;
            int bestFace = face.face;
            float bestError = 4.f;
            for (int candidate = 0; candidate < W3dCubeFaceCount; ++candidate) {
                if (candidate == face.face) continue;
                SetFace(alternative, candidate);
                const float error = FaceErrorPixels(*previous, alternative, scanFocal);
                if (error < bestError) { bestError = error; bestFace = candidate; }
            }
            if (bestFace != face.face) SetFace(face, bestFace);
        }
    }

    // Consider every decoded face as a seed. The projected pixels, not the
    // largest marker's label, decide which other faces are on the same cube.
    int bestCount = 0;
    float bestScore = 1e20f;
    unsigned bestMask = 0;
    for (int seed = 0; seed < count + (previous ? 1 : 0); ++seed) {
        const CameraBase& candidate = seed < count ? faces[seed].cube : *previous;
        unsigned ids = 0, mask = 0;
        int support = 0;
        float score = 0, weight = 0;
        for (int i = 0; i < count; ++i) {
            const unsigned id = 1u << faces[i].face;
            const float error = FaceErrorPixels(candidate, faces[i], scanFocal);
            const float limit = 5.f + .12f * sqrtf(faces[i].area);
            if ((ids & id) || error > limit) continue;
            ids |= id;
            mask |= 1u << i;
            ++support;
            score += faces[i].area * error * error;
            weight += faces[i].area;
        }
        if (!support) continue;
        score /= weight;
        if (previous) score += .1f * (1.f - RotationAgreement(previous->rot, candidate.rot));
        if (support > bestCount || (support == bestCount && score < bestScore)) {
            bestCount = support;
            bestScore = score;
            bestMask = mask;
            pose = candidate;
        }
    }
    if (!bestCount) return false;

    MarkerCorner corners[4 * W3dMaxVisibleCubeFaces];
    int used = 0;
    float totalArea = 0;
    const CameraBase reference = pose;
    for (int i = 0; i < count; ++i) {
        if (!(bestMask & (1u << i))) continue;
        const CubeObservation& face = faces[i];
        for (int k = 0; k < 4; ++k) corners[used++] = face.corners[k];
        if (!ConsistentCubePose(reference, face.cube)) continue;
        const float gain = face.area / (totalArea + face.area);
        pose.pos = pose.pos * (1.f - gain) + face.cube.pos * gain;
        pose.rot = Quaternion::Slerp(pose.rot, face.cube.rot, gain);
        totalArea += face.area;
    }
    // A large or oblique face can give a biased independent pose. Keep the
    // seed if the average starts further from the common corner observations.
    if (PoseError(pose, corners, used) > PoseError(reference, corners, used)) pose = reference;
    StabilizePose(previous, pose, corners, used, focal, scanFocal);
    return true;
}

void StabilizePlane(const CameraBase* previous, CameraBase& pose, const float xy[8],
                    int width, int height, int scanHeight) {
    const float focal = height / (2.0f * tanf(kFov * kPi / 360.0f));
    const float half = kMarkerMetres * .5f;
    MarkerCorner points[4];
    for (int i=0; i<4; ++i) {
        points[i].world = Vector3((i==1 || i==2) ? half : -half,0, i>=2 ? half : -half);
        points[i].x = (xy[2*i] - width*.5f) / focal;
        points[i].y = (height*.5f - xy[2*i+1]) / focal;
        points[i].weight = 1.f;
    }
    StabilizePose(previous, pose, points, 4, focal, focal * scanHeight / height);
}

void CubeBounds(const CameraBase& camera, int width, int height, int w, int h, float corners[8]) {
    const Matrix4 view = camera.ViewMatrix();
    const float focal = height / (2.0f * tanf(camera.fov * kPi / 360.0f));
    float minX = (float)(w - 1), minY = (float)(h - 1), maxX = 0, maxY = 0;
    for (int i = 0; i < 8; ++i) {
        const Vector3 point = view * Vector3(i & 1 ? 1 : -1, i & 2 ? 1 : -1, i & 4 ? 1 : -1);
        if (point.z > -.05f) {
            minX = minY = 0; maxX = (float)(w - 1); maxY = (float)(h - 1);
            break;
        }
        const float x = (width * .5f - point.x * focal / point.z) * w / width;
        const float y = (height * .5f + point.y * focal / point.z) * h / height;
        minX = std::min(minX, x); minY = std::min(minY, y);
        maxX = std::max(maxX, x); maxY = std::max(maxY, y);
    }
    const float bounds[] = {std::max(0.f,minX), std::max(0.f,minY),
                            std::min((float)(w-1),maxX), std::min((float)(h-1),maxY)};
    for (int i = 0; i < 8; ++i) corners[i] = bounds[i % 4];
}

float Area(const quirc_code& code) {
    float area = 0;
    for (int i = 0; i < 4; ++i) {
        const quirc_point& a = code.corners[i];
        const quirc_point& b = code.corners[(i + 1) % 4];
        area += (float)a.x * b.y - (float)a.y * b.x;
    }
    return area * 0.5f;
}

int Hamming(const quirc_code& code, const std::vector<unsigned char>& fingerprint) {
    int distance = 0;
    for (size_t i = 0; i < fingerprint.size(); ++i) {
        unsigned int diff = code.cell_bitmap[i] ^ fingerprint[i];
        while (diff) { ++distance; diff &= diff - 1; }
    }
    return distance;
}
}

bool W3dQrCameraPose(const float corners[8], int width, int height, CameraBase& camera) {
    if (width < 1 || height < 1) return false;
    // Normalize by the estimated camera focal length, with square pixels.
    const float f = height / (2.0f * tanf(kFov * kPi / 360.0f));
    float x[4], y[4];
    for (int i = 0; i < 4; ++i) {
        x[i] = (corners[i * 2] - width * 0.5f) / f;
        y[i] = (height * 0.5f - corners[i * 2 + 1]) / f;
    }

    // Projective transform from a unit square, with row zero at its top.
    const float dx1 = x[1] - x[2], dx2 = x[3] - x[2], dx3 = x[0] - x[1] + x[2] - x[3];
    const float dy1 = y[1] - y[2], dy2 = y[3] - y[2], dy3 = y[0] - y[1] + y[2] - y[3];
    const float determinant = dx1 * dy2 - dx2 * dy1;
    if (!(fabsf(determinant) > 1e-6f)) return false;
    const float g = (dx3 * dy2 - dx2 * dy3) / determinant;
    const float h = (dx1 * dy3 - dx3 * dy1) / determinant;
    const Vector3 colX(x[1] - x[0] + g * x[1], y[1] - y[0] + g * y[1], -g);
    const Vector3 colY(x[0] - x[3] - h * x[3], y[0] - y[3] - h * y[3], h);
    const float lenX = colX.Length(), lenY = colY.Length();
    if (!(lenX > 1e-4f && lenY > 1e-4f && lenX < lenY * 2.0f && lenY < lenX * 2.0f)) return false;

    // Remove shear from the noisy corners before turning the pose into a camera.
    const Vector3 right = colX * (1.0f / lenX);
    const Vector3 normal = Vector3::Cross(right, colY).Normalized();
    if (!(normal.z > 0.03f)) return false;
    const Vector3 up = Vector3::Cross(normal, right);
    const Vector3 origin = (Vector3(x[0], y[0], -1.0f) + (colX - colY) * 0.5f) * (2.0f * kMarkerMetres / (lenX + lenY));
    if (!(origin.z < -0.02f)) return false;
    Matrix4 rotation;
    // Whisk3D's floor is XZ. World Y points out of the printed surface;
    // world Z follows the marker from its top row toward its bottom row.
    for (int i = 0; i < 3; ++i) {
        rotation.m[i] = right[i];
        rotation.m[i + 4] = normal[i];
        rotation.m[i + 8] = -up[i];
    }
    camera.rot = Quaternion::FromMatrix(rotation).Inverted();
    camera.pos = camera.rot * -origin;
    camera.fov = kFov;
    camera.nearZ = 0.02f;
    camera.farZ = 1000.0f;
    return true;
}

W3dQrTracking::W3dQrTracking() : scanner(NULL), scanW(0), scanH(0), modules(0), patternId(0),
    lastScanW(0), lastScanH(0), idleFrames(0), missingFrames(0), plainFrames(0), hasPose(false), hasPendingRotation(false) {}
W3dQrTracking::~W3dQrTracking() { if (scanner) quirc_destroy(scanner); }

bool W3dQrTracking::TrackQr(int w, int h, int width, int height, const CameraBase* previous, CameraBase& bestPose) {
    if (!scanner) scanner = quirc_new();
    if (!scanner) return false;
    if (scanW != w || scanH != h) {
        if (quirc_resize(scanner, w, h) < 0) return false;
        scanW = w;
        scanH = h;
    }
    std::copy(gray.begin(), gray.end(), quirc_begin(scanner, NULL, NULL));
    quirc_end(scanner);
    quirc_code code;
    int bestModules = 0, bestDistance = 0;
    float bestArea = 0.0f;
    float bestCorners[8];
    for (int i = 0, count = quirc_count(scanner); i < count; ++i) {
        quirc_extract(scanner, i, &code);
        if (code.size < 21 || code.size > QUIRC_MAX_GRID_SIZE || (modules && code.size != modules)) continue;
        const int distance = modules ? Hamming(code, fingerprint) : 0;
        if (modules && distance > modules * modules / 10) continue;
        const float area = Area(code);
        if (area < 24.0f * 24.0f || (bestModules && (distance > bestDistance || (distance == bestDistance && area <= bestArea)))) continue;
        float corners[8];
        for (int k = 0; k < 4; ++k) {
            corners[k * 2] = (float)code.corners[k].x * width / w;
            corners[k * 2 + 1] = (float)code.corners[k].y * height / h;
        }
        CameraBase pose;
        if (!W3dQrCameraPose(corners, width, height, pose)) continue;
        bestPose = pose;
        std::copy(corners, corners + 8, bestCorners);
        bestArea = area;
        bestDistance = distance;
        bestModules = code.size;
        if (!modules) fingerprint.assign(code.cell_bitmap, code.cell_bitmap + (code.size * code.size + 7) / 8);
    }
    if (!bestModules) return false;
    modules = bestModules;
    StabilizePlane(previous,bestPose,bestCorners,width,height,h);
    return true;
}

bool W3dQrTracking::TrackPattern(const std::vector<unsigned char>& rgba, int w, int h,
                                int width, int height, const CameraBase* previous, CameraBase& pose) {
    const ScanRect full = {0, 0, w, h};
    // While tracking a plain square, periodically look beyond it for cube faces.
    const bool searchFullFrame = patternId == W3dPlainMarker && plainFrames++ % 8 == 0;
    ScanRect rect = !searchFullFrame && lastScanW == w && lastScanH == h ? AroundMarker(lastCorners, w, h) : full;
    for (;;) {
        FillGray(rgba, width, height, w, h, rect, gray);
        W3dPatternMarker markers[W3dMaxVisibleCubeFaces];
        const int count = W3dFindPatternMarkers(gray, rect.w, rect.h, patternId, markers);
        // A crop around the provisional square may exclude the other faces.
        if (count && W3dIsCubeFace(markers[0].id) && patternId != W3dCubeLock &&
            (rect.w != w || rect.h != h)) {
            rect = full;
            continue;
        }
        CubeObservation observations[W3dMaxVisibleCubeFaces];
        int observed = 0;
        const float focal = height / (2.0f * tanf(kFov * kPi / 360.0f));
        for (int markerIndex = 0; markerIndex < count; ++markerIndex) {
            W3dPatternMarker& marker = markers[markerIndex];
            float projected[8];
            for (int i = 0; i < 8; i += 2) {
                marker.corners[i] += rect.x;
                marker.corners[i + 1] += rect.y;
                projected[i] = marker.corners[i] * width / w;
                projected[i + 1] = marker.corners[i + 1] * height / h;
            }
            CameraBase candidate;
            if (!W3dQrCameraPose(projected, width, height, candidate)) continue;
            if (!W3dIsCubeFace(marker.id)) {
                pose = candidate;
                StabilizePlane(previous,pose,projected,width,height,h);
                std::copy(marker.corners, marker.corners + 8, lastCorners);
                lastScanW = w;
                lastScanH = h;
                patternId = marker.id;
                return true;
            }
            CubeObservation& face = observations[observed++];
            face.area = marker.area;
            face.plane = candidate;
            SetFace(face, marker.id - W3dCubeFirstFace);
            for (int i=0; i<4; ++i) {
                MarkerCorner& observation = face.corners[i];
                observation.x = (projected[2*i] - width*.5f) / focal;
                observation.y = (height*.5f - projected[2*i+1]) / focal;
                observation.weight = sqrtf(face.area) / 50.0f;
            }
        }
        // A planar anchor uses a different origin, scale and axes.
        const CameraBase* previousCube = patternId == W3dCubeLock ? previous : NULL;
        if (FitCube(observations, observed, previousCube, focal, focal * h / height, pose)) {
            CubeBounds(pose, width, height, w, h, lastCorners);
            lastScanW = w;
            lastScanH = h;
            patternId = W3dCubeLock;
            return true;
        }
        // A fast move may carry the marker or the cube outside the last region.
        if (rect.w == w && rect.h == h) return false;
        rect = full;
    }
}

bool W3dQrTracking::Update(const std::vector<unsigned char>& rgba, int width, int height, CameraBase& camera) {
    if (width <= 0 || height <= 0 || rgba.size() != (size_t)width * height * 4) return false;
    const int longest = std::max(width, height);
    const int w = longest > kScanLimit ? std::max(1, width * kScanLimit / longest) : width;
    const int h = longest > kScanLimit ? std::max(1, height * kScanLimit / longest) : height;
    const CameraBase* previous = hasPose && missingFrames < 4 ? &lastPose : NULL;
    const bool wasCube = patternId == W3dCubeLock;
    CameraBase bestPose;
    if (modules) {
        const ScanRect full = {0, 0, w, h};
        FillGray(rgba, width, height, w, h, full, gray);
    }
    bool found = !modules && TrackPattern(rgba, w, h, width, height, previous, bestPose);
    // Keep standard QR compatibility without running its scanner for every
    // untracked frame. Once a marker is chosen, only its detector is used.
    if (!found && !patternId && (modules || idleFrames++ % 4 == 0))
        found = TrackQr(w, h, width, height, previous, bestPose);
    if (!found) {
        if (missingFrames < 4) ++missingFrames;
        hasPendingRotation = false;
        return false;
    }
    // A noisy block on the cube can briefly make a face look like another
    // one. Confirm a jump of about 35 degrees with the next observation.
    const bool largeRotation = previous && wasCube && patternId == W3dCubeLock &&
        RotationAgreement(previous->rot,bestPose.rot) < .955f;
    if (largeRotation && (!hasPendingRotation || RotationAgreement(pendingRotation,bestPose.rot) < .964f)) {
        pendingRotation = bestPose.rot;
        hasPendingRotation = true;
        bestPose = *previous;
    } else {
        hasPendingRotation = false;
    }
    lastPose = bestPose;
    camera = bestPose;
    // The fit and its history use the cube center. Publish Y = 0 at the
    // center of the printed top face so the scene floor rests on it.
    if (patternId == W3dCubeLock) camera.pos.y -= 1.0f;
    missingFrames = 0;
    hasPose = true;
    return true;
}

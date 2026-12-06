#include "ar/W3dPatternMarker.h"
#include <algorithm>
#include <math.h>

namespace {
struct Point {
    Point(int px, int py) : x(px), y(py) {}
    bool operator<(const Point& p) const { return x < p.x || (x == p.x && y < p.y); }
    int x, y;
};

int Cross(const Point& a, const Point& b, const Point& c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

struct Run {
    int left, right, y;
};

// Flood horizontal runs to avoid one queue entry and four lookups per dark pixel.
Run TakeRun(std::vector<unsigned char>& mask, int w, int x, int y) {
    const size_t row = (size_t)y * w;
    Run run = {x, x, y};
    while (run.left > 0 && mask[row + run.left - 1]) --run.left;
    while (run.right + 1 < w && mask[row + run.right + 1]) ++run.right;
    std::fill(mask.begin() + row + run.left, mask.begin() + row + run.right + 1, 0);
    return run;
}

// The extreme pixels of each occupied row suffice to recover the outer hull.
void Quad(std::vector<Point>& points, std::vector<Point>& hull) {
    std::sort(points.begin(), points.end());
    hull.clear();
    for (size_t i = 0; i < points.size(); ++i) {
        while (hull.size() >= 2 && Cross(hull[hull.size() - 2], hull.back(), points[i]) <= 0) hull.pop_back();
        hull.push_back(points[i]);
    }
    const size_t lower = hull.size();
    for (int i = (int)points.size() - 2; i >= 0; --i) {
        while (hull.size() > lower && Cross(hull[hull.size() - 2], hull.back(), points[i]) <= 0) hull.pop_back();
        hull.push_back(points[i]);
    }
    hull.pop_back();
    while (hull.size() > 4) {
        size_t least = 0;
        int smallest = 0;
        for (size_t i = 0, n = hull.size(); i < n; ++i) {
            const int area = Cross(hull[(i + n - 1) % n], hull[i], hull[(i + 1) % n]);
            if (i == 0 || area < smallest) { smallest = area; least = i; }
        }
        hull.erase(hull.begin() + least);
    }
}

int Threshold(const int count[256], int last) {
    int pixels = 0, total = 0;
    for (int i = 0; i <= last; ++i) {
        pixels += count[i];
        total += i * count[i];
    }
    float best = 0.0f;
    int cut = -1, weight = 0, sum = 0;
    for (int i = 0; i < last; ++i) {
        weight += count[i];
        sum += i * count[i];
        const int rest = pixels - weight;
        if (!weight || !rest) continue;
        const float delta = (float)sum / weight - (float)(total - sum) / rest;
        const float separation = delta * delta * weight * rest;
        if (separation > best) { best = separation; cut = i; }
    }
    return cut;
}

struct Sample {
    Sample(const float corners[8], int first) {
        const float* a = corners + 2 * first;
        const float* b = corners + 2 * ((first + 1) % 4);
        const float* c = corners + 2 * ((first + 2) % 4);
        const float* d = corners + 2 * ((first + 3) % 4);
        x = a[0]; y = a[1];
        const float dx1 = b[0] - c[0], dx2 = d[0] - c[0], dx3 = a[0] - b[0] + c[0] - d[0];
        const float dy1 = b[1] - c[1], dy2 = d[1] - c[1], dy3 = a[1] - b[1] + c[1] - d[1];
        const float det = dx1 * dy2 - dx2 * dy1;
        g = (dx3 * dy2 - dx2 * dy3) / det;
        h = (dx1 * dy3 - dx3 * dy1) / det;
        xu = b[0] - x + g * b[0]; xv = d[0] - x + h * d[0];
        yu = b[1] - y + g * b[1]; yv = d[1] - y + h * d[1];
    }
    int At(float u, float v, const std::vector<unsigned char>& gray, int w, int ht, int cut) const {
        const float scale = 1.0f + u * g + v * h;
        if (scale < 0.1f) return -1;
        const float px = (x + u * xu + v * xv) / scale;
        const float py = (y + u * yu + v * yv) / scale;
        if (px < 0 || py < 0 || px + 0.5f >= w || py + 0.5f >= ht) return -1;
        return gray[(int)(py + 0.5f) * w + (int)(px + 0.5f)] <= cut;
    }
    float x, y, xu, xv, yu, yv, g, h;
};

struct Edge {
    float x, y, offset;
};

Edge FitEdge(const Point& a, const Point& b, const std::vector<Point>& outline) {
    const float length = sqrtf((float)((a.x-b.x)*(a.x-b.x) + (a.y-b.y)*(a.y-b.y)));
    const float tx = (b.x-a.x) / length, ty = (b.y-a.y) / length;
    const float nx = ty, ny = -tx;
    float totalT=0, totalN=0, totalTT=0, totalTN=0;
    int samples=0;
    for (size_t i=0; i<outline.size(); ++i) {
        const float x = outline[i].x-a.x, y = outline[i].y-a.y;
        const float t = x*tx + y*ty, n = x*nx + y*ny;
        if (t < .12f*length || t > .88f*length || fabsf(n) > 2.2f) continue;
        totalT += t; totalN += n; totalTT += t*t; totalTN += t*n;
        ++samples;
    }
    float intercept=0, slope=0;
    const float denom = samples*totalTT - totalT*totalT;
    if (samples >= 3 && denom > .001f) {
        slope = (samples*totalTN - totalT*totalN) / denom;
        intercept = (totalN - slope*totalT) / samples;
    }
    Edge line = {nx - slope*tx, ny - slope*ty, 0};
    line.offset = line.x*a.x + line.y*a.y + intercept + .45f;
    return line;
}

void RefineCorners(const std::vector<Point>& quad, const std::vector<Point>& outline, float refined[8]) {
    Edge lines[4];
    for (int i=0; i<4; ++i) lines[i] = FitEdge(quad[i], quad[(i+1)%4], outline);
    for (int i=0; i<4; ++i) {
        const Edge& a = lines[(i+3)%4];
        const Edge& b = lines[i];
        const float det = a.x*b.y - a.y*b.x;
        const float x = (a.offset*b.y - a.y*b.offset) / det;
        const float y = (a.x*b.offset - a.offset*b.x) / det;
        const bool good = fabsf(det) > .05f && fabsf(x-quad[i].x) < 3.5f && fabsf(y-quad[i].y) < 3.5f;
        refined[2*i] = good ? x : (float)quad[i].x;
        refined[2*i+1] = good ? y : (float)quad[i].y;
    }
}

int CubeFaceAt(const Sample& sample, const std::vector<unsigned char>& gray, int w, int h, int cut, float row) {
    int bits = 0, gap = 0, margin = 0;
    for (int i = 0; i < 4; ++i) {
        const float u = (2*i + 1) * .125f;
        const int bit = sample.At(u, row, gray, w, h, cut);
        if (bit < 0) return 0;
        if (bit) bits |= 1 << i;
        gap += sample.At(u, row + .115f, gray, w, h, cut) == 0;
        margin += sample.At(u, row - .115f, gray, w, h, cut) == 0;
    }
    if (gap < 3 || margin < 2) return 0;
    // Every face uses two of the four blocks. A single bad bit can't turn a
    // readable face into a different one. Order matches the printable net.
    static const int codes[W3dCubeFaceCount] = {3, 5, 6, 9, 10, 12};
    for (int i = 0; i < W3dCubeFaceCount; ++i) if (codes[i] == bits) return W3dCubeFirstFace + i;
    return 0;
}

int CubeFace(const Sample& sample, const std::vector<unsigned char>& gray, int w, int h, int cut) {
    static const float rows[] = {-.18f, -.215f, -.15f, -.245f};
    for (size_t i=0; i<sizeof(rows)/sizeof(rows[0]); ++i) {
        const int id = CubeFaceAt(sample, gray, w, h, cut, rows[i]);
        if (id) return id;
    }
    return 0;
}

int Match(const float corners[8], const std::vector<unsigned char>& gray, int w, int h,
          int cut, int wanted, int& first) {
    for (int rot = 0; rot < 4; ++rot) {
        const Sample sample(corners, rot);
        // Four cells across. The inner white L determines the orientation.
        if (sample.At(.375f, .375f, gray, w, h, cut) != 0 || sample.At(.625f, .375f, gray, w, h, cut) != 0 ||
            sample.At(.375f, .625f, gray, w, h, cut) != 0 || sample.At(.625f, .625f, gray, w, h, cut) != 1) continue;
        int ring = 0;
        for (int i = 0; i < 4; ++i) {
            const float u = (2*i + 1) * .125f;
            ring += sample.At(u, .125f, gray, w, h, cut) == 1;
            ring += sample.At(u, .875f, gray, w, h, cut) == 1;
            if (i == 0 || i == 3) {
                ring += sample.At(u, .375f, gray, w, h, cut) == 1;
                ring += sample.At(u, .625f, gray, w, h, cut) == 1;
            }
        }
        if (ring < 10) continue;
        if (wanted == W3dCubeLock) {
            const int face = CubeFace(sample, gray, w, h, cut);
            if (face) { first = rot; return face; }
            continue;
        }
        // Some S60 templates have four ID bits under the square. The white L
        // already fixes its rotation, so a plain square needs no extra row.
        int id = 0, gap = 0, readable = 0;
        for (int i = 0; i < 4; ++i) {
            const float u = .11f + .24f * i;
            gap += sample.At(u, 1.08f, gray, w, h, cut) == 0;
            const int bit = sample.At(u, 1.34f, gray, w, h, cut);
            readable += bit >= 0;
            if (bit == 1) id |= 1 << i;
        }
        static const int valid = (1 << 1) | (1 << 6) | (1 << 8) | (1 << 9) | (1 << 11) | (1 << 13) | (1 << 15);
        if (gap < 3 || readable != 4 || !(valid & (1 << id))) id = W3dPlainMarker;
        if (id == W3dPlainMarker) {
            const int outside = (sample.At(.5f, -.1f, gray, w, h, cut) == 0) +
                                (sample.At(.5f, 1.1f, gray, w, h, cut) == 0) +
                                (sample.At(-.1f, .5f, gray, w, h, cut) == 0) +
                                (sample.At(1.1f, .5f, gray, w, h, cut) == 0);
            if (outside < 2) continue;
        }
        if (wanted && wanted != W3dPlainMarker && id != W3dPlainMarker && id != wanted) continue;
        first = rot;
        return wanted ? wanted : id;
    }
    return 0;
}

void ScanMarkers(const std::vector<unsigned char>& gray, int width, int height, int cut,
                 int lockedId, bool findCube, W3dPatternMarker cube[W3dCubeFaceCount],
                 W3dPatternMarker& planar) {
    const int minSide = 5;
    const int count = width * height;
    std::vector<unsigned char> mask(count);
    for (int i = 0; i < count; ++i) mask[i] = gray[i] <= cut;
    const int minArea = 2 * 40;
    std::vector<Run> runs;
    std::vector<int> left(height), right(height);
    std::vector<int> top(width), bottom(width);
    std::vector<Point> outline, hull;
    for (int i = 0; i < count; ++i) {
        if (!mask[i]) continue;
        runs.clear();
        runs.push_back(TakeRun(mask, width, i % width, i / width));
        int ymin = height, ymax = 0, xmin = width, xmax = 0, dark = 0;
        for (size_t j = 0; j < runs.size(); ++j) {
            const Run run = runs[j];
            xmin = std::min(xmin, run.left); xmax = std::max(xmax, run.right);
            ymin = std::min(ymin, run.y); ymax = std::max(ymax, run.y);
            dark += run.right - run.left + 1;
            for (int dy = -1; dy <= 1; dy += 2) {
                const int y = run.y + dy;
                if (y < 0 || y >= height) continue;
                for (int x = run.left; x <= run.right; ++x) {
                    if (!mask[y * width + x]) continue;
                    const Run next = TakeRun(mask, width, x, y);
                    runs.push_back(next);
                    x = next.right;
                }
            }
        }
        if (dark < 32 || xmin == 0 || ymin == 0 || xmax == width-1 || ymax == height-1 ||
            xmax-xmin < minSide || ymax-ymin < minSide || 2*(xmax-xmin)*(ymax-ymin) <= minArea) continue;
        std::fill(left.begin() + ymin, left.begin() + ymax + 1, width);
        std::fill(right.begin() + ymin, right.begin() + ymax + 1, -1);
        for (size_t j = 0; j < runs.size(); ++j) {
            const Run& run = runs[j];
            left[run.y] = std::min(left[run.y], run.left);
            right[run.y] = std::max(right[run.y], run.right);
        }
        outline.clear();
        for (int y = ymin; y <= ymax; ++y) {
            if (right[y] < 0) continue;
            outline.push_back(Point(left[y], y));
            if (right[y] != left[y]) outline.push_back(Point(right[y], y));
        }
        Quad(outline, hull);
        if (hull.size() != 4) continue;
        const int area = Cross(hull[0], hull[1], hull[2]) + Cross(hull[0], hull[2], hull[3]);
        if (area <= minArea) continue;
        float raw[8], refined[8];
        for (int j = 0; j < 4; ++j) {
            raw[2*j] = (float)hull[j].x;
            raw[2*j + 1] = (float)hull[j].y;
        }
        int first = 0, id = 0;
        const float* corners = raw;
        if (findCube) {
            std::fill(top.begin() + xmin, top.begin() + xmax + 1, height);
            std::fill(bottom.begin() + xmin, bottom.begin() + xmax + 1, -1);
            for (size_t j=0; j<runs.size(); ++j) {
                const Run& run = runs[j];
                for (int x=run.left; x<=run.right; ++x) {
                    top[x] = std::min(top[x], run.y);
                    bottom[x] = std::max(bottom[x], run.y);
                }
            }
            for (int x=xmin; x<=xmax; ++x) {
                if (bottom[x]<0) continue;
                outline.push_back(Point(x,top[x]));
                if (bottom[x]!=top[x]) outline.push_back(Point(x,bottom[x]));
            }
            RefineCorners(hull, outline, refined);
            id = Match(refined, gray, width, height, cut, W3dCubeLock, first);
            if (id) corners = refined;
            else id = Match(raw, gray, width, height, cut, W3dCubeLock, first);
        }
        if (!id && lockedId != W3dCubeLock) id = Match(raw, gray, width, height, cut, lockedId, first);
        if (!id) continue;
        W3dPatternMarker& marker = W3dIsCubeFace(id) ? cube[id - W3dCubeFirstFace] : planar;
        if (area <= marker.area) continue;
        marker.id = id;
        marker.area = area;
        for (int j = 0; j < 4; ++j) {
            const int index = 2 * ((first + j) % 4);
            marker.corners[2*j] = corners[index];
            marker.corners[2*j + 1] = corners[index + 1];
        }
    }
}
}

int W3dFindPatternMarkers(const std::vector<unsigned char>& gray, int width, int height,
                          int lockedId, W3dPatternMarker markers[W3dMaxVisibleCubeFaces]) {
    if (width < 5 || height < 5 || gray.size() != (size_t)width * height) return 0;
    int histogram[256] = {};
    for (size_t i = 0; i < gray.size(); ++i) ++histogram[gray[i]];
    const int cut = Threshold(histogram, 255);
    if (cut < 0) return 0;

    // A cube can first be seen as a plain square when its face code is blurred.
    const bool findCube = !lockedId || lockedId == W3dPlainMarker || lockedId == W3dCubeLock;
    W3dPatternMarker planar = {};
    W3dPatternMarker cube[W3dCubeFaceCount] = {};
    ScanMarkers(gray, width, height, cut, lockedId, findCube, cube, planar);
    if (findCube) {
        int found = 0;
        for (int f = 0; f < W3dCubeFaceCount; ++f) if (cube[f].area) ++found;
        if (found < W3dMaxVisibleCubeFaces) {
            // In a shadow the paper can be darker than the frame-wide cutoff.
            // Separate the darker tones and merge faces from the two passes.
            const int shadowCut = Threshold(histogram, cut);
            if (shadowCut >= 0 && cut - shadowCut >= 12)
                ScanMarkers(gray, width, height, shadowCut, W3dCubeLock, true, cube, planar);
        }
    }
    int found = 0;
    for (; found < W3dMaxVisibleCubeFaces; ++found) {
        int largest = 0;
        for (int i = 1; i < W3dCubeFaceCount; ++i) if (cube[i].area > cube[largest].area) largest = i;
        if (!cube[largest].area) break;
        markers[found] = cube[largest];
        cube[largest].area = 0;
    }
    if (!found && planar.id) markers[found++] = planar;
    return found;
}

int W3dFindPatternMarker(const std::vector<unsigned char>& gray, int width, int height,
                         int lockedId, float corners[8]) {
    W3dPatternMarker markers[W3dMaxVisibleCubeFaces];
    if (!W3dFindPatternMarkers(gray, width, height, lockedId, markers)) return 0;
    std::copy(markers[0].corners, markers[0].corners + 8, corners);
    return markers[0].id;
}

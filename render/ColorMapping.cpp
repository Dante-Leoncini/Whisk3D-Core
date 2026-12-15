#include "render/ColorMapping.h"
#include "io/JsonW3d.h"
#include <algorithm>

static float Limit(float value, float lo, float hi) {
    return value >= lo ? (std::min)(value, hi) : lo;
}
static float Unit(float value) { return Limit(value, 0.0f, 1.0f); }
static bool PointOrder(const TextureControlPoint& a, const TextureControlPoint& b) { return a.x < b.x; }

TextureControlPoint::TextureControlPoint(float position, float value) : x(position), segment(-1), handleMode(CurveHandleAuto) {
    rgba[0] = rgba[1] = rgba[2] = value;
    rgba[3] = 1.0f;
}

W3dColorMapping::W3dColorMapping(int channels) : interpolation(channels == 4 ? TextureEase : TextureLinear) {
    for (int i = 0; i < channels; ++i) {
        points[i].push_back(TextureControlPoint(0, 0));
        points[i].push_back(TextureControlPoint(1, 1));
    }
}

W3dFalloff W3dColorCurve(const W3dColorMapping& m, int channel) {
    W3dFalloff curve;
    curve.type = FoCustom;
    curve.bezier = true;
    static const int formats[] = {CurveSegmentLinear, CurveSegmentConstant, CurveSegmentBezier,
                                  CurveSegmentCardinal, CurveSegmentBSpline};
    curve.defaultSegment = formats[m.interpolation];
    curve.points.clear();
    for (size_t i = 0; i < m.points[channel].size(); ++i) {
        const TextureControlPoint& src = m.points[channel][i];
        W3dFalloffPoint point(src.x, src.rgba[0]);
        point.segment = src.segment;
        point.handleMode = src.handleMode;
        point.handles[0] = src.handles[0];
        point.handles[1] = src.handles[1];
        curve.points.push_back(point);
    }
    return curve;
}

void W3dSampleColorRamp(const W3dColorMapping& m, int channel, float x, float rgba[4]) {
    const std::vector<TextureControlPoint>& points = m.points[channel];
    size_t right = 0;
    while (right < points.size() && points[right].x <= x) ++right;
    if (points.empty() || right == 0 || right == points.size()) {
        for (int c = 0; c < 4; ++c)
            rgba[c] = points.empty() ? (c < 3 ? x : 1.0f) : points[right ? right - 1 : 0].rgba[c];
        return;
    }
    const size_t left = right - 1;
    const float dx = points[right].x - points[left].x;
    const float t = (x - points[left].x) / dx;
    const float t2 = t * t, t3 = t2 * t;
    for (int c = 0; c < 4; ++c) {
        const float a = points[left].rgba[c], b = points[right].rgba[c];
        const float p = points[left ? left - 1 : left].rgba[c];
        const float q = points[right + 1 < points.size() ? right + 1 : right].rgba[c];
        switch (m.interpolation) {
            case TextureConstant: rgba[c] = a; break;
            case TextureEase: rgba[c] = a + (b - a) * t2 * (3.0f - 2.0f * t); break;
            case TextureCardinal:
                rgba[c] = Unit(a + (b - a) * (3*t2 - 2*t3) +
                               0.5f * ((b-p) * (t3-2*t2+t) + (q-a) * (t3-t2)));
                break;
            case TextureBSpline:
                rgba[c] = Unit(((left ? p : 2*a-b)*(1-3*t+3*t2-t3) + a*(4-6*t2+3*t3) +
                                b*(1+3*t+3*t2-3*t3) + (right + 1 < points.size() ? q : 2*b-a)*t3) / 6.0f);
                break;
            default: rgba[c] = a + (b - a) * t; break;
        }
    }
}

void W3dColorTable(const W3dColorMapping& m, bool curve, float table[256][4]) {
    W3dFalloff curves[4];
    if (curve) for (int c = 0; c < 4; ++c) curves[c] = W3dColorCurve(m, c);
    for (int i = 0; i < 256; ++i) {
        const float x = i / 255.0f;
        if (curve) {
            const float combined = curves[0].Eval(x);
            for (int c = 0; c < 3; ++c) table[i][c] = curves[c + 1].Eval(combined);
            table[i][3] = 1.0f;
        } else W3dSampleColorRamp(m, 0, x, table[i]);
    }
}

void W3dWriteColorPoints(std::string& rows, const W3dColorMapping& m, bool curve,
                         void (*number)(std::string&, float)) {
    for (int c = 0; c < 4; ++c) {
        if (c) rows += ", ";
        rows += '[';
        for (size_t p = 0; p < m.points[c].size(); ++p) {
            if (p) rows += ", ";
            rows += '[';
            number(rows, m.points[c][p].x);
            for (int k = 0; k < 4; ++k) { rows += ", "; number(rows, m.points[c][p].rgba[k]); }
            if (curve) {
                for (int side = 0; side < 2; ++side) {
                    const W3dCurveHandle& h = m.points[c][p].handles[side];
                    rows += ", "; number(rows, h.manual ? 1 : 0);
                    rows += ", "; number(rows, h.dx);
                    rows += ", "; number(rows, h.dy);
                }
                rows += ", "; number(rows, m.points[c][p].segment);
                rows += ", "; number(rows, m.points[c][p].handleMode);
            }
            rows += ']';
        }
        rows += ']';
    }
}

void W3dReadColorPoints(JVal* channels, W3dColorMapping& m, bool curve) {
    for (size_t c = 0; channels && c < channels->list.size() && c < 4; ++c) {
        JVal* channel = channels->list[c];
        if (!channel || channel->type != 5 || m.points[c].empty()) continue;
        std::vector<TextureControlPoint> points;
        for (size_t p = 0; p < channel->list.size() && p < 128; ++p) {
            JVal* point = channel->list[p];
            if (!point || point->type != 5 || JRowLen(point) < 5) continue;
            TextureControlPoint value(Unit(JRowNum(point, 0, 0)));
            for (int k = 0; k < 4; ++k) value.rgba[k] = Unit(JRowNum(point, k + 1, k == 3 ? 1.0f : 0.0f));
            if (curve && JRowLen(point) >= 11)
                for (int side = 0; side < 2; ++side) {
                    W3dCurveHandle& h = value.handles[side];
                    const int k = 5 + 3 * side;
                    h.manual = JRowNum(point, k, 0) != 0;
                    h.dx = Limit(JRowNum(point, k + 1, 0), -1, 1);
                    h.dy = Limit(JRowNum(point, k + 2, 0), -1, 1);
                }
            if (curve) {
                value.segment = (int)Limit(JRowNum(point, 11, -1), -1, CurveSegmentConstant);
                value.handleMode = (int)Limit(JRowNum(point, 12,
                    value.handles[0].manual || value.handles[1].manual ? CurveHandleFree : CurveHandleAuto),
                    CurveHandleAuto, CurveHandleVector);
            }
            points.push_back(value);
        }
        if (points.size() < 2) continue;
        std::stable_sort(points.begin(), points.end(), PointOrder);
        m.points[c].swap(points);
    }
}

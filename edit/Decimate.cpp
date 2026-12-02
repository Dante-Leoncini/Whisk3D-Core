#include "edit/Decimate.h"
#include "edit/MeshEdit.h"
#include "edit/Modifier.h"
#include "edit/PolyMesh.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace {

typedef std::pair<int, int> Edge;
typedef std::vector<int> Polygon;

Edge EdgeKey(int a, int b) { return a < b ? Edge(a, b) : Edge(b, a); }

struct Corner {
    int face, index;
    Corner(int f = -1, int i = 0) : face(f), index(i) {}
};

struct EdgeUse {
    Corner side[2];
    int count;
    EdgeUse() : count(0) {}
};

typedef std::map<Edge, EdgeUse> Edges;

int NextCorner(const PolyMesh& w, const Corner& c) {
    return (c.index + 1) % (int)w.F[c.face].size();
}

int Vertex(const PolyMesh& w, const Corner& c) { return w.F[c.face][c.index]; }
int NextVertex(const PolyMesh& w, const Corner& c) { return w.F[c.face][NextCorner(w, c)]; }

Edges BuildEdges(const PolyMesh& w) {
    Edges edges;
    for (size_t f = 0; f < w.F.size(); f++) {
        const Polygon& p = w.F[f];
        for (size_t i = 0; i < p.size(); i++) {
            const int a = p[i], b = p[(i+1)%p.size()];
            if (a == b) continue;
            EdgeUse& use = edges[EdgeKey(a, b)];
            if (use.count < 2) use.side[use.count] = Corner((int)f, (int)i);
            use.count++;
        }
    }
    return edges;
}

Vector3 PolygonNormal(const std::vector<Vector3>& positions, const Polygon& p) {
    Vector3 normal;
    for (size_t i = 2; i < p.size(); i++)
        normal += Vector3::Cross(positions[p[i-1]] - positions[p[0]], positions[p[i]] - positions[p[0]]);
    return normal.Normalized();
}

void AppendFace(PolyMesh& dst, const PolyMesh& src, int materialFace,
                const Polygon& poly, const std::vector<Corner>& corners) {
    dst.F.push_back(poly);
    dst.Fmat.push_back(src.Fmat[materialFace]);
    dst.Fsmooth.push_back(PolySmoothOf(src, materialFace));
    dst.Fsrc.push_back(PolySrcOf(src, materialFace));
    std::vector<float> uv;
    std::vector<unsigned char> color;
    std::vector<int> sourceCorners;
    uv.reserve(corners.size()*2);
    color.reserve(corners.size()*4);
    for (size_t i = 0; i < corners.size(); i++) {
        const Corner c = corners[i];
        uv.insert(uv.end(), src.Fuv[c.face].begin() + c.index*2, src.Fuv[c.face].begin() + c.index*2 + 2);
        color.insert(color.end(), src.Fcol[c.face].begin() + c.index*4, src.Fcol[c.face].begin() + c.index*4 + 4);
        if (!src.Fcorner.empty()) sourceCorners.push_back(src.Fcorner[c.face][c.index]);
    }
    dst.Fuv.push_back(uv);
    dst.Fcol.push_back(color);
    if (!src.Fcorner.empty()) dst.Fcorner.push_back(sourceCorners);
}

void CopyFace(PolyMesh& dst, const PolyMesh& src, int f) {
    dst.F.push_back(src.F[f]);
    dst.Fmat.push_back(src.Fmat[f]);
    dst.Fsmooth.push_back(PolySmoothOf(src, f));
    dst.Fsrc.push_back(PolySrcOf(src, f));
    dst.Fuv.push_back(src.Fuv[f]);
    dst.Fcol.push_back(src.Fcol[f]);
    if (!src.Fcorner.empty()) dst.Fcorner.push_back(src.Fcorner[f]);
}

void ReplaceFaces(PolyMesh& dst, PolyMesh& src) {
    dst.F.swap(src.F);
    dst.Fmat.swap(src.Fmat);
    dst.Fsmooth.swap(src.Fsmooth);
    dst.Fsrc.swap(src.Fsrc);
    dst.Fuv.swap(src.Fuv);
    dst.Fcol.swap(src.Fcol);
    dst.Fcorner.swap(src.Fcorner);
}

std::string MarkKey(const PolyMesh& w, Edge edge) {
    const Vector3& a = w.P[edge.first], &b = w.P[edge.second];
    const float pa[3] = {a.x, a.y, a.z}, pb[3] = {b.x, b.y, b.z};
    return Mesh::SharpEdgeKey(pa, pb);
}

bool SameUV(const PolyMesh& w, const Mesh& source, const Corner& a, const Corner& b) {
    if (!w.Fcorner.empty()) {
        const size_t ca = (size_t)w.Fcorner[a.face][a.index]*2;
        const size_t cb = (size_t)w.Fcorner[b.face][b.index]*2;
        for (size_t i = 0; i < source.uvMaps.size(); i++) {
            const std::vector<float>& uv = source.uvMaps[i]->uv;
            if (ca+1 >= uv.size() || cb+1 >= uv.size()) continue;
            if (fabsf(uv[ca]-uv[cb]) > 1e-6f || fabsf(uv[ca+1]-uv[cb+1]) > 1e-6f) return false;
        }
    }
    return fabsf(w.Fuv[a.face][a.index*2] - w.Fuv[b.face][b.index*2]) <= 1e-6f &&
           fabsf(w.Fuv[a.face][a.index*2+1] - w.Fuv[b.face][b.index*2+1]) <= 1e-6f;
}

bool PlanarEdge(const PolyMesh& w, const Mesh& source, const DecimateOptions& o,
                Edge edge, const EdgeUse& use, const std::vector<Vector3>& normals, float limit) {
    if (use.count != 2) return false;
    const Corner a = use.side[0], b = use.side[1];
    if (a.face == b.face || normals[a.face].LengthSq() < 0.5f || normals[b.face].LengthSq() < 0.5f) return false;
    const bool reverse = Vertex(w, a) == Vertex(w, b);
    if (reverse && o.delimitNormal) return false;
    const float dot = normals[a.face].Dot(normals[b.face]) * (reverse ? -1.0f : 1.0f);
    if (dot + 1e-6f < limit) return false;
    if (o.delimitMaterial && w.Fmat[a.face] != w.Fmat[b.face]) return false;
    if (o.delimitUV) {
        const Corner aa(a.face, NextCorner(w, a)), bb(b.face, NextCorner(w, b));
        if (!SameUV(w, source, a, reverse ? b : bb) || !SameUV(w, source, aa, reverse ? bb : b)) return false;
    }
    if (o.delimitSeam || o.delimitSharp) {
        const std::string key = MarkKey(w, edge);
        if ((o.delimitSeam && source.seamEdges.count(key)) ||
            (o.delimitSharp && source.sharpEdges.count(key))) return false;
    }
    return true;
}

struct Arc {
    int end;
    Corner corner;
    Arc(int v = -1, Corner c = Corner()) : end(v), corner(c) {}
};
typedef std::map<int, Arc> Outline;

// Un ngon puede representar un solo contorno. Rechazar islas, agujeros y contornos pinzados.
bool TraceOutline(const Outline& arcs, int start, bool closed, Polygon& poly, std::vector<Corner>& corners) {
    if (arcs.empty()) return false;
    int v = start;
    for (size_t i = 0; i < arcs.size(); i++) {
        const Outline::const_iterator arc = arcs.find(v);
        if (arc == arcs.end() || (i != 0 && v == start)) return false;
        poly.push_back(v);
        corners.push_back(arc->second.corner);
        v = arc->second.end;
    }
    return closed ? v == start && poly.size() >= 3 : arcs.count(v) == 0;
}

bool MergeRegion(const PolyMesh& w, const Edges& edges, const std::set<Edge>& allowed,
                 const std::vector<int>& region, const std::vector<int>& group, const std::vector<int>& flip,
                 int id, Polygon& poly, std::vector<Corner>& corners) {
    Outline arcs;
    for (size_t i = 0; i < region.size(); i++) {
        const int f = region[i], n = (int)w.F[f].size();
        for (int c = 0; c < n; c++) {
            const int a = w.F[f][c], b = w.F[f][(c+1)%n];
            const Edge key = EdgeKey(a, b);
            const EdgeUse& use = edges.find(key)->second;
            if (use.count == 2) {
                const int other = use.side[0].face == f ? use.side[1].face : use.side[0].face;
                if (group[other] == id) {
                    if (!allowed.count(key)) return false;
                    continue;
                }
            }
            const bool reversed = flip[f] != 0;
            const int start = reversed ? b : a, end = reversed ? a : b;
            if (!arcs.insert(std::make_pair(start, Arc(end, Corner(f, reversed ? (c+1)%n : c)))).second)
                return false;
        }
    }
    if (arcs.empty() || !TraceOutline(arcs, arcs.begin()->first, true, poly, corners)) return false;
    return PolygonNormal(w.P, poly).LengthSq() > 0.5f;
}

void SimplifyBoundaries(PolyMesh& w, const std::vector<char>& fixed, float limit) {
    const Edges edges = BuildEdges(w);
    std::vector<int> count(w.P.size(), 0);
    std::vector<char> interior(w.P.size(), 0);
    for (Edges::const_iterator it = edges.begin(); it != edges.end(); ++it) {
        const Edge edge = it->first;
        count[edge.first]++; count[edge.second]++;
        if (it->second.count != 1) interior[edge.first] = interior[edge.second] = 1;
    }
    PolyMesh result;
    for (size_t f = 0; f < w.F.size(); f++) {
        Polygon poly;
        std::vector<Corner> corners;
        const Polygon& old = w.F[f];
        for (size_t i = 0; i < old.size(); i++) {
            const int v = old[i];
            if (!fixed[v] && !interior[v] && count[v] == 2) {
                const Vector3 a = (w.P[v] - w.P[old[(i+old.size()-1)%old.size()]]).Normalized();
                const Vector3 b = (w.P[old[(i+1)%old.size()]] - w.P[v]).Normalized();
                if (a.Dot(b) + 1e-6f >= limit) continue;
            }
            poly.push_back(v);
            corners.push_back(Corner((int)f, (int)i));
        }
        if (poly.size() >= 3 && PolygonNormal(w.P, poly).LengthSq() > 0.5f)
            AppendFace(result, w, (int)f, poly, corners);
        else CopyFace(result, w, (int)f);
    }
    ReplaceFaces(w, result);
}

void Planar(PolyMesh& w, const Mesh& source, const DecimateOptions& o, const std::vector<char>& fixed) {
    const float limit = cosf(o.angleLimit * 0.017453292519943295f);
    // Unir regiones enteras primero. Si una tiene un agujero, unir pares válidos
    // en pasadas posteriores sin rellenar el agujero con un ngon.
    bool pairsOnly = false;
    while (w.F.size() > 1) {
        const Edges edges = BuildEdges(w);
        std::vector<Vector3> normals(w.F.size());
        for (size_t f = 0; f < w.F.size(); f++) normals[f] = PolygonNormal(w.P, w.F[f]);
        std::set<Edge> allowed;
        std::vector<std::vector<std::pair<int, int> > > links(w.F.size());
        for (Edges::const_iterator it = edges.begin(); it != edges.end(); ++it) {
            if (!PlanarEdge(w, source, o, it->first, it->second, normals, limit)) continue;
            const Corner a = it->second.side[0], b = it->second.side[1];
            const int flip = Vertex(w, a) == Vertex(w, b);
            allowed.insert(it->first);
            links[a.face].push_back(std::make_pair(b.face, flip));
            links[b.face].push_back(std::make_pair(a.face, flip));
        }
        if (allowed.empty()) break;
        std::vector<int> group(w.F.size(), -1), flip(w.F.size(), 0);
        PolyMesh result;
        for (size_t f = 0; f < w.F.size(); f++) {
            if (group[f] >= 0) continue;
            std::vector<int> region(1, (int)f);
            group[f] = (int)f;
            bool orientable = true;
            for (size_t i = 0; i < region.size() && !(pairsOnly && region.size() == 2); i++) {
                const int next = region[i];
                for (size_t k = 0; k < links[next].size(); k++) {
                    const int to = links[next][k].first, sign = flip[next] ^ links[next][k].second;
                    if (group[to] == (int)f && flip[to] != sign) orientable = false;
                    if (group[to] >= 0 || normals[f].Dot(normals[to]) * (sign ? -1.0f : 1.0f) + 1e-6f < limit)
                        continue;
                    group[to] = (int)f; flip[to] = sign;
                    region.push_back(to);
                    if (pairsOnly) break;
                }
            }
            Polygon p;
            std::vector<Corner> corners;
            if (region.size() > 1 && orientable && MergeRegion(w, edges, allowed, region, group, flip, (int)f, p, corners))
                AppendFace(result, w, (int)f, p, corners);
            else for (size_t i = 0; i < region.size(); i++) CopyFace(result, w, region[i]);
        }
        if (result.F.size() == w.F.size() && pairsOnly) break;
        ReplaceFaces(w, result);
        pairsOnly = true;
    }
    if (o.boundaries) SimplifyBoundaries(w, fixed, limit);
}

struct VertexLinks {
    std::vector<std::vector<int> > neighbors;
    std::vector<std::vector<Corner> > corners;
    std::vector<int> boundary;
    std::vector<char> nonManifold;
    VertexLinks(const PolyMesh& w, const Edges& edges)
        : neighbors(w.P.size()), corners(w.P.size()), boundary(w.P.size(), 0), nonManifold(w.P.size(), 0) {
        for (Edges::const_iterator it = edges.begin(); it != edges.end(); ++it) {
            const int a = it->first.first, b = it->first.second;
            neighbors[a].push_back(b); neighbors[b].push_back(a);
            if (it->second.count == 1) { boundary[a]++; boundary[b]++; }
            if (it->second.count > 2) nonManifold[a] = nonManifold[b] = 1;
        }
        for (size_t f = 0; f < w.F.size(); f++)
            for (size_t c = 0; c < w.F[f].size(); c++)
                corners[w.F[f][c]].push_back(Corner((int)f, (int)c));
    }
};

struct Fan {
    Polygon ring;
    std::vector<Corner> corners;
};

bool BuildFan(const PolyMesh& w, const VertexLinks& links, int vertex, bool boundary, Fan& fan) {
    Outline arcs;
    std::set<int> ends;
    std::map<int, Corner> endCorners;
    const std::vector<Corner>& incidence = links.corners[vertex];
    for (size_t i = 0; i < incidence.size(); i++) {
        const Corner c = incidence[i];
        const int n = (int)w.F[c.face].size();
        if (n < 3 || n > 4 || w.Fmat[c.face] != w.Fmat[incidence[0].face]) return false;
        const Corner a(c.face, NextCorner(w, c)), b(c.face, (c.index+n-1)%n);
        const int start = Vertex(w, a), end = Vertex(w, b);
        if (!arcs.insert(std::make_pair(start, Arc(end, a))).second || !ends.insert(end).second) return false;
        endCorners[end] = b;
    }
    int start = arcs.begin()->first, end = -1;
    if (boundary) {
        for (Outline::const_iterator it = arcs.begin(); it != arcs.end(); ++it)
            if (!ends.count(it->first)) start = it->first;
        for (std::set<int>::const_iterator it = ends.begin(); it != ends.end(); ++it)
            if (!arcs.count(*it)) end = *it;
        if (end < 0) return false;
        const Vector3 a = (w.P[start] - w.P[vertex]).Normalized(), b = (w.P[end] - w.P[vertex]).Normalized();
        if (a.Dot(b) > -0.5f) return false;
    }
    if (!TraceOutline(arcs, start, !boundary, fan.ring, fan.corners)) return false;
    if (boundary) { fan.ring.push_back(end); fan.corners.push_back(endCorners[end]); }
    return PolygonNormal(w.P, fan.ring).LengthSq() > 0.5f;
}

bool UnsubdividePass(PolyMesh& w, const std::vector<char>& fixed) {
    const Edges edges = BuildEdges(w);
    const VertexLinks links(w, edges);
    std::vector<Fan> fans(w.P.size());
    std::vector<int> color(w.P.size(), -2);
    for (size_t v = 0; v < w.P.size(); v++) {
        if (fixed[v] || links.nonManifold[v]) continue;
        const int degree = (int)links.neighbors[v].size(), faces = (int)links.corners[v].size();
        const bool boundary = links.boundary[v] == 2 && degree == 3 && faces == 2;
        const bool interior = links.boundary[v] == 0 && degree == 4 && faces == 4;
        if ((boundary || interior) && BuildFan(w, links, (int)v, boundary, fans[v])) color[v] = -1;
    }
    std::vector<char> remove(w.P.size(), 0);
    int count = 0;
    for (size_t v = 0; v < w.P.size(); v++) {
        if (color[v] != -1) continue;
        std::vector<int> component(1, (int)v);
        int votes[2] = {0, 0}, border[2] = {0, 0};
        color[v] = 0;
        bool bipartite = true;
        for (size_t i = 0; i < component.size(); i++) {
            const int a = component[i], side = color[a];
            votes[side]++;
            if (links.boundary[a]) border[side]++;
            for (size_t k = 0; k < links.neighbors[a].size(); k++) {
                const int b = links.neighbors[a][k];
                if (color[b] == side) bipartite = false;
                if (color[b] != -1) continue;
                color[b] = 1-side;
                component.push_back(b);
            }
        }
        if (!bipartite) continue;
        int side = border[0] == border[1] ? (votes[0] >= votes[1] ? 0 : 1) : (border[0] > border[1] ? 0 : 1);
        for (size_t i = 0; i < component.size(); i++) if (color[component[i]] == side) {
            remove[component[i]] = 1;
            count++;
        }
    }
    if (!count) return false;

    PolyMesh result;
    std::set<Polygon> unique;
    for (size_t f = 0; f < w.F.size(); f++) {
        Polygon p;
        std::vector<Corner> corners;
        for (size_t c = 0; c < w.F[f].size(); c++) if (!remove[w.F[f][c]]) {
            p.push_back(w.F[f][c]);
            corners.push_back(Corner((int)f, (int)c));
        }
        if (p.size() < 3) continue;
        Polygon sorted(p); std::sort(sorted.begin(), sorted.end());
        unique.insert(sorted);
        AppendFace(result, w, (int)f, p, corners);
    }
    for (size_t v = 0; v < remove.size(); v++) if (remove[v]) {
        const Fan& fan = fans[v];
        Polygon sorted(fan.ring); std::sort(sorted.begin(), sorted.end());
        if (!unique.insert(sorted).second) return false;
        AppendFace(result, w, links.corners[v][0].face, fan.ring, fan.corners);
    }
    if (result.F.empty()) return false;
    ReplaceFaces(w, result);
    return true;
}

struct Quadric {
    double q[10];
    Quadric() { for (int i = 0; i < 10; i++) q[i] = 0.0; }
    void AddPlane(const Vector3& n, const Vector3& p, float weight = 1.0f) {
        const double a[4] = { n.x, n.y, n.z, -n.Dot(p) };
        int k = 0;
        for (int i = 0; i < 4; i++)
            for (int j = i; j < 4; j++) q[k++] += weight * a[i] * a[j];
    }
    Quadric operator+(const Quadric& b) const {
        Quadric sum;
        for (int i = 0; i < 10; i++) sum.q[i] = q[i] + b.q[i];
        return sum;
    }
    double Cost(const Vector3& p) const {
        const double a[4] = { p.x, p.y, p.z, 1.0 };
        double value = 0.0;
        int k = 0;
        for (int i = 0; i < 4; i++)
            for (int j = i; j < 4; j++) value += q[k++] * a[i] * a[j] * (i == j ? 1.0 : 2.0);
        return std::max(0.0, value);
    }
};

struct CollapseEdge {
    Edge edge;
    Vector3 position;
    double cost;
    bool operator<(const CollapseEdge& other) const {
        return cost == other.cost ? edge < other.edge : cost < other.cost;
    }
};

struct PositionKey {
    float x, y, z;
    explicit PositionKey(const Vector3& p) : x(p.x), y(p.y), z(p.z) {}
    bool operator<(const PositionKey& p) const {
        if (x != p.x) return x < p.x;
        if (y != p.y) return y < p.y;
        return z < p.z;
    }
};

std::vector<float> CollapseWeights(const PolyMesh& w, const Mesh& source, const DecimateOptions& o) {
    std::vector<float> weights(w.P.size(), 0.0f);
    const VertexGroup* group = NULL;
    for (size_t k = 0; k < source.vertexGroups.size(); k++)
        if (source.vertexGroups[k]->name == o.group) { group = source.vertexGroups[k]; break; }
    if (!group || o.factor <= 0.0f) return weights;
    std::map<int, float> controls;
    for (size_t i = 0; i < group->verts.size() && i < group->weights.size(); i++)
        controls[group->verts[i]] = group->weights[i];
    std::map<PositionKey, float> byPosition;
    for (int i = 0; i < source.vertexSize; i++) {
        const int cp = i < (int)source.vertCtrlPoint.size() ? source.vertCtrlPoint[i] :
            (i < (int)source.posRep.size() ? source.posRep[i] : i);
        const std::map<int, float>::const_iterator it = controls.find(cp);
        if (it == controls.end()) continue;
        const float* p = &source.vertex[i*3];
        const PositionKey key(Vector3(p[0], p[1], p[2]));
        byPosition[key] = std::max(byPosition[key], it->second);
    }
    for (size_t i = 0; i < w.P.size(); i++) {
        const std::map<PositionKey, float>::const_iterator it = byPosition.find(PositionKey(w.P[i]));
        const float weight = it == byPosition.end() ? 0.0f : it->second;
        weights[i] = o.invertGroup ? 1.0f-weight : weight;
    }
    return weights;
}

float Axis(const Vector3& p, int axis) {
    return axis == 0 ? p.x : axis == 1 ? p.y : p.z;
}

Vector3 Mirrored(Vector3 p, int axis) {
    if (axis == 0) p.x = -p.x;
    else if (axis == 1) p.y = -p.y;
    else p.z = -p.z;
    return p;
}

typedef std::pair<float,int> AxisPoint;
std::vector<int> MirrorPoints(const PolyMesh& w, const VertexLinks& links, int axis) {
    float low[3] = {0.0f, 0.0f, 0.0f}, high[3] = {0.0f, 0.0f, 0.0f};
    for (size_t i = 0; i < w.P.size(); i++) {
        if (links.corners[i].empty()) continue;
        for (int k = 0; k < 3; k++) {
            const float coordinate = Axis(w.P[i], k);
            low[k] = std::min(low[k], coordinate);
            high[k] = std::max(high[k], coordinate);
        }
    }
    int scan = axis;
    for (int k = 0; k < 3; k++) if (high[k]-low[k] > high[scan]-low[scan]) scan = k;
    const float scale = std::max(fabsf(low[scan]), fabsf(high[scan]));
    std::vector<AxisPoint> points;
    for (size_t i = 0; i < w.P.size(); i++) {
        if (links.corners[i].empty()) continue;
        points.push_back(AxisPoint(Axis(w.P[i], scan), (int)i));
    }
    std::sort(points.begin(), points.end());
    const float tolerance = std::max(1e-7f, scale * 1e-5f);
    std::vector<int> mirror(w.P.size(), -1);
    for (size_t i = 0; i < points.size(); i++) {
        const int v = points[i].second;
        const Vector3 p = Mirrored(w.P[v], axis);
        float best = tolerance*tolerance;
        const float x = Axis(p, scan);
        for (std::vector<AxisPoint>::const_iterator it =
                std::lower_bound(points.begin(), points.end(), AxisPoint(x-tolerance, -1));
             it != points.end() && it->first <= x+tolerance; ++it) {
            const float d = (w.P[it->second]-p).LengthSq();
            if (d < best) { best = d; mirror[v] = it->second; }
        }
    }
    for (size_t v = 0; v < mirror.size(); v++)
        if (mirror[v] >= 0 && mirror[mirror[v]] != (int)v) mirror[v] = -1;
    return mirror;
}

int Triangles(const PolyMesh& w) {
    int count = 0;
    for (size_t f = 0; f < w.F.size(); f++) count += (int)w.F[f].size() - 2;
    return count;
}

void RemapPolygon(const Polygon& original, const std::vector<int>& remap,
                  int face, Polygon& p, std::vector<Corner>& corners) {
    for (size_t c = 0; c < original.size(); c++) {
        const int v = remap[original[c]];
        if (!p.empty() && p.back() == v) continue;
        p.push_back(v);
        corners.push_back(Corner(face, (int)c));
    }
    if (p.size() > 1 && p.front() == p.back()) { p.pop_back(); corners.pop_back(); }
}

bool AllowsCollapse(const PolyMesh& w, const VertexLinks& links, const EdgeUse& use, Edge edge) {
    if (use.count > 2 || links.nonManifold[edge.first] || links.nonManifold[edge.second]) return false;
    const int a = edge.first, b = edge.second;
    if (use.count == 2 && links.boundary[a] && links.boundary[b]) return false;
    // La intersección de los abanicos puede contener el vértice opuesto de
    // cada triángulo eliminado. Cualquier otro encuentro pinzaría la superficie.
    const std::vector<int>& na = links.neighbors[a];
    const std::vector<int>& nb = links.neighbors[b];
    for (size_t i = 0; i < na.size(); i++) {
        const int v = na[i];
        if (std::find(nb.begin(), nb.end(), v) == nb.end()) continue;
        bool opposite = false;
        for (int j = 0; j < use.count; j++) {
            const Polygon& p = w.F[use.side[j].face];
            if (p.size() == 3 && std::find(p.begin(), p.end(), v) != p.end()) opposite = true;
        }
        if (!opposite) return false;
    }
    return true;
}

bool CheckCollapse(PolyMesh& w, const VertexLinks& links, const std::vector<Vector3>& normals,
                   Edge edge, const Vector3& pos, std::vector<int>& remap, int& reduction) {
    std::set<int> faces;
    const int a = edge.first, b = edge.second;
    for (size_t i = 0; i < links.corners[a].size(); i++) faces.insert(links.corners[a][i].face);
    for (size_t i = 0; i < links.corners[b].size(); i++) faces.insert(links.corners[b][i].face);
    const Vector3 old = w.P[a];
    w.P[a] = pos;
    remap[b] = a;
    reduction = 0;
    bool valid = true;
    for (std::set<int>::const_iterator it = faces.begin(); it != faces.end(); ++it) {
        const int f = *it;
        Polygon p;
        std::vector<Corner> corners;
        RemapPolygon(w.F[f], remap, f, p, corners);
        reduction += (int)w.F[f].size() - std::max(2, (int)p.size());
        if (p.size() < 3) continue;
        std::set<int> unique(p.begin(), p.end());
        if (p.size() != unique.size() || PolygonNormal(w.P, p).Dot(normals[f]) <= 0.1f) {
            valid = false;
            break;
        }
    }
    remap[b] = b;
    w.P[a] = old;
    return valid && reduction > 0;
}

bool Locked(const VertexLinks& links, const std::vector<char>& lock, Edge edge) {
    if (lock[edge.first] || lock[edge.second]) return true;
    for (size_t i = 0; i < links.neighbors[edge.first].size(); i++)
        if (lock[links.neighbors[edge.first][i]]) return true;
    for (size_t i = 0; i < links.neighbors[edge.second].size(); i++)
        if (lock[links.neighbors[edge.second][i]]) return true;
    return false;
}

bool SharesFace(const VertexLinks& links, Edge a, Edge b) {
    const int first[2] = { a.first, a.second }, second[2] = { b.first, b.second };
    for (int i = 0; i < 2; i++) for (int j = 0; j < 2; j++) {
        if (first[i] == second[j]) return true;
        const std::vector<Corner>& va = links.corners[first[i]];
        const std::vector<Corner>& vb = links.corners[second[j]];
        for (size_t k = 0; k < va.size(); k++)
            for (size_t l = 0; l < vb.size(); l++) if (va[k].face == vb[l].face) return true;
    }
    return false;
}

void CommitCollapse(PolyMesh& w, Edge edge, const Vector3& position, std::vector<int>& remap,
                    std::vector<char>& lock, std::vector<float>& weights) {
    const int a = edge.first, b = edge.second;
    w.P[a] = position;
    remap[b] = a;
    lock[a] = lock[b] = 1;
    weights[a] = std::max(weights[a], weights[b]);
}

void Triangulate(PolyMesh& w) {
    PolyMesh result;
    for (size_t f = 0; f < w.F.size(); f++) {
        const Polygon& p = w.F[f];
        if (p.size() == 3) { CopyFace(result, w, (int)f); continue; }
        std::vector<float> xyz;
        Polygon indices;
        for (size_t c = 0; c < p.size(); c++) {
            const Vector3& v = w.P[p[c]];
            xyz.push_back(v.x); xyz.push_back(v.y); xyz.push_back(v.z);
            indices.push_back((int)c);
        }
        std::vector<MeshIndex> triangles;
        W3dTriangulateFace(&xyz[0], indices, triangles);
        for (size_t t = 0; t + 2 < triangles.size(); t += 3) {
            Polygon tri;
            std::vector<Corner> corners;
            for (int k = 0; k < 3; k++) {
                tri.push_back(p[triangles[t+k]]);
                corners.push_back(Corner((int)f, triangles[t+k]));
            }
            AppendFace(result, w, (int)f, tri, corners);
        }
    }
    ReplaceFaces(w, result);
}

void Collapse(PolyMesh& w, const Mesh& source, const DecimateOptions& o, const std::vector<char>& fixed) {
    const int total = Triangles(w);
    const int target = std::max(1, (int)(total*o.ratio + 0.5f));
    std::vector<float> weights = CollapseWeights(w, source, o);
    const int axis = std::max(0, std::min(2, o.axis));
    int current = total;
    while (current > target) {
        const Edges edges = BuildEdges(w);
        const VertexLinks links(w, edges);
        std::vector<Vector3> normals(w.F.size());
        std::vector<Quadric> costs(w.P.size());
        for (size_t f = 0; f < w.F.size(); f++) {
            const Polygon& p = w.F[f];
            normals[f] = PolygonNormal(w.P, p);
            for (size_t c = 0; c < p.size(); c++) costs[p[c]].AddPlane(normals[f], w.P[p[0]]);
        }
        for (Edges::const_iterator it = edges.begin(); it != edges.end(); ++it) {
            if (it->second.count != 1) continue;
            const int a = it->first.first, b = it->first.second;
            const Vector3 n = Vector3::Cross(w.P[a]-w.P[b], normals[it->second.side[0].face]).Normalized();
            costs[a].AddPlane(n, w.P[a], 8.0f);
            costs[b].AddPlane(n, w.P[a], 8.0f);
        }
        const std::vector<int> mirror = o.symmetry ? MirrorPoints(w, links, axis) : std::vector<int>();
        std::vector<CollapseEdge> candidates;
        for (Edges::const_iterator it = edges.begin(); it != edges.end(); ++it) {
            const Edge edge = it->first;
            const int a = edge.first, b = edge.second;
            if (fixed[a] || fixed[b] || !AllowsCollapse(w, links, it->second, edge)) continue;
            const Quadric q = costs[a] + costs[b];
            // Minimizar el error cuadrático sobre el segmento original.
            // Mantener la posición en el segmento evita puntas y conserva contornos.
            const Vector3 mid = (w.P[a]+w.P[b])*0.5f;
            const double ea = q.Cost(w.P[a]), eb = q.Cost(w.P[b]), em = q.Cost(mid);
            const double curvature = 2.0*(ea+eb-2.0*em);
            const double slope = eb-ea-curvature;
            const float t = curvature > 1e-20 ? (float)std::max(0.0, std::min(1.0, -slope/(2*curvature))) : 0.5f;
            CollapseEdge c;
            c.edge = edge;
            c.position = w.P[a] + (w.P[b]-w.P[a])*t;
            if (links.boundary[a] && !links.boundary[b]) c.position = w.P[a];
            if (links.boundary[b] && !links.boundary[a]) c.position = w.P[b];
            if (o.symmetry && (mirror[a] < 0 || mirror[b] < 0)) continue;
            if (o.symmetry && EdgeKey(mirror[a], mirror[b]) == edge)
                c.position = (c.position + Mirrored(c.position, axis))*0.5f;
            const double importance = (weights[a]+weights[b])*0.5*o.factor;
            c.cost = (q.Cost(c.position) + 1e-6*(w.P[a]-w.P[b]).LengthSq()) * (1.0+20.0*importance);
            candidates.push_back(c);
        }
        std::sort(candidates.begin(), candidates.end());
        std::vector<int> remap(w.P.size());
        for (size_t v = 0; v < remap.size(); v++) remap[v] = (int)v;
        std::vector<char> lock(w.P.size(), 0);
        int done = 0;
        for (size_t i = 0; i < candidates.size() && current-done > target; i++) {
            const CollapseEdge& c = candidates[i];
            if (Locked(links, lock, c.edge)) continue;
            Edge paired = c.edge;
            if (o.symmetry) {
                paired = EdgeKey(mirror[c.edge.first], mirror[c.edge.second]);
                if (paired != c.edge) {
                    const Edges::const_iterator it = edges.find(paired);
                    if (it == edges.end() || fixed[paired.first] || fixed[paired.second] ||
                        Locked(links, lock, paired) || SharesFace(links, paired, c.edge) ||
                        !AllowsCollapse(w, links, it->second, paired)) continue;
                }
            }
            int first = 0, second = 0;
            if (!CheckCollapse(w, links, normals, c.edge, c.position, remap, first)) continue;
            const Vector3 otherPosition = Mirrored(c.position, axis);
            if (paired != c.edge && !CheckCollapse(w, links, normals, paired, otherPosition, remap, second)) continue;
            if (first+second > current-done-target) continue;
            CommitCollapse(w, c.edge, c.position, remap, lock, weights);
            if (paired != c.edge) CommitCollapse(w, paired, otherPosition, remap, lock, weights);
            done += first+second;
        }
        if (!done) break;
        PolyMesh result;
        std::set<Polygon> uniqueFaces;
        for (size_t f = 0; f < w.F.size(); f++) {
            Polygon p;
            std::vector<Corner> corners;
            RemapPolygon(w.F[f], remap, (int)f, p, corners);
            if (p.size() < 3) continue;
            Polygon key = p;
            std::sort(key.begin(), key.end());
            // Dos caras que pasan a ser idénticas por un colapso (ej. una tetra en su último paso).
            if (!uniqueFaces.insert(key).second) continue;
            AppendFace(result, w, (int)f, p, corners);
        }
        if (result.F.empty()) break;
        ReplaceFaces(w, result);
        current = Triangles(w);
    }
    if (o.triangulate) Triangulate(w);
}

} // namespace

void DecimatePoly(PolyMesh& w, const Mesh& source, const DecimateOptions& o) {
    if (w.F.empty()) return;
    if (o.mode == DecimateOptions::Collapse && o.ratio >= 1.0f && !o.triangulate) return;
    if (o.mode == DecimateOptions::Unsubdivide && o.iterations < 0.5f) return;
    const Edges oldEdges = BuildEdges(w);
    std::vector<char> surface(w.P.size(), 0), fixed(w.P.size(), 0);
    for (Edges::const_iterator it = oldEdges.begin(); it != oldEdges.end(); ++it)
        surface[it->first.first] = surface[it->first.second] = 1;
    std::set<std::string> sourceLoose;
    for (size_t i = 0; i+1 < source.looseEdges.size(); i += 2) {
        const int a = source.looseEdges[i], b = source.looseEdges[i+1];
        if (a >= 0 && a < source.vertexSize && b >= 0 && b < source.vertexSize)
            sourceLoose.insert(Mesh::SharpEdgeKey(&source.vertex[3*a], &source.vertex[3*b]));
    }
    std::set<Edge> loose;
    for (size_t i = 0; i < w.E.size(); i++) {
        const Edge e = EdgeKey(w.E[i].first, w.E[i].second);
        if (e.first < 0 || e.second >= (int)w.P.size() || oldEdges.count(e)) continue;
        if (surface[e.first] && surface[e.second] && !sourceLoose.count(MarkKey(w, e))) continue;
        loose.insert(e);
        fixed[e.first] = fixed[e.second] = 1;
    }
    if (o.mode == DecimateOptions::Unsubdivide) {
        const int iterations = (int)(o.iterations+0.5f);
        for (int i = 0; i < iterations && UnsubdividePass(w, fixed); i++) {}
    } else if (o.mode == DecimateOptions::Planar) Planar(w, source, o, fixed);
    else Collapse(w, source, o, fixed);

    // Actualizar los perfiles para el siguiente modificador. Quitar puntos
    // que ya no tienen cara ni arista sin alterar los índices por esquina.
    const Edges edges = BuildEdges(w);
    for (Edges::const_iterator it = edges.begin(); it != edges.end(); ++it) loose.insert(it->first);
    std::vector<int> used(w.P.size(), 0);
    for (std::set<Edge>::const_iterator it = loose.begin(); it != loose.end(); ++it)
        used[it->first] = used[it->second] = 1;
    std::vector<Vector3> positions;
    for (size_t i = 0; i < w.P.size(); i++) if (used[i] || !surface[i]) {
        used[i] = (int)positions.size();
        positions.push_back(w.P[i]);
    }
    w.E.clear();
    for (std::set<Edge>::const_iterator it = loose.begin(); it != loose.end(); ++it)
        w.E.push_back(Edge(used[it->first], used[it->second]));
    for (size_t f = 0; f < w.F.size(); f++)
        for (size_t c = 0; c < w.F[f].size(); c++) w.F[f][c] = used[w.F[f][c]];
    w.P.swap(positions);
}

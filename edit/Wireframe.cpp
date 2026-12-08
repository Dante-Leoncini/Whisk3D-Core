#include "edit/Wireframe.h"
#include "edit/Modifier.h"
#include "edit/PolyMesh.h"
#include <algorithm>
#include <map>
#include <set>

namespace {
typedef std::pair<int, int> EdgeKey;

struct FaceEdge {
    int face, corner;
};

struct EdgeUses {
    FaceEdge side[2];
    int count;
    EdgeUses() : count(0) {}
    void Add(int face, int corner) {
        if (count < 2) {
            side[count].face = face;
            side[count].corner = corner;
        }
        ++count;
    }
};

struct JunctionEdge {
    int from, to, face, corner;
    JunctionEdge(int a, int b, int f, int c) : from(a), to(b), face(f), corner(c) {}
};

Vector3 Unit(const Vector3& v) {
    const float length = v.Length();
    return length > 1e-12f ? v * (1.0f / length) : Vector3(0, 0, 0);
}

Vector3 FaceArea(const PolyMesh& mesh, const std::vector<int>& ring) {
    Vector3 area(0, 0, 0);
    const Vector3 origin = mesh.P[ring[0]];
    for (size_t i = 1; i + 1 < ring.size(); ++i)
        area += Vector3::Cross(mesh.P[ring[i]] - origin, mesh.P[ring[i + 1]] - origin);
    return area;
}

int AddPoint(PolyMesh& mesh, const Vector3& point) {
    mesh.P.push_back(point);
    return (int)mesh.P.size() - 1;
}

void AddFace(PolyMesh& result, const PolyMesh& source, int f, const int* points, const int* corners, int n) {
    result.F.push_back(std::vector<int>(points, points + n));
    result.Fmat.push_back(f < (int)source.Fmat.size() ? source.Fmat[f] : 0);
    result.Fsmooth.push_back(0);
    result.Fsrc.push_back(PolySrcOf(source, f));
    std::vector<float> uv;
    std::vector<unsigned char> color;
    if (f < (int)source.Fuv.size() && source.Fuv[f].size() == source.F[f].size() * 2) {
        for (int k = 0; k < n; ++k)
            uv.insert(uv.end(), source.Fuv[f].begin() + corners[k]*2, source.Fuv[f].begin() + corners[k]*2 + 2);
    } else uv.assign(n * 2, 0.0f);
    if (f < (int)source.Fcol.size() && source.Fcol[f].size() == source.F[f].size() * 4) {
        for (int k = 0; k < n; ++k)
            color.insert(color.end(), source.Fcol[f].begin() + corners[k]*4, source.Fcol[f].begin() + corners[k]*4 + 4);
    } else color.assign(n * 4, 255);
    result.Fuv.push_back(uv);
    result.Fcol.push_back(color);
}

void AddQuad(PolyMesh& result, const PolyMesh& source, int face,
             int a, int b, int c, int d, int ca, int cb) {
    const int points[] = { a, b, c, d };
    const int corners[] = { ca, cb, cb, ca };
    AddFace(result, source, face, points, corners, 4);
}

// Los tramos comunes a dos tubos se cancelan; el contorno restante es la unión interior.
void JunctionArc(std::vector<JunctionEdge>& edges, int from, int to, int face, int corner) {
    for (size_t i = 0; i < edges.size(); ++i) {
        if (edges[i].from == to && edges[i].to == from) {
            edges[i] = edges.back();
            edges.pop_back();
            return;
        }
    }
    edges.push_back(JunctionEdge(from, to, face, corner));
}

void JunctionEnd(std::vector<JunctionEdge>& edges, int a, int b, int c, int face, int corner) {
    JunctionArc(edges, a, b, face, corner);
    JunctionArc(edges, b, c, face, corner);
    JunctionArc(edges, c, a, face, corner);
}

void CloseJunction(PolyMesh& result, const PolyMesh& source, std::vector<JunctionEdge>& edges) {
    while (!edges.empty()) {
        const JunctionEdge seed = edges.back();
        edges.pop_back();
        std::vector<int> ring(1, seed.from);
        int next = seed.to;
        while (next != seed.from) {
            size_t i = 0;
            while (i < edges.size() && edges[i].from != next) ++i;
            if (i == edges.size()) break;
            ring.push_back(next);
            next = edges[i].to;
            edges[i] = edges.back();
            edges.pop_back();
        }
        if (next == seed.from && ring.size() >= 3) {
            const std::vector<int> corners(ring.size(), seed.corner);
            AddFace(result, source, seed.face, &ring[0], &corners[0], (int)ring.size());
        }
    }
}

Vector3 InsetCorner(const PolyMesh& mesh, int face, int corner, const Vector3& normal,
                    float width, bool even) {
    const std::vector<int>& ring = mesh.F[face];
    const size_t n = ring.size();
    const Vector3& p = mesh.P[ring[corner]];
    const Vector3 in = p - mesh.P[ring[(corner + n - 1) % n]];
    const Vector3 out = mesh.P[ring[(corner + 1) % n]] - p;
    const Vector3 left = Vector3::Cross(normal, Unit(in));
    const Vector3 right = Vector3::Cross(normal, Unit(out));
    Vector3 inset = Unit(left + right);
    if (inset.Dot(inset) == 0.0f) inset = right;
    const float angle = inset.Dot(right);
    if (even) width /= angle > 0.25f ? angle : 0.25f;
    const float maxWidth = 0.45f * (std::min)(in.Length(), out.Length());
    return p + inset * (std::min)(width, maxWidth);
}

struct Rails {
    PolyMesh& result;
    const PolyMesh& source;
    const WireframeOptions& options;
    const std::vector<Vector3>& faceNormals;
    const std::vector<Vector3>& vertexNormals;
    const std::vector<float>& width;
    std::vector<int> ridge, border;
    std::vector<std::vector<int> > inset;

    Rails(PolyMesh& dst, const PolyMesh& src, const WireframeOptions& opt,
          const std::vector<Vector3>& fn, const std::vector<Vector3>& vn, const std::vector<float>& w)
        : result(dst), source(src), options(opt), faceNormals(fn), vertexNormals(vn), width(w),
          ridge(src.P.size(), -1), border(src.P.size(), -1), inset(src.F.size()) {}

    int Center(int vertex, bool outer) {
        int& index = outer ? ridge[vertex] : border[vertex];
        if (index < 0) {
            const float rise = width[vertex] * (options.offset + (outer ? 1.0f : -1.0f));
            index = AddPoint(result, source.P[vertex] + vertexNormals[vertex] * rise);
        }
        return index;
    }
    int Inset(int face, int corner, int vertex) {
        std::vector<int>& points = inset[face];
        if (points.empty()) points.assign(source.F[face].size(), -1);
        if (points[corner] < 0) {
            const Vector3 p = InsetCorner(source, face, corner, faceNormals[face], width[vertex], options.even);
            points[corner] = AddPoint(result, p + vertexNormals[vertex] * (width[vertex] * options.offset));
        }
        return points[corner];
    }
};
}

void WireframePoly(PolyMesh& mesh, const WireframeOptions& options) {
    if (!(options.thickness > 0.0f) || mesh.F.empty()) return;
    const size_t nv = mesh.P.size();
    std::map<EdgeKey, EdgeUses> edges;
    std::vector<Vector3> faceNormals(mesh.F.size(), Vector3(0, 0, 0));
    std::vector<Vector3> normals(nv, Vector3(0, 0, 0));
    std::vector<Vector3> fallback(nv, Vector3(0, 0, 0));
    for (size_t f = 0; f < mesh.F.size(); ++f) {
        const std::vector<int>& ring = mesh.F[f];
        if (ring.size() < 3) continue;
        bool valid = true;
        for (size_t c = 0; c < ring.size() && valid; ++c)
            valid = ring[c] >= 0 && (size_t)ring[c] < nv && ring[c] != ring[(c + 1) % ring.size()];
        if (!valid) continue;
        const Vector3 area = FaceArea(mesh, ring);
        faceNormals[f] = Unit(area);
        if (faceNormals[f].Dot(faceNormals[f]) == 0.0f) continue;
        for (size_t c = 0; c < ring.size(); ++c) {
            const int a = ring[c], b = ring[(c + 1) % ring.size()];
            normals[a] += area;
            fallback[a] = faceNormals[f];
            edges[EdgeKey((std::min)(a,b), (std::max)(a,b))].Add((int)f, (int)c);
        }
    }
    std::vector<float> width(nv, options.thickness * 0.5f);
    if (options.relative) {
        std::vector<float> length(nv, 0.0f);
        std::vector<int> degree(nv, 0);
        for (std::map<EdgeKey, EdgeUses>::const_iterator it = edges.begin(); it != edges.end(); ++it) {
            const int a = it->first.first, b = it->first.second;
            const float size = (mesh.P[a] - mesh.P[b]).Length();
            length[a] += size; length[b] += size;
            ++degree[a]; ++degree[b];
        }
        for (size_t v = 0; v < nv; ++v) if (degree[v]) width[v] *= length[v] / degree[v];
    }
    for (size_t v = 0; v < nv; ++v) {
        normals[v] = Unit(normals[v]);
        if (normals[v].Dot(normals[v]) == 0.0f) normals[v] = fallback[v];
    }

    PolyMesh result;
    if (!options.replace) result = mesh;
    result.Fmat.resize(result.F.size(), 0);
    result.Fsmooth.resize(result.F.size(), -1);
    result.Fuv.resize(result.F.size());
    result.Fcol.resize(result.F.size());
    PolySrcFit(result);
    std::vector<std::vector<JunctionEdge> > joints(nv);
    Rails rails(result, mesh, options, faceNormals, normals, width);
    for (std::map<EdgeKey, EdgeUses>::const_iterator it = edges.begin(); it != edges.end(); ++it) {
        const EdgeUses& uses = it->second;
        if (uses.count > 2 || (uses.count == 1 && !options.boundary)) continue;
        const int f = uses.side[0].face, ca = uses.side[0].corner;
        const int cb = (ca + 1) % (int)mesh.F[f].size();
        const int a = mesh.F[f][ca], b = mesh.F[f][cb];
        const int ra = rails.Center(a, true), rb = rails.Center(b, true);
        const int qa = rails.Inset(f, ca, a), qb = rails.Inset(f, cb, b);
        int sa, sb;
        if (uses.count == 2) {
            const int g = uses.side[1].face, c = uses.side[1].corner;
            const int d = (c + 1) % (int)mesh.F[g].size();
            const int ga = mesh.F[g][c] == a ? c : d, gb = ga == c ? d : c;
            sa = rails.Inset(g, ga, a);
            sb = rails.Inset(g, gb, b);
            AddQuad(result, mesh, g, rb, ra, sa, sb, gb, ga);
        } else {
            sa = rails.Center(a, false); sb = rails.Center(b, false);
            AddQuad(result, mesh, f, rb, ra, sa, sb, cb, ca);
        }
        AddQuad(result, mesh, f, ra, rb, qb, qa, ca, cb);
        AddQuad(result, mesh, f, qa, qb, sb, sa, ca, cb);
        JunctionEnd(joints[a], ra, qa, sa, f, ca);
        JunctionEnd(joints[b], rb, sb, qb, f, cb);
    }
    for (size_t v = 0; v < nv; ++v) CloseJunction(result, mesh, joints[v]);
    if (result.F.size() > (options.replace ? 0 : mesh.F.size())) {
        std::set<EdgeKey> generatedEdges(result.E.begin(), result.E.end());
        const size_t firstNew = options.replace ? 0 : mesh.F.size();
        for (size_t f = firstNew; f < result.F.size(); ++f) {
            const std::vector<int>& ring = result.F[f];
            for (size_t c = 0; c < ring.size(); ++c) {
                const int a = ring[c], b = ring[(c + 1) % ring.size()];
                generatedEdges.insert(a < b ? EdgeKey(a,b) : EdgeKey(b,a));
            }
        }
        result.E.assign(generatedEdges.begin(), generatedEdges.end());
        mesh.P.swap(result.P); mesh.F.swap(result.F); mesh.Fmat.swap(result.Fmat);
        mesh.Fsmooth.swap(result.Fsmooth); mesh.Fuv.swap(result.Fuv); mesh.Fcol.swap(result.Fcol);
        mesh.Fsrc.swap(result.Fsrc); mesh.Fcorner.clear(); mesh.E.swap(result.E);
    }
}

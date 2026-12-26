// Occlusion of the segment from a lit PSX surface to a local light. The two
// trees let animated casters move without rebuilding the room geometry.
struct ShadowTriangle {
    Vector3 a, ab, ac, center;
};
struct ShadowBounds {
    Vector3 lo, hi;
    ShadowBounds() : lo(1e30f,1e30f,1e30f), hi(-1e30f,-1e30f,-1e30f) {}
    void Include(const Vector3& p) {
        for (int k = 0; k < 3; ++k) {
            lo[k] = (std::min)(lo[k], p[k]);
            hi[k] = (std::max)(hi[k], p[k]);
        }
    }
};
struct ShadowNode {
    ShadowBounds bounds;
    int begin, end, left, right;
};
struct CenterOrder {
    int axis;
    explicit CenterOrder(int k) : axis(k) {}
    bool operator()(const ShadowTriangle& a, const ShadowTriangle& b) const { return a.center[axis] < b.center[axis]; }
};
struct PointCasterTree {
    uint64_t stamp;
    std::vector<ShadowTriangle> triangles;
    std::vector<ShadowNode> nodes;
    PointCasterTree() : stamp(0) {}
    int Build(int begin, int end) {
        ShadowNode n;
        n.begin = begin; n.end = end; n.left = n.right = -1;
        ShadowBounds centers;
        for (int i = begin; i < end; ++i) {
            const ShadowTriangle& t = triangles[i];
            n.bounds.Include(t.a); n.bounds.Include(t.a+t.ab); n.bounds.Include(t.a+t.ac);
            centers.Include(t.center);
        }
        const int index = (int)nodes.size();
        nodes.push_back(n);
        if (end - begin > 8) {
            const Vector3 span = centers.hi - centers.lo;
            int axis = span.x > span.y ? 0 : 1;
            if (span.z > span[axis]) axis = 2;
            const int mid = begin + (end-begin)/2;
            std::nth_element(triangles.begin()+begin, triangles.begin()+mid, triangles.begin()+end, CenterOrder(axis));
            const int left = Build(begin, mid), right = Build(mid, end);
            nodes[index].left = left; nodes[index].right = right;
        }
        return index;
    }
    void Append(const Piece& piece) {
        Geo geo; if (!GeoOf(piece.m, geo)) return;
        const std::vector<MaterialGroup>& groups = geo.idx == piece.m->genFaces
            ? piece.m->genMaterialsGroup : piece.m->materialsGroup;
        for (size_t g = 0; g < (groups.empty() ? (size_t)1 : groups.size()); ++g) {
            const MaterialGroup* part = groups.empty() ? NULL : &groups[g];
            if (part && !MaterialProjects(part->material)) continue;
            const int first = part ? part->startDrawn : 0, count = part ? part->indicesDrawnCount : geo.n;
            if (first < 0 || first > geo.n || count < 3 || count > geo.n-first) continue;
            for (int i = first; i+2 < first+count; i+=3) {
                if ((unsigned)geo.idx[i] >= (unsigned)geo.nv ||
                    (unsigned)geo.idx[i+1] >= (unsigned)geo.nv || (unsigned)geo.idx[i+2] >= (unsigned)geo.nv) continue;
                Vector3 p[3];
                for (int k = 0; k < 3; ++k) {
                    const float* v = geo.pos+3*geo.idx[i+k];
                    p[k] = piece.W * Vector3(v[0], v[1], v[2]);
                }
                ShadowTriangle t = {p[0], p[1]-p[0], p[2]-p[0], (p[0]+p[1]+p[2])*(1.f/3.f)};
                triangles.push_back(t);
            }
        }
    }
    bool Hit(int index, const Vector3& p, const Vector3& d, const Vector3& inv, float start) const {
        const ShadowNode& n = nodes[index];
        float nearT = start, farT = 1.f;
        for (int k = 0; k < 3; ++k) {
            if (!inv[k]) {
                if (p[k] < n.bounds.lo[k] || p[k] > n.bounds.hi[k]) return false;
            } else {
                float a = (n.bounds.lo[k]-p[k])*inv[k], b = (n.bounds.hi[k]-p[k])*inv[k];
                if (a > b) std::swap(a,b);
                nearT = (std::max)(nearT,a); farT = (std::min)(farT,b);
                if (nearT > farT) return false;
            }
        }
        if (n.left >= 0) return Hit(n.left,p,d,inv,start) || Hit(n.right,p,d,inv,start);
        for (int i = n.begin; i < n.end; ++i)
            if (TriangleHit(i,p,d,start)) return true;
        return false;
    }
    bool TriangleHit(int i, const Vector3& p, const Vector3& d, float start) const {
        const ShadowTriangle& t = triangles[i];
        const Vector3 h = Vector3::Cross(d,t.ac);
        const float det = t.ab.Dot(h);
        if (fabsf(det) < 1e-12f) return false;
        const Vector3 s = p-t.a;
        const float u = s.Dot(h)/det;
        if (u < 0 || u > 1) return false;
        const Vector3 q = Vector3::Cross(s,t.ab);
        const float v = d.Dot(q)/det;
        if (v < 0 || u+v > 1) return false;
        const float distance = t.ac.Dot(q)/det;
        return distance > start && distance < 1.f;
    }
};
static PointCasterTree gPointCasters[2];
// A point light sees a fixed set of triangles in each small angular region.
// Index the static casters once in light space. The final segment/triangle test
// remains exact, including for sub-texel casters and shared edges.
struct AngularShadowIndex {
    enum { Side = 48, BinCount = 6*Side*Side };
    struct Entry { int triangle, next; float nearest; };
    struct Bin {
        int head, cover;
        float coverFar, nearest;
        Bin() : head(-1), cover(-1), coverFar(0), nearest(0) {}
    };
    std::vector<Bin> bins;
    std::vector<Entry> entries;
    Vector3 origin;
    uint64_t stamp;
    bool pending;
    AngularShadowIndex() : stamp(0), pending(false) {}

    static int Cell(float x) {
        return (std::max)(0, (std::min)(Side-1, (int)((x+1.f)*(Side/2.f))));
    }
    void Prepare(const PointCasterTree& tree, const Vector3& lamp) {
        if (stamp != tree.stamp || memcmp(&origin.x, &lamp.x, 3*sizeof(float))) {
            // Moving lights or edited casters keep the BVH until they settle.
            origin = lamp;
            stamp = tree.stamp;
            bins.clear();
            entries.clear();
            pending = true;
            return;
        }
        if (!pending) return;
        pending = false;
        bins.assign(BinCount, Bin());
        entries.clear();
        for (size_t i = 0; i < tree.triangles.size(); ++i) {
            const ShadowTriangle& tri = tree.triangles[i];
            const Vector3 a = tri.a-lamp, b = a+tri.ab, c = a+tri.ac;
            const Vector3 normal = Vector3::Cross(tri.ab,tri.ac);
            const double plane = (double)normal.x*a.x + (double)normal.y*a.y + (double)normal.z*a.z;
            if (plane == 0.0) continue;
            const float sign = plane > 0.0 ? 1.f : -1.f;
            const Vector3 edges[] = {Vector3::Cross(a,b)*sign, Vector3::Cross(b,c)*sign, Vector3::Cross(c,a)*sign};
            for (int face = 0; face < 6; ++face) {
                const int z = face/2, x = (z+1)%3, y = (z+2)%3;
                const float side = face%2 ? -1.f : 1.f;
                const float az = a[z]*side, bz = b[z]*side, cz = c[z]*side;
                if (az <= 0.f && bz <= 0.f && cz <= 0.f) continue;
                int left = 0, right = Side-1, bottom = 0, top = Side-1;
                if (az > 0.f && bz > 0.f && cz > 0.f) {
                    const float u[] = {a[x]/az, b[x]/bz, c[x]/cz};
                    const float v[] = {a[y]/az, b[y]/bz, c[y]/cz};
                    const float loX = *std::min_element(u,u+3), hiX = *std::max_element(u,u+3);
                    const float loY = *std::min_element(v,v+3), hiY = *std::max_element(v,v+3);
                    if (loX>1.00001f || hiX< -1.00001f || loY>1.00001f || hiY< -1.00001f) continue;
                    left=Cell((std::max)(-1.f,loX-1e-5f)); right=Cell((std::min)(1.f,hiX+1e-5f));
                    bottom=Cell((std::max)(-1.f,loY-1e-5f)); top=Cell((std::min)(1.f,hiY+1e-5f));
                }
                float radius[3];
                for (int k=0;k<3;++k)
                    radius[k]=(fabsf(edges[k][x])+fabsf(edges[k][y]))/Side + 1e-5f*(fabsf(edges[k].x)+fabsf(edges[k].y)+fabsf(edges[k].z));
                const double depthSpan=(fabs(normal[x])+fabs(normal[y]))/(Side*fabs(plane));
                for (int j=bottom;j<=top;++j) for (int h=left;h<=right;++h) {
                    const float u=(2*h+1.f)/Side-1.f, v=(2*j+1.f)/Side-1.f;
                    bool inside=true, overlaps=true;
                    for (int k=0;k<3;++k) {
                        const float e=edges[k][x]*u+edges[k][y]*v+edges[k][z]*side;
                        if (e < -radius[k]) { overlaps=false; break; }
                        if (e <= radius[k]) inside=false;
                    }
                    if (!overlaps) continue;
                    const double invZ=(normal[x]*(double)u+normal[y]*(double)v+normal[z]*side)/plane;
                    const float nearest=(float)((invZ+depthSpan)*1.00005 + 1e-8);
                    Bin& bin=bins[(face*Side+j)*Side+h];
                    if (nearest < bin.coverFar || nearest<=0.f) continue;
                    if (inside && invZ-depthSpan > bin.coverFar) {
                        bin.cover=(int)i;
                        bin.coverFar=(float)((invZ-depthSpan)*0.99995);
                    }
                    // Overlapping geometry can make a grid much larger than its BVH.
                    // Keep the exact BVH path if the acceleration budget is exhausted.
                    if (entries.size() >= (1u<<19)) {
                        std::vector<Entry>().swap(entries);
                        std::vector<Bin>().swap(bins);
                        return;
                    }
                    const Entry e={(int)i,bin.head,nearest};
                    bin.head=(int)entries.size();
                    bin.nearest=(std::max)(bin.nearest,nearest);
                    entries.push_back(e);
                }
            }
        }
    }

    bool Hit(const PointCasterTree& tree, const Vector3& p, const Vector3& toLamp, float start) const {
        const float ax=fabsf(toLamp.x), ay=fabsf(toLamp.y), az=fabsf(toLamp.z);
        const int z=ax>=ay && ax>=az ? 0 : ay>=az ? 1 : 2;
        const float depth=fabsf(toLamp[z]);
        if (depth<1e-12f) return false;
        const float inv=1.f/depth;
        const int face=z*2+(toLamp[z]>0.f ? 1 : 0);
        const int u=Cell(-toLamp[(z+1)%3]*inv), v=Cell(-toLamp[(z+2)%3]*inv);
        const Bin& bin=bins[(face*Side+v)*Side+u];
        if (bin.nearest<inv) return false;
        if (bin.cover>=0 && tree.TriangleHit(bin.cover,p,toLamp,start)) return true;
        for (int i=bin.head; i>=0; i=entries[i].next) {
            const Entry& e=entries[i];
            if (e.triangle!=bin.cover && e.nearest>=bin.coverFar && e.nearest>=inv &&
                tree.TriangleHit(e.triangle,p,toLamp,start)) return true;
        }
        return false;
    }
};
static AngularShadowIndex gPointIndex;
// A surface sample is often shared by neighboring triangles and by consecutive
// frames. Keep the two visibility results separate so an animated hand only
// invalidates intersections with moving geometry.
struct PointShadowSample {
    Vector3 p, light;
    float bias;
    uint64_t stamp[2];
    bool hit[2];
};
static bool PointBlocked(const Vector3& p, const Vector3& light) {
    static std::vector<PointShadowSample> cache(1u << 16);
    unsigned bits[6];
    memcpy(bits,&p.x,3*sizeof(float));
    memcpy(bits+3,&light.x,3*sizeof(float));
    unsigned key = 0;
    for (int i=0;i<6;++i) key=(key^bits[i])*16777619u;
    key ^= key>>16;
    PointShadowSample& sample = cache[key & (cache.size()-1)];
    if (memcmp(&sample.p.x,bits,3*sizeof(float)) || memcmp(&sample.light.x,bits+3,3*sizeof(float)) || sample.bias!=g_shadows.bias) {
        sample.p = p; sample.light = light; sample.bias = g_shadows.bias;
        sample.stamp[0] = sample.stamp[1] = 0;
    }
    for (int k=0;k<2;++k) {
        const PointCasterTree& tree = gPointCasters[k];
        if (tree.nodes.empty()) continue;
        if (sample.stamp[k]!=tree.stamp) {
            const Vector3 d = light-p;
            Vector3 inv;
            for (int axis=0;axis<3;++axis) inv[axis] = fabsf(d[axis]) > 1e-12f ? 1.f/d[axis] : 0.f;
            const float start = (std::max)(1e-6f, g_shadows.bias*0.0002f/(std::max)(0.0001f,d.Length()));
            sample.hit[k] = k==0 && gPointIndex.stamp==tree.stamp && !gPointIndex.bins.empty() && !memcmp(&gPointIndex.origin.x,&light.x,3*sizeof(float))
                ? gPointIndex.Hit(tree,p,d,start) : tree.Hit(0,p,d,inv,start);
            sample.stamp[k] = tree.stamp;
        }
        if (sample.hit[k]) return true;
    }
    return false;
}
static void PreparePointCasters(const std::vector<Piece>& pieces, Light** lights, int resolution) {
    std::vector<LocalCaster> casters;
    LocalCasters(pieces,casters);
    for (int k=0;k<2;++k) {
        uint64_t stamp = kShadowSeed;
        for (size_t i=0;i<pieces.size();++i)
            if (pieces[i].projects && casters[i].dynamic == (k!=0))
                stamp = ShadowHash(stamp,&casters[i].stamp,sizeof(stamp));
        PointCasterTree& tree = gPointCasters[k];
        if (tree.stamp == stamp) continue;
        tree.triangles.clear(); tree.nodes.clear();
        for (size_t i=0;i<pieces.size();++i)
            if (pieces[i].projects && casters[i].dynamic == (k!=0)) tree.Append(pieces[i]);
        if (!tree.triangles.empty()) tree.Build(0,(int)tree.triangles.size());
        tree.stamp = stamp;
    }
#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32) || defined(__EMSCRIPTEN__)
    for (int slot=0;slot<MAX_LIGHTS && !gPointCasters[0].nodes.empty();++slot) {
        Light* l=lights[slot];
        if (!l || l->directional || !l->projectsShadow || l->intensity<=0.f) continue;
        Matrix4 world; l->GetWorldMatrix(world);
        gPointIndex.Prepare(gPointCasters[0], world*Vector3(l->position[0],l->position[1],l->position[2]));
        break;
    }
#endif
    W3dPSXPointShadows.blocked = PointBlocked;
    W3dPSXPointShadows.resolution = (std::max)(128,(std::min)(8192,resolution));
    W3dPSXPointShadows.start = g_shadows.minDistance;
    W3dPSXPointShadows.end = g_shadows.distance;
    const float span = (std::max)(0.0001f, g_shadows.distance-g_shadows.minDistance);
    W3dPSXPointShadows.fadeStart = g_shadows.distance-ShadowFadeWidth(span,g_shadows.border);
    for (int k=0;k<3;++k) W3dPSXPointShadows.transmission[k] = 1.f-g_shadows.intensity*(1.f-g_shadows.color[k]);
}

#include "animation/W3dSpring.h"
#include "animation/W3dSpringSolver.h"
#include "objects/Armature.h"
#include <map>
#include <algorithm>
#include <chrono>
#include <string.h>

namespace {
struct Entry {
    W3dSpringData d;
    W3dSpringState st;
    int pending; float acc, awakeTime; int idle; bool awake;
    // cache (se rearma si cambian los huesos o los parametros)
    bool cacheOk; size_t cacheN;
    std::vector<int> boneOf, colBoneOf, ord;
    std::vector<W3dSpringBoneIn> in;
    std::vector<Vector3> uiColOffset; std::vector<int> uiColBone; std::vector<float> uiColR;
    bool anyEnabled;
    Entry() : pending(0), acc(0), awakeTime(0), idle(0), awake(true), cacheOk(false), cacheN(0), anyEnabled(false) {}
};
std::map<const Armature*, Entry*> gE;
Entry* Find(const Armature* a) { std::map<const Armature*, Entry*>::iterator it = gE.find(a); return it == gE.end() ? NULL : it->second; }
Entry* Make(const Armature* a) { Entry*& e = gE[a]; if (!e) e = new Entry(); return e; }
void Invalidate(Entry* e) { e->cacheOk = false; }
void WakeE(Entry* e) { e->awake = true; e->awakeTime = 0; e->idle = 0; }
void DropIfEmpty(const Armature* a) {
    Entry* e = Find(a);
    if (e && e->d.list.empty() && e->d.cols.empty()) { delete e; gE.erase(a); }
}
int BoneIndexByName(const Armature* a, const std::string& n) {
    for (size_t i = 0; i < a->bones.size(); i++) if (a->bones[i].name == n) return (int)i;
    return -1;
}
// punta del hueso en el espacio local del hueso (bind^-1 * tail): para los huesos sin eje propio
Vector3 TailLocal(const Armature* a, int i) {
    const W3dBone& b = a->bones[i];
    Matrix4 inv; if (!Matrix4::InvertAffine(b.bind, inv)) inv.Identity();
    return inv * b.tail;
}
void Rebuild(Entry* e, const Armature* a) {
    const size_t N = a->bones.size();
    e->cacheN = N;
    e->boneOf.assign(e->d.list.size(), -1);
    e->colBoneOf.assign(e->d.cols.size(), -1);
    std::map<std::string, int> idx;
    for (size_t i = N; i-- > 0;) idx[a->bones[i].name] = (int)i;   // (el primero con ese nombre gana)
    e->in.assign(N, W3dSpringBoneIn());
    std::vector<char> aff(N, 0);
    e->anyEnabled = false;
    for (size_t k = 0; k < e->d.list.size(); k++) {
        std::map<std::string, int>::iterator it = idx.find(e->d.list[k].first);
        if (it == idx.end()) continue;
        const int i = it->second; e->boneOf[k] = i;
        const W3dSpringParams& p = e->d.list[k].second;
        if (!p.enabled) continue;
        W3dSpringBoneIn& b = e->in[i];
        b.spring = true; b.stiffness = p.stiffness; b.drag = p.drag; b.gravityPower = p.gravityPower;
        b.gravityDir = p.gravityDir; b.hitRadius = p.hitRadius; b.colMask = p.colMask;
        b.axis = p.hasAxis ? p.axis : TailLocal(a, i);
        e->anyEnabled = true;
    }
    for (size_t i = 0; i < N; i++) e->in[i].parent = a->bones[i].parent;
    // huesos AFECTADOS (resortes y sus descendientes), padres primero (por profundidad)
    std::vector<std::pair<int, int> > order;
    for (size_t i = 0; i < N; i++) {
        int depth = 0; bool hit = false; int p = (int)i, guard = 0;
        while (p >= 0 && p < (int)N && guard++ <= (int)N) { if (e->in[p].spring) hit = true; p = a->bones[p].parent; depth++; }
        if (hit) order.push_back(std::make_pair(depth, (int)i));
    }
    std::sort(order.begin(), order.end());
    e->ord.clear(); for (size_t k = 0; k < order.size(); k++) e->ord.push_back(order[k].second);
    for (size_t k = 0; k < e->d.cols.size(); k++) {
        std::map<std::string, int>::iterator it = idx.find(e->d.cols[k].bone);
        if (it != idx.end()) e->colBoneOf[k] = it->second;
    }
    // colliders propios del hueso (el "Collider Radius" del panel): esfera sobre su eje cabeza->punta
    e->uiColOffset.clear(); e->uiColBone.clear(); e->uiColR.clear();
    for (size_t k = 0; k < e->d.list.size(); k++) {
        const W3dSpringParams& p = e->d.list[k].second;
        if (p.colRadius <= 0.0f || e->boneOf[k] < 0) continue;
        e->uiColBone.push_back(e->boneOf[k]); e->uiColR.push_back(p.colRadius);
        e->uiColOffset.push_back(TailLocal(a, e->boneOf[k]) * p.colAt);
    }
    e->cacheOk = true;
}
void Ensure(Entry* e, const Armature* a) { if (!e->cacheOk || e->cacheN != a->bones.size()) Rebuild(e, a); }
inline float ColScale(const Matrix4& B) { return sqrtf(B.m[0]*B.m[0] + B.m[1]*B.m[1] + B.m[2]*B.m[2]); }
}

const W3dSpringList* W3dSpringListOf(const Armature* a) { Entry* e = Find(a); return (e && !e->d.list.empty()) ? &e->d.list : NULL; }
const W3dSpringColList* W3dSpringColsOf(const Armature* a) { Entry* e = Find(a); return (e && !e->d.cols.empty()) ? &e->d.cols : NULL; }
const W3dSpringParams* W3dSpringFind(const Armature* a, const std::string& bone) {
    Entry* e = Find(a); if (!e) return NULL;
    for (size_t i = 0; i < e->d.list.size(); i++) if (e->d.list[i].first == bone) return &e->d.list[i].second;
    return NULL;
}
W3dSpringParams* W3dSpringGet(Armature* a, const std::string& bone, bool create) {
    Entry* e = Find(a);
    if (e) for (size_t i = 0; i < e->d.list.size(); i++) if (e->d.list[i].first == bone) return &e->d.list[i].second;
    if (!create || !a) return NULL;
    e = Make(a);
    e->d.list.push_back(std::make_pair(bone, W3dSpringParams()));
    Invalidate(e); WakeE(e);
    return &e->d.list.back().second;
}
void W3dSpringRemove(Armature* a, const std::string& bone) {
    Entry* e = Find(a); if (!e) return;
    for (size_t i = 0; i < e->d.list.size(); i++) if (e->d.list[i].first == bone) { e->d.list.erase(e->d.list.begin() + i); break; }
    Invalidate(e); WakeE(e); e->st.Reset();
    DropIfEmpty(a);
}
void W3dSpringRename(Armature* a, const std::string& oldName, const std::string& newName) {
    Entry* e = Find(a); if (!e) return;
    for (size_t i = 0; i < e->d.list.size(); i++) if (e->d.list[i].first == oldName) e->d.list[i].first = newName;
    for (size_t i = 0; i < e->d.cols.size(); i++) if (e->d.cols[i].bone == oldName) e->d.cols[i].bone = newName;
    Invalidate(e);
}
int W3dSpringBoneIdx(const Armature* a, size_t k) {
    Entry* e = Find(a); if (!e || k >= e->d.list.size()) return -1;
    Ensure(e, a); return k < e->boneOf.size() ? e->boneOf[k] : -1;
}
int W3dSpringColBoneIdx(const Armature* a, size_t k) {
    Entry* e = Find(a); if (!e || k >= e->d.cols.size()) return -1;
    Ensure(e, a); return k < e->colBoneOf.size() ? e->colBoneOf[k] : -1;
}
int W3dSpringApplyToChildren(Armature* a, int bone) {
    if (!a || bone < 0 || bone >= (int)a->bones.size()) return 0;
    const W3dSpringParams* src = W3dSpringFind(a, a->bones[bone].name); if (!src) return 0;
    const W3dSpringParams p = *src; int n = 0;
    for (size_t i = 0; i < a->bones.size(); i++) {
        if ((int)i == bone) continue;
        int q = a->bones[i].parent, guard = 0; bool desc = false;
        while (q >= 0 && q < (int)a->bones.size() && guard++ <= (int)a->bones.size()) { if (q == bone) { desc = true; break; } q = a->bones[q].parent; }
        if (!desc) continue;
        W3dSpringParams* d = W3dSpringGet(a, a->bones[i].name, true);
        if (!d) continue;
        const bool hadAxis = d->hasAxis; const Vector3 ax = d->axis;
        *d = p; d->hasAxis = hadAxis; d->axis = ax; d->colRadius = 0.0f; d->colAt = 0.0f;   // (el eje y el collider son de cada hueso)
        n++;
    }
    W3dSpringWake(a); return n;
}
void W3dSpringAddCol(Armature* a, const W3dSpringCol& c) {
    if (!a) return; Entry* e = Make(a); e->d.cols.push_back(c); Invalidate(e); WakeE(e);
}
void W3dSpringWake(Armature* a) { Entry* e = Find(a); if (e) { Invalidate(e); WakeE(e); } }
void W3dSpringReset(Armature* a) { Entry* e = Find(a); if (e) { e->st.Reset(); e->pending = 0; WakeE(e); } }
void W3dSpringTake(const Armature* a, W3dSpringData& out) { Entry* e = Find(a); if (e) out = e->d; else { out.list.clear(); out.cols.clear(); } }
void W3dSpringPut(Armature* a, const W3dSpringData& d) {
    if (!a) return;
    if (d.list.empty() && d.cols.empty()) { Entry* e = Find(a); if (e) { e->d = d; e->st.Reset(); Invalidate(e); } DropIfEmpty(a); return; }
    Entry* e = Make(a); e->d = d; e->st.Reset(); e->pending = 0; Invalidate(e); WakeE(e);
}
static bool SameParams(const W3dSpringParams& a, const W3dSpringParams& b) { return a.enabled == b.enabled
    && a.stiffness == b.stiffness && a.drag == b.drag && a.gravityPower == b.gravityPower && a.gravityDir.x == b.gravityDir.x && a.gravityDir.y == b.gravityDir.y
    && a.gravityDir.z == b.gravityDir.z && a.hitRadius == b.hitRadius && a.colRadius == b.colRadius && a.colAt == b.colAt && a.hasAxis == b.hasAxis
    && a.axis.x == b.axis.x && a.axis.y == b.axis.y && a.axis.z == b.axis.z && a.colMask == b.colMask; }
bool W3dSpringSame(const Armature* a, const W3dSpringData& d) {
    Entry* e = Find(a);
    static const W3dSpringData none; const W3dSpringData& cur = e ? e->d : none;
    if (cur.list.size() != d.list.size() || cur.cols.size() != d.cols.size()) return false;
    for (size_t i = 0; i < d.list.size(); i++) if (cur.list[i].first != d.list[i].first || !SameParams(cur.list[i].second, d.list[i].second)) return false;
    return true;
}
void W3dSpringCopy(Armature* dst, const Armature* src) {
    Entry* e = Find(src); if (!e || !dst) return;
    W3dSpringPut(dst, e->d);
}
void W3dSpringForget(const Armature* a) { Entry* e = Find(a); if (e) { delete e; gE.erase(a); } }

bool W3dSpringActive(const Armature* a) { Entry* e = Find(a); if (!e) return false; for (size_t i = 0; i < e->d.list.size(); i++) if (e->d.list[i].second.enabled) return true; return false; }
bool W3dSpringDue(Armature* a, const Matrix4& Wa) {
    Entry* e = Find(a); if (!e) return false;
    if (!e->st.haveWa || memcmp(Wa.m, e->st.lastWa.m, sizeof(Wa.m)) != 0) { WakeE(e); if (e->pending < 1) e->pending = 1; }   // el objeto se movio
    return e->pending > 0;
}
void W3dSpringTouch(Armature* a) { Entry* e = Find(a); if (e) WakeE(e); }
void W3dSpringEval(Armature* a, const Matrix4& Wa, std::vector<Matrix4>& world) {
    Entry* e = Find(a); if (!e) return;
    Ensure(e, a);
    if (e->ord.empty() || world.size() != a->bones.size()) return;
    static std::vector<Matrix4> base; base = world;                  // el FK sin resortes
    static std::vector<W3dSpringCollider> cols; cols.clear();
    for (size_t k = 0; k < e->d.cols.size(); k++) {
        const int bi = e->colBoneOf[k]; if (bi < 0) continue;
        const W3dSpringCol& c = e->d.cols[k]; const Matrix4& B = base[bi];
        W3dSpringCollider o; o.a = B * c.offset; o.b = B * c.tail; o.r = c.radius * ColScale(B); o.capsule = c.capsule; o.mask = c.groups;
        cols.push_back(o);
    }
    for (size_t k = 0; k < e->uiColBone.size(); k++) {
        const Matrix4& B = base[e->uiColBone[k]];
        W3dSpringCollider o; o.a = B * e->uiColOffset[k]; o.r = e->uiColR[k] * ColScale(B);
        cols.push_back(o);
    }
    const int steps = std::min(e->pending, (int)W3D_SPRING_MAX_STEPS);
    e->pending = 0; e->idle = 0;
    bool calm = true;
    W3dSpringSolve(e->in, e->ord, base, world, e->st, cols, steps, Wa, calm);
    if (steps > 0 && calm) e->awake = false;
}
bool W3dSpringsTick() {
    typedef std::chrono::steady_clock Clk;
    static Clk::time_point last; static bool first = true;
    const Clk::time_point now = Clk::now();
    float dt = first ? 0.0f : std::chrono::duration<float>(now - last).count();
    first = false; last = now;
    if (dt > 0.1f) dt = 0.1f;
    bool any = false;
    for (std::map<const Armature*, Entry*>::iterator it = gE.begin(); it != gE.end(); ++it) {
        Entry* e = it->second;
        if (!e->awake || !e->anyEnabled) continue;
        if (e->pending > 0 && ++e->idle > 20) { e->awake = false; e->pending = 0; continue; }   // nadie evalua este armature: dormir
        e->awakeTime += dt;
        if (e->awakeTime > 12.0f) { e->awake = false; e->pending = 0; continue; }               // red de seguridad (jitter eterno)
        e->acc += dt;
        const int n = (int)(e->acc / W3D_SPRING_DT);
        if (n > 0) { e->acc -= n * W3D_SPRING_DT; e->pending += n; if (e->pending > W3D_SPRING_MAX_STEPS) { e->pending = W3D_SPRING_MAX_STEPS; e->acc = 0; } }
        any = true;
    }
    return any;
}

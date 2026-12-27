#include "animation/W3dSpring.h"
#include "animation/W3dSpringSolver.h"
#include "objects/Armature.h"
#include "animation/Animation.h"
#include "animation/SkeletalAnimation.h"
#include <map>
#include <algorithm>
#include <chrono>
#include "base/W3dHost.h"
#include <string.h>

namespace {
#ifndef W3D_NO_EDITOR
bool previewViewport = false;
struct SpringPreview {
    W3dSpringState state;
    std::vector<Matrix4> base;
    bool enabled, active, drawn, awake, refresh;
    int steps;
    float remainder, unseen;
    SpringPreview() : enabled(false), active(false), drawn(false), awake(false), refresh(false), steps(0), remainder(0), unseen(0) {}
    void Reset() {
        state.Reset(); base.clear();
        active = drawn = awake = refresh = false;
        steps = 0; remainder = unseen = 0;
    }
};
#endif
struct Entry {
#ifndef W3D_NO_EDITOR
    SpringPreview preview;
#endif
    W3dSpringData d;
    W3dSpringState st;
    std::vector<Matrix4> previousBase;
    bool rebasePose;
    int lastFrame,clip,kind,fps; unsigned revision; const SceneAnimation* scene;
    int pending; float stepRatio, acc, awakeTime; int idle; bool awake;
    // cache (se rearma si cambian los huesos o los parametros)
    bool cacheOk; size_t cacheN; unsigned settingsHash;
    std::vector<int> boneOf, colBoneOf, ord;
    std::vector<W3dSpringBoneIn> in;
    std::vector<Vector3> uiColOffset; std::vector<int> uiColBone; std::vector<float> uiColR;
    bool anyEnabled;
    Entry() : rebasePose(false),lastFrame(-2147483647),clip(-1),kind(-1),fps(0),revision(0),scene(NULL),pending(0), stepRatio(1.f), acc(0), awakeTime(0), idle(0), awake(true), cacheOk(false), cacheN(0), anyEnabled(false) {}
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
static void HashSetting(unsigned& hash,const void* value,size_t bytes) {
    const unsigned char* data=static_cast<const unsigned char*>(value);
    for (size_t i=0;i<bytes;++i) hash=(hash^data[i])*16777619u;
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
#ifndef W3D_NO_EDITOR
    e->preview.Reset();
    e->preview.enabled = false;
#endif
    for (size_t k = 0; k < e->d.list.size(); k++) {
        std::map<std::string, int>::iterator it = idx.find(e->d.list[k].first);
        if (it == idx.end()) continue;
        const int i = it->second; e->boneOf[k] = i;
        const W3dSpringParams& p = e->d.list[k].second;
        if (!p.enabled || p.animated || p.influence<=0) continue;
        W3dSpringBoneIn& b = e->in[i];
        b.preview = p.preview;
#ifndef W3D_NO_EDITOR
        if (p.preview) e->preview.enabled = true;
#endif
        b.spring = true; b.weight=p.influence; b.stiffness = p.stiffness; b.drag = p.drag; b.gravityPower = p.gravityPower;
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
    unsigned hash=2166136261u;
    for (size_t k=0;k<e->d.list.size();++k) {
        const W3dSpringParams& p=e->d.list[k].second;
        const float v[]={p.enabled?1.f:0.f,p.animated?1.f:0.f,p.influence,p.stiffness,p.drag,p.gravityPower,
                         p.gravityDir.x,p.gravityDir.y,p.gravityDir.z,p.hitRadius,p.colRadius,p.colAt,
                         p.hasAxis?1.f:0.f,p.axis.x,p.axis.y,p.axis.z};
        HashSetting(hash,v,sizeof(v)); HashSetting(hash,&p.colMask,sizeof(p.colMask));
        HashSetting(hash,&e->boneOf[k],sizeof(int));
    }
    for (size_t k=0;k<e->d.cols.size();++k) {
        const W3dSpringCol& c=e->d.cols[k];
        const float v[]={c.offset.x,c.offset.y,c.offset.z,c.tail.x,c.tail.y,c.tail.z,c.radius,c.capsule?1.f:0.f};
        HashSetting(hash,v,sizeof(v)); HashSetting(hash,&c.groups,sizeof(c.groups)); HashSetting(hash,&e->colBoneOf[k],sizeof(int));
    }
    e->settingsHash=hash;
    e->cacheOk = true;
}
void Ensure(Entry* e, const Armature* a) { if (!e->cacheOk || e->cacheN != a->bones.size()) Rebuild(e, a); }
inline float ColScale(const Matrix4& B) { return sqrtf(B.m[0]*B.m[0] + B.m[1]*B.m[1] + B.m[2]*B.m[2]); }
}

static bool SameParams(const W3dSpringParams& a, const W3dSpringParams& b) { return a.preview == b.preview && a.animated == b.animated && a.influence == b.influence && a.enabled == b.enabled
    && a.stiffness == b.stiffness && a.drag == b.drag && a.gravityPower == b.gravityPower && a.gravityDir.x == b.gravityDir.x && a.gravityDir.y == b.gravityDir.y
    && a.gravityDir.z == b.gravityDir.z && a.hitRadius == b.hitRadius && a.colRadius == b.colRadius && a.colAt == b.colAt && a.hasAxis == b.hasAxis
    && a.axis.x == b.axis.x && a.axis.y == b.axis.y && a.axis.z == b.axis.z && a.colMask == b.colMask; }
W3dConstraint* W3dBoneSpring(Armature* a, const std::string& name) {
    const int i=a ? BoneIndexByName(a,name) : -1;
    if (i<0) return NULL;
    const W3dBoneConstraints& stack=a->bones[i].constraints;
    for (int j=0;j<stack.size();++j)
        if (stack.list[j]->type==W3dConstraintType::Spring) return stack.list[j];
    return NULL;
}
static Entry* Sync(const Armature* a) {
    if (!a) return NULL;
    Entry* e=Find(a);
    size_t count=0;
    for (size_t i=0;i<a->bones.size();++i) {
        const W3dBone& b=a->bones[i];
        for (int j=0;j<b.constraints.size();++j) {
            const W3dConstraint* c=b.constraints.list[j];
            if (c->type!=W3dConstraintType::Spring) continue;
            if (!e) e=Make(a);
            W3dSpringParams p=c->spring;
            p.influence=c->Weight();
            p.enabled=p.enabled && c->active;
            if (count==e->d.list.size()) {
                e->d.list.push_back(std::make_pair(b.name,p)); Invalidate(e);
            } else if (e->d.list[count].first!=b.name || !SameParams(e->d.list[count].second,p)) {
                const W3dSpringParams& old=e->d.list[count].second;
                if ((old.enabled!=p.enabled || old.animated!=p.animated) && i<e->st.init.size()) e->st.init[i]=0;
                e->d.list[count]=std::make_pair(b.name,p); Invalidate(e);
            }
            ++count;
            break;
        }
    }
    if (e && count!=e->d.list.size()) { e->d.list.resize(count); Invalidate(e); e->st.Reset(); }
    return e;
}
bool W3dSetSpringAnimated(Armature* a,const std::string& name,bool value) {
    W3dConstraint* c=W3dBoneSpring(a,name);
    if (!c) return false;
    if (c->spring.animated!=value) { ++g_animationCacheGeneration; c->spring.animated=value; a->poseDirty=true; W3dSpringWake(a); }
    return true;
}
const W3dSpringList* W3dSpringListOf(const Armature* a) { Entry* e = Sync(a); return (e && !e->d.list.empty()) ? &e->d.list : NULL; }
const W3dSpringColList* W3dSpringColsOf(const Armature* a) { Entry* e = Find(a); return (e && !e->d.cols.empty()) ? &e->d.cols : NULL; }
const W3dSpringParams* W3dSpringFind(const Armature* a, const std::string& bone) {
    W3dConstraint* c=W3dBoneSpring(const_cast<Armature*>(a),bone);
    return c ? &c->spring : NULL;
}
W3dSpringParams* W3dSpringGet(Armature* a,const std::string& name,bool create) {
    W3dConstraint* c=W3dBoneSpring(a,name);
    if (!c && create && a) {
        const int i=BoneIndexByName(a,name);
        if (i<0) return NULL;
        c=new W3dConstraint(W3dConstraintType::Spring);
        W3dConstraintBoneDefaults(c); c->name="Spring";
        a->bones[i].constraints.list.push_back(c);
        a->poseDirty=true;
    }
    return c ? &c->spring : NULL;
}
void W3dSpringRemove(Armature* a,const std::string& name) {
    const int i=a ? BoneIndexByName(a,name) : -1;
    if (i<0) return;
    W3dBoneConstraints& stack=a->bones[i].constraints;
    for (int j=stack.size();j-- > 0;) if (stack.list[j]->type==W3dConstraintType::Spring) {
        delete stack.list[j]; stack.list.erase(stack.list.begin()+j);
        if (stack.active>=j) --stack.active;
    }
    a->poseDirty=true; W3dSpringReset(a);
}
void W3dSpringRename(Armature* a,const std::string& oldName,const std::string& newName) {
    Entry* e=Find(a); if (!e) return;
    for (size_t i=0;i<e->d.cols.size();++i) if (e->d.cols[i].bone==oldName) e->d.cols[i].bone=newName;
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
void W3dSpringReset(Armature* a) { Entry* e = Find(a); if (e) { e->st.Reset(); e->pending=0; e->acc=0; e->kind=-1; WakeE(e); } }
void W3dSpringSwapColliders(Armature* a,W3dSpringColList& saved) {
    Entry* e=Sync(a);
    if (!e && saved.empty()) return;
    if (!e) e=Make(a);
    e->d.cols.swap(saved);
    Invalidate(e);
    W3dSpringReset(a);
    DropIfEmpty(a);
}
void W3dSpringTake(const Armature* a, W3dSpringData& out) { Entry* e = Sync(a); if (e) out = e->d; else { out.list.clear(); out.cols.clear(); } }
void W3dSpringPut(Armature* a, const W3dSpringData& d) {
    if (!a) return;
    for (size_t i=0;i<a->bones.size();++i) {
        if (!W3dBoneSpring(a,a->bones[i].name)) continue;
        size_t k=0; while (k<d.list.size() && d.list[k].first!=a->bones[i].name) ++k;
        if (k==d.list.size()) W3dSpringRemove(a,a->bones[i].name);
    }
    for (size_t k=0;k<d.list.size();++k) {
        W3dSpringParams* p=W3dSpringGet(a,d.list[k].first,true);
        if (p) *p=d.list[k].second;
    }
    Entry* e=Make(a); e->d.cols=d.cols; Invalidate(e); e->st.Reset(); e->pending=0;
    Sync(a); WakeE(e); DropIfEmpty(a); a->poseDirty=true;
}
bool W3dSpringSame(const Armature* a, const W3dSpringData& d) {
    Entry* e = Sync(a);
    static const W3dSpringData none; const W3dSpringData& cur = e ? e->d : none;
    if (cur.list.size() != d.list.size() || cur.cols.size() != d.cols.size()) return false;
    for (size_t i = 0; i < d.list.size(); i++) if (cur.list[i].first != d.list[i].first || !SameParams(cur.list[i].second, d.list[i].second)) return false;
    return true;
}
void W3dSpringCopy(Armature* dst, const Armature* src) {
    if (!src || !dst || dst==src) return;
    W3dSpringData data; W3dSpringTake(src,data);
    for (size_t i=0;i<data.list.size();++i) {
        const W3dSpringParams* p=W3dSpringFind(src,data.list[i].first);
        if (p) data.list[i].second=*p;
    }
    W3dSpringPut(dst,data);
}
void W3dSpringForget(const Armature* a) { Entry* e = Find(a); if (e) { delete e; gE.erase(a); } }

bool W3dSpringActive(const Armature* a) { Entry* e = Sync(a); if (!e) return false; for (size_t i = 0; i < e->d.list.size(); i++) if (e->d.list[i].second.enabled && !e->d.list[i].second.animated && e->d.list[i].second.influence>0) return true; return false; }
int W3dSpringReplayStart(Armature* a,int frame) {
    if (ActiveAnimKind!=0 && (ActiveAnimKind!=1 || ActiveAnimArm!=a)) return frame;
    Entry* e=Find(a);
    const SceneAnimation* scene=ActiveAnimKind==0 && ActiveSceneAnim>=0 && ActiveSceneAnim<(int)SceneAnimations.size()
                               ? SceneAnimations[ActiveSceneAnim] : NULL;
    const bool clip=ActiveAnimKind==1 && a->activeAnim>=0 && a->activeAnim<(int)a->animations.size() && a->animations[a->activeAnim];
    if ((!scene && !clip) || (scene && scene->isClip)) return frame;
    const int fps=clip ? a->animations[a->activeAnim]->FrameRate : AnimFPS;
    const bool same=e && e->kind==ActiveAnimKind && e->scene==scene && (!clip || e->clip==a->activeAnim) &&
                    e->fps==fps && e->revision==g_animCurvesGen;
    if (same && (frame==e->lastFrame || (long long)frame-e->lastFrame==1)) return frame;
    if (!W3dSpringActive(a)) return frame;
    const int first=clip ? a->animations[a->activeAnim]->startFrame : scene->startFrame;
    int start=first;
    if (same && frame>e->lastFrame && e->lastFrame>=first) start=e->lastFrame+1;
    W3dAnimationCache* cache=scene ? W3dCurrentAnimationCache() : NULL;
    if (cache && cache->enabled) {
        std::map<int,W3dCachedSceneFrame>::const_iterator it=cache->frames.upper_bound(frame);
        while (it!=cache->frames.begin()) {
            --it;
            if (it->first<start) break;
            if (it->second.springs.count(a->serial)) { start=it->first; break; }
        }
    }
    return std::min(start,frame);
}
bool W3dSpringDue(Armature* a,const Matrix4& Wa,int frame,int clip,int fps) {
    Entry* e=Find(a); if (!e) return false;
#ifdef W3D_NO_EDITOR
    const bool game=ActiveAnimKind==2 && W3dGameRunning();
#else
    const bool game=ActiveAnimKind==2 && PlayAnimation;
#endif
    const int kind=game ? 2 : ActiveAnimKind==2 ? -2 : ActiveAnimKind;
    const SceneAnimation* scene=kind==0 && ActiveSceneAnim>=0 && ActiveSceneAnim<(int)SceneAnimations.size() ? SceneAnimations[ActiveSceneAnim] : NULL;
    const unsigned revision=g_animCurvesGen;
    const bool reset=kind!=e->kind || scene!=e->scene || clip!=e->clip || fps!=e->fps || e->revision!=revision;
    e->rebasePose=!game && !reset && frame==e->lastFrame;
    if (reset || (!game && frame<e->lastFrame)) {
        e->st.Reset(); e->pending=0; e->acc=0; WakeE(e);
    }
    const bool advance=!reset && frame>e->lastFrame && e->fps>0;
    if (game) {
        e->stepRatio=1.f;
        if (!e->st.haveWa || memcmp(Wa.m,e->st.lastWa.m,sizeof(Wa.m))) {
            WakeE(e); e->pending=std::max(1,e->pending);
        }
    } else if (advance && kind!=-2) {
        // Terminar exactamente en el instante de la muestra. A 24 fps alternar 2 y 3
        // pasos enteros producia un temblor visible incluso a velocidad constante.
        const double ticks=std::min(60.0,(frame-(double)e->lastFrame)*60.0/std::max(fps,1));
        e->pending=(int)ceil(ticks);
        e->stepRatio=(float)(ticks/e->pending);
    } else if (e->st.haveWa) {
        // Paused editor transform: rebase the reference without adding velocity.
        e->st.lastWa=Wa; e->pending=0;
    }
    const bool different=e->lastFrame!=frame;
#ifndef W3D_NO_EDITOR
    SpringPreview& preview=e->preview;
    const bool wasDrawn=preview.drawn;
    if (!preview.base.empty() && (reset || different || PlayAnimation)) preview.Reset();
    const bool viewport=previewViewport && !PlayAnimation && preview.enabled;
    const bool previewDue=viewport ? (preview.base.empty() || preview.refresh || preview.steps>0 ||
        (preview.active && !preview.drawn) || memcmp(preview.state.lastWa.m,Wa.m,sizeof(Wa.m))) : wasDrawn;
#else
    const bool previewDue=false;
#endif
    e->lastFrame=frame; e->kind=kind; e->scene=scene; e->fps=fps; e->clip=clip; e->revision=revision;
    return reset || different || e->pending>0 || previewDue;
}
void W3dSpringTouch(Armature* a) { Entry* e = Find(a); if (e) WakeE(e); }
#ifndef W3D_NO_EDITOR
W3dSpringPreviewScope::W3dSpringPreviewScope(bool viewport) : previous(previewViewport) { previewViewport=viewport; }
W3dSpringPreviewScope::~W3dSpringPreviewScope() { previewViewport=previous; }

static void PreviewPose(Entry* e,const Matrix4& Wa,const std::vector<Matrix4>& base,
                        const std::vector<W3dSpringCollider>& cols,std::vector<Matrix4>& world) {
    SpringPreview& p=e->preview;
    p.drawn=false;
    if (PlayAnimation || !p.enabled) return;
    if (!previewViewport) {
        // Un gizmo o un target IK puede pedir el FK antes del siguiente dibujo.
        p.refresh=true;
        return;
    }
    p.refresh=false;
    if (p.base.size()!=base.size()) {
        // El primer dibujo conserva lo que muestra ese fotograma, incluida una antena ya inclinada.
        p.state=e->st;
        p.base=base;
        return;
    }
    const bool moved=memcmp(p.state.lastWa.m,Wa.m,sizeof(Wa.m)) ||
                     memcmp(p.base.data(),base.data(),base.size()*sizeof(Matrix4));
    if (moved) {
        p.base=base;
        p.awake=p.active=true;
    }
    if (!p.active) return;
    static std::vector<Matrix4> timelinePose;
    timelinePose=world;
    bool calm=true;
    W3dSpringSolve(e->in,e->ord,base,world,p.state,cols,p.steps,Wa,calm,1.f,&timelinePose);
    if (p.steps && calm && !moved) p.awake=false;
    p.steps=0;
    p.unseen=0;
    p.drawn=true;
}
#endif

static void EvaluateSpringPose(Armature* a,Entry* e,const Matrix4& Wa,const std::vector<Matrix4>& base,
                               const std::vector<W3dSpringCollider>& cols,std::vector<Matrix4>& world) {
    W3dAnimationCache* cache=W3dCurrentAnimationCache();
    W3dCachedSpringPose* sample=NULL;
    if (cache && cache->Contains(e->lastFrame) && g_poseFraction==0.f) {
        sample=&cache->frames[e->lastFrame].springs[a->serial];
        if (sample->base.size()==base.size() && !base.empty() && sample->settings==e->settingsHash &&
            !memcmp(&sample->base[0],&base[0],base.size()*sizeof(Matrix4)) &&
            !memcmp(sample->objectWorld.m,Wa.m,sizeof(Wa.m))) {
            e->st=sample->state; world=sample->solved; e->acc=sample->remainder; e->pending=0; return;
        }
    }
    const int steps=e->pending;
    e->pending = 0; e->idle = 0;
    bool calm = true;
    W3dSpringSolve(e->in, e->ord, base, world, e->st, cols, steps, Wa, calm, e->stepRatio);
    if (sample) { sample->settings=e->settingsHash; sample->base=base; sample->solved=world; sample->objectWorld=Wa; sample->state=e->st; sample->remainder=e->acc; }
    if (steps > 0 && calm) e->awake = false;
}

void W3dSpringEval(Armature* a, const Matrix4& Wa, std::vector<Matrix4>& world) {
    Entry* e = Find(a); if (!e) return;
    Ensure(e, a);
    if (e->ord.empty() || world.size() != a->bones.size()) return;
    static std::vector<Matrix4> base; base = world;                  // el FK sin resortes
    if (e->rebasePose && e->previousBase.size()==base.size() && e->st.init.size()==base.size()) {
        for (size_t i=0;i<base.size();++i) {
            if (!e->st.init[i] || !memcmp(base[i].m,e->previousBase[i].m,sizeof(base[i].m))) continue;
            Matrix4 inv;
            if (!Matrix4::InvertAffine(e->previousBase[i],inv)) { e->st.init[i]=0; continue; }
            const Matrix4 delta=base[i]*inv;
            e->st.cur[i]=delta*e->st.cur[i]; e->st.prev[i]=delta*e->st.prev[i];
            e->st.anchor[i]=delta*e->st.anchor[i];
        }
    }
    e->previousBase=base;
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
    EvaluateSpringPose(a,e,Wa,base,cols,world);
#ifndef W3D_NO_EDITOR
    PreviewPose(e,Wa,base,cols,world);
#endif
}
#ifndef W3D_NO_EDITOR
bool W3dSpringPreviewTick(float dt) {
    bool redraw=false;
    dt=std::min(.1f,std::max(0.f,dt));
    for (std::map<const Armature*,Entry*>::iterator it=gE.begin();it!=gE.end();++it) {
        SpringPreview& p=it->second->preview;
        if (!p.awake) continue;
        p.unseen+=dt;
        if (p.unseen>.5f) {
            // El rig salio de la vista. La proxima consulta debe reemplazar la pose mostrada.
            const bool wasDrawn=p.drawn;
            p.Reset();
            p.drawn=wasDrawn;
            continue;
        }
        p.remainder+=dt;
        const int n=(int)(p.remainder/W3D_SPRING_DT);
        p.remainder-=n*W3D_SPRING_DT;
        p.steps=std::min((int)W3D_SPRING_MAX_STEPS,p.steps+n);
        redraw=true;
    }
    return redraw;
}
#endif
bool W3dSpringsTick() {
    typedef std::chrono::steady_clock Clk;
    static Clk::time_point last; static bool first = true;
    const Clk::time_point now = Clk::now();
    float dt = first ? 0.0f : std::chrono::duration<float>(now - last).count();
    first = false; last = now;
    return ActiveAnimKind==2 && W3dGameRunning() && W3dSpringsAdvance(dt);
}
bool W3dSpringsAdvance(float dt) {
    if (!(dt>0)) return false;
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

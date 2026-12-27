#include "animation/W3dSpringSolver.h"
#include <math.h>
#include <algorithm>
#include <string.h>

static inline Vector3 LinDir(const Matrix4& M, const Vector3& v) {   // solo la parte lineal (una direccion)
    return Vector3(M.m[0]*v.x + M.m[4]*v.y + M.m[8]*v.z, M.m[1]*v.x + M.m[5]*v.y + M.m[9]*v.z, M.m[2]*v.x + M.m[6]*v.y + M.m[10]*v.z);
}
// rotacion que lleva el vector unitario a en el unitario b, alrededor del punto h (Rodrigues)
static Matrix4 RotAbout(const Vector3& h, const Vector3& a, const Vector3& b) {
    Matrix4 R; R.Identity();
    const float c = a.Dot(b);
    Vector3 v = Vector3::Cross(a, b);
    if (c < -0.9999f) {                         // opuestos: giro de 180 grados sobre un eje perpendicular a 'a'
        Vector3 p = (fabsf(a.x) < 0.9f) ? Vector3(1, 0, 0) : Vector3(0, 1, 0);
        v = Vector3::Cross(a, p).Normalized();
        const float k = 2.0f;                   // R = -I + 2 v v^T
        R.m[0] = k*v.x*v.x - 1; R.m[1] = k*v.x*v.y;     R.m[2] = k*v.x*v.z;
        R.m[4] = k*v.y*v.x;     R.m[5] = k*v.y*v.y - 1; R.m[6] = k*v.y*v.z;
        R.m[8] = k*v.z*v.x;     R.m[9] = k*v.z*v.y;     R.m[10] = k*v.z*v.z - 1;
    } else {
        const float k = 1.0f / (1.0f + c);      // R = I + [v]x + [v]x^2 / (1 + c)
        R.m[0]  = 1 + k*(-v.z*v.z - v.y*v.y); R.m[4] = -v.z + k*v.x*v.y;           R.m[8]  =  v.y + k*v.x*v.z;
        R.m[1]  =  v.z + k*v.x*v.y;           R.m[5] = 1 + k*(-v.z*v.z - v.x*v.x); R.m[9]  = -v.x + k*v.y*v.z;
        R.m[2]  = -v.y + k*v.x*v.z;           R.m[6] =  v.x + k*v.y*v.z;           R.m[10] = 1 + k*(-v.y*v.y - v.x*v.x);
    }
    const Vector3 Rh(R.m[0]*h.x + R.m[4]*h.y + R.m[8]*h.z, R.m[1]*h.x + R.m[5]*h.y + R.m[9]*h.z, R.m[2]*h.x + R.m[6]*h.y + R.m[10]*h.z);
    R.m[12] = h.x - Rh.x; R.m[13] = h.y - Rh.y; R.m[14] = h.z - Rh.z;
    return R;
}
static inline Vector3 Constrain(const Vector3& h, const Vector3& p, float L, const Vector3& fallback) {
    const Vector3 d = p - h; const float l = d.Length();
    return (l > 1e-9f) ? h + d * (L / l) : h + fallback * L;
}

void W3dSpringSolve(const std::vector<W3dSpringBoneIn>& in, const std::vector<int>& ord,
                    const std::vector<Matrix4>& base, std::vector<Matrix4>& world, W3dSpringState& st,
                    const std::vector<W3dSpringCollider>& cols, int steps, const Matrix4& Wa, bool& calm, float stepRatio, const std::vector<Matrix4>* timelinePose) {
    calm = true;
    const size_t N = in.size();
    if (ord.empty() || base.size() < N || world.size() < N) return;
    if (st.cur.size() != N) { st.cur.assign(N, Vector3()); st.prev.assign(N, Vector3()); st.anchor.resize(N); st.init.assign(N, 0); }
    Matrix4 WaInv; Matrix4::InvertAffine(Wa, WaInv);
    // el objeto armature se movio: el estado (en su espacio) se re-expresa -> la punta se queda en el MUNDO
    if (st.haveWa && memcmp(st.lastWa.m, Wa.m, sizeof(Wa.m)) != 0) {
        const Matrix4 M = WaInv * st.lastWa;
        for (size_t i = 0; i < N; i++) if (st.init[i]) { st.cur[i] = M * st.cur[i]; st.prev[i] = M * st.prev[i]; st.anchor[i] = M * st.anchor[i]; }
    }
    st.lastWa = Wa; st.haveWa = true;
    const float invScale = LinDir(WaInv, Vector3(1, 0, 0)).Length();   // mundo -> espacio armature
    static std::vector<Matrix4> D; static std::vector<char> aff;
    D.resize(N); aff.assign(N, 0);
    for (size_t k = 0; k < ord.size(); k++) {
        const int i = ord[k]; if (i < 0 || (size_t)i >= N) continue;
        const W3dSpringBoneIn& b = in[i];
        const int p = b.parent;
        Matrix4 Di; if (p >= 0 && (size_t)p < N && aff[p]) Di = D[p]; else Di.Identity();
        if (b.spring && timelinePose && !b.preview) {
            // Mantener la rotacion local del fotograma incluso si el padre se inclino en la vista previa.
            Matrix4 posed = (*timelinePose)[i], inv;
            if (p >= 0 && (size_t)p < N && aff[p] && Matrix4::InvertAffine((*timelinePose)[p], inv))
                posed = world[p] * inv * posed;
            if (Matrix4::InvertAffine(base[i], inv)) Di = posed * inv;
        } else if (b.spring) {
            const Matrix4 Wrest = Di * base[i];
            const Vector3 h(Wrest.m[12], Wrest.m[13], Wrest.m[14]);
            const Vector3 tailRest = Wrest * b.axis;
            const Vector3 rd = tailRest - h; const float L = rd.Length();
            if (L > 1e-9f) {
                const Vector3 rdn = rd * (1.0f / L);
                if (!st.init[i]) { st.cur[i] = st.prev[i] = tailRest; st.anchor[i] = h; st.init[i] = 1; }
                Vector3 cur = st.cur[i], prv = st.prev[i];
                // Los parametros se calibran a 60 Hz. Con otro dt conservamos el
                // decaimiento por segundo y la velocidad terminal de una fuerza constante.
                const float drag = std::min(1.f, std::max(0.f, b.drag));
                const float keep = stepRatio == 1.f ? 1.f - drag : powf(1.f - drag, stepRatio);
                float forceTime = W3D_SPRING_DT;
                if (stepRatio != 1.f) {
                    const float gain = drag > 1e-4f ? (1.f - keep) / drag : stepRatio;
                    forceTime *= stepRatio * gain;
                }
                const Vector3 g = LinDir(WaInv, b.gravityDir.Normalized()) * (b.gravityPower * forceTime);
                const Vector3 pull = rdn * (b.stiffness * forceTime * invScale);
                const float hit = b.hitRadius * invScale;
                for (int s = 0; s < steps; s++) {
                    const float u = (float)(s + 1) / steps;
                    const Vector3 head = st.anchor[i] + (h - st.anchor[i]) * u;
                    Vector3 nx = cur + (cur - prv) * keep + pull + g;
                    nx = Constrain(head, nx, L, rdn);
                    for (size_t c = 0; c < cols.size(); c++) {
                        const W3dSpringCollider& co = cols[c];
                        if (!(co.mask & b.colMask)) continue;
                        Vector3 q = co.a;
                        if (co.capsule) {   // el punto de la capsula mas cercano a la punta
                            const Vector3 ab = co.b - co.a; const float l2 = ab.LengthSq();
                            float t = (l2 > 1e-12f) ? (nx - co.a).Dot(ab) / l2 : 0.0f;
                            t = t < 0 ? 0 : (t > 1 ? 1 : t); q = co.a + ab * t;
                        }
                        const Vector3 d = nx - q; const float dist = d.Length(), rr = co.r + hit;
                        if (dist < rr) { nx = (dist > 1e-9f) ? q + d * (rr / dist) : q + rdn * rr; nx = Constrain(head, nx, L, rdn); }
                    }
                    prv = cur; cur = nx;
                }
                cur = Constrain(h, cur, L, rdn);       // la cabeza pudo moverse (animacion): el largo se mantiene
                st.cur[i] = cur; st.prev[i] = prv; st.anchor[i] = h;
                if ((cur - prv).Length() > 2e-4f * L) calm = false;
                const Vector3 direction=rdn*(1.f-b.weight)+(cur-h)*(b.weight/L);
                Di = RotAbout(h, rdn, direction.Normalized()) * Di;
            }
        }
        D[i] = Di; aff[i] = 1;
        world[i] = Di * base[i];
    }
}

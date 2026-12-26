#include "objects/W3dStrip.h"
#include "Light.h"
#include <math.h>   // sqrtf: el alcance
#ifdef W3D_MULTIBACKEND
#include "w3dBackend.h"   // las luces por el shader si el backend ACTIVO los usa (varios backends)
#endif
#include "w3dGraphics.h" // flags de estado de render (w3dRenderLights)
#include <cstdio>

// Inicialización de variables estáticas
std::vector<Light*> Lights;

// hook del editor para el GIZMO de la luz (ver Light.h). NULL = sin editor -> no se dibuja.
void (*g_lightOverlayHook)(Light*) = NULL;

// Constructor privado
Light::Light(Object* parent, float x, float y, float z)
: Object(parent, "Light", Vector3(x, y, z)), LightID(GL_LIGHT0) {

    position[0] = 0;
    position[1] = 0;
    position[2] = 0;
    position[3] = 1.0f;

    ambient[0] = ambient[1] = ambient[2] = 0.0f; ambient[3] = 1.0f;
    diffuse[0] = diffuse[1] = diffuse[2] = 1.0f; diffuse[3] = 1.0f;
    specular[0] = specular[1] = specular[2] = 0.0f; specular[3] = 1.0f;
    directional = false;                       // por defecto luz PUNTUAL (w=1) con atenuacion suave
    ignoreOrder = true;                        // por defecto alumbra toda la escena (pre-pase de luces)
    attConstant = 0.5f; attLinear = 0.1f; attQuadratic = 0.0f;
    spotCutoff = 180.0f;                       // 180 = sin cono (punto). <90 -> spotlight
    spotExponent = 0.0f;
    intensity = 1.0f;
    distance = 0.0f;
    shadowStrength = 1.0f;
    rtRadius = 0.2f; rtRays = 0.0f;            // trazado de rayos: una lampara chica (penumbra suave al prender el trazado), rayos = el global
    area = false; areaShape = W3D_AREA_SQUARE; areaSizeX = 1.0f; areaSizeY = 1.0f;   // (la de area: un cuadrado de 1 m)
}

// Método Create
Light* Light::Create(Object* parent, float x, float y, float z) {
    if (Lights.size() >= MAX_LIGHTS_SCENE) {
        printf("WARNING: Máximo de luces alcanzado.\n");
        return NULL;
    }

    Light* l = new Light(parent, x, y, z);
    // cada luz NUEVA es unica por defecto: toma el GL_LIGHT libre MAS BAJO
    // (antes era GL_LIGHT0 + Lights.size(), que colisionaba al borrar una del medio).
    // Varias luces PUEDEN compartir un GL light si se setea a mano.
    bool used[MAX_LIGHTS];
    for (int i = 0; i < MAX_LIGHTS; i++) used[i] = false;
    for (size_t i = 0; i < Lights.size(); i++) {
        int idx = (int)(Lights[i]->LightID - GL_LIGHT0);
        if (idx >= 0 && idx < MAX_LIGHTS) used[idx] = true;
    }
    int free = 0;
    while (free < MAX_LIGHTS && used[free]) free++;
    if (free >= MAX_LIGHTS) free = (int)(Lights.size() % MAX_LIGHTS);   // (todas tomadas: comparte una, en rueda)
    l->SetLightID(GL_LIGHT0 + (GLenum)free);
    Lights.push_back(l);
    return l;
}

unsigned g_w3dLightsOnScene = 0;
static void AnnotateChannel(GLenum id) {
    const int n = (int)id - (int)GL_LIGHT0;
    if (n >= 0 && n < 32) g_w3dLightsOnScene |= (1u << n);
}

// Destructor
Light::~Light() {
    // CRITICO: sacarse del vector global. Si no, queda un puntero COLGADO y
    // ReloadLights (recorre Lights y hace Lights[l]->LightID) crashea al borrar una luz.
    GLenum id = LightID;
    for (size_t i = 0; i < Lights.size(); i++) {
        if (Lights[i] == this) { Lights.erase(Lights.begin() + i); break; }
    }
    // si NINGUNA otra luz usa este GL light, apagarlo (sino lo comparten)
    bool shared = false;
    for (size_t i = 0; i < Lights.size(); i++)
        if (Lights[i]->LightID == id) { shared = true; break; }
    if (!shared) w3dEngine::SetLightEnabled(id, false);
}

// getType
ObjectType Light::getType() {
    return ObjectType::light;
}

// SetDiffuse
void Light::SetDiffuse(float r, float g, float b) {
    diffuse[0] = r;
    diffuse[1] = g;
    diffuse[2] = b;
}

// SetLightID
void Light::SetLightID(GLenum ID) {
    LightID = ID;
}

// ---- LA LUZ DE AREA (ver Light.h) ----
bool W3dLightAreaRound(const Light* l) {
    return l && (l->areaShape == W3D_AREA_DISK || l->areaShape == W3D_AREA_ELLIPSE);
}
void W3dLightAreaHalf(const Light* l, float& hx, float& hy) {
    hx = hy = 0.0f;
    if (!l) return;
    const bool two = (l->areaShape == W3D_AREA_RECTANGLE || l->areaShape == W3D_AREA_ELLIPSE);
    hx = (l->areaSizeX > 0.0f ? l->areaSizeX : 0.0f) * 0.5f;
    hy = two ? (l->areaSizeY > 0.0f ? l->areaSizeY : 0.0f) * 0.5f : hx;
}
void W3dLightAreaAsSpot(const Light* l, float sx, float sy, float att[3]) {
    float hx, hy; W3dLightAreaHalf(l, hx, hy);
    const float S = (W3dLightAreaRound(l) ? 3.14159265f : 4.0f) * hx * sx * hy * sy;   // (la superficie en el mundo)
    att[0] = S * 0.31830989f;   // S / pi: el radio^2 del disco de esa superficie
    att[1] = 0.0f;
    att[2] = 1.0f;
}
// la ESCALA del objeto en X e Y (la de area se agranda con ella)
static void AreaScale(Light* l, float& sx, float& sy) {
    Matrix4 W; l->GetWorldMatrix(W);
    sx = sqrtf(W.m[0] * W.m[0] + W.m[1] * W.m[1] + W.m[2] * W.m[2]);
    sy = sqrtf(W.m[4] * W.m[4] + W.m[5] * W.m[5] + W.m[6] * W.m[6]);
}

// ============================================================================
//  PRE-PASE DE LUCES. En GL fijo una luz solo ilumina lo que se dibuja DESPUES de encenderla, y las luces se
//  encendian en el orden del arbol: una luz colgada al final (el fogonazo de un arma, hijo del personaje)
//  no iluminaba nada de lo que estaba antes. El pase de escena (W3dScene3DPass y el del viewport) llama
//  a W3dLightsPrePass ANTES de dibujar la geometria: cada luz visible se enciende con su matriz de MUNDO
//  (constraints incluidos) y durante el recorrido normal Light::RenderObject ya no la re-aplica: solo
//  dibuja su gizmo.
// ============================================================================
bool g_lightsPrePass = false;         // true = este pase ya encendio las luces (el recorrido no las toca)
static bool gApplyingPrePass = false;
static void W3dLightsPrePassRec(Object* o){
    if (!o || !o->visible || !W3dStripVisible(o)) return;
    if (o->getType() == ObjectType::light && ((Light*)o)->ignoreOrder){   // las "en orden" van en el recorrido
        Matrix4 W; o->GetWorldMatrix(W);
        w3dEngine::PushMatrix();
        w3dEngine::MultMatrix(W.m);
        gApplyingPrePass = true;
        o->RenderObject();
        gApplyingPrePass = false;
        w3dEngine::PopMatrix();
    }
    for (size_t i = 0; i < o->Childrens.size(); i++) W3dLightsPrePassRec(o->Childrens[i]);
}
void W3dLightsPrePass(Object* root){
    g_lightsPrePass = false;
    if (!root || !w3dRenderLights) return;
    W3dLightsPrePassRec(root);
    g_lightsPrePass = true;
}
void W3dLightsPrePassEnd(){ g_lightsPrePass = false; }

// RenderObject
void Light::RenderObject() {
    // Las luces de la ESCENA se aplican SOLO en RENDER preview (esto es algo mas del editor 3d puede quitarse en el futuro)
    // Con el PRE-PASE hecho, el recorrido normal no las re-aplica (solo el gizmo); el pre-pase no dibuja gizmo.
    bool apply = w3dRenderLights && (!g_lightsPrePass || gApplyingPrePass || !ignoreOrder);
    // (la INTENSIDAD multiplica el difuso y el especular que van a GL)
    const float I = intensity < 0.0f ? 0.0f : intensity;
    float difI[4] = { diffuse[0] * I, diffuse[1] * I, diffuse[2] * I, diffuse[3] };
    float speI[4] = { specular[0] * I, specular[1] * I, specular[2] * I, specular[3] };
    (void)difI; (void)speI;
#if defined(W3D_SYMBIAN) && !defined(W3D_GLES2)   // (el N8 con ES 2.0 va por la rama de shaders de abajo)
    // misma logica de luz que PC: la luz de ESCENA se enciende aca (bajo la matriz del objeto: position local =
    // origen del objeto). El icono lo dibuja render.cpp (RenderIcons3D).
    if (apply) {
        w3dEngine::SetLightEnabled(LightID, true);   // (por el motor: lleva el cache de las luces)
        AnnotateChannel(LightID);
        float pos[4];
        if (directional) {                                  // DIRECCIONAL: la direccion la da la ROTACION de la
            // lampara (no su posicion). Local (0,1,0)="arriba" -> la matriz del objeto (su rotacion) lo orienta:
            // a 0° la luz viene de ARRIBA = la lampara apunta ABAJO; al rotarla, la luz rota con ella.
            pos[0] = 0.0f; pos[1] = 1.0f; pos[2] = 0.0f; pos[3] = 0.0f;
        } else { pos[0] = position[0]; pos[1] = position[1]; pos[2] = position[2]; pos[3] = 1.0f; }
        w3dEngine::MatricesSync();   // (GL transforma la posicion con SU modelview: la perezosa tiene que estar)
        W3D_GL_RAW(glLightfv(LightID, GL_POSITION, pos));
        W3D_GL_RAW(glLightfv(LightID, GL_DIFFUSE,  difI));
        W3D_GL_RAW(glLightfv(LightID, GL_AMBIENT,  ambient));
        W3D_GL_RAW(glLightfv(LightID, GL_SPECULAR, speI));
        if (area && !directional) {
            // LA DE AREA sin la cuadratica: 1 / (r + d)^2 sin el d^2 (r = el radio del disco de su superficie): de cerca
            // la misma luz que la superficie, de lejos cae mas lento (y sin cono alumbra tambien para atras)
            float sx, sy, att[3]; AreaScale(this, sx, sy); W3dLightAreaAsSpot(this, sx, sy, att);
            W3D_GL_RAW(glLightf(LightID, GL_CONSTANT_ATTENUATION, att[0]));
            W3D_GL_RAW(glLightf(LightID, GL_LINEAR_ATTENUATION,   2.0f * sqrtf(att[0])));
        } else {
            W3D_GL_RAW(glLightf(LightID, GL_CONSTANT_ATTENUATION, attConstant));
            W3D_GL_RAW(glLightf(LightID, GL_LINEAR_ATTENUATION,   attLinear));
        }
        // QUADRATIC + SPOT: SOLO en PC. El GLES1 del N95 nunca los ejecuto (el bloque viejo no los tenia) y
        // parecen colgar el driver -> los dejamos afuera de Symbian (la luz queda puntual/direccional, sin cono).
    }
    return;
#else
#if defined(W3D_WEBGL) || defined(__ANDROID__) || defined(W3D_MULTIBACKEND)
  // (con varios backends en el ejecutable, solo si el ACTIVO dibuja con shaders: graphics/w3dBackend.h)
#ifdef W3D_MULTIBACKEND
  if (w3dEngine::BackendWithShaders()) {
#else
  {
#endif
    // WebGL/ES2: el backend emula las 8 luces del pipeline fijo en el shader. Cada luz va a SU numero (el de su
    // LightID) con lo mismo que la rama de PC: posicion (transformada con la matriz actual, como glLightfv),
    // colores, atenuacion y cono.
    if (apply) {
        const int n = (int)LightID - (int)GL_LIGHT0;
        w3dEngine::LightN(n, true);
        AnnotateChannel(LightID);
        float pos[4];
        if (directional) {                                  // DIRECCIONAL (sol): direccion = rotacion de la lampara
            pos[0] = 0.0f; pos[1] = 1.0f; pos[2] = 0.0f; pos[3] = 0.0f;
        } else { pos[0] = position[0]; pos[1] = position[1]; pos[2] = position[2]; pos[3] = 1.0f; }
        w3dEngine::LightNfv(n, w3dEngine::LightPosition, pos);
        w3dEngine::LightNfv(n, w3dEngine::LightDiffuse,  difI);
        w3dEngine::LightNfv(n, w3dEngine::LightAmbient,  ambient);
        w3dEngine::LightNfv(n, w3dEngine::LightSpecular, speI);
        const float sdir[3] = { 0.0f, 0.0f, -1.0f };       // el "forward" local de la lampara
        if (area && !directional) {
            // LA DE AREA: el foco que la reemplaza donde no esta su cuenta (la luz por vertice) y despues sus MEDIDAS para la
            // luz por pixel (el backend las lleva a OJO con la matriz de ahora, como la posicion: la escala la agranda)
            float sx, sy, att[3]; AreaScale(this, sx, sy); W3dLightAreaAsSpot(this, sx, sy, att);
            w3dEngine::LightNf(n, w3dEngine::LightConstantAtt,  att[0]);
            w3dEngine::LightNf(n, w3dEngine::LightLinearAtt,    att[1]);
            w3dEngine::LightNf(n, w3dEngine::LightQuadraticAtt, att[2]);
            w3dEngine::LightNSpot(n, 90.0f, 1.0f, sdir);
            float hx, hy; W3dLightAreaHalf(this, hx, hy);
            const float av[4] = { hx, hy, W3dLightAreaRound(this) ? 1.0f : 0.0f, 0.0f };
            w3dEngine::LightNfv(n, w3dEngine::LightArea, av);
        } else {
            w3dEngine::LightNf(n, w3dEngine::LightConstantAtt,  attConstant);
            w3dEngine::LightNf(n, w3dEngine::LightLinearAtt,    attLinear);
            w3dEngine::LightNf(n, w3dEngine::LightQuadraticAtt, attQuadratic);
            w3dEngine::LightNSpot(n, directional ? 180.0f : spotCutoff, spotExponent, sdir);
        }
        // El sol guarda un medio angulo en grados. Las luces locales tienen un alcance en unidades de escena.
        const float size = directional ? rtRadius * 0.01745329252f : (area ? 0.0f : rtRadius);
        const float sv[4] = { size, directional ? 0.0f : distance, 0, 0 };
        w3dEngine::LightNfv(n, w3dEngine::LightSourceSize, sv);
    }
    // GIZMO de la luz (overlay del editor): igual que en desktop
    if (g_lightOverlayHook && !gApplyingPrePass) g_lightOverlayHook(this);
    return;
  }
#endif
#if !defined(W3D_WEBGL) && !defined(__ANDROID__)

    if (apply){
        w3dEngine::SetLightEnabled(LightID, true);   // (por el motor: lleva el cache de las luces)
        AnnotateChannel(LightID);
        float pos[4];
        if (directional) {
            // DIRECCIONAL (sol): la direccion la da la ROTACION de la
            // lampara. Local (0,1,0)="arriba" -> la matriz del objeto (su rotacion) lo orienta: a 0° la luz viene
            // de ARRIBA = la lampara apunta ABAJO; al rotar la lampara, la luz rota con ella.
            pos[0] = 0.0f; pos[1] = 1.0f; pos[2] = 0.0f; pos[3] = 0.0f;
        } else { pos[0] = position[0]; pos[1] = position[1]; pos[2] = position[2]; pos[3] = 1.0f; }
        // GL transforma la posicion y la direccion del spot con SU modelview: la perezosa tiene que estar en GL
        w3dEngine::MatricesSync();
        W3D_GL_RAW(glLightfv(LightID, GL_POSITION, pos));
        W3D_GL_RAW(glLightfv(LightID, GL_DIFFUSE,  difI));
        W3D_GL_RAW(glLightfv(LightID, GL_AMBIENT,  ambient));
        W3D_GL_RAW(glLightfv(LightID, GL_SPECULAR, speI));
        // atenuacion editable (solo afecta a la puntual/spot; la direccional la ignora OpenGL). LA DE AREA: el GL fijo no
        // tiene luces de area -> el foco que la reemplaza (90 grados con caida coseno desde el centro: ver Light.h)
        const bool asSpot = area && !directional;
        float att[3] = { attConstant, attLinear, attQuadratic };
        if (asSpot) { float sx, sy; AreaScale(this, sx, sy); W3dLightAreaAsSpot(this, sx, sy, att); }
        W3D_GL_RAW(glLightf(LightID, GL_CONSTANT_ATTENUATION,  att[0]));
        W3D_GL_RAW(glLightf(LightID, GL_LINEAR_ATTENUATION,    att[1]));
        W3D_GL_RAW(glLightf(LightID, GL_QUADRATIC_ATTENUATION, att[2]));
        // SPOT: cono + concentracion + direccion = el "forward" local del objeto (0,0,-1 bajo su matriz)
        W3D_GL_RAW(glLightf(LightID, GL_SPOT_CUTOFF,   directional ? 180.0f : (asSpot ? 90.0f : spotCutoff))); // 180 = sin cono (punto)
        W3D_GL_RAW(glLightf(LightID, GL_SPOT_EXPONENT, asSpot ? 1.0f : spotExponent));
        float sdir[3] = {0.0f, 0.0f, -1.0f};
        W3D_GL_RAW(glLightfv(LightID, GL_SPOT_DIRECTION, sdir));
    }

    // GIZMO de la luz (linea + color de seleccion): overlay del EDITOR, lo dibuja el hook (render.cpp),
    // NO el Core. En Symbian el path de arriba retorna sin llamarlo (el icono lo hace RenderIcons3D).
    if (g_lightOverlayHook && !gApplyingPrePass) g_lightOverlayHook(this);
#endif
#endif // !W3D_SYMBIAN
}

void W3dLightSetType(Light* l, int type) {
    if (!l) return;
    l->directional = (type == 1);
    l->area = (type == 3);   // (la de area guarda el cono del foco: si vuelve a ser foco, es el mismo)
    if (type == 2) { if (l->spotCutoff >= 179.5f) { l->spotCutoff = 45.0f; if (l->spotExponent < 1.0f) l->spotExponent = 8.0f; } }
    else if (type == 0) l->spotCutoff = 180.0f;
}


#ifndef W3D_VRM_H
#define W3D_VRM_H
// DATOS VRM DEL ARMATURE
// Los datos que un VRM trae y que NO viven en los huesos ni en la malla: el mapa humanoide
// (ranura -> hueso), las expresiones con sus binds originales y los metadatos. Van en una
// TABLA APARTE por Armature (igual que animation/W3dSpring.h) para no tocar Armature.h,
// que arrastra a media compilacion. El importador los llena, el guardado los conserva y el
// exportador los vuelve a escribir tal cual; si una tabla no existe se usa la heuristica
// de siempre (VrmSlot/VrmPreset en main/importers/export_gltf.cpp).
#include <string>
#include <vector>

class Armature;

// una ranura del humanoides de VRM ("hips", "leftUpperArm", "leftLittleDistal"...) y el hueso del rig
struct W3dVrmHumanBone {
    std::string slot, bone;
};

// un bind de una expresion: malla + shape key. 'shape' e 'shapeIndex' son redundantes a proposito:
// el nombre sobrevive a reordenamientos y el indice sobrevive a un nombre saneado al guardar.
struct W3dVrmBind {
    std::string mesh;        // nombre del objeto Mesh (unico en la escena)
    std::string shape;       // nombre de la shape key
    int shapeIndex;          // indice de la shape key
    float weight;            // 0..1 (el 0.x guarda 0..100: se convierte al leer/escribir)
    W3dVrmBind() : shapeIndex(-1), weight(1.0f) {}
};

// bind de color de una expresion:
//  - VRM 1.0 materialColorBinds: 'type' = color/emissionColor/shadeColor/matcapColor/rimColor/outlineColor y
//    'target' = RGBA (4 valores)
//  - VRM 0.x materialValues de color: 'prop' = propertyName original ("_Color", "_ShadeColor"...) y
//    'target' = targetValue tal cual venia (3 o 4 valores)
// Los propertyName desconocidos de 0.x se guardan aqui con type vacio para reemitirlos tal cual.
struct W3dVrmColorBind {
    std::string material;     // nombre del Material
    int materialIndex;        // indice del material en el glTF original (-1 = sin respaldo)
    std::string type;         // tipo de VRM 1.0 ("" si solo hay propertyName de 0.x)
    std::string prop;         // propertyName de VRM 0.x ("" si viene de 1.0)
    std::vector<float> target;
    W3dVrmColorBind() : materialIndex(-1) {}
};

// bind de transformacion de textura de una expresion:
//  - VRM 1.0 textureTransformBinds: 'target' = [scaleX, scaleY, offsetX, offsetY]
//  - VRM 0.x materialValues de UV: 'prop' = "_MainTex_ST" (o variante) y 'target' = targetValue original
struct W3dVrmTexBind {
    std::string material;
    int materialIndex;
    std::string prop;
    std::vector<float> target;
    W3dVrmTexBind() : materialIndex(-1) {}
};

// una expresion: blendShapeGroup de VRM 0.x o expression de VRM 1.0
struct W3dVrmExpr {
    std::string name;        // nombre visible (0.x) o clave de la expresion (1.0)
    std::string preset;      // presetName de 0.x o clave del preset de 1.0 ("" = custom)
    bool isPreset;           // VRM 1.0: va en "preset" (no en "custom")
    bool isBinary;           // isBinary de VRM 0.x/1.0
    std::string overrideBlink, overrideLookAt, overrideMouth;   // VRM 1.0 ("none"/"block"/"blend")
    std::vector<W3dVrmBind> binds;
    std::vector<W3dVrmColorBind> colorBinds;
    std::vector<W3dVrmTexBind> texBinds;
    W3dVrmExpr() : isPreset(false), isBinary(false) {}
};

// campo de metadatos. El VRM 0.x y el 1.0 tienen nombres distintos y algunos campos extra
// (licencias de VRoid, etc.): se guardan tipados y se reemiten sin inventar nada. La miniatura
// ("texture"/"thumbnailImage") se guarda aparte en W3dVrmData (bytes originales + mime) para
// que sobreviva al .w3d y se vuelva a enlazar con el indice que corresponda al exportar.
struct W3dVrmMetaField {
    enum Type { Num = 1, Str = 2, Bool = 3, List = 5 };
    std::string key;
    int type;
    double num;
    bool b;
    std::string s;
    std::vector<std::string> list;
    W3dVrmMetaField() : type(Str), num(0), b(false) {}
};
struct W3dVrmMeta {
    std::vector<W3dVrmMetaField> fields0;   // meta de VRM 0.x
    std::vector<W3dVrmMetaField> fields1;   // meta de VRM 1.0
};

// parametros del humanoides 0.x (el 1.0 no los tiene)
struct W3dVrmHumanParams {
    float armStretch, legStretch, upperArmTwist, lowerArmTwist, upperLegTwist, lowerLegTwist, feetSpacing;
    bool hasTranslationDoF;
    W3dVrmHumanParams() : armStretch(0.05f), legStretch(0.05f), upperArmTwist(0.5f), lowerArmTwist(0.5f),
                          upperLegTwist(0.5f), lowerLegTwist(0.5f), feetSpacing(0.0f), hasTranslationDoF(false) {}
};

// ---- mirada (lookAt) y primera persona ----
// una curva de mirada: en 1.0 es inputMaxValue/outputScale; en 0.x es xRange/yRange (+ la curva, solo 0.x)
struct W3dVrmRange {
    float inputMax, outputScale;
    std::vector<float> curve;
    W3dVrmRange() : inputMax(90.0f), outputScale(10.0f) {}
};
struct W3dVrmLookAt {
    bool present;            // el archivo lo traia (false = el exportador usa sus valores de siempre)
    bool expression;         // false = por huesos, true = por expresiones (BlendShape en 0.x)
    float offset[3];         // ojos respecto a la cabeza, TAL CUAL venian (la convencion la dice W3dVrmData::spec)
    W3dVrmRange hIn, hOut, vDown, vUp;
    W3dVrmLookAt() : present(false), expression(false) { offset[0] = 0.0f; offset[1] = 0.06f; offset[2] = 0.0f; }
};
// que se ve de cada malla en primera persona. type con los nombres de 1.0: auto, both, thirdPersonOnly, firstPersonOnly
struct W3dVrmMeshAnno {
    std::string mesh, type;
};
// VRMC_node_constraint (VRM 1.0), copiado tal cual: Whisk3D todavia no lo evalua. Huesos por NOMBRE
struct W3dVrmConstraint {
    std::string bone;            // hueso que lleva el constraint
    std::string source;          // hueso fuente (sourceNode)
    std::string kind;            // "roll", "aim" o "rotation"
    std::string axis;            // roll: "X"/"Y"/"Z"; aim: "PositiveX".."NegativeZ"; rotation: ""
    float weight;
    W3dVrmConstraint() : weight(1.0f) {}
};

struct W3dVrmData {
    W3dVrmLookAt lookAt;
    std::string fpBone;                       // firstPersonBone de 0.x ("" = la cabeza)
    std::vector<W3dVrmMeshAnno> fpMeshes;
    std::vector<W3dVrmConstraint> constraints; // VRMC_node_constraint
    bool fromVrm;                 // el armature viene de un VRM (aunque no traiga expresiones: no inventarlas)
    int spec;                     // formato de origen: 1 = VRM 0.x, 2 = VRM 1.0, 0 = desconocido
    W3dVrmHumanParams hp;
    std::vector<W3dVrmHumanBone> human;
    W3dVrmMeta meta;
    std::vector<unsigned char> thumbnail; // bytes originales de la miniatura (PNG/JPEG)
    std::string thumbnailMime;            // "image/png" / "image/jpeg"
    std::vector<W3dVrmExpr> exprs;
    W3dVrmData() : fromVrm(false), spec(0) {}
};

// ---- tabla lateral (mismo patron que W3dSpring) ----
const W3dVrmData* W3dVrmOf(const Armature* a);                    // NULL = sin datos VRM
void W3dVrmPut(Armature* a, const W3dVrmData& d);
void W3dVrmTake(const Armature* a, W3dVrmData& out);
void W3dVrmCopy(Armature* dst, const Armature* src);
void W3dVrmForget(const Armature* a);                             // el armature se destruye
void W3dVrmRenameBone(Armature* a, const std::string& oldName, const std::string& newName);
bool W3dVrmEmpty(const W3dVrmData& d);

// base64 para guardar los bytes de la miniatura en el JSON del .w3d
std::string W3dVrmBase64Encode(const std::vector<unsigned char>& data);
bool W3dVrmBase64Decode(const std::string& text, std::vector<unsigned char>& out);

// traduccion entre los propertyName de materialValues (VRM 0.x) y los tipos de materialColorBind (VRM 1.0)
std::string W3dVrmColorPropToType(const std::string& prop);
std::string W3dVrmColorTypeToProp(const std::string& type);
bool W3dVrmTexPropIsUV(const std::string& prop);

// ---- metadatos: busqueda y cruce entre formatos ----
const W3dVrmMetaField* W3dVrmMetaFind(const std::vector<W3dVrmMetaField>& f, const std::string& key);
std::string W3dVrmMetaStr(const std::vector<W3dVrmMetaField>& f, const std::string& key, const std::string& def);
bool        W3dVrmMetaBool(const std::vector<W3dVrmMetaField>& f, const std::string& key, bool def);
double      W3dVrmMetaNum(const std::vector<W3dVrmMetaField>& f, const std::string& key, double def);
void W3dVrmMetaAddStr(std::vector<W3dVrmMetaField>& f, const std::string& key, const std::string& v);
void W3dVrmMetaAddNum(std::vector<W3dVrmMetaField>& f, const std::string& key, double v);
void W3dVrmMetaAddBool(std::vector<W3dVrmMetaField>& f, const std::string& key, bool v);
// al importar un formato se completa el otro con lo que se puede mapear (asi exportar al otro
// formato no pierde titulo/autor/licencia aunque los nombres de los campos cambien)
void W3dVrmMetaCross0To1(W3dVrmData& d);
void W3dVrmMetaCross1To0(W3dVrmData& d);

#endif

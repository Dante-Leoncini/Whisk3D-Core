#ifndef ARMATURE_H
#define ARMATURE_H

#include "objects/Objects.h"
#include "crossplatform.h"   // W3D_OVERRIDE (antes llegaba de rebote por Objects.h)
#include "math/Matrix4.h"
#include "math/Quaternion.h"
#include "objects/W3dConstraint.h"   // W3dBoneConstraints (el stack de cada hueso)
#include <vector>
#include <string>

// ============================================================================
//  ARMATURE (esqueleto). Objeto INDEPENDIENTE que un mesh 3D usa como padre para
//  deformarse/animarse. En el CORE guarda lo MINIMO que necesita un esqueleto:
//  los huesos (nombre, jerarquia, y su transform de bind = rest pose). El editor
//  lo dibuja: cada hueso = una linea AZUL por encima de todo (ignora el z-buffer).
//  Los pesos por-vertice viven en la MALLA (vertex groups), no aca.
// ============================================================================

// un hueso: nombre + padre + su punta y cola en espacio LOCAL de la armature (rest pose).
struct W3dBone {
    std::string name;
    int parent;        // indice en bones[] (-1 = raiz)
    Vector3 head;      // origen del hueso (rest, espacio RAW del FBX)
    Vector3 tail;      // punta del hueso (para dibujarlo como palito)
    Vector3 poseHead;  // posicion ANIMADA (se calcula por FK al reproducir; = head en rest)
    Vector3 poseTail;
    // POSE actual EDITABLE (Pose Mode): T/R/S local del hueso en el frame actual. Se refresca desde la curva al
    // cambiar de frame; al posar (campos / G-R-S) se editan estos y se ve al toque, pero NO se guardan en la
    // animacion hasta hacer "Insert Keyframe" (i). Si no hay pose seteada, valen restT/R/S.
    Vector3 poseT, poseR, poseS;
    // transform LOCAL de rest (relativo al padre), para el FK. Viene de las props del Model FBX (Lcl Translation/
    // Rotation/Scaling + PreRotation + RotationOrder). Las curvas de animacion los REEMPLAZAN por canal.
    Vector3 restT;     // Lcl Translation (rest)
    Vector3 restR;     // Lcl Rotation (rest, euler grados)
    Vector3 restS;     // Lcl Scaling (rest)
    Vector3 preRot;    // PreRotation (euler grados)
    Vector3 postRot;   // PostRotation (euler grados)
    Vector3 rotPivot;  // RotationPivot   (los pivots/offsets del nodo FBX; Blender los aplica -> sin ellos el FK
    Vector3 rotOffset; // RotationOffset   no coincide con el TransformLink real y la malla queda corrida)
    Vector3 sclPivot;  // ScalingPivot
    Vector3 sclOffset; // ScalingOffset
    int     rotOrder;  // orden de rotacion euler (0 = XYZ, el mas comun)
    bool    hasRest;   // true si restT/R/S vienen del FBX (FK valido); false = armature manual (se dibuja bind)
    // SKINNING: matriz de skin del hueso en el frame actual = skinA * animWorldNode * skinInvBind. Deforma los
    // vertices (en espacio bind) a la pose animada. skinA/skinInvBind se precomputan al importar (ver PrepareSkin).
    Matrix4 bind;      // TransformLink (bind global del hueso, espacio escena Y-up del FBX)
    Matrix4 clusterTransform; // matriz 'Transform' del cluster FBX (transform de la geometria al bindear). En rigs
                              // normales (banana) es ~identidad; en otros (LISA) codifica el swap de ejes/orientacion.
    Matrix4 tlNode;    // TransformLink convertido al espacio NODO del FK (= NyInv * bind); bind real para el skinning
    Matrix4 skinA;     // = bind * inverse(restWorldNode)  (precomputada)
    Matrix4 skinInvBind; // = inverse(bind)                (precomputada)
    Matrix4 skinMatrix;  // resultado por-frame (identidad en rest)
    // MUNDO del hueso en la pose actual, en el espacio del OBJETO armature (el mismo en que se dibujan
    // poseHead/poseTail: Y-up de escena, ya con NodeToYup en los rigs FBX). Lo llena EvaluatePoseSkeleton
    // por frame; lo lee el constraint Child Of para colgar un objeto rigido (arma, cuchillo) de un hueso.
    Matrix4 poseWorld;
    bool    hasSkin;  // true si bind/skinA/skinInvBind estan listos
    bool    select;    // seleccionado en Pose Mode (click en viewport o en la lista de huesos)
    // EDIT MODE (editor): seleccion POR PUNTA. El hueso ENTERO seleccionado = select
    // (con ambas puntas prendidas); una punta sola = solo su flag. Una punta COMPARTIDA (head del
    // hijo conectado == tail del padre) se selecciona/mueve como UNA sola (lo sincroniza BoneEdit).
    bool    selHead;   // punta head seleccionada (Edit Mode)
    unsigned char activeTip; // Last directly selected endpoint (1=head, 2=tail, 0=whole bone).
    bool    selTail;   // punta tail seleccionada (Edit Mode)
    // CONECTADO al padre: con el flag prendido Y las puntas coincidentes (head == tail del padre)
    // la punta compartida es UNA sola (soldada). "Disconnect Bone" (Alt+P) lo apaga SIN tocar el
    // padre: el hueso sigue emparentado (linea punteada al separarlo) pero la punta queda libre.
    // Se guarda en el .w3d ("suelto": true solo cuando esta apagado con padre) -> los archivos
    // viejos (sin el campo) cargan con el comportamiento posicional de siempre.
    bool    connected;
    // ---- CONSTRAINTS DEL HUESO (IK, Copy*, Track To, Limit*...) ----
    // Se evaluan DESPUES del FK y ANTES de las matrices de skin (EvaluatePoseSkeleton) y, como los de
    // objeto, NUNCA escriben poseT/R/S ni las curvas: modifican la pose que se dibuja/skinnea. El
    // envoltorio copia en profundidad (W3dBone se copia por valor: ver W3dBoneConstraints).
    W3dBoneConstraints constraints;
    // ROLL del MARCO del hueso, en grados alrededor de su eje (cabeza->punta). Un hueso autorado no
    // tiene rotacion de reposo: su marco es el giro MINIMO del +Y al hueso, y esto lo gira. Solo lo
    // usan los constraints (que eje es "X"/"Z" del hueso para Track To, Limit Rotation local...): un
    // rig convertido de Blender lo trae para que sus ejes coincidan. 0 = el de siempre.
#ifndef W3D_NO_EDITOR
    bool visible; // Editor overlay only. Hidden bones still pose, constrain and deform.
    bool showParentLine;
    Object* displayShape;
    std::string displayShapeName;
    bool useShapeColor;
    float shapeColor[4];
    float displayScale;
#endif
    int sceneRotationBinding; // Stable target of Euler keys on an animated scene.
    float   roll;
    W3dBone() : parent(-1), restS(1,1,1), poseS(1,1,1), rotOrder(0), hasRest(false), hasSkin(false), select(false), selHead(false), activeTip(0), selTail(false), connected(true),
#ifndef W3D_NO_EDITOR
        visible(true), showParentLine(true), displayShape(NULL), useShapeColor(false), displayScale(1.0f),
#endif
        sceneRotationBinding(0), roll(0.0f) {
#ifndef W3D_NO_EDITOR
        shapeColor[0]=0.28f; shapeColor[1]=0.55f; shapeColor[2]=shapeColor[3]=1.f;
#endif
        bind.Identity(); clusterTransform.Identity(); skinA.Identity(); skinInvBind.Identity(); skinMatrix.Identity();
        poseWorld.Identity();
    }
};

class SkeletalAnimation; // animation/SkeletalAnimation.h (clips de animacion)

#include "animation/W3dLayerAnim.h"  // una capa del MIX de animaciones (Armature::capas)

class Armature : public Object {
    public:
        std::vector<W3dBone> bones;
        // CLIPS de animacion de esqueleto (cada uno = un "take"/AnimStack de FBX). Se listan/crean/borran en el
        // panel de propiedades (pestania Animation). Las CURVAS (posicion/rotacion/escala por hueso) viven dentro.
        std::vector<SkeletalAnimation*> animations;
        int activeAnim;    // clip activo (-1 = ninguno)
        // ANIMSET COMPARTIDO (animation/W3dAnimSet.h): con animsRec != NULL los punteros de 'animations'
        // apuntan ADENTRO de un recurso del almacen (los mismos clips para todos los armatures que lo usan):
        // NO son de este armature, no se borran ni se editan. Antes de modificar un clip hay que llamar a
        // W3dOwnArmatureAnims (copy-on-write). animsVar = la variante reindexada si el esqueleto no calza.
        void* animsRec;    // W3dResource* (tipo W3DREC_ANIMSET) o NULL = clips PROPIOS
        void* animsVar;    // W3dAnimSetVariant* o NULL = los clips canonicos del animset
        std::string animSetName;      // de que animset vinieron los clips (sobrevive a la copia: pista del guardado)
        std::string animSetNotLoaded; // el animset que no se pudo leer al abrir: FRENA el guardado (no se pisa)
        bool skinUsesBind;  // true = usar el TransformLink real del FBX como bind (rigs estandar); false = FK-rest (LISA: TL en cero)
        bool skinRebuildFK; // true = el Lcl-FK es DEGENERADO (restT ~0 -> se colapsa; biped 3ds Max nani/barney): el
                           // rest local se reconstruye del TransformLink (inv(tlNode_padre)*tlNode) y la animacion se
                           // aplica como DELTA del Lcl. Sin esto el FK sale ~100x chico y la malla se rompe al animar.
        bool skinGltf;     // true = esqueleto importado de glTF: FK ESTANDAR en Y-up con skinInvBind = inverseBindMatrix
                           // dada (sin NodeToYup, sin reconstruccion). El modelo de glTF es limpio -> skinMatrix = world*IBM.
        bool skinAuthored; // true = rig AUTORADO en el editor (PrepareAuthoredSkin): el rest sale de head/tail
                           // (restT = head - head del padre, sin rotacion de rest), FK estandar Y-up (skinGltf=true)
                           // y bind = T(head). El TAIL es DATA del usuario -> la pose lo transforma con el hueso
                           // (no se deriva del primer hijo como en FBX). Un armature "2D" es uno autorado con Z=0.
        bool poseDirty;    // true = la pose fue editada a mano (posando) -> re-evaluar FK sin refrescar desde la curva
        int activeBone;    // hueso seleccionado/activo en Pose Mode (-1 = ninguno); indice en bones[]
        float lastPoseFrameF; // jugando: el frame CONTINUO de la ultima pose (se interpola entre frames del clip)
        int lastPoseFrame; // cache de pose: NO se recalcula la deformacion si el frame (y el clip) no cambiaron
        int lastPoseAnim;
        float figureScale; // (biped skinRebuildFK) escala del FIGURE bakeada en el TL, con la que se NORMALIZO el
                           // tlNode en PrepareSkin (skeleton a escala de la malla). 1 = sin escala. Solo diagnostico.
        unsigned poseSerial; // sube cada vez que EvaluatePoseSkeleton RECALCULA la pose (frame nuevo, clip nuevo, o posar
                           // a mano). La malla re-skinnea y re-sube su VBO cuando cambia -> se ve al toque aunque el FRAME
                           // no cambie (antes: cache por # de frame -> posar/elegir clip en el mismo frame no refrescaba).

        // ---- REPRODUCCION EN EL JUEGO (ActiveAnimKind 2): cada armature tiene SU cabezal ----
        // En el editor manda el timeline global (un solo armature activo). Jugando, cada esqueleto reproduce
        // su clip 'activeAnim' con su propio reloj: lo avanza W3dArmaturesGameTick y lo manejan los scripts
        // (animClip / animFrame / animTermino). Runtime puro: no se guarda en el .w3d.
        // CAPAS DEL MIX (ver W3dLayerAnim). Vacio = el armature reproduce su clip activo como siempre.
        std::vector<W3dLayerAnim> layers;
        int activeLayer;           // la capa elegida en la lista del Mix (-1 = ninguna)
        unsigned mixSignature;     // cache: firma del estado de las capas de la ultima pose calculada
        // TRANSICION (el crossfade de pose de los juegos): al cambiar de animacion la pose NUEVA se funde desde la
        // pose CONGELADA del momento del cambio durante transTotal segundos (animTransicion de lua). Runtime.
        float remainingTrans, transTotal;
        std::vector<Vector3> transT, transS;
        std::vector<Quaternion> transQ;
        float gameFrame;  // frames transcurridos desde el inicio del clip (0 = startFrame)
        float gameVel;    // multiplicador de velocidad (1 = el FrameRate del clip)
        bool  gameLoop;   // true = vuelve a empezar al terminar; false = se queda en el ultimo frame
        bool  gameEnded;// el clip sin loop llego al final (lo lee animTermino)
        // RETARGET (W3dArmatureRetarget, SkeletalAnimation.h): 0 completo (el clip tal cual) / 1 solo rotaciones
        // + el movimiento de las raices escalado por tamano. retargetClip/retargetScale: la escala calculada
        // para el ultimo clip (se recalcula si cambia el clip). Runtime: no se guarda en el .w3d.
        int   retarget;
        const void* retargetClip;
        float retargetScale;
        // ---- CONSTRAINTS DE HUESO: runtime (no se guarda) ----
        // GUARDIA DE REENTRADA: un target de un constraint de hueso puede depender de ESTE armature (un
        // Empty con Child Of a uno de sus huesos). Juntar su matriz vuelve a pedir esta pose: con la guardia
        // prendida esa vuelta devuelve la pose que ya hay en vez de recursar para siempre.
        bool consEvaluating;
        // FIRMA de lo que los constraints leen de AFUERA (el mundo del armature y de cada target que no es
        // un hueso propio): si cambia -arrastraron el target del IK- la pose se recalcula aunque el frame
        // sea el mismo. Sin constraints no se calcula nada.
        unsigned consSignature;
        int lastSceneRotationBinding;
        float lastSceneRotationFrame;

#ifndef W3D_NO_EDITOR
        enum Display { Wire, Octahedral, BBone };
        Display display;
#endif
        Armature(Object* parent = NULL, Vector3 pos = Vector3(0, 0, 0))
            : Object(parent, "Armature", pos), activeAnim(-1), animsRec(NULL), animsVar(NULL), skinUsesBind(false), skinRebuildFK(false), skinGltf(false), skinAuthored(false), poseDirty(false), activeBone(-1), lastPoseFrameF(-999999.0f), lastPoseFrame(-999999), lastPoseAnim(-999), figureScale(1.0f), poseSerial(1),
              activeLayer(-1), mixSignature(0), remainingTrans(0.0f), transTotal(0.0f), gameFrame(0.0f), gameVel(1.0f), gameLoop(true), gameEnded(false),
              retarget(0), retargetClip(NULL), retargetScale(1.0f), consEvaluating(false), consSignature(0), lastSceneRotationBinding(0), lastSceneRotationFrame(-1e30f)
#ifndef W3D_NO_EDITOR
              , display(Octahedral)
#endif
        {}
        ~Armature() W3D_OVERRIDE; // libera los clips PROPIOS (los de un animset compartido solo se sueltan)

        ObjectType getType() W3D_OVERRIDE { return ObjectType::armature; }
        void RenderObject() W3D_OVERRIDE; // huesos como lineas AZULES, siempre encima (sin z-test)
        bool DrawsSomething() W3D_OVERRIDE { return false; }   // (RenderObject no dibuja: lo suyo son los hijos)
        // encuadre ('.'/frame selected): envuelve TODOS los huesos (poseHead/poseTail), no solo el origen
        Vector3 PointFocus() const W3D_OVERRIDE;
        float   FocusRadius() const W3D_OVERRIDE;

        // ---- LA PUERTA DE REFS (Objects.h): 2 por constraint de hueso, el TARGET y el POLE, en el orden
        //      huesos -> stack. Asi borrar el objeto target, el undo de ese borrado y renombrarlo los
        //      manejan las mismas maquinas que a la fuente de un constraint de objeto, sin saber de huesos.
        int     OwnRefs() const W3D_OVERRIDE;
        Object* OwnRef(int i) const W3D_OVERRIDE;
        void    SetOwnRef(int i, Object* o) W3D_OVERRIDE;
        std::string* RefOwnName(int i) W3D_OVERRIDE;
        // el constraint de hueso detras del slot 'i' de OwnRef (which: 0 = target, 1 = pole). NULL = no hay.
        W3dConstraint* BoneConstraintOfRef(int i, int* which) const;
        W3dConstraint* BoneConstraintBySerial(unsigned int s) const;   // NULL = ya no esta
        bool HasBoneConstraints() const;
        // accesores del stack del hueso ACTIVO para la lista del panel (PropList modo 14) sin ver la clase
        int         BoneConstraintsCount() const;
        std::string BoneConstraintName(int i) const;
        void        SetActiveBoneConstraint(int i);
        int         ActiveBoneConstraint() const;
};

// ===== constraints de hueso: lo que el resto del motor pide (SkeletalAnimation.cpp) =====
// la matriz de un hueso EN EL MARCO DEL HUESO (+Y a lo largo), en el espacio del objeto armature, con la
// pose YA evaluada: es lo que un constraint lee de un target hueso. 'rest' (opcional) = su base local
// (padre * reposo * marco) y 'length' su largo. false = indice invalido.
bool W3dBoneFrameMatrix(Armature* a, int bone, Matrix4& out, Matrix4* rest, float* length);
// la matriz del TARGET de un constraint de hueso, en el espacio del objeto armature (con su hueso y su
// headTail), tal como la ve el evaluador en la pose actual. La usa el "Set Inverse" del Child Of de hueso.
bool W3dBoneConstraintTarget(Armature* a, W3dConstraint* c, Matrix4& out);
// Hornea una restricción (o su cadena IK) en el rango del clip activo y la retira.
// Devuelve la cantidad de huesos afectados, 0 si no hay efecto, -1 si falta un clip o el rig no se
// puede hornear y -2 si las restricciones/curvas restantes impiden reproducir la pose con las claves.
int W3dBakeSpringAnimations(Armature* a,int bone,int index,void (*beforeScene)(),void (*afterScene)());
int W3dBakeBoneConstraint(Armature* a, int bone, int constraint);
// RENOMBRAR UN HUESO: los vinculos por nombre a ese hueso (el subtarget/pole de cualquier constraint
// -de objeto o de hueso- cuyo target es 'a') pasan al nombre nuevo. Recorre 'raiz' entera.
void W3dConstraintsRenameBone(Object* root, Armature* a, const std::string& oldName, const std::string& newName);

#endif // ARMATURE_H

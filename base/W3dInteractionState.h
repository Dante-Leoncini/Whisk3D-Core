#ifndef W3D_INTERACTIONSTATE_H
#define W3D_INTERACTIONSTATE_H

// Estado de INTERACCION de la app, COMPARTIDO motor<->editor y por eso vive en el MOTOR.
// Antes estas dos globales + sus enums colgaban de variables.h (header del EDITOR), y el
// traversal del Core incluia ese header -> invertia la capa (Motor <- UI <- Editor). Ahora
// el motor las declara y define; el editor las ESCRIBE segun el input, el Core las LEE
// (seleccion, gizmos). Dialecto C++03 (compila con RVCT en Symbian).

enum { ObjectMode, EditMode, VertexPaint, WeightPaint, TexturePaint, PoseMode, SculptMode };
inline bool W3dBrushMode(int mode) {
    return mode == VertexPaint || mode == WeightPaint || mode == TexturePaint || mode == SculptMode;
}
// sub-estado del viewport: navegando, o en medio de un transform (G/R/S/extrude...).
enum { editNavigation, EdgeMove, FaceMove, timelineMove, rotation, EditScale, translation };

extern int InteractionMode; // uno de ObjectMode/EditMode/...
extern int state;           // uno de editNavigation/...

#endif

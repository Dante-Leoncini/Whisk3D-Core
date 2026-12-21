#ifndef W3D_EDITOR_SCRIPT_H
#define W3D_EDITOR_SCRIPT_H

class Object;

// Lua: opt-in editor callbacks, isolated from the running game.
// startEditor() initializes once; updateEditor(frame) runs in the editor;
// updateAnimation(frame) runs in the editor and after runtime animation updates.
void W3dEditorScriptsInvalidate();
void W3dEditorScriptsTick(Object* root, int frame, unsigned int animationGeneration);

#endif

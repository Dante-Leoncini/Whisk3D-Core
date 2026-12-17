#ifndef W3D_SCRIPT_CHANNELS_H
#define W3D_SCRIPT_CHANNELS_H
#include <string>
#include <vector>

class Object;
class AnimProperty;
struct W3dScriptProp;
// The curve belongs to the selected object. Its target may live on the generated
// root of a prefab. Paths identify scripts independently of execution order.
enum W3dScriptFieldType { ScriptNumber, ScriptBool, ScriptText, ScriptOption, ScriptObject };
struct W3dScriptChannel {
    std::string file, name, initial;
    std::vector<std::string> choices;
    int type, attachment;
    bool inherited, keyed, previewing;
    std::string preview;
    bool operator==(const W3dScriptChannel& c) const {
        return attachment == c.attachment && inherited == c.inherited && type == c.type && file == c.file && name == c.name && choices == c.choices;
    }
    W3dScriptChannel() : type(ScriptNumber), attachment(0), inherited(false), keyed(false), previewing(false) {}
};
void W3dScriptIdentifySlots(Object* host);
Object* W3dScriptPanelHost(Object* owner);
int W3dScriptBindChannel(Object* owner, Object* host, int slot, const W3dScriptProp& prop);
const W3dScriptChannel* W3dScriptChannelOf(Object* owner, int component);
float W3dScriptChannelValue(Object* owner, int component, bool recording);
void W3dScriptChannelApply(Object* owner, int component, float value);
void W3dScriptTargetApply(Object* owner, const W3dScriptChannel& target, float sample);
void W3dScriptBindClipCurve(Object* owner, AnimProperty& curve, const W3dScriptChannel& source);
bool W3dScriptLiveValue(Object* host, int slot, const std::string& name, std::string& value);
void W3dScriptEditValue(Object* host, int slot, const std::string& name, int type, const std::string& value);
#endif

// Included alongside InstOf so the editor can inspect a live Lua state without
// loading a second script or writing its runtime values into the project.
static Object* ScriptGeneratedRoot(Object* o) {
    return o && W3dIsInstanceType(o->getType()) ? static_cast<InstancePrefab*>(o)->RootGenerated() : NULL;
}

Object* W3dScriptPanelHost(Object* o) {
    if (o && o->scriptData && !o->scriptData->scripts.empty()) return o;
    Object* root = ScriptGeneratedRoot(o);
    return root && root->scriptData && !root->scriptData->scripts.empty() ? root : o;
}

void W3dScriptIdentifySlots(Object* host) {
    if (!host || !host->scriptData) return;
    std::vector<W3dScriptEntry>& scripts = host->scriptData->scripts;
    for (size_t i = 0; i < scripts.size(); ++i) {
        if (scripts[i].attachment >= 0) continue;
        int next = 0;
        for (size_t j = 0; j < scripts.size(); ++j)
            if (scripts[j].path == scripts[i].path && scripts[j].attachment >= next) next = scripts[j].attachment + 1;
        scripts[i].attachment = next;
    }
}

int W3dScriptBindChannel(Object* owner, Object* host, int slot, const W3dScriptProp& p) {
    if (!owner || !host || !host->scriptData || slot < 0 || slot >= (int)host->scriptData->scripts.size() || p.type == 3) return -1;
    W3dScriptIdentifySlots(host);
    const int attachment = host->scriptData->scripts[slot].attachment;
    const std::string& file = host->scriptData->scripts[slot].path;
    if (!owner->scriptData) owner->scriptData = new W3dScriptData();
    std::vector<W3dScriptChannel>& channels = owner->scriptData->channels;
    const int type = p.type == 0 ? ScriptObject : p.type == 1 ? ScriptOption : p.subtype;
    for (size_t i = 0; i < channels.size(); ++i) {
        W3dScriptChannel& c = channels[i];
        if (c.inherited == (host != owner) && c.file == file && c.attachment == attachment && c.name == p.name && c.type == type) {
            c.initial = p.type == 1 && !p.options.empty() ? p.options.front() : p.defaultValue;
            return (int)i;
        }
    }
    W3dScriptChannel c;
    c.attachment = attachment; c.file = file; c.name = p.name; c.type = type; c.inherited = host != owner;
    c.initial = p.type == 1 && !p.options.empty() ? p.options.front() : p.defaultValue;
    for (size_t i = 0; i < channels.size(); ++i)
        if (channels[i].file.empty()) { channels[i] = c; return (int)i; }
    channels.push_back(c);
    return (int)channels.size() - 1;
}

const W3dScriptChannel* W3dScriptChannelOf(Object* owner, int id) {
    return owner && owner->scriptData && id >= 0 && id < (int)owner->scriptData->channels.size()
        ? &owner->scriptData->channels[id] : NULL;
}

static int ScriptSlot(Object* host, const W3dScriptChannel& c) {
    W3dScriptIdentifySlots(host);
    if (host && host->scriptData)
        for (size_t i = 0; i < host->scriptData->scripts.size(); ++i)
            if (host->scriptData->scripts[i].path == c.file && host->scriptData->scripts[i].attachment == c.attachment) return (int)i;
    return -1;
}

bool W3dScriptLiveValue(Object* host, int slot, const std::string& name, std::string& value) {
    W3dScriptInst* inst = InstOf(host, slot);
    if (!inst || !inst->L) return false;
    lua_State* L = inst->L;
    lua_pushglobaltable(L);
    lua_pushstring(L, name.c_str());
    lua_rawget(L, -2);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        // Read the declared property through our own resolver, without invoking
        // user-installed global metamethods from the inspector.
        lua_pushcfunction(L, LGlobalIndex);
        lua_pushvalue(L, -2);
        lua_pushstring(L, name.c_str());
        if (lua_pcall(L, 2, 1, 0) != LUA_OK) { lua_pop(L, 2); return false; }
    }
    lua_remove(L, -2);
    const int t = lua_type(L, -1);
    bool ok = true;
    if (t == LUA_TBOOLEAN) value = lua_toboolean(L, -1) ? "true" : "false";
    else if (t == LUA_TNUMBER || t == LUA_TSTRING) value = lua_tostring(L, -1);
    else if (t == LUA_TNIL) value.clear();
    else if (t == LUA_TLIGHTUSERDATA) {
        Object* obj = W3dScriptParamObject(L, -1);
        value = obj ? obj->name : "";
    } else ok = false;
    lua_pop(L, 1);
    return ok;
}

void W3dScriptEditValue(Object* host, int slot, const std::string& name, int type, const std::string& value) {
    W3dScriptInst* inst = InstOf(host, slot);
    if (!inst || !inst->L) return;
    if (type == ScriptObject) inst->refs[name] = value.empty() ? NULL : W3dSceneFindRef(host, value);
    else if (type == ScriptOption) inst->options[name] = value;
    else inst->values[name] = value;
    // A Lua assignment (e.g. Estado = "Atacando") shadows the exposed value.
    // A deliberate edit/key takes control of this field again.
    lua_pushglobaltable(inst->L);
    lua_pushstring(inst->L, name.c_str()); lua_rawget(inst->L, -2);
    int storedType = lua_type(inst->L, -1);
    lua_pop(inst->L, 1);
    if (storedType == LUA_TSTRING || storedType == LUA_TBOOLEAN || storedType == LUA_TNUMBER || storedType == LUA_TLIGHTUSERDATA) {
        lua_pushstring(inst->L, name.c_str()); lua_pushnil(inst->L); lua_rawset(inst->L, -3);
    }
    lua_pop(inst->L, 1);
}

static std::string* ScriptRefValue(W3dScriptEntry& e, const std::string& name) {
    for (size_t i = 0; i < e.refs.size(); ++i)
        if (e.refs[i].first == name) return &e.refs[i].second;
    return NULL;
}

float W3dScriptChannelValue(Object* owner, int id, bool recording) {
    if (!W3dScriptChannelOf(owner, id)) return 0;
    W3dScriptChannel& c = owner->scriptData->channels[id];
    Object* host = c.inherited ? ScriptGeneratedRoot(owner) : owner;
    const int slot = ScriptSlot(host, c);
    if (slot < 0) return 0;
    if (recording) c.keyed = true;
    std::string value;
    if (!W3dScriptLiveValue(host, slot, c.name, value)) {
        std::string* stored = ScriptRefValue(host->scriptData->scripts[slot], c.name);
        value = c.previewing ? c.preview : stored ? *stored : c.initial;
    }
    if (c.type == ScriptNumber) return (float)atof(value.c_str());
    if (c.type == ScriptBool) return value == "true" || value == "1" ? 1.f : 0.f;
    for (size_t i = 0; i < c.choices.size(); ++i) if (c.choices[i] == value) return (float)i;
    if (!recording) return -1;
    c.choices.push_back(value);
    return (float)(c.choices.size() - 1);
}

// A reusable hierarchy clip can be played on an object with different inspector
// rows. Bind by script and field name. The numeric indices of dropdown/text keys
// refer to the source curve's dictionary, never to the destination object's.
static int TargetSlot(Object* host, const W3dScriptChannel& field) {
    int slot = ScriptSlot(host, field);
    if (slot >= 0 || !host || !host->scriptData) return slot;
    std::string file = field.file;
    if (file.compare(0, 4, "ext:") == 0) {
        file = file.substr(4);
        const std::string project = W3dContainerMountedPath();
        if (!project.empty()) {
            const std::string path = w3dFileSystem::AbsoluteDiskPath(w3dFileSystem::JoinPath(w3dFileSystem::ParentPath(project), file));
            for (size_t i = 0; i < host->scriptData->scripts.size(); ++i)
                if (host->scriptData->scripts[i].attachment == field.attachment && host->scriptData->scripts[i].path == path) return (int)i;
        }
    }
    const std::string leaf = file.substr(file.find_last_of("/\\") + 1);
    for (size_t i = 0; i < host->scriptData->scripts.size(); ++i) {
        if (host->scriptData->scripts[i].attachment != field.attachment) continue;
        const std::string& path = host->scriptData->scripts[i].path;
        if (path.compare(path.find_last_of("/\\") + 1, std::string::npos, leaf) != 0) continue;
        if (slot >= 0) return -1;
        slot = (int)i;
    }
    return slot;
}
static int LocalField(Object* owner, Object* host, int slot, const W3dScriptChannel& field) {
    W3dScriptProp p;
    p.name = field.name; p.defaultValue = field.initial;
    p.type = field.type == ScriptObject ? 0 : field.type == ScriptOption ? 1 : 2;
    p.subtype = field.type;
    if (p.type == 1) p.options.push_back(field.initial);
    int id = W3dScriptBindChannel(owner, host, slot, p);
    if (id >= 0) owner->scriptData->channels[id].keyed = true;
    return id;
}
void W3dScriptBindClipCurve(Object* owner, AnimProperty& curve, const W3dScriptChannel& source) {
    Object* host = source.inherited ? ScriptGeneratedRoot(owner) : owner;
    const int slot = TargetSlot(host, source);
    int id;
    if (slot < 0) {
        // Keep the unresolved track when editing a clip on a rig lacking its script.
        if (!owner->scriptData) owner->scriptData = new W3dScriptData();
        std::vector<W3dScriptChannel>& fields = owner->scriptData->channels;
        id = 0;
        while (id < (int)fields.size() && !(fields[id] == source)) ++id;
        if (id == (int)fields.size()) fields.push_back(source);
    } else id = LocalField(owner, host, slot, source);
    if (id < 0) return;
    curve.component = id;
    W3dScriptChannel& local = owner->scriptData->channels[id];
    if (source.type < ScriptText || source.choices == local.choices) return;
    std::vector<int> indices;
    for (size_t i = 0; i < source.choices.size(); ++i) {
        size_t j = 0;
        while (j < local.choices.size() && local.choices[j] != source.choices[i]) ++j;
        if (j == local.choices.size()) local.choices.push_back(source.choices[i]);
        indices.push_back((int)j);
    }
    for (size_t k = 0; k < curve.keyframes.size(); ++k) {
        const float v = curve.keyframes[k].value;
        if (v >= 0 && v < (float)indices.size()) curve.keyframes[k].value = (float)indices[(size_t)v];
    }
}

static void ApplyField(Object* owner, Object* host, int slot, int localId, const W3dScriptChannel& field, float sample) {
    std::string value;
    if (field.type == ScriptNumber) {
        char n[48]; snprintf(n, sizeof n, "%.9g", (double)sample); value = n;
    } else if (field.type == ScriptBool) value = sample >= .5f ? "true" : "false";
    else {
        if (!(sample >= 0 && sample < (float)field.choices.size())) return;
        value = field.choices[(size_t)sample];
    }
    if (InstOf(host, slot)) W3dScriptEditValue(host, slot, field.name, field.type, value);
    else {
        if (localId < 0) localId = LocalField(owner, host, slot, field);
        if (localId < 0) return;
        W3dScriptChannel& channel = owner->scriptData->channels[localId];
        channel.preview = value;
        channel.previewing = true;
    }
}
void W3dScriptChannelApply(Object* owner, int id, float sample) {
    const W3dScriptChannel* c = W3dScriptChannelOf(owner, id);
    if (!c || !c->keyed) return;
    Object* host = c->inherited ? ScriptGeneratedRoot(owner) : owner;
    int slot = ScriptSlot(host, *c);
    if (slot >= 0) ApplyField(owner, host, slot, id, *c, sample);
}
void W3dScriptTargetApply(Object* owner, const W3dScriptChannel& field, float sample) {
    Object* host = field.inherited ? ScriptGeneratedRoot(owner) : owner;
    const int slot = TargetSlot(host, field);
    if (slot >= 0) ApplyField(owner, host, slot, -1, field, sample);
}

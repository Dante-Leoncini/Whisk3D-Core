#include "animation/W3dVrm.h"
#include <map>

// La tabla vive fuera de Armature: un map por armature, como W3dSpring.
// Al destruir el armature se llama W3dVrmForget (ver objects/Armature.cpp).
namespace {
std::map<const Armature*, W3dVrmData> gV;
W3dVrmMetaField* FindField(std::vector<W3dVrmMetaField>& f, const std::string& key) {
    for (size_t i = 0; i < f.size(); i++) if (f[i].key == key) return &f[i];
    return NULL;
}
}

bool W3dVrmEmpty(const W3dVrmData& d) {
    return !d.fromVrm && d.human.empty() && d.exprs.empty()
        && !d.lookAt.present && d.fpBone.empty() && d.fpMeshes.empty() && d.constraints.empty()
        && d.thumbnail.empty()
        && d.meta.fields0.empty() && d.meta.fields1.empty();
}

const W3dVrmData* W3dVrmOf(const Armature* a) {
    std::map<const Armature*, W3dVrmData>::const_iterator it = gV.find(a);
    return it == gV.end() ? NULL : &it->second;
}

void W3dVrmPut(Armature* a, const W3dVrmData& d) {
    if (!a) return;
    if (W3dVrmEmpty(d)) { gV.erase(a); return; }
    gV[a] = d;
}

void W3dVrmTake(const Armature* a, W3dVrmData& out) {
    std::map<const Armature*, W3dVrmData>::const_iterator it = gV.find(a);
    if (it != gV.end()) out = it->second;
    else out = W3dVrmData();
}

void W3dVrmCopy(Armature* dst, const Armature* src) {
    if (!dst) return;
    std::map<const Armature*, W3dVrmData>::const_iterator it = gV.find(src);
    if (it == gV.end()) { gV.erase(dst); return; }
    gV[dst] = it->second;
}

void W3dVrmForget(const Armature* a) { gV.erase(a); }

void W3dVrmRenameBone(Armature* a, const std::string& oldName, const std::string& newName) {
    std::map<const Armature*, W3dVrmData>::iterator it = gV.find(a);
    if (it == gV.end()) return;
    for (size_t i = 0; i < it->second.human.size(); i++)
        if (it->second.human[i].bone == oldName) it->second.human[i].bone = newName;
    if (it->second.fpBone == oldName) it->second.fpBone = newName;
    for (size_t i = 0; i < it->second.constraints.size(); i++) {
        if (it->second.constraints[i].bone == oldName) it->second.constraints[i].bone = newName;
        if (it->second.constraints[i].source == oldName) it->second.constraints[i].source = newName;
    }
}

std::string W3dVrmColorPropToType(const std::string& prop) {
    if (prop == "_Color") return "color";
    if (prop == "_EmissionColor") return "emissionColor";
    if (prop == "_ShadeColor") return "shadeColor";
    if (prop == "_MatCapColor") return "matcapColor";
    if (prop == "_RimColor") return "rimColor";
    if (prop == "_OutlineColor") return "outlineColor";
    return "";
}
std::string W3dVrmColorTypeToProp(const std::string& type) {
    if (type == "color") return "_Color";
    if (type == "emissionColor") return "_EmissionColor";
    if (type == "shadeColor") return "_ShadeColor";
    // VRM 0.x no tiene propiedad de color de matcap (solo la textura _SphereAdd): se omite al bajar a 0.x
    if (type == "rimColor") return "_RimColor";
    if (type == "outlineColor") return "_OutlineColor";
    return "";
}
bool W3dVrmTexPropIsUV(const std::string& prop) {
    const size_t n = prop.size();
    if (n >= 5 && prop.compare(n - 5, 5, "_ST_S") == 0) return true;
    if (n >= 5 && prop.compare(n - 5, 5, "_ST_T") == 0) return true;
    if (n >= 3 && prop.compare(n - 3, 3, "_ST") == 0) return true;
    return false;
}

std::string W3dVrmBase64Encode(const std::vector<unsigned char>& data) {
    static const char tab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);
    for (size_t i = 0; i < data.size(); i += 3) {
        unsigned v = ((unsigned)data[i] << 16);
        if (i + 1 < data.size()) v |= ((unsigned)data[i + 1] << 8);
        if (i + 2 < data.size()) v |= (unsigned)data[i + 2];
        out += tab[(v >> 18) & 63];
        out += tab[(v >> 12) & 63];
        out += (i + 1 < data.size()) ? tab[(v >> 6) & 63] : '=';
        out += (i + 2 < data.size()) ? tab[v & 63] : '=';
    }
    return out;
}

bool W3dVrmBase64Decode(const std::string& text, std::vector<unsigned char>& out) {
    out.clear();
    unsigned acc = 0; int bits = 0; bool any = false;
    for (size_t i = 0; i < text.size(); i++) {
        const char c = text[i]; int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        else if (c == '=') break;
        else continue;
        acc = (acc << 6) | (unsigned)v; bits += 6; any = true;
        if (bits >= 8) { bits -= 8; out.push_back((unsigned char)((acc >> bits) & 0xff)); }
    }
    return any && !out.empty();
}

// ---------------------------------------------------------------------------
//  METADATOS
// ---------------------------------------------------------------------------
const W3dVrmMetaField* W3dVrmMetaFind(const std::vector<W3dVrmMetaField>& f, const std::string& key) {
    for (size_t i = 0; i < f.size(); i++) if (f[i].key == key) return &f[i];
    return NULL;
}
std::string W3dVrmMetaStr(const std::vector<W3dVrmMetaField>& f, const std::string& key, const std::string& def) {
    const W3dVrmMetaField* p = W3dVrmMetaFind(f, key);
    return (p && p->type == W3dVrmMetaField::Str) ? p->s : def;
}
bool W3dVrmMetaBool(const std::vector<W3dVrmMetaField>& f, const std::string& key, bool def) {
    const W3dVrmMetaField* p = W3dVrmMetaFind(f, key);
    return (p && p->type == W3dVrmMetaField::Bool) ? p->b : def;
}
double W3dVrmMetaNum(const std::vector<W3dVrmMetaField>& f, const std::string& key, double def) {
    const W3dVrmMetaField* p = W3dVrmMetaFind(f, key);
    return (p && p->type == W3dVrmMetaField::Num) ? p->num : def;
}
void W3dVrmMetaAddStr(std::vector<W3dVrmMetaField>& f, const std::string& key, const std::string& v) {
    W3dVrmMetaField* p = FindField(f, key);
    if (!p) { W3dVrmMetaField n; n.key = key; f.push_back(n); p = &f.back(); }
    p->type = W3dVrmMetaField::Str; p->s = v; p->list.clear();
}
void W3dVrmMetaAddNum(std::vector<W3dVrmMetaField>& f, const std::string& key, double v) {
    W3dVrmMetaField* p = FindField(f, key);
    if (!p) { W3dVrmMetaField n; n.key = key; f.push_back(n); p = &f.back(); }
    p->type = W3dVrmMetaField::Num; p->num = v; p->list.clear();
}
void W3dVrmMetaAddBool(std::vector<W3dVrmMetaField>& f, const std::string& key, bool v) {
    W3dVrmMetaField* p = FindField(f, key);
    if (!p) { W3dVrmMetaField n; n.key = key; f.push_back(n); p = &f.back(); }
    p->type = W3dVrmMetaField::Bool; p->b = v; p->list.clear();
}

// los nombres de las licencias cambian entre 0.x y 1.0; se traducen al cruzar de formato
static std::string AvatarPerm1(const std::string& v0) {
    if (v0 == "Everyone") return "everyone";
    if (v0 == "ExplicitlyLicensedPerson" || v0 == "OnlyLicensed") return "onlySeparatelyLicensedPerson";
    return "onlyAuthor";
}
static std::string AvatarPerm0(const std::string& v1) {
    if (v1 == "everyone") return "Everyone";
    if (v1 == "onlySeparatelyLicensedPerson") return "ExplicitlyLicensedPerson";
    return "OnlyAuthor";
}
static std::string Commercial1(const std::string& v0) {
    return (v0 == "Allow") ? "personalProfit" : "personalNonProfit";
}
static std::string Commercial0(const std::string& v1) {
    return (v1 == "personalProfit" || v1 == "corporation") ? "Allow" : "Disallow";
}

void W3dVrmMetaCross0To1(W3dVrmData& d) {
    const std::vector<W3dVrmMetaField>& f = d.meta.fields0;
    if (f.empty()) return;
    W3dVrmMetaAddStr(d.meta.fields1, "name", W3dVrmMetaStr(f, "title", ""));
    W3dVrmMetaAddStr(d.meta.fields1, "version", W3dVrmMetaStr(f, "version", "1.0"));
    if (!W3dVrmMetaFind(d.meta.fields1, "authors")) {
        W3dVrmMetaField a; a.key = "authors"; a.type = W3dVrmMetaField::List;
        const std::string au = W3dVrmMetaStr(f, "author", "");
        if (!au.empty()) a.list.push_back(au);
        d.meta.fields1.push_back(a);
    }
    if (!W3dVrmMetaFind(d.meta.fields1, "licenseUrl"))
        W3dVrmMetaAddStr(d.meta.fields1, "licenseUrl", W3dVrmMetaStr(f, "licenseUrl", ""));
    W3dVrmMetaAddStr(d.meta.fields1, "avatarPermission", AvatarPerm1(W3dVrmMetaStr(f, "allowedUserName", "OnlyAuthor")));
    W3dVrmMetaAddStr(d.meta.fields1, "commercialUsage", Commercial1(W3dVrmMetaStr(f, "commercialUssageName", "Disallow")));
    if (!W3dVrmMetaFind(d.meta.fields1, "creditNotation"))
        W3dVrmMetaAddStr(d.meta.fields1, "creditNotation", W3dVrmMetaStr(f, "creditNotation", "required"));
    if (!W3dVrmMetaFind(d.meta.fields1, "allowRedistribution"))
        W3dVrmMetaAddBool(d.meta.fields1, "allowRedistribution", W3dVrmMetaBool(f, "allowRedistribution", false));
    if (!W3dVrmMetaFind(d.meta.fields1, "modification"))
        W3dVrmMetaAddStr(d.meta.fields1, "modification", W3dVrmMetaStr(f, "modification", "prohibited"));
    if (!W3dVrmMetaFind(d.meta.fields1, "otherLicenseUrl"))
        W3dVrmMetaAddStr(d.meta.fields1, "otherLicenseUrl", W3dVrmMetaStr(f, "otherLicenseUrl", ""));
}

void W3dVrmMetaCross1To0(W3dVrmData& d) {
    const std::vector<W3dVrmMetaField>& f = d.meta.fields1;
    if (f.empty()) return;
    W3dVrmMetaAddStr(d.meta.fields0, "title", W3dVrmMetaStr(f, "name", ""));
    W3dVrmMetaAddStr(d.meta.fields0, "version", W3dVrmMetaStr(f, "version", "1.0"));
    if (!W3dVrmMetaFind(d.meta.fields0, "author")) {
        std::string au;
        const W3dVrmMetaField* p = W3dVrmMetaFind(f, "authors");
        if (p && p->type == W3dVrmMetaField::List && !p->list.empty()) au = p->list[0];
        W3dVrmMetaAddStr(d.meta.fields0, "author", au);
    }
    W3dVrmMetaAddStr(d.meta.fields0, "allowedUserName", AvatarPerm0(W3dVrmMetaStr(f, "avatarPermission", "onlyAuthor")));
    W3dVrmMetaAddStr(d.meta.fields0, "commercialUssageName", Commercial0(W3dVrmMetaStr(f, "commercialUsage", "personalNonProfit")));
    if (!W3dVrmMetaFind(d.meta.fields0, "violentUssageName")) W3dVrmMetaAddStr(d.meta.fields0, "violentUssageName", "Disallow");
    if (!W3dVrmMetaFind(d.meta.fields0, "sexualUssageName")) W3dVrmMetaAddStr(d.meta.fields0, "sexualUssageName", "Disallow");
    if (!W3dVrmMetaFind(d.meta.fields0, "licenseName")) {
        const std::string lu = W3dVrmMetaStr(f, "licenseUrl", "");
        W3dVrmMetaAddStr(d.meta.fields0, "licenseName", lu.empty() ? "Redistribution_Prohibited" : "Other");
    }
    if (!W3dVrmMetaFind(d.meta.fields0, "otherLicenseUrl"))
        W3dVrmMetaAddStr(d.meta.fields0, "otherLicenseUrl", W3dVrmMetaStr(f, "otherLicenseUrl", ""));
}

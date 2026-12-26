// ============================================================================
//  SHADERS ESCRITOS de los materiales: leer el archivo, partirlo en secciones y pedirle al backend que lo compile
//  (objects/WrittenShader.h). Lo que se le agrega adelante a cada seccion lo pone el backend (graphics/w3dGraphics.h)
// ============================================================================
#include "WrittenShader.h"
#include "render/ScreenShaderFrame.h"
#include "Materials.h"
#include "w3dGraphics.h"
#include "w3dFilesystem.h"
#include "w3dlog.h"
#include "animation/Animation.h"   // CurrentFrame / AnimFPS: w3d_time en el editor
#include "ShaderCPU.h"                // la seccion @vertex en la CPU (backends sin shaders)
#include "CameraBase.h"               // g_renderCamPos / g_renderCamRot: la rotacion de la vista (w3d_viewToWorld)
#include <map>
#include <sstream>
#include <locale>
#include <float.h>
#include <string.h>
#include <stdio.h>
#ifdef _WIN32
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#else
    #include <sys/time.h>
#endif

bool g_shaderTimeTimeLine = false;

W3dShaderValue::W3dShaderValue() : type(W3dShaderFloat), explicitValue(true), texture(NULL) {
    for (int k=0;k<4;k++) value[k]=0.0f;
}
W3dShaderValue::W3dShaderValue(const W3dShaderValue& other) : texture(NULL) { *this=other; }
W3dShaderValue& W3dShaderValue::operator=(const W3dShaderValue& other) {
    if (this != &other) {
        type=other.type; explicitValue=other.explicitValue; path=other.path;
        memcpy(value,other.value,sizeof(value));
        TextureSetIn(texture,other.texture);
    }
    return *this;
}
W3dShaderValue::~W3dShaderValue() { TextureRelease(texture); }
const std::string& W3dShaderValue::TexturePath() const { return texture ? texture->path : path; }
Texture* W3dShaderValue::GetTexture() {
    if (!texture && !path.empty()) texture=TextureTake(path);
    return texture;
}
bool W3dShaderValue::operator==(const W3dShaderValue& other) const {
    return type==other.type && explicitValue==other.explicitValue &&
           memcmp(value,other.value,sizeof(value))==0 && TexturePath()==other.TexturePath();
}
bool W3dShaderValuesEqual(const W3dShaderValues& a, const W3dShaderValues& b) {
    W3dShaderValues::const_iterator x=a.begin(), y=b.begin();
    for(;;) {
        while(x!=a.end() && !x->second.explicitValue) ++x;
        while(y!=b.end() && !y->second.explicitValue) ++y;
        if(x==a.end() || y==b.end()) return x==a.end() && y==b.end();
        if(x->first!=y->first || !(x->second==y->second)) return false;
        ++x; ++y;
    }
}
W3dScreenShaderFrame g_w3dScreenShaderFrame = {{0.0f, 0.0f, 1.0f, 1.0f}, 1.0f};

float W3dShaderClock() {
    if (g_shaderTimeTimeLine) return (float)CurrentFrame / (float)(AnimFPS > 0 ? AnimFPS : 30);
#ifdef _WIN32
    static DWORD t0 = GetTickCount();
    return (float)(GetTickCount() - t0) * 0.001f;
#else
    struct timeval tv; gettimeofday(&tv, 0);
    static double t0 = (double)tv.tv_sec + (double)tv.tv_usec * 1e-6;
    return (float)((double)tv.tv_sec + (double)tv.tv_usec * 1e-6 - t0);
#endif
}

// una linea que es SOLO la marca (con espacios alrededor)
static bool IsMark(const std::string& l, const char* mark) {
    size_t a = l.find_first_not_of(" \t\r");
    if (a == std::string::npos) return false;
    const size_t n = strlen(mark);
    if (l.compare(a, n, mark) != 0) return false;
    return l.find_first_not_of(" \t\r", a + n) == std::string::npos;
}
static bool PublicName(const std::string& s) {
    if (s.empty() || s.compare(0,4,"w3d_")==0 || s.compare(0,3,"gl_")==0) return false;
    for(size_t i=0;i<s.size();i++){
        const char c=s[i];
        if (!(c=='_' || (c>='a' && c<='z') || (c>='A' && c<='Z') || (i && c>='0' && c<='9'))) return false;
    }
    return s.find("__")==std::string::npos;
}
static const char* ReadInput(std::istringstream& line, std::vector<W3dShaderInput>& inputs, int& numbers, int& textures) {
    std::string kind;
    W3dShaderInput in;
    if (!(line >> kind >> in.name) || !PublicName(in.name)) return "expected @input TYPE name";
    for(size_t i=0;i<inputs.size();i++) if(inputs[i].name==in.name) return "duplicate input";
    for(int i=0;i<4;i++) in.defaults[i]=0.0f;
    if(kind=="texture"){
        if(textures>=w3dEngine::ShaderTextureInputs) return "too many texture inputs (maximum 4)";
        in.type=W3dShaderTexture; in.slot=textures++;
    } else {
        if(kind!="float" && kind!="color") return "input type must be float, color or texture";
        if(numbers>=w3dEngine::ShaderNumberInputs) return "too many numeric or color inputs (maximum 8)";
        in.type=kind=="float" ? W3dShaderFloat : W3dShaderColor;
        in.slot=numbers++;
        const int count=in.type==W3dShaderFloat ? 1 : 4;
        for(int i=0;i<count;i++)
            if(!(line >> in.defaults[i]) || !(in.defaults[i]>=-FLT_MAX && in.defaults[i]<=FLT_MAX))
                return "expected finite default value(s)";
    }
    std::string rest;
    if(line >> rest) return "unexpected input argument";
    inputs.push_back(in);
    return NULL;
}

bool W3dShaderSplit(const std::string& text, std::string& vertex, std::string& fragment,
                    std::vector<W3dShaderInput>& inputs, std::string& error, bool gpu) {
    vertex.clear(); fragment.clear();
    inputs.clear(); error.clear();
    std::string* dst = &fragment;
    bool hasMark = false;
    int row = 1;
    int numbers=0, textures=0;
    char line[32];
    // (en GLSL ES 1.00 "#line N" hace que el renglon SIGUIENTE sea el N + 1)
    snprintf(line, sizeof(line), "#line 0\n");
    fragment = line;
    for (size_t i = 0; i <= text.size();) {
        size_t f = text.find('\n', i); if (f == std::string::npos) f = text.size();
        const std::string l = text.substr(i, f - i);
        const size_t start=l.find_first_not_of(" \t\r");
        const bool input=start!=std::string::npos && l.compare(start,6,"@input")==0 &&
                         (l.size()==start+6 || l.find_first_of(" \t\r",start+6)==start+6);
        if (IsMark(l, "@vertex") || IsMark(l, "@fragment")) {
            // (la seccion arranca en el renglon siguiente a la marca; lo de antes de la primera marca se descarta)
            if (!hasMark) fragment.clear();
            hasMark = true;
            dst = IsMark(l, "@vertex") ? &vertex : &fragment;
            snprintf(line, sizeof(line), "#line %d\n", row);
            *dst += line;
        } else if(input) {
            const size_t comment=l.find("//",start+6);
            std::istringstream args(l.substr(start+6,comment==std::string::npos ? comment : comment-start-6));
            args.imbue(std::locale::classic());
            const char* err=ReadInput(args,inputs,numbers,textures);
            if(err){ snprintf(line,sizeof(line),"line %d: ",row); error=std::string(line)+err; return false; }
            *dst += '\n';
        } else { *dst += l; *dst += '\n'; }
        row++;
        if (f >= text.size()) break;
        i = f + 1;
    }
    if(gpu && !inputs.empty()){
        std::string all, fragmentOnly;
        for(size_t i=0;i<inputs.size();i++){
            const W3dShaderInput& in=inputs[i];
            char var[32];
            if(in.type==W3dShaderTexture){
                snprintf(var,sizeof(var),"w3d_publicTex%d",in.slot);
                fragmentOnly+="uniform sampler2D "+std::string(var)+";\n#define "+in.name+" "+var+"\n";
            } else {
                snprintf(var,sizeof(var),"w3d_public%d",in.slot);
                all+="#ifdef GL_ES\nuniform mediump vec4 "+std::string(var)+";\n#else\nuniform vec4 "+var+";\n#endif\n";
                all+="#define "+in.name+" ("+var+(in.type==W3dShaderFloat ? ".x)\n" : ")\n");
            }
        }
        if(!vertex.empty()) vertex=all+vertex;
        fragment=all+fragmentOnly+fragment;
    }
    return true;
}

static bool ReadFile(Material* m, std::string& text) {
    if (m->shaderFile.empty()) { m->shaderError = "No shader file"; return false; }
    bool ok = false;
    text = w3dFileSystem::ReadTextFile(m->shaderFile, &ok);
    if (!ok) { m->shaderError = "Could not read " + m->shaderFile; return false; }
    return true;
}

// Scene lighting modulates the authored RGB. Alpha and the author's vertex deformation stay intact.
static void WrapMaterialLight(int mode, std::string& vertex, std::string& fragment) {
    if (!mode) return;
    const char* light =
        "uniform vec4 w3d_sceneAmbient; uniform vec4 w3d_sceneLamps[32];\n"
        "vec3 w3d_Illuminance(vec3 eye,vec3 normal){vec3 n=normalize(normal), result=w3d_sceneAmbient.rgb; "
        "for(int i=0;i<8;++i){ if(float(i)>=w3d_sceneAmbient.w) break; vec4 p=w3d_sceneLamps[4*i]; "
        "vec4 diffuse=w3d_sceneLamps[4*i+1], att=w3d_sceneLamps[4*i+2], cone=w3d_sceneLamps[4*i+3]; "
        "vec3 l=p.xyz; float k=1.0; if(p.w!=0.0){ l=l/p.w-eye; float d=length(l); l/=max(d,0.00001); "
        "if(diffuse.w>0.0 && d>=diffuse.w) continue; k/=max(dot(att.xyz,vec3(1.0,d,d*d)),0.00001); "
        "if(cone.w>-0.9999){float c=dot(-l,cone.xyz); if(c<cone.w) continue; k*=pow(max(c,0.0),att.w);} } "
        "result+=diffuse.rgb*(max(dot(n,normalize(l)),0.0)*k); } return result; }\n";
    const char* varying = "varying vec3 w3d_sceneVertexLight;\n";
    if (mode == 1) {
        const bool deforms = vertex.find("Vertex") != std::string::npos;
        vertex = std::string(light)+varying+"#define Vertex w3d_AuthoredVertex\n"+vertex+
            "\n#undef Vertex\nvoid Vertex(inout vec3 p,inout vec3 n){"+
            (deforms ? "w3d_AuthoredVertex(p,n);" : "")+
            "w3d_sceneVertexLight=w3d_Illuminance((w3d_mv*vec4(p,1.0)).xyz,w3d_nmat*n); }\n";
    }
    fragment = std::string(mode == 1 ? varying : light)+"#define Fragment w3d_AuthoredFragment\n"+fragment+
        "\n#undef Fragment\nvec4 Fragment(){vec4 c=w3d_AuthoredFragment(); c.rgb*="+
        (mode == 1 ? "w3d_sceneVertexLight" : "w3d_Illuminance(w3d_viewPos,w3d_normal)")+"; return c; }\n";
}
bool W3dShaderMaterialCompile(Material* m) {
    if (!m) return false;
    W3dShaderMaterialForget(m);
    m->shaderState = -1;
    m->shaderCompiledLighting = m->CustomLightingMode();
    std::string text;
    if (!ReadFile(m, text)) return false;
    std::string vs, fs;
    const bool gpu=w3dEngine::ShadersWritten();
    if(!W3dShaderSplit(text,vs,fs,m->shaderInputs,m->shaderError,gpu)) return false;
    for(size_t i=0;i<m->shaderInputs.size();i++){
        const W3dShaderInput& in=m->shaderInputs[i];
        W3dShaderValues::iterator it=m->shaderValues.find(in.name);
        if(it!=m->shaderValues.end() && it->second.type==in.type && !it->second.explicitValue)
            memcpy(it->second.value,in.defaults,sizeof(in.defaults));
    }
    m->shaderScreen = strstr(fs.c_str(), "w3d_Screen") != 0;
    m->shaderTime = strstr(text.c_str(), "w3d_time") != 0;
    // SIN SHADERS en este backend (GLES 1.1, GL fijo): el @vertex lo corre la CPU; el @fragment no se usa (el
    // material se dibuja como siempre)
    if (!gpu) {
        if (strstr(vs.c_str(), "Vertex")) {
            std::string e;
            W3dVertCPU* p = W3dVertCPUCompile(vs, e);
            if (!p) {
                m->shaderError = "@vertex (CPU): " + e;
                w3dLogfE("[shader] %s (%s): %s", m->name.c_str(), m->shaderFile.c_str(), m->shaderError.c_str());
                return false;
            }
            m->shaderCPU = p;
        }
        m->shaderState = 1; m->shaderError.clear();
        w3dLogf("[shader] %s: %s (@vertex en la CPU: %s)", m->name.c_str(), m->shaderFile.c_str(), m->shaderCPU ? "si" : "no hay");
        return true;
    }
    WrapMaterialLight(m->shaderCompiledLighting,vs,fs);
    char log[2048]; log[0] = 0;
    const int id = w3dEngine::WrittenShaderCompile(vs.c_str(), fs.c_str(), log, (int)sizeof(log));
    if (id <= 0) {
        m->shaderError = log[0] ? log : "The shader does not compile";
        // (en un renglon: los saltos del log del driver salen como letras raras en el panel)
        for (size_t k = 0; k < m->shaderError.size(); k++) if (m->shaderError[k] == '\n' || m->shaderError[k] == '\r') m->shaderError[k] = ' ';
        while (!m->shaderError.empty() && m->shaderError[m->shaderError.size() - 1] == ' ') m->shaderError.erase(m->shaderError.size() - 1);
        w3dLogfE("[shader] %s (%s): %s", m->name.c_str(), m->shaderFile.c_str(), m->shaderError.c_str());
        return false;
    }
    m->shaderId = id; m->shaderState = 1; m->shaderError.clear();
    w3dLogf("[shader] %s: %s compilado", m->name.c_str(), m->shaderFile.c_str());
    return true;
}

int W3dShaderMaterial(Material* m) {
    if (!m || !m->shaderOn || m->shaderFile.empty() || !w3dEngine::ShadersWritten()) return 0;
    if (m->shaderState == 0 || m->shaderCompiledLighting != m->CustomLightingMode()) W3dShaderMaterialCompile(m);   // (una sola vez: si no compila no se reintenta en cada cuadro)
    return m->shaderState == 1 ? m->shaderId : 0;
}

void W3dShaderMaterialForget(Material* m) {
    if (!m) return;
    if (m->shaderId) w3dEngine::WrittenShaderDelete(m->shaderId);
    if (m->shaderCPU) W3dVertCPUDelete((W3dVertCPU*)m->shaderCPU);
    m->shaderId = 0; m->shaderState = 0; m->shaderCPU = NULL;
    m->shaderInputs.clear();
}

const W3dVertCPU* W3dShaderVertexCPU(Material* m) {
    if (!m || !m->shaderOn || m->shaderFile.empty() || w3dEngine::ShadersWritten()) return NULL;
    if (m->shaderState == 0) W3dShaderMaterialCompile(m);
    return m->shaderState == 1 ? (const W3dVertCPU*)m->shaderCPU : NULL;
}

// los shaders por ARCHIVO (sin material: el paso "Shader" de las rutinas)
namespace { struct ShaderFile {
    int id, state;
    std::string error;
    std::vector<W3dShaderInput> inputs;
    ShaderFile() : id(0), state(0) {}
}; }
static std::map<std::string, ShaderFile> gFiles;
int W3dShaderFile(const std::string& path, std::string* error) {
    if (path.empty() || !w3dEngine::ShadersWritten()) return 0;
    ShaderFile& a = gFiles[path];
    if (a.state == 0) {
        a.state = -1;
        bool ok = false;
        const std::string text = w3dFileSystem::ReadTextFile(path, &ok);
        if (!ok) a.error = "Could not read " + path;
        else {
            std::string vs, fs;
            if(!W3dShaderSplit(text,vs,fs,a.inputs,a.error)) {
                if(error) *error=a.error;
                return 0;
            }
            char log[2048]; log[0] = 0;
            a.id = w3dEngine::WrittenShaderCompile(vs.c_str(), fs.c_str(), log, (int)sizeof(log));
            if (a.id > 0) { a.state = 1; a.error.clear(); }
            else { a.error = log; w3dLogfE("[shader] %s: %s", path.c_str(), log); }
        }
    }
    if (error) *error = a.error;
    return a.state == 1 ? a.id : 0;
}
void W3dShaderFileForget(const std::string& path) {
    std::map<std::string, ShaderFile>::iterator it = gFiles.find(path);
    if (it == gFiles.end()) return;
    if (it->second.id) w3dEngine::WrittenShaderDelete(it->second.id);
    gFiles.erase(it);
}
void W3dShaderParameters(w3dEngine::WrittenShaderParams& params, float ior, float transmission, float roughness,
                         float metallic, Material* material, const std::string& file) {
    memset(&params,0,sizeof(params));
    float* p=params.builtins;
    p[0] = W3dShaderClock(); p[1] = ior; p[2] = transmission; p[3] = roughness; p[4] = metallic;
    // la rotacion de la VISTA al MUNDO (w3d_viewToWorld): la de la camara del render, transpuesta (por columnas)
    CameraBase cam; cam.pos = g_renderCamPos; cam.rot = g_renderCamRot;
    const Matrix4 V = cam.ViewMatrix();
    for (int c = 0; c < 3; c++) for (int r = 0; r < 3; r++) p[8 + c * 3 + r] = V.m[r * 4 + c];
    const std::vector<W3dShaderInput>* inputs=material ? &material->shaderInputs : NULL;
    if(!material && !file.empty()){
        const std::map<std::string,ShaderFile>::const_iterator it=gFiles.find(file);
        if(it!=gFiles.end()) inputs=&it->second.inputs;
    }
    if(!inputs) return;
    for(size_t i=0;i<inputs->size();i++){
        const W3dShaderInput& in=(*inputs)[i];
        W3dShaderValue* value=NULL;
        if(material){
            const W3dShaderValues::iterator it=material->shaderValues.find(in.name);
            if(it!=material->shaderValues.end() && it->second.type==in.type) value=&it->second;
        }
        if(in.type==W3dShaderTexture){
            Texture* tex=value ? value->GetTexture() : NULL;
            if(tex) params.textures[in.slot]=tex->iID;
        } else memcpy(params.values[in.slot],value ? value->value : in.defaults,sizeof(in.defaults));
    }
}

void W3dShadersForgetAll() {
    for (size_t i = 0; i < Materials.size(); i++) if (Materials[i]) { Materials[i]->shaderId = 0; Materials[i]->shaderState = 0; }
    gFiles.clear();   // (el contexto se perdio: los programas ya no existen)
}

bool W3dShaderHasAnimated() {
    if (g_shaderTimeTimeLine) return false;   // (en el editor lo mueve el Play de la linea de tiempo)
    for (size_t i = 0; i < Materials.size(); i++) {
        const Material* m = Materials[i];
        if (m && m->shaderOn && m->shaderState == 1 && m->shaderTime) return true;
    }
    return false;
}

const char* W3dShaderTemplate() {
    return
        "// Shader de Whisk3D. Se escriben solo las funciones: lo demas lo pone el motor.\n"
        "// Anda igual en GLES 2.0 (Android, web) y en Vulkan. Despues de editar: \"Compilar\" en el material.\n"
        "// Lo que hay para usar (ver el manual: editor/shaders):\n"
        "//   w3d_uv, w3d_Normal(), w3d_ToLight(), w3d_ToCamera(), w3d_Light(n)\n"
        "//   w3d_color (el color del material), w3d_Texture(uv), w3d_colorVertice\n"
        "//   w3d_Screen(p) / w3d_ScreenPoint(): lo que ya esta dibujado detras\n"
        "//   w3d_time (segundos), w3d_ior, w3d_transmission, w3d_roughness, w3d_metallic\n"
        "\n"
        "@input color tint 1.0 1.0 1.0 1.0\n"
        "@input float gain 1.0\n"
        "@input texture detail\n"
        "\n"
        "@vertex\n"
        "// opcional: mover los vertices (en el espacio del objeto)\n"
        "void Vertex(inout vec3 pos, inout vec3 normal) {\n"
        "}\n"
        "\n"
        "@fragment\n"
        "vec4 Fragment() {\n"
        "    vec4 base = w3d_color * tint * w3d_Texture(w3d_uv) * texture2D(detail, w3d_uv);\n"
        "    vec3 luz = w3d_Light(w3d_Normal());\n"
        "    return vec4(base.rgb * luz * gain, base.a);\n"
        "}\n";
}

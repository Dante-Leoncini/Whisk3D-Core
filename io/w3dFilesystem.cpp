// ============================================================
// w3dFilesystem.cpp  (COMPARTIDO: Windows / Linux / Android / Symbian)
//
//  Navegacion de archivos del File browser. UN solo backend para los 4 OS:
//   - Windows  -> std::filesystem (C++17)
//   - Linux / Android / Symbian -> POSIX (opendir/readdir/stat)
//
//  Win32 en Windows, dirent/stat en todo lo demas. Symbian tiene la capa POSIX por Open C/PIPS
//  (libc.lib + \epoc32\include\stdapis, ya en el MMP). Rutas con '/' siempre.
// ============================================================

// IMPORTANTE (Symbian/Open C): los headers POSIX van ANTES que las cabeceras
// de STLport (<string>/<vector> via w3dFilesystem.h). Si <dirent.h> se parsea
// DESPUES de STLport, algun macro (p.ej. tamano de off_t) corre el offset de
// 'd_name' y readdir devuelve nombres BASURA. En Windows/Linux no afecta, pero lo ordenamos igual para todos.

#if !defined(_WIN32)
    #include <dirent.h>     // opendir / readdir / closedir
    #include <sys/stat.h>   // stat
    #include <unistd.h>    // readlink, rmdir, unlink
    #include <fcntl.h>     // open exclusivo al duplicar
    #if !defined(W3D_SYMBIAN)
        #include <limits.h>
    #endif
    #if defined(__APPLE__)
        #include <mach-o/dyld.h>
        #include <stdlib.h> // realpath
    #endif
#endif

#include "w3dFilesystem.h"
#include "W3dStore.h" // contenedor montado (el .w3d abierto): tercer origen de ReadFileBytes
#include "w3dlog.h"    // avisar si un pak registrado viene invalido
#include <algorithm>   // std::sort
#include <cerrno>

// ---------------------------------------------------------------------------
//  CONTENEDOR MONTADO (ver W3dStore.h)
//
//  El registro vive ACA y no en W3dStore.cpp a proposito: ReadFileBytes tiene
//  que consultarlo SIEMPRE, y los builds que compilan este archivo pero no el
//  almacen (el .mmp de Symbian, los 3 juegos de ejemplo) no deben arrastrar el
//  lector de zip por una funcion que nunca van a usar. Aca es un puntero y nada
//  mas; quien construye el StoreZip es el editor.
//
//  NO transfiere la propiedad: el que monta destruye, y desmonta antes.
// ---------------------------------------------------------------------------
static W3dStore* gMountedStore = 0;
void W3dStoreMount(W3dStore* a) { gMountedStore = a; }
void W3dStoreUnmount()           { gMountedStore = 0; }
W3dStore* W3dMountedStore()      { return gMountedStore; }

#include <string>
#include <vector>
#include <map>

// ---------------------------------------------------------------------------
//  LOS ALMACENES CON NOMBRE (las librerias, ver W3dStore.h): "lib:<nombre>/..."
//  Pocos y consultados por nombre: un mapa alcanza (no hay recorrido por frame).
// ---------------------------------------------------------------------------
static std::map<std::string, W3dStore*> gNamedStores;
void W3dStoreRegister(const std::string& name, W3dStore* a) {
    if (name.empty()) return;
    if (a) gNamedStores[name] = a;
    else gNamedStores.erase(name);
}
W3dStore* W3dStoreByName(const std::string& name) {
    std::map<std::string, W3dStore*>::const_iterator it = gNamedStores.find(name);
    return it == gNamedStores.end() ? 0 : it->second;
}
bool (*W3dStoreRequestHook)(const std::string& name) = 0;
// el almacen de la libreria 'nombre': el registrado o, si no hay, el que el editor monte ahora (W3dStoreRequestHook)
static W3dStore* LibStore(const std::string& name) {
    W3dStore* a = W3dStoreByName(name);
    if (!a && W3dStoreRequestHook && W3dStoreRequestHook(name)) a = W3dStoreByName(name);
    return a;
}
bool W3dSplitLibPath(const std::string& path, std::string* name, std::string* entry) {
    if (path.size() < 7 || path.compare(0, 4, "lib:") != 0) return false;
    const size_t bar = path.find('/', 4);
    if (bar == std::string::npos || bar == 4 || bar + 1 >= path.size()) return false;
    if (name) *name = path.substr(4, bar - 4);
    if (entry) *entry = path.substr(bar + 1);
    return true;
}
std::string W3dLibPathPacked(const std::string& name, const std::string& entry) {
    return "libs/" + name + "/" + entry;
}
#include <cstdlib>      // getenv
#include <cstdio>       // fopen (PathExists de archivos en Symbian)

#ifdef __ANDROID__
    #include <android/asset_manager.h> // leer recursos del APK (NO SDL)
#endif

#if defined(_WIN32)
    #define NOMINMAX
    #include <windows.h>
    #include <filesystem>
    #include <system_error>
    #include <sstream>
#elif !defined(W3D_SYMBIAN)
    #include <sstream>     // Linux/Android: istringstream para XDG_DATA_DIRS
#endif
// (Windows: windows.h define ReplaceFile como macro -ReplaceFileA/W-: la de aca es otra, la del motor)
#ifdef ReplaceFile
#undef ReplaceFile
#endif

namespace w3dFileSystem {

    static std::string gExeDir;
    static std::string gResDir;

    // ========================================================
    //  helpers de ruta (solo strings: iguales en los 4 OS)
    // ========================================================

    static size_t VolumePrefix(const std::string& path) {
        if (path.size() >= 2 && path[1] == ':') return 2;
        if (path.compare(0, 5, "sdmc:") == 0) return 5;
        if (path.compare(0, 6, "romfs:") == 0) return 6;
        return 0;
    }

    bool IsAbsolutePath(const std::string& path) {
        return !path.empty() && (path[0] == '/' || path[0] == '\\' || VolumePrefix(path) != 0);
    }

    static size_t RootLength(const std::string& path) {
        const size_t volume = VolumePrefix(path);
        if (volume) return volume + (path.size() > volume && path[volume] == '/' ? 1 : 0);
        if (path.empty() || path[0] != '/') return 0;
        // A UNC share is a volume. Going up must stop at //server/share.
        if (path.size() > 2 && path[1] == '/' && path[2] != '/') {
            const size_t server = path.find('/', 2);
            if (server != std::string::npos && server + 1 < path.size() && path[server + 1] != '/') {
                const size_t share = path.find('/', server + 1);
                return share == std::string::npos ? path.size() : share + 1;
            }
        }
        return 1;
    }

    // normaliza: '\' -> '/', colapsa los segmentos '.' y '..', saca barra final (salvo raiz "C:/" o "/").
    // Colapsar '..' es CLAVE para Symbian: RFs/TParse NO resuelve componentes relativos (un '..' intermedio
    // da KErrBadName/KErrNotFound), mientras que fopen en PC/Linux/Android los resuelve al abrir. Asi un path
    // como "E:/models/banana/../textures/foo.png" (tipico de las texturas de un FBX) queda
    // "E:/models/textures/foo.png" en los 4 OS. Los paths SIN './..' toman el camino viejo (byte identico).
    static std::string Normalizes(const std::string& in) {
        std::string s = in;
        for (size_t i = 0; i < s.size(); i++) if (s[i] == '\\') s[i] = '/';

        // pre-scan barato: hay algun segmento que sea exactamente "." o ".."? si no, camino viejo.
        const size_t volume = VolumePrefix(s);
        bool hasRel = volume > 2 && s.find("//", volume) != std::string::npos;
        for (size_t i = 0; i < s.size(); i++) {
            if (s[i] == '.' && (i == 0 || s[i - 1] == '/')) {
                size_t j = i + 1;
                if (j < s.size() && s[j] == '.') j++;
                if (j == s.size() || s[j] == '/') { hasRel = true; break; }
            }
        }
        if (!hasRel) {
            while (s.size() > 1 && s[s.size() - 1] == '/' && !(volume && s.size() == volume + 1)) s.erase(s.size() - 1);
            return s;
        }

        const size_t start = RootLength(s);
        const std::string root = s.substr(0, start);

        std::vector<std::string> seg; std::string cur;
        for (size_t i = start; i <= s.size(); i++) {
            char c = (i < s.size()) ? s[i] : '/';
            if (c != '/') { cur += c; continue; }
            if (cur.empty() || cur == ".") { /* segmento vacio (//) o '.' -> se descarta */ }
            else if (cur == "..") {
                if (!seg.empty() && seg.back() != "..") seg.pop_back();
                else if (root.empty()) seg.push_back(".."); // relativo sin raiz: conservar el '..' que sube
                // con raiz: un '..' de mas se descarta (no se sube por encima de la raiz)
            } else seg.push_back(cur);
            cur.clear();
        }
        std::string out = root;
        for (size_t i = 0; i < seg.size(); i++) { if (i) out += '/'; out += seg[i]; }
        if (out.empty()) out = "."; // ej "a/.." -> "" -> directorio actual
        return out;
    }

    std::string JoinPath(const std::string& dir, const std::string& name) {
        if (dir.empty()) return name;
        std::string d = dir;
        if (d[d.size() - 1] != '/') d += '/';
        return Normalizes(d + name);
    }

    std::string ParentPath(const std::string& path) {
        std::string p = Normalizes(path);
        // ya en una raiz ("C:/" o "/"): sin padre
        const size_t volume = VolumePrefix(p);
        if (p.size() == RootLength(p) && !p.empty()) return p;
        size_t pos = p.find_last_of('/');
        // ruta SIN separador (ej. el asset Android "calculadora.w3dui"): el padre es la
        // carpeta "actual", o sea cadena vacia. Devolver la ruta entera (como antes) hacia
        // que los callers armaran bases falsas tipo "calculadora.w3dui/calculadora.lua".
        if (pos == std::string::npos) return std::string();
        if (pos == 0) return "/";                       // raiz unix
        std::string parent = p.substr(0, pos);
        if (volume && parent.size() == volume) parent += '/';
        return parent;
    }

#if !defined(_WIN32)
    // opendir robusto: en Symbian/PIPS la raiz de unidad y algunas subrutas
    // pueden necesitar variantes (sin barra final, o separador nativo '\').
    static DIR* OpenDirRobust(const std::string& path) {
        DIR* dir = opendir(path.c_str());
    #if defined(W3D_SYMBIAN)
        if (!dir && path.size() > 1 && path[path.size() - 1] == '/') {
            std::string p2 = path.substr(0, path.size() - 1);   // "C:"
            dir = opendir(p2.c_str());
        }
        if (!dir) {
            std::string back = path;                            // "C:\..."
            for (size_t i = 0; i < back.size(); i++) if (back[i] == '/') back[i] = '\\';
            dir = opendir(back.c_str());
        }
    #endif
        return dir;
    }
#endif

#if defined(_WIN32)
    // Construye un std::filesystem::path desde una ruta UTF-8 (las nuestras SIEMPRE lo son). Sin esto,
    // path(std::string) la interpreta con la ANSI code page del sistema -> los nombres con cirilico/acentos
    // (ej "арена_3") fallan y std::filesystem LANZA system_error -> abort() al navegar. u8path no lanza.
    static std::filesystem::path WPath(const std::string& p) { return std::filesystem::u8path(p); }
#endif

    std::string AbsoluteDiskPath(const std::string& path) {
        if (IsAbsolutePath(path)) return Normalizes(path);
#if defined(_WIN32)
        std::error_code error;
        const std::filesystem::path absolute = std::filesystem::absolute(WPath(path.empty() ? "." : path), error);
        return error ? Normalizes(path) : Normalizes(absolute.generic_u8string());
#else
        char cwd[4096];
        if (!getcwd(cwd, sizeof(cwd))) return Normalizes(path);
        return JoinPath(cwd, path.empty() ? "." : path);
#endif
    }

    static bool PathComponentEqual(const std::string& a, const std::string& b, bool foldCase) {
        if (!foldCase) return a == b;
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            const char x = (a[i] >= 'A' && a[i] <= 'Z') ? a[i] + ('a' - 'A') : a[i];
            const char y = (b[i] >= 'A' && b[i] <= 'Z') ? b[i] + ('a' - 'A') : b[i];
            if (x != y) return false;
        }
        return true;
    }

    static std::vector<std::string> PathParts(const std::string& path, size_t start) {
        std::vector<std::string> parts;
        for (size_t i = start; i < path.size();) {
            const size_t slash = path.find('/', i);
            if (slash != i) parts.push_back(path.substr(i, slash == std::string::npos ? slash : slash - i));
            if (slash == std::string::npos) break;
            i = slash + 1;
        }
        return parts;
    }

    std::string RelativeDiskPath(const std::string& path, const std::string& base) {
        if (path.empty() || !IsAbsolutePath(path)) return Normalizes(path);
        const std::string dest = Normalizes(path), root = AbsoluteDiskPath(base);
        const size_t destStart = RootLength(dest), rootStart = RootLength(root);
        if (!rootStart || !destStart) return dest;
        const bool foldCase = (VolumePrefix(dest) == 2 || dest.compare(0, 2, "//") == 0);
        std::string destVolume = dest.substr(0, destStart), baseVolume = root.substr(0, rootStart);
        if (destVolume.size() > 1 && destVolume[destVolume.size() - 1] == '/') destVolume.erase(destVolume.size() - 1);
        if (baseVolume.size() > 1 && baseVolume[baseVolume.size() - 1] == '/') baseVolume.erase(baseVolume.size() - 1);
        if (!PathComponentEqual(destVolume, baseVolume, foldCase)) return dest;

        const std::vector<std::string> to = PathParts(dest, destStart), from = PathParts(root, rootStart);
        size_t common = 0;
        while (common < to.size() && common < from.size() && PathComponentEqual(to[common], from[common], foldCase))
            ++common;
        std::string result;
        for (size_t i = common; i < from.size(); ++i) result += result.empty() ? ".." : "/..";
        for (size_t i = common; i < to.size(); ++i) {
            if (!result.empty()) result += '/';
            result += to[i];
        }
        return result.empty() ? "." : result;
    }

    // existe la ruta? (portable)
    static bool PathExists(const std::string& p) {
    #if defined(_WIN32)
        std::error_code ec; return std::filesystem::exists(WPath(p), ec);
    #elif defined(W3D_SYMBIAN)
        // stat es poco confiable en el N95; un dir abre con opendir y un archivo
        // existe si fopen lo abre. (PathExists se usa para drives -> son dirs.)
        DIR* d = OpenDirRobust(p);
        if (d) { closedir(d); return true; }
        FILE* f = fopen(p.c_str(), "rb");
        if (f) { fclose(f); return true; }
        return false;
    #else
        struct stat st; return stat(p.c_str(), &st) == 0;
    #endif
    }
    static bool IsFolder(const std::string& p) {
    #if defined(_WIN32)
        std::error_code ec; return std::filesystem::is_directory(WPath(p), ec);
    #elif defined(W3D_SYMBIAN)
        // En el N95 NO confiar en stat/st_mode: el struct stat del SDK tiene
        // layout dudoso (st_mode sale basura -> S_IFDIR fallaba y TODAS las
        // carpetas quedaban isDir=false). opendir es lo confiable: si abre,
        // es carpeta; si no, es archivo.
        DIR* d = OpenDirRobust(p);
        if (d) { closedir(d); return true; }
        return false;
    #else
        struct stat st;
        if (stat(p.c_str(), &st) == 0) return (st.st_mode & S_IFDIR) != 0;
        DIR* d = opendir(p.c_str());
        if (d) { closedir(d); return true; }
        return false;
    #endif
    }

    // ========================================================
    //  Directorio del ejecutable + carpeta res (solo escritorio lo usa)
    // ========================================================

    static std::string DetectExeDir() {
    #if defined(_WIN32)
        char buffer[MAX_PATH];
        GetModuleFileNameA(NULL, buffer, MAX_PATH);
        std::string path(buffer);
        size_t pos = path.find_last_of("\\/");
        if (pos != std::string::npos) path = path.substr(0, pos);
        return Normalizes(path);
    #elif defined(W3D_SYMBIAN)
        return std::string(); // Symbian arma el res a mano (no usa esto)
    #elif defined(W3D_VITA)
        return "app0:";   // la carpeta de la aplicacion instalada (el .vpk desarmado)
    #elif defined(W3D_PSP)
        // la carpeta del EBOOT.PBP (ms0:/PSP/GAME/Whisk3D): la PSP la deja como carpeta actual al arrancar. res/ va al lado
        char cwd[PATH_MAX];
        if (getcwd(cwd, sizeof(cwd))) return std::string(cwd);
        return "ms0:/PSP/GAME/Whisk3D";
    #elif defined(__APPLE__)
        // Finder no garantiza que el directorio de trabajo sea el del bundle.
        char buffer[PATH_MAX];
        uint32_t size = sizeof(buffer);
        std::string path;
        if (_NSGetExecutablePath(buffer, &size) == 0) {
            path = buffer;
        } else if (size > sizeof(buffer)) {
            std::vector<char> storage(size);
            if (_NSGetExecutablePath(&storage[0], &size) == 0) path = &storage[0];
        }
        if (path.empty()) return path;
        char resolved[PATH_MAX];
        if (realpath(path.c_str(), resolved)) path = resolved;
        const size_t slash = path.find_last_of('/');
        return slash == std::string::npos ? std::string() : Normalizes(path.substr(0, slash));
    #else
        char result[PATH_MAX];
        ssize_t count = readlink("/proc/self/exe", result, PATH_MAX);
        std::string path;
        if (count != -1) {
            path = std::string(result, count);
            size_t pos = path.find_last_of('/');
            if (pos != std::string::npos) path = path.substr(0, pos);
        }
        return path;
    #endif
    }

    static std::string DetectResDir() {
    #if defined(__ANDROID__)
        return "res";
    #elif defined(W3D_DREAMCAST)
        return "/rd";   // el romdisk que va adentro del ejecutable (res/, ver platform/dreamcast/Makefile)
    #elif defined(W3D_3DS)
        return "romfs:";   // el romfs que va adentro del .3dsx (res/, ver platform/3ds/Makefile; SDL2main lo monta)
    #elif defined(W3D_VITA)
        return "app0:res";   // adentro del .vpk (res/, ver platform/vita/Makefile): la carpeta de la aplicacion
    #elif defined(W3D_SYMBIAN)
        return std::string(); // Symbian no usa GetResDir (skinDir va a mano)
    #else
        std::string exeDir = gExeDir;
        if (!exeDir.empty()) {
            std::string portable = exeDir + "/res";   // ./res al lado del exe
            if (PathExists(portable)) return portable;
        }
        #if !defined(_WIN32)
            // instalacion con PREFIJO, relativa al binario: <prefijo>/bin/whisk3d -> <prefijo>/share/Whisk3d/res. Cubre
            // el .deb instalado, /usr/local, ~/.local y el .deb DESCOMPRIMIDO sin instalar (data/usr/bin/whisk3d). Antes
            // solo se miraba /usr/share: descomprimido, el editor abria sin texturas ni iconos (cuadrados blancos).
            if (!exeDir.empty()) {
                std::string prefix = exeDir + "/../share/Whisk3d/res";
                if (PathExists(prefix)) return prefix;
            }
        #endif
        #if !defined(_WIN32)
            // instalacion del sistema (Linux)
            const char* xdg = std::getenv("XDG_DATA_DIRS");
            std::string dirs = xdg ? xdg : "/usr/local/share:/usr/share";
            std::istringstream stream(dirs);
            std::string dir;
            while (std::getline(stream, dir, ':')) {
                std::string path = dir + "/Whisk3d/res";
                if (PathExists(path)) return path;
            }
            if (PathExists("/usr/share/Whisk3d/res")) return "/usr/share/Whisk3d/res";
        #endif
        return exeDir + "/res";
    #endif
    }

    void Init() {
        gExeDir = DetectExeDir();
        gResDir = DetectResDir();
    }
    const std::string& GetResDir() { return gResDir; }

    // ========================================================
    //  Lectura / escritura UNIFICADA de archivos + AAssetManager (Android)
    // ========================================================
    #ifdef __ANDROID__
    static AAssetManager* gAssetMgr = 0;
    #endif
    void SetAssetManager(void* am) {
    #ifdef __ANDROID__
        gAssetMgr = (AAssetManager*)am;
    #else
        (void)am;
    #endif
    }

    static std::string gUserDataDir; // ruta escribible (config/bookmarks). La setea la plataforma.
    void SetUserDataDir(const std::string& dir) {
        gUserDataDir = dir;
        while (gUserDataDir.size() > 1 && (gUserDataDir[gUserDataDir.size() - 1] == '/' || gUserDataDir[gUserDataDir.size() - 1] == '\\'))
            gUserDataDir.erase(gUserDataDir.size() - 1);
    }
    const std::string& GetUserDataDir() { return gUserDataDir.empty() ? GetResDir() : gUserDataDir; }

    // ========================================================
    //  PAK embebido ("Assets: Empaquetados" del Compilar juego). Formato y
    //  ofuscacion documentados en w3dFilesystem.h; el ESCRITOR vive en
    //  main/io/CompileGame.cpp (WritePak) y DEBE quedar en sincronia.
    //  El XOR es ofuscacion anti-curiosos, NO criptografia (la semilla viaja
    //  en el mismo binario). C++03 puro (Symbian compila este archivo).
    // ========================================================
    struct PakEntry {
        std::string name;   // ruta relativa normalizada ("menu.w3dui", "assets/pausa.png")
        unsigned    off;    // offset absoluto dentro del pak
        unsigned    size;   // tamano en bytes
    };
    static const unsigned char*    gPakData = 0;
    static unsigned                gPakSize = 0;
    static unsigned                gPakSeed = 0;
    static std::vector<PakEntry> gPakToc;
    // el INDICE del TOC por nombre (normalizado): buscar un archivo era recorrer la lista comparando strings, en
    // cada lectura y en cada "existe?" (un juego con 100 mallas lo hacia miles de veces al arrancar)
    static std::map<std::string, size_t> gPakIndex;

    // flujo XOR: xorshift32 avanzado cada 4 bytes (mismo generador que el escritor)
    struct PakFlow { unsigned s; unsigned w; unsigned n; };
    static void PakFlowInit(PakFlow* f, unsigned seed) {
        f->s = seed ? seed : 0x57334441u;   // estado 0 atasca xorshift
        f->w = 0; f->n = 0;
    }
    static unsigned char PakFlowByte(PakFlow* f) {
        if ((f->n & 3u) == 0u) {
            unsigned x = f->s; x ^= x << 13; x ^= x >> 17; x ^= x << 5;
            f->s = x; f->w = x;
        }
        unsigned char b = (unsigned char)(f->w >> ((f->n & 3u) * 8u));
        f->n++;
        return b;
    }
    // SALTAR ADELANTE en el flujo sin generar los bytes de en medio. El xorshift32 es LINEAL sobre GF(2): N pasos son
    // una matriz de 32x32 bits, T^N. Con las potencias T^(2^i) precalculadas, saltar N pasos cuesta 32 matrices como
    // mucho (en vez de N pasos). Es el MISMO flujo que generar uno por uno (ver PakFlowSeek), solo que sin recorrerlo:
    // asi una lectura PARCIAL de un archivo del pak (los bloques de una malla) descifra SOLO lo pedido. Antes cada
    // pedacito descifraba el archivo entero: un juego de 100 mallas tardaba ~14 s de cuentas en arrancar (reporte de
    // Kitten Dungeon, 2026-11-27)
    static unsigned gPakJump[32][32];   // gPakJump[i][j] = T^(2^i) aplicado al bit j (la columna j)
    static bool     gPakJumpReady = false;
    static unsigned PakMatApply(const unsigned* M, unsigned x) {
        unsigned y = 0;
        for (int j = 0; x; j++, x >>= 1) if (x & 1u) y ^= M[j];
        return y;
    }
    static void PakJumpInit() {
        for (int j = 0; j < 32; j++) { unsigned x = 1u << j; x ^= x << 13; x ^= x >> 17; x ^= x << 5; gPakJump[0][j] = x; }
        for (int i = 1; i < 32; i++)
            for (int j = 0; j < 32; j++) gPakJump[i][j] = PakMatApply(gPakJump[i - 1], gPakJump[i - 1][j]);
        gPakJumpReady = true;
    }
    // el estado del xorshift despues de 'steps' pasos
    static unsigned PakAdvance(unsigned s, unsigned steps) {
        if (!gPakJumpReady) PakJumpInit();
        for (int i = 0; steps; i++, steps >>= 1) if (steps & 1u) s = PakMatApply(gPakJump[i], s);
        return s;
    }
    // deja el flujo como si ya hubiera dado 'from' bytes
    static void PakFlowSeek(PakFlow* f, unsigned from) {
        const unsigned words = from / 4u;
        f->s = PakAdvance(f->s, words); f->n = words * 4u;
        for (unsigned r = from & 3u; r > 0; r--) PakFlowByte(f);   // (los bytes de la palabra que ya se usaron)
    }
    // lee un u32 LE del pak des-XOReando con el flujo (avanza 'pos')
    static unsigned PakReadU32(const unsigned char* d, unsigned* pos, PakFlow* f) {
        unsigned v = 0;
        for (int i = 0; i < 4; i++) {
            unsigned char b = (unsigned char)(d[*pos] ^ PakFlowByte(f));
            v |= ((unsigned)b) << (i * 8);
            (*pos)++;
        }
        return v;
    }

    void W3dPakRegister(const unsigned char* data, unsigned size) {
        gPakData = 0; gPakSize = 0; gPakSeed = 0; gPakToc.clear();
        static const unsigned char magic[8] = { 'W','3','D','P','A','K','1','\n' };
        if (!data || size < 16) { w3dLogfE("W3dPakRegistrar: pak vacio o corto"); return; }
        for (int i = 0; i < 8; i++)
            if (data[i] != magic[i]) { w3dLogfE("W3dPakRegistrar: magia invalida"); return; }
        unsigned seed = (unsigned)data[8] | ((unsigned)data[9] << 8) |
                           ((unsigned)data[10] << 16) | ((unsigned)data[11] << 24);
        // el TOC (cantidad + entradas) es UN flujo XOR continuo desde el byte 12
        PakFlow f; PakFlowInit(&f, seed ^ 0x544F4321u);
        unsigned pos = 12;
        unsigned count = PakReadU32(data, &pos, &f);
        if (count > 65535u) { w3dLogfE("W3dPakRegistrar: TOC invalido (cantidad)"); return; }
        std::vector<PakEntry> toc;
        for (unsigned i = 0; i < count; i++) {
            if (pos + 2 > size) { w3dLogfE("W3dPakRegistrar: TOC truncado"); return; }
            unsigned length = (unsigned)(unsigned char)(data[pos] ^ PakFlowByte(&f)); pos++;
            length |= ((unsigned)(unsigned char)(data[pos] ^ PakFlowByte(&f))) << 8; pos++;
            if (length == 0 || length > 1024u || pos + length + 8 > size) {
                w3dLogfE("W3dPakRegistrar: TOC invalido (nombre)"); return;
            }
            PakEntry e;
            e.name.reserve(length);
            for (unsigned k = 0; k < length; k++) {
                e.name += (char)(data[pos] ^ PakFlowByte(&f)); pos++;
            }
            e.off  = PakReadU32(data, &pos, &f);
            e.size = PakReadU32(data, &pos, &f);
            if (e.off > size || e.size > size - e.off) {
                w3dLogfE("W3dPakRegistrar: TOC invalido (offset/tamano de '%s')", e.name.c_str());
                return;
            }
            toc.push_back(e);
        }
        gPakData = data; gPakSize = size; gPakSeed = seed;
        gPakToc.swap(toc);
        gPakIndex.clear();
        for (size_t i = 0; i < gPakToc.size(); i++) gPakIndex.insert(std::make_pair(gPakToc[i].name, i));   // (el 1ro gana)
        w3dLogf("W3dPakRegistrar: pak de %u bytes con %u archivo(s)", size, count);
    }

    // la entrada del pak con ese nombre (comparado NORMALIZADO, como el resto del filesystem), o NULL. Sin descifrar nada
    static const PakEntry* PakLookup(const std::string& path) {
        if (!gPakData || gPakToc.empty() || path.empty()) return NULL;
        std::map<std::string, size_t>::const_iterator it = gPakIndex.find(Normalizes(path));
        return it == gPakIndex.end() ? NULL : &gPakToc[it->second];
    }
    // 'n' bytes desde 'from' de una entrada, des-XOReados: solo ese tramo (el flujo salta hasta 'from')
    static void PakDecrypt(const PakEntry& e, unsigned from, unsigned n, std::vector<unsigned char>& out) {
        out.resize(n);
        if (!n) return;
        PakFlow f;
        PakFlowInit(&f, gPakSeed ^ (e.off * 2654435761u) ^ e.size);
        if (from) PakFlowSeek(&f, from);
        const unsigned char* src = gPakData + e.off + from;
        for (unsigned k = 0; k < n; k++) out[k] = (unsigned char)(src[k] ^ PakFlowByte(&f));
    }
    // busca 'path' en el pak; si esta, lo copia des-XOReado a 'out'
    static bool PakFind(const std::string& path, std::vector<unsigned char>& out) {
        const PakEntry* e = PakLookup(path);
        if (!e) return false;
        PakDecrypt(*e, 0, e->size, out);
        return true;
    }

    bool ReadFileRange(const std::string& path, unsigned from, unsigned n, std::vector<unsigned char>& out) {
        out.clear();
        {
            std::string lib, ent;
            if (W3dSplitLibPath(path, &lib, &ent)) {
                W3dStore* a = LibStore(lib);
                if (a) return a->ReadRange(Normalizes(ent), from, n, out);
            }
        }
        // del PAK: solo el tramo pedido (antes se descifraba el archivo entero por cada tramo)
        if (gPakData) {
            const PakEntry* e = PakLookup(path);
            if (e) {
                if (from > e->size || e->size - from < n) return false;
                PakDecrypt(*e, from, n, out);
                return true;
            }
        }
        if (!gPakData && gMountedStore && gMountedStore->ReadRange(Normalizes(path), from, n, out)) return true;
        std::vector<unsigned char> all;
        if (!ReadFileBytes(path, all) || from > all.size() || all.size() - from < n) { out.clear(); return false; }
        out.assign(all.begin() + from, all.begin() + from + n);
        return true;
    }

    bool ReadFileBytes(const std::string& path, std::vector<unsigned char>& out) {
        out.clear();
        // UNA ENTRADA DE LIBRERIA ("lib:<nombre>/textures/x.png", ver W3dStore.h): la lee el
        // almacen de ESA libreria; sin almacen (el juego compilado), su copia empaquetada
        {
            std::string lib, ent;
            if (W3dSplitLibPath(path, &lib, &ent)) {
                W3dStore* a = LibStore(lib);
                if (a) {
                    if (a->Read(Normalizes(ent), out)) return true;
                    out.clear();
                    return false;
                }
                return ReadFileBytes(W3dLibPathPacked(lib, Normalizes(ent)), out);
            }
        }
        // LA RUTA NORMALIZADA (sin "." ni ".."). El pak y el AAssetManager buscan por
        // NOMBRE EXACTO: no existe un "directorio actual" que resuelva los ".." como
        // hace fopen. Un .mtl escribe sus texturas relativas al .obj
        // ("models/crash/../../textures/sombra_blob.png") y ese nombre no esta en
        // ningun indice -> adentro del APK la textura no cargaba y el quad salia
        // BLANCO (la sombra de Crash), aunque el PNG estuviera empaquetado.
        const std::string norm = Normalizes(path);
        // PRIMERO el pak embebido (si el juego se compilo con assets empaquetados);
        // si la ruta no esta adentro, se cae al filesystem real de siempre.
        if (gPakData && (PakFind(path, out) || (norm != path && PakFind(norm, out)))) return true;
        // SEGUNDO el CONTENEDOR montado (el .w3d abierto en el editor). Sus entradas
        // son rutas VIRTUALES relativas ("textures/pausa.png"): una ruta absoluta no
        // puede ser una entrada, asi que los assets externos caen igual al disco.
        // Este es el truco central del formato v4: montar el .w3d alcanza para que
        // texturas, fuentes, lua, .w3dui y GLB carguen de adentro sin tocar un solo
        // call site.
        if (gMountedStore) {
            std::string virt = Normalizes(path);
            if (gMountedStore->Read(virt, out)) return true;
            out.clear();   // el Leer fallido pudo dejar basura a medias
        }
    #ifdef __ANDROID__
        // ruta RELATIVA (ej. "res/..") = asset del APK; ABSOLUTA ("/storage/..") = archivo real
        if (!norm.empty() && norm[0] != '/' && gAssetMgr) {
            AAsset* a = AAssetManager_open(gAssetMgr, norm.c_str(), AASSET_MODE_BUFFER);
            if (!a) return false;
            off_t len = AAsset_getLength(a);
            const void* buf = AAsset_getBuffer(a);
            if (buf && len > 0) out.assign((const unsigned char*)buf, (const unsigned char*)buf + len);
            AAsset_close(a);
            return buf != 0;
        }
    #endif
        FILE* f = fopen(path.c_str(), "rb");
        if (!f) return false;
        fseek(f, 0, SEEK_END);
        long len = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (len < 0) { fclose(f); return false; }   // ftell miente con directorios/pipes: no es un archivo legible
        size_t rd = 0;
        if (len > 0) {
            out.resize((size_t)len);
            rd = fread(&out[0], 1, (size_t)len, f);
            out.resize(rd);
        }
        fclose(f);
        return rd == (size_t)len;   // lectura CORTA = fallo (antes devolvia true con datos truncados)
    }

    std::string ReadTextFile(const std::string& path, bool* ok) {
        std::vector<unsigned char> b;
        bool r = ReadFileBytes(path, b);
        if (ok) *ok = r;
        return r ? std::string(b.begin(), b.end()) : std::string();
    }

    bool ReplaceFile(const std::string& tmp, const std::string& dest) {
    #ifdef W3D_3DS
        // libctru borra el destino antes de reintentar un rename sobre un archivo existente.
        if (!FileExists(dest)) return rename(tmp.c_str(), dest.c_str()) == 0;
    #else
        if (rename(tmp.c_str(), dest.c_str()) == 0) return true;   // POSIX: atomico, pisa el destino
    #endif
        // este sistema no pisa un destino que ya existe: el viejo se corre, entra el nuevo, se borra el viejo
        const std::string bak = dest + ".bak";
        remove(bak.c_str());
        if (rename(dest.c_str(), bak.c_str()) != 0) return false;   // (no habia destino: fallo por otra cosa)
        if (rename(tmp.c_str(), dest.c_str()) != 0) { rename(bak.c_str(), dest.c_str()); return false; }
        remove(bak.c_str());
        return true;
    }

    bool WriteTextFile(const std::string& path, const std::string& data) {
        FILE* f = fopen(path.c_str(), "wb");
        if (!f) return false;
        size_t wr = data.empty() ? 0 : fwrite(data.data(), 1, data.size(), f);
        // el fclose HACE el flush: con un archivo mas chico que el buffer de stdio (4 KB) el
        // fwrite "entra" entero en el buffer y el disco lleno recien se ve al cerrar
        bool closed = (fclose(f) == 0);
        return closed && wr == data.size();   // escritura CORTA (disco lleno) = fallo
    }

    // ========================================================
    //  orden: carpetas primero, alfabetico case-insensitive
    // ========================================================
    static bool Lower(const DirEntry& a, const DirEntry& b) {
        const std::string& x = a.name; const std::string& y = b.name;
        size_t n = (x.size() < y.size()) ? x.size() : y.size();
        for (size_t i = 0; i < n; i++) {
            char cx = x[i], cy = y[i];
            if (cx >= 'A' && cx <= 'Z') cx = (char)(cx + 32);
            if (cy >= 'A' && cy <= 'Z') cy = (char)(cy + 32);
            if (cx != cy) return cx < cy;
        }
        return x.size() < y.size();
    }
    static void Sort(std::vector<DirEntry>& v) {
        std::sort(v.begin(), v.end(), Lower);   // una carpeta real (Descargas) puede tener miles de entradas
    }

    // ========================================================
    //  ListDir
    // ========================================================
    static bool ListDiskDir(const std::string& path, std::vector<DirEntry>& out, bool hidden) {
        out.clear();
        if (path.empty()) return false;

        std::vector<DirEntry> dirs, files;

    #if defined(_WIN32)
        std::error_code ec;
        if (!std::filesystem::is_directory(WPath(path), ec)) return false;
        std::filesystem::directory_iterator it(
            WPath(path), hidden ? std::filesystem::directory_options::none :
                std::filesystem::directory_options::skip_permission_denied, ec);
        if (ec) return false;
        for (; it != std::filesystem::directory_iterator(); it.increment(ec)) {
            if (ec) { if (hidden) return false; ec.clear(); continue; }
            // u8string() (UTF-8) en vez de generic_string(): este ULTIMO lanza system_error si el nombre
            // tiene caracteres fuera de la ANSI code page (cirilico/acentos) -> era el abort() al navegar.
            auto _u8 = it->path().filename().u8string(); // std::string (C++17) o std::u8string (C++20)
            std::string name(reinterpret_cast<const char*>(_u8.data()), _u8.size());
            if (name.empty() || name == "." || name == ".." || (!hidden && name[0] == '.')) continue;
            std::error_code ec2;
            DirEntry of; of.name = name; of.isDir = it->is_directory(ec2);
            (of.isDir ? dirs : files).push_back(of);
        }
        if (hidden && ec) return false;
    #else
        DIR* dir = OpenDirRobust(path);
        if (!dir) return false;
        int readError = 0;
        for (;;) {
            if (hidden) errno = 0;
            struct dirent* e = readdir(dir);
            if (!e) { if (hidden) readError = errno; break; }
    #if defined(W3D_SYMBIAN)
            // El <dirent.h> del SDK del N95 declara MAL d_name (apunta al
            // offset 8, que es un char* interno -> daba basura tipo "?bq").
            // El nombre real, inline y null-terminado, esta en el OFFSET 20
            // del struct. Verificado con volcado hex en el telefono:
            //   ino@0  namelen@4  ptr@8  ..  256@16  NOMBRE@20
            std::string name((const char*)e + 20);
    #else
            std::string name = e->d_name;
    #endif
            if (name.empty() || name == "." || name == ".." || (!hidden && name[0] == '.')) continue; // ocultos y . / ..
            DirEntry of; of.name = name; of.isDir = IsFolder(JoinPath(path, name));
            (of.isDir ? dirs : files).push_back(of);
        }
        closedir(dir);
        if (readError != 0) return false;
    #endif

        Sort(dirs);
        Sort(files);
        out.reserve(dirs.size() + files.size());
        for (size_t i = 0; i < dirs.size(); i++)  out.push_back(dirs[i]);
        for (size_t i = 0; i < files.size(); i++) out.push_back(files[i]);
        return true;
    }

    bool ListDir(const std::string& path, std::vector<DirEntry>& out) {
        return ListDiskDir(path, out, false);
    }

#if defined(__linux__) || defined(__ANDROID__) || defined(__APPLE__) || defined(__EMSCRIPTEN__)
    #define W3D_DISK_LINKS 1
#endif

    DiskStamp InspectDiskEntry(const std::string& path) {
        DiskStamp stamp;
#if defined(_WIN32)
        WIN32_FILE_ATTRIBUTE_DATA info;
        if (!GetFileAttributesExW(WPath(path).c_str(), GetFileExInfoStandard, &info) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE))) return stamp;
        stamp.kind = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? DiskStamp::Directory : DiskStamp::File;
        stamp.modified = ((unsigned long long)info.ftLastWriteTime.dwHighDateTime << 32) | info.ftLastWriteTime.dwLowDateTime;
        stamp.size = ((unsigned long long)info.nFileSizeHigh << 32) | info.nFileSizeLow;
#else
        struct stat info;
#if defined(W3D_DISK_LINKS)
        if (lstat(path.c_str(), &info) != 0) return stamp;
#else
        if (stat(path.c_str(), &info) != 0) return stamp;
#endif
        if (!S_ISREG(info.st_mode) && !S_ISDIR(info.st_mode)) return stamp;
        stamp.kind = S_ISDIR(info.st_mode) ? DiskStamp::Directory : DiskStamp::File;
        stamp.size = info.st_size;
        stamp.modified = (unsigned long long)info.st_mtime * 1000000000ULL;
#if defined(__APPLE__)
        stamp.modified += info.st_mtimespec.tv_nsec;
#elif defined(__ANDROID__) && !defined(__LP64__)
        stamp.modified += info.st_mtime_nsec;
#elif defined(__linux__) || defined(__EMSCRIPTEN__)
        stamp.modified += info.st_mtim.tv_nsec;
#endif
#endif
        return stamp;
    }

    bool DiskEntryExists(const std::string& path) {
#if defined(_WIN32)
        std::error_code error;
        return std::filesystem::exists(std::filesystem::symlink_status(WPath(path), error));
#elif defined(W3D_DISK_LINKS)
        struct stat info;
        return lstat(path.c_str(), &info) == 0;
#else
        return PathExists(path);
#endif
    }

    bool DiskCreateDirectory(const std::string& path) {
#if defined(_WIN32)
        std::error_code error;
        return std::filesystem::create_directory(WPath(path), error);
#else
        return mkdir(path.c_str(), 0777) == 0;
#endif
    }

    bool DiskEnsureDirectory(const std::string& path) {
        if (path.empty() || IsFolder(path)) return true;
        const std::string parent = ParentPath(path);
        if (parent == path || !DiskEnsureDirectory(parent)) return false;
        // Another writer may have created the directory after the first check.
        return DiskCreateDirectory(path) || IsFolder(path);
    }

    bool DiskRename(const std::string& from, const std::string& to) {
#if defined(_WIN32)
        return MoveFileW(WPath(from).c_str(), WPath(to).c_str()) != 0;
#else
        return !DiskEntryExists(to) && rename(from.c_str(), to.c_str()) == 0;
#endif
    }

#if !defined(_WIN32)
    static bool DiskRealDirectory(const std::string& path) {
#if defined(W3D_DISK_LINKS)
        struct stat info;
        return lstat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
#else
        return IsFolder(path);
#endif
    }
#endif

    bool DiskDelete(const std::string& path) {
#if defined(_WIN32)
        std::error_code error;
        return std::filesystem::remove_all(WPath(path), error) > 0 && !error;
#else
        if (!DiskRealDirectory(path)) return unlink(path.c_str()) == 0;
        std::vector<DirEntry> children;
        if (!ListDiskDir(path, children, true)) return false;
        for (size_t i = 0; i < children.size(); ++i)
            if (!DiskDelete(JoinPath(path, children[i].name))) return false;
        return rmdir(path.c_str()) == 0;
#endif
    }

    bool DiskDuplicate(const std::string& from, const std::string& to) {
#if defined(_WIN32)
        std::error_code error;
        const std::filesystem::path source = WPath(from), destination = WPath(to);
        const std::filesystem::file_status info = std::filesystem::symlink_status(source, error);
        if (error) return false;
        if (std::filesystem::is_symlink(info)) {
            std::filesystem::copy_symlink(source, destination, error);
            return !error;
        }
        if (!std::filesystem::is_directory(info)) return std::filesystem::copy_file(source, destination, error);
        if (!DiskCreateDirectory(to)) return false;
        std::filesystem::copy(source, destination,
            std::filesystem::copy_options::recursive | std::filesystem::copy_options::copy_symlinks, error);
        if (!error) return true;
        DiskDelete(to);
        return false;
#else
#if defined(W3D_DISK_LINKS)
        struct stat info;
        if (lstat(from.c_str(), &info) != 0) return false;
        if (S_ISLNK(info.st_mode)) {
            char link[PATH_MAX];
            const ssize_t n = readlink(from.c_str(), link, sizeof(link) - 1);
            if (n < 0 || n >= (ssize_t)sizeof(link) - 1) return false;
            link[n] = 0;
            return symlink(link, to.c_str()) == 0;
        }
        if (!S_ISREG(info.st_mode) && !S_ISDIR(info.st_mode)) return false;
#endif
        if (DiskRealDirectory(from)) {
            std::vector<DirEntry> children;
            if (!ListDiskDir(from, children, true) || !DiskCreateDirectory(to)) return false;
            for (size_t i = 0; i < children.size(); ++i) {
                const std::string& name = children[i].name;
                if (!DiskDuplicate(JoinPath(from, name), JoinPath(to, name))) {
                    DiskDelete(to);
                    return false;
                }
            }
            return true;
        }
        FILE* src = fopen(from.c_str(), "rb");
        if (!src) return false;
        const int fd = open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
        if (fd < 0) { fclose(src); return false; }
        FILE* dst = fdopen(fd, "wb");
        bool ok = dst != NULL;
        char block[16384];
        while (ok) {
            const size_t n = fread(block, 1, sizeof(block), src);
            if (n == 0) { ok = !ferror(src); break; }
            ok = fwrite(block, 1, n, dst) == n;
        }
        fclose(src);
        if (dst) { if (fclose(dst) != 0) ok = false; }
        else close(fd);
        if (!ok) unlink(to.c_str());
        return ok;
#endif
    }

    // ========================================================
    //  GetHomeDir
    // ========================================================
#if defined(__ANDROID__)
    static bool FolderLegible(const char* path) {
        DIR* d = opendir(path);
        if (!d) return false;
        closedir(d);
        return true;
    }
#endif
    std::string GetHomeDir() {
    #if defined(_WIN32)
        const char* up = std::getenv("USERPROFILE");
        if (up && *up) return Normalizes(up);
        return "C:/";
    #elif defined(W3D_SYMBIAN)
        if (IsFolder("E:/")) return "E:/"; // tarjeta de memoria del N95
        return "C:/";
    #elif defined(W3D_DREAMCAST)
        return "/ram";   // la Dreamcast: lo unico escribible es el disco en RAM (se pierde al apagar)
    #elif defined(W3D_3DS)
        return "sdmc:/";   // la tarjeta SD de la 3DS
    #elif defined(W3D_VITA)
        return "ux0:";   // la memoria de la Vita (la tarjeta, o la interna en los modelos que la traen)
    #elif defined(W3D_PSP)
        // el Memory Stick de la PSP; en la PSP Go, si el juego esta en su memoria interna (ef0:), esa: puede no tener
        // tarjeta
        char cwd[PATH_MAX];
        if (getcwd(cwd, sizeof(cwd)) && std::string(cwd).compare(0, 4, "ef0:") == 0) return "ef0:/";
        return "ms0:/";
    #elif defined(__ANDROID__)
        // almacenamiento COMPARTIDO del usuario (Descargas, DCIM, etc.), NO el
        // sandbox de la app. El permiso de lectura lo pide la app; sin permiso
        // el listado sale vacio.
        // Se mira que se pueda LEER (no solo que exista): sin tarjeta SD (el Galaxy Ace) /sdcard existe pero no se
        // puede listar, y el explorador quedaba en "/" sin nada a donde ir. Ahi, la carpeta de Whisk3D (la de la app:
        // siempre se lee y se escribe)
        if (FolderLegible("/storage/emulated/0")) return "/storage/emulated/0";
        if (FolderLegible("/sdcard")) return "/sdcard";
        if (!gUserDataDir.empty()) return gUserDataDir;
        return "/";
    #else
        const char* h = std::getenv("HOME");
        return (h && *h) ? Normalizes(h) : std::string("/");
    #endif
    }

    // carpeta de salida por defecto: en Android, Descargas (compartida, visible por USB);
    // en el resto, la carpeta del usuario. Symbian usa sus rutas fijas E:/whisk3d/* en el editor.
    std::string GetDefaultOutputDir() {
    #if defined(__ANDROID__)
        if (IsFolder("/storage/emulated/0/Download")) return "/storage/emulated/0/Download";
        if (IsFolder("/sdcard/Download")) return "/sdcard/Download";
        return GetHomeDir();
    #elif defined(W3D_3DS)
        if (!gUserDataDir.empty() && IsFolder(gUserDataDir)) return gUserDataDir;
        return GetHomeDir();
    #else
        return GetHomeDir();
    #endif
    }

    // es una CARPETA? (version publica de IsFolder). La usan los flujos de "elegir
    // carpeta de salida" para saber si lo que devolvio el explorador es un directorio
    // (hay que pegarle el nombre) o un archivo (se respeta tal cual).
    bool IsDir(const std::string& path) {
        if (path.empty()) return false;
        return IsFolder(path);
    }

    // existe un ARCHIVO en 'path'? (fopen: file-specific, no matchea carpetas). Se usa para
    // preguntar antes de sobrescribir (render/export).
    bool FileExists(const std::string& path) {
        if (path.empty()) return false;
        // UNA ENTRADA DE LIBRERIA: la mira el almacen de esa libreria (o su copia empaquetada)
        {
            std::string lib, ent;
            if (W3dSplitLibPath(path, &lib, &ent)) {
                W3dStore* a = LibStore(lib);
                if (a) return a->Exists(Normalizes(ent));
                return FileExists(W3dLibPathPacked(lib, Normalizes(ent)));
            }
        }
        // el CONTENEDOR montado cuenta como "existe": en el formato v4 la ruta de
        // un asset interno ES su nombre de entrada, y media docena de call sites
        // (la escena UI que se va a cargar, el icono del proyecto, el fallback de
        // rutas al abrir) preguntan por FileExists ANTES de leer. Sin esto un .w3d
        // v4 abriria "sin las escenas" aunque el zip las tenga.
        if (gMountedStore && gMountedStore->Exists(Normalizes(path))) return true;
        // ...y por el MISMO motivo cuentan el PAK embebido y los assets del APK:
        // ReadFileBytes los resuelve, pero FileExists caia derecho al fopen y
        // devolvia false. En Android eso hacia que el juego se saltara TODO lo que
        // se consulta ANTES de leer (la escena de UI, el .mtl de cada .obj, los
        // sidecars): la app abria con media escena o directamente en negro.
        const std::string normEx = Normalizes(path);   // ver ReadFileBytes: el indice no resuelve ".."
        if (gPakData && PakLookup(path)) return true;   // (el indice: sin descifrar el archivo para saber que esta)
    #ifdef __ANDROID__
        // ruta RELATIVA = asset del APK (mismo criterio que ReadFileBytes). Si no
        // esta ahi se sigue probando con fopen: puede ser un archivo del sandbox.
        if (!normEx.empty() && normEx[0] != '/' && gAssetMgr) {
            AAsset* a = AAssetManager_open(gAssetMgr, normEx.c_str(), AASSET_MODE_UNKNOWN);
            if (a) { AAsset_close(a); return true; }
        }
    #endif
        FILE* f = fopen(path.c_str(), "rb");
        if (f) { fclose(f); return true; }
        return false;
    }

    // ========================================================
    //  GetBookmarks
    // ========================================================
    //esto NO tendria que estar en el CORE de whisk3D. se va a quitar! si sos programador.. no lo uses
    void GetBookmarks(std::vector<Bookmark>& out) {
        out.clear();
        Bookmark home; home.name = "Home"; home.path = GetHomeDir();
        out.push_back(home);

    #if defined(_WIN32)
        // Enumerate assigned letters without opening media in card readers or optical drives.
        const DWORD drives = GetLogicalDrives();
        for (char d = 'C'; d <= 'Z'; d++) {
            if (!(drives & (1u << (d - 'A')))) continue;
            Bookmark b;
            b.name = std::string(1, d) + ":";
            b.path = b.name + "/";
            out.push_back(b);
        }
    #elif defined(W3D_SYMBIAN)
        // Symbian (N95): SOLO las unidades de usuario: C (telefono) y E
        // (tarjeta). D=RAM, Z=ROM y demas drives de sistema NO se muestran.
        // tengo que ver si en el n8 que tiene como 3 memorias esto afecta
        const char syms[] = { 'C', 'E', 0 };
        for (int i = 0; syms[i]; i++) {
            std::string root = std::string(1, syms[i]) + ":/";
            if (PathExists(root)) {
                Bookmark b; b.name = std::string(1, syms[i]) + ":"; b.path = root;
                out.push_back(b);
            }
        }
    #else
        // Linux / Android: carpetas tipicas del usuario + la raiz
        std::string h       = GetHomeDir();
        const char* names[] = { "Desktop", "Documents", "Downloads", "Pictures", "Music", "Videos" };
        for (int i = 0; i < 6; i++) {
            std::string p = JoinPath(h, names[i]);
            if (IsFolder(p)) { Bookmark b; b.name = names[i]; b.path = p; out.push_back(b); }
        }
        Bookmark br;
    #ifdef W3D_3DS
        br.name = "SD"; br.path = h;
    #else
        br.name = "/"; br.path = "/";
    #endif
        out.push_back(br);
    #endif

        // === bookmarks del USUARIO (los del "+"), persistidos en GetResDir()/bookmarks.txt === (esto se va a quitar)
        {
            std::string bmFile = GetUserDataDir() + "/bookmarks.txt";
            FILE* f = fopen(bmFile.c_str(), "r");
            if (f) {
                char line[1024];
                while (fgets(line, sizeof(line), f)) {
                    std::string s(line);
                    while (!s.empty() && (s[s.size()-1] == '\n' || s[s.size()-1] == '\r')) s.erase(s.size()-1);
                    size_t t = s.find('\t');
                    if (s.empty() || t == std::string::npos) continue;
                    Bookmark b; b.name = s.substr(0, t); b.path = s.substr(t + 1); b.user = true;
                    out.push_back(b);
                }
                fclose(f);
            }
        }
    }

    // guarda en disco SOLO los bookmarks con user==true (Home/drives/carpetas se regeneran). (esto se va a quitar)
    void SaveUserBookmarks(const std::vector<Bookmark>& all) {
        std::string bmFile = GetUserDataDir() + "/bookmarks.txt";
        FILE* f = fopen(bmFile.c_str(), "w");
        if (!f) return;
        for (size_t i = 0; i < all.size(); i++) {
            if (!all[i].user) continue;
            fprintf(f, "%s\t%s\n", all[i].name.c_str(), all[i].path.c_str());
        }
        fclose(f);
    }
}

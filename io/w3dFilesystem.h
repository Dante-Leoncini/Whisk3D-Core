#pragma once

#include <string>
#include <vector>

// (Windows: windows.h define ReplaceFile como macro -ReplaceFileA/W-: la de aca es otra, la del motor)
#ifdef ReplaceFile
#undef ReplaceFile
#endif
namespace w3dFileSystem {
    // Inicializa rutas globales
    void Init();

    // rutas cacheadas
    const std::string& GetResDir();

    // ------------------------------------------------------------------
    //  Lectura / escritura de archivos UNIFICADA (una sola API para todas
    //  las plataformas; el editor y el Core la usan en vez de fopen/ifstream
    //  sueltos). En Android, si la ruta es RELATIVA lee del APK (AAssetManager,
    //  NO SDL); si es ABSOLUTA o en otra plataforma, abre el archivo real.
    // ------------------------------------------------------------------

    // Android: la capa de plataforma pasa UNA vez el AAssetManager del NDK para
    // poder leer del APK. No-op en el resto de plataformas. void* = no exponer tipos Android.
    void SetAssetManager(void* assetManager);

    // ------------------------------------------------------------------
    //  PAK embebido (juegos compilados con "Assets: Empaquetados"): el editor
    //  genera un pak.cpp (un array de bytes C con TODOS los archivos del juego)
    //  y el main generado lo registra aca ANTES de cargar nada. ReadFileBytes
    //  busca PRIMERO en el pak (por ruta relativa normalizada, ej "menu.w3dui"
    //  o "assets/pausa.png") y cae al filesystem real si no esta.
    //
    //  FORMATO (lo escribe WritePak en main/io/CompileGame.cpp; mantener
    //  en sincronia):
    //    [0..7]   magia "W3DPAK1\n" (en claro)
    //    [8..11]  u32 LE semilla (en claro; derivada del nombre del juego)
    //    [12..]   u32 cantidad + TOC { u16 largoNombre, nombre, u32 offset,
    //             u32 tamano } -> UN flujo XOR con semilla ^ 0x544F4321
    //    [datos]  cada archivo con su flujo XOR propio:
    //             semilla ^ (offset * 2654435761u) ^ tamano
    //  HONESTO: el XOR es OFUSCACION anti-curiosos (que un editor de texto o
    //  un unzip no muestre los assets tal cual), NO criptografia: la semilla
    //  viaja en el mismo binario. No proteje contra alguien decidido.
    //
    //  'datos' debe seguir vivo mientras corra el juego (es el array estatico
    //  del pak.cpp generado). Un pak invalido se ignora con log (se cae al
    //  filesystem real, como si no hubiera pak).
    void W3dPakRegister(const unsigned char* data, unsigned size);

    // Lee un archivo entero a memoria. Devuelve false si no se pudo abrir/leer.
    bool ReadFileBytes(const std::string& path, std::vector<unsigned char>& out);
    // 'n' bytes desde 'desde' del archivo (mismo orden de busqueda que ReadFileBytes). Del contenedor montado o de
    // una libreria: SOLO esos bytes (un fseek en el zip); del pak o del disco, el archivo entero y el recorte
    bool ReadFileRange(const std::string& path, unsigned from, unsigned n, std::vector<unsigned char>& out);
    // Lee un archivo de texto entero. 'ok' (opcional) queda en false si fallo.
    std::string ReadTextFile(const std::string& path, bool* ok = 0);
    // Escribe/crea un archivo de texto (trunca). false si no se pudo.
    bool WriteTextFile(const std::string& path, const std::string& data);
    // REEMPLAZA 'dest' por 'tmp' (un archivo ya escrito entero, en la MISMA carpeta: el temporal de un guardado).
    // En POSIX es un rename atomico que pisa el destino; Windows, Symbian y la 3DS no pisan un destino que ya existe:
    // ahi el viejo se corre a <dest>.bak, entra el nuevo y recien entonces se borra el viejo (si el nuevo no entra,
    // el viejo vuelve a su lugar). false = no se pudo: 'tmp' queda y lo borra quien llama.
    bool ReplaceFile(const std::string& tmp, const std::string& dest);

    // Carpeta ESCRIBIBLE de datos del usuario (config/bookmarks). En Android el
    // GetResDir es el APK (solo lectura); la plataforma setea aca una ruta escribible
    // (SDL_GetPrefPath). Si no se setea, cae en GetResDir (PC portable). Se guarda SIN la barra del final (la de
    // SDL_GetPrefPath): quien la usa le suma "/config.ini", y "sdmc:/3ds/Whisk3D//config.ini" la 3DS no lo abre.
    void SetUserDataDir(const std::string& dir);
    const std::string& GetUserDataDir();

    // salida por defecto (render/export) que setea la plataforma. En Android API>=30 (scoped storage) es el dir
    // externo PROPIO de la app (SDL_AndroidGetExternalStoragePath), unico escribible por fopen sin permisos.

    // ------------------------------------------------------------------
    //  Navegacion de archivos (la usa el File browser compartido). El
    //  backend es por plataforma: PC/escritorio = std::filesystem; Symbian
    //  (cuando se porte) = RDir. Las rutas usan '/' como separador.
    // ------------------------------------------------------------------
    struct DirEntry {
        std::string name;
        bool isDir;
    };

    // lista 'path' en 'out' (carpetas primero, alfabetico). false si no se pudo.
    bool ListDir(const std::string& path, std::vector<DirEntry>& out);

    // carpeta del usuario (HOME / USERPROFILE) como punto de partida
    std::string GetHomeDir();

    // carpeta de SALIDA por defecto (donde caen render/export si el usuario no elige otra).
    // Android: /storage/emulated/0/Download (Descargas). Resto: GetHomeDir.
    std::string GetDefaultOutputDir();

    // true si existe un ARCHIVO en 'path' (para preguntar antes de sobrescribir render/export).
    // Directory polling. Links, special files and missing paths have kind Missing.
    struct DiskStamp {
        enum Kind { Missing, File, Directory };
        Kind kind;
        unsigned long long modified, size;
        DiskStamp() : kind(Missing), modified(0), size(0) {}
        bool operator==(const DiskStamp& other) const {
            return kind == other.kind && modified == other.modified && size == other.size;
        }
    };
    DiskStamp InspectDiskEntry(const std::string& path);
    bool DiskEntryExists(const std::string& path);
    bool DiskCreateDirectory(const std::string& path);
    bool DiskEnsureDirectory(const std::string& path);
    bool DiskRename(const std::string& from, const std::string& to);
    bool DiskDuplicate(const std::string& from, const std::string& to);
    bool DiskDelete(const std::string& path);
    bool FileExists(const std::string& path);

    // true si 'path' es una CARPETA existente. Lo usan los flujos de "elegir carpeta de
    // salida": el explorador puede devolver una carpeta (hay que pegarle nombre+extension)
    // o un archivo existente (se respeta tal cual, sobrescribir).
    bool IsDir(const std::string& path);

    // Incluye unidades como C:/ y los volúmenes sdmc:/ y romfs:/ de la 3DS.
    bool IsAbsolutePath(const std::string& path);

    // accesos rapidos del panel lateral (Home, Escritorio, Documentos, unidades)
    //esto lo voy a quitar y mover a Whisk3D editor... es que en realidad es algo del editor 3D. no hace falta un
    //bookmak en un juego por ejemplo
    struct Bookmark {
        std::string name;
        std::string path;
        bool user;   // true = lo agrego el usuario (con "+") -> se PERSISTE en bookmarks.txt
        Bookmark() : user(false) {}
    };

    void GetBookmarks(std::vector<Bookmark>& out); // auto (Home/drives) + los del usuario
    // guarda los bookmarks con user==true en disco (GetResDir()/bookmarks.txt). Lo llaman el
    // "+" y el "-" del explorador para que queden persistidos entre sesiones.
    void SaveUserBookmarks(const std::vector<Bookmark>& all);

    // helpers de ruta (no tocan disco)
    std::string ParentPath(const std::string& path); // sube un nivel
    std::string JoinPath(const std::string& dir, const std::string& name);
    std::string AbsoluteDiskPath(const std::string& path);
    // A path relative to the base directory, or the original absolute path
    // when the two locations have different volumes or network shares.
    std::string RelativeDiskPath(const std::string& path, const std::string& base);
}

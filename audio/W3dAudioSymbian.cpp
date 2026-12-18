// ============================================================================
//  Backend de salida Symbian (N95): CMdaAudioOutputStream en su propio hilo, con
//  doble-buffer. Cada vez que el stream copio un buffer, mezclamos el siguiente con
//  el mixer del Core (W3dAudioMix) y lo escribimos. Modelo tomado de la demo de audio
//  del port de Quake III (q3rev: audiostream.cpp), que anda en el telefono.
//
//  Exclusion con el hilo principal (play/stop de voces) via RMutex.
//
//  .mmp: agregar  LIBRARY mediaclientaudiostream.lib euser.lib  (CMdaAudioOutputStream +
//  RThread/RMutex). Compilar este archivo solo con -DW3D_ENABLE_AUDIO.
// ============================================================================
#if defined(W3D_ENABLE_AUDIO) && defined(W3D_SYMBIAN)

#include "W3dAudio.h"
#include "W3dAudioBackend.h"   // contrato con el dispatcher: firma verificada al compilar
#include <algorithm>
#include <e32base.h>
#include <e32std.h>
#include <MdaAudioOutputStream.h>
#include <mda/common/audio.h>

namespace w3dEngine {

static RThread s_thread;
static RMutex  s_mutex;
static TBool   s_running = EFalse;
static volatile TInt s_stop = 0;
static TInt    s_rate = 22050;

// doble buffer estatico: 1024 frames stereo 16-bit (~46 ms @ 22050)
static const TInt KBufBytes = 4096;
static TUint8  s_buf[2][KBufBytes];
static TInt    s_bufIdx = 0;
static TUint s_submittedBytes = 0, s_pendingBytes = 0, s_pendingTick = 0;

// The stream's BufferCopied callback acknowledges a copy, not playback.
// Interpolate from its hardware byte counter between feedback samples.
static TUint QueuedBytes(TUint now) {
#ifdef __WINS__
    const double ticksPerSecond = 200.0;
#else
    const double ticksPerSecond = 1000.0;
#endif
    const double played = (now - s_pendingTick) * (double)s_rate * 4.0 / ticksPerSecond;
    return played >= s_pendingBytes ? 0 : s_pendingBytes - (TUint)played;
}

class CW3dAudioStream : public CBase, public MMdaAudioOutputStreamCallback {
public:
    static CW3dAudioStream* NewL(TInt aRate);
    ~CW3dAudioStream();
    void MaoscOpenComplete(TInt aError);
    void MaoscBufferCopied(TInt aError, const TDesC8& aBuffer);
    void MaoscPlayComplete(TInt aError);
    void WriteNext();
private:
    void ConstructL();
    TInt iRate;
    CMdaAudioOutputStream* iStream;
    TMdaAudioDataSettings  iSettings;
    TPtrC8 iDes;
};

CW3dAudioStream* CW3dAudioStream::NewL(TInt aRate) {
    CW3dAudioStream* self = new (ELeave) CW3dAudioStream();
    self->iRate = aRate;
    CleanupStack::PushL(self);
    self->ConstructL();
    CleanupStack::Pop();
    return self;
}
void CW3dAudioStream::ConstructL() {
    iStream = CMdaAudioOutputStream::NewL(*this);
    iStream->Open(&iSettings);
}
CW3dAudioStream::~CW3dAudioStream() { delete iStream; }

void CW3dAudioStream::MaoscOpenComplete(TInt aError) {
    if (aError != KErrNone) { CActiveScheduler::Stop(); return; }   // sin stream no hay quien vea s_stop: cortar el hilo ya
    TInt sr = TMdaAudioDataSettings::ESampleRate22050Hz;
    if      (iRate == 8000)  sr = TMdaAudioDataSettings::ESampleRate8000Hz;
    else if (iRate == 11025) sr = TMdaAudioDataSettings::ESampleRate11025Hz;
    else if (iRate == 12000) sr = TMdaAudioDataSettings::ESampleRate12000Hz;
    else if (iRate == 16000) sr = TMdaAudioDataSettings::ESampleRate16000Hz;   // (el mixer a 16 kHz de la demo del N95)
    else if (iRate == 24000) sr = TMdaAudioDataSettings::ESampleRate24000Hz;
    else if (iRate == 32000) sr = TMdaAudioDataSettings::ESampleRate32000Hz;
    else if (iRate == 44100) sr = TMdaAudioDataSettings::ESampleRate44100Hz;
    else if (iRate == 48000) sr = TMdaAudioDataSettings::ESampleRate48000Hz;
    iStream->SetAudioPropertiesL(sr, TMdaAudioDataSettings::EChannelsStereo);
    iStream->SetVolume(iStream->MaxVolume());
    iStream->SetPriority(EMdaPriorityMax, EMdaPriorityPreferenceTimeAndQuality);
    WriteNext();
    WriteNext(); // encolar dos buffers para arrancar sin cortes
}
void CW3dAudioStream::MaoscBufferCopied(TInt aError, const TDesC8&) {
    if (aError != KErrNone) { CActiveScheduler::Stop(); return; }   // idem: si la cadena se corta, Shutdown no puede colgarse
    WriteNext();
}
void CW3dAudioStream::MaoscPlayComplete(TInt) {}

void CW3dAudioStream::WriteNext() {
    if (s_stop) { CActiveScheduler::Stop(); return; } // shutdown limpio: cortamos el pump
    TUint8* buf = s_buf[s_bufIdx];
    s_bufIdx ^= 1;
    const TUint played = (TUint)iStream->GetBytes();
    const TUint now = User::NTickCount();
    s_mutex.Wait();
    const TUint queued = s_submittedBytes - played;
    // Unsigned subtraction also handles the hardware counter wrapping.
    // If a stream reset leaves the counter temporarily unusable, retain a
    // bounded estimate until hardware feedback becomes valid again.
    s_pendingBytes = queued <= (TUint)s_rate * 4u * 10u
        ? queued : (std::min)(QueuedBytes(now), (TUint)KBufBytes);
    s_pendingBytes += KBufBytes;
    s_pendingTick = now;
    s_submittedBytes += KBufBytes;
    W3dAudioMix((short*)buf, KBufBytes / 4);
    s_mutex.Signal();
    iDes.Set(buf, KBufBytes);
    TRAP_IGNORE(iStream->WriteL(iDes));
}

static CW3dAudioStream* s_streamObj = 0;
static TInt AudioThreadFunc(TAny*) {
    CTrapCleanup* cleanup = CTrapCleanup::New();
    if (!cleanup) return KErrNoMemory;
    CActiveScheduler* sched = new CActiveScheduler;
    if (sched) {
        CActiveScheduler::Install(sched);
        TRAP_IGNORE(s_streamObj = CW3dAudioStream::NewL(s_rate));
        CActiveScheduler::Start(); // corre hasta que WriteNext haga ::Stop()
        delete s_streamObj; s_streamObj = 0;
        CActiveScheduler::Install(NULL);
        delete sched;
    }
    delete cleanup;
    return KErrNone;
}

bool W3dAudioBackendInit(int rate) {
    s_rate = rate; s_stop = 0; s_bufIdx = 0;
    s_submittedBytes = s_pendingBytes = 0;
    s_pendingTick = User::NTickCount();
    if (s_mutex.CreateLocal() != KErrNone) return false;
    _LIT(KName, "W3dAudioThread");
    if (s_thread.Create(KName, AudioThreadFunc, 32768, NULL, NULL) != KErrNone) {
        s_mutex.Close();
        return false;
    }
    s_thread.Resume();
    s_running = ETrue;
    return true;
}

void W3dAudioBackendShutdown() {
    if (!s_running) return;
    s_stop = 1;
    // espera a que el hilo termine solo (WriteNext -> ::Stop -> return), pero no para siempre: con la app al fondo
    // (cerrada desde el administrador de tareas) el sistema puede haberle sacado la salida de audio y el siguiente
    // MaoscBufferCopied no llega nunca; la app quedaba colgada al cerrar. Al segundo, el hilo se mata
    TRequestStatus st;
    s_thread.Logon(st);
    RTimer clock;
    if (clock.CreateLocal() == KErrNone) {
        TRequestStatus expired;
        clock.After(expired, 1000000);
        User::WaitForRequest(st, expired);
        if (st == KRequestPending) {
            s_thread.LogonCancel(st);
            User::WaitForRequest(st);
            s_thread.Kill(KErrNone);
        } else {
            clock.Cancel();
            User::WaitForRequest(expired);
        }
        clock.Close();
    } else {
        User::WaitForRequest(st);
    }
    s_thread.Close();
    s_mutex.Close();
    s_running = EFalse;
}

void W3dAudioBackendLock()   { s_mutex.Wait(); }
void W3dAudioBackendUnlock() { s_mutex.Signal(); }
double W3dAudioBackendQueuedSeconds() {
    return (double)QueuedBytes(User::NTickCount()) / (s_rate * 4.0);
}

} // namespace w3dEngine

#endif // W3D_ENABLE_AUDIO && W3D_SYMBIAN

/* test/ddraw_test.dll only: mutes this process's sound (its audio session), so the
 * games running on the hidden desktop make no noise. Done on its own thread with
 * its own COM apartment, away from the game's. */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>

DEFINE_GUID(T_CLSID_MMDeviceEnumerator, 0xBCDE0395, 0xE52F, 0x467C, 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E);
DEFINE_GUID(T_IID_IMMDeviceEnumerator, 0xA95664D2, 0x9614, 0x4F35, 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6);
DEFINE_GUID(T_IID_IAudioSessionManager, 0xBFA971F1, 0x4D5E, 0x40BB, 0x93, 0x5E, 0x96, 0x70, 0x39, 0xBF, 0xBE, 0xE6);

static DWORD WINAPI mute_thread(void *unused) {
    IMMDeviceEnumerator *en = NULL;
    IMMDevice *dev = NULL;
    IAudioSessionManager *mgr = NULL;
    ISimpleAudioVolume *vol = NULL;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (SUCCEEDED(CoCreateInstance(&T_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &T_IID_IMMDeviceEnumerator, (void **)&en)) &&
        SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, eRender, eConsole, &dev)) &&
        SUCCEEDED(IMMDevice_Activate(dev, &T_IID_IAudioSessionManager, CLSCTX_ALL, NULL, (void **)&mgr)) &&
        SUCCEEDED(IAudioSessionManager_GetSimpleAudioVolume(mgr, NULL, FALSE, &vol))) {
        ISimpleAudioVolume_SetMute(vol, TRUE, NULL);
        ISimpleAudioVolume_SetMasterVolume(vol, 0.0f, NULL);
    }
    if (vol) ISimpleAudioVolume_Release(vol);
    if (mgr) IAudioSessionManager_Release(mgr);
    if (dev) IMMDevice_Release(dev);
    if (en) IMMDeviceEnumerator_Release(en);
    CoUninitialize();
    return 0;
}

void test_mute(void) {
    HANDLE t = CreateThread(NULL, 0, mute_thread, NULL, 0, NULL);
    if (t) { WaitForSingleObject(t, 3000); CloseHandle(t); }
}

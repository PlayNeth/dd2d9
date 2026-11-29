// ddtest: a mouse read through DirectInput 8 (its headers apart from DirectInput 7's, which
// the other files use: ddtest.h).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>

void Pump();  // (ddtest.cpp)

// As ReadMouseMoves (ddtest.cpp), through IDirectInput8 and IDirectInputDevice8: 64 moves of a
// pixel to the right, sent as a 1000 Hz mouse sends them, read through a buffer of 16
// entries. E_FAIL: no DirectInput 8 mouse.
HRESULT ReadMouseMoves8(HWND hwnd, int* entries, LONG* x) {
    *entries = 0;
    *x = 0;
    HRESULT hr = E_FAIL;
    IDirectInput8A* di = nullptr;
    IDirectInputDevice8A* dev = nullptr;
    if (FAILED(DirectInput8Create(GetModuleHandleA(nullptr), 0x0800, IID_IDirectInput8A, reinterpret_cast<void**>(&di), nullptr)))
        return hr;
    if (SUCCEEDED(di->CreateDevice(GUID_SysMouse, &dev, nullptr))) {
        dev->SetDataFormat(&c_dfDIMouse2);
        dev->SetCooperativeLevel(hwnd, DISCL_NONEXCLUSIVE | DISCL_FOREGROUND);
        DIPROPDWORD p = {};
        p.diph.dwSize = sizeof(p);
        p.diph.dwHeaderSize = sizeof(DIPROPHEADER);
        p.diph.dwHow = DIPH_DEVICE;
        p.dwData = 16;
        dev->SetProperty(DIPROP_BUFFERSIZE, &p.diph);
        SetForegroundWindow(hwnd);
        Pump();
        dev->Acquire();
        DWORD flush = INFINITE;
        dev->GetDeviceData(sizeof(DIDEVICEOBJECTDATA), nullptr, &flush, 0);
        for (int i = 0; i < 64; i++) {
            INPUT in = {};
            in.type = INPUT_MOUSE;
            in.mi.dx = 1;
            in.mi.dwFlags = MOUSEEVENTF_MOVE;
            SendInput(1, &in, sizeof(in));
            Sleep(1);
        }
        for (int i = 0; i < 5; i++) {
            Pump();
            Sleep(20);
        }
        DIDEVICEOBJECTDATA d[16];  // (20 bytes each: DirectInput 8's)
        DWORD n = 16;
        hr = dev->GetDeviceData(sizeof(DIDEVICEOBJECTDATA), d, &n, 0);
        for (DWORD i = 0; SUCCEEDED(hr) && i < n; i++)
            if (d[i].dwOfs == DIMOFS_X) {
                ++*entries;
                *x += LONG(d[i].dwData);
            }
        dev->Unacquire();
        dev->Release();
    }
    di->Release();
    return hr;
}

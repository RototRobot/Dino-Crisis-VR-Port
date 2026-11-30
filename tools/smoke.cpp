// Smoke test: load the proxy, create a device on a hidden window, draw TL quads through
// UP and VB paths, Present a few frames with capture_frame set.
#include <windows.h>
#include <d3d9.h>
#include <cstdio>
#include <cstdlib>
struct V { float x,y,z,rhw; DWORD c,s; float u,v; };
int main(int argc, char** argv) {
    HMODULE m = LoadLibraryA(argv[1]);
    if (!m) { printf("load failed %lu\n", GetLastError()); return 1; }
    auto create = (IDirect3D9*(WINAPI*)(UINT))GetProcAddress(m, "Direct3DCreate9");
    IDirect3D9* d3d = create(D3D_SDK_VERSION);
    HWND w = CreateWindowA("STATIC", "smoke", WS_OVERLAPPEDWINDOW, 0,0,320,240, 0,0,0,0);
    D3DPRESENT_PARAMETERS pp = {}; pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.BackBufferFormat = D3DFMT_UNKNOWN; pp.hDeviceWindow = w;
    IDirect3DDevice9* dev = nullptr;
    HRESULT hr = d3d->CreateDevice(0, D3DDEVTYPE_HAL, w, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
    printf("CreateDevice %08lx %p\n", hr, dev); if (!dev) return 2;
    V q[4] = {{10,10,0.5f,1,0xffff0000,0,0,0},{100,10,0.5f,1,0xff00ff00,0,1,0},{10,100,0.5f,1,0xff0000ff,0,0,1},{100,100,0.5f,1,0xffffffff,0,1,1}};
    IDirect3DVertexBuffer9* vb = nullptr;
    dev->CreateVertexBuffer(sizeof(q), D3DUSAGE_WRITEONLY|D3DUSAGE_DYNAMIC, 0x1C4, D3DPOOL_DEFAULT, &vb, nullptr);
    IDirect3DSurface9* bb = nullptr; dev->GetRenderTarget(0, &bb);
    IDirect3DTexture9* rtt = nullptr; dev->CreateTexture(640, 480, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rtt, nullptr);
    IDirect3DSurface9* rts = nullptr; rtt->GetSurfaceLevel(0, &rts);
    IDirect3DTexture9* rtt2 = nullptr; dev->CreateTexture(640, 480, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rtt2, nullptr);
    IDirect3DSurface9* rts2 = nullptr; rtt2->GetSurfaceLevel(0, &rts2);
    V tri[3] = {{10,10,0.5f,0.5f,0xffff0000,0,0,0},{600,10,0.5f,0.5f,0xff00ff00,0,1,0},{10,470,0.5f,0.9f,0xff0000ff,0,0,1}};
    int frames = argc > 2 ? atoi(argv[2]) : 5;
    int pace = argc > 3 ? atoi(argv[3]) : 0;  // ms per frame, like the game's 30 fps
    for (int f = 0; f < frames; ++f) {
        dev->SetRenderTarget(0, (f & 1) ? rts2 : rts);
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1, 0); dev->BeginScene(); dev->SetFVF(0x1C4);
        dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri, sizeof(V));
        DWORD sc = 7; dev->GetRenderState(D3DRS_SCISSORTESTENABLE, &sc); if (f == 0) printf("scissor after stereo draw: %lu\n", sc);
        dev->SetRenderTarget(0, bb);
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
        void* p; vb->Lock(0, 0, &p, D3DLOCK_DISCARD); memcpy(p, q, sizeof(q)); vb->Unlock();
        dev->SetStreamSource(0, vb, 0, sizeof(V)); dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, 0, 2);
        dev->EndScene();
        if (f % 2) { IDirect3DSwapChain9* sc; dev->GetSwapChain(0, &sc); sc->Present(0,0,0,0,0); sc->Release(); } else dev->Present(0,0,0,0);
        if (pace) Sleep(pace);
    }
    IDirect3D9* back = nullptr; dev->GetDirect3D(&back); printf("GetDirect3D same=%d\n", back == d3d); back->Release();
    rts2->Release(); rtt2->Release(); rts->Release(); rtt->Release(); bb->Release();
    vb->Release(); printf("dev release %lu\n", dev->Release()); printf("d3d release %lu\n", d3d->Release());
    return 0;
}

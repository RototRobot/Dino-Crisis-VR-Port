#include "vb_shadow.h"
#include "../common/log.h"

#include <windows.h>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace dcvr
{
    namespace
    {
        struct Shadow
        {
            std::vector<uint8_t> data;
            uint8_t* lockPtr = nullptr;
            UINT lockOffset = 0;
            UINT lockSize = 0;
        };

        // IUnknown (3) + IDirect3DResource9 (8), then Lock, Unlock, GetDesc.
        const int kRelease = 2;
        const int kLock = 11;
        const int kUnlock = 12;

        typedef ULONG(STDMETHODCALLTYPE* ReleaseFn)(IDirect3DVertexBuffer9*);
        typedef HRESULT(STDMETHODCALLTYPE* LockFn)(IDirect3DVertexBuffer9*, UINT, UINT, void**, DWORD);
        typedef HRESULT(STDMETHODCALLTYPE* UnlockFn)(IDirect3DVertexBuffer9*);

        ReleaseFn g_release = nullptr;
        LockFn g_lock = nullptr;
        UnlockFn g_unlock = nullptr;
        void** g_vtable = nullptr;

        CRITICAL_SECTION g_cs;
        std::unordered_map<IDirect3DVertexBuffer9*, Shadow>* g_shadows = nullptr;

        ULONG STDMETHODCALLTYPE ReleaseHook(IDirect3DVertexBuffer9* self)
        {
            ULONG left = g_release(self);
            if (left == 0)
            {
                EnterCriticalSection(&g_cs);
                g_shadows->erase(self);
                LeaveCriticalSection(&g_cs);
            }
            return left;
        }

        HRESULT STDMETHODCALLTYPE LockHook(IDirect3DVertexBuffer9* self, UINT offset, UINT size,
                                           void** data, DWORD flags)
        {
            HRESULT hr = g_lock(self, offset, size, data, flags);
            if (SUCCEEDED(hr) && data && *data)
            {
                EnterCriticalSection(&g_cs);
                auto it = g_shadows->find(self);
                if (it != g_shadows->end())
                {
                    Shadow& s = it->second;
                    UINT total = (UINT)s.data.size();
                    if (offset > total)
                        offset = total;
                    if (size == 0 || offset + size > total)
                        size = total - offset;
                    s.lockPtr = (uint8_t*)*data;
                    s.lockOffset = offset;
                    s.lockSize = size;
                }
                LeaveCriticalSection(&g_cs);
            }
            return hr;
        }

        HRESULT STDMETHODCALLTYPE UnlockHook(IDirect3DVertexBuffer9* self)
        {
            EnterCriticalSection(&g_cs);
            auto it = g_shadows->find(self);
            if (it != g_shadows->end() && it->second.lockPtr)
            {
                Shadow& s = it->second;
                memcpy(s.data.data() + s.lockOffset, s.lockPtr, s.lockSize);
                s.lockPtr = nullptr;
            }
            LeaveCriticalSection(&g_cs);
            return g_unlock(self);
        }

        void Patch(void** vtable, int index, void* hook, void** original)
        {
            DWORD old;
            VirtualProtect(&vtable[index], sizeof(void*), PAGE_EXECUTE_READWRITE, &old);
            *original = vtable[index];
            vtable[index] = hook;
            VirtualProtect(&vtable[index], sizeof(void*), old, &old);
        }
    }

    void VbShadowRegister(IDirect3DVertexBuffer9* vb, UINT length)
    {
        void** vtable = *(void***)vb;
        if (!g_vtable)
        {
            InitializeCriticalSection(&g_cs);
            g_shadows = new std::unordered_map<IDirect3DVertexBuffer9*, Shadow>();
            Patch(vtable, kRelease, (void*)&ReleaseHook, (void**)&g_release);
            Patch(vtable, kLock, (void*)&LockHook, (void**)&g_lock);
            Patch(vtable, kUnlock, (void*)&UnlockHook, (void**)&g_unlock);
            g_vtable = vtable;
            Log("vb_shadow: hooked IDirect3DVertexBuffer9 vtable at %p", vtable);
        }
        else if (vtable != g_vtable)
        {
            DCVR_LOG_FIRST(4, "vb_shadow: buffer %p has a different vtable %p, not shadowed", vb, vtable);
            return;
        }
        EnterCriticalSection(&g_cs);
        (*g_shadows)[vb].data.assign(length, 0);
        LeaveCriticalSection(&g_cs);
    }

    UINT VbShadowRead(IDirect3DVertexBuffer9* vb, UINT offset, void* out, UINT len)
    {
        if (!g_shadows)
            return 0;
        UINT copied = 0;
        EnterCriticalSection(&g_cs);
        auto it = g_shadows->find(vb);
        if (it != g_shadows->end() && offset < it->second.data.size())
        {
            UINT avail = (UINT)it->second.data.size() - offset;
            copied = len < avail ? len : avail;
            memcpy(out, it->second.data.data() + offset, copied);
        }
        LeaveCriticalSection(&g_cs);
        return copied;
    }
}

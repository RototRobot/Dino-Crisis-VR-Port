#pragma once
// Keeps a CPU copy of every vertex buffer created through our device, so a
// capture can print the vertices of a DrawPrimitive even when the buffer is
// write-only. Works by patching Lock/Unlock/Release in the runtime's shared
// IDirect3DVertexBuffer9 vtable once; buffers we did not register pass through.

#include <d3d9.h>
#include <cstdint>

namespace dcvr
{
    void VbShadowRegister(IDirect3DVertexBuffer9* vb, UINT length);

    // Copies up to `len` bytes at `offset` of the shadow into `out`.
    // Returns the bytes copied (0 if the buffer is not shadowed).
    UINT VbShadowRead(IDirect3DVertexBuffer9* vb, UINT offset, void* out, UINT len);
}

#pragma once

namespace Hooks
{
    constexpr int IDX_RESET    = 16;
    constexpr int IDX_PRESENT  = 17;
    constexpr int IDX_ENDSCENE = 42;
    constexpr int IDX_SETTEXTURE  = 65;     // SetTexture (real chams)
    constexpr int IDX_DRAWINDEXED = 82;     // DrawIndexedPrimitive (real chams, chams.h)

    bool Init();
    void Cleanup();

    extern IDirect3DDevice9* g_pDevice;
}

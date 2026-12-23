#include "mesh_copy.hpp"
#include "monitor_view.hpp"
#include "config.hpp"

#include "log.hpp"

#include <MinHook.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace vr::mesh_copy {
namespace {

// IUnknown (3) + IDirect3DResource9 (8): Lock = 11, Unlock = 12
constexpr int  kLockSlot   = 11;
constexpr int  kUnlockSlot = 12;
constexpr UINT kSkinStride = 48;

using VBLock_t   = HRESULT(STDMETHODCALLTYPE*)(IDirect3DVertexBuffer9*, UINT, UINT, void**, DWORD);
using VBUnlock_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DVertexBuffer9*);
using IBLock_t   = HRESULT(STDMETHODCALLTYPE*)(IDirect3DIndexBuffer9*, UINT, UINT, void**, DWORD);
using IBUnlock_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DIndexBuffer9*);
VBLock_t   o_VBLock   = nullptr;
VBUnlock_t o_VBUnlock = nullptr;
IBLock_t   o_IBLock   = nullptr;
IBUnlock_t o_IBUnlock = nullptr;

struct Range
{
    UINT begin, end;
};
struct Copy
{
    std::vector<BYTE>  data;
    std::vector<Range> ranges;   // captured byte ranges (merged)

    void Store(UINT offset, const BYTE* source, UINT bytes)
    {
        if (offset + bytes > data.size())
            data.resize(offset + bytes);
        std::memcpy(data.data() + offset, source, bytes);
        Range r{ offset, offset + bytes };
        std::vector<Range> merged;
        for (const Range& x : ranges)
        {
            if (x.end < r.begin || x.begin > r.end)
                merged.push_back(x);
            else
            {
                r.begin = x.begin < r.begin ? x.begin : r.begin;
                r.end   = x.end > r.end ? x.end : r.end;
            }
        }
        merged.push_back(r);
        ranges.swap(merged);
    }

    const BYTE* Get(UINT offset, UINT bytes) const
    {
        for (const Range& x : ranges)
            if (offset >= x.begin && offset + bytes <= x.end)
                return data.data() + offset;
        return nullptr;
    }
};

struct Pending
{
    const void* buffer = nullptr;
    UINT  offset = 0, size = 0;
    BYTE* data   = nullptr;
};

std::mutex g_mutex;
std::unordered_map<const void*, Copy> g_vertices, g_indices;
Pending g_vbLock, g_ibLock;
struct Panel { IDirect3DVertexBuffer9* vb=nullptr; UINT offset=0; };
Panel panels[monitor::kHallLayer]{};
struct HallScreenRange { UINT offset; int layer; };
std::unordered_map<const void*,std::vector<HallScreenRange>> hallScreens;
bool    g_expectIndices = false;   // a skinned vertex block was just written: its indices come next
size_t  g_bytes = 0;
unsigned long g_meshes = 0;

bool LooksSkinned(const BYTE* data, UINT size)
{
    if (size < kSkinStride * 3 || size % kSkinStride != 0)
        return false;
    const UINT count = size / kSkinStride < 32 ? size / kSkinStride : 32;
    for (UINT v = 0; v < count; ++v)
    {
        const float* f = reinterpret_cast<const float*>(data + v * kSkinStride);
        for (int k : { 3, 7 })
        {
            const float b = f[k];
            if (!(b >= 0.0f && b < 64.0f) || std::fabs(b - std::floor(b + 0.5f)) > 0.001f)
                return false;
        }
        const float w1 = f[10], w2 = f[11];
        if (!(w1 >= -0.001f && w1 <= 1.001f && w2 >= -0.001f && w2 <= 1.001f))
            return false;
        if (std::fabs(w1 + w2 - 1.0f) > 0.02f)
            return false;
        if (!std::isfinite(f[0]) || !std::isfinite(f[1]) || !std::isfinite(f[2]) || std::fabs(f[0]) > 1e5f)
            return false;
    }
    return true;
}

HRESULT STDMETHODCALLTYPE Hook_VBLock(IDirect3DVertexBuffer9* vb, UINT offset, UINT size, void** data, DWORD flags)
{
    const HRESULT hr = o_VBLock(vb, offset, size, data, flags);
    if (SUCCEEDED(hr) && data && *data && !(flags & (D3DLOCK_READONLY | D3DLOCK_DISCARD | D3DLOCK_NOOVERWRITE)))
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_vbLock = { vb, offset, size, static_cast<BYTE*>(*data) };
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE Hook_VBUnlock(IDirect3DVertexBuffer9* vb)
{
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_vbLock.buffer == vb)
        {
            UINT size = g_vbLock.size;
            if (size == 0)
            {
                D3DVERTEXBUFFER_DESC desc = {};
                if (SUCCEEDED(vb->GetDesc(&desc)))
                    size = desc.Size - g_vbLock.offset;
            }
            for (auto& panel:panels)
                if (panel.vb==vb && panel.offset>=g_vbLock.offset && panel.offset-g_vbLock.offset<size) panel={};
            if (size==9*sizeof(monitor::Vertex) && GetConfig().enableStereo) {
                const int layer=monitor::Flatten(g_vbLock.data,size);
                if (layer>=0) {
                    panels[layer]={vb,g_vbLock.offset};
                    static bool logged[monitor::kHallLayer]{};
                    if (!logged[layer]) VR_LOG_INFO("Stereo: flattened large monitor layer %d.",layer);
                    logged[layer]=true;
                }
            }
            auto hall=hallScreens.find(vb);
            if (hall!=hallScreens.end())
            {
                auto& offsets=hall->second;
                offsets.erase(std::remove_if(offsets.begin(),offsets.end(),[&](const HallScreenRange& entry) {
                    return entry.offset>=g_vbLock.offset && entry.offset-g_vbLock.offset<size;
                }),offsets.end());
                if (offsets.empty()) hallScreens.erase(hall);
            }
            if (GetConfig().enableStereo && size>=25*sizeof(monitor::Vertex) &&
                g_vbLock.offset%sizeof(monitor::Vertex)==0)
            {
                for (UINT at=0;at<=size-25*sizeof(monitor::Vertex);at+=sizeof(monitor::Vertex))
                {
                    const int layer=monitor::HallScreen(g_vbLock.data+at,25*sizeof(monitor::Vertex));
                    if (layer>=monitor::kHallLayer) hallScreens[vb].push_back({g_vbLock.offset+at,layer});
                }
            }
            g_expectIndices = g_vbLock.offset % kSkinStride == 0 && LooksSkinned(g_vbLock.data, size);
            if (g_expectIndices)
            {
                g_vertices[vb].Store(g_vbLock.offset, g_vbLock.data, size);
                g_bytes += size;
                ++g_meshes;
            }
            g_vbLock = {};
        }
    }
    return o_VBUnlock(vb);
}

HRESULT STDMETHODCALLTYPE Hook_IBLock(IDirect3DIndexBuffer9* ib, UINT offset, UINT size, void** data, DWORD flags)
{
    const HRESULT hr = o_IBLock(ib, offset, size, data, flags);
    if (SUCCEEDED(hr) && data && *data && !(flags & (D3DLOCK_READONLY | D3DLOCK_DISCARD | D3DLOCK_NOOVERWRITE)))
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_ibLock = { ib, offset, size, static_cast<BYTE*>(*data) };
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE Hook_IBUnlock(IDirect3DIndexBuffer9* ib)
{
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_ibLock.buffer == ib)
        {
            if (g_expectIndices)
            {
                UINT size = g_ibLock.size;
                if (size == 0)
                {
                    D3DINDEXBUFFER_DESC desc = {};
                    if (SUCCEEDED(ib->GetDesc(&desc)))
                        size = desc.Size - g_ibLock.offset;
                }
                if (size > 0 && size < 16u * 1024u * 1024u)
                {
                    g_indices[ib].Store(g_ibLock.offset, g_ibLock.data, size);
                    g_bytes += size;
                }
            }
            g_expectIndices = false;
            g_ibLock = {};
        }
    }
    return o_IBUnlock(ib);
}

template <typename T> bool HookVtable(void* object, int slot, T detour, T* original, const char* name)
{
    void** vtable = *reinterpret_cast<void***>(object);
    void*  target = vtable[slot];
    if (MH_CreateHook(target, reinterpret_cast<LPVOID>(detour), reinterpret_cast<LPVOID*>(original)) != MH_OK ||
        MH_EnableHook(target) != MH_OK)
    {
        VR_LOG_ERROR("MinHook: could not hook %s", name);
        return false;
    }
    VR_LOG_INFO("Hooked %s (vtable[%d] @ %p)", name, slot, target);
    return true;
}

} // namespace

void InstallHooks(IDirect3DDevice9* device)
{
    static bool installed = false;
    if (installed || !device)
        return;
    installed = true;

    IDirect3DVertexBuffer9* vb = nullptr;
    IDirect3DIndexBuffer9*  ib = nullptr;
    if (SUCCEEDED(device->CreateVertexBuffer(kSkinStride * 4, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &vb, nullptr)) && vb)
    {
        HookVtable(vb, kLockSlot, &Hook_VBLock, &o_VBLock, "IDirect3DVertexBuffer9::Lock");
        HookVtable(vb, kUnlockSlot, &Hook_VBUnlock, &o_VBUnlock, "IDirect3DVertexBuffer9::Unlock");
        vb->Release();
    }
    if (SUCCEEDED(device->CreateIndexBuffer(64, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib, nullptr)) && ib)
    {
        HookVtable(ib, kLockSlot, &Hook_IBLock, &o_IBLock, "IDirect3DIndexBuffer9::Lock");
        HookVtable(ib, kUnlockSlot, &Hook_IBUnlock, &o_IBUnlock, "IDirect3DIndexBuffer9::Unlock");
        ib->Release();
    }
    if (!o_VBUnlock || !o_IBUnlock)
        VR_LOG_WARN("Mesh copies: buffer hooks missing; the arms keep the game's pose.");
}

const BYTE* Vertices(IDirect3DVertexBuffer9* vb, UINT byteOffset, UINT bytes)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    auto found = g_vertices.find(vb);
    return found == g_vertices.end() ? nullptr : found->second.Get(byteOffset, bytes);
}

const BYTE* Indices(IDirect3DIndexBuffer9* ib, UINT byteOffset, UINT bytes)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    auto found = g_indices.find(ib);
    return found == g_indices.end() ? nullptr : found->second.Get(byteOffset, bytes);
}

int MonitorLayer(IDirect3DVertexBuffer9* vb,UINT offset)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    for (int i=0;i<monitor::kHallLayer;++i)
        if (panels[i].vb==vb && panels[i].offset==offset) return i;
    const auto hall=hallScreens.find(vb);
    if (hall!=hallScreens.end())
        for (const auto& entry:hall->second)
            if (entry.offset==offset) return entry.layer;
    return -1;
}

bool CrayVideo(IDirect3DVertexBuffer9* vb,UINT offset)
{
    // Check the saved bind vertices under the copy lock. Multiple screens
    // can coexist in a managed buffer and move independently on their bones.
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto found=g_vertices.find(vb);
    constexpr UINT bytes=4*kSkinStride;
    return found!=g_vertices.end() && offset<=UINT_MAX-bytes &&
           monitor::CrayVideo(found->second.Get(offset,bytes),bytes);
}

void LogStats()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_meshes)
        VR_LOG_INFO("Mesh copies: %lu skinned meshes captured (%.1f MB) in %zu vertex / %zu index buffers",
                    g_meshes, static_cast<double>(g_bytes) / (1024.0 * 1024.0), g_vertices.size(), g_indices.size());
}

} // namespace vr::mesh_copy

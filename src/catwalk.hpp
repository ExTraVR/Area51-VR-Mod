#pragma once
// UNDRGRND, SEQ_BLUSL0_ELEVATOR. Six grated walkways, plus the two
// AH_Cage_Door_000 panels on the second one.
#include <d3d9.h>
#include <wrl/client.h>
#include <cmath>
#include <cstring>

namespace vr::catwalk {
using Microsoft::WRL::ComPtr;
#include "catwalk_shader.hpp"

// Retail RESOURCE.000, AH_CAGE_DOOR_000_BINDPOSE.RIGIDGEOM at 10628604:
// its PC display lists are 387/278, 64/32, 285/222 and 64/32 (verts/tris).
inline bool Gate(UINT v, UINT t) { return v==64 && t==32; }
// The Floor4m, Floor2m and corner display lists in the same retail file
// at 11518348, 11513568 and 11515164/11516756 all use the same grating.
inline bool Floor(UINT v, UINT t) { return (v==9 && t==8) || (v==6 && t==4) || (v==5 && t==3); }
inline unsigned Deck(const double* p)
{
    // UNDRGRND.PLAYSURFACE zones 3, 4 and 5. Each deck has 20 tiles,
    // plus an eight-tile side extension on deck 4 (three are 1 cm lower).
    // Use the object's origin reconstructed from the game's clip matrix.
    if (!(p[0]>=-14301 && p[0]<=-11099 && p[2]>=-601 && p[2]<=2201)) return 0;
    if (std::fabs(p[1]+14401)<.5 && std::fabs(p[0]+14300)<1 && std::fabs(p[2])<401) return 4;
    if (std::fabs(p[1]+14400)<.5 && std::fabs(p[0]+13900)<1 && p[2]<1199) return 4;
    if (p[0]<-13901 || p[2]<1199) return 0;
    constexpr double heights[]={4800,-50,-8000,-14400,-23200,-31200};
    for (unsigned i=0;i<6;++i) if (std::fabs(p[1]-heights[i])<.5) return i+1;
    return 0;
}

// Verify the actual material as well as the mesh. AH_CHAINLINK_DIFF_000
// [8_BF19].XBMP at 189184 has exactly 614 opaque and 3482 clear texels.
inline bool Build(IDirect3DDevice9* device, IDirect3DTexture9* original, bool floor, IDirect3DTexture9** result)
{
    D3DSURFACE_DESC desc{};
    // Retail A51.exe checks for power-of-two dimensions at 0063C285.
    // For 64x64 it pushes Levels=0 at 0063C2B7 for CreateTexture at
    // 0063C304, then filters the upload at 0063C408. The file contains
    // one level but DXVK exposes seven. Verify the original top level
    // regardless of how many smaller levels the loader has generated.
    if (FAILED(original->GetLevelDesc(0,&desc)) || desc.Width!=64 || desc.Height!=64 ||
        desc.Format!=D3DFMT_A8R8G8B8) return false;
    D3DLOCKED_RECT lock{};
    if (FAILED(original->LockRect(0,&lock,nullptr,D3DLOCK_READONLY))) return false;
    DWORD pixels[64][64];
    for (int y=0;y<64;++y)
        std::memcpy(pixels[y],static_cast<BYTE*>(lock.pBits)+y*lock.Pitch,sizeof pixels[y]);
    original->UnlockRect(0);
    unsigned covered=0, sum=0;
    for (auto& row:pixels) for (DWORD pixel:row) {
        const DWORD alpha=pixel>>24;
        covered+=alpha!=0;
        sum+=alpha;
    }
    // Elev_rubbermat_diff_000[8_439B].xbmp at 7200096 has partial coverage.
    if (floor ? (covered!=1110 || sum!=227826) : (covered!=614 || sum!=614*255)) return false;
    // Floors on walkways 3 to 6 lose their holes. At a distance the dotted
    // cutout covered only 22% of the floor and could shimmer, while the first
    // walkway, drawn by the game, reads as solid. Paint the gaps dark instead.
    if (floor) {
        unsigned long long mean[3]={};
        for (auto& row:pixels) for (DWORD p:row) for (int k=0;k<3;++k) mean[k]+=(p>>24)*((p>>(8*k))&255);
        for (auto& row:pixels) for (DWORD& p:row) {
            const unsigned a=p>>24;
            DWORD solid=0xff000000;
            for (int k=0;k<3;++k)
                solid|=DWORD((a*((p>>(8*k))&255)+(255-a)*unsigned(mean[k]/sum*3/10))/255)<<(8*k);
            p=solid;
        }
    }
    ComPtr<IDirect3DTexture9> texture;
    if (FAILED(device->CreateTexture(64,64,0,0,desc.Format,D3DPOOL_MANAGED,&texture,nullptr)) ||
        texture->GetLevelCount()!=7) return false;
    // Average coverage, weighting colour by coverage so transparent texels
    // cannot add a dark fringe. Keep the original level for close views.
    for (UINT level=0,size=64;size;size/=2,++level) {
        if (FAILED(texture->LockRect(level,&lock,nullptr,0))) return false;
        for (UINT y=0;y<size;++y)
            std::memcpy(static_cast<BYTE*>(lock.pBits)+y*lock.Pitch,pixels[y],size*sizeof(DWORD));
        texture->UnlockRect(level);
        for (UINT y=0;y<size/2;++y) for (UINT x=0;x<size/2;++x) {
            unsigned a=0,r=0,g=0,b=0;
            for (UINT j=0;j<2;++j) for (UINT i=0;i<2;++i) {
                const DWORD p=pixels[2*y+j][2*x+i], w=p>>24;
                a+=w; r+=w*((p>>16)&255); g+=w*((p>>8)&255); b+=w*(p&255);
            }
            pixels[y][x]=a ? (((a+2)/4)<<24) | ((r/a)<<16) | ((g/a)<<8) | (b/a) : 0;
        }
    }
    *result=texture.Detach();
    return true;
}

struct Filter {
    ComPtr<IDirect3DTexture9> source, filtered, rejected;
    ComPtr<IDirect3DPixelShader9> shader;
    bool seen=false, matched=false, used=false;
    UINT levels=0, draws[2]={}, noDepthWrites=0;
    UINT byDeck[7][2]={};
    // Identify a one-eye omission or a one-frame disappearance without
    // reading back pixels or logging every draw. Cuts can cause these too.
    struct Visibility {
        unsigned previous[2]={}, pairs=0, oneEye=0, gaps=0;
        bool left=false, visible=false, gap=false;
    } visibility[7]={};
    // How many pixels of each lower floor really reach the picture. A tile can
    // be submitted every frame and still be hidden by something else, which the
    // draw counts above cannot show. Results are read later, never waited for.
    struct Pixels {
        struct Sample { ComPtr<IDirect3DQuery9> query; unsigned frame=0; BYTE deck=0,eye=0; } ring[512];
        unsigned head=0,tail=0,missed=0;
        struct Track { unsigned frame=0,tiles=0,lastTiles=0,frames=0,jumps=0,firstJump=0; DWORD now=0,last=0,most=0; } track[7][2];
        static void Finish(Track& t) {
            if (!t.tiles) return;
            ++t.frames;
            if (t.now>t.most) t.most=t.now;
            // Same tiles, yet the visible area halved or doubled at once.
            const DWORD lo=t.now<t.last ? t.now : t.last, hi=t.now<t.last ? t.last : t.now;
            if (t.lastTiles==t.tiles && hi>2000 && lo<hi/2 && !t.jumps++) t.firstJump=t.frame;
            t.last=t.now; t.lastTiles=t.tiles; t.now=0; t.tiles=0;
        }
        IDirect3DQuery9* Begin(IDirect3DDevice9* device,unsigned deck,unsigned eye,unsigned frame) {
            auto& s=ring[head%512];
            if (head-tail>=512 || (!s.query && FAILED(device->CreateQuery(D3DQUERYTYPE_OCCLUSION,&s.query))) ||
                FAILED(s.query->Issue(D3DISSUE_BEGIN))) { ++missed; return nullptr; }
            s.frame=frame; s.deck=BYTE(deck); s.eye=BYTE(eye);
            return s.query.Get();
        }
        void End(IDirect3DQuery9* q) { if (q) { q->Issue(D3DISSUE_END); ++head; } }
        void Poll(bool wait=false) {
            while (tail!=head) {
                auto& s=ring[tail%512];
                DWORD n=0;
                HRESULT hr=s.query->GetData(&n,sizeof n,wait ? D3DGETDATA_FLUSH : 0);
                while (wait && hr==S_FALSE) hr=s.query->GetData(&n,sizeof n,D3DGETDATA_FLUSH);
                if (hr==S_FALSE) return;
                ++tail;
                if (hr!=S_OK) { ++missed; s.query.Reset(); continue; }
                auto& t=track[s.deck][s.eye];
                if (t.frame!=s.frame) { Finish(t); t.frame=s.frame; }
                t.now+=n; ++t.tiles;
            }
        }
    } pixels;
    unsigned frame=1;
    void EndEye(unsigned eye) {
        if (eye>1) return;
        pixels.Poll();
        if (eye) ++frame;
        for (unsigned deck=2;deck<=6;++deck) {
            auto& v=visibility[deck];
            const unsigned count=byDeck[deck][eye];
            const bool seenNow=count!=v.previous[eye];
            v.previous[eye]=count;
            if (!eye) { v.left=seenNow; continue; }
            const bool visible=seenNow || v.left;
            if (visible) ++v.pairs;
            if (seenNow!=v.left) ++v.oneEye;
            if (visible && v.gap) ++v.gaps;
            v.gap=v.visible && !visible;
            v.visible=visible;
            v.left=false;
        }
    }
    // Every way the game draws each deck's pieces, before the choice below.
    // Deck 1 is included as the known-good reference. Other passes over deck
    // 2 only, or a change of the game's own shader, show up at film exit.
    struct Passes {
        UINT solid=0, blended=0, noTest=0, noColour=0;
        DWORD source=0, destination=0;
        IDirect3DPixelShader9* shaders[6]={}; // compared only, never used
        UINT uses[6]={}, more=0;
        unsigned Shaders() const { unsigned n=0; while (n<6 && uses[n]) ++n; return n; }
    } passes[7]={};
    void Note(IDirect3DDevice9* device, unsigned deck)
    {
        if (!deck || deck>6) return;
        auto& p=passes[deck];
        DWORD blend=0,test=0,mask=0;
        device->GetRenderState(D3DRS_ALPHABLENDENABLE,&blend);
        device->GetRenderState(D3DRS_ALPHATESTENABLE,&test);
        device->GetRenderState(D3DRS_COLORWRITEENABLE,&mask);
        if (!(mask&7)) { ++p.noColour; return; }
        if (blend) {
            ++p.blended;
            device->GetRenderState(D3DRS_SRCBLEND,&p.source);
            device->GetRenderState(D3DRS_DESTBLEND,&p.destination);
            return;
        }
        if (!test) { ++p.noTest; return; }
        ++p.solid;
        ComPtr<IDirect3DPixelShader9> current;
        if (FAILED(device->GetPixelShader(&current))) return;
        for (unsigned i=0;i<6;++i) {
            if (!p.uses[i]) p.shaders[i]=current.Get();
            if (p.shaders[i]==current.Get()) { ++p.uses[i]; return; }
        }
        ++p.more;
    }
    const char* skipped="unchanged (no compatible draw)";
    const char* Status() const
    {
        if (used) return "changed";
        if (matched) return skipped;
        return seen ? "unchanged (texture did not match)" : "not identified";
    }

    template<class Draw>
    HRESULT DrawPanel(IDirect3DDevice9* device, bool floor, Draw draw, unsigned eye, unsigned deck)
    {
        // Leave the stable first deck native. Never change an unrecognized
        // placement, or use the gate shader away from the cage doors.
        Note(device,deck);
        if (deck<2 || deck>6 || (!floor && deck!=2) || eye>1) return draw();
        ComPtr<IDirect3DBaseTexture9> current;
        if (FAILED(device->GetTexture(0,&current)) || !current || current->GetType()!=D3DRTYPE_TEXTURE)
            return draw();
        if (current.Get()==rejected.Get()) return draw();
        if (current.Get()!=source.Get()) {
            // Unrelated draws with the same vertex count must not evict
            // the verified texture and cause repeated uploads per eye.
            auto* candidate=static_cast<IDirect3DTexture9*>(current.Get());
            ComPtr<IDirect3DTexture9> next;
            seen=true;
            if (!Build(device,candidate,floor,next.GetAddressOf())) {
                rejected=candidate;
                return draw();
            }
            source=candidate;
            filtered.Swap(next);
            matched=true;
            levels=source->GetLevelCount();
        }
        // Retail diffuse cutouts (material 1, flags 0x121). 0040A4C9 maps
        // flag 0x100 to the cutout bit. 0040A5B8..0040A5C8 can select zero
        // for ZWRITE at 0040A67A. 0040ACBB disables blending and
        // 0040AEEF..0040AF39 selects alpha > 0.
        DWORD blend=0,test=0,write=0,mask=0,func=0,ref=0;
        if (FAILED(device->GetRenderState(D3DRS_ALPHABLENDENABLE,&blend)) ||
            FAILED(device->GetRenderState(D3DRS_ALPHATESTENABLE,&test)) ||
            FAILED(device->GetRenderState(D3DRS_ALPHAFUNC,&func)) ||
            FAILED(device->GetRenderState(D3DRS_ALPHAREF,&ref)) ||
            FAILED(device->GetRenderState(D3DRS_ZWRITEENABLE,&write)) ||
            FAILED(device->GetRenderState(D3DRS_COLORWRITEENABLE,&mask))) return draw();
        if (blend || !(mask&7) || !test || ref || (func!=D3DCMP_GREATER && func!=D3DCMP_NOTEQUAL)) {
            skipped=blend ? "unchanged (already blended)" : !(mask&7) ? "unchanged (no colour writes)" :
                    !test ? "unchanged (no alpha test)" : "unchanged (different alpha test)";
            return draw();
        }
        // Deck 2 still flashed in v0.9.4 while deck 1, drawn by the game's own
        // shader, was steady. kCatwalk keeps only the baked vertex light, so
        // it drops any other lighting the game applies to a tile. Draw deck
        // 2's floor as the game does and add only the depth it leaves out.
        if (floor && deck==2) {
            const bool added=!write && SUCCEEDED(device->SetRenderState(D3DRS_ZWRITEENABLE,TRUE));
            const HRESULT hr=draw();
            if (added) device->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
            if (SUCCEEDED(hr)) {
                used=true;
                if (added) ++noDepthWrites;
                ++draws[eye];
                ++byDeck[deck][eye];
            }
            return hr;
        }
        if (!floor && !shader && FAILED(device->CreatePixelShader(kCatwalk,shader.GetAddressOf()))) {
            skipped="unchanged (shader unavailable)";
            return draw();
        }
        // Blending these in the opaque queue makes the result depend on
        // whether the shaft wall draws next. Commit depth for surviving
        // samples only. Retain the original Z test and all occluders.
        ComPtr<IDirect3DPixelShader9> original;
        DWORD minFilter=0,mipFilter=0,zFunc=D3DCMP_LESSEQUAL;
        // The game's own shader keeps its lighting on the solid floors. An
        // equal test would only draw where its cutout depth pass had been.
        if (floor) device->GetRenderState(D3DRS_ZFUNC,&zFunc);
        if (FAILED(device->GetPixelShader(&original)) ||
            FAILED(device->GetSamplerState(0,D3DSAMP_MINFILTER,&minFilter)) ||
            FAILED(device->GetSamplerState(0,D3DSAMP_MIPFILTER,&mipFilter))) return draw();
        const bool applied=SUCCEEDED(device->SetTexture(0,filtered.Get())) &&
            (!floor || zFunc!=D3DCMP_EQUAL || SUCCEEDED(device->SetRenderState(D3DRS_ZFUNC,D3DCMP_LESSEQUAL))) &&
            (floor || SUCCEEDED(device->SetPixelShader(shader.Get()))) &&
            (minFilter==D3DTEXF_LINEAR || SUCCEEDED(device->SetSamplerState(0,D3DSAMP_MINFILTER,D3DTEXF_LINEAR))) &&
            (mipFilter==D3DTEXF_LINEAR || SUCCEEDED(device->SetSamplerState(0,D3DSAMP_MIPFILTER,D3DTEXF_LINEAR))) &&
            (write || SUCCEEDED(device->SetRenderState(D3DRS_ZWRITEENABLE,TRUE)));
        IDirect3DQuery9* const count=applied && floor ? pixels.Begin(device,deck,eye,frame) : nullptr;
        const HRESULT hr=applied ? draw() : D3D_OK;
        pixels.End(count);
        if (floor && zFunc==D3DCMP_EQUAL) device->SetRenderState(D3DRS_ZFUNC,zFunc);
        if (!write) device->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
        if (mipFilter!=D3DTEXF_LINEAR) device->SetSamplerState(0,D3DSAMP_MIPFILTER,mipFilter);
        if (minFilter!=D3DTEXF_LINEAR) device->SetSamplerState(0,D3DSAMP_MINFILTER,minFilter);
        if (!floor) device->SetPixelShader(original.Get());
        device->SetTexture(0,current.Get());
        if (applied && SUCCEEDED(hr)) {
            used=true;
            if (!write) ++noDepthWrites;
            ++draws[eye];
            ++byDeck[deck][eye];
        }
        return applied ? hr : draw();
    }
};
} // namespace vr::catwalk

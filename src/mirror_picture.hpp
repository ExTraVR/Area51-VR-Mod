#pragma once
// The desktop picture during VR gameplay: the left eye, in its true shape.
//
// Alternate-frame stereo renders the left eye on one game frame and the right eye on the
// next, and every frame reaches the window, so the monitor flickered between the eyes. A
// copy of each left-eye frame is shown on both.
//
// An eye sees an almost square view, but it is rendered into the game's 16:9 image, so shown
// whole it is about 1.83 times too wide (user, Dec 25: distorted OBS footage). The window
// gets the part of it that has the window's shape: the eye's full width, level with where
// it looks. The headset images are captured before this and are unchanged.
#include <windows.h>
#include <d3d9.h>

#include <algorithm>
#include <cmath>

namespace vr::mirror_picture {

// centre: where straight ahead is in the image (0..1). span: the view's width and height as
// tangents. aspect: the window's width / height. The largest part of the image that fills
// the window undistorted, around the centre as far as the image allows.
inline RECT Crop(UINT width, UINT height, const float centre[2], const float span[2], float aspect)
{
    const RECT whole = { 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
    if (!(span[0] > .01f) || !(span[1] > .01f) || !(aspect > .1f) || !(aspect < 10.f))
        return whole;
    float part[2] = { 1.f, span[0] / aspect / span[1] };
    if (part[1] > 1.f)
        part[0] = span[1] * aspect / span[0], part[1] = 1.f;
    LONG from[2], size[2];
    const UINT full[2] = { width, height };
    for (int i = 0; i < 2; ++i)
    {
        size[i] = std::clamp(std::lround(part[i] * full[i]), 1L, static_cast<long>(full[i]));
        from[i] = std::clamp(std::lround((centre[i] - part[i] * .5f) * full[i]), 0L, static_cast<long>(full[i]) - size[i]);
    }
    return { from[0], from[1], from[0] + size[0], from[1] + size[1] };
}

class Mirror
{
public:
    void Release()
    {
        if (copy_) copy_->Release();
        copy_  = nullptr;
        valid_ = false;
    }

    // eye: 0 = this frame is the left eye (keep it), 1 = right eye (show the kept left eye
    // instead), -1 = not a stereo frame (menus, loading: shown as it is).
    // view: the left eye's centre and span for Crop, or null when the image already has the
    // screen's shape (cutscenes). True when the back buffer now holds the left eye.
    bool Show(IDirect3DDevice9* device, int eye, const float* centre, const float* span, float aspect)
    {
        if (eye < 0) { valid_ = false; return false; }
        IDirect3DSurface9* back = nullptr;
        if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) || !back)
            return false;
        D3DSURFACE_DESC desc{}, have{};
        bool shown = false;
        if (SUCCEEDED(back->GetDesc(&desc)))
        {
            if (copy_ && (FAILED(copy_->GetDesc(&have)) || have.Width != desc.Width ||
                          have.Height != desc.Height || have.Format != desc.Format))
                Release();
            if (!copy_ && FAILED(device->CreateRenderTarget(desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE,
                                                            0, FALSE, &copy_, nullptr)))
                copy_ = nullptr;
            if (copy_)
            {
                if (eye == 0)
                {
                    valid_ = SUCCEEDED(device->StretchRect(back, nullptr, copy_, nullptr, D3DTEXF_NONE));
                    part_  = { 0, 0, static_cast<LONG>(desc.Width), static_cast<LONG>(desc.Height) };
                    if (centre && span)
                        part_ = Crop(desc.Width, desc.Height, centre, span,
                                     aspect > 0.f ? aspect : static_cast<float>(desc.Width) / desc.Height);
                }
                const bool whole = part_.right - part_.left == static_cast<LONG>(desc.Width) &&
                                   part_.bottom - part_.top == static_cast<LONG>(desc.Height);
                if (valid_)
                    shown = (eye == 0 && whole) ||
                            SUCCEEDED(device->StretchRect(copy_, &part_, back, nullptr, whole ? D3DTEXF_NONE : D3DTEXF_LINEAR));
            }
        }
        back->Release();
        return shown;
    }

    const RECT& Part() const { return part_; }   // of the eye image, in its pixels

private:
    IDirect3DSurface9* copy_  = nullptr;
    bool               valid_ = false;
    RECT               part_{};
};

} // namespace vr::mirror_picture

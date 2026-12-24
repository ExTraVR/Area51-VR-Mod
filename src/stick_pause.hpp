#pragma once
#include <cstdint>

// SteamVR keeps the left Menu button for its own dashboard, so a game never sees
// it. There, holding the left thumbstick in pauses, and a short press is still
// the flashlight (sent when the stick is let go).
namespace vr::xr {
class StickPause
{
public:
    static constexpr uint64_t kHoldMs = 600, kPulseMs = 100;
    struct Out { bool pause, press; };
    // allowed: no menu is up. cancel: this press belongs to something else.
    Out Update(bool down, bool allowed, bool cancel, uint64_t now)
    {
        if (down && !m_down) { m_at = now; m_armed = allowed; }
        if (!allowed || cancel) m_armed = false;
        if (m_armed && down && now - m_at >= kHoldMs) { m_armed = false; m_pause = now + kPulseMs; }
        if (m_armed && !down) { m_armed = false; m_press = now + kPulseMs; }
        m_down = down;
        return { now < m_pause, allowed && now < m_press };
    }
    // Controllers not read (dashboard open, headset off): a stick still held
    // afterwards has to be let go first.
    void Lost() { m_down = true; m_armed = false; m_pause = m_press = 0; }
private:
    bool m_down = false, m_armed = false;
    uint64_t m_at = 0, m_pause = 0, m_press = 0;
};
}

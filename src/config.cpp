#include "config.hpp"
#include "log.hpp"
#include "scope.hpp"

#include <algorithm>
#include <windows.h>

#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>

namespace vr {
namespace {
Config g_config;
}

const char* const kPitchGunTypes[kPitchGuns] = {
    "Desert Eagle", "SMP Rifle", "Dual SMP Rifles", "Shotgun", "Dual Shotguns", "Sniper Rifle", "BBG", "Meson Cannon" };
const char* const kPitchGunLabels[kPitchGuns] = {
    "DESERT EAGLE", "SMP", "DUAL SMP", "SHOTGUN", "DUAL SHOTGUNS", "SNIPER", "BBG", "MESON" };
namespace {
const wchar_t* const kPitchGunKeys[kPitchGuns] = {
    L"PitchDesertEagle", L"PitchSMP", L"PitchDualSMP", L"PitchShotgun", L"PitchDualShotguns",
    L"PitchSniper", L"PitchBBG", L"PitchMeson" };
}

int PitchGunIndex(const char* type)
{
    if (!type) return -1;
    for (int i = 0; i < kPitchGuns; ++i)
        if (std::strcmp(type, kPitchGunTypes[i]) == 0) return i;
    return -1;
}

void SaveWeaponPitch(int gun)
{
    if (gun >= 0 && gun < kPitchGuns) SaveConfigValue(kPitchGunKeys[gun], g_config.weaponPitch[gun]);
}

const Config& GetConfig() { return g_config; }
Config& MutableConfig() { return g_config; }

void SaveConfigValue(const wchar_t* key, float value)
{
    const std::wstring ini = ExeDirectory() + L"\\vr_mod.ini";
    wchar_t text[32] = {};
    swprintf_s(text, L"%g", value);
    if (!WritePrivateProfileStringW(L"VR", key, text, ini.c_str()))
        VR_LOG_WARN("Config: could not save %ls=%ls to vr_mod.ini.", key, text);
}

void LoadConfig()
{
    const std::wstring ini = ExeDirectory() + L"\\vr_mod.ini";
    const bool found = GetFileAttributesW(ini.c_str()) != INVALID_FILE_ATTRIBUTES;

    auto readInt = [&](const wchar_t* key, int fallback) {
        return static_cast<int>(GetPrivateProfileIntW(L"VR", key, fallback, ini.c_str()));
    };
    // Out-of-range values fall back to the default.
    auto readFloat = [&](const wchar_t* key, float fallback, float minValue, float maxValue) {
        wchar_t text[64] = {};
        GetPrivateProfileStringW(L"VR", key, L"", text, ARRAYSIZE(text), ini.c_str());
        if (text[0] == L'\0')
            return fallback;
        const float value = static_cast<float>(_wtof(text));
        return (value >= minValue && value <= maxValue) ? value : fallback;
    };

    g_config.enableXR          = readInt(L"EnableXR", 1) != 0;
    g_config.enableStereo      = readInt(L"EnableStereo", 1) != 0;
    g_config.gpuCapture        = readInt(L"GpuCapture", 1) != 0;
    g_config.steamVRFinishEyes = readInt(L"SteamVRFinishEyes", 1) != 0;
    g_config.eyeCheck          = readInt(L"SaveEyePictures", 0) != 0;   // renamed: installs that kept EyeCheck=1 stop saving (each save cost a hitch)
    g_config.worldScale        = readFloat(L"WorldScale", 1.0f, 0.01f, 100.0f);
    g_config.ipdMM             = readFloat(L"IPD", 63.0f, 0.0f, 100.0f);
    // An update keeps the old ini. Preserve any custom spacing in it.
    g_config.steamVRHeadsetIPD = readInt(L"SteamVRHeadsetIPD", g_config.ipdMM == 63.f ? 1 : 0) != 0;
    g_config.lockCamera        = readInt(L"LockCameraBetweenEyes", 1) != 0;
    g_config.lockWorld         = readInt(L"LockWorldBetweenEyes", 0) != 0;   // off: v0.1.39 test broke ragdolls and player physics
    // Keep the original INI key. Never stack NPC replay with legacy pose pairing, which affected weapon meshes.
    g_config.enemyStereo       = readInt(L"EnemySequentialStereo", 0) != 0;
    g_config.pairCharacterPoses = !g_config.enemyStereo && readInt(L"PairCharacterPoses", 0) != 0;
    g_config.bodyCameraAnchor  = readInt(L"BodyCameraAnchor", 1) != 0;
    g_config.logMatrixFrames   = readInt(L"LogMatrixFrames", 2);
    g_config.statsEveryNFrames = readInt(L"StatsEveryNFrames", 600);

    g_config.mirrorWindow      = std::clamp(readInt(L"MirrorWindow", 2), 0, 2);
    g_config.mirrorWidth       = readInt(L"MirrorWidth", 0);
    g_config.mirrorHeight      = readInt(L"MirrorHeight", 0);
    if (g_config.mirrorWidth <= 0 || g_config.mirrorHeight <= 0)
        g_config.mirrorWidth = g_config.mirrorHeight = 0;   // automatic
    else {
        g_config.mirrorWidth  = std::clamp(g_config.mirrorWidth, 320, 7680);
        g_config.mirrorHeight = std::clamp(g_config.mirrorHeight, 180, 4320);
    }

    g_config.menuQuad          = readInt(L"MenuScreen", 1) != 0;
    g_config.menuStyle         = readInt(L"MenuStyle", 1) != 0;
    g_config.menuDistance      = readFloat(L"MenuDistance", 3.0f, 0.3f, 20.0f);
    g_config.menuAngleBelow    = readFloat(L"MenuAngleBelow", 8.0f, -45.0f, 45.0f);
    g_config.menuTextHeight    = readFloat(L"MenuTextHeight", 12.0f, 2.0f, 100.0f);
    g_config.menuScale         = readFloat(L"MenuScale", 1.8f, 0.1f, 10.0f);
    g_config.cutsceneScreen    = readInt(L"CutsceneScreen", 1) != 0;
    {
        wchar_t text[512] = {};
        GetPrivateProfileStringW(L"VR", L"NoSkipCutscenes", L"", text, ARRAYSIZE(text), ini.c_str());
        WideCharToMultiByte(CP_ACP, 0, text, -1, g_config.noSkipCutscenes, sizeof(g_config.noSkipCutscenes), nullptr, nullptr);
    }
    g_config.cutsceneDepth     = readFloat(L"CutsceneDepth", 1.0f, 0.0f, 3.0f);
    g_config.cutsceneConvergence = readFloat(L"CutsceneConvergence", 2.5f, 0.5f, 50.0f);

    g_config.headAim           = readInt(L"HeadAim", 1) != 0;
    g_config.gameControls      = readInt(L"GameControls", 1) != 0;
    g_config.aimAutoFlip       = readInt(L"AimAutoFlip", 0) != 0;
    g_config.smoothTurnSpeed   = readFloat(L"SmoothTurnSpeed", 150.0f, 10.0f, 720.0f);
    g_config.snapTurnDegrees   = readFloat(L"SnapTurn", 0.0f, 0.0f, 180.0f);
    g_config.turnDeadzone      = readFloat(L"TurnDeadzone", 0.35f, 0.05f, 0.9f);
    g_config.jumpBoost         = readFloat(L"JumpBoost", 1.8f, 1.0f, 4.0f);
    g_config.snapAngle         = readFloat(L"SnapAngle", g_config.snapTurnDegrees > 0.f ? g_config.snapTurnDegrees : 45.0f, 5.0f, 180.0f);
    g_config.seated            = readInt(L"Seated", 0) != 0;
    g_config.handMovement      = readInt(L"HandMovement", 0) != 0;
    g_config.vignette          = readInt(L"Vignette", 0) != 0;
    g_config.playerSpeed       = readInt(L"PlayerSpeed", 3);
    if (g_config.playerSpeed < 1 || g_config.playerSpeed > 5) g_config.playerSpeed = 3;
    g_config.vrScope           = readInt(L"VRScope", 1) != 0;
    g_config.smgScope          = readInt(L"SMGScope", 1) != 0;
    g_config.showHud           = readInt(L"ShowHud", 1) != 0;
    g_config.showWaypoints     = readInt(L"DisableWaypoints", 0) == 0;
    g_config.gunPitch          = readFloat(L"GunPitch", 0.0f, -45.0f, 45.0f);
    g_config.hudPosition       = readInt(L"HudPosition", 0) == 1 ? 1 : 0;
    g_config.crosshairStyle    = (std::max)(0, (std::min)(2, readInt(L"CrosshairStyle", 0)));
    g_config.hudDistance       = readFloat(L"HudDistance", 1.8288f, 0.5f, 6.0f);
    g_config.hudSize           = readFloat(L"HudZoom", 1.0f, 0.3f, 1.0f);   // was HudSize (panel width) before beta v0.1.9
    g_config.jumpHeight        = readFloat(L"JumpHeight", 40.0f, 0.0f, 150.0f);
    g_config.fixJumpPhysics    = readInt(L"FixJumpPhysics", 1) != 0;
    g_config.handAim           = readInt(L"HandAim", 1) != 0;
    g_config.aimConvergence    = readFloat(L"AimConvergence", 10.0f, 1.0f, 200.0f);
    g_config.armsFollowHands   = readInt(L"ArmsFollowControllers", 1) != 0;
    g_config.gunOffset[0]      = readFloat(L"GunOffsetX", -14.0f, -100.0f, 100.0f);
    g_config.gunOffset[1]      = readFloat(L"GunOffsetY", -16.0f, -100.0f, 100.0f);
    g_config.gunOffset[2]      = readFloat(L"GunOffsetZ", 28.0f, -100.0f, 150.0f);
    g_config.armSplit          = readFloat(L"ArmSplit", 2.0f, -50.0f, 50.0f);
    g_config.armIK             = readInt(L"ArmIK", 1) != 0;
    g_config.leftHandRoll      = readFloat(L"LeftHandRoll", 125.0f, -360.0f, 360.0f);
    g_config.leftHandPitch     = readFloat(L"LeftHandPitch", 30.0f, -90.0f, 90.0f);
    g_config.leftHandShift     = readFloat(L"LeftHandShift", 1.5f, -10.0f, 10.0f);
    g_config.riflePitch        = readFloat(L"RiflePitch", 40.0f, -90.0f, 90.0f);
    {
        const float rifleDown = -g_config.riflePitch;   // the old key seeds the rifles' defaults
        // Desert Eagle -20 (user, Dec 19: tried -20 in the menu, prefers it as the default).
        const float defaults[kPitchGuns] = { -20.f, rifleDown, rifleDown, -15.f, -15.f, rifleDown, -15.f,
                                             readInt(L"MesonHandle", 1) != 0 ? -15.f : 0.f };
        for (int i = 0; i < kPitchGuns; ++i)
            g_config.weaponPitch[i] = readFloat(kPitchGunKeys[i], defaults[i], -90.0f, 90.0f);
        VR_LOG_INFO("Config: gun pitch (+ = barrel up) Desert Eagle %.0f, SMP %.0f, dual SMP %.0f, shotgun %.0f, "
                    "dual shotguns %.0f, sniper %.0f, BBG %.0f, Meson %.0f.", g_config.weaponPitch[0],
                    g_config.weaponPitch[1], g_config.weaponPitch[2], g_config.weaponPitch[3], g_config.weaponPitch[4],
                    g_config.weaponPitch[5], g_config.weaponPitch[6], g_config.weaponPitch[7]);
    }
    g_config.mesonHandle       = readInt(L"MesonHandle", 1) != 0;
    g_config.mesonHandleAlong  = readFloat(L"MesonHandleAlong", 0.32f, 0.0f, 1.0f);
    g_config.mesonSupportAhead = readFloat(L"MesonSupportAhead", 22.0f, 8.0f, 60.0f);
    g_config.mesonOffset[0]    = readFloat(L"MesonOffsetX", 0.0f, -20.0f, 20.0f);
    g_config.mesonOffset[1]    = readFloat(L"MesonOffsetY", 0.0f, -20.0f, 20.0f);
    g_config.mesonOffset[2]    = readFloat(L"MesonOffsetZ", 0.0f, -30.0f, 30.0f);
    VR_LOG_INFO("Config: MesonHandle=%d MesonHandleAlong=%.2f MesonSupportAhead=%.1f cm MesonOffset=(%.1f, %.1f, %.1f) cm",
                g_config.mesonHandle ? 1 : 0, g_config.mesonHandleAlong, g_config.mesonSupportAhead,
                g_config.mesonOffset[0], g_config.mesonOffset[1], g_config.mesonOffset[2]);
    g_config.armScale          = readFloat(L"ArmScale", 1.0f, 0.3f, 1.5f);
    g_config.armCaps           = readInt(L"ArmCaps", 0) != 0;
    const int body = readInt(L"Body", 2);
    g_config.body = body == 2 ? BodyMode::HazmatResponder : body == 1 ? BodyMode::CapturedNpc : BodyMode::Off;
    g_config.floatingHands     = readInt(L"FloatingHands", 1) != 0;
    g_config.handsWithoutWeapon = readInt(L"HandsWithoutWeapon", 1) != 0;
    g_config.bodyHands         = readInt(L"BodyHands", 0) != 0;
    g_config.bodyShowHead      = readInt(L"BodyShowHead", 0) != 0;
    g_config.bodyBack          = readFloat(L"BodyBack", g_config.body == BodyMode::HazmatResponder ? 22.0f : 12.0f, -20.0f, 60.0f);
    g_config.bodyBrightness    = readFloat(L"BodyBrightness", 1.0f, 0.3f, 3.0f);
    g_config.bodyOlive         = readFloat(L"BodyOlive", 1.0f, 0.0f, 2.0f);
    g_config.solidArms         = readInt(L"SolidArms", 1) != 0;
    g_config.zoomMagnification = readFloat(L"ZoomMagnification", 1.0f, 1.0f, 4.0f);
    g_config.sniperScopeZoom   = readFloat(L"SniperScopeZoom", 3.0f, 1.0f, 6.0f);
    VR_LOG_INFO("Scope: the sniper opens within 12 cm, the SMG within 18 cm. Sniper %.2fx / %.2fx. SMG %.2fx, hold for %.2fx.",
                g_config.sniperScopeZoom,2.f*g_config.sniperScopeZoom,scope::kSmpBaseZoom,scope::kSmpGripZoom);
    g_config.gunCrosshair      = readInt(L"GunCrosshair", 1) != 0;
    g_config.crosshairProbe    = readInt(L"CrosshairDepthProbe", 0) != 0;
    g_config.cullFollowsHead   = readInt(L"CullFollowsHead", 1) != 0;
    g_config.hideCrosshair     = readInt(L"HideGameCrosshair", 1) != 0;
    g_config.focusReticle      = readInt(L"FocusReticle", 1) != 0;
    g_config.scanBracketRange  = readFloat(L"ScanBracketRange", 304.8f, 0.0f, 2000.0f);   // proximity and edge brackets
    g_config.reticleSizeDeg    = readFloat(L"ReticleSize", 1.2f, 0.2f, 5.0f);
    g_config.scannerOnArm      = readInt(L"ScannerOnArm", 1) != 0;
    // v0.1.76 (user: keep the original-arm scanner as "Scanner option B", back
    // to the v0.1.59 forearm scanner): the forearm scanner is the default again;
    // ScannerOptionB=1 (or ScannerForearm=0) picks the original animation.
    g_config.scannerForearm    = readInt(L"ScannerForearm", 1) != 0 && readInt(L"ScannerOptionB", 0) == 0;
    VR_LOG_INFO("Config: scanner %s.", g_config.scannerForearm ? "option A, the forearm scanner (L pose, v0.1.59)" :
                "option B, the original animation with a suit-mounted compartment (hold X)");
    g_config.weaponWheel       = readInt(L"WeaponWheel", 1) != 0;
    g_config.meleeSwingSpeed   = readFloat(L"MeleeSwingSpeed", 2.5f, 0.0f, 10.0f);
    g_config.mutantClawPitch   = readFloat(L"MutantClawPitch", 0.0f, -90.0f, 90.0f);
    g_config.mutantVisionClouds = readInt(L"MutantVisionClouds", 0) != 0;
    g_config.mutantVision      = readInt(L"MutantVisionStrength", 2);
    if (g_config.mutantVision < 0 || g_config.mutantVision > 4)
        g_config.mutantVision = 2;
    const float freeDash=readFloat(L"MutantLunge",dash::kFallbackCm,0.f,dash::kLegacyMaxCm);
    g_config.mutantLunge       = freeDash>dash::kFallbackCm ? dash::kFallbackCm : freeDash;
    g_config.mutantHeadAim     = readInt(L"MutantHeadAim", 1) != 0;
    g_config.plasmaThrowScale  = readFloat(L"PlasmaThrowScale", 2.0f, 1.0f, 4.0f);
    g_config.plasmaRangeScale  = readFloat(L"PlasmaRangeScale", 2.0f, 0.5f, 4.0f);
    g_config.plasmaImpactDistance = readFloat(L"PlasmaImpactDistance", 10.f, 0.f, 50.f);
    g_config.gloveStyle        = readInt(L"GloveStyle", 2);
    if (g_config.gloveStyle < 0 || g_config.gloveStyle > 2)
        g_config.gloveStyle = 2;
    g_config.bodyRigidArms     = readInt(L"BodyRigidArms", 0) != 0;
    g_config.bodyArmGaps       = readInt(L"BodyArmJoints", 0) != 0;
    g_config.manualReload      = readInt(L"ManualReload", 1) != 0;
    g_config.hideReloadSeconds = 0.0f;
    g_config.slideRack         = readInt(L"SlideRack", 1) != 0;
    g_config.gunSound[0]       = readInt(L"GunSoundEject", 1);
    g_config.gunSound[1]       = readInt(L"GunSoundInsert", 3);
    g_config.gunSound[2]       = readInt(L"GunSoundDryFire", 2);
    g_config.gunSound[3]       = readInt(L"GunSoundRack", 5);
    g_config.bodyHandScale     = readFloat(L"BodyHandScale", 1.15f, 0.5f, 2.0f);
    g_config.wideCulling       = readInt(L"WideCulling", 1) != 0;
    g_config.cullMarginDegrees = readFloat(L"CullMargin", 15.0f, 0.0f, 40.0f);

    if (g_config.ipdMM > 0.0f && g_config.ipdMM < 40.0f)
        g_config.ipdMM = 63.0f;   // below any human IPD: treat as a typo
    if (g_config.logMatrixFrames < 0)
        g_config.logMatrixFrames = 0;
    if (g_config.statsEveryNFrames < 0)
        g_config.statsEveryNFrames = 0;

    VR_LOG_INFO("Config: %s", found ? Narrow(ini).c_str() : "vr_mod.ini not found, using defaults");
    VR_LOG_INFO("Config: EnableXR=%d EnableStereo=%d WorldScale=%.3f IPD=%.1f mm%s LockCameraBetweenEyes=%d "
                "LockWorldBetweenEyes=%d PairCharacterPoses=%d EnemySequentialStereo=%d LogMatrixFrames=%d StatsEveryNFrames=%d",
                g_config.enableXR ? 1 : 0, g_config.enableStereo ? 1 : 0, g_config.worldScale, g_config.ipdMM,
                g_config.ipdMM > 0.0f ? "" : " (headset)", g_config.lockCamera ? 1 : 0, g_config.lockWorld ? 1 : 0,
                g_config.pairCharacterPoses ? 1 : 0, g_config.enemyStereo ? 1 : 0,
                g_config.logMatrixFrames, g_config.statsEveryNFrames);
    VR_LOG_INFO("Config: MirrorWindow=%d MirrorWidth=%d MirrorHeight=%d",
                g_config.mirrorWindow, g_config.mirrorWidth, g_config.mirrorHeight);
    VR_LOG_INFO("Config: MenuScreen=%d MenuDistance=%.2f m MenuAngleBelow=%.1f deg MenuTextHeight=%.1f mm/m MenuScale=%.2f",
                g_config.menuQuad ? 1 : 0, g_config.menuDistance, g_config.menuAngleBelow,
                g_config.menuTextHeight, g_config.menuScale);
    VR_LOG_INFO("Config: HeadAim=%d GameControls=%d SmoothTurnSpeed=%.0f deg/s SnapTurn=%.0f deg TurnDeadzone=%.2f JumpBoost=%.2f WideCulling=%d "
                "CullMargin=%.0f deg",
                g_config.headAim ? 1 : 0, g_config.gameControls ? 1 : 0, g_config.smoothTurnSpeed,
                g_config.snapTurnDegrees, g_config.turnDeadzone, g_config.jumpBoost, g_config.wideCulling ? 1 : 0, g_config.cullMarginDegrees);
    VR_LOG_INFO("Config: HandAim=%d AimConvergence=%.1f m ArmsFollowControllers=%d GunOffset=(%.1f, %.1f, %.1f) cm "
                "ArmSplit=%.1f cm ArmIK=%d LeftHandRoll=%.0f LeftHandPitch=%.0f LeftHandShift=%.1f cm ScanBracketRange=%.0f cm RiflePitch=%.0f ArmScale=%.2f ArmCaps=%d SolidArms=%d ZoomMagnification=%.2f GunCrosshair=%d CrosshairDepthProbe=%d CullFollowsHead=%d HideGameCrosshair=%d ManualReload=%d SlideRack=%d GunSounds=%d/%d/%d/%d BodyHandScale=%.2f",
                g_config.handAim ? 1 : 0, g_config.aimConvergence, g_config.armsFollowHands ? 1 : 0,
                g_config.gunOffset[0], g_config.gunOffset[1], g_config.gunOffset[2], g_config.armSplit, g_config.armIK ? 1 : 0, g_config.leftHandRoll, g_config.leftHandPitch, g_config.leftHandShift, g_config.scanBracketRange, g_config.riflePitch, g_config.armScale, g_config.armCaps ? 1 : 0, g_config.solidArms ? 1 : 0, g_config.zoomMagnification,
                g_config.gunCrosshair ? 1 : 0, g_config.crosshairProbe ? 1 : 0, g_config.cullFollowsHead ? 1 : 0, g_config.hideCrosshair ? 1 : 0, g_config.manualReload ? 1 : 0, g_config.slideRack ? 1 : 0, g_config.gunSound[0], g_config.gunSound[1], g_config.gunSound[2], g_config.gunSound[3], g_config.bodyHandScale);
    VR_LOG_INFO("Config: WeaponWheel=%d MeleeSwingSpeed=%.1f m/s MutantClawPitch=%.0f MutantVisionStrength=%d MutantVisionClouds=%d "
                "MutantLunge=%.0f cm MutantHeadAim=%d PlasmaThrowScale=%.2f PlasmaRangeScale=%.2f PlasmaImpactDistance=%.1f m",
                g_config.weaponWheel ? 1 : 0, g_config.meleeSwingSpeed, g_config.mutantClawPitch, g_config.mutantVision,
                g_config.mutantVisionClouds ? 1 : 0, g_config.mutantLunge, g_config.mutantHeadAim ? 1 : 0,
                g_config.plasmaThrowScale, g_config.plasmaRangeScale, g_config.plasmaImpactDistance);
    VR_LOG_INFO("Config: BodyBack=%.0f cm BodyBrightness=%.2f BodyOlive=%.2f ScannerOnArm=%d GloveStyle=%d NoSkipCutscenes=%s",
                g_config.bodyBack, g_config.bodyBrightness, g_config.bodyOlive, g_config.scannerOnArm ? 1 : 0,
                g_config.gloveStyle, g_config.noSkipCutscenes[0] ? g_config.noSkipCutscenes : "(none)");
}

} // namespace vr

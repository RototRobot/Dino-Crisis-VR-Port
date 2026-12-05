#include "vr_menu.h"
#include "vr_session.h"
#include "vr_input.h"
#include "head_camera.h"
#include "gun_model.h"
#include "guide.h"
#include "hand_debug.h"
#include "gun_setup.h"
#include "quick_save.h"
#include "tour.h"
#include "ammo_wrist.h"
#include "health_wrist.h"
#include "vr_submit.h"
#include "god_research.h"
#include "../common/config.h"
#include "../common/log.h"

#include <windows.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace dcvr
{
    namespace
    {
        // ---- Layout (texture pixels) ----
        const int kTexW = 1024, kTexH = 876;  // step 171: one row more (the tabs)
        const int kTitleH = 76, kRowH = 43, kPad = 28;
        const int kVisible = 17;                 // rows shown; the rest scroll (step 94; 171: the tabs are the first)
        const int kBarW = 28;                    // the scroll bar, at the right edge
        const int kValueX = 470, kValueW = 520;  // value column
        const float kPanelW = 0.90f;             // metres
        const float kPanelH = kPanelW * kTexH / kTexW;
        const float kPanelDist = 1.1f;

        enum RowKind
        {
            Option,
            Slider,
            Button
        };
        // Rows (step 105: in categories, one open at a time; the last two always show).
        enum
        {
            RCamera,
            RCutscene,
            RBody,
            RHands,
            RMirror,
            RDiorama,
            RWindow,
            RWinW,
            RWinH,
            RWinDist,
            RWinUp,
            RWinReset,
            RMove,
            RTurn,
            RTurnSpeed,
            RSnap,
            RHanded,
            RSticks,
            RAimGrip,
            RHandTrack,
            RHandDebug,
            RHandRecord,
            RVig,
            RVigStr,
            RScale,
            RHeight,
            RReset,
            RLaser,
            RAmmo,
            RHealth,
            RTextBox,
            RTextFollow,
            RStruggle,
            RGunUp,
            RGunFwd,
            RGunTilt,
            RGunSetup,
            RGunRecord,
            RGunPose,
            RFilter,
            RLighting,
            RBright,
            RContrast,
            RGamma,
            RSharpen,
            RPictureReset,
            RShadows,
            RShadowDark,
            RCustom,
            RSoft,
            RSoftAmount,
            RGuide,
            RGuideChapter,
            RGuidePage,
            RGuidePlace,
            RGodFirst,
            RGodLast = RGodFirst + GodTestCount - 1,
            RQuickSave,
            RTour,
            RTourBack,
            RRecenter,
            RClose,
            RCount
        };
        enum
        {
            CView,
            CControls,
            CComfort,
            CGun,
            CGraphics,
            CGuide,
            CCount
        };
        const char* const kCats[CCount] = {"View", "Controls", "Comfort", "Hands", "Graphics and mods", "Walkthrough guide"};
        const char* const kTabs[CCount] = {"View", "Controls", "Comfort", "Hands", "Graphics", "Guide"};
        struct Row
        {
            const char* label;
            RowKind kind;
            int cat;  // -1: always shown, at the end
        };
        const Row kRows[RCount] = {
            {"Camera", Option, CView},
            {"Cutscene view", Option, CView},
            {"First person body", Option, CView},
            {"Controller hands", Option, CGun},
            {"Desktop view", Option, CView},
            {"Diorama view", Option, CView},
            {"Window view", Option, CView},
            {"Window width", Slider, CView},    // step 195: shown while Window view is on
            {"Window height", Slider, CView},
            {"Window distance", Slider, CView},
            {"Window up / down", Slider, CView},
            {"Reset window", Button, CView},
            {"Movement", Option, CControls},
            {"Turning", Option, CControls},
            {"Smooth turn speed", Slider, CControls},
            {"Snap turn angle", Slider, CControls},
            {"Handedness", Option, CGun},
            {"Thumbsticks", Option, CControls},
            {"Aim grip (off hand)", Option, CGun},
            {"Hand tracking (fingers)", Option, CGun},
            {"Hand tracking debug", Option, -2},  // set aside (step 122)
            {"Record hand poses (countdown)", Button, -2},
            {"Comfort vignette", Option, CComfort},
            {"Vignette strength", Slider, CComfort},
            {"World scale", Slider, CView},
            {"Height offset", Slider, CView},
            {"Reset scale and height", Button, CView},
            {"Laser sight", Option, CGun},
            {"Ammo on wrist", Option, CGun},
            {"Health on wrist", Option, CGun},
            {"Text box", Option, CView},
            {"Text follows view", Option, CView},
            {"Break free hint", Option, CView},
            {"Gun up", Slider, CGun},
            {"Gun forward", Slider, CGun},
            {"Gun angle", Slider, CGun},
            {"Gun pose setup", Option, -2},
            {"Record gun grip (countdown)", Button, -2},
            {"Gun pose", Option, -2},
            {"Texture filtering", Option, CGraphics},
            {"Model lighting", Option, CGraphics},
            {"Brightness", Slider, CGraphics},
            {"Contrast", Slider, CGraphics},
            {"Gamma", Slider, CGraphics},
            {"Sharpening", Slider, CGraphics},
            {"Reset picture", Button, CGraphics},
            {"Shadows", Option, CGraphics},
            {"Shadow darkness", Slider, CGraphics},
            {"Custom models", Option, CGraphics},
            {"Soft body", Option, CGraphics},
            {"Soft body amount", Slider, CGraphics},
            {"Show guide", Option, CGuide},
            {"Chapter", Option, CGuide},
            {"Page", Slider, CGuide},
            {"Move guide to other hand", Button, CGuide},
            {"God test: lift Regina", Button, -2},  // step 171: out of the menu
            {"God test: push Regina", Button, -2},  // step 171: out of the menu
            {"God test: lift dinosaur", Button, -2},  // step 171: out of the menu
            {"God test: push dinosaur", Button, -2},  // step 171: out of the menu
            {"God test: snapshot", Button, -2},  // step 171: out of the menu
            {"Quick save (test)", Button, -1},
            {"Room tour: next room", Button, -1},
            {"Room tour: previous room", Button, -1},
            {"Recentre view", Button, -1},
            {"Close and save", Button, -1},
        };

        // What is shown, top to bottom: a row (below RCount) or a category's header (RCount + its number).
        int g_list[RCount + CCount];
        int g_listN = 0;
        int g_openCat = 0;  // the tab shown, kept while the game runs
        DWORD g_recentreAt = 0;  // step 171: when the countdown ends (0: none)

        // Step 171 (user: "move the heads into tabs at the top"): the first entry is the tab bar (RCount + the
        // open tab), then that tab's rows, then the rows always shown.
        int TabCount();  // below

        void BuildList()
        {
            if (g_openCat >= TabCount())
                g_openCat = 0;  // the guide went away
            g_listN = 0;
            g_list[g_listN++] = RCount + g_openCat;
            for (int r = 0; r < RCount; ++r)
                if (kRows[r].cat == g_openCat && (g_config.windowView || r < RWinW || r > RWinReset))
                    g_list[g_listN++] = r;
            for (int r = 0; r < RCount; ++r)
                if (kRows[r].cat == -1 && (r != RQuickSave || g_config.quickSave) && (r != RTour || g_config.tour) &&
                    (r != RTourBack || g_config.tour) &&
                    (r < RGodFirst || r > RGodLast || g_config.godResearch))  // -2: set aside, not shown
                    g_list[g_listN++] = r;
        }

        bool g_open = false;
        bool g_dirty = true;
        int g_sel = 0;
        int g_hover = -1;
        int g_dragRow = -1;
        int g_scroll = 0;            // first row shown
        bool g_dragBar = false;

        void ShowRow(int row)
        {
            if (row < g_scroll)
                g_scroll = row;
            else if (row >= g_scroll + kVisible)
                g_scroll = row - kVisible + 1;
            const int top = g_listN > kVisible ? g_listN - kVisible : 0;
            g_scroll = g_scroll < 0 ? 0 : (g_scroll > top ? top : g_scroll);
        }
        bool g_lastTrigger = false, g_lastLower = false, g_lastUpper = false;
        DWORD g_stickRepeat = 0;
        int g_stickDirY = 0, g_stickDirX = 0;

        // Panel frame in the room (OpenVR axes, metres).
        float g_center[3], g_right[3], g_up[3], g_normal[3];
        // Laser this frame.
        bool g_rayValid = false, g_hit = false;
        float g_rayFrom[3], g_rayTo[3];
        float g_hitU = 0.0f, g_hitV = 0.0f;

        // The walkthrough's panel (step 106): fixed in the room where it was put, facing the head.
        // A hand touching it turns a page (left half back, right half on); with the menu open the
        // laser's trigger does too.
        struct Panel
        {
            float c[3], r[3], u[3], n[3];  // centre, right, up, toward the viewer
            float w, h;                     // metres
        };
        const float kGuideW = 0.40f, kGuideH = kGuideW * kGuideTexH / kGuideTexW;
        const float kTouchIn = 0.05f, kTouchOut = 0.08f;  // metres off the panel
        Panel g_guide = {};
        bool g_guidePlaced = false, g_guideHit = false, g_touching[2] = {true, true};
        float g_guideU = 0.0f;
        DWORD g_touchNext = 0;
        IDirect3DTexture9* g_guideTex = nullptr;
        IDirect3DDevice9* g_guideDevice = nullptr;
        int g_guideTexPage = -1;  // the page in the texture

        // GDI canvas and the texture it is uploaded to.
        HDC g_dc = nullptr;
        HBITMAP g_bmp = nullptr;
        uint32_t* g_px = nullptr;
        HFONT g_font = nullptr, g_fontTitle = nullptr;
        IDirect3DTexture9* g_tex = nullptr;
        IDirect3DDevice9* g_texDevice = nullptr;

        // ---- Values ----
        int CameraMode()
        {
            return !HeadCameraChase() ? 0 : (HeadCameraFirstPerson() ? 2 : 1);
        }

        void SetCameraMode(int m)
        {
            if (m == 0)
                HeadCameraSetChase(false);
            else if (m == 1)
            {
                if (!HeadCameraChase())
                    HeadCameraSetChase(true);
                if (HeadCameraFirstPerson())
                    HeadCameraSetFirstPerson(false);
            }
            else
                HeadCameraSetFirstPerson(true);
        }

        // Step 179: the tabs shown -- the Guide tab (the last) only when a guide is installed.
        int TabCount()
        {
            return GuideAvailable() ? CCount : CCount - 1;
        }

        // Shows one tab, the selection on the tab bar.
        void OpenCategory(int cat)
        {
            const int n = TabCount();
            g_openCat = ((cat % n) + n) % n;
            BuildList();
            g_sel = 0;
            g_scroll = 0;
            g_dirty = true;
        }

        // The tab under x (texture pixels) on the tab bar.
        int TabAt(float uPx)
        {
            const float x0 = 8.0f, x1 = (float)(kTexW - kBarW - 6);
            const int n = TabCount();
            int t = (int)((uPx - x0) / (x1 - x0) * n);
            return t < 0 ? 0 : (t >= n ? n - 1 : t);
        }

        float Clamp01(float u)
        {
            return u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
        }

        // Slider rows: value <-> 0..1.
        float SliderGet(int row)
        {
            const Config& c = g_config;
            switch (row)
            {
            case RTurnSpeed:
                return Clamp01((c.chaseTurnSpeed - 30.0f) / 330.0f);
            case RSnap:
                return Clamp01((c.chaseSnapDegrees - 15.0f) / 75.0f);
            case RVigStr:
                return Clamp01(c.vignetteStrength);
            case RSoftAmount:
                return Clamp01(c.bodySoftAmount / 2.0f);  // 0 .. 2
            case RGunUp:
                return Clamp01((c.gunModelUp + 80.0f) / 160.0f);  // -80 .. 80 units
            case RGunFwd:
                return Clamp01((c.gunModelForward + 80.0f) / 160.0f);
            case RGunTilt:
                return Clamp01((c.fpGunPitch + 20.0f) / 80.0f);  // -20 .. 60 degrees, + muzzle down
            case RScale:
                return Clamp01(logf(c.worldScale / 0.25f) / logf(16.0f));  // 0.25 .. 4, 1.0 in the middle
            case RHeight:
                return Clamp01((c.heightOffset + 1.0f) / 2.5f);  // -1 .. +1.5 m
            case RWinW:
                return Clamp01((c.windowWidth - 0.4f) / 2.6f);  // 0.4 .. 3 m
            case RWinH:
                return Clamp01((c.windowHeight - 0.3f) / 1.7f);  // 0.3 .. 2 m
            case RWinDist:
                return Clamp01((c.windowDistance - 0.4f) / 2.6f);  // 0.4 .. 3 m
            case RWinUp:
                return Clamp01((-c.windowDrop + 1.0f) / 1.6f);  // 1 m below .. 0.6 m above eye level
            case RGuidePage:
                return GuidePageCount() > 1 ? (float)GuidePage() / (GuidePageCount() - 1) : 0.0f;
            case RBright:
                return Clamp01((c.brightness + 0.3f) / 0.6f);  // -0.3 .. 0.3
            case RContrast:
                return Clamp01((c.contrast - 0.5f) / 1.0f);  // 0.5 .. 1.5
            case RGamma:
                return Clamp01(logf(c.gamma / 0.5f) / logf(4.0f));  // 0.5 .. 2, 1 in the middle
            case RSharpen:
                return Clamp01(c.sharpen);
            case RShadowDark:
                return Clamp01(c.shadowStrength);
            }
            return 0.0f;
        }

        void SliderSet(int row, float u)
        {
            Config& c = g_config;
            u = Clamp01(u);
            switch (row)
            {
            case RTurnSpeed:
                c.chaseTurnSpeed = floorf((30.0f + u * 330.0f) / 5.0f + 0.5f) * 5.0f;
                break;
            case RSnap:
                c.chaseSnapDegrees = floorf((15.0f + u * 75.0f) / 5.0f + 0.5f) * 5.0f;
                break;
            case RVigStr:
                c.vignetteStrength = floorf(u * 20.0f + 0.5f) / 20.0f;
                break;
            case RSoftAmount:
                c.bodySoftAmount = floorf(u * 20.0f + 0.5f) / 10.0f;
                break;
            case RGunUp:
                c.gunModelUp = floorf(-80.0f + u * 160.0f + 0.5f);
                break;
            case RGunFwd:
                c.gunModelForward = floorf(-80.0f + u * 160.0f + 0.5f);
                break;
            case RGunTilt:
                c.fpGunPitch = floorf(-20.0f + u * 80.0f + 0.5f);
                break;
            case RScale:
            {
                float s = 0.25f * powf(16.0f, u);
                if (fabsf(logf(s)) < 0.07f)
                    s = 1.0f;  // the sticky notch at life size
                c.worldScale = floorf(s * 100.0f + 0.5f) / 100.0f;
                break;
            }
            case RGuidePage:
                GuideSetPage((int)floorf(u * (GuidePageCount() - 1) + 0.5f));
                break;
            case RBright:
                c.brightness = floorf((-0.3f + u * 0.6f) * 100.0f + 0.5f) / 100.0f;
                break;
            case RContrast:
                c.contrast = floorf((0.5f + u) * 20.0f + 0.5f) / 20.0f;
                break;
            case RGamma:
            {
                float g = 0.5f * powf(4.0f, u);
                if (fabsf(logf(g)) < 0.05f)
                    g = 1.0f;  // the sticky notch
                c.gamma = floorf(g * 20.0f + 0.5f) / 20.0f;
                break;
            }
            case RSharpen:
                c.sharpen = floorf(u * 20.0f + 0.5f) / 20.0f;
                break;
            case RShadowDark:
                c.shadowStrength = floorf(u * 20.0f + 0.5f) / 20.0f;
                break;
            case RWinW:
                c.windowWidth = floorf((0.4f + u * 2.6f) * 20.0f + 0.5f) / 20.0f;
                break;
            case RWinH:
                c.windowHeight = floorf((0.3f + u * 1.7f) * 20.0f + 0.5f) / 20.0f;
                break;
            case RWinDist:
                c.windowDistance = floorf((0.4f + u * 2.6f) * 20.0f + 0.5f) / 20.0f;
                break;
            case RWinUp:
            {
                float up = -1.0f + u * 1.6f;
                if (fabsf(up) < 0.02f)
                    up = 0.0f;
                c.windowDrop = -floorf(up * 100.0f + 0.5f) / 100.0f;
                if (c.windowDrop == 0.0f)
                    c.windowDrop = 0.0f;  // no "-0.00"
                break;
            }
            case RHeight:
            {
                float h = -1.0f + u * 2.5f;
                if (fabsf(h) < 0.03f)
                    h = 0.0f;
                c.heightOffset = floorf(h * 100.0f + 0.5f) / 100.0f;
                break;
            }
            }
            g_dirty = true;
        }

        void ValueText(int row, char* out, size_t n)
        {
            const Config& c = g_config;
            static const char* kCam[3] = {"Fixed", "Third person", "First person"};
            switch (row)
            {
            case RCamera:
                snprintf(out, n, "<  %s  >", kCam[CameraMode()]);
                return;
            case RHands:
            {
                static const char* kHands[3] = {"Off", "On", "Ghost"};
                snprintf(out, n, "<  %s  >", kHands[c.vrHands >= 0 && c.vrHands <= 2 ? c.vrHands : 0]);
                return;
            }
            case RBody:
            {
                static const char* kBody[3] = {"Hidden", "Full body", "Hands only"};
                snprintf(out, n, "<  %s  >", kBody[c.fpBody >= 0 && c.fpBody <= 2 ? c.fpBody : 0]);
                return;
            }
            case RAmmo:
                snprintf(out, n, "<  %s  >", c.ammoWrist ? "On" : "Off");
                return;
            case RHealth:
                snprintf(out, n, "<  %s  >", c.healthWrist ? "On" : "Off");
                return;
            case RTextBox:
                snprintf(out, n, "<  %s  >", c.textBox ? "On" : "Off");
                return;
            case RHandTrack:
            {
                // Read when the game starts (SteamVR Input): a change shows from the next start.
                static const int s_started = g_config.steamvrInput;
                snprintf(out, n, "<  %s%s  >", c.steamvrInput ? "On" : "Off",
                         (c.steamvrInput != 0) != (s_started != 0) ? " (restart)" : "");
                return;
            }
            case RTextFollow:
                snprintf(out, n, "<  %s  >", c.textFollow ? "Fixed to view" : "In the room");
                return;
            case RStruggle:
                snprintf(out, n, "<  %s  >", c.struggleHint ? "On" : "Off");
                return;
            case RLaser:
            {
                static const char* kLaser[3] = {"Off", "While aiming", "Always"};
                snprintf(out, n, "<  %s  >", kLaser[c.fpLaser >= 0 && c.fpLaser <= 2 ? c.fpLaser : 0]);
                return;
            }
            case RCustom:
                snprintf(out, n, "<  %s  >", c.customModels ? "On" : "Off");
                return;
            case RSoft:
                snprintf(out, n, "<  %s  >", c.bodySoft ? "On" : "Off");
                return;
            case RMirror:
                snprintf(out, n, "<  %s  >", c.desktopMirror ? "Headset" : "Game");
                return;
            case RDiorama:
                snprintf(out, n, "<  %s  >", c.diorama ? "On" : "Off");
                return;
            case RWindow:
                snprintf(out, n, "<  %s  >", c.windowView ? "On" : "Off");
                return;
            case RHanded:
                snprintf(out, n, "<  %s  >", c.leftHanded ? "Left" : "Right");
                return;
            case RHandDebug:
                snprintf(out, n, "<  %s  >", HandDebugOn() ? "On: game input off" : "Off");
                return;
            case RAimGrip:
                snprintf(out, n, "<  %s  >", c.aimGripToggle ? "Toggle" : "Hold");
                return;
            case RSticks:
                // The controller whose stick moves: the role's, mirrored when left-handed.
                snprintf(out, n, "<  %s moves  >", ((c.padMoveStick == 1) != (c.leftHanded != 0)) ? "Right" : "Left");
                return;
            case RSoftAmount:
                snprintf(out, n, "%.1fx", c.bodySoftAmount);
                return;
            case RGunUp:
                snprintf(out, n, "%+.0f mm", c.gunModelUp);
                return;
            case RGunFwd:
                snprintf(out, n, "%+.0f mm", c.gunModelForward);
                return;
            case RGunTilt:
                snprintf(out, n, "%.0f deg %s", fabsf(c.fpGunPitch), c.fpGunPitch < 0.0f ? "up" : "down");
                return;
            case RGunSetup:
                snprintf(out, n, "<  %s  >", GunSetupActive() ? "On: gun held still" : "Off");
                return;
            case RGunPose:
                snprintf(out, n, "<  %s  >", c.gunPose ? "Recorded" : "Gun angle");
                return;
            case RCutscene:
                snprintf(out, n, "<  %s  >", c.chaseAutoCutscene ? "Original" : "Current");
                return;
            case RMove:
                snprintf(out, n, "<  %s  >", c.modernMovement ? "Modern" : "Tank");
                return;
            case RTurn:
                snprintf(out, n, "<  %s  >", c.chaseTurnMode == 1 ? "Snap" : "Smooth");
                return;
            case RVig:
                snprintf(out, n, "<  %s  >", c.vignetteMode > 0 ? "On" : "Off");
                return;
            case RTurnSpeed:
                snprintf(out, n, "%.0f deg/s", c.chaseTurnSpeed);
                return;
            case RSnap:
                snprintf(out, n, "%.0f deg", c.chaseSnapDegrees);
                return;
            case RVigStr:
                snprintf(out, n, "%.0f%%", c.vignetteStrength * 100.0f);
                return;
            case RScale:
                snprintf(out, n, "%.2fx", c.worldScale);
                return;
            case RHeight:
                snprintf(out, n, "%+.2f m", c.heightOffset);
                return;
            case RWinW:
                snprintf(out, n, "%.2f m", c.windowWidth);
                return;
            case RWinH:
                snprintf(out, n, "%.2f m", c.windowHeight);
                return;
            case RWinDist:
                snprintf(out, n, "%.2f m", c.windowDistance);
                return;
            case RWinUp:
                snprintf(out, n, "%+.2f m", -c.windowDrop);
                return;
            case RGuide:
            {
                static const char* kMode[3] = {"Off", "With this menu", "Always"};
                if (!GuideAvailable())
                    snprintf(out, n, "None installed");
                else
                    snprintf(out, n, "<  %s  >", kMode[c.guideMode >= 0 && c.guideMode <= 2 ? c.guideMode : 0]);
                return;
            }
            case RGuideChapter:
                snprintf(out, n, "<  %s  >", GuideAvailable() ? GuideChapterName(GuideChapterOfPage(GuidePage())) : "-");
                return;
            case RGuidePage:
                snprintf(out, n, "%d / %d", GuidePage() + 1, GuidePageCount());
                return;
            case RFilter:
            {
                static const char* kFilter[3] = {"Game's (F7)", "Smooth", "Sharp"};
                snprintf(out, n, "<  %s  >", kFilter[c.textureFilter >= 0 && c.textureFilter <= 2 ? c.textureFilter : 0]);
                return;
            }
            case RLighting:
            {
                // By value (step 142): 0 flat, 1 soft, 2 sharp, 3 off.
                static const char* kLight[4] = {"Flat", "Soft", "Sharp", "Off"};
                snprintf(out, n, "<  %s  >", kLight[c.modelLighting >= 0 && c.modelLighting <= 3 ? c.modelLighting : 1]);
                return;
            }
            case RBright:
                snprintf(out, n, "%+.0f%%", c.brightness * 100.0f);
                return;
            case RContrast:
                snprintf(out, n, "%.0f%%", c.contrast * 100.0f);
                return;
            case RGamma:
                snprintf(out, n, "%.2f", c.gamma);
                return;
            case RSharpen:
                snprintf(out, n, "%.0f%%", c.sharpen * 100.0f);
                return;
            case RShadows:
                snprintf(out, n, "<  %s  >", c.softShadows ? "Soft" : "Game's");
                return;
            case RShadowDark:
                snprintf(out, n, "%.0f%%", c.shadowStrength * 100.0f);
                return;
            }
            out[0] = 0;
        }

        // Option rows: step forward / back.
        void OptionStep(int row, int dir)
        {
            Config& c = g_config;
            switch (row)
            {
            case RCamera:
                SetCameraMode((CameraMode() + (dir > 0 ? 1 : 2)) % 3);
                break;
            case RBody:
                c.fpBody = (c.fpBody + (dir > 0 ? 1 : 2)) % 3;
                break;
            case RHands:
                c.vrHands = (c.vrHands + (dir > 0 ? 1 : 2)) % 3;
                break;
            case RLaser:
                c.fpLaser = (c.fpLaser + (dir > 0 ? 1 : 2)) % 3;
                break;
            case RAmmo:
                c.ammoWrist = !c.ammoWrist;
                break;
            case RHealth:
                c.healthWrist = !c.healthWrist;
                break;
            case RTextBox:
                c.textBox = !c.textBox;
                break;
            case RHandTrack:
                c.steamvrInput = !c.steamvrInput;
                Log("menu: hand tracking (SteamVR Input) %s -- from the next start", c.steamvrInput ? "on" : "off");
                break;
            case RTextFollow:
                c.textFollow = !c.textFollow;
                break;
            case RStruggle:
                c.struggleHint = !c.struggleHint;
                break;
            case RCustom:
                c.customModels = !c.customModels;
                break;
            case RSoft:
                c.bodySoft = !c.bodySoft;
                break;
            case RMirror:
                c.desktopMirror = !c.desktopMirror;
                break;
            case RDiorama:
                c.diorama = !c.diorama;
                if (c.diorama && HeadCameraFirstPerson())
                    SetCameraMode(1);  // step 166: Diorama is third person or fixed only
                Log("menu: diorama view %s (scale %.2f, view raised %.2f m)", c.diorama ? "on" : "off", c.dioramaScale,
                    c.dioramaHeight);
                break;
            case RWindow:
                c.windowView = !c.windowView;
                BuildList();  // step 195: its size rows show only while it is on
                break;
            case RHanded:
                c.leftHanded = !c.leftHanded;
                break;
            case RSticks:
                c.padMoveStick = c.padMoveStick == 1 ? 0 : 1;
                break;
            case RAimGrip:
                c.aimGripToggle = !c.aimGripToggle;
                break;
            case RHandDebug:
                HandDebugSet(!HandDebugOn());
                break;
            case RCutscene:
                c.chaseAutoCutscene = !c.chaseAutoCutscene;
                break;
            case RMove:
                HeadCameraSetModern(!c.modernMovement);
                break;
            case RTurn:
                c.chaseTurnMode = c.chaseTurnMode == 1 ? 0 : 1;
                break;
            case RVig:
                c.vignetteMode = c.vignetteMode > 0 ? 0 : 1;
                break;
            case RFilter:
                c.textureFilter = (c.textureFilter + (dir > 0 ? 1 : 2)) % 3;
                break;
            case RGunSetup:
                GunSetupToggle();
                break;
            case RGunPose:
                c.gunPose = !c.gunPose;
                break;
            case RShadows:
                c.softShadows = !c.softShadows;
                break;
            case RLighting:
            {
                // Shown in the order Off, Flat, Soft, Sharp.
                static const int kOrder[4] = {3, 0, 1, 2};
                int at = 0;
                while (at < 3 && kOrder[at] != c.modelLighting)
                    ++at;
                c.modelLighting = kOrder[(at + (dir > 0 ? 1 : 3)) % 4];
            }
                break;
            case RGuide:
                if (GuideAvailable())
                    c.guideMode = (c.guideMode + (dir > 0 ? 1 : 2)) % 3;
                break;
            case RGuideChapter:
            {
                // Back from inside a chapter goes to its start, as a book's.
                const int ch = GuideChapterOfPage(GuidePage()), count = GuideChapterCount();
                if (dir < 0 && GuidePage() != GuideChapterPage(ch))
                    GuideSetPage(GuideChapterPage(ch));
                else if (count > 0)
                    GuideSetPage(GuideChapterPage((ch + (dir > 0 ? 1 : count - 1)) % count));
                break;
            }
            }
            g_dirty = true;
        }

        void Save()
        {
            char ini[MAX_PATH], v[32];
            snprintf(ini, sizeof(ini), "%s\\dcvr.ini", g_dllDir);
            const Config& c = g_config;
            auto put = [&](const char* sec, const char* key, const char* fmt, double val) {
                snprintf(v, sizeof(v), fmt, val);
                WritePrivateProfileStringA(sec, key, v, ini);
            };
            put("vr", "camera_mode", "%.0f", CameraMode());
            put("vr", "fp_body", "%.0f", c.fpBody);
            put("vr", "vr_hands", "%.0f", c.vrHands);
            put("vr", "chase_auto_cutscene", "%.0f", c.chaseAutoCutscene);
            put("vr", "fp_laser", "%.0f", c.fpLaser);
            put("vr", "ammo_wrist", "%.0f", c.ammoWrist);
            put("vr", "health_wrist", "%.0f", c.healthWrist);
            put("vr", "text_box", "%.0f", (float)c.textBox);
            put("controls", "steamvr_input", "%.0f", (float)c.steamvrInput);
            put("vr", "text_follow", "%.0f", (float)c.textFollow);
            put("vr", "struggle_hint", "%.0f", (float)c.struggleHint);
            put("vr", "custom_models", "%.0f", c.customModels);
            put("vr", "body_soft", "%.0f", c.bodySoft);
            put("vr", "desktop_mirror", "%.0f", c.desktopMirror);
            put("vr", "diorama", "%.0f", c.diorama);
            put("vr", "window_view", "%.0f", c.windowView);
            put("vr", "window_width", "%.2f", c.windowWidth);
            put("vr", "window_height", "%.2f", c.windowHeight);
            put("vr", "window_distance", "%.2f", c.windowDistance);
            put("vr", "window_drop", "%.2f", c.windowDrop);
            put("vr", "body_soft_amount", "%.1f", c.bodySoftAmount);
            put("controls", "modern_movement", "%.0f", c.modernChase);
            put("controls", "modern_movement_fixed", "%.0f", c.modernFixed);
            put("vr", "chase_turn_mode", "%.0f", c.chaseTurnMode);
            put("vr", "chase_turn_speed", "%.0f", c.chaseTurnSpeed);
            put("vr", "chase_snap_degrees", "%.0f", c.chaseSnapDegrees);
            put("comfort", "vignette", "%.0f", c.vignetteMode);
            put("comfort", "vignette_strength", "%.2f", c.vignetteStrength);
            put("vr", "world_scale", "%.2f", c.worldScale);
            put("vr", "height_offset", "%.2f", c.heightOffset);
            put("vr", "fp_gun_pitch", "%.0f", c.fpGunPitch);
            put("controls", "left_handed", "%.0f", c.leftHanded);
            put("controls", "move_stick", "%.0f", c.padMoveStick);
            put("controls", "aim_grip_toggle", "%.0f", c.aimGripToggle);
            put("gun_pose", "on", "%.0f", c.gunPose);
            put("guide", "mode", "%.0f", c.guideMode);
            put("graphics", "texture_filter", "%.0f", c.textureFilter);
            put("graphics", "model_lighting", "%.0f", c.modelLighting);
            put("graphics", "brightness", "%.2f", c.brightness);
            put("graphics", "contrast", "%.2f", c.contrast);
            put("graphics", "gamma", "%.2f", c.gamma);
            put("graphics", "sharpen", "%.2f", c.sharpen);
            put("graphics", "soft_shadows", "%.0f", c.softShadows);
            put("graphics", "shadow_strength", "%.2f", c.shadowStrength);
            if (GuideAvailable())
                put("guide", "page", "%.0f", GuidePage());
            GunModelSave();
            Log("menu: settings saved (camera %d, %s movement, %s turning %.0f deg/s / %.0f deg, vignette %d %.2f, "
                "scale %.2f, height %.2f)",
                CameraMode(), c.modernMovement ? "modern" : "tank", c.chaseTurnMode == 1 ? "snap" : "smooth",
                c.chaseTurnSpeed, c.chaseSnapDegrees, c.vignetteMode, c.vignetteStrength, c.worldScale, c.heightOffset);
        }

        bool GuideShown()
        {
            const int m = g_config.guideMode;
            return (m == 2 || (m == 1 && g_open)) && GuideAvailable();
        }

        // Facing the head: up is the room's, the normal level toward the head.
        void FaceHead(Panel& p, const float head[3])
        {
            float f[3] = {p.c[0] - head[0], 0.0f, p.c[2] - head[2]};
            const float l = sqrtf(f[0] * f[0] + f[2] * f[2]);
            if (l < 1e-3f)
            {
                f[0] = 0.0f;
                f[2] = -1.0f;
            }
            else
            {
                f[0] /= l;
                f[2] /= l;
            }
            p.u[0] = 0.0f;
            p.u[1] = 1.0f;
            p.u[2] = 0.0f;
            p.r[0] = -f[2];  // forward x up
            p.r[1] = 0.0f;
            p.r[2] = f[0];
            for (int i = 0; i < 3; ++i)
                p.n[i] = -f[i];
        }

        // At the hand without the gun (the button), else to the front left at arm's length.
        void PlaceGuide(bool atHand)
        {
            float head[3], fwd[3], o[3], d[3];
            if (!VrHeadInRoom(head, fwd))
                return;
            g_guide.w = kGuideW;
            g_guide.h = kGuideH;
            if (atHand && VrControllerRay(1 - VrGunHand(), o, d))
                memcpy(g_guide.c, o, sizeof(o));
            else
            {
                float f[3] = {fwd[0], 0.0f, fwd[2]};
                const float l = sqrtf(f[0] * f[0] + f[2] * f[2]);
                if (l < 1e-3f)
                {
                    f[0] = 0.0f;
                    f[2] = -1.0f;
                }
                else
                {
                    f[0] /= l;
                    f[2] /= l;
                }
                const float left[3] = {f[2], 0.0f, -f[0]};
                for (int i = 0; i < 3; ++i)
                    g_guide.c[i] = head[i] + f[i] * 0.5f + left[i] * 0.45f;
                g_guide.c[1] -= 0.15f;
            }
            FaceHead(g_guide, head);
            g_guidePlaced = true;
            g_touching[0] = g_touching[1] = true;  // a hand already there turns nothing until it leaves
            Log("guide: placed %s", atHand ? "at the hand" : "to the front left");
        }

        // Where a ray meets a panel's front: u, v across it and the distance, or false.
        bool RayPanel(const Panel& p, const float o[3], const float d[3], float* u, float* v, float* t)
        {
            const float dn = d[0] * p.n[0] + d[1] * p.n[1] + d[2] * p.n[2];
            if (dn > -1e-4f)
                return false;
            const float th = ((p.c[0] - o[0]) * p.n[0] + (p.c[1] - o[1]) * p.n[1] + (p.c[2] - o[2]) * p.n[2]) / dn;
            if (th <= 0.0f || th >= 10.0f)
                return false;
            float rel[3];
            for (int i = 0; i < 3; ++i)
                rel[i] = o[i] + d[i] * th - p.c[i];
            *u = (rel[0] * p.r[0] + rel[1] * p.r[1] + rel[2] * p.r[2]) / p.w + 0.5f;
            *v = 0.5f - (rel[0] * p.u[0] + rel[1] * p.u[1] + rel[2] * p.u[2]) / p.h;
            *t = th;
            return *u >= 0.0f && *u <= 1.0f && *v >= 0.0f && *v <= 1.0f;
        }

        void TurnPage(float u)
        {
            GuideSetPage(GuidePage() + (u >= 0.5f ? 1 : -1));
            g_dirty = true;  // the menu's Page row
        }

        // A hand coming onto the panel turns a page; it turns another only after leaving.
        void GuideTouch()
        {
            const DWORD now = GetTickCount();
            for (int h = 0; h < 2; ++h)
            {
                float o[3], d[3];
                if (!VrControllerRay(h, o, d))
                    continue;
                float rel[3];
                for (int i = 0; i < 3; ++i)
                    rel[i] = o[i] - g_guide.c[i];
                const float dn = rel[0] * g_guide.n[0] + rel[1] * g_guide.n[1] + rel[2] * g_guide.n[2];
                const float u = (rel[0] * g_guide.r[0] + rel[1] * g_guide.r[1] + rel[2] * g_guide.r[2]) / g_guide.w + 0.5f;
                const float v = 0.5f - (rel[0] * g_guide.u[0] + rel[1] * g_guide.u[1] + rel[2] * g_guide.u[2]) / g_guide.h;
                const bool over = u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f;
                if (!g_touching[h] && over && fabsf(dn) < kTouchIn)
                {
                    g_touching[h] = true;
                    if ((int)(now - g_touchNext) >= 0)
                    {
                        TurnPage(u);
                        g_touchNext = now + 350;
                    }
                }
                else if (g_touching[h] && (!over || fabsf(dn) > kTouchOut))
                    g_touching[h] = false;
            }
        }

        // A shown entry: a category opens or closes, a row acts.
        void Activate(int entry, float uPx)
        {
            if (entry < 0 || entry >= g_listN)
                return;
            const int row = g_list[entry];
            if (row >= RCount)
            {
                // The tab bar: the tab clicked; A (no position) the next one.
                OpenCategory(uPx >= 0.0f ? TabAt(uPx) : g_openCat + 1);
                return;
            }
            switch (kRows[row].kind)
            {
            case Option:
                // Left part of the value column steps back, the rest forward.
                OptionStep(row, uPx >= 0.0f && uPx < kValueX + kValueW * 0.3f ? -1 : 1);
                break;
            case Slider:
                break;  // dragging handles it
            case Button:
                if (row == RReset)
                {
                    g_config.worldScale = 1.0f;
                    g_config.heightOffset = 0.0f;
                }
                else if (row == RWinReset)
                {
                    g_config.windowWidth = 1.2f;
                    g_config.windowHeight = 0.9f;
                    g_config.windowDistance = 1.0f;
                    g_config.windowDrop = 0.15f;
                }
                else if (row == RRecenter)
                {
                    // Step 171: a 4 s countdown first, to look ahead (the menu may be closed meanwhile).
                    g_recentreAt = GetTickCount() + 4000;
                    Log("menu: recentre in 4 s");
                }
                else if (row == RQuickSave)
                    QuickSaveRequest();
                else if (row >= RGodFirst && row <= RGodLast)
                    GodResearchRequest(row - RGodFirst);
                else if (row == RTour)
                    TourRequestNext();
                else if (row == RTourBack)
                    TourRequestPrevious();
                else if (row == RHandRecord)
                    HandDebugRecord();
                else if (row == RGunRecord)
                    GunSetupRecord();
                else if (row == RGuidePlace)
                    PlaceGuide(true);
                else if (row == RPictureReset)
                {
                    g_config.brightness = 0.0f;
                    g_config.contrast = 1.0f;
                    g_config.gamma = 1.0f;
                    g_config.sharpen = 0.0f;
                }
                else if (row == RClose)
                    VrMenuToggle();
                g_dirty = true;
                break;
            }
        }

        // ---- Drawing the panel image (GDI) ----
        bool EnsureCanvas()
        {
            if (g_px)
                return true;
            BITMAPINFO bi = {};
            bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
            bi.bmiHeader.biWidth = kTexW;
            bi.bmiHeader.biHeight = -kTexH;  // top-down
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            g_dc = CreateCompatibleDC(nullptr);
            g_bmp = CreateDIBSection(g_dc, &bi, DIB_RGB_COLORS, (void**)&g_px, nullptr, 0);
            if (!g_dc || !g_bmp || !g_px)
            {
                Log("menu: could not create the drawing surface");
                return false;
            }
            SelectObject(g_dc, g_bmp);
            g_font = CreateFontA(30, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0,
                                 "Segoe UI");
            g_fontTitle = CreateFontA(38, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0,
                                      "Segoe UI");
            return true;
        }

        void Fill(int x0, int y0, int x1, int y1, COLORREF c)
        {
            RECT r = {x0, y0, x1, y1};
            HBRUSH b = CreateSolidBrush(c);
            FillRect(g_dc, &r, b);
            DeleteObject(b);
        }

        void Text(const char* s, int x0, int y0, int x1, int y1, COLORREF c, UINT align, HFONT f)
        {
            SelectObject(g_dc, f);
            SetTextColor(g_dc, c);
            SetBkMode(g_dc, TRANSPARENT);
            RECT r = {x0, y0, x1, y1};
            DrawTextA(g_dc, s, -1, &r, align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }

        void Paint()
        {
            Fill(0, 0, kTexW, kTexH, RGB(24, 28, 32));
            Fill(0, 0, kTexW, kTitleH, RGB(120, 30, 26));
            Text("Dino Crisis VR  -  Settings", kPad, 0, kTexW - kPad, kTitleH, RGB(255, 255, 255), DT_LEFT,
                 g_fontTitle);
            ShowRow(g_sel);
            if (g_listN > kVisible)
            {
                // The bar: its track over the rows, the thumb where the shown rows are.
                const int t0 = kTitleH + 8, t1 = kTitleH + 8 + kVisible * kRowH - 4;
                const int h0 = t0 + (t1 - t0) * g_scroll / g_listN, h1 = t0 + (t1 - t0) * (g_scroll + kVisible) / g_listN;
                Fill(kTexW - kBarW, t0, kTexW - 8, t1, RGB(40, 44, 50));
                Fill(kTexW - kBarW + 4, h0, kTexW - 12, h1, g_dragBar ? RGB(255, 210, 120) : RGB(120, 126, 136));
            }
            for (int e = g_scroll; e < g_listN && e < g_scroll + kVisible; ++e)
            {
                const int y0 = kTitleH + 8 + (e - g_scroll) * kRowH, y1 = y0 + kRowH - 4;
                const bool sel = e == g_sel, hov = e == g_hover;
                const int i = g_list[e];
                if (i >= RCount)
                {
                    // The tab bar: every tab, the open one lit.
                    const int bx0 = 8, bx1 = kTexW - kBarW - 6;
                    const int nTabs = TabCount();
                    for (int t = 0; t < nTabs; ++t)
                    {
                        const int tx0 = bx0 + (bx1 - bx0) * t / nTabs, tx1 = bx0 + (bx1 - bx0) * (t + 1) / nTabs - 4;
                        const bool on = t == g_openCat;
                        Fill(tx0, y0, tx1, y1, on ? RGB(150, 46, 38) : (sel || hov ? RGB(80, 40, 36) : RGB(56, 32, 30)));
                        if (on)
                            Fill(tx0, y1 - 4, tx1, y1, RGB(255, 210, 120));
                        Text(kTabs[t], tx0, y0, tx1, y1, on ? RGB(255, 255, 255) : RGB(200, 190, 186), DT_CENTER, g_font);
                    }
                    continue;
                }
                if (false)
                {
                    const bool open = i - RCount == g_openCat;
                    Fill(8, y0, kTexW - kBarW - 6, y1, sel ? RGB(116, 46, 40) : (hov ? RGB(90, 40, 36) : RGB(66, 32, 30)));
                    const int cx = kPad + 10, cy = (y0 + y1) / 2;
                    POINT tri[3];
                    if (open)
                    {
                        tri[0] = {cx - 9, cy - 5};
                        tri[1] = {cx + 9, cy - 5};
                        tri[2] = {cx, cy + 7};
                    }
                    else
                    {
                        tri[0] = {cx - 5, cy - 9};
                        tri[1] = {cx - 5, cy + 9};
                        tri[2] = {cx + 7, cy};
                    }
                    HBRUSH b = CreateSolidBrush(RGB(255, 210, 120));
                    HGDIOBJ oldB = SelectObject(g_dc, b), oldP = SelectObject(g_dc, GetStockObject(NULL_PEN));
                    Polygon(g_dc, tri, 3);
                    SelectObject(g_dc, oldB);
                    SelectObject(g_dc, oldP);
                    DeleteObject(b);
                    Text(kCats[i - RCount], kPad + 30, y0, kTexW - kBarW - 20, y1, RGB(255, 255, 255), DT_LEFT, g_fontTitle);
                    continue;
                }
                const int x0 = 8;
                Fill(x0, y0, kTexW - kBarW - 6, y1, sel ? RGB(70, 76, 86) : (hov ? RGB(48, 52, 60) : RGB(34, 38, 44)));
                char v[64];
                if (kRows[i].kind == Button)
                {
                    Fill(kValueX - 300, y0 + 4, kValueX + kValueW - 160, y1 - 4,
                         sel || hov ? RGB(150, 40, 34) : RGB(96, 34, 30));
                    const char* label = kRows[i].label;
                    char cd[64];
                    if (i == RRecenter && g_recentreAt)
                    {
                        const long left = (long)(g_recentreAt - GetTickCount());
                        snprintf(cd, sizeof(cd), "Recentring in %ld - look ahead", left > 0 ? (left + 999) / 1000 : 0);
                        label = cd;
                    }
                    Text(label, kValueX - 300, y0, kValueX + kValueW - 160, y1, RGB(255, 255, 255), DT_CENTER, g_font);
                    continue;
                }
                Text(kRows[i].label, x0 + kPad, y0, kValueX - 10, y1, RGB(220, 224, 230), DT_LEFT, g_font);
                ValueText(i, v, sizeof(v));
                if (kRows[i].kind == Option)
                {
                    Text(v, kValueX, y0, kValueX + kValueW, y1, RGB(255, 210, 120), DT_CENTER, g_font);
                }
                else
                {
                    // Slider: track, fill, knob, value text on the right.
                    const int tx0 = kValueX, tx1 = kValueX + kValueW - 150, ty = (y0 + y1) / 2;
                    const float u = SliderGet(i);
                    const int kx = tx0 + (int)(u * (tx1 - tx0));
                    Fill(tx0, ty - 4, tx1, ty + 4, RGB(70, 74, 80));
                    Fill(tx0, ty - 4, kx, ty + 4, RGB(200, 70, 56));
                    if (i == RScale || i == RHeight || i == RBright || i == RContrast || i == RGamma)
                    {
                        // The notch: life size / no offset / unchanged.
                        const float un = i == RHeight ? 0.4f : 0.5f;
                        const int nx = tx0 + (int)(un * (tx1 - tx0));
                        Fill(nx - 2, ty - 14, nx + 2, ty + 14, RGB(255, 255, 255));
                    }
                    Fill(kx - 9, ty - 16, kx + 9, ty + 16, RGB(255, 210, 120));
                    Text(v, tx1 + 10, y0, kValueX + kValueW, y1, RGB(255, 210, 120), DT_RIGHT, g_font);
                }
            }
            Text("Hold both grips or press B to close   -   trigger: select / drag   -   stick: move / change", kPad,
                 kTexH - 46, kTexW - kPad, kTexH - 6, RGB(150, 156, 166), DT_CENTER, g_font);
            GdiFlush();
            for (int i = 0; i < kTexW * kTexH; ++i)
                g_px[i] = (g_px[i] & 0x00FFFFFF) | 0xFA000000u;  // GDI writes no alpha
        }

        bool Upload(IDirect3DDevice9* device)
        {
            if (g_tex && g_texDevice != device)
            {
                g_tex->Release();
                g_tex = nullptr;
            }
            if (!g_tex)
            {
                if (FAILED(device->CreateTexture(kTexW, kTexH, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_tex, nullptr)))
                {
                    g_tex = nullptr;
                    Log("menu: could not create the panel texture");
                    return false;
                }
                g_texDevice = device;
                g_dirty = true;
            }
            if (!g_dirty)
                return true;
            if (!EnsureCanvas())
                return false;
            Paint();
            D3DLOCKED_RECT lr;
            if (FAILED(g_tex->LockRect(0, &lr, nullptr, 0)))
                return false;
            for (int y = 0; y < kTexH; ++y)
                memcpy((uint8_t*)lr.pBits + y * lr.Pitch, g_px + y * kTexW, kTexW * 4);
            g_tex->UnlockRect(0);
            g_dirty = false;
            return true;
        }

        bool UploadGuide(IDirect3DDevice9* device)
        {
            if (g_guideTex && g_guideDevice != device)
            {
                g_guideTex->Release();
                g_guideTex = nullptr;
            }
            if (!g_guideTex)
            {
                if (FAILED(device->CreateTexture(kGuideTexW, kGuideTexH, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_guideTex,
                                                 nullptr)))
                {
                    g_guideTex = nullptr;
                    DCVR_LOG_FIRST(1, "guide: could not create its texture");
                    return false;
                }
                g_guideDevice = device;
                g_guideTexPage = -1;
            }
            if (g_guideTexPage == GuidePage())
                return true;
            const uint32_t* px = GuidePixels();
            D3DLOCKED_RECT lr;
            if (!px || FAILED(g_guideTex->LockRect(0, &lr, nullptr, 0)))
                return false;
            for (int y = 0; y < kGuideTexH; ++y)
                memcpy((uint8_t*)lr.pBits + y * lr.Pitch, px + y * kGuideTexW, kGuideTexW * 4);
            g_guideTex->UnlockRect(0);
            g_guideTexPage = GuidePage();
            return true;
        }

        // ---- Room -> eye pixels ----
        struct V
        {
            float x, y, z, rhw;
            DWORD c;
            float u, v;
        };

        bool Project(int eye, const float p[3], unsigned width, unsigned height, float* sx, float* sy, float* rhw)
        {
            float e[3];
            VrRoomToEye(eye, p, e);
            // OpenVR eye space looks down -z; the tangents are in the GTE convention
            // (x right, y down, z forward), as DrawBothEyes uses them.
            const float q[3] = {e[0], -e[1], -e[2]};
            if (q[2] < 0.05f)
                return false;
            float tan[4];
            VrEyeTangents(eye, tan);
            const float half = width * 0.5f;
            *sx = (q[0] / q[2] - tan[0]) / (tan[1] - tan[0]) * half + (eye ? half : 0.0f);
            *sy = (q[1] / q[2] - tan[2]) / (tan[3] - tan[2]) * height;
            *rhw = 1.0f / q[2];
            return true;
        }

        void Corner(float su, float sv, float out[3])
        {
            for (int i = 0; i < 3; ++i)
                out[i] = g_center[i] + g_right[i] * (su - 0.5f) * kPanelW - g_up[i] * (sv - 0.5f) * kPanelH;
        }

        void PlacePanel()
        {
            float pos[3], fwd[3];
            if (!VrHeadInRoom(pos, fwd))
            {
                pos[0] = pos[1] = pos[2] = 0.0f;
                fwd[0] = 0.0f;
                fwd[1] = 0.0f;
                fwd[2] = -1.0f;
            }
            // Level, in front of where the head looks, a little below eye level.
            float f[3] = {fwd[0], 0.0f, fwd[2]};
            const float l = sqrtf(f[0] * f[0] + f[2] * f[2]);
            if (l < 1e-3f)
            {
                f[0] = 0.0f;
                f[2] = -1.0f;
            }
            else
            {
                f[0] /= l;
                f[2] /= l;
            }
            for (int i = 0; i < 3; ++i)
                g_center[i] = pos[i] + f[i] * kPanelDist;
            g_center[1] -= 0.12f;
            g_up[0] = 0.0f;
            g_up[1] = 1.0f;
            g_up[2] = 0.0f;
            // right = forward x up (OpenVR: x right, y up, z back)
            g_right[0] = f[1] * g_up[2] - f[2] * g_up[1];
            g_right[1] = f[2] * g_up[0] - f[0] * g_up[2];
            g_right[2] = f[0] * g_up[1] - f[1] * g_up[0];
            for (int i = 0; i < 3; ++i)
                g_normal[i] = -f[i];
        }

        void UpdateRay()
        {
            g_rayValid = g_hit = false;
            float o[3], d[3];
            if (!VrControllerRay(VrGunHand(), o, d) && !VrControllerRay(1 - VrGunHand(), o, d))
                return;
            g_rayValid = true;
            const float dn = d[0] * g_normal[0] + d[1] * g_normal[1] + d[2] * g_normal[2];
            float t = 3.0f;
            if (dn < -1e-4f)
            {
                const float cn = (g_center[0] - o[0]) * g_normal[0] + (g_center[1] - o[1]) * g_normal[1] +
                                 (g_center[2] - o[2]) * g_normal[2];
                const float th = cn / dn;
                if (th > 0.0f && th < 10.0f)
                {
                    float h[3];
                    for (int i = 0; i < 3; ++i)
                        h[i] = o[i] + d[i] * th;
                    float rel[3] = {h[0] - g_center[0], h[1] - g_center[1], h[2] - g_center[2]};
                    const float u = (rel[0] * g_right[0] + rel[1] * g_right[1] + rel[2] * g_right[2]) / kPanelW + 0.5f;
                    const float v = 0.5f - (rel[0] * g_up[0] + rel[1] * g_up[1] + rel[2] * g_up[2]) / kPanelH;
                    if (u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f)
                    {
                        g_hit = true;
                        g_hitU = u;
                        g_hitV = v;
                        t = th;
                    }
                }
            }
            g_guideHit = false;
            float gu, gv, gt;
            if (GuideShown() && g_guidePlaced && RayPanel(g_guide, o, d, &gu, &gv, &gt) && (!g_hit || gt < t))
            {
                g_hit = false;
                g_guideHit = true;
                g_guideU = gu;
                t = gt;
            }
            for (int i = 0; i < 3; ++i)
            {
                g_rayFrom[i] = o[i];
                g_rayTo[i] = o[i] + d[i] * t;
            }
        }

        // The gun's laser sight (step 83), from the controller's latest pose so it does
        // not lag the scene: a red strip from the muzzle, a dot where it hits. The hit is
        // a line test against the scene, so no depth test is needed.
        bool g_sightValid = false, g_sightHit = false;
        float g_sightFrom[3], g_sightTo[3];

        void UpdateSight()
        {
            g_sightValid = false;
            float o[3], d[3], dn[3];
            if (g_open || !HeadCameraLaserOn() || !VrControllerRay(VrGunHand(), o, d) || !VrControllerDown(VrGunHand(), dn))
                return;
            const float pitch = g_config.fpGunPitch * (3.14159265f / 180.0f), cp = cosf(pitch), sp = sinf(pitch);
            const float upm = VrUnitsPerMetre();
            const float hit = HeadCameraLaserHit();
            for (int i = 0; i < 3; ++i)
            {
                const float f = d[i] * cp + dn[i] * sp;
                g_sightFrom[i] = o[i] + f * kLaserStart / upm;
                g_sightTo[i] = g_sightFrom[i] + f * hit * kLaserUnits / upm;
            }
            g_sightHit = hit < 1.0f;
            g_sightValid = true;
        }

        void DrawSight(IDirect3DDevice9* device, int eye, unsigned width, unsigned height)
        {
            float ax, ay, ar, bx, by, br;
            if (!Project(eye, g_sightFrom, width, height, &ax, &ay, &ar) ||
                !Project(eye, g_sightTo, width, height, &bx, &by, &br))
                return;
            float nx = -(by - ay), ny = bx - ax;
            const float nl = sqrtf(nx * nx + ny * ny);
            if (nl < 1e-3f)
                return;
            nx = nx / nl * 1.5f;
            ny = ny / nl * 1.5f;
            const DWORD lc = 0xA0FF2018;
            const V l[6] = {{ax - nx, ay - ny, 0, ar, lc, 0, 0}, {ax + nx, ay + ny, 0, ar, lc, 0, 0},
                            {bx - nx, by - ny, 0, br, lc, 0, 0}, {bx - nx, by - ny, 0, br, lc, 0, 0},
                            {ax + nx, ay + ny, 0, ar, lc, 0, 0}, {bx + nx, by + ny, 0, br, lc, 0, 0}};
            device->SetTexture(0, nullptr);
            device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
            device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
            device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
            device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2, l, sizeof(V));
            if (g_sightHit)
            {
                const float s = 6.0f;
                const DWORD dc = 0xFFFF3020;
                const V d[6] = {{bx - s, by - s, 0, br, dc, 0, 0}, {bx + s, by - s, 0, br, dc, 0, 0},
                                {bx - s, by + s, 0, br, dc, 0, 0}, {bx - s, by + s, 0, br, dc, 0, 0},
                                {bx + s, by - s, 0, br, dc, 0, 0}, {bx + s, by + s, 0, br, dc, 0, 0}};
                device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2, d, sizeof(V));
            }
        }

        // The menu and the guide write their depth (step 113), always drawn over the scene, so the
        // controller hands drawn after them go in front or behind as they really are. In the scene's
        // encoding: 1 - 4 / z, z in game units (rhw is 1 / z in metres).
        float PanelZ(float rhw)
        {
            const float z = 1.0f - 4.0f * rhw / VrUnitsPerMetre();
            return z < 0.0f ? 0.0f : z;
        }

        void PanelDepth(IDirect3DDevice9* device, bool on)
        {
            device->SetRenderState(D3DRS_ZENABLE, on ? D3DZB_TRUE : D3DZB_FALSE);
            device->SetRenderState(D3DRS_ZFUNC, D3DCMP_ALWAYS);
            device->SetRenderState(D3DRS_ZWRITEENABLE, on ? TRUE : FALSE);
        }

        // A panel as a textured quad (perspective-correct through rhw).
        void DrawPanel(IDirect3DDevice9* device, int eye, unsigned width, unsigned height, const Panel& pn,
                       IDirect3DTexture9* tex)
        {
            static const float kUv[4][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
            V p[4];
            for (int k = 0; k < 4; ++k)
            {
                float w[3];
                for (int i = 0; i < 3; ++i)
                    w[i] = pn.c[i] + pn.r[i] * (kUv[k][0] - 0.5f) * pn.w - pn.u[i] * (kUv[k][1] - 0.5f) * pn.h;
                if (!Project(eye, w, width, height, &p[k].x, &p[k].y, &p[k].rhw))
                    return;
                p[k].z = PanelZ(p[k].rhw);
                p[k].c = 0xFFFFFFFF;
                p[k].u = kUv[k][0];
                p[k].v = kUv[k][1];
            }
            device->SetTexture(0, tex);
            device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
            device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
            const V tri[6] = {p[0], p[1], p[2], p[2], p[1], p[3]};
            PanelDepth(device, true);
            device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2, tri, sizeof(V));
            PanelDepth(device, false);
        }

        // ---- Ammo on the wrist (step 131) ----
        // On the gun hand's wrist, facing between the controller's underside and palm side (step 131b).
        const int kAmmoTexW = 256, kAmmoTexH = 112;
        const float kAmmoW = 0.075f, kAmmoH = kAmmoW * kAmmoTexH / kAmmoTexW;
        HDC g_ammoDc = nullptr;
        HBITMAP g_ammoBmp = nullptr;
        uint32_t* g_ammoPx = nullptr;
        HFONT g_ammoFont = nullptr, g_ammoFontSmall = nullptr;
        IDirect3DTexture9* g_ammoTex = nullptr;
        IDirect3DDevice9* g_ammoDevice = nullptr;
        unsigned g_ammoVersion = ~0u;
        Panel g_ammo = {};

        bool UploadAmmo(IDirect3DDevice9* device, int loaded, int spare, unsigned version)
        {
            if (g_ammoTex && g_ammoDevice != device)
            {
                g_ammoTex->Release();
                g_ammoTex = nullptr;
            }
            if (!g_ammoTex)
            {
                if (FAILED(device->CreateTexture(kAmmoTexW, kAmmoTexH, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_ammoTex,
                                                 nullptr)))
                {
                    g_ammoTex = nullptr;
                    DCVR_LOG_FIRST(1, "ammo: could not create its texture");
                    return false;
                }
                g_ammoDevice = device;
                g_ammoVersion = ~0u;
            }
            if (version == g_ammoVersion)
                return true;
            if (!g_ammoPx)
            {
                BITMAPINFO bi = {};
                bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
                bi.bmiHeader.biWidth = kAmmoTexW;
                bi.bmiHeader.biHeight = -kAmmoTexH;
                bi.bmiHeader.biPlanes = 1;
                bi.bmiHeader.biBitCount = 32;
                bi.bmiHeader.biCompression = BI_RGB;
                g_ammoDc = CreateCompatibleDC(nullptr);
                g_ammoBmp = g_ammoDc ? CreateDIBSection(g_ammoDc, &bi, DIB_RGB_COLORS, (void**)&g_ammoPx, nullptr, 0)
                                     : nullptr;
                if (!g_ammoBmp || !g_ammoPx)
                {
                    g_ammoPx = nullptr;
                    DCVR_LOG_FIRST(1, "ammo: could not create its drawing surface");
                    return false;
                }
                SelectObject(g_ammoDc, g_ammoBmp);
                g_ammoFont = CreateFontA(92, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0,
                                         "Segoe UI");
                g_ammoFontSmall = CreateFontA(56, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                                              ANTIALIASED_QUALITY, 0, "Segoe UI");
            }
            RECT all = {0, 0, kAmmoTexW, kAmmoTexH};
            HBRUSH b = CreateSolidBrush(RGB(18, 22, 26));
            FillRect(g_ammoDc, &all, b);
            DeleteObject(b);
            SetBkMode(g_ammoDc, TRANSPARENT);
            char t[16];
            snprintf(t, sizeof(t), "%d", loaded);
            RECT left = {8, 0, spare >= 0 ? 136 : kAmmoTexW - 8, kAmmoTexH};
            SelectObject(g_ammoDc, g_ammoFont);
            SetTextColor(g_ammoDc, loaded ? RGB(255, 210, 120) : RGB(230, 70, 60));
            DrawTextA(g_ammoDc, t, -1, &left,
                      (spare >= 0 ? DT_RIGHT : DT_CENTER) | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            if (spare >= 0)
            {
                snprintf(t, sizeof(t), "| %d", spare);
                RECT right = {146, 0, kAmmoTexW - 6, kAmmoTexH};
                SelectObject(g_ammoDc, g_ammoFontSmall);
                SetTextColor(g_ammoDc, RGB(200, 204, 210));
                DrawTextA(g_ammoDc, t, -1, &right, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
            GdiFlush();
            D3DLOCKED_RECT lr;
            if (FAILED(g_ammoTex->LockRect(0, &lr, nullptr, 0)))
                return false;
            for (int y = 0; y < kAmmoTexH; ++y)
            {
                uint32_t* row = (uint32_t*)((uint8_t*)lr.pBits + y * lr.Pitch);
                for (int x = 0; x < kAmmoTexW; ++x)
                    row[x] = (g_ammoPx[y * kAmmoTexW + x] & 0x00FFFFFF) | 0xE6000000u;  // GDI writes no alpha
            }
            g_ammoTex->UnlockRect(0);
            g_ammoVersion = version;
            return true;
        }

        // The panel at the other hand this frame; false when it is not shown (off, nothing to show, not
        // tracked, or its face turned away from the head).
        bool PlaceAmmo(IDirect3DDevice9* device)
        {
            int loaded, spare;
            unsigned version;
            if (!g_config.ammoWrist || !AmmoWristValues(&loaded, &spare, &version))
                return false;
            float o[3], x[3], y[3], z[3], head[3], fwd[3];
            const int hand = VrGunHand();
            if (!VrControllerAxes(hand, o, x, y, z) || !VrHeadInRoom(head, fwd))
                return false;
            // Controller axes: x right, y up, z back toward the wrist. On the gun hand's wrist, 11 cm back,
            // facing between its underside and its palm side (step 131b: seen with a quarter turn of the
            // hand, palm toward the middle, not a full palm up). Text up toward the fingers, right = up x n.
            const float palm = hand == 0 ? 1.0f : -1.0f;  // the left hand's palm faces +x, the right's -x
            const float cs = 0.5f, sn = 0.866f;           // 60 degrees from straight under toward the palm
            for (int i = 0; i < 3; ++i)
            {
                g_ammo.n[i] = -y[i] * cs + x[i] * palm * sn;
                g_ammo.u[i] = -z[i];
                g_ammo.c[i] = o[i] + g_ammo.n[i] * 0.035f + z[i] * 0.11f;
            }
            g_ammo.r[0] = g_ammo.u[1] * g_ammo.n[2] - g_ammo.u[2] * g_ammo.n[1];
            g_ammo.r[1] = g_ammo.u[2] * g_ammo.n[0] - g_ammo.u[0] * g_ammo.n[2];
            g_ammo.r[2] = g_ammo.u[0] * g_ammo.n[1] - g_ammo.u[1] * g_ammo.n[0];
            const float to[3] = {head[0] - g_ammo.c[0], head[1] - g_ammo.c[1], head[2] - g_ammo.c[2]};
            const float l = sqrtf(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
            if (l < 1e-3f || (to[0] * g_ammo.n[0] + to[1] * g_ammo.n[1] + to[2] * g_ammo.n[2]) / l < 0.3f)
                return false;
            g_ammo.w = kAmmoW;
            g_ammo.h = kAmmoH;
            return UploadAmmo(device, loaded, spare, version);
        }

        // ---- Health and bleeding on the other wrist (step 165) ----
        const int kHealthTexW = 320, kHealthTexH = 128;
        const float kHealthW = 0.085f, kHealthH = kHealthW * kHealthTexH / kHealthTexW;
        HDC g_healthDc = nullptr;
        HBITMAP g_healthBmp = nullptr;
        uint32_t* g_healthPx = nullptr;
        HFONT g_healthFont = nullptr, g_healthFontSmall = nullptr;
        IDirect3DTexture9* g_healthTex = nullptr;
        IDirect3DDevice9* g_healthDevice = nullptr;
        unsigned g_healthVersion = ~0u;
        Panel g_health = {};

        bool UploadHealth(IDirect3DDevice9* device, int health, int maxHealth, bool bleeding, unsigned version)
        {
            if (g_healthTex && g_healthDevice != device)
            {
                g_healthTex->Release();
                g_healthTex = nullptr;
            }
            if (!g_healthTex)
            {
                if (FAILED(device->CreateTexture(kHealthTexW, kHealthTexH, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED,
                                                 &g_healthTex, nullptr)))
                {
                    g_healthTex = nullptr;
                    DCVR_LOG_FIRST(1, "health: could not create its texture");
                    return false;
                }
                g_healthDevice = device;
                g_healthVersion = ~0u;
            }
            if (version == g_healthVersion)
                return true;
            if (!g_healthPx)
            {
                BITMAPINFO bi = {};
                bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
                bi.bmiHeader.biWidth = kHealthTexW;
                bi.bmiHeader.biHeight = -kHealthTexH;
                bi.bmiHeader.biPlanes = 1;
                bi.bmiHeader.biBitCount = 32;
                bi.bmiHeader.biCompression = BI_RGB;
                g_healthDc = CreateCompatibleDC(nullptr);
                g_healthBmp = g_healthDc ? CreateDIBSection(g_healthDc, &bi, DIB_RGB_COLORS, (void**)&g_healthPx,
                                                            nullptr, 0)
                                         : nullptr;
                if (!g_healthBmp || !g_healthPx)
                {
                    g_healthPx = nullptr;
                    DCVR_LOG_FIRST(1, "health: could not create its drawing surface");
                    return false;
                }
                SelectObject(g_healthDc, g_healthBmp);
                g_healthFont = CreateFontA(60, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY,
                                           0, "Segoe UI");
                g_healthFontSmall = CreateFontA(38, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                                                ANTIALIASED_QUALITY, 0, "Segoe UI");
            }
            RECT all = {0, 0, kHealthTexW, kHealthTexH};
            HBRUSH b = CreateSolidBrush(RGB(18, 22, 26));
            FillRect(g_healthDc, &all, b);
            DeleteObject(b);
            SetBkMode(g_healthDc, TRANSPARENT);
            // Condition: Fine from half up, Caution down to a fifth, Danger below (the mod's own split).
            const float f = maxHealth > 0 ? (float)health / maxHealth : 0.0f;
            const COLORREF col = f >= 0.5f ? RGB(90, 205, 110) : (f >= 0.2f ? RGB(240, 190, 60) : RGB(235, 70, 60));
            const char* word = f >= 0.5f ? "Fine" : (f >= 0.2f ? "Caution" : "Danger");
            RECT top = {12, 2, kHealthTexW - 12, 74};
            SelectObject(g_healthDc, g_healthFont);
            SetTextColor(g_healthDc, col);
            DrawTextA(g_healthDc, word, -1, &top, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            if (bleeding)
            {
                // A blood drop and the word, right of the condition.
                const COLORREF red = RGB(220, 30, 40);
                HBRUSH rb = CreateSolidBrush(red);
                HGDIOBJ oldB = SelectObject(g_healthDc, rb), oldP = SelectObject(g_healthDc, GetStockObject(NULL_PEN));
                const int cx = kHealthTexW - 150, cy = 44;
                Ellipse(g_healthDc, cx - 11, cy - 4, cx + 11, cy + 18);
                const POINT tip[3] = {{cx, cy - 20}, {cx - 10, cy + 4}, {cx + 10, cy + 4}};
                Polygon(g_healthDc, tip, 3);
                SelectObject(g_healthDc, oldB);
                SelectObject(g_healthDc, oldP);
                DeleteObject(rb);
                RECT bl = {cx + 16, 2, kHealthTexW - 8, 74};
                SelectObject(g_healthDc, g_healthFontSmall);
                SetTextColor(g_healthDc, red);
                DrawTextA(g_healthDc, "Bleeding", -1, &bl, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
            // The bar.
            RECT frame = {12, 84, kHealthTexW - 12, 116};
            HBRUSH fb = CreateSolidBrush(RGB(60, 66, 72));
            FillRect(g_healthDc, &frame, fb);
            DeleteObject(fb);
            const float fc = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
            RECT fill = {15, 87, 15 + (LONG)((kHealthTexW - 30) * fc + 0.5f), 113};
            if (fill.right > fill.left)
            {
                HBRUSH cb = CreateSolidBrush(col);
                FillRect(g_healthDc, &fill, cb);
                DeleteObject(cb);
            }
            GdiFlush();
            D3DLOCKED_RECT lr;
            if (FAILED(g_healthTex->LockRect(0, &lr, nullptr, 0)))
                return false;
            for (int y = 0; y < kHealthTexH; ++y)
            {
                uint32_t* row = (uint32_t*)((uint8_t*)lr.pBits + y * lr.Pitch);
                for (int x = 0; x < kHealthTexW; ++x)
                    row[x] = (g_healthPx[y * kHealthTexW + x] & 0x00FFFFFF) | 0xE6000000u;  // GDI writes no alpha
            }
            g_healthTex->UnlockRect(0);
            g_healthVersion = version;
            return true;
        }

        // On the off hand's wrist, placed as the ammo panel is on the gun hand's (mirrored by the palm side).
        bool PlaceHealth(IDirect3DDevice9* device)
        {
            int health, maxHealth;
            bool bleeding;
            unsigned version;
            if (!g_config.healthWrist || !HealthWristValues(&health, &maxHealth, &bleeding, &version))
                return false;
            float o[3], x[3], y[3], z[3], head[3], fwd[3];
            const int hand = 1 - VrGunHand();
            if (!VrControllerAxes(hand, o, x, y, z) || !VrHeadInRoom(head, fwd))
                return false;
            const float palm = hand == 0 ? 1.0f : -1.0f;
            const float cs = 0.5f, sn = 0.866f;
            for (int i = 0; i < 3; ++i)
            {
                g_health.n[i] = -y[i] * cs + x[i] * palm * sn;
                g_health.u[i] = -z[i];
                g_health.c[i] = o[i] + g_health.n[i] * 0.035f + z[i] * 0.11f;
            }
            g_health.r[0] = g_health.u[1] * g_health.n[2] - g_health.u[2] * g_health.n[1];
            g_health.r[1] = g_health.u[2] * g_health.n[0] - g_health.u[0] * g_health.n[2];
            g_health.r[2] = g_health.u[0] * g_health.n[1] - g_health.u[1] * g_health.n[0];
            const float to[3] = {head[0] - g_health.c[0], head[1] - g_health.c[1], head[2] - g_health.c[2]};
            const float l = sqrtf(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
            if (l < 1e-3f || (to[0] * g_health.n[0] + to[1] * g_health.n[1] + to[2] * g_health.n[2]) / l < 0.3f)
                return false;
            g_health.w = kHealthW;
            g_health.h = kHealthH;
            return UploadHealth(device, health, maxHealth, bleeding, version);
        }

        // Step 171 (capture 54555): while a dinosaur holds her, a red "Break free!" panel 0.9 m in front of the head
        // and a little low, following the view.
        const int kHintTexW = 512, kHintTexH = 128;
        const float kHintW = 0.36f, kHintH = kHintW * kHintTexH / kHintTexW;
        IDirect3DTexture9* g_hintTex = nullptr;
        IDirect3DDevice9* g_hintDevice = nullptr;
        Panel g_hint = {};

        bool UploadHint(IDirect3DDevice9* device)
        {
            if (g_hintTex && g_hintDevice != device)
            {
                g_hintTex->Release();
                g_hintTex = nullptr;
            }
            if (g_hintTex)
                return true;
            if (FAILED(device->CreateTexture(kHintTexW, kHintTexH, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_hintTex,
                                             nullptr)))
            {
                g_hintTex = nullptr;
                DCVR_LOG_FIRST(1, "hint: could not create its texture");
                return false;
            }
            g_hintDevice = device;
            BITMAPINFO bi = {};
            bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
            bi.bmiHeader.biWidth = kHintTexW;
            bi.bmiHeader.biHeight = -kHintTexH;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            uint32_t* px = nullptr;
            HDC dc = CreateCompatibleDC(nullptr);
            HBITMAP bmp = dc ? CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&px, nullptr, 0) : nullptr;
            if (!bmp || !px)
            {
                if (dc)
                    DeleteDC(dc);
                return false;
            }
            HGDIOBJ oldBmp = SelectObject(dc, bmp);
            RECT all = {0, 0, kHintTexW, kHintTexH};
            HBRUSH b = CreateSolidBrush(RGB(120, 20, 18));
            FillRect(dc, &all, b);
            DeleteObject(b);
            SetBkMode(dc, TRANSPARENT);
            HFONT big = CreateFontA(64, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Segoe UI");
            HFONT smallF = CreateFontA(34, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Segoe UI");
            HGDIOBJ oldF = SelectObject(dc, big);
            SetTextColor(dc, RGB(255, 255, 255));
            RECT top = {0, 4, kHintTexW, 76};
            DrawTextA(dc, "Break free!", -1, &top, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(dc, smallF);
            SetTextColor(dc, RGB(255, 210, 120));
            RECT bot = {0, 76, kHintTexW, 124};
            DrawTextA(dc, "Shake the stick and mash the buttons", -1, &bot, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            GdiFlush();
            D3DLOCKED_RECT lr;
            bool ok = SUCCEEDED(g_hintTex->LockRect(0, &lr, nullptr, 0));
            if (ok)
            {
                for (int y = 0; y < kHintTexH; ++y)
                {
                    uint32_t* row = (uint32_t*)((uint8_t*)lr.pBits + y * lr.Pitch);
                    for (int x = 0; x < kHintTexW; ++x)
                        row[x] = (px[y * kHintTexW + x] & 0x00FFFFFF) | 0xE6000000u;
                }
                g_hintTex->UnlockRect(0);
            }
            SelectObject(dc, oldF);
            DeleteObject(big);
            DeleteObject(smallF);
            SelectObject(dc, oldBmp);
            DeleteObject(bmp);
            DeleteDC(dc);
            return ok;
        }

        bool PlaceHint(IDirect3DDevice9* device)
        {
            if (!StruggleNow())
                return false;
            float head[3], fwd[3];
            if (!VrHeadInRoom(head, fwd))
                return false;
            float f[3] = {fwd[0], fwd[1], fwd[2]};
            const float fl = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
            if (fl < 1e-3f)
                return false;
            for (int i = 0; i < 3; ++i)
                f[i] /= fl;
            // Up: the room's, made square to the view.
            float u[3] = {-f[1] * f[0], 1.0f - f[1] * f[1], -f[1] * f[2]};
            const float ul = sqrtf(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
            if (ul < 1e-3f)
                return false;
            for (int i = 0; i < 3; ++i)
            {
                u[i] /= ul;
                g_hint.n[i] = -f[i];
                g_hint.u[i] = u[i];
                g_hint.c[i] = head[i] + f[i] * 0.9f - u[i] * 0.22f;
            }
            g_hint.r[0] = g_hint.u[1] * g_hint.n[2] - g_hint.u[2] * g_hint.n[1];
            g_hint.r[1] = g_hint.u[2] * g_hint.n[0] - g_hint.u[0] * g_hint.n[2];
            g_hint.r[2] = g_hint.u[0] * g_hint.n[1] - g_hint.u[1] * g_hint.n[0];
            g_hint.w = kHintW;
            g_hint.h = kHintH;
            return UploadHint(device);
        }

        int RowAt(float v)
        {
            const float py = v * kTexH - (kTitleH + 8);
            if (py < 0.0f)
                return -1;
            const int r = (int)(py / kRowH);
            return r < kVisible && r + g_scroll < g_listN ? r + g_scroll : -1;
        }
    }

    namespace
    {
        // Step 110: with 90 Hz eye frames the menu is drawn on the eye thread while the game thread
        // feeds it the controllers; one lock (re-entrant) around each. No Direct3D call is made under
        // it on the game thread, so it never waits on the device lock the eye thread holds.
        CRITICAL_SECTION g_menuLock;
        INIT_ONCE g_menuOnce = INIT_ONCE_STATIC_INIT;

        BOOL CALLBACK InitMenuLock(PINIT_ONCE, PVOID, PVOID*)
        {
            InitializeCriticalSection(&g_menuLock);
            return TRUE;
        }

        struct MenuLock
        {
            MenuLock()
            {
                InitOnceExecuteOnce(&g_menuOnce, InitMenuLock, nullptr, nullptr);
                EnterCriticalSection(&g_menuLock);
            }
            ~MenuLock() { LeaveCriticalSection(&g_menuLock); }
        };
    }

    bool VrMenuOpen()
    {
        return g_open;
    }

    void VrMenuToggle()
    {
        MenuLock lock;
        g_open = !g_open;
        if (g_open)
        {
            BuildList();
            if (g_sel >= g_listN)
                g_sel = 0;
            PlacePanel();
            g_dirty = true;
            g_dragRow = -1;
            g_lastTrigger = true;  // a trigger already held does not click
            Log("menu: open");
        }
        else
        {
            Save();
            Log("menu: closed");
        }
    }

    void VrMenuUpdate(const MenuInput& in)
    {
        MenuLock lock;
        if (g_recentreAt)
        {
            static long s_shown = -1;
            const long left = (long)(g_recentreAt - GetTickCount());
            if (left <= 0)
            {
                g_recentreAt = 0;
                s_shown = -1;
                VrInputRecenter();
                Log("menu: recentred (countdown)");
                g_dirty = true;
            }
            else if ((left + 999) / 1000 != s_shown)
            {
                s_shown = (left + 999) / 1000;
                g_dirty = true;
            }
        }
        if (!g_open)
            return;
        UpdateRay();
        const int hover = g_hit ? RowAt(g_hitV) : -1;
        if (hover != g_hover)
        {
            g_hover = hover;
            g_dirty = true;
        }
        const float uPx = g_hit ? g_hitU * kTexW : -1.0f;
        // The scroll bar: the trigger on it drags the rows.
        const bool onBar = g_listN > kVisible && uPx >= kTexW - kBarW - 6;
        if (in.trigger && !g_lastTrigger && onBar && hover >= 0)
            g_dragBar = true;
        if (!in.trigger && g_dragBar)
        {
            g_dragBar = false;
            g_dirty = true;
        }
        if (g_dragBar && g_hit)
        {
            const float py = g_hitV * kTexH - (kTitleH + 8);
            const int top = g_listN - kVisible;
            int s = (int)floorf(py / (kVisible * kRowH) * g_listN - kVisible * 0.5f + 0.5f);
            s = s < 0 ? 0 : (s > top ? top : s);
            if (s != g_scroll)
            {
                g_scroll = s;
                g_sel = g_sel < s ? s : (g_sel >= s + kVisible ? s + kVisible - 1 : g_sel);
                g_dirty = true;
            }
        }
        if (in.trigger && !g_lastTrigger && g_guideHit)
            TurnPage(g_guideU);
        // Trigger: click on press; drag a slider while held.
        if (in.trigger && !g_lastTrigger && hover >= 0 && !g_dragBar)
        {
            g_sel = hover;
            g_dirty = true;
            if (g_list[hover] < RCount && kRows[g_list[hover]].kind == Slider)
                g_dragRow = g_list[hover];
            else
                Activate(hover, uPx);
        }
        if (!in.trigger)
            g_dragRow = -1;
        if (g_dragRow >= 0 && g_hit)
        {
            const float tx0 = (float)kValueX, tx1 = (float)(kValueX + kValueW - 150);
            SliderSet(g_dragRow, (uPx - tx0) / (tx1 - tx0));
        }
        g_lastTrigger = in.trigger;
        if (!g_open)
            return;  // the click closed it
        // A: activate the selected row.
        if (in.lower && !g_lastLower)
            Activate(g_sel, -1.0f);
        g_lastLower = in.lower;
        if (!g_open)
            return;
        // B: close.
        if (in.upper && !g_lastUpper)
        {
            g_lastUpper = true;
            VrMenuToggle();
            return;
        }
        g_lastUpper = in.upper;
        // Stick: up / down moves, left / right changes (repeats while held).
        const DWORD now = GetTickCount();
        const int dy = in.stickY > 0.6f ? -1 : (in.stickY < -0.6f ? 1 : 0);
        const int dx = in.stickX > 0.6f ? 1 : (in.stickX < -0.6f ? -1 : 0);
        if (!dy && !dx)
        {
            g_stickDirX = g_stickDirY = 0;
            return;
        }
        const bool fresh = dy != g_stickDirY || dx != g_stickDirX;
        if (!fresh && now < g_stickRepeat)
            return;
        g_stickRepeat = now + (fresh ? 400 : 120);
        g_stickDirX = dx;
        g_stickDirY = dy;
        const int row = g_list[g_sel];
        if (dy)
            g_sel = (g_sel + dy + g_listN) % g_listN;
        else if (row >= RCount)  // the tab bar: left / right change tab
            OpenCategory(g_openCat + dx);
        else if (kRows[row].kind == Option)
            OptionStep(row, dx);
        else if (kRows[row].kind == Slider)
            SliderSet(row, SliderGet(row) + dx * 0.02f);
        g_dirty = true;
    }

    void VrMenuDraw(IDirect3DDevice9* device, IDirect3DSurface9* eyeTarget, unsigned width, unsigned height)
    {
        MenuLock lock;
        static bool s_debugOpened = false;
        if (g_config.menuDebugOpen && !s_debugOpened)
        {
            s_debugOpened = true;
            if (!g_open)
                VrMenuToggle();
        }
        UpdateSight();
        bool guide = GuideShown();
        if (guide)
        {
            static bool s_pageRead = false;
            if (!s_pageRead)
            {
                s_pageRead = true;  // the page kept in dcvr.ini
                GuideSetPage(g_config.guidePage);
            }
            if (!g_guidePlaced)
                PlaceGuide(false);
            GuideTouch();
            guide = g_guidePlaced && UploadGuide(device);
        }
        const bool ammo = eyeTarget && PlaceAmmo(device);
        const bool health = eyeTarget && PlaceHealth(device);
        const bool hint = eyeTarget && PlaceHint(device);
        if ((!g_open && !g_sightValid && !guide && !ammo && !health && !hint) || !eyeTarget)
            return;
        if (g_open && !Upload(device))
            return;

        // Save what is touched.
        IDirect3DSurface9* oldRt = nullptr;
        IDirect3DSurface9* oldDepth = nullptr;
        IDirect3DBaseTexture9* oldTex = nullptr;
        IDirect3DPixelShader9* oldPs = nullptr;
        IDirect3DVertexShader9* oldVs = nullptr;
        IDirect3DVertexDeclaration9* oldDecl = nullptr;
        DWORD oldFvf = 0;
        D3DVIEWPORT9 oldVp;
        RECT oldScissor = {};
        device->GetScissorRect(&oldScissor);
        device->GetRenderTarget(0, &oldRt);
        device->GetDepthStencilSurface(&oldDepth);
        device->GetTexture(0, &oldTex);
        device->GetPixelShader(&oldPs);
        device->GetVertexShader(&oldVs);
        device->GetVertexDeclaration(&oldDecl);
        device->GetFVF(&oldFvf);
        device->GetViewport(&oldVp);
        static const D3DRENDERSTATETYPE kRs[] = {D3DRS_ZENABLE,     D3DRS_ZWRITEENABLE,    D3DRS_ALPHABLENDENABLE,
                                                 D3DRS_SRCBLEND,    D3DRS_DESTBLEND,       D3DRS_BLENDOP,
                                                 D3DRS_CULLMODE,    D3DRS_ALPHATESTENABLE, D3DRS_COLORWRITEENABLE,
                                                 D3DRS_SCISSORTESTENABLE, D3DRS_FOGENABLE, D3DRS_LIGHTING,
                                                 D3DRS_ZFUNC};
        const int nRs = (int)(sizeof(kRs) / sizeof(kRs[0]));
        DWORD oldRs[16];
        for (int i = 0; i < nRs; ++i)
            device->GetRenderState(kRs[i], &oldRs[i]);
        static const D3DTEXTURESTAGESTATETYPE kTs[] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2,
                                                       D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2};
        DWORD oldTs[6];
        for (int i = 0; i < 6; ++i)
            device->GetTextureStageState(0, kTs[i], &oldTs[i]);
        DWORD oldMin = 0, oldMag = 0;
        device->GetSamplerState(0, D3DSAMP_MINFILTER, &oldMin);
        device->GetSamplerState(0, D3DSAMP_MAGFILTER, &oldMag);

        device->SetRenderTarget(0, eyeTarget);
        device->SetDepthStencilSurface(VrEyeDepth());  // the panels write theirs (PanelDepth)
        device->SetPixelShader(nullptr);
        device->SetVertexShader(nullptr);
        device->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
        device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
        device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        device->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
        device->SetRenderState(D3DRS_FOGENABLE, FALSE);
        device->SetRenderState(D3DRS_LIGHTING, FALSE);
        device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);

        for (int eye = 0; eye < 2; ++eye)
        {
            const float half = width * 0.5f;
            RECT r = {eye ? (LONG)half : 0, 0, eye ? (LONG)width : (LONG)half, (LONG)height};
            device->SetScissorRect(&r);

            if (guide)
                DrawPanel(device, eye, width, height, g_guide, g_guideTex);
            if (ammo)
                DrawPanel(device, eye, width, height, g_ammo, g_ammoTex);
            if (health)
                DrawPanel(device, eye, width, height, g_health, g_healthTex);
            if (hint)
                DrawPanel(device, eye, width, height, g_hint, g_hintTex);
            if (!g_open)
            {
                // Only while it is on (step 113: with the guide shown, the last aim's sight stayed drawn).
                if (g_sightValid)
                    DrawSight(device, eye, width, height);
                continue;
            }

            // Panel: textured quad (perspective-correct through rhw).
            static const float kUv[4][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
            V p[4];
            bool ok = true;
            for (int k = 0; k < 4 && ok; ++k)
            {
                float w[3];
                Corner(kUv[k][0], kUv[k][1], w);
                ok = Project(eye, w, width, height, &p[k].x, &p[k].y, &p[k].rhw);
                p[k].z = ok ? PanelZ(p[k].rhw) : 0.0f;
                p[k].c = 0xFFFFFFFF;
                p[k].u = kUv[k][0];
                p[k].v = kUv[k][1];
            }
            if (ok)
            {
                device->SetTexture(0, g_tex);
                device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
                device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
                device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
                device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
                const V tri[6] = {p[0], p[1], p[2], p[2], p[1], p[3]};
                PanelDepth(device, true);
                device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2, tri, sizeof(V));
                PanelDepth(device, false);
            }

            // Laser: a screen-space strip from the controller to the hit (or 3 m on).
            if (g_rayValid)
            {
                float ax, ay, ar, bx, by, br;
                if (Project(eye, g_rayFrom, width, height, &ax, &ay, &ar) &&
                    Project(eye, g_rayTo, width, height, &bx, &by, &br))
                {
                    float nx = -(by - ay), ny = bx - ax;
                    const float nl = sqrtf(nx * nx + ny * ny);
                    if (nl > 1e-3f)
                    {
                        nx = nx / nl * 3.0f;
                        ny = ny / nl * 3.0f;
                        const DWORD lc = g_hit ? 0xE060D0FF : 0x9060D0FF;
                        const V l[6] = {{ax - nx, ay - ny, 0, ar, lc, 0, 0}, {ax + nx, ay + ny, 0, ar, lc, 0, 0},
                                        {bx - nx, by - ny, 0, br, lc, 0, 0}, {bx - nx, by - ny, 0, br, lc, 0, 0},
                                        {ax + nx, ay + ny, 0, ar, lc, 0, 0}, {bx + nx, by + ny, 0, br, lc, 0, 0}};
                        device->SetTexture(0, nullptr);
                        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
                        device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
                        device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
                        device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
                        device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2, l, sizeof(V));
                        if (g_hit)
                        {
                            const float s = 9.0f;
                            const DWORD dc = 0xFFFFFFFF;
                            const V d[6] = {{bx - s, by - s, 0, br, dc, 0, 0}, {bx + s, by - s, 0, br, dc, 0, 0},
                                            {bx - s, by + s, 0, br, dc, 0, 0}, {bx - s, by + s, 0, br, dc, 0, 0},
                                            {bx + s, by - s, 0, br, dc, 0, 0}, {bx + s, by + s, 0, br, dc, 0, 0}};
                            device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2, d, sizeof(V));
                        }
                    }
                }
            }
        }

        // Restore.
        device->SetSamplerState(0, D3DSAMP_MINFILTER, oldMin);
        device->SetSamplerState(0, D3DSAMP_MAGFILTER, oldMag);
        for (int i = 0; i < 6; ++i)
            device->SetTextureStageState(0, kTs[i], oldTs[i]);
        for (int i = 0; i < nRs; ++i)
            device->SetRenderState(kRs[i], oldRs[i]);
        if (oldDecl)
            device->SetVertexDeclaration(oldDecl);
        else
            device->SetFVF(oldFvf);
        device->SetVertexShader(oldVs);
        device->SetPixelShader(oldPs);
        device->SetTexture(0, oldTex);
        device->SetRenderTarget(0, oldRt);
        device->SetDepthStencilSurface(oldDepth);
        device->SetViewport(&oldVp);
        device->SetScissorRect(&oldScissor);
        if (oldRt)
            oldRt->Release();
        if (oldDepth)
            oldDepth->Release();
        if (oldTex)
            oldTex->Release();
        if (oldPs)
            oldPs->Release();
        if (oldVs)
            oldVs->Release();
        if (oldDecl)
            oldDecl->Release();
        if (g_open)
            DCVR_LOG_FIRST(1, "menu: drawn into the eye frame");
    }
}

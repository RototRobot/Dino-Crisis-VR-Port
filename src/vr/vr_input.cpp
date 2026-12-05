#include "vr_input.h"
#include "vr_session.h"
#include "head_camera.h"
#include "vr_menu.h"
#include "steamvr_input.h"
#include "hand_debug.h"
#include "gun_setup.h"
#include "hands.h"
#include "gun_model.h"
#include "grip_pose.h"
#include "state_watch.h"
#include "stereo.h"
#include "body_model.h"
#include "god_hands.h"
#include "../common/diag.h"
#include "../common/config.h"
#include "../common/log.h"
#include "../re/game_image.h"

#include <windows.h>
#include <xinput.h>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdio>

#include "openvr.h"

namespace dcvr
{
    namespace
    {
        volatile float g_finger[2][3] = {};
        // Step 119: optical hand tracking's bend at each finger joint (radians; thumb, index, middle,
        // ring, pinky x three joints), and whether the hand has them now.
        float g_angles[2][5][3] = {};
        volatile bool g_haveAngles[2] = {false, false};

        // Signed bend at i1 about the hand's side-to-side axis (index knuckle to little knuckle, step 120):
        // the angle from the bone before to the bone after, in the plane square to that axis.
        float SignedBend(const vr::VRBoneTransform_t* b, int i0, int i1, int i2)
        {
            float u[3], v[3], s[3];
            for (int k = 0; k < 3; ++k)
            {
                u[k] = b[i1].position.v[k] - b[i0].position.v[k];
                v[k] = b[i2].position.v[k] - b[i1].position.v[k];
                s[k] = b[22].position.v[k] - b[7].position.v[k];
            }
            const float ls = sqrtf(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
            if (ls < 1e-5f)
                return 0.0f;
            for (int k = 0; k < 3; ++k)
                s[k] /= ls;
            const float du = u[0] * s[0] + u[1] * s[1] + u[2] * s[2], dv = v[0] * s[0] + v[1] * s[1] + v[2] * s[2];
            for (int k = 0; k < 3; ++k)
            {
                u[k] -= s[k] * du;
                v[k] -= s[k] * dv;
            }
            const float x[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
            return atan2f(x[0] * s[0] + x[1] * s[1] + x[2] * s[2], u[0] * v[0] + u[1] * v[1] + u[2] * v[2]);
        }

        float Bend(const vr::VRBoneTransform_t* b, int i0, int i1, int i2)
        {
            float u[3], v[3];
            for (int k = 0; k < 3; ++k)
            {
                u[k] = b[i1].position.v[k] - b[i0].position.v[k];
                v[k] = b[i2].position.v[k] - b[i1].position.v[k];
            }
            const float lu = sqrtf(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]), lv = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (lu < 1e-5f || lv < 1e-5f)
                return 0.0f;
            float c = (u[0] * v[0] + u[1] * v[1] + u[2] * v[2]) / (lu * lv);
            c = c > 1.0f ? 1.0f : (c < -1.0f ? -1.0f : c);
            return acosf(c);
        }
    }

    int VrGunHand()
    {
        return g_config.leftHanded ? 0 : 1;
    }

    bool VrInputFingerAngles(int hand, float out[5][3])
    {
        if (hand < 0 || hand > 1 || !g_haveAngles[hand])
            return false;
        memcpy(out, g_angles[hand], sizeof(g_angles[hand]));
        return true;
    }

    float VrInputFinger(int hand, int finger)
    {
        return g_finger[hand][finger];
    }

    bool ProxyVideoLikely();
    extern HWND g_gameWindow;

    namespace
    {
        const uintptr_t kPadRead = 0x603510;  // thiscall, 1 arg (out struct or 0), ret 4
        uint8_t* g_tramp = nullptr;

        // Latest controller state: the input word bits and the stick (-1000..1000).
        volatile uint32_t g_bits = 0;
        volatile int32_t g_axisX = 0, g_axisY = 0;
        volatile float g_lookX = 0.0f, g_lookY = 0.0f;  // the other stick (chase camera)
        volatile float g_moveX = 0.0f, g_moveY = 0.0f;  // the movement stick, raw (modern movement)
        volatile uint32_t g_dirBits = 0;                // the movement stick's d-pad bits
        volatile uint32_t g_padMask = 0;                // step 196: bits kept from the game's own pad read
        volatile bool g_modernPaused = false;           // an aim button is held
        volatile DWORD g_lastMoveTick = 0;              // last movement input (any source)
        volatile DWORD g_skipUntil = 0;                 // video skip: all buttons until then
        volatile DWORD g_attackTick = 0;                // last attack button (any source)
        bool g_loggedControllers = false;
        int g_stickAxis[2] = {-1, -1};  // per hand: the axis that is a thumbstick (else a touchpad)
        int g_padAxis[2] = {-1, -1};    // per hand: a separate touchpad (WMR), else -1
        int g_gripAxis[2] = {-1, -1};   // per hand: an analog grip (Quest / Touch: a second trigger-type axis), else -1

        // Stick clicks (step 54): a short press is the game button; holding one for
        // long_press_ms runs a VR function instead; both together = bug capture.
        struct Click
        {
            bool down;
            DWORD since;
            bool used;        // a long press / chord fired: no game button on release
            DWORD pulseUntil; // short press: the game button is held this long
            DWORD firstAt;    // the turn stick: a short click waiting for a second (step 132)
        };
        Click g_click[2] = {};
        const DWORD kDoubleClickMs = 350;
        DWORD g_quickUntil = 0;

        // Aim on the off hand's grip (step 132): hold or toggle; in first person only taken at the gun's
        // support spot, and then the off hand holds the gun (two-hand pivot in vr_session).
        bool g_aimHeld = false, g_lastOffGrip = false;
        volatile bool g_bodyGrab[2] = {false, false};  // by physical hand (step 137)

        // Where the off hand takes the gun, in the gun hand controller's frame (metres: x right, y up,
        // z back), by the gun in her hand: the grip tool's spot (grip.ini, live) when it has one, else dcvr.ini's.
        void SupportSpot(float out[3])
        {
            const Config& c = g_config;
            const int slot = HandsGunPoseSlot();
            float gs[3];
            const float* s = GripSupportSpot(gs) ? gs
                             : slot == GunShotgun ? c.supportShotgun
                                                  : (slot == GunGrenade ? c.supportGrenade : c.supportPistol);
            out[0] = c.leftHanded ? -s[0] : s[0];
            out[1] = s[1];
            out[2] = s[2];
        }

        bool AtSupport()
        {
            float s[3], o[3], x[3], y[3], z[3], off[3], dn[3];
            SupportSpot(s);
            const int gun = VrGunHand();
            if (!VrControllerAxes(gun, o, x, y, z) || !VrControllerAxes(1 - gun, off, dn, dn, dn))
                return false;
            // Several off-hand styles per gun (grip tool, 2026-11-09): the one whose spot is nearest the off
            // hand becomes current, and its spot is tested. In the gun hand's frame, unmirrored.
            {
                const float d[3] = {off[0] - o[0], off[1] - o[1], off[2] - o[2]};
                float rel[3] = {x[0] * d[0] + x[1] * d[1] + x[2] * d[2], y[0] * d[0] + y[1] * d[1] + y[2] * d[2],
                                z[0] * d[0] + z[1] * d[1] + z[2] * d[2]};
                if (g_config.leftHanded)
                    rel[0] = -rel[0];
                float gs[3];
                if (GripPickSupport(rel, gs))
                {
                    s[0] = g_config.leftHanded ? -gs[0] : gs[0];
                    s[1] = gs[1];
                    s[2] = gs[2];
                }
            }
            float d2 = 0.0f;
            for (int i = 0; i < 3; ++i)
            {
                const float d = o[i] + x[i] * s[0] + y[i] * s[1] + z[i] * s[2] - off[i];
                d2 += d * d;
            }
            return d2 <= g_config.supportRadius * g_config.supportRadius;
        }

        // Settings menu (step 70): both grips held open / close it (it replaced
        // step 63's adjust mode).
        DWORD g_gripsSince = 0;
        bool g_gripsToggled = false;

        uint32_t PadBit(int button)
        {
            return button >= 0 && button < 12 ? 1u << (4 + button) : 0;
        }

        void* volatile g_padThis = nullptr;

        // Once: the game's keyboard table ({mask, DIK} pairs from this+8, +4), to
        // confirm which bits the keys (arrows: movement) set.
        void LogKeyTable()
        {
            static bool s_done = false;
            if (s_done || !g_padThis)
                return;
            s_done = true;
            __try
            {
                const uint8_t* cfg = *(uint8_t* const*)((const uint8_t*)g_padThis + 8);
                if (!cfg)
                    return;
                const uint8_t* e = cfg + 4;
                char line[512];
                int len = 0;
                for (int i = 0; i < 24 && *(const uint32_t*)e; ++i, e += 8)
                    len += sprintf_s(line + len, sizeof(line) - len, " %X:DIK%02X", *(const uint32_t*)e, e[4]);
                Log("controls: game key table (mask:key):%s", len ? line : " empty");
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                Log("controls: game key table not readable");
            }
        }

        // Which reads get the VR buttons (step 58): 0x603510 runs for each input
        // config; one with a key table is the keyboard read (bits = actions). A pad
        // config's word is remapped through the PAD column later, so it gets none.
        struct ReadInfo
        {
            void* self;
            bool keyboard;
        };
        ReadInfo g_reads[8];
        int g_readCount = 0;

        bool IsKeyboardRead(void* self)
        {
            for (int i = 0; i < g_readCount; ++i)
                if (g_reads[i].self == self)
                    return g_reads[i].keyboard;
            bool keyboard = false;
            int padIndex = -1;
            __try
            {
                const uint8_t* cfg = *(uint8_t* const*)((const uint8_t*)self + 8);
                if (cfg)
                {
                    padIndex = *(const int32_t*)cfg;
                    keyboard = *(const uint32_t*)(cfg + 4) != 0;  // first key table entry
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
            if (g_readCount < 8)
                g_reads[g_readCount++] = {self, keyboard};
            Log("controls: input read %p: %s (pad index %d)%s", self, keyboard ? "keyboard config" : "pad config",
                padIndex, keyboard ? " -- VR buttons go here" : "");
            return keyboard;
        }

        extern "C" uint32_t __cdecl DcvrPadMerge(uint32_t word, int32_t* out)
        {
            LogKeyTable();
            if (g_padThis && !IsKeyboardRead(g_padThis))
            {
                // Step 196: the gamepad's own read (GOG's dinput). Back is the mod's (a short press comes back
                // through the keyboard read), everything while the VR menu has the pad, and the directions
                // while its left stick drives modern movement.
                const uint32_t m = g_padMask;
                if (!m)
                    return word;
                word &= ~m;
                if (out)
                {
                    out[0] = (int32_t)word;
                    if (m & 0xF)
                    {
                        out[1] = 0;
                        out[2] = 0;
                    }
                }
                return word;
            }
            uint32_t bits = g_bits;
            int32_t ax = g_axisX, ay = g_axisY;
            // Video skip: the video loop reads the pad; which button it wants is not
            // known, so all of them (step 68's attack + Enter did not skip).
            if ((int)(g_skipUntil - GetTickCount()) > 0)
                bits |= 0x3FF0;
            // Modern movement (step 50): the stick's direction relative to the view
            // turns the character to face it and holds forward.
            {
                static bool s_quickHeld = false;
                const uint32_t quick = PadBit(3);  // keyboard word bit 3: quick turn
                if (bits & quick)
                {
                    if (HeadCameraQuickTurn(!s_quickHeld))
                        bits &= ~quick;
                    s_quickHeld = true;
                }
                else
                    s_quickHeld = false;
            }
            if (g_config.modernMovement && !g_modernPaused)
            {
                bool forward = false, backward = false;
                if (HeadCameraModernMove(g_moveX, g_moveY, &forward, &backward))
                {
                    bits &= ~g_dirBits;  // the stick's own d-pad bits are replaced
                    ax = 0;
                    ay = 0;
                    if (forward)
                    {
                        bits |= 1;  // up
                        ay = -1000;
                    }
                    else if (backward)
                    {
                        bits |= 2;  // down
                        ay = 1000;
                    }
                }
                else if (!HeadCameraAimingNow())
                    HeadCameraFaceView();
            }
            if (HeadCameraAimingNow())
            {
                // Step 184 (user: aiming the shotgun she only walks forward / back and turns): the movement stick
                // keeps up / down only; the turn comes from the look stick (third person, fixed cameras) or, in first
                // person, from the view (look stick or turning your body) -- as the game's own left / right, so she
                // turns as the game does (writing her yaw while aiming makes her slide and stops her firing).
                bits &= ~(g_dirBits & 0xCu);
                ax = 0;
                int turn = 0;
                if (HeadCameraChase() && HeadCameraFirstPerson())
                    turn = HeadCameraAimTurnToView();
                else
                    turn = g_lookX > 0.5f ? 1 : (g_lookX < -0.5f ? -1 : 0);
                if (turn > 0)
                {
                    bits |= 8;  // right
                    ax = 1000;
                }
                else if (turn < 0)
                {
                    bits |= 4;  // left
                    ax = -1000;
                }
                DCVR_LOG_FIRST(1, "controls: aiming -- move stick forward / back, turning from the %s",
                               HeadCameraChase() && HeadCameraFirstPerson() ? "view" : "look stick");
            }
            if (g_modernPaused)
                HeadCameraAimFace();
            // Movement input from any source (VR stick, keyboard, pad): tells a panning
            // gameplay camera from a cutscene (step 52).
            if (((word | bits) & 0xF) || ax || ay)
                g_lastMoveTick = GetTickCount();
            if ((word | bits) & (1u << (4 + 7)))  // keyboard word bit 7: attack
            {
                if (!g_attackTick || GetTickCount() - g_attackTick > 200)
                    StateWatchEvent("attack pressed (aim sent %u, game aiming %u)",
                                    (bits & g_config.modernPauseMask) ? 1u : 0u, HeadCameraGameAiming() ? 1u : 0u);
                g_attackTick = GetTickCount();
            }
            // The buttons the game receives, each time they change (bug reports: is the
            // grip reaching the game as dash?).
            {
                static uint32_t s_lastButtons = 0;
                const uint32_t buttons = (word | bits) & 0xFFF0;
                if (buttons != s_lastButtons)
                {
                    s_lastButtons = buttons;
                    if (buttons)
                    {
                        char list[64];
                        int len = 0;
                        for (int b = 0; b < 12; ++b)
                            if (buttons & (1u << (4 + b)))
                                len += sprintf_s(list + len, sizeof(list) - len, " %d", b);
                        DCVR_LOG_FIRST(80, "controls: game receives raw pad buttons%s (from VR: 0x%X)", list, bits & 0xFFF0);
                    }
                }
            }
            StateWatchPad(word | bits);
            if (!bits && !ax && !ay)
                return word;
            word |= bits;
            if (out)
            {
                out[0] = (int32_t)word;
                // The stick, for code that reads the analogue values; only when
                // the VR stick is deflected (a real pad's stays in charge otherwise).
                if (ax)
                    out[1] = ax;
                if (ay)
                    out[2] = ay;
            }
            return word;
        }

        // Replaces 0x603510's entry: run the original, then merge.
        __declspec(naked) void PadReadHook()
        {
            __asm {
                mov dword ptr [g_padThis], ecx
                push dword ptr [esp + 4]
                call dword ptr [g_tramp]  // thiscall: ecx untouched; pops its arg
                push dword ptr [esp + 4]  // out struct
                push eax
                call DcvrPadMerge
                add esp, 8
                ret 4
            }
        }

        uint64_t ButtonMask(int vrButton)
        {
            return vr::ButtonMaskFromId((vr::EVRButtonId)vrButton);
        }
    }

    void VrInputInstall()
    {
        if (g_tramp || !g_game.knownBuild || !g_config.controlsEnabled)
            return;
        static const uint8_t kExpect[5] = {0x83, 0xEC, 0x50, 0x53, 0x55};  // sub esp, 0x50 / push ebx / push ebp
        if (memcmp((const void*)kPadRead, kExpect, 5) != 0)
        {
            Log("controls: signature mismatch at 0x%08X, VR controllers not connected to the game", (unsigned)kPadRead);
            return;
        }
        g_tramp = (uint8_t*)VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (!g_tramp)
            return;
        memcpy(g_tramp, (const void*)kPadRead, 5);
        g_tramp[5] = 0xE9;
        *(int32_t*)(g_tramp + 6) = (int32_t)((kPadRead + 5) - ((uintptr_t)g_tramp + 10));
        DWORD old;
        VirtualProtect((void*)kPadRead, 5, PAGE_EXECUTE_READWRITE, &old);
        uint8_t* p = (uint8_t*)kPadRead;
        p[0] = 0xE9;
        *(int32_t*)(p + 1) = (int32_t)((uintptr_t)&PadReadHook - (kPadRead + 5));
        VirtualProtect((void*)kPadRead, 5, old, &old);
        FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
        const Config& c = g_config;
        Log("controls: pad read 0x%08X hooked; game pad buttons: triggers L%d R%d, grips L%d R%d, lower L%d R%d, upper "
            "L%d R%d, stick clicks L%d R%d (keyboard word buttons: 0 target, 2 aim, 3 quick turn, 4 sub screen, "
            "5 dash, 7 attack, 8 option, 9 pause); %s movement, long press %d ms",
            (unsigned)kPadRead, c.padLeftTrigger, c.padRightTrigger, c.padLeftGrip, c.padRightGrip, c.padLeftLower,
            c.padRightLower, c.padLeftUpper, c.padRightUpper, c.padLeftStickClick, c.padRightStickClick,
            c.modernMovement ? "modern" : "tank", c.longPressMs);
    }

    namespace
    {
        // Step 196 (user: a normal gamepad could not turn with the right stick or open the VR menu): the first
        // XInput pad, read here alongside GOG's dinput, which still gives the game its buttons and left stick.
        struct GamePad
        {
            WORD b;
            float lx, ly, rx, ry;  // -1..1, y up, dead zone taken out
        };
        typedef DWORD(WINAPI* XInputGetStateFn)(DWORD, XINPUT_STATE*);
        XInputGetStateFn g_xget = nullptr;
        DWORD g_backPulseUntil = 0;

        float PadAxis(SHORT v)
        {
            return v < 0 ? v / 32768.0f : v / 32767.0f;
        }

        void DeadZone(float& x, float& y)
        {
            const float dz = 0.24f, m = sqrtf(x * x + y * y);
            if (m <= dz)
            {
                x = y = 0.0f;
                return;
            }
            const float k = (m > 1.0f ? 1.0f : m - dz) / (1.0f - dz) / m;
            x *= k;
            y *= k;
        }

        bool ReadGamePad(GamePad& p)
        {
            static bool s_tried = false;
            static int s_slot = -1;
            static DWORD s_nextScan = 0;
            if (!s_tried)
            {
                s_tried = true;
                const char* const kDll[3] = {"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"};
                for (int i = 0; i < 3 && !g_xget; ++i)
                    if (HMODULE m = LoadLibraryA(kDll[i]))
                        g_xget = (XInputGetStateFn)GetProcAddress(m, "XInputGetState");
                if (!g_xget)
                    Log("controls: no XInput, gamepad extras off");
            }
            if (!g_xget)
                return false;
            XINPUT_STATE st;
            if (s_slot >= 0 && g_xget((DWORD)s_slot, &st) != ERROR_SUCCESS)
            {
                Log("controls: gamepad %d gone", s_slot);
                s_slot = -1;
            }
            if (s_slot < 0)
            {
                // An empty slot is slow to ask: look again every 2 s.
                const DWORD now = GetTickCount();
                if ((int)(now - s_nextScan) < 0)
                    return false;
                s_nextScan = now + 2000;
                for (int i = 0; i < 4 && s_slot < 0; ++i)
                    if (g_xget((DWORD)i, &st) == ERROR_SUCCESS)
                    {
                        s_slot = i;
                        Log("controls: gamepad found (XInput %d): right stick turns, left stick moves (modern movement), "
                            "hold Back for the VR menu (A choose, B close), hold a stick click for its VR function, "
                            "both stick clicks = bug capture",
                            i);
                    }
                if (s_slot < 0)
                    return false;
            }
            const XINPUT_GAMEPAD& g = st.Gamepad;
            p.b = g.wButtons;
            p.lx = PadAxis(g.sThumbLX);
            p.ly = PadAxis(g.sThumbLY);
            p.rx = PadAxis(g.sThumbRX);
            p.ry = PadAxis(g.sThumbRY);
            DeadZone(p.lx, p.ly);
            DeadZone(p.rx, p.ry);
            return true;
        }
    }

    void VrInputPoll()
    {
        if (!g_tramp)
            return;
        vr::IVRSystem* sys = (vr::IVRSystem*)VrSystem();
        if (!sys)
        {
            g_bits = 0;
            g_axisX = g_axisY = 0;
            return;
        }
        const Config& c = g_config;
        // SteamVR Input (step 115, [controls] steamvr_input): the buttons as actions, the hands' skeletons.
        const bool svr = SvrInputStart();
        if (svr)
            SvrInputUpdate();
        uint32_t bits = 0;
        float sx = 0.0f, sy = 0.0f, lx = 0.0f, ly = 0.0f;
        bool clickDown[2] = {false, false};
        bool gripDown[2] = {false, false};
        bool trigDown[2] = {false, false}, lowerDown[2] = {false, false}, upperDown[2] = {false, false};
        static bool godBlock[2] = {false, false};  // step 151: trigger + A held at a character (kept till let go)
        bool handSeen[2] = {false, false};
        // Left-handed (step 99): each role is read from the other controller, so every
        // button, stick and trigger is mirrored. "hand" is the role; fingers stay physical.
        static int s_lefty = -1;
        if (s_lefty != (c.leftHanded ? 1 : 0))
        {
            s_lefty = c.leftHanded ? 1 : 0;
            g_stickAxis[0] = g_stickAxis[1] = -1;
            g_padAxis[0] = g_padAxis[1] = -1;
            g_gripAxis[0] = g_gripAxis[1] = -1;
            Log("controls: %s-handed", s_lefty ? "left" : "right");
        }
        for (int hand = 0; hand < 2; ++hand)
        {
            const int phys = s_lefty ? 1 - hand : hand;
            const vr::TrackedDeviceIndex_t dev = sys->GetTrackedDeviceIndexForControllerRole(
                phys == 0 ? vr::TrackedControllerRole_LeftHand : vr::TrackedControllerRole_RightHand);
            if (dev == vr::k_unTrackedDeviceIndexInvalid)
                continue;
            vr::VRControllerState_t st;
            if (svr ? !SvrInputState(phys, &st) : !sys->GetControllerState(dev, &st, sizeof(st)))
                continue;
            if (svr && (!g_loggedControllers || g_stickAxis[hand] < 0))
            {
                // SvrInputState lays it out: the stick on axis 0, the trigger on 1, an analog grip on 2.
                g_stickAxis[hand] = 0;
                g_padAxis[hand] = -1;
                g_gripAxis[hand] = 2;
                char model[128] = {};
                sys->GetStringTrackedDeviceProperty(dev, vr::Prop_ModelNumber_String, model, sizeof(model));
                Log("controls: %s controller '%s' through SteamVR Input", phys == 0 ? "left" : "right", model);
            }
            else if (!g_loggedControllers || g_stickAxis[hand] < 0)
            {
                // The movement axis: the first thumbstick, else the first touchpad.
                // Legacy input puts it in different slots per controller (WMR: the
                // touchpad is axis 0 and the thumbstick axis 2 -- step 38 read axis 0).
                int stick = -1, pad = -1, grip = -1;
                char types[64] = {};
                for (int a = 0; a < (int)vr::k_unControllerStateAxisCount; ++a)
                {
                    const int32_t type = sys->GetInt32TrackedDeviceProperty(
                        dev, (vr::ETrackedDeviceProperty)(vr::Prop_Axis0Type_Int32 + a));
                    if (type == vr::k_eControllerAxis_Joystick && stick < 0)
                        stick = a;
                    if (type == vr::k_eControllerAxis_TrackPad && pad < 0)
                        pad = a;
                    // The trigger is axis 1; another trigger-type axis is an analog grip (step 114).
                    if (type == vr::k_eControllerAxis_Trigger && a != 1 && grip < 0)
                        grip = a;
                    snprintf(types + strlen(types), sizeof(types) - strlen(types), "%s%d", a ? " " : "", (int)type);
                }
                g_gripAxis[hand] = grip;
                Log("controls: %s controller axis types (0 none, 1 touchpad, 2 stick, 3 trigger): %s; analog grip axis %d",
                    phys == 0 ? "left" : "right", types, grip);
                g_stickAxis[hand] = stick >= 0 ? stick : (pad >= 0 ? pad : 0);
                g_padAxis[hand] = (stick >= 0 && pad >= 0) ? pad : -1;
                char model[128] = {};
                sys->GetStringTrackedDeviceProperty(dev, vr::Prop_ModelNumber_String, model, sizeof(model));
                Log("controls: %s controller '%s', movement axis %d (%s)", phys == 0 ? "left" : "right", model,
                    g_stickAxis[hand], stick >= 0 ? "thumbstick" : "touchpad");
            }
            const int axis = g_stickAxis[hand];
            const uint64_t pressed = st.ulButtonPressed;
            // Face buttons: lower (A / X, or a separate touchpad's click on WMR) and
            // upper (B / Y; OpenVR's application menu, the WMR menu button).
            const bool lower = (pressed & ButtonMask(vr::k_EButton_A)) ||
                               (g_padAxis[hand] >= 0 && (pressed & ButtonMask(vr::k_EButton_Axis0 + g_padAxis[hand])));
            lowerDown[hand] = lower;
            handSeen[hand] = true;
            // God hands (step 151, Diorama view): trigger + A pressed together with the hand at a character arms a
            // flick; letting go of either fires it (step 152: on release, so the swing before it sets the way).
            // From the press until both are up, that hand's trigger and A send the game nothing.
            {
                static bool s_comboWas[2] = {false, false};
                static int s_armed[2] = {-1, -1};
                const bool trig = st.rAxis[1].x > 0.5f;
                const bool combo = lower && trig;
                // Step 157: armed whenever the hand is at a character while both are held, not only at the press
                // (pressing on the way in, then swinging through her, missed every first flick).
                if (combo && s_armed[phys] < 0)
                {
                    s_armed[phys] = GodHandsNear(phys);
                    if (s_armed[phys] >= 0)
                        DCVR_LOG_FIRST(20, "controls: %s trigger + A at slot %d: flick armed", phys ? "right" : "left",
                                       s_armed[phys]);
                }
                else if (!combo && s_comboWas[phys] && s_armed[phys] >= 0)
                {
                    GodHandsPush(phys, s_armed[phys]);
                    DCVR_LOG_FIRST(20, "controls: %s trigger + A let go: flick slot %d", phys ? "right" : "left",
                                   s_armed[phys]);
                    s_armed[phys] = -1;
                }
                if (!combo)
                    s_armed[phys] = -1;
                s_comboWas[phys] = combo;
                godBlock[hand] = s_armed[phys] >= 0 || (godBlock[hand] && (lower || trig));
            }
            if (lower && !godBlock[hand])
                bits |= PadBit(hand == 0 ? c.padLeftLower : c.padRightLower);
            upperDown[hand] = (pressed & ButtonMask(vr::k_EButton_ApplicationMenu)) != 0;
            if (pressed & ButtonMask(vr::k_EButton_ApplicationMenu))
                bits |= PadBit(hand == 0 ? c.padLeftUpper : c.padRightUpper);
            gripDown[hand] = (pressed & ButtonMask(vr::k_EButton_Grip)) != 0;
            {
                // Step 137: a grip that goes down with the hand at a soft part of her body holds it (body_model)
                // until let go, and sends the game nothing: not aim, not dash. First person's tracked hands
                // only; not the off hand while it aims, nor the gun hand while it holds a gun.
                static bool s_gripWas[2] = {false, false};
                const bool pressNow = gripDown[hand] && !s_gripWas[phys];
                s_gripWas[phys] = gripDown[hand];
                if (!gripDown[hand])
                {
                    if (g_bodyGrab[phys])
                        StateWatchEvent("soft body let go (%s hand)", phys ? "right" : "left");
                    g_bodyGrab[phys] = false;
                    if (GodHandsHolding(phys))
                        GodHandsRelease(phys);
                }
                else if (pressNow && GodHandsNear(phys) >= 0)
                {
                    // God hands (step 151): a grip at a character in Diorama view holds it; nothing to the game.
                    GodHandsGrab(phys, GodHandsNear(phys));
                    DCVR_LOG_FIRST(20, "controls: %s grip holds slot %d", phys ? "right" : "left", GodHandsNear(phys));
                }
                else if (pressNow && c.bodySoftTouch && BodySoftNear(phys) &&
                         !(hand == 0 && g_aimHeld) && !(hand == 1 && BodyModelHolding()))
                {
                    g_bodyGrab[phys] = true;
                    DCVR_LOG_FIRST(20, "controls: %s grip holds a soft part", phys ? "right" : "left");
                }
            }
            if (gripDown[hand] && hand == 1 && !g_bodyGrab[phys] && !GodHandsHolding(phys))  // the off hand's grip: the aim hold below (step 132)
                bits |= PadBit(c.padRightGrip);
            // Trigger: axis 1, pressed past half (the off hand's: below, not while aiming).
            trigDown[hand] = st.rAxis[1].x > 0.5f && !godBlock[hand];
            if (trigDown[hand] && hand == 1)
                bits |= PadBit(c.padRightTrigger);
            {
                // Fingers (step 114, the controllers' touch sensors): the thumb down while it touches a
                // button or the stick; the index straight off the trigger, resting (0.3) when it
                // touches it, then curling with the pull; the other three with the analog grip where
                // there is one, else the grip button. Eased over a few polls so they move, not snap.
                const uint64_t rest = ButtonMask(vr::k_EButton_A) | ButtonMask(vr::k_EButton_ApplicationMenu) |
                                      ButtonMask(vr::k_EButton_Axis0 + axis);
                const bool onTrigger = (st.ulButtonTouched & ButtonMask(vr::k_EButton_Axis1)) != 0 || st.rAxis[1].x > 0.02f;
                const float pull = st.rAxis[1].x < 0.0f ? 0.0f : (st.rAxis[1].x > 1.0f ? 1.0f : st.rAxis[1].x);
                const int ga = g_gripAxis[hand];
                const float grip = ga >= 0 ? st.rAxis[ga].x : (gripDown[hand] ? 1.0f : 0.0f);
                float want[3] = {(st.ulButtonTouched & rest) ? 1.0f : 0.0f, onTrigger ? 0.3f + 0.7f * pull : 0.0f,
                                       grip < 0.0f ? 0.0f : (grip > 1.0f ? 1.0f : grip)};
                // Hand tracking (SteamVR Input): the fingers' own curls. [controls] hand_curls: 1 (auto)
                // whenever SteamVR has more than its estimate from the buttons, 2 always, 0 never.
                float curls[3];
                int level = 0;
                if (svr && c.handCurls > 0 && SvrInputCurls(phys, curls, &level) && (c.handCurls == 2 || level > 0))
                    for (int f = 0; f < 3; ++f)
                        want[f] = curls[f] < 0.0f ? 0.0f : (curls[f] > 1.0f ? 1.0f : curls[f]);
                for (int f = 0; f < 3; ++f)
                    g_finger[phys][f] += (want[f] - g_finger[phys][f]) * 0.5f;
                // Optical tracking ("full"): every finger joint's own bend, from the 31-bone skeleton --
                // the summary above gives one curl for three fingers and only about half its range
                // (a firm grip read 0.4-0.5, step 118's poses).
                vr::VRBoneTransform_t bones[31];
                float c5[5], sp[4];
                int lv = 0;
                if (svr && c.handCurls > 0 && SvrInputSkeleton(phys, bones, c5, sp, &lv) && (lv == 2 || c.handCurls == 2))
                {
                    // Chains: thumb 1-5, index 6-10, middle 11-15, ring 16-20, pinky 21-25 (OpenVR's hand).
                    static const int kChain[5][5] = {{1, 2, 3, 4, 5}, {6, 7, 8, 9, 10}, {11, 12, 13, 14, 15},
                                                     {16, 17, 18, 19, 20}, {21, 22, 23, 24, 25}};
                    // Step 120: each joint against SteamVR's open hand, the way it bends to the fist
                    // being +, so a finger bent back goes below zero and the thumb's base has its own.
                    // The fingers by the signed bend about the hand's side axis; the thumb, which moves
                    // across that axis, by the unsigned angle.
                    const vr::VRBoneTransform_t* open = nullptr;
                    const vr::VRBoneTransform_t* fist = nullptr;
                    const bool ref = SvrInputReference(phys, &open, &fist);
                    float a[5][3];
                    for (int f = 0; f < 5; ++f)
                        for (int k = 0; k < 3; ++k)
                        {
                            const int i0 = kChain[f][k], i1 = kChain[f][k + 1], i2 = kChain[f][k + 2];
                            auto bend = [&](const vr::VRBoneTransform_t* b) {
                                return f == 0 ? Bend(b, i0, i1, i2) : SignedBend(b, i0, i1, i2);
                            };
                            const float now = bend(bones);
                            if (ref)
                            {
                                const float o = bend(open), toFist = bend(fist) - o;
                                a[f][k] = (toFist < 0.0f ? -1.0f : 1.0f) * (now - o);
                            }
                            else
                                a[f][k] = f == 0 ? now : fabsf(now);
                        }
                    const float ease = g_haveAngles[phys] ? 0.6f : 1.0f;
                    for (int f = 0; f < 5; ++f)
                        for (int k = 0; k < 3; ++k)
                            g_angles[phys][f][k] += (a[f][k] - g_angles[phys][f][k]) * ease;
                    g_haveAngles[phys] = true;
                }
                else
                    g_haveAngles[phys] = false;
            }
            // Stick click: the button of the movement axis (handled below).
            clickDown[hand] = (pressed & ButtonMask(vr::k_EButton_Axis0 + axis)) != 0;
            if (hand == (c.padMoveStick == 1 ? 1 : 0))
            {
                sx = st.rAxis[axis].x;
                sy = st.rAxis[axis].y;
            }
            else
            {
                lx = st.rAxis[axis].x;
                ly = st.rAxis[axis].y;
            }
        }
        g_loggedControllers = true;
        // Step 196: the gamepad, where the VR controllers leave a stick idle.
        GamePad gp = {};
        const bool pad = c.gamepad && ReadGamePad(gp);
        uint32_t padMask = 0;
        bool padMenuToggle = false;
        if (pad)
        {
            if (fabsf(lx) < 0.2f && fabsf(ly) < 0.2f)
            {
                lx = gp.rx;
                ly = gp.ry;
            }
            // Modern movement: the left stick as the VR movement stick (the game's own read loses its directions
            // then, below); tank controls keep the game's own.
            if (c.modernMovement && (gp.lx != 0.0f || gp.ly != 0.0f) && fabsf(sx) < 0.2f && fabsf(sy) < 0.2f)
            {
                sx = gp.lx;
                sy = gp.ly;
                padMask |= 0xF;
            }
            if (gp.b & XINPUT_GAMEPAD_LEFT_THUMB)
                clickDown[0] = true;
            if (gp.b & XINPUT_GAMEPAD_RIGHT_THUMB)
                clickDown[1] = true;
            // Back: held = the VR menu; a short press reaches the game on release (its own Option button).
            static DWORD s_backSince = 0;
            static bool s_backUsed = false;
            const DWORD now = GetTickCount();
            padMask |= PadBit(8);
            if (gp.b & XINPUT_GAMEPAD_BACK)
            {
                if (!s_backSince)
                {
                    s_backSince = now;
                    s_backUsed = false;
                }
                else if (!s_backUsed && now - s_backSince >= (DWORD)c.longPressMs)
                {
                    s_backUsed = true;
                    padMenuToggle = true;
                }
            }
            else if (s_backSince)
            {
                if (!s_backUsed && !VrMenuOpen())
                    g_backPulseUntil = now + 150;
                s_backSince = 0;
            }
            if ((int)(g_backPulseUntil - now) > 0)
                bits |= PadBit(8);
        }
        // The off hand (role 0) (step 132): its grip aims, held or toggled; in first person (tracked arms)
        // a grip only takes hold at the gun's support spot, and the gun then pivots between both hands.
        // Its trigger is the other trigger (interact) while not aiming. Both grips together are the menu's.
        {
            // Step 135: a grip held (or toggled on) away from the gun waits -- the hand reaching the spot
            // takes hold then. Once held, only letting go (or the next press, toggled) lets go: the hand
            // drifting off the spot, the gun hand's grip, or a moment of lost tracking does not.
            const bool fp = HeadCameraFirstPerson() && c.fpTrackHands;
            const bool grip = gripDown[0] && !gripDown[1] && !g_bodyGrab[c.leftHanded ? 1 : 0] &&
                              !GodHandsHolding(c.leftHanded ? 1 : 0);
            const bool press = grip && !g_lastOffGrip;
            g_lastOffGrip = grip;
            static bool s_reaching = false;  // toggled on away from the gun: waiting for the hand
            static DWORD s_seenAt = 0;
            const DWORD nowAim = GetTickCount();
            if (handSeen[0])
                s_seenAt = nowAim;
            const bool was = g_aimHeld;
            if (c.aimGripToggle)
            {
                if (press)
                {
                    if (g_aimHeld || s_reaching)
                        g_aimHeld = s_reaching = false;
                    else
                        s_reaching = true;
                }
            }
            else
                s_reaching = gripDown[0] && (grip || g_aimHeld);
            if (s_reaching && !g_aimHeld && (!fp || AtSupport()))
                g_aimHeld = true;
            if (!c.aimGripToggle && !gripDown[0])
                g_aimHeld = false;
            if (c.aimGripToggle && g_aimHeld)
                s_reaching = true;
            if (VrMenuOpen() || (s_seenAt && nowAim - s_seenAt > 500))
                g_aimHeld = s_reaching = false;
            if (g_aimHeld != was)
            {
                Log("controls: off-hand grip %s aiming%s", g_aimHeld ? "starts" : "stops",
                    g_aimHeld && fp ? " (two hands on the gun)" : "");
                StateWatchEvent("aim %s%s", g_aimHeld ? "on" : "off", g_aimHeld && fp ? " (two hands)" : "");
            }
            else if (press && !g_aimHeld)
                StateWatchEvent("off-hand grip pressed away from the gun: waiting for the hand");
            // The game sometimes ignores an aim press (it was busy: hurt, getting up): aiming is the game's
            // G+0x40 bit 0x800 (step 133's log). Held 400 ms without it: let go for 70 ms and press again,
            // so whenever the laser shows the trigger shoots ([controls] aim_repress).
            bool repressGap = false;
            {
                static DWORD s_aimSince = 0, s_gapUntil = 0;
                const bool gameAims = HeadCameraGameAiming();
                if (!g_aimHeld || gameAims)
                    s_aimSince = g_aimHeld ? nowAim : 0;
                else if (!s_aimSince)
                    s_aimSince = nowAim;
                if (c.aimRepress && g_aimHeld && !gameAims && s_aimSince && nowAim - s_aimSince > 400 &&
                    !StereoUiVisible())
                {
                    s_gapUntil = nowAim + 70;
                    s_aimSince = nowAim + 70;
                    StateWatchEvent("aim held but the game is not aiming: aim pressed again");
                    DCVR_LOG_FIRST(40, "controls: aim held 400 ms but the game is not aiming -- pressed again");
                }
                repressGap = (int)(s_gapUntil - nowAim) > 0;
            }
            if (g_aimHeld && !repressGap)
                bits |= PadBit(c.padLeftGrip);
            else if (trigDown[0])
                bits |= PadBit(c.padLeftTrigger);
            float s[3];
            SupportSpot(s);
            VrSetTwoHand(g_aimHeld && fp, VrGunHand(), s, HandsGunPoseSlot() != GunPistol);  // the pistol: no pivot (132g)
        }
        // Video skip (step 68): while a video plays, A / the lower face button or the
        // right trigger sends Enter to the game window (the button bits are sent too).
        {
            static bool s_wasDown = false;
            const bool skipDown = (bits & (PadBit(c.padRightLower) | PadBit(c.padRightTrigger))) != 0;
            if (ProxyVideoLikely() && g_config.videoSkip && skipDown && !s_wasDown && g_gameWindow)
            {
                PostMessageA(g_gameWindow, WM_KEYDOWN, VK_RETURN, 0x001C0001);
                PostMessageA(g_gameWindow, WM_KEYUP, VK_RETURN, 0xC01C0001);
                g_skipUntil = GetTickCount() + 300;  // and every game button for 0.3 s (step 69)
                Log("controls: video skip -- Enter and all game buttons sent");
            }
            s_wasDown = skipDown;
        }
        // Settings menu: both grips held 400 ms toggle it; while open the controllers
        // drive it and send nothing to the game.
        {
            const DWORD now = GetTickCount();
            if (gripDown[0] && gripDown[1] && !g_bodyGrab[0] && !g_bodyGrab[1] && !GodHandsHolding(0) &&
                !GodHandsHolding(1))  // not two hands holding her (step 137) or a character (151)
            {
                bits &= ~(PadBit(c.padLeftGrip) | PadBit(c.padRightGrip));
                if (!g_gripsSince)
                    g_gripsSince = now;
                if (!g_gripsToggled && now - g_gripsSince >= 400)
                {
                    g_gripsToggled = true;
                    VrMenuToggle();
                }
            }
            else
            {
                g_gripsSince = 0;
                g_gripsToggled = false;
            }
            if (padMenuToggle)
            {
                VrMenuToggle();
                Log("controls: gamepad Back held -- VR menu %s", VrMenuOpen() ? "open" : "closed");
            }
            if (VrMenuOpen())
            {
                MenuInput mi;
                const int ph = handSeen[1] ? 1 : 0;  // pointer hand: right, else left
                mi.trigger = trigDown[ph];
                mi.lower = lowerDown[ph];
                mi.upper = upperDown[ph];
                mi.stickX = lx;
                mi.stickY = ly;
                if (pad)
                {
                    // Step 196: A chooses, B closes, either stick or the d-pad moves.
                    mi.lower = mi.lower || (gp.b & XINPUT_GAMEPAD_A) != 0;
                    mi.upper = mi.upper || (gp.b & XINPUT_GAMEPAD_B) != 0;
                    if (fabsf(mi.stickX) < 0.2f && fabsf(mi.stickY) < 0.2f)
                    {
                        mi.stickX = gp.lx + ((gp.b & XINPUT_GAMEPAD_DPAD_RIGHT) ? 1.0f : 0.0f) -
                                    ((gp.b & XINPUT_GAMEPAD_DPAD_LEFT) ? 1.0f : 0.0f);
                        mi.stickY = gp.ly + ((gp.b & XINPUT_GAMEPAD_DPAD_UP) ? 1.0f : 0.0f) -
                                    ((gp.b & XINPUT_GAMEPAD_DPAD_DOWN) ? 1.0f : 0.0f);
                    }
                }
                VrMenuUpdate(mi);
                bits = 0;
                sx = sy = lx = ly = 0.0f;
                clickDown[0] = clickDown[1] = false;
            }
            else if (HandDebugOn() || GunSetupActive())
            {
                // Hand tracking debug (step 116): the hands move freely, the game gets nothing.
                bits = 0;
                sx = sy = lx = ly = 0.0f;
                clickDown[0] = clickDown[1] = false;
            }
            // Step 196: while the VR menu has the pad, and after it closes until every pad button is let go (B
            // would reach the game as cancel), the game's own pad read gets nothing.
            static bool s_padHeld = false;
            if (VrMenuOpen())
                s_padHeld = true;
            else if (!pad || !gp.b)
                s_padHeld = false;
            if (pad && s_padHeld)
                padMask = 0xFFFF;
        }
        // Stick clicks: short = game button (left_stick_click / right_stick_click),
        // long = VR function (left: camera mode, right: recentre), both = capture.
        {
            const DWORD now = GetTickCount();
            static DWORD s_lastChord = 0;
            if (clickDown[0] && clickDown[1] && !(g_click[0].used && g_click[1].used))
            {
                g_click[0].used = g_click[1].used = true;
                if (now - s_lastChord > 1000)  // a bouncing click asked twice (step 56)
                    DiagRequestCapture();
                s_lastChord = now;
            }
            const int lookHand = c.padMoveStick ? 0 : 1;  // the stick that does not move her
            for (int h = 0; h < 2; ++h)
            {
                Click& k = g_click[h];
                if (clickDown[h] && !k.down)
                {
                    k.down = true;
                    k.since = now;
                    k.used = false;
                }
                else if (clickDown[h] && !k.used && now - k.since >= (DWORD)c.longPressMs)
                {
                    k.used = true;
                    if (h == 0)
                        HeadCameraCycleMode();
                    else
                        VrInputRecenter();
                }
                else if (!clickDown[h] && k.down)
                {
                    k.down = false;
                    if (!k.used)
                    {
                        // The turn stick (step 132): a second click soon after is a quick turn, so its
                        // own button waits until no second click came.
                        if (h == lookHand && c.quickTurnDoubleClick)
                        {
                            if (k.firstAt && now - k.firstAt <= kDoubleClickMs)
                            {
                                k.firstAt = 0;
                                g_quickUntil = now + 150;
                                Log("controls: turn stick double click -- quick turn");
                            }
                            else
                                k.firstAt = now;
                        }
                        else
                            k.pulseUntil = now + 150;
                    }
                }
                if (k.firstAt && !k.down && now - k.firstAt > kDoubleClickMs)
                {
                    k.firstAt = 0;
                    k.pulseUntil = now + 150;
                }
                if ((int)(k.pulseUntil - now) > 0)
                    bits |= PadBit(h == 0 ? c.padLeftStickClick : c.padRightStickClick);
            }
            if ((int)(g_quickUntil - now) > 0)
                bits |= PadBit(3);  // keyboard word button 3: quick turn
        }
        if (fabsf(sx) > 0.5f || fabsf(sy) > 0.5f)
            DCVR_LOG_FIRST(3, "controls: movement stick (%.2f, %.2f)", sx, sy);
        // Stick -> d-pad bits (the game's tank controls are digital) and the
        // analogue values. OpenVR y is up; the game's is down.
        const float dz = c.padDeadzone;
        int32_t ax = 0, ay = 0;
        uint32_t dir = 0;
        if (sy > dz)
            dir |= 1;  // up
        else if (sy < -dz)
            dir |= 2;  // down
        if (sx < -dz)
            dir |= 4;  // left
        else if (sx > dz)
            dir |= 8;  // right
        bits |= dir;
        g_dirBits = dir;
        g_moveX = sx;
        g_moveY = sy;
        // Aim buttons pause modern movement (aiming turns with tank controls).
        g_modernPaused = (bits & c.modernPauseMask) != 0 || g_aimHeld;  // also through an aim re-press gap (step 135)
        if (fabsf(sx) > dz)
            ax = (int32_t)(sx * 1000.0f);
        if (fabsf(sy) > dz)
            ay = (int32_t)(-sy * 1000.0f);
        g_axisX = ax;
        g_axisY = ay;
        g_bits = bits;
        g_padMask = pad ? padMask : 0;
        g_lookX = lx;
        g_lookY = ly;
    }

    DWORD VrInputLastMoveTick()
    {
        return g_lastMoveTick;
    }

    void VrInputLookStick(float* x, float* y)
    {
        *x = g_lookX;
        *y = g_lookY;
    }

    void VrInputRecenter()
    {
        if (!VrReady())
            return;
        VrRecenter();
        HeadCameraRecentred();  // the chase camera re-aims behind the character
    }

    bool VrInputBodyGrab(int phys)
    {
        return phys >= 0 && phys < 2 && g_bodyGrab[phys];
    }

    bool VrInputAiming()
    {
        return g_modernPaused;
    }

    bool VrInputRecentAttack()
    {
        return g_attackTick && GetTickCount() - g_attackTick < 1000;
    }
}

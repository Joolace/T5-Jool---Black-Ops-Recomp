// sdl_xinput.cpp - XInput 1.3 sopra SDL_GameController: il codice del gamepad del motore (win_gamepad.cpp)
// resta invariato e funziona con qualunque controller riconosciuto da SDL (Xbox, DualShock/DualSense,
// Switch Pro, pad Bluetooth su Android, i comandi integrati delle console portatili Android...).
#if !defined(_WIN32)

#include <t5/t5_modmenu.h>
#include <windows.h>
#include <XInput.h>
#include "../t5_win32_extra.h"
#include <SDL.h>
#include <cstdio>
#include "../t5_touch.h"

#include <mutex>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <universal/dvar.h>

namespace
{
struct Pad
{
    SDL_GameController *ctrl = nullptr;
    SDL_JoystickID id = -1;
    DWORD packet = 0;
    XINPUT_GAMEPAD last{};
};

std::mutex g_padLock;
Pad g_pads[XUSER_MAX_COUNT];
bool g_enabled = true;

// T5Jool: mappature in piu' per i pad che SDL non conosce (database della comunita' "gamecontrollerdb.txt", nella
// cartella del gioco o in t5jool/), e una riga nel log per ogni pad: nome, tipo, se e' riconosciuto o ignorato.
void LoadExtraMappings()
{
    static bool done;
    if (done) return;
    done = true;
    for (const char *path : { "gamecontrollerdb.txt", "t5jool/gamecontrollerdb.txt" })
    {
        const int n = SDL_GameControllerAddMappingsFromFile(path);
        if (n > 0)
            fprintf(stderr, "T5Jool pad: %d mappature caricate da %s\n", n, path);
    }
}

const char *PadTypeName(SDL_GameController *c)
{
#if SDL_VERSION_ATLEAST(2, 0, 12)
    switch (SDL_GameControllerGetType(c))
    {
    case SDL_CONTROLLER_TYPE_XBOX360:
    case SDL_CONTROLLER_TYPE_XBOXONE: return "Xbox";
    case SDL_CONTROLLER_TYPE_PS3: return "PS3";
    case SDL_CONTROLLER_TYPE_PS4: return "PS4";
#if SDL_VERSION_ATLEAST(2, 0, 14)
    case SDL_CONTROLLER_TYPE_PS5: return "PS5";
#endif
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO: return "Switch Pro";
    default: return "generico";
    }
#else
    (void)c;
    return "?";
#endif
}

// Assegna i controller collegati agli slot liberi e libera quelli scollegati.
void RefreshPads()
{
    LoadExtraMappings();
    for (Pad &p : g_pads)
    {
        if (p.ctrl && !SDL_GameControllerGetAttached(p.ctrl))
        {
            SDL_GameControllerClose(p.ctrl);
            p = Pad{};
        }
    }
    int n = SDL_NumJoysticks();
    static SDL_JoystickID s_reported[32];
    static int s_reportedCount;
    for (int i = 0; i < n; ++i)
    {
        SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(i);
        bool reported = false;
        for (int k = 0; k < s_reportedCount; ++k) reported |= s_reported[k] == id;
        if (!reported && s_reportedCount < 32)
        {
            s_reported[s_reportedCount++] = id;
            char guid[64];
            SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(i), guid, sizeof(guid));
            const char *name = SDL_JoystickNameForIndex(i);
            if (SDL_IsGameController(i))
                fprintf(stderr, "T5Jool pad: '%s' riconosciuto (GUID %s)\n", name ? name : "?", guid);
            else if (!name || !strstr(name, "Accelerometer")) // Android lists the phone's accelerometer as a joystick
                fprintf(stderr, "T5Jool pad: '%s' ignorato, SDL non lo conosce come controller (GUID %s): serve una "
                                "mappatura in gamecontrollerdb.txt\n", name ? name : "?", guid);
        }
        if (!SDL_IsGameController(i)) continue;
        bool used = false;
        for (Pad &p : g_pads) used |= p.ctrl && p.id == id;
        if (used) continue;
        for (Pad &p : g_pads)
        {
            if (p.ctrl) continue;
            p.ctrl = SDL_GameControllerOpen(i);
            p.id = id;
            if (p.ctrl)
                fprintf(stderr, "T5Jool pad: '%s' in uso (tipo %s)\n", SDL_GameControllerName(p.ctrl) ? SDL_GameControllerName(p.ctrl) : "?",
                        PadTypeName(p.ctrl));
            if (p.ctrl)
            {
                // which raw axes and buttons the pad has and how SDL maps them (to find stray inputs such
                // as a touchpad reported as axes)
                SDL_Joystick *j = SDL_GameControllerGetJoystick(p.ctrl);
                char *mapping = SDL_GameControllerMapping(p.ctrl);
                fprintf(stderr, "T5Jool pad: %d axes, %d buttons, %d hats; mapping %s\n", j ? SDL_JoystickNumAxes(j) : -1,
                        j ? SDL_JoystickNumButtons(j) : -1, j ? SDL_JoystickNumHats(j) : -1, mapping ? mapping : "(none)");
                if (mapping)
                    SDL_free(mapping);
            }
            break;
        }
    }
}

SHORT Axis(SDL_GameController *c, SDL_GameControllerAxis a, bool invert)
{
    int v = SDL_GameControllerGetAxis(c, a);
    if (invert) v = -v - 1; // SDL: giù = positivo; XInput: su = positivo
    if (v < -32768) v = -32768;
    if (v > 32767) v = 32767;
    return static_cast<SHORT>(v);
}

BYTE Trigger(SDL_GameController *c, SDL_GameControllerAxis a)
{
    int v = SDL_GameControllerGetAxis(c, a); // 0..32767
    return static_cast<BYTE>(v <= 0 ? 0 : (v * 255) / 32767);
}

// ------------------------------------------------------------------------------------- rimappatura
// T5_PADMAP="azione=tasto,..." (dal lanciatore Android): quale tasto fisico produce ogni comando del pad
// che il gioco vede. Azioni e tasti: a b x y lb rb lt rt ls rs start back up down left right.
// T5_PADSWAP=1 scambia le levette (mancini).
enum PadSlot { P_A, P_B, P_X, P_Y, P_LB, P_RB, P_LT, P_RT, P_LS, P_RS, P_START, P_BACK, P_UP, P_DOWN, P_LEFT, P_RIGHT, P_COUNT };
const char *const kSlotNames[P_COUNT] = { "a", "b", "x", "y", "lb", "rb", "lt", "rt", "ls", "rs", "start", "back", "up", "down", "left", "right" };
const WORD kSlotXButton[P_COUNT] = { XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_Y,
                                     XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER, 0, 0,
                                     XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB, XINPUT_GAMEPAD_START,
                                     XINPUT_GAMEPAD_BACK, XINPUT_GAMEPAD_DPAD_UP, XINPUT_GAMEPAD_DPAD_DOWN,
                                     XINPUT_GAMEPAD_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_RIGHT };
int g_padMap[P_COUNT]; // uscita -> tasto fisico
bool g_padSwap;
bool g_padMapLoaded;

int SlotByName(const char *s, size_t n)
{
    for (int i = 0; i < P_COUNT; ++i)
        if (strlen(kSlotNames[i]) == n && !strncmp(kSlotNames[i], s, n))
            return i;
    return -1;
}

void LoadPadMap()
{
    g_padMapLoaded = true;
    for (int i = 0; i < P_COUNT; ++i)
        g_padMap[i] = i;
    if (const char *sw = getenv("T5_PADSWAP"))
        g_padSwap = *sw == '1';
    const char *m = getenv("T5_PADMAP");
    if (!m)
        return;
    while (*m)
    {
        const char *eq = strchr(m, '='), *end = strchr(m, ',');
        if (!end)
            end = m + strlen(m);
        if (eq && eq < end)
        {
            const int out = SlotByName(m, (size_t)(eq - m)), in = SlotByName(eq + 1, (size_t)(end - eq - 1));
            if (out >= 0 && in >= 0)
                g_padMap[out] = in;
        }
        m = *end ? end + 1 : end;
    }
    fprintf(stderr, "T5Jool: mappa del controller da T5_PADMAP%s\n", g_padSwap ? ", levette scambiate" : "");
}

// valore 0..255 di un tasto fisico (grilletti analogici, il resto 0 o 255)
int PhysValue(SDL_GameController *c, int slot)
{
    static const SDL_GameControllerButton kButton[P_COUNT] = {
        SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_X, SDL_CONTROLLER_BUTTON_Y,
        SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, SDL_CONTROLLER_BUTTON_INVALID,
        SDL_CONTROLLER_BUTTON_INVALID, SDL_CONTROLLER_BUTTON_LEFTSTICK, SDL_CONTROLLER_BUTTON_RIGHTSTICK,
        SDL_CONTROLLER_BUTTON_START, SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_DPAD_UP,
        SDL_CONTROLLER_BUTTON_DPAD_DOWN, SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT };
    if (slot == P_LT)
        return Trigger(c, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
    if (slot == P_RT)
        return Trigger(c, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
    return SDL_GameControllerGetButton(c, kButton[slot]) ? 255 : 0;
}
} // namespace

// T5Jool: in a split-screen session each pad is its own player (the second one is player 2), so the
// first player does not take every pad. Weak: only the Zombies library has split-screen.
bool CL_SplitScreenSessionRequested() __attribute__((weak));
bool T5_SplitHostMenuOpen() __attribute__((weak));
static bool SplitScreenOn()
{
    // T5Jool: while the shared pause menu is open both pads drive player 1 again
    if (T5_SplitHostMenuOpen && T5_SplitHostMenuOpen())
        return false;
    return CL_SplitScreenSessionRequested && CL_SplitScreenSessionRequested();
}

// T5Jool: a PlayStation controller is connected (its touchpad must not move the view, see sdl_user32)
bool T5_SonyPadConnected()
{
    std::lock_guard<std::mutex> l(g_padLock);
    for (Pad &p : g_pads)
    {
        if (!p.ctrl)
            continue;
        const char *n = SDL_GameControllerName(p.ctrl);
        const SDL_GameControllerType t = SDL_GameControllerGetType(p.ctrl);
        if (t == SDL_CONTROLLER_TYPE_PS3 || t == SDL_CONTROLLER_TYPE_PS4 || t == SDL_CONTROLLER_TYPE_PS5
            || (n && (strstr(n, "DualSense") || strstr(n, "DUALSHOCK") || strstr(n, "PS4") || strstr(n, "PS5")
                      || strstr(n, "Sony") || !strcmp(n, "Wireless Controller"))))
            return true;
    }
    return false;
}

DWORD XInputGetState(DWORD user, XINPUT_STATE *state)
{
    if (user >= XUSER_MAX_COUNT || !state) return ERROR_DEVICE_NOT_CONNECTED;
    std::lock_guard<std::mutex> l(g_padLock);
    RefreshPads();
    Pad &p = g_pads[user];
    // comandi touch: controller virtuale nello slot 0, unito al pad vero se c'e'
    XINPUT_GAMEPAD touch{};
    const bool touchOn = user == 0 && BO1Touch_GetPad(&touch);
    bool anyPad = p.ctrl != nullptr;
    if (user == 0 && !SplitScreenOn())
        for (Pad &q : g_pads) anyPad |= q.ctrl != nullptr;
    if (!anyPad && !touchOn) return ERROR_DEVICE_NOT_CONNECTED;

    XINPUT_GAMEPAD g{};
    if (g_enabled)
    {
        static const struct { SDL_GameControllerButton b; WORD x; } map[] = {
            { SDL_CONTROLLER_BUTTON_DPAD_UP, XINPUT_GAMEPAD_DPAD_UP },
            { SDL_CONTROLLER_BUTTON_DPAD_DOWN, XINPUT_GAMEPAD_DPAD_DOWN },
            { SDL_CONTROLLER_BUTTON_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_LEFT },
            { SDL_CONTROLLER_BUTTON_DPAD_RIGHT, XINPUT_GAMEPAD_DPAD_RIGHT },
            { SDL_CONTROLLER_BUTTON_START, XINPUT_GAMEPAD_START },
            { SDL_CONTROLLER_BUTTON_BACK, XINPUT_GAMEPAD_BACK },
            { SDL_CONTROLLER_BUTTON_LEFTSTICK, XINPUT_GAMEPAD_LEFT_THUMB },
            { SDL_CONTROLLER_BUTTON_RIGHTSTICK, XINPUT_GAMEPAD_RIGHT_THUMB },
            { SDL_CONTROLLER_BUTTON_LEFTSHOULDER, XINPUT_GAMEPAD_LEFT_SHOULDER },
            { SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER },
            { SDL_CONTROLLER_BUTTON_A, XINPUT_GAMEPAD_A },
            { SDL_CONTROLLER_BUTTON_B, XINPUT_GAMEPAD_B },
            { SDL_CONTROLLER_BUTTON_X, XINPUT_GAMEPAD_X },
            { SDL_CONTROLLER_BUTTON_Y, XINPUT_GAMEPAD_Y },
        };
        // T5Jool: player 1 takes every connected controller. A second controller (a DualSense paired to a
        // handheld whose built-in pad is the first) went to slot 2, which a solo game never reads.
        Pad *sources[XUSER_MAX_COUNT];
        int sourceCount = 0;
        if (user == 0 && !SplitScreenOn())
        {
            for (Pad &q : g_pads)
                if (q.ctrl)
                    sources[sourceCount++] = &q;
        }
        else if (p.ctrl)
            sources[sourceCount++] = &p;
        // split-screen: the game has one pause menu; player 2's Start / Back open it too
        if (user == 0 && SplitScreenOn())
            for (int k = 1; k < XUSER_MAX_COUNT; ++k)
                if (g_pads[k].ctrl)
                {
                    if (SDL_GameControllerGetButton(g_pads[k].ctrl, SDL_CONTROLLER_BUTTON_START))
                        g.wButtons |= XINPUT_GAMEPAD_START;
                    if (SDL_GameControllerGetButton(g_pads[k].ctrl, SDL_CONTROLLER_BUTTON_BACK))
                        g.wButtons |= XINPUT_GAMEPAD_BACK;
                }
        for (int si = 0; si < sourceCount; ++si)
        {
            Pad *src = sources[si];
            XINPUT_GAMEPAD one{};
            // T5Jool: log raw axes that move a lot (at most 40 lines per pad), to see where a touchpad lands
            if (SDL_Joystick *j = SDL_GameControllerGetJoystick(src->ctrl))
            {
                static Sint16 last[XUSER_MAX_COUNT][16];
                static int lines[XUSER_MAX_COUNT];
                const int slot = int(src - g_pads);
                const int na = SDL_JoystickNumAxes(j) < 16 ? SDL_JoystickNumAxes(j) : 16;
                for (int ax = 0; ax < na && lines[slot] < 300; ++ax)
                {
                    const Sint16 v = SDL_JoystickGetAxis(j, ax);
                    if (abs(v - last[slot][ax]) > 9000)
                    {
                        last[slot][ax] = v;
                        ++lines[slot];
                        fprintf(stderr, "T5Jool pad %d '%s' at %u ms: raw axis %d = %d\n", slot,
                                SDL_GameControllerName(src->ctrl) ? SDL_GameControllerName(src->ctrl) : "?", SDL_GetTicks(), ax, v);
                    }
                }
            }
            if (!g_padMapLoaded)
                LoadPadMap();
            (void)map;
            for (int out = 0; out < P_COUNT; ++out)
            {
                const int v = PhysValue(src->ctrl, g_padMap[out]);
                if (out == P_LT)
                    one.bLeftTrigger = static_cast<BYTE>(v);
                else if (out == P_RT)
                    one.bRightTrigger = static_cast<BYTE>(v);
                else if (v > 30)
                    one.wButtons |= kSlotXButton[out];
            }
            one.sThumbLX = Axis(src->ctrl, g_padSwap ? SDL_CONTROLLER_AXIS_RIGHTX : SDL_CONTROLLER_AXIS_LEFTX, false);
            one.sThumbLY = Axis(src->ctrl, g_padSwap ? SDL_CONTROLLER_AXIS_RIGHTY : SDL_CONTROLLER_AXIS_LEFTY, true);
            one.sThumbRX = Axis(src->ctrl, g_padSwap ? SDL_CONTROLLER_AXIS_LEFTX : SDL_CONTROLLER_AXIS_RIGHTX, false);
            one.sThumbRY = Axis(src->ctrl, g_padSwap ? SDL_CONTROLLER_AXIS_LEFTY : SDL_CONTROLLER_AXIS_RIGHTY, true);
            // controller vero in uso (pulsante o levetta oltre la zona morta): i comandi touch spariscono
            if (one.wButtons || one.bLeftTrigger > 40 || one.bRightTrigger > 40 || abs(one.sThumbLX) > 12000 || abs(one.sThumbLY) > 12000
                || abs(one.sThumbRX) > 12000 || abs(one.sThumbRY) > 12000)
                BO1Touch_PhysicalPadUsed();
            g.wButtons |= one.wButtons;
            if (one.bLeftTrigger > g.bLeftTrigger) g.bLeftTrigger = one.bLeftTrigger;
            if (one.bRightTrigger > g.bRightTrigger) g.bRightTrigger = one.bRightTrigger;
            if (abs(one.sThumbLX) + abs(one.sThumbLY) > abs(g.sThumbLX) + abs(g.sThumbLY)) { g.sThumbLX = one.sThumbLX; g.sThumbLY = one.sThumbLY; }
            if (abs(one.sThumbRX) + abs(one.sThumbRY) > abs(g.sThumbRX) + abs(g.sThumbRY)) { g.sThumbRX = one.sThumbRX; g.sThumbRY = one.sThumbRY; }
        }
        if (touchOn)
        {
            g.wButtons |= touch.wButtons;
            if (touch.bLeftTrigger > g.bLeftTrigger) g.bLeftTrigger = touch.bLeftTrigger;
            if (touch.bRightTrigger > g.bRightTrigger) g.bRightTrigger = touch.bRightTrigger;
            if (touch.sThumbLX || touch.sThumbLY)
            {
                g.sThumbLX = touch.sThumbLX;
                g.sThumbLY = touch.sThumbLY;
            }
        }
    }
    // T5Jool: L3 + R3 opens the mod menu; while it is open it takes the buttons
    if (user == 0)
        T5_ModMenu_Pad(&g);
    if (memcmp(&g, &p.last, sizeof(g)) != 0) { ++p.packet; p.last = g; }
    state->dwPacketNumber = p.packet;
    state->Gamepad = g;
    return ERROR_SUCCESS;
}

// T5Jool: per bo1_feel.cpp (vibrazione e giroscopio del controller)
SDL_GameController *BO1Pad_Controller0()
{
    return g_pads[0].ctrl;
}

namespace
{
// T5Jool: the launcher's settings arrive as +set bo1_*; the engine does not register them, so they can be
// plain string dvars
float DvarFloat(const char *name, float def)
{
    const dvar_s *d = Dvar_FindVar(name);
    if (!d)
        return def;
    switch (d->type)
    {
    case DVAR_TYPE_BOOL: return d->current.enabled ? 1.0f : 0.0f;
    case DVAR_TYPE_INT: return (float)d->current.integer;
    case DVAR_TYPE_FLOAT: return d->current.value;
    case DVAR_TYPE_STRING: return d->current.string ? (float)atof(d->current.string) : def;
    default: return def;
    }
}

#ifdef __ANDROID__
// the phone's or handheld's own vibration motor, for the touch controls (no pad to rumble)
SDL_Haptic *DeviceHaptic()
{
    static bool tried;
    static SDL_Haptic *h;
    if (!tried)
    {
        tried = true;
        if (SDL_InitSubSystem(SDL_INIT_HAPTIC) == 0 && SDL_NumHaptics() > 0)
        {
            h = SDL_HapticOpen(0);
            if (h && SDL_HapticRumbleInit(h) != 0)
            {
                SDL_HapticClose(h);
                h = nullptr;
            }
        }
        fprintf(stderr, "T5Jool: device vibration %s\n", h ? "available" : "not available");
    }
    return h;
}
#endif
} // namespace

DWORD XInputSetState(DWORD user, XINPUT_VIBRATION *vib)
{
    if (user >= XUSER_MAX_COUNT || !vib) return ERROR_DEVICE_NOT_CONNECTED;
    // T5Jool: launcher's Vibration on/off and strength
    const float strength = DvarFloat("bo1_rumble", 1.0f) > 0.0f ? DvarFloat("bo1_rumble_strength", 1.0f) : 0.0f;
    const Uint16 low = (Uint16)fminf(65535.0f, vib->wLeftMotorSpeed * strength);
    const Uint16 high = (Uint16)fminf(65535.0f, vib->wRightMotorSpeed * strength);
    std::lock_guard<std::mutex> l(g_padLock);
    Pad &p = g_pads[user];
#ifdef __ANDROID__
    // The device's own motor (only sent when it changes, or every 100 ms to keep it going)
    auto deviceRumble = [&]() {
        static float sent = -1.0f;
        static Uint32 sentAt;
        const float v = (low > high ? low : high) / 65535.0f;
        const Uint32 now = SDL_GetTicks();
        if ((fabsf(v - sent) > 0.03f || (v > 0.0f && now - sentAt > 100)) && g_enabled)
            if (SDL_Haptic *h = DeviceHaptic())
            {
                if (v > 0.02f)
                    SDL_HapticRumblePlay(h, v, 200);
                else
                    SDL_HapticRumbleStop(h);
                sent = v;
                sentAt = now;
            }
    };
#endif
    if (!p.ctrl)
    {
#ifdef __ANDROID__
        // no pad: the device vibrates
        XINPUT_GAMEPAD touch;
        if (user == 0 && BO1Touch_GetPad(&touch))
            deviceRumble();
#endif
        return user == 0 ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED;
    }
#ifdef __ANDROID__
    // 0.18: a handheld's built-in controls (AYN Odin, Retroid, Anbernic...) show up as a pad with no
    // motor of its own; the motor is the device's. Pads that cannot rumble vibrate the device instead.
    if (user == 0 && !SDL_GameControllerHasRumble(p.ctrl))
    {
        static bool logged;
        if (!logged)
        {
            logged = true;
            fprintf(stderr, "T5Jool: pad '%s' has no rumble, using the device's vibration\n", SDL_GameControllerName(p.ctrl));
        }
        deviceRumble();
        return ERROR_SUCCESS;
    }
#endif
    // Il motore aggiorna la vibrazione ogni frame: 200 ms bastano a coprire il frame successivo.
    SDL_GameControllerRumble(p.ctrl, low, high, g_enabled ? 200 : 0);
    return ERROR_SUCCESS;
}

DWORD XInputGetCapabilities(DWORD user, DWORD, XINPUT_CAPABILITIES *caps)
{
    if (user >= XUSER_MAX_COUNT || !caps) return ERROR_DEVICE_NOT_CONNECTED;
    std::lock_guard<std::mutex> l(g_padLock);
    RefreshPads();
    XINPUT_GAMEPAD touch;
    if (!g_pads[user].ctrl && !(user == 0 && BO1Touch_GetPad(&touch))) return ERROR_DEVICE_NOT_CONNECTED;
    memset(caps, 0, sizeof(*caps));
    caps->Type = XINPUT_DEVTYPE_GAMEPAD;
    caps->SubType = XINPUT_DEVSUBTYPE_GAMEPAD;
    caps->Gamepad.wButtons = 0xF3FF;
    caps->Gamepad.bLeftTrigger = caps->Gamepad.bRightTrigger = 255;
    caps->Vibration.wLeftMotorSpeed = caps->Vibration.wRightMotorSpeed = 65535;
    return ERROR_SUCCESS;
}

void XInputEnable(BOOL enable) { g_enabled = enable != 0; }

#endif // !_WIN32

// Motion aim (CL_NX_GyroAim, cl_input_mp.cpp): the pad's turn rates in degrees per second.
// Positive yaw turns left, positive pitch tilts the view up. False without a gyro.
extern "C" bool NX_GyroRate(unsigned userIndex, float *yawRate, float *pitchRate)
{
    *yawRate = *pitchRate = 0.0f;
    if (userIndex >= XUSER_MAX_COUNT)
        return false;
    std::lock_guard<std::mutex> l(g_padLock);
    SDL_GameController *c = g_pads[userIndex].ctrl;
    if (!c || !SDL_GameControllerHasSensor(c, SDL_SENSOR_GYRO))
    {
#ifdef __ANDROID__
        // T5Jool: no pad gyro: the device's own (handhelds, phones). Yaw is the turn around the real vertical
        // (from the accelerometer), pitch the turn around the screen's horizontal axis, so it works in any
        // orientation and with the device tilted.
        static SDL_Sensor *gyro, *accel;
        static bool tried;
        static float up[3] = { 0.0f, 1.0f, 0.0f };
        if (!tried)
        {
            tried = true;
            for (int i = 0; i < SDL_NumSensors(); ++i)
            {
                const SDL_SensorType t = SDL_SensorGetDeviceType(i);
                if (t == SDL_SENSOR_GYRO && !gyro)
                    gyro = SDL_SensorOpen(i);
                else if (t == SDL_SENSOR_ACCEL && !accel)
                    accel = SDL_SensorOpen(i);
            }
            fprintf(stderr, "T5Jool: device gyro %s\n", gyro ? "found" : "not found");
        }
        float g[3] = {}, a[3];
        if (userIndex != 0 || !gyro || SDL_SensorGetData(gyro, g, 3) != 0)
            return false;
        if (accel && SDL_SensorGetData(accel, a, 3) == 0)
        {
            const float len = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
            if (len > 1.0f)
                for (int i = 0; i < 3; ++i)
                    up[i] = up[i] * 0.9f + (a[i] / len) * 0.1f;
        }
        const float ulen = sqrtf(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
        float px = up[1], py = -up[0];
        const float plen = sqrtf(px * px + py * py);
        if (ulen < 0.1f || plen < 0.1f)
            return false;
        px /= plen;
        py /= plen;
        const float toDeg = 57.29578f;
        *yawRate = (g[0] * up[0] + g[1] * up[1] + g[2] * up[2]) / ulen * toDeg;
        *pitchRate = (g[0] * px + g[1] * py) * toDeg;
        return true;
#else
        return false;
#endif
    }
    if (!SDL_GameControllerIsSensorEnabled(c, SDL_SENSOR_GYRO))
        SDL_GameControllerSetSensorEnabled(c, SDL_SENSOR_GYRO, SDL_TRUE);
    float rate[3] = {};
    if (SDL_GameControllerGetSensorData(c, SDL_SENSOR_GYRO, rate, 3) != 0)
        return false;
    const float toDeg = 57.29578f;
    *pitchRate = rate[0] * toDeg;
    *yawRate = rate[1] * toDeg;
    return true;
}

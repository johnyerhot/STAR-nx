#include <chrono>
#include <cstdio>
// The raylib functions STAR's runtime calls, on libnx (Nintendo Switch homebrew). See switch/README.md.
//
// raylib has no Horizon port, and on the Switch STAR needs very little of it: PCSX2's GS presents straight to the
// default NWindow through Vulkan (NVK), so there is no raylib window to draw into. What is left is the gamepad (HID),
// one audio stream (audout), the clock and "is the program still meant to run" (appletMainLoop). The header is
// raylib 5.5's own (include/raylib.h, zlib licence): callers compile unchanged, and a raylib function the runtime
// starts to use and that is missing here shows up as a link error.

#include "raylib.h"
#include "rlgl.h"

#include <switch.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>

namespace
{
    constexpr int kScreenWidth = 1280;
    constexpr int kScreenHeight = 720;

    bool g_windowReady = false;
    std::atomic<bool> g_closeRequested{false};
    uint64_t g_tickStart = 0;
    double g_lastFrame = 0.0;
    double g_frameTime = 1.0 / 60.0;

    double secondsNow()
    {
        if (g_tickStart == 0)
            g_tickStart = armGetSystemTick();
        return static_cast<double>(armTicksToNs(armGetSystemTick() - g_tickStart)) / 1e9;
    }

    // --- Gamepad: the first player's controller (handheld or the first Joy-Con pair / Pro Controller) ---
    // One state for every reader (raylib's gamepad calls, GLFW's, the keys below), polled at most every 4 ms by
    // whichever thread asks first. Minus is a modifier the game never sees:
    //   tap Minus alone     = the game's Pause (STAR binds Pause, the PS2's Select, to the P key too: P is pressed)
    //   Minus held + L / R  = F5 / F9, the runtime's save state / load state keys
    // While Minus is held, L and R are hidden from the game as well. (The runtime's own Select = SaveLoad command never
    // fires: Back, the button it watches, is never reported.)
    Mutex g_padLock;
    PadState g_pad;
    bool g_padReady = false;
    uint64_t g_padPolledAt = 0;
    uint64_t g_rawBefore = 0;
    uint64_t g_buttonsNow = 0;    // what the game sees
    uint64_t g_buttonsBefore = 0; // (raylib's pressed / released)
    HidAnalogStickState g_sticks[2] = {};
    bool g_minusCombo = false;     // a combination was used while Minus is held: its release is no Pause
    uint64_t g_pauseUntil = 0;     // the P key is down until this tick
    bool g_pausePressed = false, g_saveStatePressed = false, g_loadStatePressed = false; // taken by IsKeyPressed
    std::atomic<int> g_benchWalk{0}; // star_switch.cpp's bench: 1 = the left stick forward 2 s, back 2 s; 2 = slowly back (half the stick); 3 = left 2 s, right 2 s; 4 = turn slowly right/left 3 s each, a step forward and back
    std::atomic<uint64_t> g_benchButtons{0}; // star_switch.cpp's bench: buttons held down (--press)

    void padPoll()
    {
        mutexLock(&g_padLock);
        const uint64_t now = armGetSystemTick();
        if (g_padReady && armTicksToNs(now - g_padPolledAt) < 4'000'000)
        {
            mutexUnlock(&g_padLock);
            return;
        }
        if (!g_padReady)
        {
            padConfigureInput(1, HidNpadStyleSet_NpadStandard);
            padInitializeDefault(&g_pad);
            g_padReady = true;
        }
        g_padPolledAt = now;
        padUpdate(&g_pad);
        const uint64_t raw = padGetButtons(&g_pad);
        const uint64_t down = raw & ~g_rawBefore;
        g_sticks[0] = padGetStickPos(&g_pad, 0);
        g_sticks[1] = padGetStickPos(&g_pad, 1);
        if (const int walk = g_benchWalk.load(std::memory_order_relaxed))
        {
            const int side = (armTicksToNs(now) / 2'000'000'000ull) % 2 ? -JOYSTICK_MAX : JOYSTICK_MAX;
            if (walk == 5 || walk == 6 || walk == 7)
            {
                // input lag (bench --lag): 2 s still, turn right 1 s, 2 s still, turn left 1 s; each change logged with
                // the steady clock the picture recorder stamps its pictures with (PS2X_PCSX2_RING list.txt "at");
                // 6 (--lag-right) / 7 (--lag-left) turn one way only: 2 s still, turn 1 s
                const uint64_t at = (armTicksToNs(now) / 1'000'000ull) % 6000u;
                int phase = at < 2000 ? 0 : at < 3000 ? 1 : at < 5000 ? 2 : 3;
                if (walk != 5)
                    phase = at % 3000 < 2000 ? 0 : walk == 6 ? 1 : 3;
                g_sticks[1] = phase == 1 ? HidAnalogStickState{JOYSTICK_MAX, 0} : phase == 3 ? HidAnalogStickState{-JOYSTICK_MAX, 0} : HidAnalogStickState{0, 0};
                static int lastPhase = -1;
                if (phase != lastPhase)
                {
                    lastPhase = phase;
                    std::printf("[lag] input %s at %lld ns\n", phase == 1 ? "right" : phase == 3 ? "left" : "still",
                                static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch()).count()));
                }
            }
            else if (walk == 4)
            {
                // 8 s, back where it started: turn right slowly 3 s, left 3 s, a step forward 1 s, back 1 s
                const uint64_t at = (armTicksToNs(now) / 1'000'000ull) % 8000u;
                g_sticks[0] = at >= 7000 ? HidAnalogStickState{0, -JOYSTICK_MAX} : at >= 6000 ? HidAnalogStickState{0, JOYSTICK_MAX} : HidAnalogStickState{0, 0};
                g_sticks[1] = at < 3000 ? HidAnalogStickState{JOYSTICK_MAX / 2, 0} : at < 6000 ? HidAnalogStickState{-JOYSTICK_MAX / 2, 0} : HidAnalogStickState{0, 0};
            }
            else
                g_sticks[0] = walk == 2   ? HidAnalogStickState{0, -JOYSTICK_MAX / 2}
                              : walk == 3 ? HidAnalogStickState{side, 0}
                                          : HidAnalogStickState{0, side};
        }
        uint64_t game = (raw | g_benchButtons.load(std::memory_order_relaxed)) & ~static_cast<uint64_t>(HidNpadButton_Minus);
        if (raw & HidNpadButton_Minus)
        {
            if (down & HidNpadButton_L)
                g_saveStatePressed = g_minusCombo = true;
            if (down & HidNpadButton_R)
                g_loadStatePressed = g_minusCombo = true;
            game &= ~static_cast<uint64_t>(HidNpadButton_L | HidNpadButton_R);
        }
        else if (g_rawBefore & HidNpadButton_Minus)
        {
            if (!g_minusCombo)
            {
                g_pausePressed = true;
                g_pauseUntil = now + armNsToTicks(120'000'000); // held long enough for the game's 30 Hz pad read
            }
            g_minusCombo = false;
        }
        g_rawBefore = raw;
        g_buttonsBefore = g_buttonsNow;
        g_buttonsNow = game;
        mutexUnlock(&g_padLock);
    }

    void padInitOnce() { padPoll(); }

    bool takeFlag(bool &flag)
    {
        padPoll();
        mutexLock(&g_padLock);
        const bool was = flag;
        flag = false;
        mutexUnlock(&g_padLock);
        return was;
    }

    // raylib names buttons by position. The Switch's face buttons sit where a PlayStation pad's do (B bottom, A right,
    // Y left, X top), so the PS2 layout comes out by position: B = Cross, A = Circle, Y = Square, X = Triangle.
    uint64_t switchMask(int button)
    {
        switch (button)
        {
        case GAMEPAD_BUTTON_LEFT_FACE_UP: return HidNpadButton_Up;
        case GAMEPAD_BUTTON_LEFT_FACE_RIGHT: return HidNpadButton_Right;
        case GAMEPAD_BUTTON_LEFT_FACE_DOWN: return HidNpadButton_Down;
        case GAMEPAD_BUTTON_LEFT_FACE_LEFT: return HidNpadButton_Left;
        case GAMEPAD_BUTTON_RIGHT_FACE_UP: return HidNpadButton_X;
        case GAMEPAD_BUTTON_RIGHT_FACE_RIGHT: return HidNpadButton_A;
        case GAMEPAD_BUTTON_RIGHT_FACE_DOWN: return HidNpadButton_B;
        case GAMEPAD_BUTTON_RIGHT_FACE_LEFT: return HidNpadButton_Y;
        case GAMEPAD_BUTTON_LEFT_TRIGGER_1: return HidNpadButton_L;
        case GAMEPAD_BUTTON_LEFT_TRIGGER_2: return HidNpadButton_ZL;
        case GAMEPAD_BUTTON_RIGHT_TRIGGER_1: return HidNpadButton_R;
        case GAMEPAD_BUTTON_RIGHT_TRIGGER_2: return HidNpadButton_ZR;
        case GAMEPAD_BUTTON_MIDDLE_LEFT: return HidNpadButton_Minus;
        case GAMEPAD_BUTTON_MIDDLE_RIGHT: return HidNpadButton_Plus;
        case GAMEPAD_BUTTON_LEFT_THUMB: return HidNpadButton_StickL;
        case GAMEPAD_BUTTON_RIGHT_THUMB: return HidNpadButton_StickR;
        default: return 0;
        }
    }

    // --- Audio: one callback stream on audout (48 kHz, 16-bit stereo, as ps2_audio.cpp opens it) ---
    constexpr int kAudioBuffers = 3;
    std::atomic<bool> g_audioReady{false};
    std::atomic<bool> g_audioRun{false};
    std::atomic<AudioCallback> g_audioCallback{nullptr};
    unsigned int g_audioFramesPerBuffer = 1024;
    Thread g_audioThread;
    AudioOutBuffer g_audioOut[kAudioBuffers];
    void *g_audioMemory[kAudioBuffers] = {};
    int g_dummyBuffer = 0; // AudioStream.buffer only has to be non-null for "loaded"

    void audioThreadMain(void *)
    {
        const size_t bytes = static_cast<size_t>(g_audioFramesPerBuffer) * 2u * sizeof(int16_t);
        for (int i = 0; i < kAudioBuffers; ++i)
        {
            std::memset(g_audioMemory[i], 0, g_audioOut[i].buffer_size);
            g_audioOut[i].data_size = bytes;
            audoutAppendAudioOutBuffer(&g_audioOut[i]);
        }
        while (g_audioRun.load(std::memory_order_acquire))
        {
            AudioOutBuffer *done = nullptr;
            u32 count = 0;
            if (R_FAILED(audoutWaitPlayFinish(&done, &count, UINT64_MAX)) || !done)
                continue;
            AudioCallback cb = g_audioCallback.load(std::memory_order_acquire);
            if (cb)
                cb(done->buffer, g_audioFramesPerBuffer);
            else
                std::memset(done->buffer, 0, bytes);
            done->data_size = bytes;
            audoutAppendAudioOutBuffer(done);
        }
    }
} // namespace

extern "C" {

// ---------------------------------------------------------------- remote test runs (switch/star_switch.cpp)
std::atomic<bool> g_fastExit{false};
void starSwitchFastExit(void) __attribute__((weak)); // switch/star_switch.cpp
void raylibNxRequestClose(bool fastExit)
{
    g_fastExit = fastExit;
    g_closeRequested = true;
}
void raylibNxBenchWalk(int walk) { g_benchWalk.store(walk); }
void raylibNxBenchCircle(bool down) { g_benchButtons.store(down ? static_cast<uint64_t>(HidNpadButton_A) : 0u); } // A = Circle

// ---------------------------------------------------------------- window
void starSwitchWindowUp(void) __attribute__((weak)); // switch/star_switch.cpp: the program is up

void InitWindow(int, int, const char *)
{
    secondsNow();
    padInitOnce();
    g_windowReady = true;
    if (starSwitchWindowUp)
        starSwitchWindowUp();
}
void CloseWindow(void) { g_windowReady = false; }
bool WindowShouldClose(void)
{
    if (g_closeRequested && g_fastExit && starSwitchFastExit)
    {
        CloseAudioDevice(); // (a libnx thread, not a pthread: starSwitchFastExit cannot stop it, and it would go on
                            // calling into this program after the loader has replaced it)
        starSwitchFastExit();
    } // (the main thread: a bench run ends here, straight back to the loader)
    if (!appletMainLoop())
        g_closeRequested = true;
    return g_closeRequested;
}
bool IsWindowReady(void) { return g_windowReady; }
bool IsWindowFullscreen(void) { return true; }
bool IsWindowHidden(void) { return false; }
bool IsWindowMinimized(void) { return false; }
bool IsWindowMaximized(void) { return false; }
bool IsWindowFocused(void) { return appletGetFocusState() == AppletFocusState_InFocus; }
bool IsWindowResized(void) { return false; }
bool IsWindowState(unsigned int flag) { return (flag & (FLAG_FULLSCREEN_MODE | FLAG_WINDOW_ALWAYS_RUN)) != 0; }
void SetWindowState(unsigned int) {}
void ClearWindowState(unsigned int) {}
void ToggleFullscreen(void) {}
void ToggleBorderlessWindowed(void) {}
void MaximizeWindow(void) {}
void MinimizeWindow(void) {}
void RestoreWindow(void) {}
void SetWindowTitle(const char *) {}
void SetWindowPosition(int, int) {}
void SetWindowMonitor(int) {}
void SetWindowMinSize(int, int) {}
void SetWindowSize(int, int) {}
void SetWindowFocused(void) {}
void *GetWindowHandle(void) { return nwindowGetDefault(); }

// The GLFW calls of the runtime's PCSX2 GS backend (gs_pcsx2_backend.cpp), which on the Switch runs its Linux code with
// stand-ins: the window is "X11" (the backend's X11 calls are no-ops there and its child window is the NWindow).
void glfwInitHint(int, int) {}
int glfwGetPlatform(void) { return 0x00060004; } // GLFW_PLATFORM_X11
void glfwGetFramebufferSize(void *, int *width, int *height)
{
    if (width)
        *width = kScreenWidth;
    if (height)
        *height = kScreenHeight;
}
unsigned long glfwGetX11Window(void *) { return 1ul; }
int GetScreenWidth(void) { return kScreenWidth; }
int GetScreenHeight(void) { return kScreenHeight; }
int GetRenderWidth(void) { return kScreenWidth; }
int GetRenderHeight(void) { return kScreenHeight; }
int GetMonitorCount(void) { return 1; }
int GetCurrentMonitor(void) { return 0; }
int GetMonitorWidth(int) { return kScreenWidth; }
int GetMonitorHeight(int) { return kScreenHeight; }
int GetMonitorRefreshRate(int) { return 60; }
Vector2 GetWindowPosition(void) { return Vector2{0.0f, 0.0f}; }
Vector2 GetWindowScaleDPI(void) { return Vector2{1.0f, 1.0f}; }
void SetConfigFlags(unsigned int) {}
void SetTraceLogLevel(int) {}
void TraceLog(int, const char *text, ...)
{
    va_list args;
    va_start(args, text);
    std::vfprintf(stderr, text, args);
    va_end(args);
    std::fputc('\n', stderr);
}
void EnableCursor(void) {}
void DisableCursor(void) {}
void ShowCursor(void) {}
void HideCursor(void) {}
bool IsCursorHidden(void) { return true; }
bool IsCursorOnScreen(void) { return false; }

// ---------------------------------------------------------------- frame and time
void SetTargetFPS(int) {}
void ClearBackground(Color) {}
void BeginDrawing(void) {}
void EndDrawing(void)
{
    const double now = secondsNow();
    g_frameTime = now - g_lastFrame;
    g_lastFrame = now;
    padPoll();
}
void SwapScreenBuffer(void) {}
void PollInputEvents(void) { padPoll(); }
double GetTime(void) { return secondsNow(); }
float GetFrameTime(void) { return static_cast<float>(g_frameTime); }
int GetFPS(void) { return g_frameTime > 0.0 ? static_cast<int>(1.0 / g_frameTime + 0.5) : 0; }
void WaitTime(double seconds)
{
    if (seconds > 0.0)
        svcSleepThread(static_cast<int64_t>(seconds * 1e9));
}

// ---------------------------------------------------------------- keyboard and mouse: none on the Switch
// The Minus combinations of padPoll as keys: P (STAR's Pause), F5 (save state), F9 (load state).
bool IsKeyPressed(int key)
{
    switch (key)
    {
    case KEY_P: return takeFlag(g_pausePressed);
    case KEY_F5: return takeFlag(g_saveStatePressed);
    case KEY_F9: return takeFlag(g_loadStatePressed);
    default: return false;
    }
}
bool IsKeyPressedRepeat(int) { return false; }
bool IsKeyDown(int key)
{
    if (key != KEY_P)
        return false;
    padPoll();
    return armGetSystemTick() < g_pauseUntil;
}
bool IsKeyReleased(int) { return false; }
bool IsKeyUp(int key) { return !IsKeyDown(key); }
int GetKeyPressed(void) { return 0; }
int GetCharPressed(void) { return 0; }
void SetExitKey(int) {}
bool IsMouseButtonPressed(int) { return false; }
bool IsMouseButtonDown(int) { return false; }
bool IsMouseButtonReleased(int) { return false; }
bool IsMouseButtonUp(int) { return true; }
int GetMouseX(void) { return 0; }
int GetMouseY(void) { return 0; }
Vector2 GetMousePosition(void) { return Vector2{0.0f, 0.0f}; }
Vector2 GetMouseDelta(void) { return Vector2{0.0f, 0.0f}; }
float GetMouseWheelMove(void) { return 0.0f; }
Vector2 GetMouseWheelMoveV(void) { return Vector2{0.0f, 0.0f}; }
void SetMousePosition(int, int) {}

// ---------------------------------------------------------------- gamepad
bool IsGamepadAvailable(int gamepad) { return gamepad == 0; }
const char *GetGamepadName(int gamepad) { return gamepad == 0 ? "Nintendo Switch controller" : ""; }
bool IsGamepadButtonPressed(int gamepad, int button)
{
    const uint64_t m = switchMask(button);
    return gamepad == 0 && m && (g_buttonsNow & m) && !(g_buttonsBefore & m);
}
bool IsGamepadButtonDown(int gamepad, int button)
{
    const uint64_t m = switchMask(button);
    return gamepad == 0 && m && (g_buttonsNow & m);
}
bool IsGamepadButtonReleased(int gamepad, int button)
{
    const uint64_t m = switchMask(button);
    return gamepad == 0 && m && !(g_buttonsNow & m) && (g_buttonsBefore & m);
}
bool IsGamepadButtonUp(int gamepad, int button) { return !IsGamepadButtonDown(gamepad, button); }
int GetGamepadButtonPressed(void) { return GAMEPAD_BUTTON_UNKNOWN; }
int GetGamepadAxisCount(int gamepad) { return gamepad == 0 ? 6 : 0; }
float GetGamepadAxisMovement(int gamepad, int axis)
{
    if (gamepad != 0)
        return 0.0f;
    constexpr float kScale = 1.0f / static_cast<float>(JOYSTICK_MAX);
    switch (axis)
    {
    case GAMEPAD_AXIS_LEFT_X: return g_sticks[0].x * kScale;
    case GAMEPAD_AXIS_LEFT_Y: return -g_sticks[0].y * kScale; // raylib: down is positive
    case GAMEPAD_AXIS_RIGHT_X: return g_sticks[1].x * kScale;
    case GAMEPAD_AXIS_RIGHT_Y: return -g_sticks[1].y * kScale;
    case GAMEPAD_AXIS_LEFT_TRIGGER: return (g_buttonsNow & HidNpadButton_ZL) ? 1.0f : -1.0f;
    case GAMEPAD_AXIS_RIGHT_TRIGGER: return (g_buttonsNow & HidNpadButton_ZR) ? 1.0f : -1.0f;
    default: return 0.0f;
    }
}
int SetGamepadMappings(const char *) { return 0; }
void SetGamepadVibration(int, float, float, float) {}

// ---------------------------------------------------------------- audio
void InitAudioDevice(void)
{
    if (g_audioReady.load())
        return;
    if (R_FAILED(audoutInitialize()) || R_FAILED(audoutStartAudioOut()))
    {
        std::fprintf(stderr, "[raylib-nx] audout could not start: no sound\n");
        return;
    }
    g_audioReady.store(true);
}
void CloseAudioDevice(void)
{
    if (!g_audioReady.exchange(false))
        return;
    if (g_audioRun.exchange(false))
    {
        threadWaitForExit(&g_audioThread);
        threadClose(&g_audioThread);
    }
    audoutStopAudioOut();
    audoutExit();
    for (void *&mem : g_audioMemory)
    {
        std::free(mem);
        mem = nullptr;
    }
}
bool IsAudioDeviceReady(void) { return g_audioReady.load(); }
void SetMasterVolume(float) {}
float GetMasterVolume(void) { return 1.0f; }
void SetAudioStreamBufferSizeDefault(int size)
{
    if (size > 0)
        g_audioFramesPerBuffer = static_cast<unsigned int>(std::max(size, 256));
}
AudioStream LoadAudioStream(unsigned int sampleRate, unsigned int sampleSize, unsigned int channels)
{
    AudioStream stream{};
    if (!g_audioReady.load() || sampleRate != 48000 || sampleSize != 16 || channels != 2)
    {
        std::fprintf(stderr, "[raylib-nx] only 48000 Hz 16-bit stereo is supported (asked %u/%u/%u)\n", sampleRate,
                     sampleSize, channels);
        return stream;
    }
    const size_t bytes = (static_cast<size_t>(g_audioFramesPerBuffer) * 4u + 0xFFFu) & ~size_t(0xFFF);
    for (int i = 0; i < kAudioBuffers; ++i)
    {
        if (!g_audioMemory[i])
            g_audioMemory[i] = memalign(0x1000, bytes);
        g_audioOut[i] = AudioOutBuffer{};
        g_audioOut[i].buffer = g_audioMemory[i];
        g_audioOut[i].buffer_size = bytes;
    }
    stream.buffer = reinterpret_cast<rAudioBuffer *>(&g_dummyBuffer);
    stream.sampleRate = sampleRate;
    stream.sampleSize = sampleSize;
    stream.channels = channels;
    return stream;
}
bool IsAudioStreamValid(AudioStream stream) { return stream.buffer != nullptr; }
void UnloadAudioStream(AudioStream stream)
{
    if (stream.buffer && g_audioRun.exchange(false))
    {
        threadWaitForExit(&g_audioThread);
        threadClose(&g_audioThread);
    }
}
void SetAudioStreamCallback(AudioStream stream, AudioCallback callback)
{
    if (stream.buffer)
        g_audioCallback.store(callback, std::memory_order_release);
}
void PlayAudioStream(AudioStream stream)
{
    if (!stream.buffer || g_audioRun.exchange(true))
        return;
    // Core 2, above the game's threads: a late buffer is a click, a late game frame is not heard.
    if (R_FAILED(threadCreate(&g_audioThread, audioThreadMain, nullptr, nullptr, 0x8000, 0x2B, 2)) ||
        R_FAILED(threadStart(&g_audioThread)))
    {
        g_audioRun.store(false);
        std::fprintf(stderr, "[raylib-nx] audio thread did not start\n");
    }
}
void PauseAudioStream(AudioStream) {}
void ResumeAudioStream(AudioStream) {}
void StopAudioStream(AudioStream) {}
bool IsAudioStreamPlaying(AudioStream stream) { return stream.buffer && g_audioRun.load(); }
bool IsAudioStreamProcessed(AudioStream) { return false; }
void UpdateAudioStream(AudioStream, const void *, int) {}
void SetAudioStreamVolume(AudioStream, float) {}

// ---------------------------------------------------------------- textures (the raylib GS path only; unused with PCSX2's GS)
Texture2D LoadTextureFromImage(Image) { return Texture2D{}; }
void UnloadTexture(Texture2D) {}
void UpdateTexture(Texture2D, const void *) {}
void SetTextureFilter(Texture2D, int) {}
void DrawTexturePro(Texture2D, Rectangle, Rectangle, Vector2, float, Color) {}
void DrawTexture(Texture2D, int, int, Color) {}
void DrawRectangle(int, int, int, int, Color) {}
void DrawText(const char *, int, int, int, Color) {}
int MeasureText(const char *, int) { return 0; }
void rlDrawRenderBatchActive(void) {}

// ---------------------------------------------------------------- sounds and images (the launcher's and screenshots'; none here)
Sound LoadSoundFromWave(Wave) { return Sound{}; }
Wave LoadWaveFromMemory(const char *, const unsigned char *, int) { return Wave{}; }
void UnloadWave(Wave) {}
void UnloadSound(Sound) {}
void StopSound(Sound) {}
bool IsSoundPlaying(Sound) { return false; }
void SetSoundVolume(Sound, float) {}
void SetSoundPitch(Sound, float) {}
Image GenImageColor(int, int, Color) { return Image{}; }
Image LoadImageFromScreen(void) { return Image{}; }
void UnloadImage(Image) {}
bool ExportImage(Image, const char *) { return false; }
Color Fade(Color color, float alpha)
{
    alpha = std::clamp(alpha, 0.0f, 1.0f);
    color.a = static_cast<unsigned char>(255.0f * alpha);
    return color;
}
Vector2 GetMonitorPosition(int) { return Vector2{0.0f, 0.0f}; }
void SetTraceLogCallback(TraceLogCallback) {}

// ---------------------------------------------------------------- GLFW gamepad (ps2_host_gamepads.cpp reads pads this way
// when there is no SDL3). GLFW's layout is positional, Xbox-named: A = bottom (Switch B), B = right (Switch A),
// X = left (Switch Y), Y = top (Switch X). The state is padPoll's (Minus never shows: Back stays up).
struct GlfwGamepadState
{
    unsigned char buttons[15];
    float axes[6];
};
int glfwJoystickIsGamepad(int jid) { return jid == 0 ? 1 : 0; }
const char *glfwGetGamepadName(int jid) { return jid == 0 ? "Nintendo Switch controller" : nullptr; }
int glfwGetGamepadState(int jid, GlfwGamepadState *state)
{
    if (jid != 0 || !state)
        return 0;
    padPoll();
    mutexLock(&g_padLock);
    const uint64_t b = g_buttonsNow;
    const HidAnalogStickState l = g_sticks[0];
    const HidAnalogStickState r = g_sticks[1];
    mutexUnlock(&g_padLock);
    static constexpr uint64_t kOrder[15] = {
        HidNpadButton_B, HidNpadButton_A, HidNpadButton_Y, HidNpadButton_X, HidNpadButton_L, HidNpadButton_R,
        0, HidNpadButton_Plus, 0, HidNpadButton_StickL, HidNpadButton_StickR,
        HidNpadButton_Up, HidNpadButton_Right, HidNpadButton_Down, HidNpadButton_Left};
    for (int i = 0; i < 15; ++i)
        state->buttons[i] = (kOrder[i] && (b & kOrder[i])) ? 1u : 0u;
    constexpr float kScale = 1.0f / static_cast<float>(JOYSTICK_MAX);
    state->axes[0] = l.x * kScale;
    state->axes[1] = -l.y * kScale;
    state->axes[2] = r.x * kScale;
    state->axes[3] = -r.y * kScale;
    state->axes[4] = (b & HidNpadButton_ZL) ? 1.0f : -1.0f;
    state->axes[5] = (b & HidNpadButton_ZR) ? 1.0f : -1.0f;
    return 1;
}

} // extern "C"

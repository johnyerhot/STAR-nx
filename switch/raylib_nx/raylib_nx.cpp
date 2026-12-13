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
    bool g_closeRequested = false;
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
    PadState g_pad;
    bool g_padReady = false;
    uint64_t g_buttonsNow = 0;
    uint64_t g_buttonsBefore = 0;
    HidAnalogStickState g_sticks[2] = {};

    void padInitOnce()
    {
        if (g_padReady)
            return;
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        padInitializeDefault(&g_pad);
        g_padReady = true;
    }

    void padPoll()
    {
        padInitOnce();
        padUpdate(&g_pad);
        g_buttonsBefore = g_buttonsNow;
        g_buttonsNow = padGetButtons(&g_pad);
        g_sticks[0] = padGetStickPos(&g_pad, 0);
        g_sticks[1] = padGetStickPos(&g_pad, 1);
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

// ---------------------------------------------------------------- window
void InitWindow(int, int, const char *)
{
    secondsNow();
    padInitOnce();
    g_windowReady = true;
}
void CloseWindow(void) { g_windowReady = false; }
bool WindowShouldClose(void)
{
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
bool IsKeyPressed(int) { return false; }
bool IsKeyPressedRepeat(int) { return false; }
bool IsKeyDown(int) { return false; }
bool IsKeyReleased(int) { return false; }
bool IsKeyUp(int) { return true; }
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
// X = left (Switch Y), Y = top (Switch X). Any thread may ask, so it has its own PadState under a lock.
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
    static Mutex lock;
    static PadState pad;
    static bool ready = false;
    mutexLock(&lock);
    if (!ready)
    {
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        padInitializeDefault(&pad);
        ready = true;
    }
    padUpdate(&pad);
    const uint64_t b = padGetButtons(&pad);
    const HidAnalogStickState l = padGetStickPos(&pad, 0);
    const HidAnalogStickState r = padGetStickPos(&pad, 1);
    mutexUnlock(&lock);
    static constexpr uint64_t kOrder[15] = {
        HidNpadButton_B, HidNpadButton_A, HidNpadButton_Y, HidNpadButton_X, HidNpadButton_L, HidNpadButton_R,
        HidNpadButton_Minus, HidNpadButton_Plus, 0, HidNpadButton_StickL, HidNpadButton_StickR,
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

#include "raylib.h"
#define RAYGUI_IMPLEMENTATION
#include "raygui.h"

#ifdef _WIN32
#define API __declspec(dllexport)
#else
#define API __attribute__((visibility("default")))
#endif

static Color rgb(int value) {
    return GetColor(((unsigned)value << 8) | 255u);
}

API int windowOpen(int width, int height, const char *title, int fps) {
    if (IsWindowReady() || width <= 0 || height <= 0) return 0;
    InitWindow(width, height, title);
    if (!IsWindowReady()) return 0;
    SetTargetFPS(fps);
    return 1;
}

API int windowShouldClose(void) { return WindowShouldClose(); }
API void windowClose(void) { if (IsWindowReady()) CloseWindow(); }
API double frameSeconds(void) { return GetFrameTime(); }
API void beginFrame(int color) { BeginDrawing(); ClearBackground(rgb(color)); }
API void endFrame(void) { EndDrawing(); }

API int keyDown(int key) { return IsKeyDown(key); }
API int keyPressed(int key) { return IsKeyPressed(key); }
API int mouseX(void) { return GetMouseX(); }
API int mouseY(void) { return GetMouseY(); }
API int mousePressed(int button) { return IsMouseButtonPressed(button); }
API int gamepadDown(int pad, int button) { return IsGamepadAvailable(pad) && IsGamepadButtonDown(pad, button); }

API void drawRect(int x, int y, int w, int h, int color) {
    DrawRectangle(x, y, w, h, rgb(color));
}
API void drawCircle(int x, int y, double radius, int color) {
    DrawCircle(x, y, (float)radius, rgb(color));
}
API void drawText(const char *text, int x, int y, int size, int color) {
    DrawText(text, x, y, size, rgb(color));
}
API void begin3D(double x, double y, double z, double tx, double ty, double tz) {
    Camera3D camera = {{(float)x,(float)y,(float)z}, {(float)tx,(float)ty,(float)tz},
                       {0,1,0}, 45, CAMERA_PERSPECTIVE};
    BeginMode3D(camera);
}
API void drawCube(double x, double y, double z, double size, int color) {
    float side = (float)size;
    DrawCube((Vector3){(float)x,(float)y,(float)z}, side, side, side, rgb(color));
}
API void end3D(void) { EndMode3D(); }

static Rectangle bounds(int x, int y, int w, int h) {
    return (Rectangle){(float)x,(float)y,(float)w,(float)h};
}
API int guiButton(int x, int y, int w, int h, const char *label) {
    return GuiButton(bounds(x,y,w,h), label);
}
API void guiPanel(int x, int y, int w, int h, const char *title) {
    GuiPanel(bounds(x,y,w,h), title);
}
API double guiSlider(int x, int y, int w, int h, double value, double low, double high) {
    float current = (float)value;
    if ((float)low >= (float)high) return value;
    GuiSlider(bounds(x,y,w,h), NULL, NULL, &current, (float)low, (float)high);
    return current;
}

static Sound sounds[32];

API int audioOpen(void) {
    if (!IsAudioDeviceReady()) InitAudioDevice();
    return IsAudioDeviceReady();
}
API void soundFree(int slot) {
    if (slot < 0 || slot >= 32 || !sounds[slot].stream.buffer) return;
    UnloadSound(sounds[slot]);
    sounds[slot] = (Sound){0};
}
API int soundLoad(int slot, const char *path) {
    if (slot < 0 || slot >= 32 || !IsAudioDeviceReady()) return 0;
    Sound sound = LoadSound(path);
    if (!IsSoundValid(sound)) return 0;
    soundFree(slot);
    sounds[slot] = sound;
    return 1;
}
API void soundPlay(int slot) {
    if (slot >= 0 && slot < 32 && sounds[slot].stream.buffer) PlaySound(sounds[slot]);
}
API void audioClose(void) {
    if (!IsAudioDeviceReady()) return;
    for (int i = 0; i < 32; ++i) soundFree(i);
    CloseAudioDevice();
}

// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// GL God Rays: the sun's rays through a misty forest, at 1280 x 720. rays.hpp describes the effect and holds all of it;
// scene.cpp draws the forest around it, made in code at start-up (forest.cpp, textures.cpp).
//
// The camera follows a path along a pond until a stick or trigger moves; then it flies freely (flight.hpp) until START.
// B turns the rays on and off, A inverts the look, X shows the rays' source, Y the times, BACK (or Escape) ends the title.

#include "camera.hpp"
#include "flight.hpp"
#include "scene.hpp"

#include <GL/gl.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vector>
#include <xodk.hpp>
#include <xodk/graphics/gl/frame_statistics.hpp>
#include <xodk/graphics/gl/text.hpp>

namespace {

namespace gl = xodk::graphics::gl;

constexpr float TEXT_SCALE = 2.0f;
constexpr float TEXT_MARGIN = 64.0f;
constexpr uint32_t OUTLINE_COLOR = 0xC0000000;

struct Controls {
    std::vector<SDL_Gamepad *> gamepads;
    god_rays::Flight flight;
    god_rays::RayOptions rays;
    bool running = true;
    bool raysOn = false;
    bool showTimes = false;
};

int Fail(const char *message)
{
    std::printf("gl_god_rays: %s: %s\n", message, SDL_GetError());
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "GL God Rays", message, nullptr);
    SDL_Quit();
    return 1;
}

// --- Input

void PressButton(Controls &controls, uint8_t button)
{
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH:
        controls.flight.invertLook = !controls.flight.invertLook;
        break;
    case SDL_GAMEPAD_BUTTON_EAST:
        controls.raysOn = !controls.raysOn;
        break;
    case SDL_GAMEPAD_BUTTON_WEST:
        controls.rays.showSource = !controls.rays.showSource;
        break;
    case SDL_GAMEPAD_BUTTON_NORTH:
        controls.showTimes = !controls.showTimes;
        break;
    case SDL_GAMEPAD_BUTTON_START:
        controls.flight.active = false;
        break;
    case SDL_GAMEPAD_BUTTON_BACK:
        controls.running = false;
        break;
    default:
        break;
    }
}

void ReadEvents(Controls &controls)
{
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_EVENT_QUIT || (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE)) {
            controls.running = false;
        } else if (event.type == SDL_EVENT_GAMEPAD_ADDED) {
            SDL_Gamepad *gamepad = SDL_OpenGamepad(event.gdevice.which);
            if (gamepad != nullptr)
                controls.gamepads.push_back(gamepad);
        } else if (event.type == SDL_EVENT_GAMEPAD_REMOVED) {
            SDL_Gamepad *gamepad = SDL_GetGamepadFromID(event.gdevice.which);
            std::erase(controls.gamepads, gamepad);
            SDL_CloseGamepad(gamepad);
        } else if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
            PressButton(controls, event.gbutton.button);
        }
    }
}

// Fades the rays in or out after B was pressed.
void FadeRays(Controls &controls, float elapsed)
{
    constexpr float FULL_STRENGTH = 0.75f;
    constexpr float FADE_SPEED = 0.65f;  // strength a second
    float change = (controls.raysOn ? FADE_SPEED : -FADE_SPEED) * elapsed;
    controls.rays.strength = std::clamp(controls.rays.strength + change, 0.0f, FULL_STRENGTH);
}

// --- Text

// Draws text that ends at the right margin.
void DrawRightAligned(gl::TextFont *font, const char *text, float y, uint32_t color)
{
    float x = static_cast<float>(god_rays::WIDTH) - TEXT_MARGIN - gl::MeasureString(text, TEXT_SCALE).width;
    gl::DrawString(font, x, y, text, {.scale = TEXT_SCALE, .color = color, .outlineColor = OUTLINE_COLOR});
}

void DrawStatus(gl::TextFont *font, const Controls &controls, const gl::FrameReport &report)
{
    DrawRightAligned(font, controls.raysOn ? "God Rays: ON" : "God Rays: OFF", 40.0f, controls.raysOn ? 0xFFFFE8B0 : 0xFFC0C0C0);
    if (report.frames == 0)
        return;
    char rate[16];
    std::snprintf(rate, sizeof(rate), "FPS: %.0f", static_cast<double>(report.framesPerSecond));
    DrawRightAligned(font, rate, 64.0f, 0xFFFFFFFF);
    if (controls.showTimes) {
        gl::PrintString(font, TEXT_MARGIN, 40.0f, {.scale = TEXT_SCALE, .outlineColor = OUTLINE_COLOR}, "CPU %.1f ms  GPU %.1f ms",
                        static_cast<double>(report.averageCpuMilliseconds), static_cast<double>(report.averageGpuMilliseconds));
    }
}

// --- The title

// Opens a 720p window. Its 16-bit colour, dithered by the GPU, halves what each pixel costs in memory traffic; the rays
// are gathered in 32 bits.
SDL_Window *OpenWindow()
{
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 5);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 6);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 5);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    return SDL_CreateWindow("GL God Rays", god_rays::WIDTH, god_rays::HEIGHT, SDL_WINDOW_OPENGL);
}

void RunFrames(SDL_Window *window, god_rays::Scene &scene, gl::TextFont *font)
{
    Controls controls;
    uint64_t start = SDL_GetTicks();
    float seconds = 0.0f;
    while (controls.running) {
        gl::BeginFrame(scene.statistics);
        ReadEvents(controls);
        float before = seconds;
        seconds = static_cast<float>(SDL_GetTicks() - start) / 1000.0f;
        float elapsed = std::min(seconds - before, 0.1f);
        god_rays::Camera path = god_rays::MakePathCamera(seconds);
        god_rays::UpdateFlight(controls.flight, controls.gamepads, path, elapsed);
        FadeRays(controls, elapsed);
        god_rays::DrawScene(scene, controls.flight.active ? god_rays::MakeFlightCamera(controls.flight) : path, controls.rays, seconds);
        DrawStatus(font, controls, gl::GetLastFrameReport(scene.statistics));
        gl::EndFrame(scene.statistics);
        SDL_GL_SwapWindow(window);
    }
}

}  // namespace

int main()
{
    if (!SDL_Init(SDL_INIT_VIDEO))
        return Fail("SDL did not start");
    SDL_Window *window = OpenWindow();
    SDL_GLContext context = window != nullptr ? SDL_GL_CreateContext(window) : nullptr;
    if (context == nullptr)
        return Fail("No 1280 x 720 window. Turn 720p on in the console's video settings.");
    SDL_GL_SetSwapInterval(1);
    gl::TextFont *font = gl::CreateTextFont();
    gl::FrameStatistics *statistics = gl::CreateFrameStatistics({.reportSeconds = 1.0f, .name = "gl_god_rays"});
    if (font == nullptr || statistics == nullptr)
        return Fail("Out of memory");
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    gl::DrawString(font, TEXT_MARGIN, 40.0f, "Loading", {.scale = TEXT_SCALE});
    SDL_GL_SwapWindow(window);
    SDL_InitSubSystem(SDL_INIT_GAMEPAD);

    god_rays::Scene scene;
    if (!god_rays::CreateScene(scene, statistics))
        return Fail("The scene could not be made. The debug output has the reason.");
    std::printf("gl_god_rays: ready\n");
    RunFrames(window, scene, font);

    gl::DestroyFrameStatistics(statistics);
    gl::DestroyTextFont(font);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}

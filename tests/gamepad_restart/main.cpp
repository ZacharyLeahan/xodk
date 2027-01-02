// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Controllers found again after the USB host was stopped (gamepad::Stop, usb::Stop, ui::Close), by the gamepad API, by
// SDL's joystick driver and by SDL's message box. A gamepad stays plugged in to port 1 for the whole test, and A is
// pressed every few seconds to close the message boxes. Each check prints "gamepad_restart: PASS ..." or
// "gamepad_restart: FAIL ..." to the debug output, then "gamepad_restart: done, N passed, M failed". It runs in xemu
// with tests/gamepad_restart/run_in_xemu.py.

#include <SDL3/SDL.h>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <thread>
#include <xodk.hpp>

namespace gamepad = xodk::input::gamepad;
namespace usb = xodk::input::usb;
namespace ui = xodk::ui;

namespace {

// More rounds than the XID driver has device records (xid::MAX_DEVICES), so that one lost at each stop shows.
constexpr int RESTART_ROUNDS = 6;
// The search for the pads takes at least 0.7 s; a quit and restart of SDL's gamepads with the host running skips it.
constexpr Uint64 NO_SEARCH_MILLISECONDS = 300;

int passed = 0;
int failed = 0;

void Check(bool good, const char *format, ...) __attribute__((format(printf, 2, 3)));

void Check(bool good, const char *format, ...)
{
    char line[200];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    if (good)
        passed++;
    else
        failed++;
    xodk::debug::output::Print("gamepad_restart: %s %s\n", good ? "PASS" : "FAIL", line);
}

// Starts SDL's gamepads, counts them and quits them again; the USB host stays as SDL leaves it.
int CountSDLGamepads(Uint64 *milliseconds)
{
    Uint64 start = SDL_GetTicks();
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD))
        return -1;
    *milliseconds = SDL_GetTicks() - start;
    int count = 0;
    SDL_free(SDL_GetGamepads(&count));
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    return count;
}

// The gamepad API, stopped and started again.
void TestGamepadRestart()
{
    for (int round = 0; round < RESTART_ROUNDS; round++) {
        gamepad::Start();
        int count = gamepad::CountControllers();
        Check(count == 1, "gamepad::Start number %d finds the controller (%d found)", round + 1, count);
        gamepad::Stop();
    }
}

// A menu first, then SDL: the order of issue #18.
void TestMenuThenSDL()
{
    bool opened = ui::Open();
    int count = gamepad::CountControllers();
    ui::Close();
    Check(opened && count == 1, "the menu finds the controller (%d found)", count);
    Uint64 milliseconds = 0;
    count = CountSDLGamepads(&milliseconds);
    Check(count == 1, "SDL finds it after ui::Close (%d found, %llu ms)", count, static_cast<unsigned long long>(milliseconds));
}

// SDL's gamepads quit and started again, with the USB host running and with it stopped in between.
void TestSDLRestart()
{
    Uint64 milliseconds = 0;
    int count = CountSDLGamepads(&milliseconds);
    Check(count == 1 && milliseconds < NO_SEARCH_MILLISECONDS, "SDL started again keeps it, without another search (%d found, %llu ms)", count,
          static_cast<unsigned long long>(milliseconds));
    usb::Stop();
    count = CountSDLGamepads(&milliseconds);
    Check(count == 1, "SDL started again after usb::Stop finds it (%d found, %llu ms)", count, static_cast<unsigned long long>(milliseconds));
}

// Shows a message box until A closes it.
bool CloseMessageBox(SDL_Window *window)
{
    static const SDL_MessageBoxButtonData buttons[] = {{SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "OK"}};
    SDL_MessageBoxData box = {SDL_MESSAGEBOX_INFORMATION, window, "Gamepad restart test", "Press A", 1, buttons, nullptr};
    int pressed = 0;
    return SDL_ShowMessageBox(&box, &pressed) && pressed == 1;
}

// SDL's message box reads the pads itself. A box that gets no pad never closes: the line before it says so in the log.
void TestMessageBox()
{
    SDL_InitSubSystem(SDL_INIT_VIDEO);
    SDL_Window *window = SDL_CreateWindow("gamepad_restart", 640, 480, 0);
    xodk::debug::output::Print("gamepad_restart: message box 1\n");
    Check(CloseMessageBox(window), "A closes a message box");
    usb::Stop();
    xodk::debug::output::Print("gamepad_restart: message box 2\n");
    Check(CloseMessageBox(window), "A closes a message box after usb::Stop");
    SDL_DestroyWindow(window);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

}  // namespace

int main()
{
    xodk::debug::output::Print("gamepad_restart: start\n");
    TestGamepadRestart();
    TestMenuThenSDL();
    TestSDLRestart();
    TestMessageBox();
    xodk::debug::output::Print("gamepad_restart: done, %d passed, %d failed\n", passed, failed);
    while (true)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}

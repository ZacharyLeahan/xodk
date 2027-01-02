// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// The free flight (flight.hpp).

#include "flight.hpp"

#include "forest.hpp"

#include <algorithm>
#include <cmath>

namespace god_rays {

using xodk::math::Vector3;

namespace {

// An axis from -1 to 1, 0 inside the dead zone, finer near the middle; of the controller that moves it the most.
float ReadAxis(const std::vector<SDL_Gamepad *> &gamepads, SDL_GamepadAxis axis)
{
    constexpr float DEAD_ZONE = 0.22f;
    float value = 0.0f;
    for (SDL_Gamepad *gamepad : gamepads) {
        float moved = static_cast<float>(SDL_GetGamepadAxis(gamepad, axis)) / 32767.0f;
        if (std::abs(moved) > std::abs(value))
            value = moved;
    }
    float beyond = std::clamp((std::abs(value) - DEAD_ZONE) / (1.0f - DEAD_ZONE), 0.0f, 1.0f);
    return std::copysign(beyond * beyond, value);
}

Vector3 GetFlightDirection(const Flight &flight)
{
    return Vector3{std::sin(flight.turn) * std::cos(flight.pitch), std::sin(flight.pitch), -std::cos(flight.turn) * std::cos(flight.pitch)};
}

// Takes over from the path's camera: same place, same direction, standing still.
void StartFlight(Flight &flight, const Camera &path)
{
    Vector3 ahead{-path.view.columns[0].z, -path.view.columns[1].z, -path.view.columns[2].z};
    flight.active = true;
    flight.eye = path.eye;
    flight.speed = Vector3{0.0f, 0.0f, 0.0f};
    flight.turn = std::atan2(ahead.x, -ahead.z);
    flight.pitch = std::asin(std::clamp(ahead.y, -1.0f, 1.0f));
    flight.turnSpeed = 0.0f;
    flight.pitchSpeed = 0.0f;
}

}  // namespace

void UpdateFlight(Flight &flight, const std::vector<SDL_Gamepad *> &gamepads, const Camera &path, float elapsed)
{
    constexpr float FLY_SPEED = 7.0f;   // metres a second
    constexpr float TURN_SPEED = 1.7f;  // radians a second
    Vector3 stick{ReadAxis(gamepads, SDL_GAMEPAD_AXIS_LEFTX),
                  ReadAxis(gamepads, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) - ReadAxis(gamepads, SDL_GAMEPAD_AXIS_LEFT_TRIGGER),
                  -ReadAxis(gamepads, SDL_GAMEPAD_AXIS_LEFTY)};
    float turn = ReadAxis(gamepads, SDL_GAMEPAD_AXIS_RIGHTX);
    float look = ReadAxis(gamepads, SDL_GAMEPAD_AXIS_RIGHTY) * (flight.invertLook ? 1.0f : -1.0f);
    if (!flight.active) {
        if (stick.x == 0.0f && stick.y == 0.0f && stick.z == 0.0f && turn == 0.0f && look == 0.0f)
            return;
        StartFlight(flight, path);
    }
    float soft = 1.0f - std::exp(-elapsed * 6.0f);
    flight.turnSpeed += (turn * TURN_SPEED - flight.turnSpeed) * soft * 1.5f;
    flight.pitchSpeed += (look * TURN_SPEED * 0.7f - flight.pitchSpeed) * soft * 1.5f;
    flight.turn += flight.turnSpeed * elapsed;
    flight.pitch = std::clamp(flight.pitch + flight.pitchSpeed * elapsed, -1.2f, 1.2f);
    Vector3 ahead = GetFlightDirection(flight);
    Vector3 right{std::cos(flight.turn), 0.0f, std::sin(flight.turn)};
    Vector3 wanted = (ahead * stick.z + right * stick.x + Vector3{0.0f, stick.y * 0.7f, 0.0f}) * FLY_SPEED;
    flight.speed = flight.speed + (wanted - flight.speed) * soft;
    Vector3 eye = flight.eye + flight.speed * elapsed;
    // Inside the forest, above the ground and the pond, below the crowns' tops.
    eye.x = std::clamp(eye.x, -28.0f, 28.0f);
    eye.z = std::clamp(eye.z, -62.0f, 26.0f);
    eye.y = std::clamp(eye.y, std::max(GetGroundHeight(eye.x, eye.z), 0.0f) + 0.5f, 15.0f);
    flight.eye = eye;
}

Camera MakeFlightCamera(const Flight &flight)
{
    Vector3 target = flight.eye + GetFlightDirection(flight);
    return Camera{flight.eye, xodk::math::MakeLookAt(flight.eye, target, Vector3{0.0f, 1.0f, 0.0f}), true};
}

}  // namespace god_rays

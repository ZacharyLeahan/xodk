// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2027 XODK contributors

// Render targets: a BGRA texture in a framebuffer object.

#pragma once

#include <GL/gl.h>

namespace god_rays {

struct Target {
    GLuint texture = 0;
    GLuint depth = 0;  // a depth-stencil renderbuffer, 0 without one
    GLuint framebuffer = 0;
    int width = 0;
    int height = 0;
};

// Makes a target in the current GL context; false when the framebuffer object is incomplete.
[[nodiscard]] bool CreateTarget(Target &target, int width, int height, bool withDepth);

// Draws into target from here on.
void BeginTarget(const Target &target);

// Draws into the window from here on.
void BeginWindow();

// Clears the colour, depth and stencil of what is drawn into.
void ClearTarget();

}  // namespace god_rays

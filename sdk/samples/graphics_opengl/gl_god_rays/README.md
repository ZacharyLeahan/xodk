gl_god_rays
===========

![screenshot](screenshot.png)

The sun's rays through a misty forest at 1280 x 720, a screen-space effect in register combiners:
- **Source:** the sky's glow with the trees dark in front of it, drawn into a 320 x 180 framebuffer object.
- **Rays:** three passes smear that picture away from the sun. Each reads its source four times in one pass (four texture
  units), at steps of 1/64, 1/16 and 1/4 of the rays' length: 64 samples a pixel.
- **Composite:** one blended pass adds the rays to the window and darkens its corners.

`rays.hpp` and `rays.cpp` hold the whole effect, independent of the scene. To use it in a title, call `BeginRaySource`, draw the
scene, then call `GatherRays` and `CompositeRays` with the sun's place on the screen.

The forest around it is made in code at start-up:
- **Haze:** a vertex program computes it by distance, height and direction to the sun.
- **Pond:** a mirrored picture of the forest, moved by ripples in a texture shader (`GL_OFFSET_TEXTURE_2D_NV`).
- **Pollen:** quads written each frame into a stream buffer (`glMapBufferRange`).
- **Speed:** 60 fps on a 1.6, 4 ms of CPU and 16 ms of GPU a frame. The rays and the pond's reflection are drawn on alternate
  frames, and the window is 16-bit, dithered by the GPU.

It needs an HD AV pack and 720p turned on in the dashboard's settings.

**Controls:** B turns the rays on and off (they start off). The left stick flies, the right stick looks, the triggers go down
and up; START returns to the camera's path. A inverts the look, X shows the rays' source, Y shows the CPU and GPU times,
BACK ends the title.

**Credit:** the god rays follow a sample by blueshogun96 (OG Cxbx Dev), from the XboxDev Discord server.

Written for XODK.

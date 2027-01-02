gl_particles
============

![screenshot](screenshot.png)

Particles as point sprites (ARB_point_sprite): a fountain of sparks that bounce and cool from white to red, over rising smoke.
- **One vertex a particle:** 16 bytes, a position and a 4-byte colour. `glMapBufferRange` maps a stream buffer and the CPU writes each frame's
  vertices straight into it, once and in order; `GL_POINTS` draws them from there, with no copy.
- **Sprites:** `GL_COORD_REPLACE` on unit 0 runs a soft dot texture across each point (the NV2A replaces units 0 and 3 only).
- **Size:** `glPointParameterfv(GL_POINT_DISTANCE_ATTENUATION)` shrinks points with distance, up to 63 pixels.
- **Blending:** sparks add their light, smoke blends; neither writes depth.
- **Text and statistics:** the counts and frame rate at the top left with `gl::PrintString`; `gl::BeginFrame` and `gl::EndFrame`
  send frame, CPU and GPU time, draws and memory to the debug output every two seconds.

**Controls:** BACK (or Escape) ends the title.

Written for XODK.

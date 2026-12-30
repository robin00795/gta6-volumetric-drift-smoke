// CPU renderer for the synthetic test scene: ground checker plane, a static wall-like box, the car as an oriented box, sky.
// Writes linear RGB into half floats plus a reverse-Z finite depth (D3D convention: 1 at near, 0 at far, sky = 0).
#pragma once
#include "fakehost.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace scene {
using fake::V3; using fake::dot; using fake::norm;
inline uint16_t f2h(float f) {
  uint32_t b; memcpy(&b, &f, 4); uint32_t s = (b >> 16) & 0x8000; int e = int((b >> 23) & 0xff) - 127 + 15; uint32_t m = b & 0x7fffff;
  if (e <= 0) return uint16_t(s);
  if (e >= 31) return uint16_t(s | 0x7bff);
  return uint16_t(s | (e << 10) | (m >> 13));
}
inline float h2f(uint16_t h) {
  uint32_t s = (h & 0x8000u) << 16, e = (h >> 10) & 31, m = h & 1023; uint32_t b;
  if (e == 0) { if (!m) b = s; else { float f = m / 1024.f / 16384.f; memcpy(&b, &f, 4); b |= s; } }
  else if (e == 31) b = s | 0x7f800000u | (m << 13);
  else b = s | ((e + 112) << 23) | (m << 13);
  float f; memcpy(&f, &b, 4); return f;
}
struct Box { V3 c; float yaw; V3 h; V3 col; };  // centre, yaw (rad, about z), half extents (local), colour
// Ray / oriented box (slab test in the box's local frame). Returns hit distance or -1.
inline float hit_box(const Box& b, V3 o, V3 d) {
  float cy = std::cos(b.yaw), sy = std::sin(b.yaw);
  auto loc = [&](V3 v) { return V3{v.x * cy + v.y * sy, -v.x * sy + v.y * cy, v.z}; };
  V3 lo = loc(o - b.c), ld = loc(d); float t0 = 0, t1 = 1e30f;
  const float* O = &lo.x; const float* D = &ld.x; const float* H = &b.h.x;
  for (int i = 0; i < 3; i++) {
    if (std::fabs(D[i]) < 1e-9f) { if (std::fabs(O[i]) > H[i]) return -1; continue; }
    float a = (-H[i] - O[i]) / D[i], c = (H[i] - O[i]) / D[i]; if (a > c) std::swap(a, c);
    t0 = std::max(t0, a); t1 = std::min(t1, c); if (t0 > t1) return -1;
  }
  return t0 > 0 ? t0 : -1;
}
struct Cam { V3 pos, fwd, right, up; float tanh, aspect; };
// Camera from game rot (radians, order 2: pitch x, roll y, yaw z), same basis as the mod (NOTES.md).
inline Cam make_cam(V3 pos, V3 rot, float fovDeg, float aspect) {
  float sx = std::sin(rot.x), cx = std::cos(rot.x), sy = std::sin(rot.y), cy = std::cos(rot.y), sz = std::sin(rot.z), cz = std::cos(rot.z);
  Cam c; c.pos = pos;
  c.right = {cz * cy - sz * sx * sy, sz * cy + cz * sx * sy, -cx * sy}; c.fwd = {-sz * cx, cz * cx, sx}; c.up = {cz * sy + sz * sx * cy, sz * sy - cz * sx * cy, cx * cy};
  c.tanh = std::tan(fovDeg * 3.14159265f / 360.f); c.aspect = aspect; return c;
}
// Render. `t` = time of the camera/world; fills colour (RGBA16F, w*h*4 halves) and depth (floats).
inline void render(double t, double camt, int w, int h, std::vector<uint16_t>& col, std::vector<float>& dep) {
  using namespace fake;
  Cam cam = make_cam(sim.camPos(camt), sim.camRot(camt), sim.fovDeg, float(w) / h);
  float n = sim.nearc, f = sim.farc, A = n / (n - f), B = -f * n / (n - f);  // inverted finite
  std::vector<Box> boxes;
  V3 cp = sim.carpos(t), cf = sim.fwd(t); boxes.push_back({cp + V3{0, 0, .1f}, std::atan2(-cf.x, cf.y), {.95f, 2.3f, .7f}, {.75f, .1f, .08f}});
  boxes.push_back({{3.4f, 29.6f, 1.2f}, .0f, {1.1f, 1.1f, 1.2f}, {.25f, .35f, .6f}});   // occluders, one per late capture
  boxes.push_back({{3.4f, 17.6f, 1.2f}, .0f, {1.1f, 1.1f, 1.2f}, {.25f, .35f, .6f}});
  boxes.push_back({{-9.f, 30.f, 1.0f}, .0f, {1.0f, 3.0f, 1.0f}, {.55f, .55f, .2f}});
  col.assign(size_t(w) * h * 4, 0); dep.assign(size_t(w) * h, 0.f);
#pragma omp parallel for schedule(static)
  for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
    float nx = (x + .5f) / w * 2 - 1, ny = 1 - (y + .5f) / h * 2;
    V3 d = norm(cam.fwd + cam.right * (nx * cam.tanh * cam.aspect) + cam.up * (ny * cam.tanh));
    float best = 1e30f; V3 rgb{.35f + .25f * std::max(0.f, d.z), .5f + .2f * std::max(0.f, d.z), .75f + .15f * std::max(0.f, d.z)}; bool hit = false;
    if (d.z < -1e-5f) { float tg = -cam.pos.z / d.z; if (tg > 0 && tg < 2500) {
      V3 p = cam.pos + d * tg; int cxi = int(std::floor(p.x / 2)), cyi = int(std::floor(p.y / 2)); float k = ((cxi + cyi) & 1) ? .32f : .22f;
      float fog = std::min(1.f, tg / 600.f); rgb = V3{k, k * 1.02f, k * .95f} * (1 - fog) + V3{.55f, .65f, .8f} * fog; best = tg; hit = true; } }
    for (auto& b : boxes) { float tb = hit_box(b, cam.pos, d); if (tb > 0 && tb < best) { best = tb; hit = true;
      V3 p = cam.pos + d * tb; float sh = .65f + .35f * std::fabs(norm(p - b.c).z); rgb = b.col * sh; } }
    size_t i = size_t(y) * w + x;
    if (hit) { float z = best * dot(d, cam.fwd); dep[i] = A + B / z; }
    col[i * 4] = f2h(rgb.x); col[i * 4 + 1] = f2h(rgb.y); col[i * 4 + 2] = f2h(rgb.z); col[i * 4 + 3] = f2h(1.f);
  }
}
}  // namespace scene

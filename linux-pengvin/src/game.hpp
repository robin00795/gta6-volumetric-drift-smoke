// Game side (script thread, from the tick): reads the car, its wheels, nearby cars and the camera through natives.
// Port of module.cpp's image_jeu; the natives' ABI (cells, 16-byte handles) is documented in NOTES.md.
#pragma once
#include "settings.hpp"
#include "pengvin_mod.h"
#include <array>
#include <mutex>
#include <string>
#include <unordered_map>

namespace fumee {
void logf(int level, const char* fmt, ...) __attribute__((format(printf, 2, 3)));  // implemented by the mod (host->log)

struct Hnd { uint64_t lo = 0, hi = 0; bool valid() const { return (lo | hi) != 0; } bool operator==(const Hnd& o) const { return lo == o.lo && hi == o.hi; } };
struct CamPacket { V pos, rot; float fov = 0, nearc = 0, farc = 0; bool valid = false; };  // rot: radians, order 2
struct Packet { Scene s; CamPacket cam; double t = 0; uint64_t n = 0; };
struct History { std::array<Packet, 16> a; uint64_t nb = 0; std::mutex m; };

struct Cells {
  uint64_t a[32]; uint32_t n = 0;
  Cells& u(uint64_t v) { if (n < 32) a[n++] = v; return *this; }
  Cells& i(int32_t v) { return u((uint32_t)v); }
  Cells& b(bool v) { return u(v ? 1 : 0); }
  Cells& f(float x) { uint32_t q; memcpy(&q, &x, 4); return u(q); }
  Cells& h(Hnd e) { u(e.lo); return u(e.hi); }
  Cells& v3(V p) { uint32_t x, y, z; memcpy(&x, &p.x, 4); memcpy(&y, &p.y, 4); memcpy(&z, &p.z, 4); u(uint64_t(x) | uint64_t(y) << 32); return u(z); }
  Cells& p(const void* q) { return u((uint64_t)(uintptr_t)q); }
};
struct Ret {
  uint64_t c[4]{};
  int32_t i32() const { return (int32_t)(uint32_t)c[0]; }
  bool b() const { return (uint32_t)c[0] != 0; }
  float f32() const { uint32_t q = (uint32_t)c[0]; float x; memcpy(&x, &q, 4); return x; }
  Hnd h() const { return {c[0], c[1]}; }
  V v3() const { uint32_t x = (uint32_t)c[0], y = (uint32_t)(c[0] >> 32), z = (uint32_t)c[1]; V r; memcpy(&r.x, &x, 4); memcpy(&r.y, &y, 4); memcpy(&r.z, &z, 4); return r; }
};

class Game {
 public:
  explicit Game(const pengvin_host_api_t* h) : h_(h) {}
  // One title frame. `working` = our renderer is up and has been seen drawing recently (decides the vanilla smoke).
  void tick(double dt, double now, const Settings& s, bool working, History& hist);
  void restore_vanilla();            // script thread only (natives)
  bool rotation_ok() const { return rot_ok_; }
  bool natives_failing() const { return fails_ >= 120; }
  uint32_t calls_failed() const { return fails_; }
 private:
  bool call(const char* name, const Cells& c, Ret& r);
  uint64_t hash(const char* n);
  bool mesure(Hnd e, Voiture& v, struct Gabarit& g);
  void lister(V p);
  void vanilla(bool enlever);
  void rotcheck(Hnd e);
  const pengvin_host_api_t* h_;
  std::unordered_map<std::string, uint64_t> names_; uint32_t fails_ = 0;
  Hnd ma_{}; bool ai_ = false; std::array<int, 4> os_{}; V avPrec_; float lacet_ = 0, air_ = 0; std::vector<Hnd> autour_;
  double t_liste_ = 0, t_van_ = -1e9; bool van_pose_ = false; Scene derniere_; bool a_derniere_ = false; bool rot_ok_ = true, rot_checked_ = false;
  bool cam_warned_ = false;
};
}  // namespace fumee

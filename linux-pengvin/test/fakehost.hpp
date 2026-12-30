// A stub PengVIn host: logs, natives scripted by a small car simulation, and the pre-upscale registration.
#pragma once
#include "pengvin_mod.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace fake {
struct V3 { float x = 0, y = 0, z = 0; };
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 norm(V3 a) { float l = std::sqrt(dot(a, a)); return a * (1 / l); }

// The scripted world. t in seconds. Car drives +y at 13 m/s while its body is yawed (slip), so the rear tyres smoke.
struct Sim {
  double lag = 0, t = 0; bool parked = false, fail_all = false, fail_after_ok = false; int calls = 0, fail_every = 0;
  float slip(double tt) const { return tt < .3 ? 0.f : float(std::min(1.0, (tt - .3) / .6)) * .75f; }  // radians of body yaw
  V3 carpos(double tt) const { return {0, float(13 * tt), .6f}; }
  V3 fwd(double tt) const { float th = slip(tt); return {-std::sin(th), std::cos(th), 0}; }
  V3 camPos(double tt) const { return carpos(tt) + V3{7.5f, -11.f, 2.2f - .6f}; }
  V3 camFwd(double tt) const { return norm(carpos(tt) + V3{0, 0, .2f} - camPos(tt)); }
  V3 camRot(double tt) const { V3 f = camFwd(tt); return {std::asin(f.z), 0, std::atan2(-f.x, f.y)}; }  // radians, order 2
  float fovDeg = 58, nearc = .15f, farc = 3000;
  V3 parkedPos() const { return {-5.5f, 22, .6f}; }
};
inline Sim sim;
inline std::vector<std::string> logs; inline std::vector<std::string> overrides;  // particle override calls
inline std::map<uint64_t, std::string> names; inline bool on_script = true;
inline pengvin_pre_upscale_hook_fn hook_fn = nullptr; inline uintptr_t hook_user = 0; inline bool hook_unregistered = false;
inline int n_error_logs = 0;

inline uint64_t fnv(const char* s) { uint64_t h = 1469598103934665603ull; for (; *s; s++) { h ^= (uint8_t)*s; h *= 1099511628211ull; } return h | 1; }
inline uint64_t resolve(pengvin_utf8_t n) {
  std::string s((const char*)n.data, n.len);
  if (sim.fail_all) return 0;
  static const char* known[] = {"ENTITY::GET_ENTITY_COORDS", "ENTITY::GET_ENTITY_FORWARD_VECTOR", "ENTITY::GET_ENTITY_SPEED_VECTOR", "ENTITY::GET_ENTITY_MODEL", "MISC::GET_MODEL_DIMENSIONS",
    "VEHICLE::IS_THIS_MODEL_A_BOAT", "VEHICLE::IS_THIS_MODEL_A_TRAIN", "VEHICLE::IS_VEHICLE_IN_BURNOUT", "VEHICLE::IS_VEHICLE_ON_ALL_WHEELS", "ENTITY::GET_ENTITY_BONE_INDEX_BY_NAME",
    "ENTITY::GET_WORLD_POSITION_OF_ENTITY_BONE", "ENTITY::DOES_ENTITY_EXIST", "PLAYER::PLAYER_PED_ID", "PED::IS_PED_IN_ANY_VEHICLE", "PED::GET_VEHICLE_PED_IS_USING", "ITEMSETS::CREATE_ITEMSET",
    "ENTITY::_GET_ENTITIES_NEAR_POINT", "ITEMSETS::GET_ITEMSET_SIZE", "ITEMSETS::GET_INDEXED_ITEM_IN_ITEMSET", "MISC::_GET_VEHICLE_FROM_INDEXED_ITEM", "ITEMSETS::DESTROY_ITEMSET",
    "GRAPHICS::RESET_PARTICLE_FX_OVERRIDE", "GRAPHICS::SET_PARTICLE_FX_OVERRIDE", "CAMERA::GET_FINAL_RENDERED_CAM_COORD", "CAMERA::GET_FINAL_RENDERED_CAM_ROT", "CAMERA::GET_FINAL_RENDERED_CAM_FOV",
    "CAMERA::GET_FINAL_RENDERED_CAM_NEAR_CLIP", "CAMERA::GET_FINAL_RENDERED_CAM_FAR_CLIP", "ENTITY::GET_ENTITY_ROTATION"};
  for (auto k : known) if (s == k) { uint64_t h = fnv(k); names[h] = k; return h; }
  return 0;
}
inline void putv(uint64_t* o, V3 v) { uint32_t x, y, z; memcpy(&x, &v.x, 4); memcpy(&y, &v.y, 4); memcpy(&z, &v.z, 4); o[0] = uint64_t(x) | uint64_t(y) << 32; o[1] = z; }
inline void putf(uint64_t* o, float f) { uint32_t b; memcpy(&b, &f, 4); o[0] = b; }
inline V3 getv(const uint64_t* a) { V3 r; uint32_t x = (uint32_t)a[0], y = (uint32_t)(a[0] >> 32), z = (uint32_t)a[1]; memcpy(&r.x, &x, 4); memcpy(&r.y, &y, 4); memcpy(&r.z, &z, 4); return r; }
inline V3 wheel(int i, double t) {  // bones 10..13: lf rf lr rr
  static const float lx[] = {-.85f, .85f, -.85f, .85f}, ly[] = {1.4f, 1.4f, -1.35f, -1.35f};
  V3 f = sim.fwd(t), r{f.y, -f.x, 0}; V3 p = sim.carpos(t); V3 w = p + r * lx[i] + f * ly[i]; w.z = .33f; return w;
}
inline bool invoke(uint64_t hash, const uint64_t* a, size_t n, uint64_t* out, size_t cap) {
  (void)n; (void)cap; sim.calls++;
  if (!on_script || sim.fail_all) return false;
  if (sim.fail_every && sim.calls % sim.fail_every == 0) return false;
  auto it = names.find(hash); if (it == names.end()) return false;
  const std::string& s = it->second; for (int i = 0; i < 4; i++) out[i] = 0;
  bool parked_e = a && a[0] == 0x3003; double t = sim.t;
  V3 p = parked_e ? sim.parkedPos() : sim.carpos(t), f = parked_e ? V3{0, 1, 0} : sim.fwd(t);
  if (s == "PLAYER::PLAYER_PED_ID") out[0] = 0x1001;
  else if (s == "PED::IS_PED_IN_ANY_VEHICLE") out[0] = 1;
  else if (s == "PED::GET_VEHICLE_PED_IS_USING") out[0] = 0x2002;
  else if (s == "ENTITY::DOES_ENTITY_EXIST") out[0] = 1;
  else if (s == "ENTITY::GET_ENTITY_COORDS") putv(out, p);
  else if (s == "ENTITY::GET_ENTITY_FORWARD_VECTOR") putv(out, f);
  else if (s == "ENTITY::GET_ENTITY_SPEED_VECTOR") putv(out, parked_e ? V3{} : V3{0, 13, 0});
  else if (s == "ENTITY::GET_ENTITY_ROTATION") putv(out, {0, 0, std::atan2(-f.x, f.y)});
  else if (s == "ENTITY::GET_ENTITY_MODEL") out[0] = 0x1234567890ull;
  else if (s == "MISC::GET_MODEL_DIMENSIONS") { float* lo = (float*)a[1]; float* hi = (float*)a[2]; lo[0] = -.95f; lo[1] = -2.3f; lo[2] = -.6f; hi[0] = .95f; hi[1] = 2.3f; hi[2] = .8f; }
  else if (s == "ENTITY::GET_ENTITY_BONE_INDEX_BY_NAME") {  // joaat of wheel_lf, wheel_rf, wheel_lr, wheel_rr
    auto jo = [](const char* q) { uint32_t h = 0; for (; *q; q++) { h += (uint32_t)*q; h += h << 10; h ^= h >> 6; } h += h << 3; h ^= h >> 11; h += h << 15; return h; };
    const char* nm[] = {"wheel_lf", "wheel_rf", "wheel_lr", "wheel_rr"}; out[0] = (uint32_t)-1; for (int i = 0; i < 4; i++) if ((uint32_t)a[2] == jo(nm[i])) out[0] = 10 + i; }
  else if (s == "ENTITY::GET_WORLD_POSITION_OF_ENTITY_BONE") putv(out, wheel(int(a[2]) - 10, t));
  else if (s == "VEHICLE::IS_VEHICLE_IN_BURNOUT" || s == "VEHICLE::IS_THIS_MODEL_A_BOAT" || s == "VEHICLE::IS_THIS_MODEL_A_TRAIN") out[0] = 0;
  else if (s == "VEHICLE::IS_VEHICLE_ON_ALL_WHEELS") out[0] = 1;
  else if (s == "ITEMSETS::CREATE_ITEMSET") out[0] = 77;
  else if (s == "ITEMSETS::GET_ITEMSET_SIZE") out[0] = sim.parked ? 1 : 0;
  else if (s == "ITEMSETS::GET_INDEXED_ITEM_IN_ITEMSET") out[0] = 5;
  else if (s == "MISC::_GET_VEHICLE_FROM_INDEXED_ITEM") out[0] = 0x3003;
  else if (s == "GRAPHICS::RESET_PARTICLE_FX_OVERRIDE") overrides.push_back("reset");
  else if (s == "GRAPHICS::SET_PARTICLE_FX_OVERRIDE") overrides.push_back("set");
  else if (s == "CAMERA::GET_FINAL_RENDERED_CAM_COORD") putv(out, sim.camPos(t - sim.lag));
  else if (s == "CAMERA::GET_FINAL_RENDERED_CAM_ROT") putv(out, sim.camRot(t - sim.lag));
  else if (s == "CAMERA::GET_FINAL_RENDERED_CAM_FOV") putf(out, sim.fovDeg);
  else if (s == "CAMERA::GET_FINAL_RENDERED_CAM_NEAR_CLIP") putf(out, sim.nearc);
  else if (s == "CAMERA::GET_FINAL_RENDERED_CAM_FAR_CLIP") putf(out, sim.farc);
  return true;
}
inline void host_log(uintptr_t, pengvin_log_level_t lv, pengvin_utf8_t m) {
  std::string s((const char*)m.data, m.len); if (lv == PENGVIN_LOG_ERROR) n_error_logs++;
  logs.push_back(std::string(lv == 0 ? "E " : lv == 1 ? "W " : "I ") + s);
}
inline uint64_t reg_hook(uintptr_t, pengvin_pre_upscale_hook_fn f, uintptr_t u) { hook_fn = f; hook_user = u; return 42; }
inline bool unreg_hook(uintptr_t, uint64_t h) { hook_unregistered = h == 42; hook_fn = nullptr; return true; }
inline bool is_script() { return on_script; }
inline void fill(pengvin_host_api_t& h, const char* moddir) {
  memset(&h, 0, sizeof h); h.abi_version = PENGVIN_MOD_ABI_VERSION; h.size = sizeof h;
  static std::string dir; dir = moddir; h.mod_dir = {(const uint8_t*)dir.data(), dir.size()}; h.mod_id = PENGVIN_UTF8_LIT("drift-smoke");
  h.log = host_log; h.natives.resolve = resolve; h.natives.invoke = invoke; h.natives.on_script_thread = is_script;
  h.world.register_pre_upscale = reg_hook; h.world.unregister_pre_upscale = unreg_hook;
}
}  // namespace fake

// Game side: direct port of image_jeu() and helpers from module.cpp (VISE) onto PengVIn's native cells.
#include "game.hpp"
#include <cstdarg>
#include <cstdio>

namespace fumee {
struct Gabarit { V lo{-.95f, -2.3f, -.6f}, hi{.95f, 2.3f, .8f}; bool roues = true; };
namespace {
uint32_t jo(const char* s) {  // case-insensitive JOAAT32 (vise_game.hpp:231-243)
  uint32_t h = 0; for (; *s; s++) { h += (uint32_t)std::tolower((unsigned char)*s); h += h << 10; h ^= h >> 6; }
  h += h << 3; h ^= h >> 11; h += h << 15; return h;
}
bool bon(V a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }
struct alignas(16) AVec3 { float x = 0, y = 0, z = 0, w = 0; };  // out-pointer buffer, 16-byte aligned (vise_game.hpp:337)
const char* VAN[] = {"wheel_burnout_hard", "wheel_burnout_hard_bike", "wheel_burnout_hard_open", "wheel_burnout_hard_open_lrg", "wheel_fric_generic_hard", "wheel_fric_generic_hard_dusty"};
}  // namespace

uint64_t Game::hash(const char* n) {
  auto i = names_.find(n); if (i != names_.end()) return i->second;
  uint64_t v = h_->natives.resolve(pengvin_utf8_t{(const uint8_t*)n, strlen(n)});
  if (!v) logf(PENGVIN_LOG_ERROR, "native not found in this title: %s", n);
  return names_[n] = v;
}
bool Game::call(const char* name, const Cells& c, Ret& r) {
  uint64_t hs = hash(name); if (!hs) { fails_++; return false; }
  uint64_t out[4] = {0, 0, 0, 0};
  if (!h_->natives.invoke(hs, c.a, c.n, out, 4)) { fails_++; return false; }
  fails_ = 0; for (int i = 0; i < 4; i++) r.c[i] = out[i]; return true;
}

bool Game::mesure(Hnd e, Voiture& v, Gabarit& g) {
  Ret rp, rf, rs, rm;
  if (!call("ENTITY::GET_ENTITY_COORDS", Cells().h(e).b(true), rp) || !call("ENTITY::GET_ENTITY_FORWARD_VECTOR", Cells().h(e), rf) ||
      !call("ENTITY::GET_ENTITY_SPEED_VECTOR", Cells().h(e).b(false), rs)) return false;
  V a = rp.v3(), b = rf.v3(), c = rs.v3();
  if (!bon(a) || !bon(b) || !bon(c) || len(c) > 150) return false;
  float l = std::sqrt(b.x * b.x + b.y * b.y); if (l < .25f) return false;
  v.avant = {b.x / l, b.y / l, 0}; v.droite = {v.avant.y, -v.avant.x, 0}; v.vitesse = c;
  uint64_t modele = call("ENTITY::GET_ENTITY_MODEL", Cells().h(e), rm) ? rm.c[0] : 0;
  static std::unordered_map<uint64_t, Gabarit> cache; auto it = cache.find(modele);
  if (it != cache.end()) g = it->second;
  else {
    Gabarit n; AVec3 lo, hi; Ret r0;
    if (call("MISC::GET_MODEL_DIMENSIONS", Cells().u(modele).p(&lo).p(&hi), r0)) {
      V x{lo.x, lo.y, lo.z}, y{hi.x, hi.y, hi.z};
      if (bon(x) && bon(y) && y.x - x.x > .4f && y.x - x.x < 5 && y.y - x.y > 1 && y.y - x.y < 20) { n.lo = x; n.hi = y; }
    }
    Ret rb, rt;
    if ((call("VEHICLE::IS_THIS_MODEL_A_BOAT", Cells().u(modele), rb) && rb.b()) || (call("VEHICLE::IS_THIS_MODEL_A_TRAIN", Cells().u(modele), rt) && rt.b())) n.roues = false;
    if (cache.size() > 400) cache.clear();
    g = cache[modele] = n;
  }
  v.demiLarg = std::clamp((g.hi.x - g.lo.x) * .5f * .86f, .3f, 1.6f); v.demiLong = std::clamp((g.hi.y - g.lo.y) * .5f * .95f, .6f, 6.f);
  v.demiHaut = std::clamp((g.hi.z - g.lo.z) * .5f * .72f, .35f, 1.5f);
  V m = (g.lo + g.hi) * .5f; v.centre = a + v.droite * m.x + v.avant * m.y + V{0, 0, m.z}; return true;
}

void Game::vanilla(bool enlever) {
  Ret r;
  for (auto n : VAN) {
    int32_t hh = (int32_t)jo(n); call("GRAPHICS::RESET_PARTICLE_FX_OVERRIDE", Cells().i(hh), r);
    if (enlever) call("GRAPHICS::SET_PARTICLE_FX_OVERRIDE", Cells().i(hh).i((int32_t)jo("fumee_drift_aucun_effet")), r);
  }
  if (enlever != van_pose_) logf(PENGVIN_LOG_INFO, enlever ? "vanilla tyre smoke hidden" : "vanilla tyre smoke restored");
  van_pose_ = enlever;
}
void Game::restore_vanilla() { if (van_pose_) vanilla(false); }

void Game::lister(V p) {
  autour_.clear(); Ret rs; if (!call("ITEMSETS::CREATE_ITEMSET", Cells().b(true), rs)) return; int32_t set = rs.i32();
  Ret r0; call("ENTITY::_GET_ENTITIES_NEAR_POINT", Cells().v3(p).f(55.f).i(set).i(2), r0);
  Ret rn; int n = call("ITEMSETS::GET_ITEMSET_SIZE", Cells().i(set), rn) ? std::min(rn.i32(), 40) : 0;
  for (int i = 0; i < n; i++) {
    Ret ri, rv; if (!call("ITEMSETS::GET_INDEXED_ITEM_IN_ITEMSET", Cells().i(i).i(set), ri)) continue;
    if (!call("MISC::_GET_VEHICLE_FROM_INDEXED_ITEM", Cells().i(ri.i32()), rv)) continue; Hnd e = rv.h();
    if (e.valid() && !(ai_ && e == ma_)) autour_.push_back(e);
  }
  Ret rd; call("ITEMSETS::DESTROY_ITEMSET", Cells().i(set), rd);
}

// The camera's rotation convention (order 2, radians, forward = (-sin z cos x, cos z cos x, sin x)) is checked once per car
// against ENTITY::GET_ENTITY_FORWARD_VECTOR with the same formula applied to ENTITY::GET_ENTITY_ROTATION(order 2).
void Game::rotcheck(Hnd e) {
  if (rot_checked_) return; Ret rr, rf;
  if (!hash("ENTITY::GET_ENTITY_ROTATION")) { rot_checked_ = true; logf(PENGVIN_LOG_WARN, "rotation convention unchecked: ENTITY::GET_ENTITY_ROTATION missing"); return; }
  if (!call("ENTITY::GET_ENTITY_ROTATION", Cells().h(e).i(2), rr) || !call("ENTITY::GET_ENTITY_FORWARD_VECTOR", Cells().h(e), rf)) return;
  V r = rr.v3(), f = rf.v3(); if (!bon(r) || !bon(f) || len(f) < .5f) return; rot_checked_ = true;
  V mine{-std::sin(r.z) * std::cos(r.x), std::cos(r.z) * std::cos(r.x), std::sin(r.x)};
  float d = dot(mine, f) / len(f);
  logf(d > .98f ? PENGVIN_LOG_INFO : PENGVIN_LOG_ERROR, "rotation convention check (order 2, radians): dot(forward(rot), forward_vector) = %.4f%s", d, d > .98f ? "" : " MISMATCH: smoke disabled");
  rot_ok_ = d > .98f;
}
}  // namespace fumee

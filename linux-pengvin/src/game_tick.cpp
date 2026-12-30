// Game::tick = module.cpp image_jeu(): reads the car, wheels, slip, nearby cars and the camera into a packet.
#include "game.hpp"

namespace fumee {
struct Gabarit { V lo{-.95f, -2.3f, -.6f}, hi{.95f, 2.3f, .8f}; bool roues = true; };
namespace {
uint32_t jo(const char* s) { uint32_t h = 0; for (; *s; s++) { h += (uint32_t)std::tolower((unsigned char)*s); h += h << 10; h ^= h >> 6; } h += h << 3; h ^= h >> 11; h += h << 15; return h; }
bool bon(V a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }
}  // namespace

void Game::tick(double dtd, double t, const Settings& c, bool working, History& hist) {
  float dt = float(dtd);
  // the vanilla smoke goes only while our renderer works; it comes back the moment it does not
  bool marche = c.Actif && working && !natives_failing() && rot_ok_;
  if ((marche && c.EnleverFumeeOrigine) != van_pose_ || (van_pose_ && t - t_van_ > 4)) { vanilla(marche && c.EnleverFumeeOrigine); t_van_ = t; }
  if (!c.Actif) return;
  Ret rp; Scene s; s.dt = dt; bool ok = false;
  if (call("PLAYER::PLAYER_PED_ID", Cells(), rp) && rp.h().valid()) {
    Hnd ped = rp.h(); Ret rd; bool dedans = call("PED::IS_PED_IN_ANY_VEHICLE", Cells().h(ped).b(false).b(false).b(false), rd) && rd.b();
    if (dedans) {
      Ret rv; Hnd v; if (call("PED::GET_VEHICLE_PED_IS_USING", Cells().h(ped).b(false), rv)) v = rv.h();
      if (v.valid() && !(ai_ && v == ma_)) {
        ma_ = v; ai_ = true; avPrec_ = {}; lacet_ = 0; rot_checked_ = false;
        const char* o[] = {"wheel_lf", "wheel_rf", "wheel_lr", "wheel_rr"};
        for (int i = 0; i < 4; i++) { Ret rb; os_[i] = call("ENTITY::GET_ENTITY_BONE_INDEX_BY_NAME", Cells().h(ma_).u(jo(o[i])), rb) ? rb.i32() : -1; }
        logf(PENGVIN_LOG_INFO, "car: wheel bones %d %d %d %d", os_[0], os_[1], os_[2], os_[3]);
      }
    }
    Gabarit g; Ret rx; if (ai_ && !(call("ENTITY::DOES_ENTITY_EXIST", Cells().h(ma_), rx) && rx.b())) ai_ = false;
    if (ai_ && mesure(ma_, s.moi, g) && g.roues) {
      ok = true; Voiture& m = s.moi; V base = m.centre - V{0, 0, (g.hi.z + g.lo.z) * .5f}; float bas = base.z + g.lo.z;
      static const float gx[] = {-1, 1, -1, 1}, gy[] = {1, 1, -1, -1}; bool reel = false;
      rotcheck(ma_);
      for (int i = 0; i < 4; i++) {
        int b = os_[i]; if (b < 0 && i % 2) b = os_[i - 1];
        Ret rw; bool w = b >= 0 && call("ENTITY::GET_WORLD_POSITION_OF_ENTITY_BONE", Cells().h(ma_).i(b), rw); V q{};
        if (w) q = rw.v3();
        if (w && bon(q) && len(q - m.centre) < 12) { s.roue[i] = q; reel |= i > 1; }
        else { s.roue[i] = base + m.droite * (gx[i] * (m.demiLarg - .08f)) + m.avant * ((gy[i] > 0 ? g.hi.y : g.lo.y) * .62f); s.roue[i].z = bas + .33f; }
      }
      s.sol = reel ? std::min(s.roue[2].z, s.roue[3].z) - .33f : bas; static const float ray = .33f;
      for (int i = 0; i < 4; i++) s.roue[i].z = std::max(s.roue[i].z - ray, s.sol - .1f) + .22f;
      if (dt > 0 && len(avPrec_) > .5f) lacet_ += (std::clamp(cross(avPrec_, m.avant).z / dt, -5.f, 5.f) - lacet_) * std::min(1.f, dt * 15);
      avPrec_ = m.avant;
      float vit = len(m.vitesse); Ret rb, rg; bool burn = call("VEHICLE::IS_VEHICLE_IN_BURNOUT", Cells().h(ma_), rb) && rb.b();
      bool sol = call("VEHICLE::IS_VEHICLE_ON_ALL_WHEELS", Cells().h(ma_), rg) ? rg.b() : true; air_ = sol ? 0 : air_ + dt;
      for (int i = 2; i < 4; i++) {
        V loc = m.vitesse + cross(V{0, 0, lacet_}, s.roue[i] - m.centre); float cote = std::abs(dot(loc, m.droite)), av = std::abs(dot(loc, m.avant));
        float d = vit < 3 ? 0 : std::clamp((cote - 1.3f) / std::max(1.8f, av * .24f), 0.f, 1.f); if (burn) d = std::max(d, vit < 4 ? 1.f : .7f);
        if (!dedans || air_ > .3f) d = 0; s.glisse[i] = d;
      }
      if (t > t_liste_) { t_liste_ = t + .4; lister(m.centre); }
      for (auto& e : autour_) { if (s.autres.size() >= 20) break; Voiture o; Gabarit h; if (mesure(e, o, h)) s.autres.push_back(o); }
      std::sort(s.autres.begin(), s.autres.end(), [&](const Voiture& a, const Voiture& b) { return len(a.centre - s.moi.centre) < len(b.centre - s.moi.centre); });
      if (s.autres.size() > 10) s.autres.resize(10);
    }
  }
  if (ok) { s.valide = true; derniere_ = s; a_derniere_ = true; }
  else if (a_derniere_) { s = derniere_; s.dt = dt; s.glisse = {}; s.moi.vitesse = {}; s.autres.clear(); }
  else return;
  Packet p; p.s = s; p.t = t;
  Ret rc, rr, rf, rn, rfar; CamPacket& k = p.cam;
  if (call("CAMERA::GET_FINAL_RENDERED_CAM_COORD", Cells(), rc) && call("CAMERA::GET_FINAL_RENDERED_CAM_ROT", Cells().i(2), rr) && call("CAMERA::GET_FINAL_RENDERED_CAM_FOV", Cells(), rf) &&
      call("CAMERA::GET_FINAL_RENDERED_CAM_NEAR_CLIP", Cells(), rn) && call("CAMERA::GET_FINAL_RENDERED_CAM_FAR_CLIP", Cells(), rfar)) {
    k.pos = rc.v3(); k.rot = rr.v3(); k.fov = rf.f32(); k.nearc = rn.f32(); k.farc = rfar.f32();
    k.valid = bon(k.pos) && bon(k.rot) && std::isfinite(k.fov) && std::isfinite(k.nearc) && std::isfinite(k.farc) && k.fov >= 1 && k.fov <= 130;
  }
  if (!k.valid && !cam_warned_) { cam_warned_ = true; logf(PENGVIN_LOG_WARN, "camera natives gave no usable camera (fov %.2f near %.3f far %.1f): no smoke until they do", k.fov, k.nearc, k.farc); }
  std::lock_guard<std::mutex> g(hist.m); p.n = ++hist.nb; hist.a[hist.nb % 16] = std::move(p);
}
}  // namespace fumee

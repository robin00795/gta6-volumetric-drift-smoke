// Moteur, part 2: the CPU side of a frame (prepare = port of Moteur::prepare, unchanged logic).
#include "engine.hpp"

namespace fumee {
bool Moteur::prepare(const Scene& s, const Camera& cam, uint32_t W, uint32_t H_, bool need_copy) {
  if (!ok_) return false;
  sweep();
  float dt = std::clamp(s.dt, 0.f, .05f); temps_ += dt; bool emet = false; std::array<float, 4> em{};
  for (int k = 2; k < 4; k++) {
    float g = s.valide ? std::clamp(s.glisse[k], 0.f, 1.f) : 0;
    if (g > .02f) chaleur_[k] = std::min(1.f, chaleur_[k] + dt * (.45f + .55f * g) / std::clamp(opt.chauffe, .2f, 5.f));
    else chaleur_[k] = std::max(0.f, chaleur_[k] - dt * .8f);
    float q = std::clamp((chaleur_[k] - .05f) / .95f, 0.f, 1.f); q = q * q * (3 - 2 * q);
    float vise = g > .02f ? g * std::pow(q, opt.courbe) : 0;
    lisse_[k] += (vise - lisse_[k]) * (1 - std::exp(-dt / std::max(.02f, vise > lisse_[k] ? opt.montee : opt.montee * .6f)));
    if (lisse_[k] < .004f && vise <= 0) lisse_[k] = 0;
    em[k] = lisse_[k]; emet |= em[k] > .01f || g > .1f;
  }
  if (emet) { if (temps_ - dernier_ > opt.veille) { reset_ = true; piste_.clear(); } dernier_ = temps_; }
  if (temps_ - dernier_ > opt.veille) { reset_ = true; return false; }  // no smoke alive: no GPU work at all
  uint32_t nlw = std::max(64u, uint32_t(W * opt.resolution)), nlh = std::max(64u, uint32_t(H_ * opt.resolution));
  if (!t_[LOW].img || nlw != lw_ || nlh != lh_) {
    lw_ = nlw; lh_ = nlh;
    if (!tex(LOW, VK_FORMAT_R16G16B16A16_SFLOAT, lw_, lh_, 0) || !tex(LOWZ, VK_FORMAT_R32_SFLOAT, lw_, lh_, 0)) return false;
  }
  if (need_copy && (!t_[COPIE].img || fw_ != W || fh_ != H_)) { if (!tex(COPIE, VK_FORMAT_R16G16B16A16_SFLOAT, W, H_, 0)) return false; }
  fw_ = W; fh_ = H_;
  const Voiture& m = s.moi;
  V no{snap(m.centre.x - 8, .125f), snap(m.centre.y - 8, .125f), snap(s.sol - .5f, .125f)}; if ((!s.valide || s.dt <= 0) && !reset_) no = vo_;
  V nt{snap(m.centre.x - 80, .5f), snap(m.centre.y - 80, .5f), snap(s.sol - 1.5f, .5f)}; if ((!s.valide || s.dt <= 0) && !reset_) nt = to_;
  if (!reset_ && len(no - vo_) > 12) reset_ = true;  // teleport
  if (reset_) { piste_.clear(); precOk_ = false; }
  c_.VolPrev = reset_ ? no : vo_; vo_ = c_.VolO = no; c_.TrailPrev = reset_ ? nt : to_; to_ = c_.TrailO = nt;
  if (emet && (piste_.empty() || temps_ - piste_.back().t > .2)) piste_.push_back({m.centre, temps_});
  while (!piste_.empty() && temps_ - piste_.front().t > opt.veille) piste_.erase(piste_.begin());
  V lo{m.centre.x - 8, m.centre.y - 8, to_.z}, hi{m.centre.x + 8, m.centre.y + 8, to_.z + 10};
  for (auto& p : piste_) { lo.x = std::min(lo.x, p.p.x - 12); lo.y = std::min(lo.y, p.p.y - 12); hi.x = std::max(hi.x, p.p.x + 12); hi.y = std::max(hi.y, p.p.y + 12); }
  c_.BMin = {std::max(lo.x, to_.x + .5f), std::max(lo.y, to_.y + .5f), lo.z}; c_.BMax = {std::min(hi.x, to_.x + 159.5f), std::min(hi.y, to_.y + 159.5f), hi.z};
  c_.P[1] = F4(m.centre, s.sol); c_.P[2] = F4(m.droite, m.demiLarg); c_.P[3] = F4(m.avant, m.demiLong); c_.P[4] = F4(m.vitesse, m.demiHaut);
  c_.P[5] = F4(cam.pos); c_.P[6] = F4(cam.droite, .5f * cam.px); c_.P[7] = F4(cam.haut, .5f * cam.py); c_.P[8] = F4(cam.avant); c_.DepthA = cam.a; c_.DepthB = cam.b;
  for (int k = 0; k < 4; k++) { c_.P[10 + k] = F4(s.roue[k], em[k]); c_.PrevWheel[k] = F4(rouePrec_[k]); rouePrec_[k] = s.roue[k]; }
  c_.WheelAct = F4(0, 0, s.glisse[2], s.glisse[3]); c_.PrevValid = precOk_ ? 1.f : 0.f; precOk_ = s.valide;
  c_.SimDelta = std::max(dt, .001f); c_.SimYaw = reset_ || dt <= 0 ? 0 : std::clamp(cross(avantPrec_, m.avant).z / dt, -4.f, 4.f); avantPrec_ = m.avant;
  c_.Time = float(std::fmod(temps_, 4000.)); c_.AmbK = 1 - std::exp(-dt * 3); c_.Reset = reset_ ? 1.f : 0.f; uint32_t n = 0;
  std::vector<const Voiture*> pr; for (auto& a : s.autres) pr.push_back(&a);
  std::sort(pr.begin(), pr.end(), [&](auto x, auto y) { return len(x->centre - m.centre) < len(y->centre - m.centre); });
  for (auto pa : pr) {
    const Voiture& a = *pa; if (n >= 6) break;
    if (a.centre.x < lo.x - 6 || a.centre.x > hi.x + 6 || a.centre.y < lo.y - 6 || a.centre.y > hi.y + 6) continue;
    c_.Traffic[n * 4] = F4(a.centre, a.demiLarg); c_.Traffic[n * 4 + 1] = F4(a.droite, a.demiLong); c_.Traffic[n * 4 + 2] = F4(a.avant, a.demiHaut); c_.Traffic[n * 4 + 3] = F4(a.vitesse, 1); n++;
  }
  c_.TrafficCount = float(n); c_.LowW = float(lw_); c_.LowH = float(lh_); c_.FullW = float(W); c_.FullH = float(H_); c_.Debug = opt.debug ? 1.f : 0.f;
  float il = 1 / std::max(.01f, len(opt.lumiere)); c_.LightDir = opt.lumiere * il;
  c_.SurfaceSoftness = opt.douceur; c_.R = reg; c_.Tint = opt.couleur; c_.TintSuivi = opt.teinte; c_.BurnJet = opt.jet; c_.AmbGain = opt.gain; c_.Young = opt.naissante;
  { float lx = 0; for (int k = 2; k < 4; k++) lx = std::max(lx, std::abs(dot(s.roue[k] - m.centre, m.droite)));
    c_.Caisse = F4(std::clamp(lx + .15f, m.demiLarg * .85f, m.demiLarg * 1.16f), m.demiLong / .95f, std::clamp(opt.caisse, 0.f, 1.f), 0); }  // tyres sit flush with the body
  { float vi = dot(m.vitesse, m.avant), se = vi < -.5f ? -1.f : 1.f;
    phase_ = std::fmod(phase_ + dt * (7.f + std::min(std::abs(vi) * .35f, 6.f)), 6.2831853f); c_.Roule = {se, 0, opt.roulement, phase_}; }
  c_.Image = float(image_++ % 64);
  advance_ = s.dt > 0;
  return true;
}
}  // namespace fumee

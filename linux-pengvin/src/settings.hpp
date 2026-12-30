// drift-smoke.ini: same names and defaults as the Windows mod's fumee_drift.ini, plus the keys PengVIn needs
// (the frame gives no formats, no camera, no depth convention: see NOTES.md). Hot reloaded by the tick every second.
#pragma once
#include "engine.hpp"
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <unordered_map>
#include <sys/stat.h>

namespace fumee {
struct Settings {
  bool Actif = true, EnleverFumeeOrigine = true, ApresDLSS = false /* ignored: the hook is pre-upscale only */;
  Reglages r; Options o; uint32_t iter = 24;
  // PengVIn-only keys
  int CameraDelay = 1;                 // packets back from the newest one when a frame is drawn
  int ColourFormat = -1, DepthFormat = -1;  // -1 auto (memory-size heuristic); else a ColourFmt / DepthFmt value
  bool ColourStorage = false;          // write the host's colour image directly (needs STORAGE usage; unknown to a mod)
  bool DepthInverted = true, DepthInfinite = false;
  float NearOverride = 0, FarOverride = 0, FovOverride = 0;  // 0 = from the CAMERA natives
};

inline bool read_ini(const std::string& path, Settings& out, time_t* stamp = nullptr, std::string* why = nullptr) {
  struct stat st{};
  if (stat(path.c_str(), &st) != 0) { if (why) *why = "no settings file: defaults"; return false; }
  if (stamp) { if (*stamp == st.st_mtime) return false; *stamp = st.st_mtime; }
  std::ifstream f(path); std::unordered_map<std::string, std::string> raw; std::string l;
  while (std::getline(f, l)) {
    auto c = l.find_first_of(";#"); if (c != l.npos) l.resize(c);
    auto q = l.find('='); if (q == l.npos) continue;
    std::string k = l.substr(0, q), v = l.substr(q + 1);
    auto trim = [](std::string& s) { size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n"); s = a == s.npos ? "" : s.substr(a, b - a + 1); };
    trim(k); trim(v); if (!k.empty()) raw[k] = v;
  }
  Settings n;
  auto num = [&](const char* k, float& d, float lo, float hi) {
    auto i = raw.find(k); if (i == raw.end()) return; char* e; float x = std::strtof(i->second.c_str(), &e);
    if (e != i->second.c_str() && std::isfinite(x)) d = std::clamp(x, lo, hi); };
  auto bol = [&](const char* k, bool& d) { auto i = raw.find(k); if (i == raw.end()) return; char* e; float x = std::strtof(i->second.c_str(), &e); if (e != i->second.c_str()) d = x > .5f; };
  bol("Actif", n.Actif); bol("EnleverFumeeOrigine", n.EnleverFumeeOrigine); bol("ApresDLSS", n.ApresDLSS); bol("Debug", n.o.debug);
  num("Resolution", n.o.resolution, .33f, 1); num("Chauffe", n.o.chauffe, .2f, 5); num("Jet", n.o.jet, 0, 15); num("Montee", n.o.montee, .02f, 3);
  num("Roulement", n.o.roulement, 0, 3); num("Carrosserie", n.o.caisse, 0, 1); num("Naissante", n.o.naissante, 0, .3f);
  num("Lumiere", n.o.gain, 1, 30); num("SuiviCouleur", n.o.teinte, 0, 1);
#define G(x, lo, hi) num(#x, n.r.x, lo, hi)
  G(EmissionRate, 0, 4); G(SourceWidth, .5f, 1.8f); G(SourceLength, .5f, 2); G(MaturationSeconds, .1f, 1); G(MovingEmission, .1f, 2); G(SourcePulse, 0, .6f);
  G(WheelSwirl, 0, 3); G(WheelRadius, .2f, .9f); G(WheelSwirlWidth, .12f, .8f); G(WheelWake, 0, 3); G(Buoyancy, 0, 3); G(HeatLifetime, .5f, 6);
  G(UpperStart, 0, 3); G(UpperTransition, .5f, 4); G(UpperLift, 0, 2); G(LowerTurbulence, 0, 3); G(UpperTurbulence, 0, 4); G(TurbulenceScale, .4f, 3);
  G(MotionSpeed, 0, 3); G(Vorticity, 0, 3); G(LowerHalfLife, .3f, 20); G(UpperHalfLife, .3f, 20); G(AirDrag, .3f, 3); G(WindX, -5, 5); G(WindY, -5, 5);
  G(TrafficStrength, 0, 2); G(SmokeOpacity, .1f, 4); G(SmokeBrightness, .1f, 4); G(ShadowStrength, 0, 3); G(BillowContrast, .25f, 3);
  G(UpperErosion, 0, .4f); G(DetailScale, .4f, 2); G(DetailStrength, 0, 1.5f); G(FarStepScale, .6f, 2); G(RenderDistance, 25, 120); G(FineRaySteps, 32, 192);
#undef G
  float cd = float(n.CameraDelay); num("CameraDelay", cd, 0, 8); n.CameraDelay = int(cd);
  bol("ColourStorage", n.ColourStorage); bol("DepthInverted", n.DepthInverted); bol("DepthInfinite", n.DepthInfinite);
  num("NearOverride", n.NearOverride, 0, 1000); num("FarOverride", n.FarOverride, 0, 1e7f); num("FovOverride", n.FovOverride, 0, 130);
  auto lower = [&](const char* k) { auto i = raw.find(k); std::string v = i == raw.end() ? "auto" : i->second; for (auto& ch : v) ch = (char)std::tolower((unsigned char)ch); return v; };
  std::string cf = lower("ColourFormat"), df = lower("DepthFormat");
  n.ColourFormat = cf == "rgba16f" ? (int)ColourFmt::Rgba16f : cf == "b10g11r11" ? (int)ColourFmt::B10G11R11 : cf == "e5b9g9r9" ? (int)ColourFmt::E5B9G9R9 : -1;
  n.DepthFormat = df == "d32" ? (int)DepthFmt::D32 : df == "r32" ? (int)DepthFmt::R32 : df == "d32s8" ? (int)DepthFmt::D32S8 : -1;
  out = n; return true;
}
}  // namespace fumee

// PengVIn native mod: volumetric drift smoke. Entry point, tick (script thread) and pre-upscale hook (render thread).
#include "game.hpp"
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <dlfcn.h>
#include <thread>

namespace fumee {
namespace {
const pengvin_host_api_t* H = nullptr;
std::mutex cmx; Settings conf; time_t conf_stamp = 0; std::string ini_path;
History hist; Game* game = nullptr; std::thread init_thread; uint64_t hook_handle = 0;
std::atomic<int> state{0};  // 0 not started, 1 initialising (background thread), 2 ready, 3 broken (smoke off for good)
std::atomic<bool> stopping{false}; std::atomic<double> last_hook{-1e9};
Moteur engine; std::mutex rmx;
double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void broken(const std::string& why) { if (state.exchange(3) != 3) logf(PENGVIN_LOG_ERROR, "smoke disabled, vanilla smoke restored: %s", why.c_str()); }

// Per-render state (only the hook thread touches it, under rmx)
double t_img = 0, t_n = 0; uint64_t seen_n = 0, drawn = 0, calls = 0, host_frames = 0; double cpu = 0;
uint64_t fmt_colour = 0, fmt_depth = 0; ColourFmt cfmt = ColourFmt::Rgba16f; DepthFmt dfmt = DepthFmt::D32; uint32_t fmt_w = 0, fmt_h = 0;
PFN_vkGetImageMemoryRequirements p_getreq = nullptr; bool first_logged = false;

// Hosts with the short (80-byte) frame give no formats. Size class from vkGetImageMemoryRequirements(size / (w*h)): 8 B = RGBA16F,
// 4 B = a 32-bit packed colour (assumed B10G11R11; E5B9G9R9 must be set in the ini). Always logged, overridable.
bool detect(const pengvin_pre_upscale_frame_t* f, const Settings& c, ColourFmt& cf, DepthFmt& df) {
  auto bpt = [&](uint64_t im) { VkMemoryRequirements r{}; p_getreq((VkDevice)f->device, (VkImage)im, &r); return double(r.size) / (double(f->color_width) * f->color_height); };
  if (f->size >= sizeof *f && c.ColourFormat < 0 && c.DepthFormat < 0) {
    int a = f->color_format == VK_FORMAT_R16G16B16A16_SFLOAT ? (int)ColourFmt::Rgba16f : f->color_format == VK_FORMAT_B10G11R11_UFLOAT_PACK32 ? (int)ColourFmt::B10G11R11 : f->color_format == VK_FORMAT_E5B9G9R9_UFLOAT_PACK32 ? (int)ColourFmt::E5B9G9R9 : -1;
    int b = f->depth_format == VK_FORMAT_D32_SFLOAT ? (int)DepthFmt::D32 : f->depth_format == VK_FORMAT_R32_SFLOAT ? (int)DepthFmt::R32 : f->depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT ? (int)DepthFmt::D32S8 : -1;
    if (a >= 0 && b >= 0) { cf = (ColourFmt)a; df = (DepthFmt)b; logf(PENGVIN_LOG_INFO, "formats from the host: colour VkFormat %u, depth VkFormat %u", f->color_format, f->depth_format); return true; }
  }
  double bc = bpt(f->color_image), bd = bpt(f->depth_image);
  if (c.ColourFormat >= 0) cf = (ColourFmt)c.ColourFormat;
  else if (bc >= 7 && bc < 10) cf = ColourFmt::Rgba16f;
  else if (bc >= 3.5 && bc < 5.5) { cf = ColourFmt::B10G11R11; logf(PENGVIN_LOG_WARN, "colour image is 4 bytes/texel: assuming B10G11R11 (set ColourFormat=e5b9g9r9 if it is)"); }
  else { broken("cannot tell the colour format (memory per texel " + std::to_string(bc) + "); set ColourFormat in the ini"); return false; }
  if (c.DepthFormat >= 0) df = (DepthFmt)c.DepthFormat;
  else if (bd >= 3.5 && bd < 4.6) { df = DepthFmt::D32; }
  else if (bd >= 4.6 && bd < 6.5) { df = DepthFmt::D32S8; }
  else { broken("cannot tell the depth format (memory per texel " + std::to_string(bd) + "); set DepthFormat in the ini"); return false; }
  logf(PENGVIN_LOG_INFO, "formats: colour %s (%.2f B/texel, %s), depth %s (%.2f B/texel, %s)",
       cf == ColourFmt::Rgba16f ? "R16G16B16A16_SFLOAT" : cf == ColourFmt::B10G11R11 ? "B10G11R11" : "E5B9G9R9", bc, c.ColourFormat >= 0 ? "from ini" : "guessed from size",
       df == DepthFmt::D32 ? "D32_SFLOAT" : df == DepthFmt::R32 ? "R32_SFLOAT" : "D32_SFLOAT_S8_UINT", bd, c.DepthFormat >= 0 ? "from ini" : "guessed from size (D32 or R32 look alike)");
  return true;
}

// Camera basis from the final rendered camera: z up, y forward, x right, rotation order 2 (ZXY), radians (see NOTES.md).
bool make_camera(const CamPacket& k, const Settings& c, uint32_t W, uint32_t H, Camera& out) {
  if (!k.valid) return false;
  float cx = std::cos(k.rot.x), sx = std::sin(k.rot.x), cy = std::cos(k.rot.y), sy = std::sin(k.rot.y), cz = std::cos(k.rot.z), sz = std::sin(k.rot.z);
  out.pos = k.pos; out.avant = {-sz * cx, cz * cx, sx};
  out.droite = {cz * cy - sz * sx * sy, sz * cy + cz * sx * sy, -cx * sy};
  out.haut = {cz * sy + sz * sx * cy, sz * sy - cz * sx * cy, cx * cy};
  float fov = (c.FovOverride > 0 ? c.FovOverride : k.fov) * 3.14159265f / 180.f, n = c.NearOverride > 0 ? c.NearOverride : k.nearc, fr = c.FarOverride > 0 ? c.FarOverride : k.farc;
  if (!(fov > .01f && fov < 3.1f && n > 0 && (c.DepthInfinite || fr > n))) return false;
  float ys = 1 / std::tan(fov * .5f), xs = ys * float(H) / float(W); out.px = xs; out.py = ys;
  float a, b;  // depth = a + b / z, D3D left-handed (S/crates/pengvin-vk/src/vk/dlssg.rs:1352-1363)
  if (c.DepthInfinite) { a = c.DepthInverted ? 0 : 1; b = c.DepthInverted ? n : -n; }
  else if (c.DepthInverted) { a = n / (n - fr); b = -fr * n / (n - fr); } else { a = fr / (fr - n); b = -n * fr / (fr - n); }
  out.a = b; out.b = a;  // shader: z = DepthA / (depth - DepthB)
  return true;
}

// The host's own camera of this very frame, when it gives one.
bool host_camera(const pengvin_pre_upscale_frame_t* f, Camera& out) {
  if (f->size < sizeof *f || !f->camera_valid || !(f->vertical_scale > 0) || !(f->depth_b > 0) || !std::isfinite(f->depth_a)) return false;
  auto v = [&](int i) { return decltype(out.pos){f->camera[i][0], f->camera[i][1], f->camera[i][2]}; };
  out.pos = v(0); out.haut = v(1); out.droite = v(2); out.avant = v(3);
  out.py = f->vertical_scale; out.px = out.py * float(f->color_height) / float(f->color_width);
  out.a = f->depth_b; out.b = f->depth_a;  // shader: z = DepthA / (depth - DepthB)
  return true;
}
void log_cameras(const Camera& h, const Camera& n, bool nok) {
  logf(PENGVIN_LOG_INFO, "host camera: pos %.2f %.2f %.2f fwd %.3f %.3f %.3f right %.3f %.3f %.3f py %.4f depth %.6g %.6g", h.pos.x, h.pos.y, h.pos.z, h.avant.x, h.avant.y, h.avant.z, h.droite.x, h.droite.y, h.droite.z, h.py, h.b, h.a);
  if (nok) logf(PENGVIN_LOG_INFO, "native camera: pos %.2f %.2f %.2f fwd %.3f %.3f %.3f right %.3f %.3f %.3f py %.4f depth %.6g %.6g", n.pos.x, n.pos.y, n.pos.z, n.avant.x, n.avant.y, n.avant.z, n.droite.x, n.droite.y, n.droite.z, n.py, n.b, n.a);
}

void hook_impl(const pengvin_pre_upscale_frame_t* f) {
  if (!f || f->size < 80 || !f->cmd || !f->color_image || !f->depth_image) return;
  double t = now_s(); last_hook = t;
  Settings c; { std::lock_guard<std::mutex> g(cmx); c = conf; }
  int st = state.load(); if (!c.Actif || st == 3 || stopping) return;
  if (st == 0) {  // first frame: build everything on a thread of our own, no stall here
    int exp = 0; if (!state.compare_exchange_strong(exp, 1)) return;
    Gpu g{}; g.dev = (VkDevice)f->device; g.phys = (VkPhysicalDevice)f->physical_device; g.gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(reinterpret_cast<void*>(f->get_device_proc_addr));
    void* lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (lib) { g.memprops = (PFN_vkGetPhysicalDeviceMemoryProperties)dlsym(lib, "vkGetPhysicalDeviceMemoryProperties"); g.fmtprops = (PFN_vkGetPhysicalDeviceFormatProperties)dlsym(lib, "vkGetPhysicalDeviceFormatProperties"); }
    if (!g.gdpa || !lib || !g.memprops || !g.fmtprops) { broken("Vulkan entry points unavailable (device proc addr / libvulkan.so.1)"); return; }
    p_getreq = (PFN_vkGetImageMemoryRequirements)g.gdpa(g.dev, "vkGetImageMemoryRequirements");
    if (init_thread.joinable()) init_thread.join();
    init_thread = std::thread([g] {
      try {
        if (engine.init(g)) { logf(PENGVIN_LOG_INFO, "renderer ready: 18 pipelines, %.1f MB of VRAM (volumes, ring, buffers; plus 2 screen images when drawing)", engine.vram_bytes / 1048576.0); state = 2; }
        else broken("renderer refused: " + engine.erreur);
      } catch (...) { broken("exception while building the renderer"); }
    });
    return;
  }
  if (st != 2) return;
  std::lock_guard<std::mutex> rl(rmx);
  const Packet* pk = nullptr; Packet copy; bool pause = false;
  { std::lock_guard<std::mutex> g(hist.m); if (!hist.nb) return;
    if (seen_n != hist.nb) { seen_n = hist.nb; t_n = t; } pause = t - t_n > .2;
    uint64_t want = hist.nb > uint64_t(c.CameraDelay) ? hist.nb - c.CameraDelay : hist.nb; if (hist.nb - want > 15) want = hist.nb - 15;
    if (hist.a[want % 16].n != want) want = hist.nb;
    copy = hist.a[want % 16]; pk = &copy; }
  calls++;
  uint32_t W = f->color_width, Hh = f->color_height; if (W < 64 || Hh < 64) return;
  Camera cam, host; bool exact = host_camera(f, host), native = game->rotation_ok() && make_camera(pk->cam, c, W, Hh, cam);
  if (exact) { host_frames++; static double next = 0; static int left = 8; if (left > 0 && t > next) { left--; next = t + 15; log_cameras(host, cam, native); } cam = host; }
  else if (!native) { if (!game->rotation_ok()) broken("camera rotation convention check failed"); return; }
  if (f->color_image != fmt_colour || f->depth_image != fmt_depth || W != fmt_w || Hh != fmt_h) {
    if (!detect(f, c, cfmt, dfmt)) return;
    if (cfmt == ColourFmt::E5B9G9R9) { broken("E5B9G9R9 colour cannot be written by compute"); return; }
    if (cfmt != ColourFmt::Rgba16f && !c.ColourStorage) { broken("32-bit colour needs ColourStorage=1 in the ini (the host's colour image must have STORAGE usage)"); return; }
    fmt_colour = f->color_image; fmt_depth = f->depth_image; fmt_w = W; fmt_h = Hh;
  }
  Scene s = pk->s; float dt = float(std::clamp(t - t_img, 0., .05)); t_img = t; if (pause) dt = 0; s.dt = dt;
  engine.reg = c.r; engine.opt = c.o; engine.iter = c.iter;
  if (!engine.prepare(s, cam, W, Hh, !c.ColourStorage)) { if (!engine.erreur.empty()) broken("renderer: " + engine.erreur); return; }  // no smoke alive: nothing is recorded
  Targets tg{(VkImage)f->color_image, (VkImage)f->depth_image, W, Hh, cfmt, dfmt, c.ColourStorage};
  if (!engine.record((VkCommandBuffer)f->cmd, tg)) { broken("renderer: " + engine.erreur); return; }
  drawn++; cpu += now_s() - t;
  if (!first_logged) { first_logged = true; logf(PENGVIN_LOG_INFO, "first smoke frame %ux%u, camera delay %d packets, VRAM now %.1f MB", W, Hh, c.CameraDelay, engine.vram_bytes / 1048576.0); }
  if (drawn % 120 == 0) logf(PENGVIN_LOG_INFO, "%llu smoke frames of %llu hook calls (%llu with the host's camera), cpu %.3f ms/frame, camera delay %d, natives failed %u, VRAM %.1f MB",
                              (unsigned long long)drawn, (unsigned long long)calls, (unsigned long long)host_frames, cpu / drawn * 1000, c.CameraDelay, game->calls_failed(), engine.vram_bytes / 1048576.0);
}
void hook(uintptr_t, const pengvin_pre_upscale_frame_t* f) { try { hook_impl(f); } catch (...) { broken("exception in the hook"); } }

void on_tick(uintptr_t, uint32_t, double dt, bool ready) {
  try {
    static double next_ini = 0; double t = now_s();
    if (t > next_ini) { next_ini = t + 1; Settings n; if (read_ini(ini_path, n, &conf_stamp)) { std::lock_guard<std::mutex> g(cmx); conf = n; logf(PENGVIN_LOG_INFO, "settings read"); } }
    if (!ready || !(dt > 0) || stopping) return;
    Settings c; { std::lock_guard<std::mutex> g(cmx); c = conf; }
    game->tick(std::min(dt, .1), t, c, state.load() == 2 && t - last_hook.load() < 2, hist);
  } catch (...) { static bool once = false; if (!once) { once = true; logf(PENGVIN_LOG_ERROR, "exception on the game side (kept going)"); } }
}
void on_shutdown(uintptr_t) {
  stopping = true;
  if (H->world.unregister_pre_upscale && hook_handle) H->world.unregister_pre_upscale(H->world.ctx, hook_handle);
  if (init_thread.joinable()) init_thread.join();
  if (game) {  // natives need the script thread; this is the shutdown thread, so only when the host says it may
    if (H->natives.on_script_thread && H->natives.on_script_thread()) game->restore_vanilla();
    else logf(PENGVIN_LOG_INFO, "shutdown: not on the script thread, vanilla override cannot be undone now (the process ends)");
  }
  logf(PENGVIN_LOG_INFO, "stopped (GPU objects are left to the process exit: the GPU may still read them)");
}
}  // namespace

void logf(int level, const char* fmt, ...) {
  char b[512]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a);
  if (H && H->log) H->log(H->ctx, (pengvin_log_level_t)level, pengvin_utf8_t{(const uint8_t*)b, strlen(b)});
}
}  // namespace fumee

extern "C" __attribute__((visibility("default"))) bool pengvin_mod_entry(const pengvin_host_api_t* host, pengvin_mod_callbacks_t* cb) {
  using namespace fumee;
  try {
    if (!host || !cb || host->abi_version != PENGVIN_MOD_ABI_VERSION || host->size < sizeof(pengvin_host_api_t) || cb->size < sizeof(pengvin_mod_callbacks_t)) return false;
    if (H) return false;
    H = host; std::string dir((const char*)host->mod_dir.data, host->mod_dir.len), id((const char*)host->mod_id.data, host->mod_id.len);
    ini_path = dir + "/" + id + ".ini"; struct stat st{}; if (stat(ini_path.c_str(), &st) != 0) ini_path = dir + "/drift-smoke.ini";
    read_ini(ini_path, conf, &conf_stamp);
    game = new Game(host);
    if (!host->world.register_pre_upscale || !host->natives.resolve || !host->natives.invoke) { logf(PENGVIN_LOG_ERROR, "host lacks the pre-upscale hook or natives"); H = nullptr; return false; }
    hook_handle = host->world.register_pre_upscale(host->world.ctx, hook, 0);
    if (!hook_handle) { logf(PENGVIN_LOG_ERROR, "pre-upscale hook refused"); H = nullptr; return false; }
    cb->tick = on_tick; cb->shutdown = on_shutdown;
    logf(PENGVIN_LOG_INFO, "drift-smoke 2.3.0 (PengVIn port) loaded; settings: %s", ini_path.c_str());
    return true;
  } catch (...) { return false; }
}

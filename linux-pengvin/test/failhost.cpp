// Fake-host test without Vulkan: entry / tick / shutdown with a stub API, including failing natives and a bad hook frame.
// Pass = no crash, vanilla smoke is never hidden unless the smoke works, and it is restored/never left hidden at shutdown.
#include "fakehost.hpp"
#include <dlfcn.h>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>

static int fails = 0;
#define CHECK(c, msg) do { bool ok_ = (c); printf("  [%s] %s\n", ok_ ? "ok" : "FAIL", msg); if (!ok_) fails++; } while (0)
static int count(const char* w) { int n = 0; for (auto& s : fake::overrides) if (s == w) n++; return n; }
static void reset_fake() { fake::sim = fake::Sim(); fake::logs.clear(); fake::overrides.clear(); fake::names.clear(); fake::on_script = true; fake::hook_fn = nullptr; fake::hook_unregistered = false; fake::n_error_logs = 0; }
static bool has_log(const char* w) { for (auto& l : fake::logs) if (l.find(w) != std::string::npos) return true; return false; }
static pengvin_mod_entry_fn entry;
static pengvin_vk_proc_fn null_gdpa(uintptr_t, const char*) { return nullptr; }

static bool start(pengvin_host_api_t& h, pengvin_mod_callbacks_t& cb, const char* dir, uint32_t abi = PENGVIN_MOD_ABI_VERSION) {
  fake::fill(h, dir); h.abi_version = abi; cb = {}; cb.size = sizeof cb; return entry(&h, &cb);
}
int main(int argc, char** argv) {
  int which = argc > 1 ? atoi(argv[1]) : 0;  // each case runs in its own process: the mod loads once per process, like in the host
  setvbuf(stdout, nullptr, _IONBF, 0);
  void* so = dlopen("build/drift-smoke.so", RTLD_NOW | RTLD_LOCAL); if (!so) { printf("dlopen: %s\n", dlerror()); return 2; }
  entry = (pengvin_mod_entry_fn)dlsym(so, "pengvin_mod_entry");
  std::string dir = "/tmp/drift-smoke/failmod"; mkdir(dir.c_str(), 0755); { std::ofstream f(dir + "/drift-smoke.ini"); f << "Actif = 1\n"; }
  pengvin_host_api_t h; pengvin_mod_callbacks_t cb;
  if (which == 1) {
  printf("1. wrong ABI version\n"); reset_fake(); CHECK(!start(h, cb, dir.c_str(), 999), "entry refuses a wrong abi_version");
  }
  if (which == 2) {
  printf("2. natives cannot be resolved\n"); reset_fake(); fake::sim.fail_all = true;
  CHECK(start(h, cb, dir.c_str()), "entry still returns (mod loads, smoke stays off)");
  for (int i = 0; i < 300; i++) { fake::sim.t = i / 60.0; if (cb.tick) cb.tick(cb.user, i, 1 / 60., true); }
  CHECK(count("set") == 0, "vanilla smoke never hidden"); if (cb.shutdown) cb.shutdown(cb.user); CHECK(true, "shutdown without crash");
  }
  if (which == 3) {
  printf("3. every native call fails (invoke returns false)\n"); reset_fake(); fake::sim.fail_every = 1;
  CHECK(start(h, cb, dir.c_str()), "entry ok");
  for (int i = 0; i < 400; i++) { fake::sim.t = i / 60.0; if (cb.tick) cb.tick(cb.user, i, 1 / 60., true); }
  CHECK(count("set") == 0, "vanilla smoke never hidden"); CHECK(fake::n_error_logs <= 3, "error log is not spammed (<=3 error lines)");
  if (cb.shutdown) cb.shutdown(cb.user); CHECK(fake::hook_unregistered, "hook unregistered at shutdown");
  }
  if (which == 4) {
  printf("4. no hook frame ever arrives (renderer not running)\n"); reset_fake();
  CHECK(start(h, cb, dir.c_str()), "entry ok");
  for (int i = 0; i < 300; i++) { fake::sim.t = i / 60.0; cb.tick(cb.user, i, 1 / 60., true); }
  CHECK(count("set") == 0, "vanilla smoke not hidden while the renderer has not drawn"); cb.shutdown(cb.user);
  }
  if (which == 5) {
  printf("5. hook frames with a null device / no proc addr\n"); reset_fake();
  CHECK(start(h, cb, dir.c_str()), "entry ok");
  pengvin_pre_upscale_frame_t bad{}; bad.size = sizeof bad; bad.color_width = 1920; bad.color_height = 1080; bad.cmd = 1; bad.color_image = 2; bad.depth_image = 3;
  for (int i = 0; i < 200; i++) { fake::sim.t = i / 60.0; cb.tick(cb.user, i, 1 / 60., true); fake::hook_fn(fake::hook_user, &bad); if (i == 50) usleep(100000); }
  usleep(300000); for (int i = 200; i < 260; i++) { fake::sim.t = i / 60.0; cb.tick(cb.user, i, 1 / 60., true); fake::hook_fn(fake::hook_user, &bad); }
  CHECK(count("set") == 0, "vanilla smoke not hidden"); CHECK(has_log("smoke disabled"), "a clear error line was logged");
  pengvin_pre_upscale_frame_t tiny{}; tiny.size = 8; fake::hook_fn(fake::hook_user, &tiny); CHECK(true, "short frame struct tolerated");
  cb.shutdown(cb.user);
  }
  if (which == 7) {
  printf("7. device proc addr resolves nothing (init thread fails)\n"); reset_fake();
  CHECK(start(h, cb, dir.c_str()), "entry ok");
  pengvin_pre_upscale_frame_t bad{}; bad.size = sizeof bad; bad.color_width = 1920; bad.color_height = 1080; bad.get_device_proc_addr = null_gdpa; bad.cmd = 1; bad.color_image = 2; bad.depth_image = 3;
  for (int i = 0; i < 200; i++) { fake::sim.t = i / 60.0; cb.tick(cb.user, i, 1 / 60., true); fake::hook_fn(fake::hook_user, &bad); if (i == 50) usleep(100000); }
  usleep(300000); for (int i = 200; i < 260; i++) { fake::sim.t = i / 60.0; cb.tick(cb.user, i, 1 / 60., true); fake::hook_fn(fake::hook_user, &bad); }
  CHECK(count("set") == 0, "vanilla smoke not hidden"); CHECK(has_log("smoke disabled"), "a clear error line was logged (renderer refused)");
  cb.shutdown(cb.user);
  }
  if (which == 6) {
  printf("6. shutdown from a non-script thread\n"); reset_fake(); CHECK(start(h, cb, dir.c_str()), "entry ok");
  for (int i = 0; i < 30; i++) { fake::sim.t = i / 60.0; cb.tick(cb.user, i, 1 / 60., true); }
  fake::on_script = false; size_t before = fake::overrides.size(); cb.shutdown(cb.user); CHECK(fake::overrides.size() == before, "no native call made off the script thread");
  }
  printf("RESULT case %d: %s (%d failures)\n", which, fails ? "FAIL" : "PASS", fails); { FILE* f = fopen("/tmp/drift-smoke/failhost_log.txt", "w"); for (auto& l : fake::logs) fprintf(f, "%s\n", l.c_str()); fclose(f); }
  return fails ? 1 : 0;
}

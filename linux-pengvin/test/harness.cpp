// Headless test: loads build/drift-smoke.so with a fake host, drives a 3 s drift at WxH through the real
// pre-upscale hook on a real Vulkan device (validation layer if present), writes before/after PPMs + timings.
#include "fakehost.hpp"
#include "scene.hpp"
#include "vkh.hpp"
#include <chrono>
#include <dlfcn.h>
#include <fstream>
#include <set>
#include <unistd.h>
#include <sys/stat.h>

static double now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static void write_ppm(const char* path, const std::vector<uint16_t>& h, int w, int ht) {
  std::vector<uint8_t> o(size_t(w) * ht * 3);
  for (size_t i = 0; i < size_t(w) * ht; i++) for (int c = 0; c < 3; c++) {
    float v = scene::h2f(h[i * 4 + c]); v = std::pow(std::min(std::max(v, 0.f), 1.f), 1 / 2.2f); o[i * 3 + c] = uint8_t(v * 255 + .5f); }
  FILE* f = fopen(path, "wb"); fprintf(f, "P6\n%d %d\n255\n", w, ht); fwrite(o.data(), 1, o.size(), f); fclose(f);
}

int main(int argc, char** argv) {
  int W = 1920, H = 1080, frames = 180; bool direct = false, valid = true; std::string out = "/tmp/drift-smoke", fmtc = "auto", fmtd = "auto"; double delay = 1;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--direct") direct = true; else if (a == "--novalid") valid = false;
    else if (a == "--w") W = atoi(argv[++i]); else if (a == "--h") H = atoi(argv[++i]); else if (a == "--frames") frames = atoi(argv[++i]);
    else if (a == "--out") out = argv[++i]; else if (a == "--colfmt") fmtc = argv[++i]; else if (a == "--depfmt") fmtd = argv[++i];
    else if (a == "--delay") delay = atof(argv[++i]);
  }
  mkdir(out.c_str(), 0755); std::string moddir = out + "/moddir"; mkdir(moddir.c_str(), 0755);
  { std::ofstream f(moddir + "/drift-smoke.ini"); f << "ColourFormat = " << fmtc << "\nDepthFormat = " << fmtd << "\nColourStorage = " << (direct ? 1 : 0) << "\nCameraDelay = " << delay << "\nDebug = 0\n"; }
  Vk v; vk_start(v, valid); printf("device: %s  validation: %s\n", v.devname.c_str(), v.validation ? "ON" : "off");
  void* so = dlopen("build/drift-smoke.so", RTLD_NOW | RTLD_LOCAL); if (!so) { printf("dlopen: %s\n", dlerror()); return 2; }
  auto entry = (pengvin_mod_entry_fn)dlsym(so, "pengvin_mod_entry");
  pengvin_host_api_t host; fake::fill(host, moddir.c_str()); pengvin_mod_callbacks_t cb{}; cb.size = sizeof cb;
  if (!entry(&host, &cb) || !fake::hook_fn) { printf("entry failed\n"); return 2; }
  // Images
  Mem mc, md, ms_c, ms_d, mrb; VkImageUsageFlags cu = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (direct ? VK_IMAGE_USAGE_STORAGE_BIT : 0);
  VkImage col = mkimg(v, VK_FORMAT_R16G16B16A16_SFLOAT, W, H, cu, mc);
  VkImage dep = mkimg(v, VK_FORMAT_D32_SFLOAT, W, H, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, md);
  size_t cbytes = size_t(W) * H * 8, dbytes = size_t(W) * H * 4;
  VkBuffer sc = mkbuf(v, cbytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, ms_c), sd = mkbuf(v, dbytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, ms_d), rb = mkbuf(v, cbytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, mrb);
  VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO}; qi.queryType = VK_QUERY_TYPE_TIMESTAMP; qi.queryCount = 2; VkQueryPool qp; VKC(vkCreateQueryPool(v.dev, &qi, nullptr, &qp));
  VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; cai.commandPool = v.pool; cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cai.commandBufferCount = 1; VkCommandBuffer cmd; VKC(vkAllocateCommandBuffers(v.dev, &cai, &cmd));
  VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; VkFence fence; VKC(vkCreateFence(v.dev, &fi, nullptr, &fence));
  { VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; vkBeginCommandBuffer(cmd, &bi); to_general(v, cmd, col, VK_IMAGE_ASPECT_COLOR_BIT); to_general(v, cmd, dep, VK_IMAGE_ASPECT_DEPTH_BIT); vkEndCommandBuffer(cmd);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO}; si.commandBufferCount = 1; si.pCommandBuffers = &cmd; vkQueueSubmit(v.q, 1, &si, fence); vkWaitForFences(v.dev, 1, &fence, VK_TRUE, ~0ull); vkResetFences(v.dev, 1, &fence); }
  pengvin_pre_upscale_frame_t fr{}; fr.size = sizeof fr; fr.device = (uintptr_t)v.dev; fr.physical_device = (uintptr_t)v.phys;
  fr.get_device_proc_addr = (pengvin_vk_get_device_proc_addr_fn)vkGetDeviceProcAddr; fr.color_image = (uint64_t)col; fr.depth_image = (uint64_t)dep; fr.color_width = W; fr.color_height = H;
  std::vector<uint16_t> cpu; std::vector<float> dpt; std::set<int> cap = {int(frames * 0.33), int(frames * 0.66), frames - 1}; int ncap = 0;
  std::vector<double> gpu_ms, cpu_ms; const double dt = 1.0 / 60;
  auto ready = [&] { for (auto& l : fake::logs) if (l.find("renderer ready") != std::string::npos) return true; return false; };
  auto frame = [&](double t, bool capture, bool timing, int idx) {
    fake::sim.t = t; if (cb.tick) cb.tick(cb.user, (uint32_t)idx, dt, true);
    scene::render(t - dt * delay, t - dt * delay, W, H, cpu, dpt);  // the renderer shows the previous frame's camera/world
    memcpy(ms_c.map, cpu.data(), cbytes); memcpy(ms_d.map, dpt.data(), dbytes);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; vkResetCommandBuffer(cmd, 0); vkBeginCommandBuffer(cmd, &bi);
    VkBufferImageCopy r{}; r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r.imageExtent = {(uint32_t)W, (uint32_t)H, 1};
    vkCmdCopyBufferToImage(cmd, sc, col, VK_IMAGE_LAYOUT_GENERAL, 1, &r); r.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT; vkCmdCopyBufferToImage(cmd, sd, dep, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    full_barrier(cmd); vkCmdResetQueryPool(cmd, qp, 0, 2); vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, qp, 0);
    fr.cmd = (uintptr_t)cmd; double c0 = now_ms(); fake::hook_fn(fake::hook_user, &fr); double c1 = now_ms();
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, qp, 1); full_barrier(cmd);
    if (capture) { VkBufferImageCopy q{}; q.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; q.imageExtent = {(uint32_t)W, (uint32_t)H, 1}; vkCmdCopyImageToBuffer(cmd, col, VK_IMAGE_LAYOUT_GENERAL, rb, 1, &q); }
    vkEndCommandBuffer(cmd); VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO}; si.commandBufferCount = 1; si.pCommandBuffers = &cmd;
    VKC(vkQueueSubmit(v.q, 1, &si, fence)); VKC(vkWaitForFences(v.dev, 1, &fence, VK_TRUE, ~0ull)); vkResetFences(v.dev, 1, &fence);
    uint64_t ts[2]; vkGetQueryPoolResults(v.dev, qp, 0, 2, sizeof ts, ts, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
    if (timing) { gpu_ms.push_back((ts[1] - ts[0]) * v.tsPeriod / 1e6); cpu_ms.push_back(c1 - c0); }
    if (capture) {
      char p[512]; snprintf(p, sizeof p, "%s/before_%d.ppm", out.c_str(), ncap); write_ppm(p, cpu, W, H);
      std::vector<uint16_t> a((uint16_t*)mrb.map, (uint16_t*)mrb.map + size_t(W) * H * 4); snprintf(p, sizeof p, "%s/after_%d.ppm", out.c_str(), ncap); write_ppm(p, a, W, H);
      double sum = 0; size_t chg = 0; for (size_t i = 0; i < a.size(); i++) if (a[i] != cpu[i]) { chg++; } sum = chg;
      printf("captured %d at t=%.2f s: %zu halves changed (%.2f %% of channels)\n", ncap, t, (size_t)sum, 100.0 * sum / a.size()); ncap++;
    }
  };
  // Warm-up: the hook starts renderer init on its first frame (background thread); wait for it with the world still (t=0).
  double w0 = now_ms(); int wi = 0; while (!ready() && now_ms() - w0 < 60000) { frame(0, false, false, wi++); usleep(20000); if (fake::logs.size() && fake::logs.back().rfind("E ", 0) == 0) break; }
  printf("init wait: %.0f ms, ready=%d\n", now_ms() - w0, ready());
  for (int i = 0; i < frames; i++) frame(i * dt, cap.count(i) > 0, i > 5, 1000 + i);
  // Stats
  auto stat = [](std::vector<double> x, const char* n) { if (x.empty()) return; std::sort(x.begin(), x.end()); double s = 0; for (double d : x) s += d;
    printf("%s: mean %.3f  median %.3f  p95 %.3f  max %.3f ms (%zu frames)\n", n, s / x.size(), x[x.size() / 2], x[size_t(x.size() * .95)], x.back(), x.size()); };
  stat(gpu_ms, "GPU (timestamps around the hook)"); stat(cpu_ms, "CPU record time of the hook");
  if (cb.shutdown) cb.shutdown(cb.user);
  printf("overrides: "); for (auto& s : fake::overrides) printf("%s ", s.c_str()); printf("\nunregistered=%d  error logs=%d\n", (int)fake::hook_unregistered, fake::n_error_logs);
  { std::ofstream f(out + "/harness_log.txt"); for (auto& l : fake::logs) f << l << "\n"; }
  printf("validation: %d errors, %d warnings\n", g_val_err, g_val_warn); for (auto& s : g_val) printf("  %s\n", s.c_str());
  printf("log lines: %zu (see harness_log.txt)\n", fake::logs.size());
  return 0;
}

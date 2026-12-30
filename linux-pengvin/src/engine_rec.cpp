// Moteur, part 3: command recording (pass order, ping-pong and dispatch sizes as in the D3D12 mod).
#include "engine.hpp"

namespace fumee {
void Moteur::barrier(VkCommandBuffer c) const {
  VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
  mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
  CmdBarrier(c, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
}

// A view of one of the host's images, kept 40 frames (the host may drop the image; we never touch it after).
VkImageView Moteur::colour_view(VkImage im, VkFormat f, bool depthAspect) {
  VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image = im; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = f;
  vi.subresourceRange = {VkImageAspectFlags(depthAspect ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, 1};
  VkImageView v = 0; if (CreateView(g_.dev, &vi, nullptr, &v) != VK_SUCCESS) return 0;
  view_tombs_.push_back({40, v}); return v;
}

Moteur::Srv Moteur::lectures(int mat, int trail, bool pp, VkImageView scene, VkImageView depth) const {
  Srv s{}; int o[] = {VEL, ADV, CURL, FORCED, DIV, pp ? PB : PA, mat, PRED, trail, OCC, OCCF, LIGHT, NOISE};
  for (int i = 0; i < 13; i++) s.v[i] = t_[o[i]].view;
  s.v[13] = scene; s.v[14] = depth; s.v[15] = t_[LOW].view; s.v[16] = t_[LOWZ].view; s.v[17] = t_[AMB].view;
  return s;
}

void Moteur::passe(VkCommandBuffer c, Pass p, const Srv& s, std::initializer_list<int> out, uint32_t x, uint32_t y, uint32_t z, VkImageView ext) {
  VkDescriptorSet set = 0; VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  ai.descriptorPool = cur_pool_; ai.descriptorSetCount = 1; ai.pSetLayouts = &dsl_;
  if (AllocSets(g_.dev, &ai, &set) != VK_SUCCESS) { ok_ = false; erreur = "descriptor pool exhausted"; return; }
  VkWriteDescriptorSet w[21]{}; VkDescriptorImageInfo ii[20]{}; VkDescriptorBufferInfo bi{ubo_, 0, 2048}; uint32_t n = 0, k = 0;
  w[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, nullptr, &bi, nullptr}; n++;
  for (uint32_t i = 0; i < 18; i++) {
    ii[k] = {0, s.v[i], VK_IMAGE_LAYOUT_GENERAL};
    w[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 1 + i, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &ii[k], nullptr, nullptr}; n++; k++;
  }
  VkImageView u[2] = {0, 0};
  if (ext) { u[0] = ext; if (out.size()) u[1] = t_[*out.begin()].view; }
  else { int j = 0; for (int i : out) if (j < 2) u[j++] = t_[i].view; }
  if (!u[1]) u[1] = u[0];
  for (uint32_t i = 0; i < 2; i++) {
    ii[k] = {0, u[i], VK_IMAGE_LAYOUT_GENERAL};
    w[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 21 + i, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii[k], nullptr, nullptr}; n++; k++;
  }
  UpdateSets(g_.dev, n, w, 0, nullptr);
  CmdBindPipe(c, VK_PIPELINE_BIND_POINT_COMPUTE, pso_[p]);
  CmdBindSets(c, VK_PIPELINE_BIND_POINT_COMPUTE, pl_, 0, 1, &set, 1, &ubo_off_);
  CmdDispatch(c, x, y, z); barrier(c);
}

void Moteur::simule(VkCommandBuffer c, bool avance, VkImageView sc, VkImageView de) {
  const uint32_t x = 16, y = 16, z = 8;
  if (!bruit_) { Srv s = lectures(M(false), T(false), pPing, sc, de); passe(c, Noise, s, {NOISE}, 8, 8, 8); bruit_ = true; }
  if (!avance) return;
  int m0 = M(false), m1 = M(true), t0 = T(false), t1 = T(true);
  Srv s0 = lectures(m0, t0, pPing, sc, de);
  passe(c, Advect, s0, {ADV}, x, y, z); passe(c, Curl, s0, {CURL}, x, y, z); passe(c, Confine, s0, {FORCED}, x, y, z); passe(c, Diverge, s0, {DIV}, x, y, z);
  pPing = false; passe(c, Clear1, s0, {PA}, x, y, z);
  Srv ta = lectures(m0, t0, false, sc, de), tb = lectures(m0, t0, true, sc, de); pPing = false;
  for (uint32_t i = 0; i < (iter & ~1u); i++) passe(c, Jacobi, i & 1 ? tb : ta, {i & 1 ? PA : PB}, x, y, z);
  passe(c, Project, ta, {VEL}, x, y, z); passe(c, Predict, ta, {PRED}, x, y, z); passe(c, Transport, ta, {m1}, x, y, z);
  Srv s1 = lectures(m1, t0, pPing, sc, de); passe(c, TrailStep, s1, {t1}, 40, 40, 5);
  Srv s2 = lectures(m1, t1, pPing, sc, de); passe(c, OccTrail, s2, {OCC}, 10, 10, 1); passe(c, OccFine, s2, {OCCF}, 4, 4, 2); passe(c, Light, s2, {LIGHT}, 8, 8, 4);
  mPing = !mPing; tPing = !tPing; reset_ = false;
}

bool Moteur::record(VkCommandBuffer c, const Targets& t) {
  if (!ok_) return false;
  if (t.w != fw_ || t.h != fh_) return fail("targets differ from prepare()");
  const bool direct = t.colourStorage; // write the colour image itself (needs STORAGE usage on it)
  if (!direct && t.cfmt != ColourFmt::Rgba16f) return fail("colour format needs ColourStorage=1 (copy-back is RGBA16F only)");
  if (t.cfmt == ColourFmt::E5B9G9R9) return fail("E5B9G9R9 colour cannot be written by a compute shader");
  frame_++; ring_ = (ring_ + 1) % RING; ubo_off_ = ring_ * 2048; cur_pool_ = pools_[ring_];
  if (ResetPool(g_.dev, cur_pool_, 0) != VK_SUCCESS) return fail("vkResetDescriptorPool");
  memcpy(ubo_map_ + ubo_off_, &c_, sizeof c_);
  VkImageView sc = colour_view(t.colour, (VkFormat)t.cfmt, false), de = colour_view(t.depth, (VkFormat)t.dfmt, t.dfmt != DepthFmt::R32);
  VkImageView cs = direct ? sc : 0; // the sampled view doubles as the storage view; formats are the same
  if (!sc || !de) return fail("vkCreateImageView of the host's images");
  // entry: the host's earlier writes, and first-use layout of our own images
  VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER}; mb.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
  mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
  VkImageMemoryBarrier ib[NB]; uint32_t nib = 0;
  for (auto& im : t_) if (im.img && im.fresh) {
    ib[nib++] = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                 VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, im.img, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    im.fresh = false;
  }
  CmdBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, nullptr, nib, ib);
  simule(c, advance_, sc, de);
  // lighting of the smoke, then the march at LOW resolution
  Srv e = lectures(M(false), T(false), pPing, sc, de);
  passe(c, Ambient, e, {AMB}, 1, 1, 1);
  passe(c, MarchCS, e, {LOW, LOWZ}, (lw_ + 7) / 8, (lh_ + 7) / 8, 1);
  if (direct) passe(c, ComposeOut, e, {}, (fw_ + 7) / 8, (fh_ + 7) / 8, 1, cs);
  else {
    passe(c, Compose, e, {COPIE}, (fw_ + 7) / 8, (fh_ + 7) / 8, 1);
    VkImageCopy r{}; r.srcSubresource = r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r.extent = {fw_, fh_, 1};
    CmdCopyImage(c, t_[COPIE].img, VK_IMAGE_LAYOUT_GENERAL, t.colour, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
  }
  VkMemoryBarrier ob{VK_STRUCTURE_TYPE_MEMORY_BARRIER}; ob.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
  ob.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  CmdBarrier(c, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &ob, 0, nullptr, 0, nullptr);
  return ok_;
}
}  // namespace fumee

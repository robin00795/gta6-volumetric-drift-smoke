// Moteur, part 1: device objects (pipelines, descriptor layout, pools, constant ring, 3D images).
#include "engine.hpp"
#include <cstdio>
#include <cstdlib>

namespace fumee {
#include "../gen/spv.inc"

#define LOAD(f, n) if (!load(f, n)) return false
bool Moteur::init(const Gpu& g) {
  g_ = g; ok_ = false;
  if (!g_.dev || !g_.gdpa || !g_.memprops || !g_.fmtprops || !g_.phys) return fail("incomplete Vulkan handles");
  LOAD(CreateImage, "vkCreateImage"); LOAD(DestroyImage, "vkDestroyImage"); LOAD(GetImageMemReq, "vkGetImageMemoryRequirements");
  LOAD(AllocMem, "vkAllocateMemory"); LOAD(FreeMem, "vkFreeMemory"); LOAD(BindImageMem, "vkBindImageMemory");
  LOAD(CreateView, "vkCreateImageView"); LOAD(DestroyView, "vkDestroyImageView"); LOAD(CreateBuffer, "vkCreateBuffer");
  LOAD(GetBufMemReq, "vkGetBufferMemoryRequirements"); LOAD(BindBufMem, "vkBindBufferMemory"); LOAD(MapMem, "vkMapMemory");
  LOAD(CreateShader, "vkCreateShaderModule"); LOAD(DestroyShader, "vkDestroyShaderModule");
  LOAD(CreateDsl, "vkCreateDescriptorSetLayout"); LOAD(CreatePl, "vkCreatePipelineLayout"); LOAD(CreateCp, "vkCreateComputePipelines");
  LOAD(CreateSampler, "vkCreateSampler"); LOAD(CreatePool, "vkCreateDescriptorPool"); LOAD(ResetPool, "vkResetDescriptorPool");
  LOAD(AllocSets, "vkAllocateDescriptorSets"); LOAD(UpdateSets, "vkUpdateDescriptorSets");
  LOAD(CmdBindPipe, "vkCmdBindPipeline"); LOAD(CmdBindSets, "vkCmdBindDescriptorSets"); LOAD(CmdDispatch, "vkCmdDispatch");
  LOAD(CmdBarrier, "vkCmdPipelineBarrier"); LOAD(CmdCopyImage, "vkCmdCopyImage");
  // every texel format the passes use must be storage + sampled (+ linear where the shader filters)
  struct Need { VkFormat f; bool linear; } need[] = {
      {VK_FORMAT_R16G16B16A16_SFLOAT, true}, {VK_FORMAT_R16_SFLOAT, true}, {VK_FORMAT_R8_UNORM, false},
      {VK_FORMAT_R32G32B32A32_SFLOAT, false}, {VK_FORMAT_R32_SFLOAT, false}};
  for (auto& n : need) {
    VkFormatProperties p{}; g_.fmtprops(g_.phys, n.f, &p);
    VkFormatFeatureFlags want = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | (n.linear ? VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT : 0);
    if ((p.optimalTilingFeatures & want) != want) return fail("format " + std::to_string((int)n.f) + " lacks storage/sampled support");
  }
  // samplers: s0 linear clamp, s1 linear wrap, mip point (D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT)
  for (int i = 0; i < 2; i++) {
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_LINEAR; si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = i ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = VK_LOD_CLAMP_NONE; si.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    if (CreateSampler(g_.dev, &si, nullptr, &samp_[i]) != VK_SUCCESS) return fail("vkCreateSampler");
  }
  // set 0: b0 UBO (dynamic offset), 1..18 sampled (t0..t17), 19/20 samplers, 21 u0, 22 u1
  VkDescriptorSetLayoutBinding b[23]{}; uint32_t nb = 0;
  auto add = [&](uint32_t bind, VkDescriptorType t, const VkSampler* imm = nullptr) {
    b[nb] = {}; b[nb].binding = bind; b[nb].descriptorType = t; b[nb].descriptorCount = 1; b[nb].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT; b[nb].pImmutableSamplers = imm; nb++; };
  add(0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC);
  for (uint32_t i = 1; i <= 18; i++) add(i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
  add(19, VK_DESCRIPTOR_TYPE_SAMPLER, &samp_[0]); add(20, VK_DESCRIPTOR_TYPE_SAMPLER, &samp_[1]);
  add(21, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE); add(22, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
  VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; li.bindingCount = nb; li.pBindings = b;
  if (CreateDsl(g_.dev, &li, nullptr, &dsl_) != VK_SUCCESS) return fail("vkCreateDescriptorSetLayout");
  VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; pli.setLayoutCount = 1; pli.pSetLayouts = &dsl_;
  if (CreatePl(g_.dev, &pli, nullptr, &pl_) != VK_SUCCESS) return fail("vkCreatePipelineLayout");
  static_assert(sizeof(spv_table) / sizeof(spv_table[0]) == NP);
  for (int i = 0; i < NP; i++) {
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize = spv_table[i].words * 4; mi.pCode = spv_table[i].code;
    VkShaderModule sm = 0; if (CreateShader(g_.dev, &mi, nullptr, &sm) != VK_SUCCESS) return fail(std::string("shader module ") + spv_table[i].name);
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO}; ci.layout = pl_;
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, sm, spv_table[i].name, nullptr};
    VkResult r = CreateCp(g_.dev, 0, 1, &ci, nullptr, &pso_[i]); DestroyShader(g_.dev, sm, nullptr);
    if (r != VK_SUCCESS) return fail(std::string("pipeline ") + spv_table[i].name + " (" + std::to_string(r) + ")");
  }
  // one pool per ring slot; every pass takes one set
  VkDescriptorPoolSize ps[4] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, SETS}, {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 18 * SETS},
                                {VK_DESCRIPTOR_TYPE_SAMPLER, 2 * SETS}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 * SETS}};
  for (auto& p : pools_) {
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; pi.maxSets = SETS; pi.poolSizeCount = 4; pi.pPoolSizes = ps;
    if (CreatePool(g_.dev, &pi, nullptr, &p) != VK_SUCCESS) return fail("vkCreateDescriptorPool");
  }
  // constant ring: RING x 2048 bytes, host visible + coherent, dynamic offset
  VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = RING * 2048; bi.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  if (CreateBuffer(g_.dev, &bi, nullptr, &ubo_) != VK_SUCCESS) return fail("vkCreateBuffer");
  VkMemoryRequirements mr{}; GetBufMemReq(g_.dev, ubo_, &mr);
  uint32_t mt = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  if (mt == ~0u) return fail("no host-visible coherent memory");
  VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = mr.size; ai.memoryTypeIndex = mt;
  if (AllocMem(g_.dev, &ai, nullptr, &ubo_mem_) != VK_SUCCESS || BindBufMem(g_.dev, ubo_, ubo_mem_, 0) != VK_SUCCESS) return fail("constant ring memory");
  if (MapMem(g_.dev, ubo_mem_, 0, VK_WHOLE_SIZE, 0, (void**)&ubo_map_) != VK_SUCCESS) return fail("vkMapMemory");
  vram_bytes += mr.size;
  // the simulation volumes (formats and sizes as in the D3D12 mod)
  auto q = VK_FORMAT_R16G16B16A16_SFLOAT; auto s = VK_FORMAT_R16_SFLOAT;
  for (int i : {VEL, ADV, CURL, FORCED, MA, MB, PRED}) if (!tex(i, q, 128, 128, 64)) return false;
  for (int i : {DIV, PA, PB}) if (!tex(i, s, 128, 128, 64)) return false;
  for (int i : {TA, TB}) if (!tex(i, q, 320, 320, 20)) return false;
  if (!tex(OCC, VK_FORMAT_R8_UNORM, 40, 40, 3) || !tex(OCCF, VK_FORMAT_R8_UNORM, 16, 16, 8) || !tex(LIGHT, s, 64, 64, 32) ||
      !tex(NOISE, q, 64, 64, 64) || !tex(AMB, VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1, 1)) return false;
  bruit_ = false; reset_ = true;
  return ok_ = true;
}

uint32_t Moteur::memtype(uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags avoid) const {
  VkPhysicalDeviceMemoryProperties mp{}; g_.memprops(g_.phys, &mp);
  if (mp.memoryTypeCount == 0 || mp.memoryTypeCount > 32) return ~0u;
  for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
    if ((bits >> i & 1) && (mp.memoryTypes[i].propertyFlags & want) == want && !(mp.memoryTypes[i].propertyFlags & avoid)) return i;
  for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
    if ((bits >> i & 1) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
  return ~0u;
}

bool Moteur::make_img(Img& im, VkFormat f, uint32_t w, uint32_t h, uint32_t d, VkImageUsageFlags u) {
  im = {}; im.fmt = f; im.w = w; im.h = h; im.d = d; im.is3d = d > 0;
  VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; ci.imageType = d ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D; ci.format = f;
  ci.extent = {w, h, d ? d : 1}; ci.mipLevels = 1; ci.arrayLayers = 1; ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL;
  ci.usage = u; ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (CreateImage(g_.dev, &ci, nullptr, &im.img) != VK_SUCCESS) return fail("vkCreateImage");
  VkMemoryRequirements mr{}; GetImageMemReq(g_.dev, im.img, &mr);
  uint32_t mt = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
  if (mt == ~0u) { DestroyImage(g_.dev, im.img, nullptr); im = {}; return fail("no device-local memory type"); }
  VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = mr.size; ai.memoryTypeIndex = mt;
  if (AllocMem(g_.dev, &ai, nullptr, &im.mem) != VK_SUCCESS) { DestroyImage(g_.dev, im.img, nullptr); im = {}; return fail("vkAllocateMemory (out of VRAM?)"); }
  if (BindImageMem(g_.dev, im.img, im.mem, 0) != VK_SUCCESS) return fail("vkBindImageMemory");
  VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image = im.img; vi.viewType = d ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
  vi.format = f; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (CreateView(g_.dev, &vi, nullptr, &im.view) != VK_SUCCESS) return fail("vkCreateImageView");
  vram_bytes += mr.size; return true;
}

bool Moteur::tex(int i, VkFormat f, uint32_t w, uint32_t h, uint32_t d) {
  if (t_[i].img) retire(t_[i]);
  return make_img(t_[i], f, w, h, d, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
}

// The GPU may still read an image for a few frames: destroy it 32 frames later (the D3D12 mod's `tombe`).
void Moteur::retire(Img& im) { tombs_.push_back({32, im, 0}); im = {}; }
void Moteur::sweep() {
  for (size_t i = 0; i < tombs_.size();) {
    if (--tombs_[i].frames <= 0) { auto& t = tombs_[i].img; if (t.view) DestroyView(g_.dev, t.view, nullptr); if (t.img) DestroyImage(g_.dev, t.img, nullptr); if (t.mem) FreeMem(g_.dev, t.mem, nullptr); tombs_.erase(tombs_.begin() + i); }
    else i++;
  }
  for (size_t i = 0; i < view_tombs_.size();) {
    if (--view_tombs_[i].first <= 0) { DestroyView(g_.dev, view_tombs_[i].second, nullptr); view_tombs_.erase(view_tombs_.begin() + i); } else i++;
  }
}
}  // namespace fumee

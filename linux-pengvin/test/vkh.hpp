// Minimal Vulkan helpers for the headless harness (linked straight to libvulkan; PengVIn-like device features).
#pragma once
#include <vulkan/vulkan.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

struct Vk {
  VkInstance inst = 0; VkPhysicalDevice phys = 0; VkDevice dev = 0; VkQueue q = 0; uint32_t qf = 0; VkCommandPool pool = 0;
  VkDebugUtilsMessengerEXT msgr = 0; bool validation = false; float tsPeriod = 1; std::string devname;
};
inline std::vector<std::string> g_val; inline int g_val_err = 0, g_val_warn = 0;
inline VKAPI_ATTR VkBool32 VKAPI_CALL dbg_cb(VkDebugUtilsMessageSeverityFlagBitsEXT sev, VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* d, void*) {
  if (sev & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) g_val_err++; else if (sev & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) g_val_warn++; else return VK_FALSE;
  if (g_val.size() < 60) g_val.push_back(std::string(sev & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT ? "ERROR " : "WARN ") + d->pMessage);
  return VK_FALSE;
}
#define VKC(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { fprintf(stderr, "%s failed: %d\n", #x, r_); exit(2); } } while (0)
inline void vk_start(Vk& v, bool want_validation) {
  uint32_t n = 0; vkEnumerateInstanceLayerProperties(&n, nullptr); std::vector<VkLayerProperties> lp(n); vkEnumerateInstanceLayerProperties(&n, lp.data());
  const char* layer = "VK_LAYER_KHRONOS_validation"; for (auto& l : lp) if (!strcmp(l.layerName, layer)) v.validation = want_validation;
  VkApplicationInfo ai{VK_STRUCTURE_TYPE_APPLICATION_INFO}; ai.apiVersion = VK_API_VERSION_1_3;
  const char* ext[] = {VK_EXT_DEBUG_UTILS_EXTENSION_NAME};
  VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ci.pApplicationInfo = &ai;
  if (v.validation) { ci.enabledLayerCount = 1; ci.ppEnabledLayerNames = &layer; ci.enabledExtensionCount = 1; ci.ppEnabledExtensionNames = ext; }
  VKC(vkCreateInstance(&ci, nullptr, &v.inst));
  if (v.validation) {
    auto f = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(v.inst, "vkCreateDebugUtilsMessengerEXT");
    VkDebugUtilsMessengerCreateInfoEXT mi{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    mi.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT;
    mi.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT; mi.pfnUserCallback = dbg_cb;
    VKC(f(v.inst, &mi, nullptr, &v.msgr));
  }
  uint32_t pn = 0; vkEnumeratePhysicalDevices(v.inst, &pn, nullptr); std::vector<VkPhysicalDevice> pd(pn); vkEnumeratePhysicalDevices(v.inst, &pn, pd.data());
  for (auto p : pd) { VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(p, &pp); if (!v.phys || pp.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) { v.phys = p; v.tsPeriod = pp.limits.timestampPeriod; v.devname = pp.deviceName; } }
  uint32_t qn = 0; vkGetPhysicalDeviceQueueFamilyProperties(v.phys, &qn, nullptr); std::vector<VkQueueFamilyProperties> qp(qn); vkGetPhysicalDeviceQueueFamilyProperties(v.phys, &qn, qp.data());
  for (uint32_t i = 0; i < qn; i++) if ((qp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && (qp[i].queueFlags & VK_QUEUE_COMPUTE_BIT)) { v.qf = i; break; }
  float pr = 1; VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; qi.queueFamilyIndex = v.qf; qi.queueCount = 1; qi.pQueuePriorities = &pr;
  VkPhysicalDeviceFeatures f{}; f.shaderStorageImageExtendedFormats = f.shaderStorageImageReadWithoutFormat = f.shaderStorageImageWriteWithoutFormat = f.robustBufferAccess = VK_TRUE;  // what PengVIn enables
  VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; di.queueCreateInfoCount = 1; di.pQueueCreateInfos = &qi; di.pEnabledFeatures = &f;
  VKC(vkCreateDevice(v.phys, &di, nullptr, &v.dev)); vkGetDeviceQueue(v.dev, v.qf, 0, &v.q);
  VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; cp.queueFamilyIndex = v.qf; cp.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  VKC(vkCreateCommandPool(v.dev, &cp, nullptr, &v.pool));
}
struct Mem { VkDeviceMemory m = 0; void* map = nullptr; };
inline uint32_t mtype(Vk& v, uint32_t bits, VkMemoryPropertyFlags want) {
  VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(v.phys, &mp);
  for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits >> i & 1) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
  fprintf(stderr, "no memory type\n"); exit(2);
}
inline VkBuffer mkbuf(Vk& v, size_t size, VkBufferUsageFlags u, Mem& m) {
  VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = size; bi.usage = u; VkBuffer b; VKC(vkCreateBuffer(v.dev, &bi, nullptr, &b));
  VkMemoryRequirements r; vkGetBufferMemoryRequirements(v.dev, b, &r);
  VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = r.size; ai.memoryTypeIndex = mtype(v, r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  VKC(vkAllocateMemory(v.dev, &ai, nullptr, &m.m)); VKC(vkBindBufferMemory(v.dev, b, m.m, 0)); VKC(vkMapMemory(v.dev, m.m, 0, VK_WHOLE_SIZE, 0, &m.map)); return b;
}
inline VkImage mkimg(Vk& v, VkFormat f, uint32_t w, uint32_t h, VkImageUsageFlags u, Mem& m) {
  VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; ci.imageType = VK_IMAGE_TYPE_2D; ci.format = f; ci.extent = {w, h, 1}; ci.mipLevels = ci.arrayLayers = 1;
  ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL; ci.usage = u; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED; VkImage im; VKC(vkCreateImage(v.dev, &ci, nullptr, &im));
  VkMemoryRequirements r; vkGetImageMemoryRequirements(v.dev, im, &r);
  VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = r.size; ai.memoryTypeIndex = mtype(v, r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  VKC(vkAllocateMemory(v.dev, &ai, nullptr, &m.m)); VKC(vkBindImageMemory(v.dev, im, m.m, 0)); return im;
}
inline void to_general(Vk& v, VkCommandBuffer c, VkImage im, VkImageAspectFlags a) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; b.newLayout = VK_IMAGE_LAYOUT_GENERAL; b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.image = im;
  b.subresourceRange = {a, 0, 1, 0, 1}; b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}
inline void full_barrier(VkCommandBuffer c) {
  VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER}; b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &b, 0, nullptr, 0, nullptr);
}

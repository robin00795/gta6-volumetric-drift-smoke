// Volumetric drift smoke engine (Vulkan compute). Port of rendu.hpp ("Moteur", D3D12) from the Windows mod.
// Records compute + barriers only into a command buffer it is lent; never changes the layout of the title's images (GENERAL).
#pragma once
#include <vulkan/vulkan_core.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <algorithm>
#include <string>
#include <vector>

namespace fumee {
struct V { float x = 0, y = 0, z = 0; };
inline V operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V operator*(V a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float len(V a) { return std::sqrt(dot(a, a)); }
struct F4 {
  float x = 0, y = 0, z = 0, w = 0;
  F4() = default;
  F4(float a, float b, float c, float d) : x(a), y(b), z(c), w(d) {}
  F4(V v, float d = 0) : x(v.x), y(v.y), z(v.z), w(d) {}
};
// Same names and defaults as the .ini and the Cyberpunk version.
struct Reglages {
  float EmissionRate = 1.5f, SourceWidth = .85f, SourceLength = .85f, MaturationSeconds = .6f, MovingEmission = 1.25f,
        SourcePulse = .18f, WheelSwirl = 1.4f, WheelRadius = .38f, WheelSwirlWidth = .3f, WheelWake = 1, Buoyancy = 1.1f,
        HeatLifetime = 2, UpperStart = .8f, UpperTransition = 1.6f, UpperLift = .4f, LowerTurbulence = .55f,
        UpperTurbulence = 1.35f, TurbulenceScale = 1, MotionSpeed = 1, Vorticity = 1, LowerHalfLife = 4.2f,
        UpperHalfLife = 1.6f, AirDrag = 1, WindX = 0, WindY = 0, TrafficStrength = 1, SmokeOpacity = 1.25f,
        SmokeBrightness = 1, ShadowStrength = 1.2f, BillowContrast = 1, UpperErosion = .06f, DetailScale = 1.05f,
        DetailStrength = 1, FarStepScale = 1, RenderDistance = 80, FineRaySteps = 112;
};
static_assert(sizeof(Reglages) == 36 * 4);
// The constant buffer; offsets are checked against the SPIR-V reflection by test/check_layout.py.
struct alignas(16) Const {
  F4 P[14], PrevWheel[4], WheelAct, Traffic[24];
  V VolO; float SimDelta; V VolPrev; float SimYaw; V TrailO; float Time; V TrailPrev; float AmbK;
  V BMin; float TrafficCount; V BMax; float Reset;
  float LowW, LowH, FullW, FullH, DepthA, DepthB, PrevValid, Debug;
  V LightDir; float SurfaceSoftness; Reglages R; V Tint; float TintSuivi;
  float BurnJet, AmbGain, Young = .05f, Image = 0; F4 Roule, Caisse;
};
struct Voiture { V centre, droite, avant, vitesse; float demiLarg = .95f, demiLong = 2.3f, demiHaut = .55f; };
struct Scene { bool valide = false; float dt = 0; Voiture moi; float sol = 0; std::array<V, 4> roue{}; std::array<float, 4> glisse{}; std::vector<Voiture> autres; };
struct Camera { V pos, droite, haut, avant; float px = 1, py = 1; float a = 0, b = 0; }; // z = a / (depth - b)
struct Options {
  float resolution = .667f, chauffe = 1.8f, courbe = 1.25f, veille = 20, teinte = .3f, douceur = .16f, jet = 6.5f,
        gain = 8.5f, montee = .55f, naissante = .05f, roulement = 1, caisse = 1;
  bool debug = false; V lumiere{-.4f, -.3f, .85f}; V couleur{1, 1, 1};
};
// Texel formats of the images the host lends. kRgba16f copies back through vkCmdCopyImage; the 32-bit ones need storage.
enum class ColourFmt { Rgba16f = VK_FORMAT_R16G16B16A16_SFLOAT, B10G11R11 = VK_FORMAT_B10G11R11_UFLOAT_PACK32, E5B9G9R9 = VK_FORMAT_E5B9G9R9_UFLOAT_PACK32 };
enum class DepthFmt { D32 = VK_FORMAT_D32_SFLOAT, R32 = VK_FORMAT_R32_SFLOAT, D32S8 = VK_FORMAT_D32_SFLOAT_S8_UINT };

struct Gpu { // what the host gives us
  VkInstance inst = nullptr; VkPhysicalDevice phys = nullptr; VkDevice dev = nullptr;
  PFN_vkGetDeviceProcAddr gdpa = nullptr;
  PFN_vkGetPhysicalDeviceMemoryProperties memprops = nullptr;
  PFN_vkGetPhysicalDeviceFormatProperties fmtprops = nullptr;
};
struct Targets { // one frame's images
  VkImage colour = 0, depth = 0; uint32_t w = 0, h = 0;
  ColourFmt cfmt = ColourFmt::Rgba16f; DepthFmt dfmt = DepthFmt::D32; bool colourStorage = false;
};

class Moteur {
 public:
  enum { VEL, ADV, CURL, FORCED, DIV, PA, PB, MA, MB, PRED, TA, TB, OCC, OCCF, LIGHT, NOISE, LOW, LOWZ, AMB, COPIE, NB };
  enum Pass { Advect, Curl, Confine, Diverge, Clear1, Jacobi, Project, Predict, Transport, TrailStep, OccTrail, OccFine, Noise, Light, Ambient, MarchCS, Compose, ComposeOut, NP };
  static constexpr uint32_t RING = 16, SETS = 64;
  Reglages reg; Options opt; uint32_t iter = 24; std::string erreur;
  uint64_t vram_bytes = 0;

  ~Moteur() = default;
  bool init(const Gpu& g);           // any thread, never inside the hook: builds pipelines, buffers, 3D images
  bool prepare(const Scene& s, const Camera& cam, uint32_t W, uint32_t H, bool need_copy); // CPU only; false: nothing to draw
  bool record(VkCommandBuffer cmd, const Targets& t); // compute + copy-back; false on failure
  uint64_t frames() const { return frame_; }

 private:
  struct Img { VkImage img = 0; VkDeviceMemory mem = 0; VkImageView view = 0; VkFormat fmt = VK_FORMAT_UNDEFINED; uint32_t w = 0, h = 0, d = 0; bool is3d = false; bool fresh = true; };
  struct Srv { VkImageView v[18]; };
  struct Tomb { int frames; Img img; VkImageView view1 = 0; };
  Gpu g_{}; bool ok_ = false;
  // device functions
  PFN_vkCreateImage CreateImage = 0; PFN_vkDestroyImage DestroyImage = 0; PFN_vkGetImageMemoryRequirements GetImageMemReq = 0;
  PFN_vkAllocateMemory AllocMem = 0; PFN_vkFreeMemory FreeMem = 0; PFN_vkBindImageMemory BindImageMem = 0;
  PFN_vkCreateImageView CreateView = 0; PFN_vkDestroyImageView DestroyView = 0;
  PFN_vkCreateBuffer CreateBuffer = 0; PFN_vkGetBufferMemoryRequirements GetBufMemReq = 0; PFN_vkBindBufferMemory BindBufMem = 0;
  PFN_vkMapMemory MapMem = 0; PFN_vkCreateShaderModule CreateShader = 0; PFN_vkDestroyShaderModule DestroyShader = 0;
  PFN_vkCreateDescriptorSetLayout CreateDsl = 0; PFN_vkCreatePipelineLayout CreatePl = 0; PFN_vkCreateComputePipelines CreateCp = 0;
  PFN_vkCreateSampler CreateSampler = 0; PFN_vkCreateDescriptorPool CreatePool = 0; PFN_vkResetDescriptorPool ResetPool = 0;
  PFN_vkAllocateDescriptorSets AllocSets = 0; PFN_vkUpdateDescriptorSets UpdateSets = 0;
  PFN_vkCmdBindPipeline CmdBindPipe = 0; PFN_vkCmdBindDescriptorSets CmdBindSets = 0; PFN_vkCmdDispatch CmdDispatch = 0;
  PFN_vkCmdPipelineBarrier CmdBarrier = 0; PFN_vkCmdCopyImage CmdCopyImage = 0;
  template <class F> bool load(F& f, const char* n) { f = (F)g_.gdpa(g_.dev, n); if (!f) { erreur = std::string("missing ") + n; return false; } return true; }
  bool fail(const std::string& w) { erreur = w; ok_ = false; return false; }

  uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags avoid = 0) const;
  bool tex(int i, VkFormat f, uint32_t w, uint32_t h, uint32_t d);
  bool make_img(Img& im, VkFormat f, uint32_t w, uint32_t h, uint32_t d, VkImageUsageFlags u);
  void retire(Img& im);
  void sweep();
  VkImageView colour_view(VkImage im, VkFormat f, bool depthAspect);
  Srv lectures(int mat, int trail, bool pPing, VkImageView scene, VkImageView depth) const;
  void passe(VkCommandBuffer c, Pass p, const Srv& s, std::initializer_list<int> out, uint32_t x, uint32_t y, uint32_t z, VkImageView ext = 0);
  void barrier(VkCommandBuffer c) const;
  int M(bool prec) const { return (mPing != prec) ? MB : MA; }
  int T(bool prec) const { return (tPing != prec) ? TB : TA; }
  void simule(VkCommandBuffer c, bool avance, VkImageView scene, VkImageView depth);
  static float snap(float v, float p) { return std::floor(v / p) * p; }

  VkDescriptorSetLayout dsl_ = 0; VkPipelineLayout pl_ = 0; VkPipeline pso_[NP]{}; VkSampler samp_[2]{};
  VkDescriptorPool pools_[RING]{}; VkBuffer ubo_ = 0; VkDeviceMemory ubo_mem_ = 0; uint8_t* ubo_map_ = nullptr;
  uint32_t ring_ = 0, ubo_off_ = 0; VkDescriptorPool cur_pool_ = 0;
  Img t_[NB]{}; std::vector<Tomb> tombs_; std::vector<std::pair<int, VkImageView>> view_tombs_;
  bool advance_ = false, bruit_ = false, mPing = false, tPing = false, pPing = false, reset_ = true, copy_alloc_ = false;
  uint32_t fw_ = 0, fh_ = 0, lw_ = 0, lh_ = 0; uint64_t frame_ = 0; VkFormat copy_fmt_ = VK_FORMAT_UNDEFINED;
  Const c_{}; double temps_ = 0, dernier_ = -1e9; V vo_{}, to_{}; V avantPrec_{0, 1, 0};
  std::array<float, 4> chaleur_{}, lisse_{}; uint32_t image_ = 0; float phase_ = 0; std::array<V, 4> rouePrec_{}; bool precOk_ = false;
  struct Pt { V p; double t; }; std::vector<Pt> piste_;
};
}  // namespace fumee

// SPDX-License-Identifier: GPL-3.0-or-later
//
// Frame generation (LSFG) at the present, over third_party/lsfg-deko3d with a shader cache made from
// the player's own Lossless.dll by the settings app (O2N_LSFG_CACHE_DIR). The generator class is
// blacklight_reswitch's (lsfg_present.cpp, after colosia-nx / Cemu-nx), without exceptions. It runs on a
// queue of its own, so nothing the game's queue has bound changes. NVN service thread only.
#include <switch.h>
#include <deko3d.h>
#include <lsfg/backend/binding.hpp>
#include <lsfg/backend/cache_load.hpp>
#include <lsfg/backend/layout.hpp>
#include <lsfg/backend/schedule.hpp>
#include <lsfg/common/cache_format.hpp>
#include <lsfg/common/cache_store.hpp>
#include <lsfg/common/dksh.hpp>
#include <lsfg/common/error.hpp>
#include <lsfg/common/image_graph.hpp>
#include <sys/stat.h>
#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <vector>
#include "o2n/config.h"
#include "o2n/fg.h"

extern "C" DkMemBlock o2n_nvn_memblock(const DkMemBlockMaker *mm);

namespace {

namespace backend = ::lsfg::backend;
namespace graph = ::lsfg::graph;

__attribute__((format(printf, 1, 2))) void Log(const char *fmt, ...) {
  char line[400];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof(line), fmt, ap);
  va_end(ap);
  o2n_fg_log(line);
}
bool Err(const std::string &why) {
  Log("unavailable: %s (real frames only)", why.c_str());
  return false;
}
std::string Name(::lsfg::ErrorCode code) { return std::string(::lsfg::error_name(code)); }

std::vector<std::string> CacheDirectories(bool performance) {
  return {std::string(O2N_LSFG_CACHE_DIR) + (performance ? "/Performance" : "/Quality")};
}
uint32_t AlignUp(uint32_t v, uint32_t a) { return (v + a - 1) & ~(a - 1); }

constexpr uint32_t kDescriptorSize = sizeof(DkImageDescriptor);
static_assert(sizeof(DkImageDescriptor) == sizeof(DkSamplerDescriptor));
static_assert(backend::uniform_buffer_stride % DK_UNIFORM_BUF_ALIGNMENT == 0);
static_assert(backend::max_texture_slots <= DK_NUM_TEXTURE_BINDINGS);
static_assert(backend::max_storage_slots <= DK_NUM_IMAGE_BINDINGS);
constexpr uint64_t kMemoryBudget = 128ull * 1024 * 1024;  // Cemu-nx's
constexpr uint8_t kHazardRead = 1, kHazardWritten = 2;
constexpr uint32_t kSlices = 4, kSliceSize = 256 * 1024;  // command memory: one slice per present, fenced




struct Block {
  DkMemBlock block = nullptr;
  Block() = default;
  Block(DkDevice dev, uint32_t size, uint32_t flags) {
    DkMemBlockMaker m;
    dkMemBlockMakerDefaults(&m, dev, AlignUp(std::max<uint32_t>(size, 1), DK_MEMBLOCK_ALIGNMENT));
    m.flags = flags;
    block = o2n_nvn_memblock(&m);
  }
  ~Block() {
    if (block)
      dkMemBlockDestroy(block);
  }
  Block(const Block &) = delete;
  Block &operator=(const Block &) = delete;
  bool ok() const { return block != nullptr; }
  void *cpu() const { return dkMemBlockGetCpuAddr(block); }
  DkGpuAddr gpu() const { return dkMemBlockGetGpuAddr(block); }
};

DkImageFormat FormatOf(graph::Format format) {
  switch (format) {
    case graph::Format::rgba8: return DkImageFormat_RGBA8_Unorm;
    case graph::Format::r8: return DkImageFormat_R8_Unorm;
    case graph::Format::rgba16f: return DkImageFormat_RGBA16_Float;
  }
  return DkImageFormat_None;
}

void DescribeSampler(uint32_t index, DkSampler *sampler) {
  dkSamplerDefaults(sampler);
  sampler->minFilter = DkFilter_Linear;
  sampler->magFilter = DkFilter_Linear;
  sampler->mipFilter = DkMipFilter_Linear;
  const bool edge = index == uint32_t(graph::Sampler::edge) || index == backend::introduced_sampler;
  for (DkWrapMode &mode : sampler->wrapMode)
    mode = edge ? DkWrapMode_ClampToEdge : DkWrapMode_ClampToBorder;
  if (index == uint32_t(graph::Sampler::border_white))
    for (auto &channel : sampler->borderColor)
      channel.value_f = 1.0f;
}

// An RGBA8 image of its own (history: blitted into, sampled; generated: written by the chain, blitted out).
struct OwnImage {
  std::unique_ptr<Block> memory;
  DkImageLayout layout{};
  DkImage image{};
  uint32_t w = 0, h = 0;
  OwnImage(DkDevice dev, uint32_t width, uint32_t height, DkImageFormat format = DkImageFormat_RGBA8_Unorm)
      : w(width), h(height) {
    DkImageLayoutMaker m;
    dkImageLayoutMakerDefaults(&m, dev);
    m.flags = DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine |
              (format == DkImageFormat_RGBA8_Unorm ? uint32_t(DkImageFlags_UsageLoadStore) : 0u);
    m.format = format;
    m.dimensions[0] = width;
    m.dimensions[1] = height;
    dkImageLayoutInitialize(&layout, &m);
    memory = std::make_unique<Block>(dev, uint32_t(dkImageLayoutGetSize(&layout)),
                                     DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image | DkMemBlockFlags_ZeroFillInit);
    if (memory->ok())
      dkImageInitialize(&image, &layout, memory->block, 0);
  }
};

class FrameGen {
 public:
  FrameGen(DkDevice dev, uint32_t width, uint32_t height) : device_(dev), w_(width), h_(height) {}

  bool Init(uint32_t flow, bool performance, uint32_t generated_frames) {
    const uint32_t width = w_, height = h_;
    config_.performance = performance;
    config_.generated_frames = std::clamp(generated_frames, 1u, graph::max_generated_frames);
    config_.flow_numerator = 1;
    config_.flow_denominator = flow >= 3 ? 4u : flow >= 2 ? 2u : 1u;

    {
      auto code = ::lsfg::ErrorCode{};
      std::string tried;
      bool read = false;
      for (const std::string &dir : CacheDirectories(performance)) {
        code = ::lsfg::cache::read(dir.c_str(), cache_);
        if (::lsfg::succeeded(code)) {
          Log("shader cache from %s", dir.c_str());
          read = true;
          break;
        }
        tried += (tried.empty() ? "" : ", ") + dir;
      }
      if (!read)
        return Err("shader cache not readable (" + Name(code) + "): the settings app makes it from your own Lossless.dll (tried " +
             tried + ")");
    }
    if (const auto code = graph::build(config_, cache_.graph); !::lsfg::succeeded(code))
      return Err("no chain for this configuration (" + Name(code) + ")");
    ::lsfg::cache::describe(cache_.header, cache_.graph);
    {
      std::vector<::lsfg::cache::PassEntry> passes;
      std::vector<::lsfg::cache::SlotEntry> slots;
      for (const auto &pass : cache_.passes) {
        auto entry = pass.entry;
        entry.slot_first = uint32_t(slots.size());
        passes.push_back(entry);
        slots.insert(slots.end(), pass.slots.begin(), pass.slots.end());
      }
      if (const auto code = ::lsfg::cache::validate(cache_.header, passes, slots, cache_.graph); !::lsfg::succeeded(code))
        return Err("the prepared shaders do not fit this configuration (" + Name(code) + ")");
    }
    if (const auto code = backend::schedule(cache_.graph, schedule_); !::lsfg::succeeded(code))
      return Err("the chain cannot be scheduled (" + Name(code) + ")");
    if (schedule_.cycle == 0)
      return Err("an empty schedule");

    // The passes' code in one block.
    {
      std::vector<uint32_t> offsets;
      backend::Arena arena;
      for (const auto &pass : cache_.passes) {
        ::lsfg::dksh::FileHeader header;
        std::memcpy(&header, pass.dksh.data(), sizeof(header));
        offsets.push_back(arena.place(header.code_size, DK_SHADER_CODE_ALIGNMENT));
      }
      (void)arena.place(DK_SHADER_CODE_UNUSABLE_SIZE, 1);
      if (arena.overflowed())
        return Err("its shaders do not fit in one code block");
      code_ = std::make_unique<Block>(device_, uint32_t(arena.block_size()),
                                      DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code);
      if (!code_->ok())
        return Err("out of memory");
      auto *bytes = static_cast<uint8_t *>(code_->cpu());
      shaders_.assign(cache_.passes.size(), DkShader{});
      for (size_t i = 0; i < cache_.passes.size(); ++i) {
        const auto &pass = cache_.passes[i];
        ::lsfg::dksh::FileHeader header;
        std::memcpy(&header, pass.dksh.data(), sizeof(header));
        std::memcpy(bytes + offsets[i], pass.dksh.data() + header.control_size, header.code_size);
        DkShaderMaker maker;
        dkShaderMakerDefaults(&maker, code_->block, offsets[i]);
        maker.control = pass.dksh.data();
        dkShaderInitialize(&shaders_[i], &maker);
        ::lsfg::dksh::ComputeProgram program;
        if (::lsfg::succeeded(::lsfg::dksh::validate(
                std::span<const std::uint8_t>(pass.dksh.data(), pass.dksh.size()), program)))
          max_scratch_ = std::max(max_scratch_, program.per_warp_scratch_bytes);
        if (!dkShaderIsValid(&shaders_[i]))
          return Err("one of its shaders would not load");
      }
    }

    if (max_scratch_ > 4096)
      return Err("its shaders need " + std::to_string(max_scratch_) + " bytes of scratch a warp, the queue has 4096");
    const backend::Request request{
        .config = config_,
        .precision = ::lsfg::cache::Precision::high,
        .output = {width, height},
        .memory_budget_bytes = kMemoryBudget,
    };
    backend::Rejection why;
    if (!backend::accept(cache_, request, plan_, why))
      return Err("the chain cannot run at " + std::to_string(width) + "x" + std::to_string(height) + " (" +
           std::string(why.reason) + ")");
    if (const auto code = backend::describe(cache_.graph, layout_); !::lsfg::succeeded(code))
      return Err("its descriptors cannot be laid out (" + Name(code) + ")");
    for (uint32_t d = 0; d < cache_.graph.dispatches.size(); ++d)
      for (uint32_t phase = 0; phase < cache_.graph.dispatches[d].variant_count; ++phase) {
        backend::DispatchBinding binding;
        if (const auto code = backend::bind(cache_, plan_, layout_, d, phase, binding); !::lsfg::succeeded(code))
          return Err("dispatch " + std::to_string(d) + " cannot be bound (" + Name(code) + ")");
      }

    // The history and generated frames as images of their own, the rest one zero-filled block.
    const size_t count = plan_.images.size();
    std::vector<DkImageLayout> layouts(count);
    std::vector<uint32_t> offsets(count, 0);
    std::vector<bool> owned(count, false);
    images_.assign(count, DkImage{});
    chain_.assign(count, nullptr);
    backend::Arena arena;
    for (uint32_t i = 0; i < count; ++i) {
      const auto &image = plan_.images[i];
      if (image.role == graph::ImageRole::history || image.role == graph::ImageRole::generated) {
        auto made = std::make_unique<OwnImage>(device_, image.extent.width, image.extent.height);
        if (!made->memory->ok())
          return Err("out of memory");
        chain_[i] = &made->image;
        if (image.role == graph::ImageRole::history) {
          if (i >= graph::history_image_count)
            return Err("a history image out of place");
          history_[i] = std::move(made);
        } else {
          if (i != graph::history_image_count + generated_.size())
            return Err("a generated image out of place");
          generated_.push_back(std::move(made));
        }
        continue;
      }
      DkImageLayoutMaker maker;
      dkImageLayoutMakerDefaults(&maker, device_);
      // deko3d lays out 6..8 rows with one-gob tiles but describes the image with two (Cemu-nx's note).
      maker.flags = DkImageFlags_UsageLoadStore | (image.extent.height <= 8 ? DkImageFlags_CustomTileSize : 0u);
      maker.tileSize = DkTileSize_OneGob;
      maker.format = FormatOf(image.format);
      maker.dimensions[0] = image.extent.width;
      maker.dimensions[1] = image.extent.height;
      dkImageLayoutInitialize(&layouts[i], &maker);
      offsets[i] = arena.place(dkImageLayoutGetSize(&layouts[i]), dkImageLayoutGetAlignment(&layouts[i]));
      owned[i] = true;
    }
    if (!history_[0] || !history_[1] || generated_.size() != config_.generated_frames)
      return Err("unexpected history / output images");
    if (arena.overflowed())
      return Err("its images do not fit in one memory block");
    image_memory_ = std::make_unique<Block>(device_, uint32_t(arena.block_size()),
                                            DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image | DkMemBlockFlags_ZeroFillInit);
    if (!image_memory_->ok())
      return Err("out of memory");
    for (uint32_t i = 0; i < count; ++i)
      if (owned[i]) {
        dkImageInitialize(&images_[i], &layouts[i], image_memory_->block, offsets[i]);
        chain_[i] = &images_[i];
      }

    image_descriptors_ = layout_.image_descriptors;
    image_set_ = std::make_unique<Block>(device_, image_descriptors_ * kDescriptorSize,
                                         DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (!image_set_->ok())
      return Err("out of memory");
    sampler_set_ = std::make_unique<Block>(device_, backend::sampler_descriptor_count * kDescriptorSize,
                                           DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (!sampler_set_->ok())
      return Err("out of memory");
    auto *table = static_cast<uint8_t *>(image_set_->cpu());
    for (uint32_t i = 0; i < layout_.images.size(); ++i) {
      const auto &entry = layout_.images[i];
      if (i >= chain_.size() || !chain_[i])
        continue;
      DkImageView view;
      dkImageViewDefaults(&view, chain_[i]);
      if (entry.sampled != backend::no_descriptor)
        dkImageDescriptorInitialize(reinterpret_cast<DkImageDescriptor *>(table + entry.sampled * kDescriptorSize), &view,
                                    false, false);
      if (entry.storage != backend::no_descriptor)
        dkImageDescriptorInitialize(reinterpret_cast<DkImageDescriptor *>(table + entry.storage * kDescriptorSize), &view,
                                    true, false);
    }
    auto *samplers = static_cast<uint8_t *>(sampler_set_->cpu());
    for (uint32_t i = 0; i < backend::sampler_descriptor_count; ++i) {
      DkSampler sampler;
      DescribeSampler(i, &sampler);
      dkSamplerDescriptorInitialize(reinterpret_cast<DkSamplerDescriptor *>(samplers + i * kDescriptorSize), &sampler);
    }
    if (plan_.uniform_buffers) {
      uniforms_ = std::make_unique<Block>(device_, plan_.uniform_buffers * backend::uniform_buffer_stride,
                                          DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
      if (!uniforms_->ok())
        return Err("out of memory");
      auto *u = static_cast<uint8_t *>(uniforms_->cpu());
      for (uint32_t i = 0; i < plan_.uniform_buffers; ++i) {
        const graph::ConstantBuffer contents = graph::constant_buffer(i, config_);
        std::memcpy(u + i * backend::uniform_buffer_stride, &contents, sizeof(contents));
      }
    }
    hazards_.assign(cache_.graph.images.size(), 0);
    hazard_images_.reserve(cache_.graph.images.size());
    Log("ready %ux%u, %u MiB of its own images, scratch %u", width, height, unsigned(arena.used() >> 20), max_scratch_);
    return true;
  }

  const DkImage &Input() const { return history_[phase_ % graph::history_image_count]->image; }
  const DkImage &History(uint32_t i) const { return history_[i % graph::history_image_count]->image; }
  uint32_t Phase() const { return phase_; }
  const DkImage &Generated(uint32_t i) const { return generated_.at(i)->image; }
  uint32_t GeneratedCount() const { return uint32_t(generated_.size()); }
  uint32_t width() const { return w_; }
  uint32_t height() const { return h_; }
  uint32_t flow() const { return config_.flow_denominator; }
  bool performance() const { return config_.performance; }
  void Reset() { frames_since_reset_ = 0; }
  bool Ready() const { return frames_since_reset_ > schedule_.warmup_frames; }

  // The real frame is in Input(): every dispatch of the chain for this phase; true once the generated frames are valid.
  bool RecordInput(DkCmdBuf cmd) {
    dkCmdBufBindImageDescriptorSet(cmd, image_set_->gpu(), image_descriptors_);
    dkCmdBufBindSamplerDescriptorSet(cmd, sampler_set_->gpu(), backend::sampler_descriptor_count);
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    for (const uint32_t image : hazard_images_)
      hazards_[image] = 0;
    hazard_images_.clear();
    for (uint32_t d = 0; d < cache_.graph.dispatches.size(); ++d)
      if (!Record(cmd, d))
        return false;
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    phase_ = (phase_ + 1) % schedule_.cycle;
    ++frames_since_reset_;
    return Ready();
  }

 private:
  DkDevice device_;
  uint32_t w_, h_;
  graph::Config config_;
  ::lsfg::cache::Loaded cache_;
  backend::Schedule schedule_;
  backend::Plan plan_;
  backend::DescriptorLayout layout_;
  std::unique_ptr<Block> code_, image_memory_, image_set_, sampler_set_, uniforms_;
  std::vector<DkShader> shaders_;
  std::vector<DkImage> images_;
  std::vector<const DkImage *> chain_;
  std::array<std::unique_ptr<OwnImage>, 2> history_;
  std::vector<std::unique_ptr<OwnImage>> generated_;
  std::vector<uint8_t> hazards_;
  std::vector<uint32_t> hazard_images_;
  uint32_t image_descriptors_ = 0, phase_ = 0, frames_since_reset_ = 0;
  uint32_t max_scratch_ = 0;  // the passes' largest scratch a warp (the queue has 64 KB)

  void Barrier(DkCmdBuf cmd, uint32_t invalidate) {
    dkCmdBufBarrier(cmd, DkBarrier_Primitives, invalidate);
    for (const uint32_t image : hazard_images_)
      hazards_[image] = 0;
    hazard_images_.clear();
  }
  void Mark(uint32_t image, uint8_t hazard) {
    if (hazards_[image] == 0)
      hazard_images_.push_back(image);
    hazards_[image] |= hazard;
  }
  bool Record(DkCmdBuf cmd, uint32_t dispatch) {
    backend::DispatchBinding binding;
    if (const auto code = backend::bind(cache_, plan_, layout_, dispatch, phase_, binding); !::lsfg::succeeded(code))
      return Err("dispatch " + std::to_string(dispatch) + " cannot be bound (" + Name(code) + ")");
    bool wait = false;
    uint32_t invalidate = 0;
    for (uint32_t i = 0; i < binding.texture_count; ++i)
      if (hazards_[binding.textures[i].image] & kHazardWritten) {
        wait = true;
        invalidate |= DkInvalidateFlags_Image;
      }
    for (uint32_t i = 0; i < binding.storage_count; ++i)
      if (hazards_[binding.storages[i].image] != 0)
        wait = true;
    if (wait)
      Barrier(cmd, invalidate);
    for (uint32_t i = 0; i < binding.texture_count; ++i)
      Mark(binding.textures[i].image, kHazardRead);
    for (uint32_t i = 0; i < binding.storage_count; ++i)
      Mark(binding.storages[i].image, kHazardWritten);
    const DkShader *shader = &shaders_[binding.pass];
    dkCmdBufBindShaders(cmd, DkStageFlag_Compute, &shader, 1);
    std::array<DkResHandle, backend::max_texture_slots> textures{};
    uint32_t texture_slots = 0;
    for (uint32_t i = 0; i < binding.texture_count; ++i) {
      const auto &t = binding.textures[i];
      textures[t.slot] = dkMakeTextureHandle(t.descriptor, t.sampler);
      texture_slots = std::max(texture_slots, t.slot + 1);
    }
    if (texture_slots)
      dkCmdBufBindTextures(cmd, DkStage_Compute, 0, textures.data(), texture_slots);
    std::array<DkResHandle, backend::max_storage_slots> storages{};
    uint32_t storage_slots = 0;
    for (uint32_t i = 0; i < binding.storage_count; ++i) {
      const auto &st = binding.storages[i];
      storages[st.slot] = dkMakeImageHandle(st.descriptor);
      storage_slots = std::max(storage_slots, st.slot + 1);
    }
    if (storage_slots)
      dkCmdBufBindImages(cmd, DkStage_Compute, 0, storages.data(), storage_slots);
    if (binding.uniform_slot != backend::no_slot)
      dkCmdBufBindUniformBuffer(cmd, DkStage_Compute, binding.uniform_slot,
                                uniforms_->gpu() + binding.uniform_buffer * backend::uniform_buffer_stride,
                                backend::uniform_buffer_stride);
    dkCmdBufDispatchCompute(cmd, binding.groups_x, binding.groups_y, 1);
    return true;
  }
};



// The counter: "shown  real" in big digits, then one to three marks for the mode (30, 25, 20).
constexpr uint32_t kLabelW = 124, kLabelH = 20, kLabelSlot = (kLabelW * kLabelH * 4 + 511) & ~511u;

void DrawCounter(uint32_t *px, int mode, int shown, int real) {
  static const uint8_t kDigits[10][7] = {
      {14, 17, 19, 21, 25, 17, 14}, {4, 12, 4, 4, 4, 4, 14},      {14, 17, 1, 2, 4, 8, 31},
      {31, 2, 4, 2, 1, 17, 14},     {2, 6, 10, 18, 31, 2, 2},     {31, 16, 30, 1, 1, 17, 14},
      {6, 8, 16, 30, 17, 17, 14},   {31, 1, 2, 4, 8, 8, 8},       {14, 17, 17, 14, 17, 17, 14},
      {14, 17, 17, 15, 1, 2, 12}};
  auto fill = [px](uint32_t x, uint32_t y, uint32_t fw, uint32_t fh, uint32_t colour) {
    for (uint32_t r = y; r < y + fh; r++)
      for (uint32_t c = x; c < x + fw; c++)
        px[r * kLabelW + c] = colour;
  };
  auto number = [&](uint32_t x, int value, uint32_t colour) {
    const int v = value > 99 ? 99 : value < 0 ? 0 : value;
    const int digit[2] = {v / 10, v % 10};
    for (int d = 0; d < 2; d++)
      for (uint32_t row = 0; row < 7; row++)
        for (uint32_t col = 0; col < 5; col++)
          if (kDigits[digit[d]][row] & (16u >> col))
            fill(x + uint32_t(d) * 12u + col * 2u, 3u + row * 2u, 2, 2, colour);
  };
  fill(0, 0, kLabelW, kLabelH, 0xFF101010u);
  number(5, shown, 0xFF40FF40u);  // bytes R, G, B, A: green
  number(45, real, 0xFFFFFFFFu);
  for (int n = 0; n < mode; n++)
    fill(83u + uint32_t(n) * 12u, 6, 8, 8, 0xFF40FF40u);
}

struct State {
  DkQueue queue = nullptr;
  DkCmdBuf cmd = nullptr;
  std::unique_ptr<Block> commands, stamps, label;
  DkFence fences[kSlices]{};
  bool used[kSlices]{};
  uint32_t slice = 0;
  std::unique_ptr<FrameGen> gen;
  std::unique_ptr<OwnImage> real, made;
  uint32_t img_w = 0, img_h = 0, gpu_us = 0;
  bool failed = false;
} g;

void Blit(DkCmdBuf cmd, const DkImage &src, uint32_t sw, uint32_t sh, const DkImage &dst, uint32_t dw, uint32_t dh) {
  DkImageView sv, dv;
  dkImageViewDefaults(&sv, &src);
  dkImageViewDefaults(&dv, &dst);
  const DkImageRect sr{0, 0, 0, sw, sh, 1}, dr{0, 0, 0, dw, dh, 1};
  dkCmdBufBlitImage(cmd, &sv, &sr, &dv, &dr, (sw == dw && sh == dh) ? 0u : uint32_t(DkBlitFlag_FilterLinear), 0);
}

bool Setup(DkDevice dev) {
  if (g.queue)
    return true;
  g.commands = std::make_unique<Block>(dev, kSlices * kSliceSize,
                                       DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
  g.label = std::make_unique<Block>(dev, kSlices * kLabelSlot, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
  g.stamps = std::make_unique<Block>(dev, kSlices * 32u, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
  if (!g.commands->ok() || !g.stamps->ok() || !g.label->ok())
    return Err("out of memory (commands)");
  std::memset(g.stamps->cpu(), 0, kSlices * 32u);
  DkCmdBufMaker cm;
  dkCmdBufMakerDefaults(&cm, dev);
  g.cmd = dkCmdBufCreate(&cm);
  DkQueueMaker qm;
  dkQueueMakerDefaults(&qm, dev);
  qm.flags = DkQueueFlags_Graphics | DkQueueFlags_Compute | DkQueueFlags_MediumPrio | DkQueueFlags_DisableZcull;
  qm.perWarpScratchMemorySize = 4096; // the passes need 2048
  g.queue = g.cmd ? dkQueueCreate(&qm) : nullptr;
  if (!g.queue)
    return Err("no queue");
  return true;
}

}  // namespace

extern "C" bool o2n_fg_images(DkDevice dev, uint32_t img_w, uint32_t img_h, const DkImage **real,
                              const DkImage **made) {
  if (g.failed)
    return false;
  if (!g.real || g.img_w != img_w || g.img_h != img_h) {
    if (g.queue)
      dkQueueWaitIdle(g.queue);
    g.real = std::make_unique<OwnImage>(dev, img_w, img_h);
    g.made = std::make_unique<OwnImage>(dev, img_w, img_h);
    if (!g.real->memory->ok() || !g.made->memory->ok()) {
      g.real.reset();
      g.made.reset();
      g.failed = true;
      return Err("out of memory (display images)");
    }
    g.img_w = img_w;
    g.img_h = img_h;
  }
  *real = &g.real->image;
  *made = &g.made->image;
  return true;
}

extern "C" int o2n_fg_run(DkDevice dev, uint32_t w, uint32_t h, int mode, int shown_fps, int real_fps, const DkFence *before, DkFence *done) {
  if (g.failed || !g.real || !Setup(dev)) {
    g.failed = true;
    return -1;
  }
  uint32_t gw = w, gh = h;
  if (gh > 720) {
    gw = (w * 720 / h) & ~1u;
    gh = 720;
  }
  if (g.gen && (g.gen->width() != gw || g.gen->height() != gh)) {
    dkQueueWaitIdle(g.queue);
    g.gen.reset();
  }
  if (!g.gen) {
    auto gen = std::make_unique<FrameGen>(dev, gw, gh);
    if (!gen->Init(4, true, 1)) {
      g.failed = true;
      return -1;
    }
    g.gen = std::move(gen);
  }
  const uint32_t i = g.slice++ % kSlices;
  volatile uint64_t *ts = reinterpret_cast<volatile uint64_t *>(static_cast<uint8_t *>(g.stamps->cpu()) + i * 32u);
  if (g.used[i]) {
    dkFenceWait(&g.fences[i], -1);
    if (ts[3] > ts[1])
      g.gpu_us = uint32_t((ts[3] - ts[1]) * 625 / 384 / 1000);  // GPU ticks (384/625 ns) to us
  }
  dkCmdBufClear(g.cmd);
  dkCmdBufAddMemory(g.cmd, g.commands->block, i * kSliceSize, kSliceSize);
  dkCmdBufWaitFence(g.cmd, const_cast<DkFence *>(before));
  dkCmdBufReportCounter(g.cmd, DkCounter_Timestamp, g.stamps->gpu() + i * 32u);
  dkCmdBufBarrier(g.cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
  // The frame counter (mode 0: hidden), into the picture before it enters the generator (both pictures then
  // carry it).
  if (mode > 0) {
    DrawCounter(reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(g.label->cpu()) + i * kLabelSlot), mode, shown_fps,
                real_fps);
    DkImageView rv;
    dkImageViewDefaults(&rv, &g.real->image);
    const DkCopyBuf from{g.label->gpu() + i * kLabelSlot, 0, 0};
    const DkImageRect at{8, 8, 0, kLabelW, kLabelH, 1};
    dkCmdBufCopyBufferToImage(g.cmd, &from, &rv, &at, 0);
    dkCmdBufBarrier(g.cmd, DkBarrier_Full, DkInvalidateFlags_Image);
  }
  Blit(g.cmd, g.real->image, w, h, g.gen->Input(), gw, gh);
  const bool ready = g.gen->RecordInput(g.cmd);
  if (ready)
    Blit(g.cmd, g.gen->Generated(0), gw, gh, g.made->image, w, h);
  dkCmdBufBarrier(g.cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
  dkCmdBufReportCounter(g.cmd, DkCounter_Timestamp, g.stamps->gpu() + i * 32u + 16);
  dkCmdBufSignalFence(g.cmd, done, true);
  dkCmdBufSignalFence(g.cmd, &g.fences[i], false);
  g.used[i] = true;
  dkQueueSubmitCommands(g.queue, dkCmdBufFinishList(g.cmd));
  dkQueueFlush(g.queue);
  return ready ? 1 : 0;
}

extern "C" void o2n_fg_reset(void) {
  if (g.gen)
    g.gen->Reset();
}
extern "C" void o2n_fg_failed(void) { g.failed = true; }
extern "C" uint32_t o2n_fg_gpu_us(void) { return g.gpu_us; }

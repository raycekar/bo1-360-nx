/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

// Disable warnings about unused parameters for kernel functions
#pragma GCC diagnostic ignored "-Wunused-parameter"

#include <algorithm>
#include <cmath>
#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>
#include <string>

#include <rex/cvar.h>
#include <rex/graphics/pipeline/texture/info.h>
#include <rex/graphics/register_file.h>
#include <rex/graphics/video_mode_util.h>
#include <rex/graphics/xenos.h>
#include <rex/kernel/xboxkrnl/private.h>
#include <rex/kernel/xboxkrnl/rtl.h>
#include <rex/kernel/xboxkrnl/video.h>
#include <rex/logging.h>
#include <rex/hook.h>
#include <rex/types.h>
#include <rex/runtime.h>
#include <rex/system/export_resolver.h>
#include <rex/system/guest_swap_hook.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xtypes.h>
#include <rex/system/thread_state.h>
#include <rex/system/xthread.h>
#include <rex/ui/flags.h>
#include <fmt/format.h>

#if REX_PLATFORM_WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>
#endif

namespace {
// Display gamma type: 0 - linear, 1 - sRGB (CRT), 2 - BT.709 (HDTV), 3 - power
constexpr uint32_t kDisplayGammaType = 2;
// Display gamma power (used with gamma type 3)
constexpr double kDisplayGammaPower = 2.22222233;

uint32_t GetConfiguredVideoModeWidth() {
  int32_t configured_width = REXCVAR_GET(video_mode_width);
  if (!rex::cvar::HasNonDefaultValue("video_mode_width")) {
    if (rex::cvar::HasNonDefaultValue("window_width") && REXCVAR_GET(window_width) > 0) {
      configured_width = REXCVAR_GET(window_width);
    } else {
      int32_t preset_width = 0;
      int32_t preset_height = 0;
      if (rex::graphics::video_mode_util::TryGetResolutionPresetFromCVar(preset_width,
                                                                         preset_height)) {
        configured_width = preset_width;
      }
    }
  }
  return uint32_t(std::clamp(configured_width, 640, 0x0FFF));
}

uint32_t GetConfiguredVideoModeHeight() {
  int32_t configured_height = REXCVAR_GET(video_mode_height);
  if (!rex::cvar::HasNonDefaultValue("video_mode_height")) {
    if (rex::cvar::HasNonDefaultValue("window_height") && REXCVAR_GET(window_height) > 0) {
      configured_height = REXCVAR_GET(window_height);
    } else {
      int32_t preset_width = 0;
      int32_t preset_height = 0;
      if (rex::graphics::video_mode_util::TryGetResolutionPresetFromCVar(preset_width,
                                                                         preset_height)) {
        configured_height = preset_height;
      }
    }
  }
  return uint32_t(std::clamp(configured_height, 480, 0x0FFF));
}

float GetConfiguredVideoModeRefreshRate() {
  double refresh_rate_hz = std::clamp(REXCVAR_GET(video_mode_refresh_rate), 24.0, 240.0);
  return float(refresh_rate_hz);
}

void WarnNoGpuEmulation(const char* export_name, std::atomic<bool>& warned) {
  if (!warned.exchange(true)) {
    REXKRNL_WARN("{}: no GPU emulation loaded (gpu_plugin not set); call ignored", export_name);
  }
}
}  // namespace

REXCVAR_DEFINE_BOOL(log_guest_profile, true, "Log",
                    "Every 10 s, log where the guest threads spend their time: the return address (lr) of each "
                    "guest thread, sampled about 1000 times a second (map the addresses with tools/crash_triage.py)");
REXCVAR_DEFINE_BOOL(log_host_profile, false, "Log",
                    "Every 10 s, log the hottest host functions of the guest threads (instruction pointer sampled "
                    "about 500 times a second, named through the PDB beside the exe). For performance work.");
REXCVAR_DEFINE_STRING(log_host_profile_thread, "", "Log",
                      "With log_host_profile: list only this thread's functions (label as logged, e.g. t3)");
REXCVAR_DEFINE_BOOL(log_host_profile_lines, false, "Log",
                    "With log_host_profile: count by source line (file:line) instead of by function");
REXCVAR_DEFINE_INT32(log_host_profile_callers, 0, "Log",
                     "With log_host_profile and log_host_profile_thread: also name this many callers (0-3) of each "
                     "sample of that thread, from the unwind tables");
REXCVAR_DEFINE_BOOL(log_frame_stats, true, "Log",
                    "Every 10 s, log the guest frame rate (frames, fps, average and worst frame time)");

namespace rex::kernel::xboxkrnl {
using namespace rex::system;

REX_EXPORT_STUB(__imp__VdBlockUntilGUIIdle);
REX_EXPORT_STUB(__imp__VdDisplayFatalError);
REX_EXPORT_STUB(__imp__VdEnableClosedCaption);
REX_EXPORT_STUB(__imp__VdEnableDisablePowerSavingMode);
REX_EXPORT_STUB(__imp__VdGenerateGPUCSCCoefficients);
REX_EXPORT_STUB(__imp__VdGetClosedCaptionReadyStatus);
REX_EXPORT_STUB(__imp__VdGetDisplayModeOverride);
REX_EXPORT_STUB(__imp__VdInitializeScaler);
REX_EXPORT_STUB(__imp__VdQuerySystemCommandBuffer);
REX_EXPORT_STUB(__imp__VdReadDVERegisterUlong);
REX_EXPORT_STUB(__imp__VdReadWriteHSIOCalibrationFlag);
REX_EXPORT_STUB(__imp__VdRegisterGraphicsNotification);
REX_EXPORT_STUB(__imp__VdRegisterXamGraphicsNotification);
REX_EXPORT_STUB(__imp__VdSendClosedCaptionData);
REX_EXPORT_STUB(__imp__VdSetCGMSOption);
REX_EXPORT_STUB(__imp__VdSetColorProfileAdjustment);
REX_EXPORT_STUB(__imp__VdSetCscMatricesOverride);
REX_EXPORT_STUB(__imp__VdSetHDCPOption);
REX_EXPORT_STUB(__imp__VdSetMacrovisionOption);
REX_EXPORT_STUB(__imp__VdSetSystemCommandBuffer);
REX_EXPORT_STUB(__imp__VdSetWSSData);
REX_EXPORT_STUB(__imp__VdSetWSSOption);
REX_EXPORT_STUB(__imp__VdTurnDisplayOff);
REX_EXPORT_STUB(__imp__VdTurnDisplayOn);
REX_EXPORT_STUB(__imp__VdWriteDVERegisterUlong);
REX_EXPORT_STUB(__imp__VdInitializeEDRAM);
REX_EXPORT_STUB(__imp__VdReadEEDIDBlock);
REX_EXPORT_STUB(__imp__VdEnumerateVideoModes);
REX_EXPORT_STUB(__imp__VdEnableHDCP);
REX_EXPORT_STUB(__imp__VdRegisterHDCPNotification);
REX_EXPORT_STUB(__imp__VdGetDisplayDiscoveryData);
REX_EXPORT_STUB(__imp__VdStartDisplayDiscovery);
REX_EXPORT_STUB(__imp__VdSetHDCPRevocationList);
REX_EXPORT_STUB(__imp__VdEnableWMAProOverHDMI);
REX_EXPORT_STUB(__imp__VdQueryRealVideoMode);
REX_EXPORT_STUB(__imp__VdSetCGMSState);
REX_EXPORT_STUB(__imp__VdSetSCMSState);
REX_EXPORT_STUB(__imp__VdGetOption);
REX_EXPORT_STUB(__imp__VdSetOption);
REX_EXPORT_STUB(__imp__VdQueryVideoCapabilities);
REX_EXPORT_STUB(__imp__VdGet3dVideoFormat);
REX_EXPORT_STUB(__imp__VdGetWSS2Data);
REX_EXPORT_STUB(__imp__VdSet3dVideoFormat);
REX_EXPORT_STUB(__imp__VdSetWSS2Data);
REX_EXPORT_STUB(__imp__VdSetStudioRGBMode);

// https://web.archive.org/web/20150805074003/https://www.tweakoz.com/orkid/
// http://www.tweakoz.com/orkid/dox/d3/d52/xb360init_8cpp_source.html
// https://github.com/Free60Project/xenosfb/
// https://github.com/Free60Project/xenosfb/blob/master/src/xe.h
// https://github.com/gligli/libxemit
// https://web.archive.org/web/20090428095215/https://msdn.microsoft.com/en-us/library/bb313877.aspx
// https://web.archive.org/web/20100423054747/https://msdn.microsoft.com/en-us/library/bb313961.aspx
// https://web.archive.org/web/20100423054747/https://msdn.microsoft.com/en-us/library/bb313878.aspx
// https://web.archive.org/web/20090510235238/https://msdn.microsoft.com/en-us/library/bb313942.aspx
// https://svn.dd-wrt.com/browser/src/linux/universal/linux-3.8/drivers/gpu/drm/radeon/radeon_ring.c?rev=21595
// https://www.microsoft.com/en-za/download/details.aspx?id=5313 -- "Stripped
// Down Direct3D: Xbox 360 Command Buffer and Resource Management"

void VdGetCurrentDisplayGamma_entry(mapped_u32 type_ptr, mapped_f32 power_ptr) {
  // 1 - sRGB.
  // 2 - TV (BT.709).
  // 3 - use the power written to *power_ptr.
  // Anything else - linear.
  // Used in D3D SetGammaRamp/SetPWLGamma to adjust the ramp for the display.
  *type_ptr = kDisplayGammaType;
  *power_ptr = float(kDisplayGammaPower);
}

struct X_D3DPRIVATE_RECT {
  rex::be<uint32_t> x1;  // 0x0
  rex::be<uint32_t> y1;  // 0x4
  rex::be<uint32_t> x2;  // 0x8
  rex::be<uint32_t> y2;  // 0xC
};
static_assert_size(X_D3DPRIVATE_RECT, 0x10);

struct X_D3DFILTER_PARAMETERS {
  rex::be<float> nyquist;         // 0x0
  rex::be<float> flicker_filter;  // 0x4
  rex::be<float> beta;            // 0x8
};
static_assert_size(X_D3DFILTER_PARAMETERS, 0xC);

struct X_D3DPRIVATE_SCALER_PARAMETERS {
  X_D3DPRIVATE_RECT scaler_source_rect;                 // 0x0
  rex::be<uint32_t> scaled_output_width;                // 0x10
  rex::be<uint32_t> scaled_output_height;               // 0x14
  rex::be<uint32_t> vertical_filter_type;               // 0x18
  X_D3DFILTER_PARAMETERS vertical_filter_parameters;    // 0x1C
  rex::be<uint32_t> horizontal_filter_type;             // 0x28
  X_D3DFILTER_PARAMETERS horizontal_filter_parameters;  // 0x2C
};
static_assert_size(X_D3DPRIVATE_SCALER_PARAMETERS, 0x38);

struct X_DISPLAY_INFO {
  rex::be<uint16_t> front_buffer_width;              // 0x0
  rex::be<uint16_t> front_buffer_height;             // 0x2
  uint8_t front_buffer_color_format;                 // 0x4
  uint8_t front_buffer_pixel_format;                 // 0x5
  X_D3DPRIVATE_SCALER_PARAMETERS scaler_parameters;  // 0x8
  rex::be<uint16_t> display_window_overscan_left;    // 0x40
  rex::be<uint16_t> display_window_overscan_top;     // 0x42
  rex::be<uint16_t> display_window_overscan_right;   // 0x44
  rex::be<uint16_t> display_window_overscan_bottom;  // 0x46
  rex::be<uint16_t> display_width;                   // 0x48
  rex::be<uint16_t> display_height;                  // 0x4A
  rex::be<float> display_refresh_rate;               // 0x4C
  rex::be<uint32_t> display_interlaced;              // 0x50
  uint8_t display_color_format;                      // 0x54
  rex::be<uint16_t> actual_display_width;            // 0x56
};
static_assert_size(X_DISPLAY_INFO, 0x58);

void VdGetCurrentDisplayInformation_entry(ppc_ptr_t<X_DISPLAY_INFO> display_info) {
  X_VIDEO_MODE mode;
  VdQueryVideoMode(&mode);
  display_info.Zero();
  display_info->front_buffer_width = (uint16_t)mode.display_width;
  display_info->front_buffer_height = (uint16_t)mode.display_height;

  display_info->scaler_parameters.scaler_source_rect.x2 = mode.display_width;
  display_info->scaler_parameters.scaler_source_rect.y2 = mode.display_height;
  display_info->scaler_parameters.scaled_output_width = mode.display_width;
  display_info->scaler_parameters.scaled_output_height = mode.display_height;
  display_info->scaler_parameters.horizontal_filter_type = 1;
  display_info->scaler_parameters.vertical_filter_type = 1;

  uint16_t overscan_x = uint16_t(uint32_t(mode.display_width) / 4);
  uint16_t overscan_y = uint16_t(uint32_t(mode.display_height) / 4);
  display_info->display_window_overscan_left = overscan_x;
  display_info->display_window_overscan_top = overscan_y;
  display_info->display_window_overscan_right = overscan_x;
  display_info->display_window_overscan_bottom = overscan_y;
  display_info->display_width = (uint16_t)mode.display_width;
  display_info->display_height = (uint16_t)mode.display_height;
  display_info->display_refresh_rate = mode.refresh_rate;
  display_info->actual_display_width = (uint16_t)mode.display_width;
}

void VdQueryVideoMode(X_VIDEO_MODE* video_mode) {
  // Exposed as CVARs so the guest can observe custom display settings.
  uint32_t display_width = GetConfiguredVideoModeWidth();
  uint32_t display_height = GetConfiguredVideoModeHeight();
  float refresh_rate_hz = GetConfiguredVideoModeRefreshRate();

  std::memset(video_mode, 0, sizeof(X_VIDEO_MODE));
  video_mode->display_width = display_width;
  video_mode->display_height = display_height;
  video_mode->is_interlaced = 0;
  video_mode->is_widescreen = display_width * 3 >= display_height * 4;
  video_mode->is_hi_def = display_width >= 1280 || display_height >= 720;
  video_mode->refresh_rate = refresh_rate_hz;
  video_mode->video_standard = 1;  // NTSC
  video_mode->unknown_0x8a = 0x4A;
  video_mode->unknown_0x01 = 0x01;
}

void VdQueryVideoMode_entry(ppc_ptr_t<X_VIDEO_MODE> video_mode) {
  VdQueryVideoMode(video_mode);
}

u32 VdQueryVideoFlags_entry() {
  X_VIDEO_MODE mode;
  VdQueryVideoMode(&mode);

  uint32_t flags = 0;
  flags |= mode.is_widescreen ? 1 : 0;
  flags |= mode.display_width >= 1024 ? 2 : 0;
  flags |= mode.display_width >= 1920 ? 4 : 0;

  return flags;
}

u32 VdSetDisplayMode_entry(u32 flags) {
  // Often 0x40000000.

  // 0?ccf000 00000000 00000000 000000r0

  // r: 0x00000002 |     1
  // f: 0x08000000 |    27
  // c: 0x30000000 | 28-29
  // ?: 0x40000000 |    30

  // r: 1 = Resolution is 720x480 or 720x576
  // f: 1 = Texture format is k_2_10_10_10 or k_2_10_10_10_AS_16_16_16_16
  // c: Color space (0 = RGB, 1 = ?, 2 = ?)
  // ?: (always set?)

  return 0;
}

u32 VdSetDisplayModeOverride_entry(u32 unk0, u32 unk1, f64 refresh_rate, u32 unk3, u32 unk4) {
  // refresh_rate = 0, 50, 59.9, etc.
  return 0;
}

u32 VdInitializeEngines_entry(u32 unk0, u32 callback, mapped_void arg, mapped_u32 pfp_ptr,
                              mapped_u32 me_ptr) {
  // r3 = 0x4F810000
  // r4 = function ptr (cleanup callback?)
  // r5 = function arg
  // r6 = PFP Microcode
  // r7 = ME Microcode
  return 1;
}

void VdShutdownEngines_entry() {
  // Ignored for now.
  // Games seem to call an Initialize/Shutdown pair to query info, then
  // re-initialize.
}

u32 VdGetGraphicsAsicID_entry() {
  // Games compare for < 0x10 and do VdInitializeEDRAM, else other
  // (retrain/etc).
  return 0x11;
}

u32 VdEnableDisableClockGating_entry(u32 enabled) {
  // Ignored, as it really doesn't matter.
  return 0;
}

void VdSetGraphicsInterruptCallback_entry(u32 callback, mapped_void user_data) {
  // callback takes 2 params
  // r3 = bool 0/1 - 0 is normal interrupt, 1 is some acquire/lock mumble
  // r4 = user_data (r4 of VdSetGraphicsInterruptCallback)
  auto* graphics_system = REX_KERNEL_STATE()->emulator()->graphics_system();
  if (!graphics_system) {
    static std::atomic<bool> warned{false};
    WarnNoGpuEmulation("VdSetGraphicsInterruptCallback", warned);
    return;
  }
  graphics_system->SetInterruptCallback(callback, user_data.guest_address());
}

void VdInitializeRingBuffer_entry(mapped_void ptr, i32 size_log2) {
  // r3 = result of MmGetPhysicalAddress
  // r4 = log2(size)
  // Buffer pointers are from MmAllocatePhysicalMemory with WRITE_COMBINE.
  auto* graphics_system = REX_KERNEL_STATE()->emulator()->graphics_system();
  if (!graphics_system) {
    static std::atomic<bool> warned{false};
    WarnNoGpuEmulation("VdInitializeRingBuffer", warned);
    return;
  }
  graphics_system->InitializeRingBuffer(ptr.guest_address(), size_log2);
}

void VdEnableRingBufferRPtrWriteBack_entry(mapped_void ptr, i32 block_size_log2) {
  // r4 = log2(block size), 6, usually --- <=19
  auto* graphics_system = REX_KERNEL_STATE()->emulator()->graphics_system();
  if (!graphics_system) {
    static std::atomic<bool> warned{false};
    WarnNoGpuEmulation("VdEnableRingBufferRPtrWriteBack", warned);
    return;
  }
  graphics_system->EnableReadPointerWriteBack(ptr.guest_address(), block_size_log2);
}

void VdGetSystemCommandBuffer_entry(mapped_void p0_ptr, mapped_void p1_ptr) {
  p0_ptr.Zero(0x94);
  memory::store_and_swap<uint32_t>(p0_ptr, 0xBEEF0000);
  memory::store_and_swap<uint32_t>(p1_ptr, 0xBEEF0001);
}

void VdSetSystemCommandBufferGpuIdentifierAddress_entry(mapped_void unk) {
  // r3 = 0x2B10(d3d?) + 8
}

// VdVerifyMEInitCommand
// r3
// r4 = 19
// no op?

u32 VdInitializeScalerCommandBuffer_entry(
    u32 scaler_source_xy,                                      // ((uint16_t)y << 16) | (uint16_t)x
    u32 scaler_source_wh,                                      // ((uint16_t)h << 16) | (uint16_t)w
    u32 scaled_output_xy,                                      // ((uint16_t)y << 16) | (uint16_t)x
    u32 scaled_output_wh,                                      // ((uint16_t)h << 16) | (uint16_t)w
    u32 front_buffer_wh,                                       // ((uint16_t)h << 16) | (uint16_t)w
    u32 vertical_filter_type,                                  // 7?
    ppc_ptr_t<X_D3DFILTER_PARAMETERS> vertical_filter_params,  //
    u32 horizontal_filter_type,                                // 7?
    ppc_ptr_t<X_D3DFILTER_PARAMETERS> horizontal_filter_params,  //
    mapped_void unk9,                                            //
    mapped_void dest_ptr,  // Points to the first 80000000h where the memcpy
                           // sources from.
    u32 dest_count         // Count in words.
) {
  // We could fake the commands here, but I'm not sure the game checks for
  // anything but success (non-zero ret).
  // For now, we just fill it with NOPs.
  auto dest = dest_ptr.as_array<uint32_t>();
  for (size_t i = 0; i < dest_count; ++i) {
    dest[i] = 0x80000000;
  }
  return (uint32_t)dest_count;
}

struct BufferScaling {
  rex::be<uint16_t> fb_width;
  rex::be<uint16_t> fb_height;
  rex::be<uint16_t> bb_width;
  rex::be<uint16_t> bb_height;
};
void AppendParam(string::StringBuffer* string_buffer, ppc_ptr_t<BufferScaling> param) {
  string_buffer->AppendFormat("{:08X}(scale {}x{} -> {}x{}))", param.guest_address(),
                              uint16_t(param->bb_width), uint16_t(param->bb_height),
                              uint16_t(param->fb_width), uint16_t(param->fb_height));
}

u32 VdCallGraphicsNotificationRoutines_entry(u32 unk0, ppc_ptr_t<BufferScaling> args_ptr) {
  assert_true(unk0 == 1);

  // TODO(benvanik): what does this mean, I forget:
  // callbacks get 0, r3, r4

  return 0;
}

u32 VdIsHSIOTrainingSucceeded_entry() {
  // BOOL return value
  return 1;
}

u32 VdPersistDisplay_entry(u32 unk0, mapped_u32 unk1_ptr) {
  // unk1_ptr needs to be populated with a pointer passed to
  // MmFreePhysicalMemory(1, *unk1_ptr).
  if (unk1_ptr) {
    auto heap = REX_KERNEL_MEMORY()->LookupHeapByType(true, 16 * 1024);
    uint32_t unk1_value;
    heap->Alloc(64, 32, memory::kMemoryAllocationReserve | memory::kMemoryAllocationCommit,
                memory::kMemoryProtectNoAccess, false, &unk1_value);
    *unk1_ptr = unk1_value;
  }

  return 1;
}

u32 VdRetrainEDRAMWorker_entry(u32 unk0) {
  return 0;
}

u32 VdRetrainEDRAM_entry(u32 unk0, u32 unk1, u32 unk2, u32 unk3, u32 unk4, u32 unk5) {
  return 0;
}

// Sampling profiler for PC test reports. The recompiled code sets ctx.lr before every call, so the lr of a guest
// thread names the function it is in (or, in a leaf, its caller). A host thread reads it about 1000 times a second
// (a racy read of one aligned word, harmless) and logs the 25 most frequent (thread, lr) pairs every 10 s. A thread
// that waits shows the lr of its wait call. Cost: one pass over the guest threads per millisecond.
static void GuestSamplerLoop() {
  using clock = std::chrono::steady_clock;
  std::vector<rex::system::object_ref<rex::system::XThread>> threads;
  std::unordered_map<uint64_t, uint32_t> counts;  // (thread id << 32) | lr
  std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> thread_info;  // id -> (start address, main)
  auto listed = clock::now() - std::chrono::seconds(10);
  auto window = clock::now();
  uint32_t passes = 0;
  for (;;) {
    const auto now = clock::now();
    if (now - listed >= std::chrono::seconds(1)) {
      threads = REX_KERNEL_OBJECTS()->GetObjectsByType<rex::system::XThread>();
      listed = now;
    }
    for (auto& t : threads) {
      if (!t || !t->is_guest_thread()) continue;
      auto* ts = t->thread_state();
      if (!ts || !ts->context()) continue;
      const uint32_t lr = static_cast<uint32_t>(ts->context()->lr);
      if (lr < 0x82000000u || lr >= 0x84000000u) continue;
      ++counts[(uint64_t(t->thread_id()) << 32) | lr];
      thread_info[t->thread_id()] = {t->creation_params()->start_address, t->main_thread() ? 1u : 0u};
    }
    ++passes;
    if (now - window >= std::chrono::seconds(10)) {
      std::vector<std::pair<uint64_t, uint32_t>> top(counts.begin(), counts.end());
      const size_t n = std::min<size_t>(25, top.size());
      std::partial_sort(top.begin(), top.begin() + n, top.end(),
                        [](const auto& a, const auto& b) { return a.second > b.second; });
      REXKRNL_INFO("[prof] {:.0f} s, {} passes over the guest threads; top {} (thread, lr):",
                   std::chrono::duration<double>(now - window).count(), passes, n);
      for (size_t i = 0; i < n; ++i) {
        const uint32_t id = uint32_t(top[i].first >> 32);
        const auto& info = thread_info[id];
        REXKRNL_INFO("[prof] {:5.1f}% t{:X} (start {:08X}{}) lr {:08X}", 100.0 * top[i].second / passes, id,
                     info.first, info.second ? " main" : "", uint32_t(top[i].first));
      }
      counts.clear();
      passes = 0;
      window = now;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

// Set by CountGuestFrame for a frame of 100 ms or more; the host sampler then logs what the threads did meanwhile.
static std::atomic<double> g_last_hitch_ms{0.0};

#if REX_PLATFORM_WIN32
// Host sampling profiler (log_host_profile): suspends each guest thread for a moment about 500 times a second, reads
// its instruction pointer and, every 10 s, logs the 30 hottest (thread, function) pairs. Functions are named through
// the PDB beside the exe (dbghelp), so recompiled code shows as sub_XXXXXXXX and runtime code by its C++ name. Unlike
// the lr sampler this sees leaf functions and time in native code (memcpy, the GPU, locks).
// log_host_profile_thread: an exact label ("t6"), or a prefix ending in '*' ("h*" = every host thread, whose ids
// change from run to run).
static bool ThreadLabelMatches(const std::string& label, const std::string& pattern) {
  if (pattern.empty()) return false;
  if (pattern.back() == '*') return label.compare(0, pattern.size() - 1, pattern, 0, pattern.size() - 1) == 0;
  return label == pattern;
}

static void HostSamplerLoop() {
  HMODULE dbghelp = LoadLibraryA("dbghelp.dll");
  if (!dbghelp) return;
  using SymInitializeFn = BOOL(WINAPI*)(HANDLE, PCSTR, BOOL);
  using SymFromAddrFn = BOOL(WINAPI*)(HANDLE, DWORD64, PDWORD64, void*);
  using SymSetOptionsFn = DWORD(WINAPI*)(DWORD);
  auto sym_init = reinterpret_cast<SymInitializeFn>(GetProcAddress(dbghelp, "SymInitialize"));
  auto sym_from_addr = reinterpret_cast<SymFromAddrFn>(GetProcAddress(dbghelp, "SymFromAddr"));
  auto sym_options = reinterpret_cast<SymSetOptionsFn>(GetProcAddress(dbghelp, "SymSetOptions"));
  using SymGetLineFn = BOOL(WINAPI*)(HANDLE, DWORD64, PDWORD, IMAGEHLP_LINE64*);
  auto sym_line = reinterpret_cast<SymGetLineFn>(GetProcAddress(dbghelp, "SymGetLineFromAddr64"));
  if (!sym_init || !sym_from_addr) return;
  if (sym_options) sym_options(0x00000002 /*SYMOPT_UNDNAME*/ | 0x00000004 /*SYMOPT_DEFERRED_LOADS*/);
  const HANDLE process = GetCurrentProcess();
  if (!sym_init(process, nullptr, TRUE)) return;

  using clock = std::chrono::steady_clock;
  std::vector<std::pair<uint32_t, HANDLE>> threads;  // host thread id, handle
  std::unordered_map<uint32_t, std::string> thread_labels;  // host id -> "tX" (guest) or "h<id>:<description>"
  std::vector<std::pair<uint32_t, uint64_t>> samples;
  std::vector<std::array<uint64_t, 3>> callers;  // per sample, log_host_profile_callers
  std::unordered_map<uint64_t, std::string> names;  // rip -> function
  std::unordered_map<std::string, uint32_t> counts;  // "tX name" -> samples
  std::deque<std::pair<std::chrono::steady_clock::time_point, std::string>> recent;  // last 1.5 s, for hitches
  std::unordered_map<uint32_t, uint64_t> cpu_at_window_start;  // host id -> kernel + user time (100 ns)
  auto listed = clock::now() - std::chrono::seconds(10);
  auto window = clock::now();
  uint32_t passes = 0;
  alignas(16) CONTEXT context;
  for (;;) {
    const auto now = clock::now();
    if (now - listed >= std::chrono::seconds(1)) {
      // Every thread of the process (guest threads and host ones: GPU command processor, audio, ...), by host id.
      for (auto& [id, handle] : threads) CloseHandle(handle);
      threads.clear();
      std::unordered_map<DWORD, uint32_t> guest_ids;
      for (auto& t : REX_KERNEL_OBJECTS()->GetObjectsByType<rex::system::XThread>()) {
        if (t && t->thread() && t->thread()->native_handle()) {
          guest_ids[GetThreadId(static_cast<HANDLE>(t->thread()->native_handle()))] = t->thread_id();
        }
      }
      HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
      if (snap != INVALID_HANDLE_VALUE) {
        THREADENTRY32 te = {};
        te.dwSize = sizeof(te);
        for (BOOL more = Thread32First(snap, &te); more; more = Thread32Next(snap, &te)) {
          if (te.th32OwnerProcessID != GetCurrentProcessId() || te.th32ThreadID == GetCurrentThreadId()) continue;
          HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION, FALSE,
                                te.th32ThreadID);
          if (!h) continue;
          std::string label;
          if (auto g = guest_ids.find(te.th32ThreadID); g != guest_ids.end()) {
            label = fmt::format("t{:X}", g->second);
          } else {
            PWSTR desc = nullptr;
            if (SUCCEEDED(GetThreadDescription(h, &desc)) && desc && *desc) {
              for (PWSTR p = desc; *p && label.size() < 24; ++p) label += char(*p < 128 ? *p : '?');
            }
            if (desc) LocalFree(desc);
            label = fmt::format("h{}{}{}", te.th32ThreadID, label.empty() ? "" : ":", label);
          }
          thread_labels[te.th32ThreadID] = label;
          threads.push_back({te.th32ThreadID, h});
        }
        CloseHandle(snap);
      }
      listed = now;
    }
    samples.clear();
    callers.clear();
    const uint32_t caller_depth = uint32_t(std::clamp(REXCVAR_GET(log_host_profile_callers), 0, 3));
    const std::string& only_thread = REXCVAR_GET(log_host_profile_thread);
    for (auto& [id, handle] : threads) {
      // Nothing that allocates or locks between suspend and resume (the thread may hold the heap lock).
      const bool unwind = caller_depth && ThreadLabelMatches(thread_labels[id], only_thread);
      if (SuspendThread(handle) == DWORD(-1)) continue;
      context.ContextFlags = unwind ? CONTEXT_FULL : CONTEXT_CONTROL;
      const bool ok = GetThreadContext(handle, &context) != 0;
      std::array<uint64_t, 3> chain = {};
      if (ok && unwind) {
        // Return addresses from the unwind tables (leaf functions without them: the address at rsp).
        CONTEXT walk = context;
        for (uint32_t d = 0; d < caller_depth; ++d) {
          DWORD64 image_base = 0;
          PRUNTIME_FUNCTION entry = RtlLookupFunctionEntry(walk.Rip, &image_base, nullptr);
          if (entry) {
            void* handler_data = nullptr;
            DWORD64 establisher = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, image_base, walk.Rip, entry, &walk, &handler_data, &establisher,
                             nullptr);
          } else {
            walk.Rip = *reinterpret_cast<const DWORD64*>(walk.Rsp);
            walk.Rsp += 8;
          }
          if (!walk.Rip) break;
          chain[d] = walk.Rip;
        }
      }
      ResumeThread(handle);
      if (ok) {
        samples.push_back({id, context.Rip});
        callers.push_back(chain);
      }
    }
    for (size_t sample_index = 0; sample_index < samples.size(); ++sample_index) {
      const uint32_t id = samples[sample_index].first;
      const uint64_t rip = samples[sample_index].second;
      auto it = names.find(rip);
      if (it == names.end()) {
        alignas(8) char buffer[sizeof(SYMBOL_INFO) + 256] = {};
        auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 255;
        DWORD64 displacement = 0;
        std::string name = sym_from_addr(process, rip, &displacement, symbol)
                               ? std::string(symbol->Name)
                               : fmt::format("{:016X}", rip);
        // Far from the nearest symbol (a module without a PDB, like a driver): name the module instead.
        if (displacement > 0x4000 || name.size() == 16) {
          HMODULE module = nullptr;
          wchar_t path[MAX_PATH] = {};
          if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                     GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                 reinterpret_cast<LPCWSTR>(rip), &module) &&
              GetModuleFileNameW(module, path, MAX_PATH)) {
            const wchar_t* file = path;
            for (const wchar_t* p = path; *p; ++p) {
              if (*p == L'/' || *p == L'\\') file = p + 1;
            }
            std::string module_name;
            for (const wchar_t* p = file; *p; ++p) module_name += char(*p < 128 ? *p : '?');
            name = fmt::format("[{}]", module_name);
          }
        }
        if (REXCVAR_GET(log_host_profile_lines) && sym_line) {
          // file:line from the line tables: for generated code the line shows the PowerPC instruction (comment).
          IMAGEHLP_LINE64 line = {};
          line.SizeOfStruct = sizeof(line);
          DWORD line_displacement = 0;
          if (sym_line(process, rip, &line_displacement, &line) && line.FileName) {
            const char* file = line.FileName;
            for (const char* p = line.FileName; *p; ++p) {
              if (*p == '/' || *p == '\\') file = p + 1;
            }
            name += fmt::format(" {}:{}", file, line.LineNumber);
          }
        }
        it = names.emplace(rip, std::move(name)).first;
      }
      std::string key = thread_labels[id] + " " + it->second;
      for (uint64_t caller : callers[sample_index]) {
        if (!caller) break;
        auto c = names.find(caller);
        if (c == names.end()) {
          alignas(8) char buffer[sizeof(SYMBOL_INFO) + 256] = {};
          auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
          symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
          symbol->MaxNameLen = 255;
          DWORD64 displacement = 0;
          std::string name = sym_from_addr(process, caller, &displacement, symbol)
                                 ? std::string(symbol->Name)
                                 : fmt::format("{:016X}", caller);
          if (sym_line) {
            IMAGEHLP_LINE64 line = {};
            line.SizeOfStruct = sizeof(line);
            DWORD line_displacement = 0;
            if (sym_line(process, caller, &line_displacement, &line) && line.FileName) {
              const char* file = line.FileName;
              for (const char* p = line.FileName; *p; ++p) {
                if (*p == '/' || *p == '\\') file = p + 1;
              }
              name += fmt::format(" {}:{}", file, line.LineNumber);
            }
          }
          c = names.emplace(caller, std::move(name)).first;
        }
        key += " <- " + c->second;
      }
      ++counts[key];
      recent.emplace_back(now, std::move(key));
    }
    ++passes;
    // Hitch attribution: what every thread did during the slow frame (waits included: who waited on what).
    while (!recent.empty() && now - recent.front().first > std::chrono::milliseconds(1500)) recent.pop_front();
    if (const double hitch_ms = g_last_hitch_ms.exchange(0.0); hitch_ms > 0.0) {
      const auto from = now - std::chrono::microseconds(int64_t((hitch_ms + 20.0) * 1000.0));
      std::unordered_map<std::string, uint32_t> during;
      uint32_t total = 0;
      for (auto& [t, key] : recent) {
        if (t < from) continue;
        ++total;
        // Idle waits only for the guest main thread and the GPU thread (what they wait on matters in a hitch).
        const bool idle = key.find("Wait") != std::string::npos || key.find("Delay") != std::string::npos ||
                          key.find("GetMessage") != std::string::npos ||
                          key.find("FsControlFile") != std::string::npos ||
                          key.find("RemoveIoCompletion") != std::string::npos;
        if (idle && key.rfind("t6 ", 0) != 0 && key.rfind("t3 ", 0) != 0) continue;
        ++during[key];
      }
      std::vector<std::pair<std::string, uint32_t>> top(during.begin(), during.end());
      const size_t n = std::min<size_t>(25, top.size());
      std::partial_sort(top.begin(), top.begin() + n, top.end(),
                        [](const auto& a, const auto& b) { return a.second > b.second; });
      REXKRNL_INFO("[hitch-prof] {:.0f} ms frame, {} samples; top {} (thread function):", hitch_ms, total, n);
      for (size_t i = 0; i < n; ++i) {
        REXKRNL_INFO("[hitch-prof] {:4} {}", top[i].second, top[i].first);
      }
    }
    if (now - window >= std::chrono::seconds(10)) {
      // Leave out time blocked in the OS (waits, sleeps, message loops): the list is about work.
      std::vector<std::pair<std::string, uint32_t>> top;
      for (auto& [key, count] : counts) {
        const auto fn = std::string_view(key).substr(key.find(' ') + 1);
        if (fn.find("Wait") != std::string_view::npos || fn.find("Delay") != std::string_view::npos ||
            fn.find("GetMessage") != std::string_view::npos || fn.find("FsControlFile") != std::string_view::npos ||
            fn.find("RemoveIoCompletion") != std::string_view::npos ||
            fn.find("ZwYieldExecution") != std::string_view::npos) {
          continue;
        }
        top.push_back({key, count});
      }
      // Busy share per thread (everything but OS waits), to spot the one thread that is the bottleneck.
      {
        std::unordered_map<std::string, uint32_t> per_thread;
        for (auto& [key, count] : top) per_thread[key.substr(0, key.find(' '))] += count;
        std::vector<std::pair<std::string, uint32_t>> threads_busy(per_thread.begin(), per_thread.end());
        std::sort(threads_busy.begin(), threads_busy.end(),
                  [](const auto& a, const auto& b) { return a.second > b.second; });
        std::string line;
        for (size_t i = 0; i < threads_busy.size() && i < 12; ++i) {
          line += fmt::format(" {} {:.0f}%", threads_busy[i].first, 100.0 * threads_busy[i].second / passes);
        }
        REXKRNL_INFO("[hprof] busy per thread:{}", line);
        // Real CPU time per thread (GetThreadTimes) over the window: tells spinning from blocking, which the sampled
        // instruction pointer alone cannot (a thread parked in ntdll looks the same either way).
        std::vector<std::pair<uint64_t, std::string>> cpu;
        for (auto& [id, handle] : threads) {
          FILETIME c, e, k, u;
          if (!GetThreadTimes(handle, &c, &e, &k, &u)) continue;
          const uint64_t t = (uint64_t(k.dwHighDateTime) << 32 | k.dwLowDateTime) +
                             (uint64_t(u.dwHighDateTime) << 32 | u.dwLowDateTime);
          auto [it, fresh] = cpu_at_window_start.try_emplace(id, t);
          if (!fresh && t > it->second) cpu.push_back({t - it->second, thread_labels[id]});
          it->second = t;
        }
        std::sort(cpu.begin(), cpu.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        const double window_100ns = std::chrono::duration<double>(now - window).count() * 1e7;
        line.clear();
        for (size_t i = 0; i < cpu.size() && i < 14; ++i) {
          line += fmt::format(" {} {:.0f}%", cpu[i].second, 100.0 * double(cpu[i].first) / window_100ns);
        }
        REXKRNL_INFO("[hprof] cpu per thread:{}", line);
      }
      if (const std::string only = REXCVAR_GET(log_host_profile_thread); !only.empty()) {
        std::erase_if(top, [&](const auto& e) { return !ThreadLabelMatches(e.first.substr(0, e.first.find(' ')), only); });
      }
      const size_t n = std::min<size_t>(40, top.size());
      std::partial_sort(top.begin(), top.begin() + n, top.end(),
                        [](const auto& a, const auto& b) { return a.second > b.second; });
      REXKRNL_INFO("[hprof] {} passes; top {} busy (thread function):", passes, n);
      for (size_t i = 0; i < n; ++i) {
        REXKRNL_INFO("[hprof] {:5.1f}% {}", 100.0 * top[i].second / passes, top[i].first);
      }
      counts.clear();
      passes = 0;
      window = now;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
}
#endif

// Guest frame rate for PC test reports: one log line every 10 s (frames, fps, average/worst frame time and frames over
// 33 ms). VdSwap is the guest's end of frame and runs on one thread. Off: log_frame_stats = false.
static void CountGuestFrame() {
  static bool sampler_started = false;
  if (!sampler_started) {
    sampler_started = true;
    if (REXCVAR_GET(log_guest_profile)) std::thread(GuestSamplerLoop).detach();
#if REX_PLATFORM_WIN32
    if (REXCVAR_GET(log_host_profile)) std::thread(HostSamplerLoop).detach();
#endif
  }
  if (!REXCVAR_GET(log_frame_stats)) return;
  using clock = std::chrono::steady_clock;
  static clock::time_point window_start = clock::now();
  static clock::time_point last = window_start;
  static uint32_t frames = 0;
  static uint32_t slow = 0;
  static double worst_ms = 0;
  // Pacing: spread of the frame times (standard deviation) and frames more than 2 ms off a 60 Hz frame. An even
  // 60 fps has both near 0; the same 60 fps alternating 12 / 22 ms (uneven pacing) has a large spread.
  static double sum_sq = 0;
  static uint32_t uneven = 0;
  const auto now = clock::now();
  const double ms = std::chrono::duration<double, std::milli>(now - last).count();
  last = now;
  ++frames;
  worst_ms = std::max(worst_ms, ms);
  if (ms > 33.4) ++slow;
  sum_sq += ms * ms;
  if (std::fabs(ms - 16.667) > 2.0) ++uneven;
  static bool started = false;
  if (ms >= 100.0 && started) {
    REXKRNL_WARN("[hitch] frame took {:.1f} ms", ms);
    g_last_hitch_ms.store(ms);
  }
  started = true;
  const double window_ms = std::chrono::duration<double, std::milli>(now - window_start).count();
  if (window_ms >= 10000.0) {
    const double mean = window_ms / frames;
    const double spread = std::sqrt(std::max(0.0, sum_sq / frames - mean * mean));
    REXKRNL_INFO(
        "[frames] {:.0f} s: {} frames, {:.1f} fps, average {:.1f} ms, worst {:.1f} ms, {} over 33 ms, "
        "spread {:.2f} ms, {} uneven",
        window_ms / 1000.0, frames, frames * 1000.0 / window_ms, mean, worst_ms, slow, spread, uneven);
    window_start = now;
    frames = 0;
    slow = 0;
    worst_ms = 0;
    sum_sq = 0;
    uneven = 0;
  }
}

static std::atomic<rex::system::GuestSwapHook> g_guest_swap_hook{nullptr};

void VdSwap_entry(mapped_void buffer_ptr,      // ptr into primary ringbuffer
                  mapped_void fetch_ptr,       // frontbuffer Direct3D 9 texture header fetch
                  mapped_void unk2,            // system writeback ptr
                  mapped_void unk3,            // buffer from VdGetSystemCommandBuffer
                  mapped_void unk4,            // from VdGetSystemCommandBuffer (0xBEEF0001)
                  mapped_u32 frontbuffer_ptr,  // ptr to frontbuffer address
                  mapped_u32 texture_format_ptr, mapped_u32 color_space_ptr, mapped_u32 width,
                  mapped_u32 height) {
  if (auto hook = g_guest_swap_hook.load(std::memory_order_acquire)) hook();
  CountGuestFrame();
  // All of these parameters are REQUIRED.
  assert(buffer_ptr);
  assert(fetch_ptr);
  assert(frontbuffer_ptr);
  assert(texture_format_ptr);
  assert(width);
  assert(height);

  namespace xenos = rex::graphics::xenos;

  xenos::xe_gpu_texture_fetch_t gpu_fetch;
  memory::copy_and_swap_32_unaligned(&gpu_fetch,
                                     reinterpret_cast<uint32_t*>(fetch_ptr.host_address()), 6);

  // The fetch constant passed is not a true GPU fetch constant, but rather, the
  // fetch constant stored in the Direct3D 9 texture header, which contains the
  // address in one of the virtual mappings of the physical memory rather than
  // the physical address itself. We're emulating swapping in the GPU subsystem,
  // which works with GPU memory addresses (physical addresses directly) from
  // proper fetch constants like ones used to bind textures to shaders, not CPU
  // MMU addresses, so translation from virtual to physical is needed.
  uint32_t frontbuffer_virtual_address = gpu_fetch.base_address << 12;
  assert_true(*frontbuffer_ptr == frontbuffer_virtual_address);
  uint32_t frontbuffer_physical_address =
      REX_KERNEL_MEMORY()->GetPhysicalAddress(frontbuffer_virtual_address);
  assert_true(frontbuffer_physical_address != UINT32_MAX);
  if (frontbuffer_physical_address == UINT32_MAX) {
    // Xenia-specific safety check.
    REXKRNL_ERROR("VdSwap: Invalid front buffer virtual address 0x{:08X}",
                  frontbuffer_virtual_address);
    return;
  }
  gpu_fetch.base_address = frontbuffer_physical_address >> 12;

  auto texture_format = rex::graphics::xenos::TextureFormat(texture_format_ptr.value());
  auto color_space = *color_space_ptr;
  assert_true(texture_format == rex::graphics::xenos::TextureFormat::k_8_8_8_8 ||
              texture_format == rex::graphics::xenos::TextureFormat::k_2_10_10_10_AS_16_16_16_16);
  assert_true(color_space == 0);  // RGB(0)
  assert_true(*width == 1 + gpu_fetch.size_2d.width);
  assert_true(*height == 1 + gpu_fetch.size_2d.height);

  // The caller seems to reserve 64 words (256b) in the primary ringbuffer
  // for this method to do what it needs. We just zero them out and send a
  // token value. It'd be nice to figure out what this is really doing so
  // that we could simulate it, though due to TCR I bet all games need to
  // use this method.
  buffer_ptr.Zero(64 * 4);

  uint32_t offset = 0;
  auto dwords = buffer_ptr.as_array<uint32_t>();

  // Write in the GPU texture fetch.
  dwords[offset++] =
      xenos::MakePacketType0(rex::graphics::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0, 6);
  dwords[offset++] = gpu_fetch.dword_0;
  dwords[offset++] = gpu_fetch.dword_1;
  dwords[offset++] = gpu_fetch.dword_2;
  dwords[offset++] = gpu_fetch.dword_3;
  dwords[offset++] = gpu_fetch.dword_4;
  dwords[offset++] = gpu_fetch.dword_5;

  dwords[offset++] = xenos::MakePacketType3(xenos::PM4_XE_SWAP, 4);
  dwords[offset++] = rex::graphics::xenos::kSwapSignature;
  dwords[offset++] = frontbuffer_physical_address;

  dwords[offset++] = *width;
  dwords[offset++] = *height;

  // Fill the rest of the buffer with NOP packets.
  for (uint32_t i = offset; i < 64; i++) {
    dwords[i] = xenos::MakePacketType2();
  }
}

void RegisterVideoExports(rex::runtime::ExportResolver* export_resolver,
                          KernelState* kernel_state) {
  auto memory = kernel_state->memory();

  // VdGlobalDevice (4b)
  // Pointer to a global D3D device. Games only seem to set this, so we don't
  // have to do anything. We may want to read it back later, though.
  uint32_t pVdGlobalDevice = memory->SystemHeapAlloc(4, 32, memory::kSystemHeapPhysical);
  export_resolver->SetVariableMapping("xboxkrnl.exe", 0x01BE, pVdGlobalDevice);
  memory::store_and_swap<uint32_t>(memory->TranslateVirtual(pVdGlobalDevice), 0);

  // VdGlobalXamDevice (4b)
  // Pointer to the XAM D3D device, which we don't have.
  uint32_t pVdGlobalXamDevice = memory->SystemHeapAlloc(4, 32, memory::kSystemHeapPhysical);
  export_resolver->SetVariableMapping("xboxkrnl.exe", 0x01BF, pVdGlobalXamDevice);
  memory::store_and_swap<uint32_t>(memory->TranslateVirtual(pVdGlobalXamDevice), 0);

  // VdGpuClockInMHz (4b)
  // GPU clock. Xenos is 500MHz. Hope nothing is relying on this timing...
  uint32_t pVdGpuClockInMHz = memory->SystemHeapAlloc(4, 32, memory::kSystemHeapPhysical);
  export_resolver->SetVariableMapping("xboxkrnl.exe", 0x01C0, pVdGpuClockInMHz);
  memory::store_and_swap<uint32_t>(memory->TranslateVirtual(pVdGpuClockInMHz), 500);

  // VdHSIOCalibrationLock (28b)
  // CriticalSection.
  uint32_t pVdHSIOCalibrationLock = memory->SystemHeapAlloc(28, 32, memory::kSystemHeapPhysical);
  export_resolver->SetVariableMapping("xboxkrnl.exe", 0x01C1, pVdHSIOCalibrationLock);
  auto hsio_lock = memory->TranslateVirtual<X_RTL_CRITICAL_SECTION*>(pVdHSIOCalibrationLock);
  xeRtlInitializeCriticalSectionAndSpinCount(hsio_lock, pVdHSIOCalibrationLock, 10000);
}

}  // namespace rex::kernel::xboxkrnl

void rex::system::SetGuestSwapHook(GuestSwapHook hook) {
  rex::kernel::xboxkrnl::g_guest_swap_hook.store(hook, std::memory_order_release);
}

REX_EXPORT(__imp__VdGetCurrentDisplayGamma, rex::kernel::xboxkrnl::VdGetCurrentDisplayGamma_entry)
REX_EXPORT(__imp__VdGetCurrentDisplayInformation,
           rex::kernel::xboxkrnl::VdGetCurrentDisplayInformation_entry)
REX_EXPORT(__imp__VdQueryVideoMode, rex::kernel::xboxkrnl::VdQueryVideoMode_entry)
REX_EXPORT(__imp__VdQueryVideoFlags, rex::kernel::xboxkrnl::VdQueryVideoFlags_entry)
REX_EXPORT(__imp__VdSetDisplayMode, rex::kernel::xboxkrnl::VdSetDisplayMode_entry)
REX_EXPORT(__imp__VdSetDisplayModeOverride, rex::kernel::xboxkrnl::VdSetDisplayModeOverride_entry)
REX_EXPORT(__imp__VdInitializeEngines, rex::kernel::xboxkrnl::VdInitializeEngines_entry)
REX_EXPORT(__imp__VdShutdownEngines, rex::kernel::xboxkrnl::VdShutdownEngines_entry)
REX_EXPORT(__imp__VdGetGraphicsAsicID, rex::kernel::xboxkrnl::VdGetGraphicsAsicID_entry)
REX_EXPORT(__imp__VdEnableDisableClockGating,
           rex::kernel::xboxkrnl::VdEnableDisableClockGating_entry)
REX_EXPORT(__imp__VdSetGraphicsInterruptCallback,
           rex::kernel::xboxkrnl::VdSetGraphicsInterruptCallback_entry)
REX_EXPORT(__imp__VdInitializeRingBuffer, rex::kernel::xboxkrnl::VdInitializeRingBuffer_entry)
REX_EXPORT(__imp__VdEnableRingBufferRPtrWriteBack,
           rex::kernel::xboxkrnl::VdEnableRingBufferRPtrWriteBack_entry)
REX_EXPORT(__imp__VdGetSystemCommandBuffer, rex::kernel::xboxkrnl::VdGetSystemCommandBuffer_entry)
REX_EXPORT(__imp__VdSetSystemCommandBufferGpuIdentifierAddress,
           rex::kernel::xboxkrnl::VdSetSystemCommandBufferGpuIdentifierAddress_entry)
REX_EXPORT(__imp__VdInitializeScalerCommandBuffer,
           rex::kernel::xboxkrnl::VdInitializeScalerCommandBuffer_entry)
REX_EXPORT(__imp__VdCallGraphicsNotificationRoutines,
           rex::kernel::xboxkrnl::VdCallGraphicsNotificationRoutines_entry)
REX_EXPORT(__imp__VdIsHSIOTrainingSucceeded, rex::kernel::xboxkrnl::VdIsHSIOTrainingSucceeded_entry)
REX_EXPORT(__imp__VdPersistDisplay, rex::kernel::xboxkrnl::VdPersistDisplay_entry)
REX_EXPORT(__imp__VdRetrainEDRAMWorker, rex::kernel::xboxkrnl::VdRetrainEDRAMWorker_entry)
REX_EXPORT(__imp__VdRetrainEDRAM, rex::kernel::xboxkrnl::VdRetrainEDRAM_entry)
REX_EXPORT(__imp__VdSwap, rex::kernel::xboxkrnl::VdSwap_entry)

/*
 * Copyright (C) 2026 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#define LOG_TAG "drmhwc"

#include "backend/sdm/SdmAtomicStateManager.h"

#include <optional>

#include "backend/sdm/SnapAllocHandle.h"
#include "backend/sdm/sdm_error.h"
#include "compositor/LayerData.h"
#include "compositor/LayerToPlaneJoiningPlan.h"
#include "hwc/HwcDisplay.h"
#include "utils/ColorUtil.h"
#include "utils/log.h"

#include <sdm_interface_factory_v2.h>

namespace android::drm_hwcomposer {

using sdm_error::ErrorToString;

namespace {
std::optional<sdm::SDMPowerMode> ToSdmPowerMode(
    HwcDisplay::PowerMode power_mode) {
  switch (power_mode) {
    case HwcDisplay::PowerMode::kOff:
      return sdm::SDMPowerMode::POWER_MODE_OFF;
    case HwcDisplay::PowerMode::kOn:
      return sdm::SDMPowerMode::POWER_MODE_ON;
    default:
      return std::nullopt;
  }
}

// The sdm_color_mode is the same value as the AIDL color mode. Check the range
// and convert it to the stronger enum type.
std::optional<ColorMode> ToColorMode(int32_t sdm_color_mode) {
  if (sdm_color_mode < static_cast<int32_t>(ColorMode::kNative) ||
      sdm_color_mode > static_cast<int32_t>(ColorMode::kDisplayBt2020)) {
    ALOGW("Got an out of range ColorMode: %d", sdm_color_mode);
    return std::nullopt;
  }
  return static_cast<ColorMode>(sdm_color_mode);
}
}  // namespace

SdmAtomicStateManager::SdmAtomicStateManager(

    uint64_t sdm_display_id, sdm::SDMDisplayLifeCycleIntf* lifecycle_intf,
    sdm::SDMDisplayDrawCycleIntf* draw_cycle_intf,
    sdm::SDMDisplaySettingsIntf* settings_intf)
    : sdm_display_id_(sdm_display_id),
      lifecycle_intf_(lifecycle_intf),
      draw_cycle_intf_(draw_cycle_intf),
      settings_intf_(settings_intf) {
  InitColorModes();

  // Disable SDM idle timeout mechanism. drmhwc has an idle timeout already,
  // and the SDM one seems to result in jank.
  auto display_error = settings_intf_->SetIdleTimeout(0);
  ALOGE_IF(display_error != sdm::kErrorNone, "Error disabling timeout: %s",
           ErrorToString(display_error).c_str());
}

void SdmAtomicStateManager::InitColorModes() {
  auto sdm_color_modes = GetSdmColorModes();
  for (auto sdm_mode : sdm_color_modes) {
    auto color_mode = ToColorMode(sdm_mode);
    if (!color_mode) {
      continue;
    }
    auto colorspace = ColorUtil::ToColorspace(color_mode.value());
    auto it = colorspace_map_.find(colorspace);
    if (it != colorspace_map_.end()) {
      ALOGW(
          "ColorModes %d and %d both map to Colorspace %d. Skipping ColorMode "
          "%d",
          static_cast<int32_t>(*color_mode), static_cast<int32_t>(it->second),
          static_cast<int32_t>(it->first), static_cast<int32_t>(*color_mode));
      continue;
    }
    color_modes_.push_back(color_mode.value());
    colorspace_map_[colorspace] = color_modes_.back();
  }
  if (color_modes_.empty()) {
    ALOGE(
        "InitColorModes resulted in no ColorModes being set. Falling back to "
        "kNative.");
    color_modes_.push_back(ColorMode::kNative);
    colorspace_map_[Colorspace::kDefault] = ColorMode::kNative;
  }
}

std::vector<int32_t> SdmAtomicStateManager::GetSdmColorModes() const {
  uint32_t out_num_modes = 0;
  auto display_error = settings_intf_->GetColorModes(sdm_display_id_,
                                                     &out_num_modes, nullptr);
  if (display_error != sdm::kErrorNone) {
    ALOGE("GetColorModes failed: %s", ErrorToString(display_error).c_str());
    return {static_cast<int32_t>(ColorMode::kNative)};
  }
  std::vector<int32_t> sdm_color_modes(out_num_modes);
  display_error = settings_intf_->GetColorModes(sdm_display_id_, &out_num_modes,
                                                sdm_color_modes.data());
  if (display_error != sdm::kErrorNone) {
    ALOGE("GetColorModes failed: %s", ErrorToString(display_error).c_str());
    return {static_cast<int32_t>(ColorMode::kNative)};
  }
  return sdm_color_modes;
}

std::unique_ptr<AtomicRequest> SdmAtomicStateManager::GetAtomicModeReqForArgs(
    AtomicCommitArgs& args) {
  ALOGE("GetAtomicModeReqForArgs not implemented for SdmAtomicStateManager");
  return nullptr;
}

std::optional<AtomicCommitResult> SdmAtomicStateManager::ExecuteAtomicCommit(
    AtomicCommitArgs& args) {
  AtomicCommitResult result = {};
  if (args.power_mode) {
    auto new_power_mode = ToSdmPowerMode(*args.power_mode);
    ALOGW_IF(!new_power_mode.has_value(), "Unsupported power_mode: %d",
             static_cast<int>(*args.power_mode));
    if (new_power_mode) {
      auto display_error = lifecycle_intf_->SetPowerMode(sdm_display_id_,
                                                         static_cast<int32_t>(
                                                             *new_power_mode));
      if (display_error != sdm::kErrorNone) {
        ALOGE("SetPowerMode failed: %s", ErrorToString(display_error).c_str());
        return std::nullopt;
      }
      power_mode_ = *new_power_mode;
    }
  }
  if (args.colorspace) {
    ColorMode color_mode = ColorMode::kNative;
    auto it = colorspace_map_.find(*args.colorspace);
    ALOGE_IF(it == colorspace_map_.end(),
             "Did not find ColorMode for Colorspace %d",
             static_cast<int>(*args.colorspace));
    if (it != colorspace_map_.end()) {
      color_mode = it->second;
    }
    // Hardcode to colorimetric render intent.
    const int32_t kColorimetricRenderIntent = 0;
    auto display_error = settings_intf_->SetColorModeWithRenderIntent(
        sdm_display_id_, static_cast<int32_t>(color_mode),
        kColorimetricRenderIntent);
    if (display_error != sdm::kErrorNone) {
      ALOGE("SetColorModeWithRenderIntent failed: %s",
            ErrorToString(display_error).c_str());
      return std::nullopt;
    }
  }
  if (args.color_matrix) {
    auto display_error = settings_intf_->SetColorTransform(
        sdm_display_id_, std::vector<float>(args.color_matrix->begin(),
                                            args.color_matrix->end()));
    if (display_error != sdm::kErrorNone) {
      ALOGE("SetColorTransform failed: %s",
            ErrorToString(display_error).c_str());
      return std::nullopt;
    }
  }
  if (args.composition) {
    if (!UpdateClientTarget(*args.composition)) {
      ALOGE("UpdateClientTarget failed");
      return std::nullopt;
    }

    shared_ptr<sdm::Fence> out_retire_fence;
    auto display_error = draw_cycle_intf_->PresentDisplay(sdm_display_id_,
                                                          &out_retire_fence);
    if (display_error != sdm::kErrorNone) {
      ALOGE("PresentDisplay failed: %s", ErrorToString(display_error).c_str());
      return std::nullopt;
    }
    if (out_retire_fence) {
      // Dup to take ownership of new fence.
      result.present_fence = MakeSharedFd(sdm::Fence::Dup(out_retire_fence));
    }
  }
  return result;
}

void SdmAtomicStateManager::WaitLastFrame() {
  // TODO: Implement this.
}

bool SdmAtomicStateManager::IsActive() const {
  return power_mode_ != sdm::SDMPowerMode::POWER_MODE_OFF;
}

std::vector<ColorMode> SdmAtomicStateManager::GetColorModes() const {
  return color_modes_;
}

bool SdmAtomicStateManager::UpdateClientTarget(
    const LayerToPlaneJoiningPlan& plan) {
  if (!plan.client_z_order.has_value()) {
    // No client target to update.
    return true;
  }
  if (*plan.client_z_order >= plan.plan.size()) {
    ALOGE("client_z_order is out of bounds: %d >= %d", *plan.client_z_order,
          (int)plan.plan.size());
    return false;
  }
  const LayerData* layer_data = &plan.plan[*plan.client_z_order].layer;
  std::shared_ptr<SnapAllocHandle>
      snap_handle = std::static_pointer_cast<SnapAllocHandle>(
          layer_data->bi->fds_shared);
  shared_ptr<sdm::Fence> acquire_fence;
  if (layer_data->acquire_fence != nullptr) {
    acquire_fence = sdm::Fence::Create(DupFd(layer_data->acquire_fence),
                                       "client target acquire_fence");
  }

  // TODO: Plumb the client target damage regions.
  sdm::SDMRegion region{0, {}};
  // TODO: What should these be filled out to?
  int32_t dataspace = 0;
  uint32_t version = 0;
  auto display_error = draw_cycle_intf_
                           ->SetClientTarget(sdm_display_id_,
                                             snap_handle->GetSnapHandle(),
                                             acquire_fence, dataspace, region,
                                             version);
  ALOGE_IF(display_error != sdm::kErrorNone, "SetClientTarget failed: %s",
           ErrorToString(display_error).c_str());
  return display_error == sdm::kErrorNone;
}

}  // namespace android::drm_hwcomposer

#include "system/pointer_settings.h"

#include "core/log.h"
#include "x11/x11_connection.h"

#include <algorithm>
#include <cstddef>

namespace {

  constexpr Logger kLog("pointer");

  std::size_t profileIndex(PointerAcceleration acceleration) {
    switch (acceleration) {
    case PointerAcceleration::Flat:
      return 1;
    case PointerAcceleration::Adaptive:
      break;
    }
    return 0;
  }

} // namespace

std::optional<PointerWrites> pointerWrites(const PointerConfig& config, const std::vector<bool>& availableProfiles) {
  if (!config.manage) {
    return std::nullopt;
  }
  PointerWrites writes{.speed = std::clamp(config.speed, -1.0F, 1.0F), .profile = {}};
  const std::size_t index = profileIndex(config.acceleration);
  if (index < availableProfiles.size() && availableProfiles[index]) {
    writes.profile.assign(availableProfiles.size(), false);
    writes.profile[index] = true;
  }
  return writes;
}

void PointerSettingsManager::sync(const PointerConfig& config) {
  if (m_config == config) {
    return;
  }
  m_config = config;
  apply();
}

void PointerSettingsManager::reapply() { apply(); }

void PointerSettingsManager::apply() {
  if (m_x11 == nullptr || !m_config || !m_config->manage) {
    return;
  }
  if (!m_x11->hasXi2()) {
    if (!m_reportedNoXi2) {
      kLog.warn("X server lacks XInput 2.0; [pointer] settings are not applied");
      m_reportedNoXi2 = true;
    }
    return;
  }
  for (const auto& device : m_x11->libinputPointers()) {
    const auto writes = pointerWrites(*m_config, device.availableProfiles);
    if (!writes) {
      continue;
    }
    if (!m_x11->setLibinputSpeed(device.id, writes->speed)) {
      kLog.warn("could not set pointer speed on \"{}\"", device.name);
    }
    if (writes->profile.empty()) {
      if (m_reportedProfileSkips.insert(device.name).second) {
        kLog.info(
            "\"{}\" does not offer the {} acceleration profile; leaving its profile unchanged", device.name,
            enumToKey(kPointerAccelerations, m_config->acceleration)
        );
      }
    } else if (!m_x11->setLibinputProfile(device.id, writes->profile)) {
      kLog.warn("could not set pointer acceleration profile on \"{}\"", device.name);
    }
  }
}

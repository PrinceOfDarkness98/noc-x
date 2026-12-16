#pragma once

#include "config/config_types.h"

#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace x11 {
  class Connection;
}

// Property values to write to one libinput pointer.
struct PointerWrites {
  float speed = 0.0F;
  // `libinput Accel Profile Enabled`, sized like the device's available-profiles list with only the
  // configured profile set. Empty when the device does not offer the configured profile.
  std::vector<bool> profile;

  bool operator==(const PointerWrites&) const = default;
};

// Maps `[pointer]` to the writes for a device whose `libinput Accel Profiles Available` is
// `availableProfiles` (adaptive, flat, then custom on newer drivers). Returns nullopt when
// `manage` is off.
std::optional<PointerWrites> pointerWrites(const PointerConfig& config, const std::vector<bool>& availableProfiles);

// Applies `[pointer]` to libinput pointers. Turning `manage` off writes nothing, so the last
// applied values stay until the X server restarts or another tool changes them.
class PointerSettingsManager {
public:
  void setX11Connection(x11::Connection* connection) { m_x11 = connection; }
  // Applies `config` when it differs from the last synced config and `manage` is on.
  void sync(const PointerConfig& config);
  // Re-applies the last synced config after a device hotplug.
  void reapply();

private:
  void apply();

  x11::Connection* m_x11 = nullptr;
  std::optional<PointerConfig> m_config;
  std::unordered_set<std::string> m_reportedProfileSkips;
  bool m_reportedNoXi2 = false;
};

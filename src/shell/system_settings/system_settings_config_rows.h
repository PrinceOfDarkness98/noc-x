#pragma once

#include "shell/system_settings/system_settings_page.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

class ConfigService;
class Flex;
class Node;

namespace settings {
  struct SettingEntry;
} // namespace settings

namespace system_settings {

  // Rows for main-config registry entries, bound to the same config keys as the main Settings window. Edits
  // apply immediately as config overrides; Reset clears them. Reset key paths are "config:" + the dotted path.
  class ConfigRows {
  public:
    explicit ConfigRows(ConfigService* config) : m_config(config) {}

    // Forgets the tracked paths; call at the start of each page build before `track`.
    void clear() { m_paths.clear(); }
    // Adds the entry's path to the set covered by the reset methods.
    void track(const settings::SettingEntry& entry);

    // Adds one row per entry that passes the Advanced, Overridden and search filters and has a supported control.
    void build(
        Flex& body, const std::vector<const settings::SettingEntry*>& entries, const PageFilter& filter,
        std::string_view armedResetKey, float scale, const PageCallbacks& callbacks
    ) const;

    // Appends the reset key paths of tracked entries that have an override.
    void appendResettableKeyPaths(std::vector<std::string>& paths) const;
    // Clears the override for a tracked "config:" key path. Returns whether `keyPath` is a "config:" path.
    bool resetKeyPath(std::string_view keyPath) const;
    // Clears the overrides of every tracked entry.
    void resetAll() const;

  private:
    [[nodiscard]] std::unique_ptr<Node> buildControl(const settings::SettingEntry& entry, float scale) const;

    ConfigService* m_config = nullptr;
    std::vector<std::vector<std::string>> m_paths;
  };

} // namespace system_settings

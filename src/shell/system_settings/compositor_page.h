#pragma once

#include "shell/system_settings/system_settings_config_rows.h"
#include "shell/system_settings/system_settings_page.h"

#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

class CompositorPlatform;
class ConfigService;

namespace system_settings {

  struct CompositorPageContext {
    ConfigService* config = nullptr;
    CompositorPlatform* platform = nullptr;
  };

  // The main Settings window's Appearance → Motion rows: shell animations and, when built in, nx-picom. They
  // apply immediately as config overrides, so nothing is staged.
  class CompositorPage final : public Page {
  public:
    explicit CompositorPage(CompositorPageContext context);

    CompositorPage(const CompositorPage&) = delete;
    CompositorPage& operator=(const CompositorPage&) = delete;

    [[nodiscard]] std::string title() const override;
    [[nodiscard]] std::string_view glyph() const override { return "sparkles"; }
    [[nodiscard]] std::string keywords() const override;

    [[nodiscard]] std::unique_ptr<Node> build(
        float scale, const PageFilter& filter, std::string_view armedResetKey, const PageCallbacks& callbacks
    ) override;

    [[nodiscard]] bool hasPending() const override { return false; }
    void applyAll() override {}
    [[nodiscard]] std::vector<std::string> resettableKeyPaths() const override;
    void resetKeyPath(std::string_view keyPath) override;
    void resetAll() override;
    void reloadFromDisk() override {}

  private:
    CompositorPageContext m_context;
    ConfigRows m_configRows;
    std::unordered_set<std::string> m_expandedGroups = {"compositor-animations", "compositor-nx-picom"};
  };

} // namespace system_settings

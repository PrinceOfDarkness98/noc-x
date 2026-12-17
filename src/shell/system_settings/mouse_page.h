#pragma once

#include "shell/system_settings/bspwm_settings.h"
#include "shell/system_settings/system_settings_config_rows.h"
#include "shell/system_settings/system_settings_page.h"

#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

class ClipboardService;
class CompositorPlatform;
class ConfigService;
class Flex;

namespace system_settings {

  struct MousePageContext {
    ClipboardService* clipboard = nullptr;
    ConfigService* config = nullptr;
    CompositorPlatform* platform = nullptr;
  };

  // The main config's [pointer] rows, which apply immediately, then bspwm pointer settings. The bspwm rows
  // share the bspwm page's generated file, so Apply, Reset and the restart notice behave as there.
  class MousePage final : public Page {
  public:
    explicit MousePage(MousePageContext context);

    MousePage(const MousePage&) = delete;
    MousePage& operator=(const MousePage&) = delete;

    [[nodiscard]] std::string title() const override;
    [[nodiscard]] std::string_view glyph() const override { return "mouse"; }
    [[nodiscard]] std::string keywords() const override;

    [[nodiscard]] std::unique_ptr<Node> build(
        float scale, const PageFilter& filter, std::string_view armedResetKey, const PageCallbacks& callbacks
    ) override;

    [[nodiscard]] bool hasPending() const override;
    void applyAll() override;
    [[nodiscard]] std::vector<std::string> resettableKeyPaths() const override;
    void resetKeyPath(std::string_view keyPath) override;
    void resetAll() override;
    void reloadFromDisk() override;
    void onActivated() override;

  private:
    void buildDragRow(Flex& body, const PageFilter& filter, float scale, std::string_view armedResetKey);
    // Rows for the main config's [pointer] entries.
    void buildPointerRows(
        Flex& body, const PageFilter& filter, float scale, std::string_view armedResetKey,
        const PageCallbacks& callbacks
    );

    MousePageContext m_context;
    ConfigRows m_configRows;
    BspwmSettings m_bspwm;
    std::unordered_set<std::string> m_expandedGroups = {"mouse-pointer", "mouse-drag", "mouse-focus"};
  };

} // namespace system_settings

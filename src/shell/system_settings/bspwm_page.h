#pragma once

#include "shell/system_settings/bspwm_settings.h"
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

  struct BspwmPageContext {
    ConfigService* config = nullptr;
    CompositorPlatform* platform = nullptr;
    ClipboardService* clipboard = nullptr;
  };

  // bspwm gaps, padding, borders and colours; pointer settings are on the Mouse page and split and monocle
  // settings on the Tiling page. Apply writes them to the Noc-X
  // generated file that bspwmrc sources and sets each changed value live with `bspc config`.
  class BspwmPage final : public Page {
  public:
    explicit BspwmPage(BspwmPageContext context);
    ~BspwmPage() override;

    BspwmPage(const BspwmPage&) = delete;
    BspwmPage& operator=(const BspwmPage&) = delete;

    [[nodiscard]] std::string title() const override;
    [[nodiscard]] std::string_view glyph() const override { return "layout-board"; }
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
    [[nodiscard]] bool customColors() const;
    [[nodiscard]] bool paletteTemplateEnabled() const;
    void setPaletteTemplate(bool enabled) const;

    [[nodiscard]] std::unique_ptr<Node> buildControl(std::string_view key, float scale, bool enabled);
    void buildColorModeRow(Flex& body, const PageFilter& filter, float scale);

    BspwmPageContext m_context;
    BspwmSettings m_bspwm;

    std::unordered_set<std::string> m_expandedGroups;
    bool m_expandedInitialized = false;
  };

} // namespace system_settings

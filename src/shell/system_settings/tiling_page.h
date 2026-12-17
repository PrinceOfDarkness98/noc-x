#pragma once

#include "shell/system_settings/bspwm_settings.h"
#include "shell/system_settings/system_settings_page.h"

#include <functional>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

class ClipboardService;
class ConfigService;
class Flex;

namespace scripting {
  class PluginManager;
}

namespace system_settings {

  struct TilingPageContext {
    ConfigService* config = nullptr;
    scripting::PluginManager* plugins = nullptr;
    ClipboardService* clipboard = nullptr;
  };

  // Workspace layouts, the layouts offered for them, floating by default, and bspwm's split and monocle
  // settings. bspwm provides tiled and monocle; the other layouts need bsp-layout, which is optional. The bspwm
  // plugin saves the choices in its data directory and restores them at login while it is enabled.
  class TilingPage final : public Page {
  public:
    explicit TilingPage(TilingPageContext context);
    ~TilingPage() override;

    TilingPage(const TilingPage&) = delete;
    TilingPage& operator=(const TilingPage&) = delete;

    [[nodiscard]] std::string title() const override;
    [[nodiscard]] std::string_view glyph() const override { return "layout-dashboard"; }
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

    // Steps the focused workspace to the next or previous enabled layout, then re-reads the page.
    void cycleLayout(bool forward);

  private:
    struct LayoutChoice {
      std::string layout;
      // Percent; only for the tall and wide layouts. Unset leaves bsp-layout's default.
      std::optional<int> masterSize;
      bool operator==(const LayoutChoice&) const = default;
    };

    struct Desktop {
      std::string name;
      std::string monitor;
      std::string userLayout;
    };

    bool readTiling(const nlohmann::json& data);
    [[nodiscard]] LayoutChoice baseline(const Desktop& desktop) const;
    [[nodiscard]] LayoutChoice shownLayout(const Desktop& desktop) const;
    [[nodiscard]] std::vector<std::string> shownEnabled() const;
    [[nodiscard]] bool shownFloating() const;
    [[nodiscard]] bool tilingStaged() const;
    void stageLayout(const Desktop& desktop, LayoutChoice choice);
    void stageEnabled(std::vector<std::string> enabled);
    void clearTilingStaged();
    void runTiling(std::vector<std::string> args, std::function<void()> onSuccess = {});

    void buildNotices(Flex& root, float scale);
    void buildDesktopRows(Flex& body, const PageFilter& filter, float scale, std::string_view armedResetKey);
    void buildLayoutRows(Flex& body, const PageFilter& filter, float scale, std::string_view armedResetKey);
    void buildFloatingRow(Flex& body, const PageFilter& filter, float scale, std::string_view armedResetKey);
    void buildSettingRows(
        Flex& body, std::string_view section, const PageFilter& filter, float scale, std::string_view armedResetKey
    );
    [[nodiscard]] std::unique_ptr<Node> buildSettingControl(std::string_view key, float scale);

    TilingPageContext m_context;
    std::string m_dataDir;
    BspwmSettings m_bspwm;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);

    std::vector<Desktop> m_desktops;
    std::map<std::string, LayoutChoice, std::less<>> m_saved;
    std::vector<std::string> m_enabled;
    bool m_floating = false;
    bool m_bspLayout = false;

    std::map<std::string, LayoutChoice, std::less<>> m_stagedLayouts;
    std::optional<std::vector<std::string>> m_stagedEnabled;
    std::optional<bool> m_stagedFloating;

    std::unordered_set<std::string> m_expandedGroups = {
        "tiling-desktops", "tiling-layouts", "tiling-windows", "tiling-splits", "tiling-monocle"
    };
  };

} // namespace system_settings

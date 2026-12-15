#pragma once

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
class CompositorPlatform;
class ConfigService;
class Flex;

namespace system_settings {

  struct BspwmPageContext {
    ConfigService* config = nullptr;
    CompositorPlatform* platform = nullptr;
    ClipboardService* clipboard = nullptr;
  };

  // bspwm window layout settings. Apply writes them to the Noc-X generated file that bspwmrc sources
  // and sets each changed value live with `bspc config`.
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

  private:
    struct Setting {
      // noc-x, shadowed (a later bspwmrc line wins at startup), user or unset.
      std::string owner;
      nlohmann::json value;
      nlohmann::json live;
    };

    void run(std::vector<std::string> args);
    void onResult(const nlohmann::json& data, const std::string& error);
    void notifyRebuild() const;
    [[nodiscard]] bool owned(std::string_view key) const;
    [[nodiscard]] bool customColors() const;
    [[nodiscard]] bool paletteTemplateEnabled() const;
    void setPaletteTemplate(bool enabled) const;
    void stage(std::string_view key, nlohmann::json value);
    [[nodiscard]] nlohmann::json shown(std::string_view key) const;

    void buildInstallNotice(Flex& root, float scale);
    void buildRestartNotice(Flex& root, float scale);
    [[nodiscard]] std::unique_ptr<Node> buildControl(std::string_view key, float scale, bool enabled);
    void buildColorModeRow(Flex& body, const PageFilter& filter, float scale);

    BspwmPageContext m_context;
    PageCallbacks m_callbacks;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);

    std::map<std::string, Setting, std::less<>> m_settings;
    std::map<std::string, nlohmann::json, std::less<>> m_staged;
    std::string m_install;
    std::vector<std::string> m_installLines;
    std::string m_bspwmrc;
    std::vector<std::string> m_restartNeeded;
    bool m_restartArmed = false;
    std::string m_message;
    bool m_messageIsError = false;
    bool m_loaded = false;
    bool m_busy = false;
    // Template change to make once the helper confirms a colour mode switch.
    std::optional<bool> m_pendingTemplate;

    std::unordered_set<std::string> m_expandedGroups;
    bool m_expandedInitialized = false;
  };

} // namespace system_settings

#pragma once

#include "shell/system_settings/system_settings_page.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

class Flex;

namespace system_settings {

  // One `bspc rule -a` line in the generated file. "*" matches any class, instance or title.
  struct WindowRule {
    std::string className = "*";
    std::string instance = "*";
    std::string name = "*";
    bool oneShot = false;
    // Consequence key and value, in the helper's canonical order.
    std::vector<std::pair<std::string, std::string>> effects;

    bool operator==(const WindowRule&) const = default;
  };

  // bspwm window rules, kept in file order. Apply rewrites the rules in the generated file and replaces
  // Noc-X's previous rules in the running bspwm.
  class WindowRulesPage final : public Page {
  public:
    WindowRulesPage();
    ~WindowRulesPage() override;

    WindowRulesPage(const WindowRulesPage&) = delete;
    WindowRulesPage& operator=(const WindowRulesPage&) = delete;

    [[nodiscard]] std::string title() const override;
    [[nodiscard]] std::string_view glyph() const override { return "app-window"; }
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
    enum class Action : std::uint8_t { Read, Apply, Detect };

    void run(Action action, std::vector<std::string> args);
    void onResult(Action action, const nlohmann::json& data, const std::string& error);
    void notifyRebuild() const;
    void notifyContentRebuild() const;
    void startEdit(std::optional<std::size_t> index);
    void setEffect(const std::string& key, const std::string& value);

    void buildForm(Flex& root, float scale);
    void buildList(Flex& body, const PageFilter& filter, float scale);

    PageCallbacks m_callbacks;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);

    std::vector<WindowRule> m_applied;
    std::vector<WindowRule> m_rules;
    // Index being edited; m_rules.size() means a new rule.
    std::optional<std::size_t> m_editing;
    WindowRule m_draft;
    std::optional<std::size_t> m_pendingDelete;
    std::string m_message;
    bool m_messageIsError = false;
    bool m_loaded = false;
    bool m_busy = false;

    std::unordered_set<std::string> m_expandedGroups;
    bool m_expandedInitialized = false;
  };

} // namespace system_settings

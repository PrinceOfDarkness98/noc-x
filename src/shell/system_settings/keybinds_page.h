#pragma once

#include "shell/system_settings/system_settings_page.h"

#include <cstdint>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

class Flex;

namespace system_settings {

  // sxhkd shortcuts from the user's sxhkdrc and the Noc-X generated file. Overrides, new shortcuts and
  // unbinds are written to the generated file, which sxhkd loads first so its hotkeys win.
  class KeybindsPage final : public Page {
  public:
    KeybindsPage();
    ~KeybindsPage() override;

    KeybindsPage(const KeybindsPage&) = delete;
    KeybindsPage& operator=(const KeybindsPage&) = delete;

    [[nodiscard]] std::string title() const override;
    [[nodiscard]] std::string_view glyph() const override { return "keyboard"; }
    [[nodiscard]] std::string keywords() const override;

    [[nodiscard]] std::unique_ptr<Node> build(
        float scale, const PageFilter& filter, std::string_view armedResetKey, const PageCallbacks& callbacks
    ) override;

    // Edits are saved from the form, so nothing waits for Apply.
    [[nodiscard]] bool hasPending() const override { return false; }
    void applyAll() override {}
    [[nodiscard]] std::vector<std::string> resettableKeyPaths() const override { return {}; }
    void resetKeyPath(std::string_view /*keyPath*/) override {}
    void resetAll() override {}
    void reloadFromDisk() override;

  private:
    enum class Action : std::uint8_t { List, Save, Replace, Remove, Reload, Capture };

    struct Binding {
      std::string line;
      std::string section;
      std::string keys;
      std::string command;
      std::string label;
      // "noc-x" for the generated file, "user" for the user's config.
      std::string source;
      bool shadowed = false;
    };

    struct Draft {
      // Generated-file line being edited, or "-1" for a new binding or an override.
      std::string line = "-1";
      std::string section;
      std::string keys;
      std::string command;
      std::string label;
      bool overrides = false;
    };

    void run(Action action, std::vector<std::string> args);
    void onResult(Action action, const nlohmann::json& data, const std::string& error);
    void notifyRebuild() const;
    void save(bool replace);
    void unbind(const Binding& binding);

    void buildDaemonNotice(Flex& root, float scale);
    void buildForm(Flex& root, float scale);
    void buildList(Flex& body, const PageFilter& filter, float scale);

    PageCallbacks m_callbacks;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);

    std::vector<Binding> m_bindings;
    std::string m_path;
    std::string m_revision;
    bool m_running = false;
    bool m_first = false;
    bool m_loaded = false;
    bool m_busy = false;
    std::optional<Draft> m_draft;
    // Bindings the draft's hotkey would replace, awaiting Replace or Cancel.
    std::vector<std::string> m_conflicts;
    std::string m_pendingRemove;
    std::string m_message;
    bool m_messageIsError = false;
    bool m_reloadAfterSave = false;

    std::unordered_set<std::string> m_expandedGroups;
    bool m_expandedInitialized = false;
  };

} // namespace system_settings

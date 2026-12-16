#pragma once

#include "shell/system_settings/system_settings_page.h"
#include "shell/system_settings/system_settings_rows.h"

#include <functional>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

class ClipboardService;
class Flex;
class Node;

namespace system_settings {

  inline constexpr std::string_view kBspwmKeyPrefix = "bspwm:";

  // State shared by the pages that edit bspwm settings through the bspwm helper: the values it reports, the
  // edits staged on top of them, and the install, restart and error notices. Each page owns one, so a page
  // only stages and resets the keys it shows.
  class BspwmSettings {
  public:
    struct Setting {
      // noc-x, shadowed (a later bspwmrc line wins at startup), user or unset.
      std::string owner;
      nlohmann::json value;
      nlohmann::json live;
    };

    // Names a setting in the restart notice.
    using LabelFor = std::function<std::string(std::string_view key)>;
    // Reads page-specific fields from a result that carries settings; false marks the result malformed.
    using ExtraState = std::function<bool(const nlohmann::json& data)>;

    BspwmSettings(ClipboardService* clipboard, LabelFor labelFor);
    // `readArgs` is the helper operation that reads the state, `settings` unless a page needs more.
    BspwmSettings(ClipboardService* clipboard, LabelFor labelFor, std::vector<std::string> readArgs, ExtraState extra);
    ~BspwmSettings();

    BspwmSettings(const BspwmSettings&) = delete;
    BspwmSettings& operator=(const BspwmSettings&) = delete;

    // Own restart-notice text for a key, or empty to list it in the shared "cannot unset" sentence.
    using RestartNoteFor = std::function<std::string(std::string_view key)>;
    void setRestartNoteFor(RestartNoteFor noteFor) { m_restartNoteFor = std::move(noteFor); }

    void setCallbacks(const PageCallbacks& callbacks) { m_callbacks = callbacks; }
    [[nodiscard]] const PageCallbacks& callbacks() const noexcept { return m_callbacks; }
    void notifyRebuild() const;

    // Runs one helper operation unless one is already running. `onSuccess` runs after a successful result is
    // stored, before the rebuild.
    void run(std::vector<std::string> args, std::function<void()> onSuccess = {});
    // Re-reads the helper state, keeping staged edits that still differ from the new values. Does nothing
    // before the first read or while an operation runs.
    void refresh();

    [[nodiscard]] bool loaded() const noexcept { return m_loaded; }
    [[nodiscard]] bool busy() const noexcept { return m_busy; }
    [[nodiscard]] const Setting* find(std::string_view key) const;
    [[nodiscard]] std::string owner(std::string_view key) const;
    // Noc-X writes the key, whether or not a later bspwmrc line shadows it.
    [[nodiscard]] bool owned(std::string_view key) const;
    [[nodiscard]] bool staged(std::string_view key) const { return m_staged.contains(key); }
    [[nodiscard]] bool modified(std::string_view key) const { return owned(key) || staged(key); }

    // Stages each value, dropping any that equals the value without staged edits.
    void stage(const std::map<std::string, nlohmann::json, std::less<>>& changes);
    void stage(std::string_view key, nlohmann::json value);
    void unstage(std::string_view key) { m_staged.erase(std::string(key)); }
    // The staged value, else the owned value, else the live value; null when bspwm reported none.
    [[nodiscard]] nlohmann::json shown(std::string_view key) const;
    void setError(std::string message);

    [[nodiscard]] bool hasPending() const { return m_loaded && !m_staged.empty(); }
    // The staged edits as one JSON object.
    [[nodiscard]] nlohmann::json stagedJson() const;
    void applyAll();
    // Drops staged edits of `keys` when there are any; otherwise resets the owned ones to bspwmrc.
    void resetKeys(const std::vector<std::string>& keys);
    // Drops every staged edit and resets the owned `keys` to bspwmrc.
    void resetAll(const std::vector<std::string>& keys);
    void reloadFromDisk();

    // Starts the first read, adds the message, install and restart notices outside a search, and the reading
    // notice while loading. Returns whether settings are loaded.
    bool buildStatus(Flex& root, float scale, bool searching);
    // Row spec with the owner note appended to `subtitle`, the Override and Shadowed badges for `keys`, and
    // the reset path `keyPath`.
    [[nodiscard]] RowSpec rowSpec(
        std::string title, std::string subtitle, bool advanced, const std::vector<std::string>& keys,
        std::string keyPath
    ) const;

    [[nodiscard]] std::unique_ptr<Node> buildToggle(std::string_view key, float scale, bool enabled);
    // Select over `choices`; each label is the translation of `valuePrefix` + choice.
    [[nodiscard]] std::unique_ptr<Node> buildChoice(
        std::string_view key, std::vector<std::string> choices, std::string_view valuePrefix, float scale, bool enabled
    );

  private:
    void start(std::vector<std::string> args, std::function<void()> onSuccess, bool keepStaged);
    void onResult(
        const nlohmann::json& data, const std::string& error, const std::function<void()>& onSuccess, bool keepStaged
    );
    void buildInstallNotice(Flex& root, float scale);
    void buildRestartNotice(Flex& root, float scale);

    ClipboardService* m_clipboard;
    LabelFor m_labelFor;
    std::vector<std::string> m_readArgs;
    ExtraState m_extra;
    RestartNoteFor m_restartNoteFor;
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
  };

  std::vector<std::string> splitChoices(std::string_view choices);

} // namespace system_settings

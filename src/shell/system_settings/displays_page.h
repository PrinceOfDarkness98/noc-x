#pragma once

#include "core/timer_manager.h"
#include "shell/system_settings/system_settings_page.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

class CompositorPlatform;
class ConfigService;
class Flex;
class Node;

namespace scripting {
  class PluginManager;
} // namespace scripting

namespace settings {
  struct SettingEntry;
} // namespace settings

namespace system_settings {

  // One connected XRandR output as reported by the displays plugin's display.py.
  struct RandrOutput {
    std::string name;
    bool primary = false;
    bool enabled = false;
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::string rotation = "normal";
    std::string mode;
    std::string rate;
    // XRandR --scale factor: the output covers mode size × scale of the screen.
    double scale = 1.0;
    // Mode name → refresh rates, largest mode first.
    std::vector<std::pair<std::string, std::vector<std::string>>> modes;

    bool operator==(const RandrOutput&) const = default;
  };

  struct DisplayProfileInfo {
    std::string key;
    std::string name;
    bool current = false;
  };

  // Layout geometry shared by the arrangement canvas and the per-output controls. They mirror the
  // plugin panel's layout.luau so both editors place outputs the same way.
  namespace display_layout {
    // Screen-space size of an enabled output: mode size × scale, swapped for left/right rotation.
    [[nodiscard]] std::pair<std::int32_t, std::int32_t> outputSize(const RandrOutput& output);
    // Shifts enabled outputs so the leftmost and topmost edges sit at 0.
    void normalize(std::vector<RandrOutput>& outputs);
    // Places enabled outputs left to right in order.
    void extend(std::vector<RandrOutput>& outputs);
    // Applies `change` to outputs[index] and shifts outputs beyond its old right/bottom edge by the size delta.
    void resize(std::vector<RandrOutput>& outputs, std::size_t index, const std::function<void(RandrOutput&)>& change);
    // Moves outputs[index] to the non-overlapping edge-adjacent position closest to (targetX, targetY), snapping
    // to aligned edges within `tolerance` screen pixels.
    void move(std::vector<RandrOutput>& outputs, std::size_t index, double targetX, double targetY, double tolerance);
  } // namespace display_layout

  struct DisplaysPageContext {
    ConfigService* config = nullptr;
    CompositorPlatform* platform = nullptr;
    scripting::PluginManager* plugins = nullptr;
  };

  class DisplaysPage final : public Page {
  public:
    explicit DisplaysPage(DisplaysPageContext context);
    ~DisplaysPage() override;

    DisplaysPage(const DisplaysPage&) = delete;
    DisplaysPage& operator=(const DisplaysPage&) = delete;

    [[nodiscard]] std::string title() const override;
    [[nodiscard]] std::string_view glyph() const override { return "device-desktop"; }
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

    // Output hotplug: re-reads the layout unless a preview is waiting for confirmation.
    void onOutputsChanged();

  private:
    enum class Action : std::uint8_t { List, Preview, Keep, Revert, SaveProfile, RenameProfile, DeleteProfile, SetDpi };

    struct DragState {
      bool active = false;
      bool moved = false;
      float pressSceneX = 0.0F;
      float pressSceneY = 0.0F;
    };

    [[nodiscard]] bool pluginReady() const;
    void run(Action action, std::string value = {}, std::string extra = {});
    void onResult(Action action, const std::string& stdoutText, const std::string& stderrText, bool timedOut);
    void notifyRebuild() const;
    void notifyContentRebuild() const;
    void startCountdown();
    void stopCountdown();
    [[nodiscard]] std::int64_t secondsRemaining() const;
    [[nodiscard]] RandrOutput* stagedOutput(std::string_view name);
    [[nodiscard]] const RandrOutput* appliedOutput(std::string_view name) const;
    [[nodiscard]] bool outputPending(const RandrOutput& staged) const;
    void stageChange(const std::function<void(std::vector<RandrOutput>&, std::size_t)>& change);

    void buildPluginNotice(Flex& root, float scale);
    void buildConfirmation(Flex& root, float scale);
    [[nodiscard]] std::unique_ptr<Node> buildCanvas(float scale);
    void buildOutputRows(Flex& body, const PageFilter& filter, std::string_view armedResetKey, float scale);
    void buildScalingRows(Flex& body, const PageFilter& filter, float scale);
    void buildProfileRows(Flex& body, float scale);
    // Rows for existing config entries (night light, scheduled brightness, screen blanking), bound to the
    // same config keys as the main Settings window.
    void buildConfigRows(
        Flex& body, const std::vector<const settings::SettingEntry*>& entries, const PageFilter& filter,
        std::string_view armedResetKey, float scale
    );
    [[nodiscard]] std::unique_ptr<Node> buildConfigControl(const settings::SettingEntry& entry, float scale);

    DisplaysPageContext m_context;
    PageCallbacks m_callbacks;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);

    std::vector<RandrOutput> m_outputs;
    std::vector<RandrOutput> m_staged;
    std::vector<DisplayProfileInfo> m_profiles;
    std::optional<std::int32_t> m_dpi;
    std::vector<std::vector<std::string>> m_configPaths;
    std::string m_selected;
    std::string m_message;
    bool m_messageIsError = false;
    bool m_loaded = false;
    bool m_busy = false;
    bool m_reloadAfterBusy = false;

    std::string m_token;
    std::chrono::steady_clock::time_point m_deadline;
    Timer m_countdown;

    std::string m_newProfileName;
    std::string m_renamingProfile;
    std::string m_renameText;
    std::string m_pendingDeleteProfile;

    std::unordered_set<std::string> m_expandedGroups;
    bool m_expandedInitialized = false;
    std::shared_ptr<DragState> m_drag = std::make_shared<DragState>();
  };

} // namespace system_settings

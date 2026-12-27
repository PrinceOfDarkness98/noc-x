#pragma once

#include "compositors/keyboard_backend.h"
#include "compositors/workspace_backend.h"
#include "display_connection.h"
#include "shell/display/toplevel_info.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <poll.h>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct OutputHandle;
struct SurfaceHandle;
class BspwmWorkspaceBackend;
namespace compositors {
  class CompositorEventSubscriptions;
} // namespace compositors

class WorkspaceAlertService;

class CompositorPlatform {
public:
  using ChangeCallback = std::function<void()>;

  explicit CompositorPlatform(DisplayConnection& displayConnection);
  ~CompositorPlatform();

  CompositorPlatform(const CompositorPlatform&) = delete;
  CompositorPlatform& operator=(const CompositorPlatform&) = delete;

  void initialize();
  bool isX11() const noexcept { return m_bspwm != nullptr; }
  void setX11Outputs(std::vector<DisplayOutput> outputs);
  void cleanup();

  DisplayConnection& displayConnection() noexcept { return m_displayConnection; }
  const DisplayConnection& displayConnection() const noexcept { return m_displayConnection; }
  bool hasGammaControl() const noexcept;
  const std::vector<DisplayOutput>& outputs() const noexcept;
  const DisplayOutput* findOutputById(std::uint32_t outputId) const;
  const DisplayOutput* findOutputByHandle(OutputHandle* output) const;
  OutputHandle* outputForSurface(SurfaceHandle* surface) const noexcept;
  bool hasPointerPosition() const noexcept;
  SurfaceHandle* lastPointerSurface() const noexcept;
  SurfaceHandle* lastKeyboardSurface() const noexcept;
  double lastPointerX() const noexcept;
  double lastPointerY() const noexcept;
  std::uint32_t lastInputSerial() const noexcept;
  void setCursorShape(std::uint32_t serial, std::uint32_t shape);

  // Output resolved from a real focus source (compositor IPC, focused-output
  // backend, active toplevel, keyboard/fresh-pointer surface). Returns nullptr
  // when no such source is available; callers that need an output regardless
  // should use preferredInteractiveOutput().
  OutputHandle*
  focusedInteractiveOutput(std::chrono::milliseconds pointerMaxAge = std::chrono::milliseconds(1200)) const;
  const DisplayOutput* focusedX11Output() const;

  OutputHandle*
  preferredInteractiveOutput(std::chrono::milliseconds pointerMaxAge = std::chrono::milliseconds(1200)) const;

  std::optional<ActiveToplevel> activeToplevel() const;
  bool hasFullscreenToplevel() const;
  OutputHandle* activeToplevelOutput() const;
  std::vector<std::string> runningAppIds(OutputHandle* outputFilter = nullptr) const;
  std::vector<std::string> runningAppIds(const std::string& connector) const;
  std::vector<ToplevelInfo> windowsForApp(
      const std::string& idLower, const std::string& wmClassLower, OutputHandle* outputFilter = nullptr
  ) const;
  std::vector<ToplevelInfo>
  windowsForApp(const std::string& idLower, const std::string& wmClassLower, const std::string& connector) const;
  std::vector<ToplevelInfo> windowsWithoutAppId(OutputHandle* outputFilter = nullptr) const;
  std::vector<ToplevelInfo> enrichedWindowsForApp(
      const std::string& idLower, const std::string& wmClassLower, OutputHandle* outputFilter = nullptr
  ) const;
  std::vector<ToplevelInfo> enrichedWindowsWithoutAppId(OutputHandle* outputFilter = nullptr) const;
  // True when taskbar windows carry exact compositor-assigned identities.
  bool hasExactWindowIdentity() const noexcept;
  void activateToplevelForAppId(std::string_view appId);
  void activateToplevelInfo(const ToplevelInfo& window);
  // Primary click on one window; multi-window cycling continues to use activation.
  void activateOrMinimizeToplevelInfo(const ToplevelInfo& window);
  std::optional<WindowMinimizeState> windowMinimizeState(const ToplevelInfo& window) const;
  [[nodiscard]] bool minimizeToplevelInfo(const ToplevelInfo& window);
  std::optional<bool> hasUnminimizedToplevels(OutputHandle* outputFilter) const;
  void closeToplevelInfo(const ToplevelInfo& window);
  void focusCompositorWindow(const std::string& windowId, bool warpPointer = false) const;

  void prepareAppLaunchOnOutput(OutputHandle* output);
  void prepareAppLaunchOnOutput(const std::string& connector);

  void moveToplevelToOutput(const ToplevelInfo& window, OutputHandle* output);

  void setToplevelChangeCallback(ChangeCallback callback);
  std::optional<std::string> compositorWindowIdForToplevelInfo(const ToplevelInfo& info) const;
  bool isCompositorWindowIdKnown(std::string_view windowId) const;
  std::optional<std::string> focusedCompositorWindowId() const;

  void setWorkspaceChangeCallback(ChangeCallback callback);
  void setOverviewChangeCallback(ChangeCallback callback);
  void activateWorkspace(const std::string& id);
  void activateWorkspace(OutputHandle* output, const std::string& id);
  void activateWorkspace(OutputHandle* output, const Workspace& workspace);
  void activateWorkspace(const DisplayOutput& output, const Workspace& workspace);
  std::size_t addWorkspacePollFds(std::vector<pollfd>& fds) const;
  int workspacePollTimeoutMs() const noexcept;
  void dispatchWorkspacePoll(const std::vector<pollfd>& fds, std::size_t startIdx);
  std::vector<Workspace> workspaces() const;
  std::vector<Workspace> workspaces(OutputHandle* output) const;
  std::vector<Workspace> workspaces(const DisplayOutput& output) const;
  std::unordered_map<std::string, std::vector<std::string>>
  appIdsByWorkspace(OutputHandle* outputFilter = nullptr) const;
  std::vector<std::string> workspaceDisplayKeys(OutputHandle* outputFilter = nullptr) const;
  std::vector<WorkspaceWindowAssignment> workspaceWindowAssignments(OutputHandle* outputFilter = nullptr) const;
  std::vector<WorkspaceWindowAssignment> workspaceWindowAssignments(const std::string& connector) const;
  std::function<void()> reserveDockSpace(const std::string& connector, std::string_view edge, int depth);
  // True while a dock that reserves space is open: bspwm padding then belongs to the dock.
  [[nodiscard]] bool dockReservesSpace() const noexcept { return *m_dockReservations > 0; }
  // Workspace keys of the overlay workspaces currently open on `outputFilter`
  // (nullptr = every output). Empty unless the active workspace backend tracks them.
  std::vector<std::string> openOverlayWorkspaceKeys(OutputHandle* outputFilter = nullptr) const;
  bool hasOnScreenOverlay(OutputHandle* outputFilter = nullptr) const;

  // Workspace alerts: user-requested "attention" markers overlaid onto the
  // workspace model by reusing Workspace::id (no new per-backend identifier).
  void setWorkspaceAlertService(WorkspaceAlertService* service) noexcept;
  bool isKnownWorkspaceAlertKey(std::string_view workspaceId) const;
  std::optional<std::string> workspaceAlertKeyForWindow(std::string_view windowId) const;
  std::size_t clearActiveWorkspaceAlerts(OutputHandle* output);
  std::size_t clearActiveWorkspaceAlerts();
  bool supportsTaskbarWorkspaceGrouping() const noexcept;

  bool cycleKeyboardLayout() const;
  bool hasKeyboardLayoutBackend() const noexcept;
  std::optional<KeyboardLayoutState> keyboardLayoutState() const;
  std::string currentKeyboardLayoutName() const;
  std::vector<std::string> keyboardLayoutNames() const;

  void setKeyboardLayoutChangeCallback(ChangeCallback callback);
  void addKeyboardLayoutPollFds(std::vector<pollfd>& fds) const;
  void dispatchKeyboardLayoutPoll(const std::vector<pollfd>& fds, std::size_t startIdx);

  bool requestSessionExit() const;
  bool setOutputPower(bool on) const;
  bool shouldSuppressLockTransition() const;

  bool tracksOverviewState() const noexcept;
  bool hasOverviewState() const noexcept;
  bool isOverviewOpen() const noexcept;

  compositors::CompositorEventSubscriptions& eventSubscriptions() noexcept { return *m_eventSubscriptions; }

private:
  struct WorkspaceModelSnapshot {
    std::uint32_t outputName = 0;
    std::vector<Workspace> workspaces;
    std::vector<WorkspaceWindowAssignment> assignments;
  };

  void notifyToplevelsChanged();
  void dispatchToplevelsChanged();
  std::string connectorNameForOutput(OutputHandle* output) const;
  std::vector<WorkspaceModelSnapshot> workspaceModelSnapshot() const;
  static bool sameWorkspaceModelSnapshot(
      const std::vector<WorkspaceModelSnapshot>& lhs, const std::vector<WorkspaceModelSnapshot>& rhs
  );

  DisplayConnection& m_displayConnection;
  WorkspaceAlertService* m_workspaceAlertService = nullptr;
  std::unique_ptr<compositors::CompositorEventSubscriptions> m_eventSubscriptions;
  mutable std::optional<bool> m_lastRequestedOutputPowerState;
  std::unique_ptr<BspwmWorkspaceBackend> m_bspwm;
  // Shared with the release callbacks, which can outlive the platform during teardown.
  std::shared_ptr<int> m_dockReservations = std::make_shared<int>(0);
  std::unique_ptr<KeyboardLayoutBackend> m_keyboardLayoutBackend;
  ChangeCallback m_workspaceChangeCallback;
  ChangeCallback m_overviewChangeCallback;
  ChangeCallback m_keyboardLayoutChangeCallback;
  ChangeCallback m_toplevelChangeCallback;
  bool m_toplevelNotifyPending = false;
  std::shared_ptr<int> m_lifetime = std::make_shared<int>(0);
  std::vector<WorkspaceModelSnapshot> m_lastWorkspaceModelSnapshot;
  std::optional<std::string> m_lastFocusedCompositorWindowId;
  bool m_initialized = false;
};

#include "compositors/compositor_platform.h"

#include "compositors/bspwm/bspwm_workspace_backend.h"
#include "compositors/compositor_detect.h"
#include "compositors/compositor_event_subscriptions.h"
#include "compositors/workspace_alert_service.h"
#include "core/deferred_call.h"
#include "display_connection.h"
#include "shell/display/toplevel_info.h"
#include "system/app_identity.h"
#include "util/string_utils.h"
#include "x11/x11_connection.h"

#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace {

  ToplevelInfo bspwmToplevelInfo(const WorkspaceWindow& window, const BspwmWorkspaceBackend& backend) {
    return ToplevelInfo{
        .title = window.title,
        .appId = window.appId,
        .identifier = window.windowId,
        .outputAnnounced = !window.outputName.empty(),
        .exactIdentity = true,
        .iconName = {},
        .iconPixels = backend.windowIcon(window.windowId),
        .minimizeState = window.minimizeState,
    };
  }

} // namespace

CompositorPlatform::CompositorPlatform(DisplayConnection& displayConnection)
    : m_displayConnection(displayConnection),
      m_eventSubscriptions(std::make_unique<compositors::CompositorEventSubscriptions>()),
      m_bspwm(std::make_unique<BspwmWorkspaceBackend>()) {}

CompositorPlatform::~CompositorPlatform() { cleanup(); }

void CompositorPlatform::initialize() {
  if (m_initialized) {
    return;
  }
  m_initialized = true;

  if (m_displayConnection.x11Connection) {
    m_keyboardLayoutBackend = m_displayConnection.x11Connection->keyboardBackend();
  }
  m_bspwm->setOutputNameResolver([this](OutputHandle* output) { return connectorNameForOutput(output); });
  m_bspwm->setOutputGeometryResolver(
      [this](std::string_view name) -> std::optional<BspwmWorkspaceBackend::OutputGeometry> {
        const auto& current = outputs();
        const auto output = std::ranges::find(current, name, &DisplayOutput::connectorName);
        if (output == current.end() || !output->hasUsableGeometry()) {
          return std::nullopt;
        }
        return BspwmWorkspaceBackend::OutputGeometry{
            output->logicalX,
            output->logicalY,
            output->effectiveLogicalWidth(),
            output->effectiveLogicalHeight(),
        };
      }
  );
  m_bspwm->setWindowChangeCallback([this] { notifyToplevelsChanged(); });
  setWorkspaceChangeCallback(m_workspaceChangeCallback);
  m_bspwm->initialize();
}

void CompositorPlatform::setX11Outputs(std::vector<DisplayOutput> outputs) {
  m_displayConnection.setX11Outputs(std::move(outputs));
}

void CompositorPlatform::cleanup() {
  m_bspwm->cleanup();
  m_initialized = false;
}

bool CompositorPlatform::hasGammaControl() const noexcept {
  return m_displayConnection.x11Connection != nullptr && m_displayConnection.x11Connection->hasGammaControl();
}

const std::vector<DisplayOutput>& CompositorPlatform::outputs() const noexcept { return m_displayConnection.outputs(); }

const DisplayOutput* CompositorPlatform::findOutputById(std::uint32_t outputId) const {
  const auto& current = outputs();
  const auto found = std::ranges::find(current, outputId, &DisplayOutput::name);
  return found != current.end() ? &*found : nullptr;
}

const DisplayOutput* CompositorPlatform::findOutputByHandle(OutputHandle* output) const {
  return m_displayConnection.findOutputByHandle(output);
}

OutputHandle* CompositorPlatform::outputForSurface(SurfaceHandle* surface) const noexcept {
  return m_displayConnection.outputForSurface(surface);
}

bool CompositorPlatform::hasPointerPosition() const noexcept { return m_displayConnection.hasPointerPosition(); }

SurfaceHandle* CompositorPlatform::lastPointerSurface() const noexcept {
  return m_displayConnection.lastPointerSurface();
}

SurfaceHandle* CompositorPlatform::lastKeyboardSurface() const noexcept {
  return m_displayConnection.lastKeyboardSurface();
}

double CompositorPlatform::lastPointerX() const noexcept { return m_displayConnection.lastPointerX(); }

double CompositorPlatform::lastPointerY() const noexcept { return m_displayConnection.lastPointerY(); }

std::uint32_t CompositorPlatform::lastInputSerial() const noexcept { return m_displayConnection.lastInputSerial(); }

void CompositorPlatform::setCursorShape(std::uint32_t serial, std::uint32_t shape) {
  m_displayConnection.setCursorShape(serial, shape);
}

OutputHandle* CompositorPlatform::focusedInteractiveOutput(std::chrono::milliseconds) const {
  return activeToplevelOutput();
}

OutputHandle* CompositorPlatform::preferredInteractiveOutput(std::chrono::milliseconds pointerMaxAge) const {
  if (OutputHandle* focused = focusedInteractiveOutput(pointerMaxAge); focused != nullptr) {
    return focused;
  }

  const auto& outputs = m_displayConnection.outputs();
  const auto it = std::ranges::find_if(outputs, [](const DisplayOutput& output) {
    return output.done && output.output != nullptr && output.hasUsableGeometry();
  });
  return it != outputs.end() ? it->output : nullptr;
}

std::optional<ActiveToplevel> CompositorPlatform::activeToplevel() const {
  if (const auto focused = m_bspwm->focusedWindowId(); focused.has_value()) {
    if (const auto* window = m_bspwm->findWindow(*focused); window != nullptr) {
      return ActiveToplevel{.title = window->title, .appId = window->appId, .identifier = window->windowId};
    }
  }
  return std::nullopt;
}

bool CompositorPlatform::hasFullscreenToplevel() const { return m_bspwm->hasFullscreenToplevel(); }

const DisplayOutput* CompositorPlatform::focusedX11Output() const {
  if (m_bspwm == nullptr) {
    return nullptr;
  }
  const auto& current = outputs();
  const auto focused = std::ranges::find_if(current, [this](const auto& output) {
    return m_bspwm->isFocusedOutput(output.connectorName);
  });
  return focused != current.end() ? &*focused : nullptr;
}

OutputHandle* CompositorPlatform::activeToplevelOutput() const {
  const auto* focused = focusedX11Output();
  return focused != nullptr ? focused->output : nullptr;
}

std::vector<std::string> CompositorPlatform::runningAppIds(OutputHandle* outputFilter) const {
  return runningAppIds(connectorNameForOutput(outputFilter));
}

std::vector<std::string> CompositorPlatform::runningAppIds(const std::string& connector) const {
  std::vector<std::string> ids;
  for (const auto& window : m_bspwm->workspaceWindows(connector)) {
    if (!window.appId.empty() && std::ranges::find(ids, window.appId) == ids.end()) {
      ids.push_back(window.appId);
    }
  }
  return ids;
}

std::vector<ToplevelInfo> CompositorPlatform::windowsForApp(
    const std::string& idLower, const std::string& wmClassLower, OutputHandle* outputFilter
) const {
  return windowsForApp(idLower, wmClassLower, connectorNameForOutput(outputFilter));
}

std::vector<ToplevelInfo> CompositorPlatform::windowsForApp(
    const std::string& idLower, const std::string& wmClassLower, const std::string& connector
) const {
  std::vector<ToplevelInfo> result;
  for (const auto& window : m_bspwm->workspaceWindows(connector)) {
    if (app_identity::matchesLower(StringUtils::toLower(window.appId), idLower, wmClassLower, {})) {
      result.push_back(bspwmToplevelInfo(window, *m_bspwm));
    }
  }
  return result;
}

std::vector<ToplevelInfo> CompositorPlatform::windowsWithoutAppId(OutputHandle* outputFilter) const {
  std::vector<ToplevelInfo> result;
  for (const auto& window : m_bspwm->workspaceWindows(outputFilter)) {
    if (window.appId.empty()) {
      result.push_back(bspwmToplevelInfo(window, *m_bspwm));
    }
  }
  return result;
}

std::vector<ToplevelInfo> CompositorPlatform::enrichedWindowsForApp(
    const std::string& idLower, const std::string& wmClassLower, OutputHandle* outputFilter
) const {
  return windowsForApp(idLower, wmClassLower, outputFilter);
}

std::vector<ToplevelInfo> CompositorPlatform::enrichedWindowsWithoutAppId(OutputHandle* outputFilter) const {
  return windowsWithoutAppId(outputFilter);
}

bool CompositorPlatform::hasExactWindowIdentity() const noexcept { return m_bspwm->hasExactWindowIdentity(); }

void CompositorPlatform::activateToplevelForAppId(std::string_view appId) {
  if (appId.empty()) {
    return;
  }
  const std::string idLower = StringUtils::toLower(appId);
  const auto windows = windowsForApp(idLower, idLower);
  if (windows.empty()) {
    return;
  }
  activateToplevelInfo(windows.back());
}

void CompositorPlatform::activateToplevelInfo(const ToplevelInfo& window) {
  if (!window.identifier.empty()) {
    m_bspwm->focusWindowById(window.identifier);
  }
}

std::optional<WindowMinimizeState> CompositorPlatform::windowMinimizeState(const ToplevelInfo& window) const {
  return m_bspwm->windowMinimizeState(window.identifier);
}

bool CompositorPlatform::minimizeToplevelInfo(const ToplevelInfo& window) {
  const auto state = windowMinimizeState(window);
  if (!state.has_value() || !state->minimizable || state->minimized) {
    return false;
  }
  return m_bspwm->minimizeWindowById(window.identifier);
}

void CompositorPlatform::activateOrMinimizeToplevelInfo(const ToplevelInfo& window) {
  const auto state = windowMinimizeState(window);
  const bool focused = !window.identifier.empty() && focusedCompositorWindowId() == window.identifier;
  if (state.has_value() && !state->minimized && state->minimizable && focused) {
    (void)minimizeToplevelInfo(window);
    return;
  }
  activateToplevelInfo(window);
}

std::optional<bool> CompositorPlatform::hasUnminimizedToplevels(OutputHandle* outputFilter) const {
  bool sawWindow = false;
  bool unknown = false;
  const auto inspect = [&](const std::vector<ToplevelInfo>& windows) {
    for (const auto& window : windows) {
      sawWindow = true;
      if (!window.minimizeState.has_value()) {
        unknown = true;
      } else if (!window.minimizeState->minimized) {
        return true;
      }
    }
    return false;
  };
  for (const auto& appId : runningAppIds(outputFilter)) {
    const auto lower = StringUtils::toLower(appId);
    if (inspect(enrichedWindowsForApp(lower, lower, outputFilter))) {
      return true;
    }
  }
  if (inspect(enrichedWindowsWithoutAppId(outputFilter))) {
    return true;
  }
  return sawWindow && !unknown ? std::optional(false) : std::nullopt;
}

void CompositorPlatform::closeToplevelInfo(const ToplevelInfo& window) {
  if (!window.identifier.empty()) {
    m_bspwm->closeWindowById(window.identifier);
  }
}

void CompositorPlatform::setToplevelChangeCallback(ChangeCallback callback) {
  m_toplevelChangeCallback = std::move(callback);
}

void CompositorPlatform::notifyToplevelsChanged() {
  if (m_toplevelNotifyPending) {
    return;
  }
  m_toplevelNotifyPending = true;
  DeferredCall::callLater([this, alive = std::weak_ptr<int>(m_lifetime)] {
    if (alive.expired()) {
      return;
    }
    m_toplevelNotifyPending = false;
    dispatchToplevelsChanged();
  });
}

void CompositorPlatform::dispatchToplevelsChanged() {
  if (m_toplevelChangeCallback) {
    m_toplevelChangeCallback();
  }
}

std::optional<std::string> CompositorPlatform::compositorWindowIdForToplevelInfo(const ToplevelInfo& info) const {
  if (m_bspwm->findWindow(info.identifier) != nullptr) {
    return info.identifier;
  }
  return std::nullopt;
}

bool CompositorPlatform::isCompositorWindowIdKnown(const std::string_view windowId) const {
  return m_bspwm->findWindow(windowId) != nullptr;
}

std::optional<std::string> CompositorPlatform::focusedCompositorWindowId() const { return m_bspwm->focusedWindowId(); }

void CompositorPlatform::setWorkspaceChangeCallback(ChangeCallback callback) {
  m_workspaceChangeCallback = std::move(callback);
  m_lastWorkspaceModelSnapshot = workspaceModelSnapshot();
  m_lastFocusedCompositorWindowId = focusedCompositorWindowId();
  auto wrapper = [this] {
    auto nextSnapshot = workspaceModelSnapshot();
    auto nextFocused = focusedCompositorWindowId();
    if (sameWorkspaceModelSnapshot(nextSnapshot, m_lastWorkspaceModelSnapshot)
        && nextFocused == m_lastFocusedCompositorWindowId) {
      return;
    }
    m_lastWorkspaceModelSnapshot = std::move(nextSnapshot);
    m_lastFocusedCompositorWindowId = std::move(nextFocused);
    if (m_workspaceChangeCallback) {
      m_workspaceChangeCallback();
    }
  };

  m_bspwm->setChangeCallback(std::move(wrapper));
}

void CompositorPlatform::setOverviewChangeCallback(ChangeCallback callback) {
  m_overviewChangeCallback = std::move(callback);
  if (m_bspwm != nullptr) {
    m_bspwm->setOverviewChangeCallback(m_overviewChangeCallback);
  }
}

void CompositorPlatform::activateWorkspace(const std::string& id) { m_bspwm->activate(id); }

void CompositorPlatform::activateWorkspace(OutputHandle* output, const std::string& id) {
  m_bspwm->activateForOutput(output, id);
}

void CompositorPlatform::activateWorkspace(OutputHandle* output, const Workspace& workspace) {
  m_bspwm->activateForOutput(output, workspace);
}

void CompositorPlatform::activateWorkspace(const DisplayOutput& output, const Workspace& workspace) {
  m_bspwm->activateOnOutput(output.connectorName, workspace.id);
}

std::size_t CompositorPlatform::addWorkspacePollFds(std::vector<pollfd>& fds) const {
  const auto start = fds.size();
  if (m_bspwm->pollFd() >= 0) {
    fds.push_back({.fd = m_bspwm->pollFd(), .events = m_bspwm->pollEvents(), .revents = 0});
  }
  return start;
}

int CompositorPlatform::workspacePollTimeoutMs() const noexcept { return m_bspwm->pollTimeoutMs(); }

void CompositorPlatform::dispatchWorkspacePoll(const std::vector<pollfd>& fds, std::size_t startIdx) {
  std::size_t index = startIdx;
  if (m_bspwm != nullptr) {
    short revents = 0;
    if (m_bspwm->pollFd() >= 0 && index < fds.size() && fds[index].fd == m_bspwm->pollFd()) {
      revents = fds[index].revents;
    }
    m_bspwm->dispatchPoll(revents);
  }
}

std::vector<Workspace> CompositorPlatform::workspaces() const { return workspaces(nullptr); }

std::vector<Workspace> CompositorPlatform::workspaces(OutputHandle* output) const {
  std::vector<Workspace> current;
  m_bspwm->apply(current, connectorNameForOutput(output));
  if (m_workspaceAlertService != nullptr) {
    m_workspaceAlertService->applyOverlay(current);
  }
  return current;
}

std::vector<Workspace> CompositorPlatform::workspaces(const DisplayOutput& output) const {
  std::vector<Workspace> current;
  m_bspwm->apply(current, output.connectorName);
  if (m_workspaceAlertService != nullptr) {
    m_workspaceAlertService->applyOverlay(current);
  }
  return current;
}

void CompositorPlatform::setWorkspaceAlertService(WorkspaceAlertService* service) noexcept {
  m_workspaceAlertService = service;
}

bool CompositorPlatform::isKnownWorkspaceAlertKey(std::string_view workspaceId) const {
  if (workspaceId.empty()) {
    return false;
  }
  const auto& outputs = m_displayConnection.outputs();
  if (outputs.empty()) {
    return WorkspaceAlertService::isKnownWorkspaceToken(workspaceId, workspaces());
  }
  return std::ranges::any_of(outputs, [&](const auto& output) {
    return WorkspaceAlertService::isKnownWorkspaceToken(workspaceId, workspaces(output.output));
  });
}

std::optional<std::string> CompositorPlatform::workspaceAlertKeyForWindow(std::string_view windowId) const {
  if (windowId.empty()) {
    return std::nullopt;
  }
  // The assignment key is the backend's own workspace handle; the alert overlay
  // matches it against a workspace's id/name/index, so store it directly once
  // it resolves to a current workspace.
  const auto resolveForOutput = [this, windowId](OutputHandle* output) -> std::optional<std::string> {
    auto token = WorkspaceAlertService::workspaceTokenForWindow(windowId, workspaceWindowAssignments(output));
    if (token.has_value() && WorkspaceAlertService::isKnownWorkspaceToken(*token, workspaces(output))) {
      return token;
    }
    return std::nullopt;
  };

  const auto& outputs = m_displayConnection.outputs();
  if (outputs.empty()) {
    return resolveForOutput(nullptr);
  }
  for (const auto& output : outputs) {
    if (auto token = resolveForOutput(output.output); token.has_value()) {
      return token;
    }
  }
  return std::nullopt;
}

std::size_t CompositorPlatform::clearActiveWorkspaceAlerts(OutputHandle* output) {
  if (m_workspaceAlertService == nullptr || m_workspaceAlertService->empty()) {
    return 0;
  }
  return m_workspaceAlertService->clearActive(workspaces(output));
}

std::size_t CompositorPlatform::clearActiveWorkspaceAlerts() {
  if (m_workspaceAlertService == nullptr || m_workspaceAlertService->empty()) {
    return 0;
  }
  std::size_t cleared = 0;
  const auto& outputs = m_displayConnection.outputs();
  if (outputs.empty()) {
    return m_workspaceAlertService->clearActive(workspaces());
  }
  for (const auto& output : outputs) {
    cleared += m_workspaceAlertService->clearActive(workspaces(output.output));
  }
  return cleared;
}

std::unordered_map<std::string, std::vector<std::string>>
CompositorPlatform::appIdsByWorkspace(OutputHandle* outputFilter) const {
  return m_bspwm->appIdsByWorkspace(outputFilter);
}

std::vector<std::string> CompositorPlatform::workspaceDisplayKeys(OutputHandle* outputFilter) const {
  if (m_bspwm != nullptr) {
    return m_bspwm->workspaceKeys(connectorNameForOutput(outputFilter));
  }
  return {};
}

std::vector<WorkspaceWindowAssignment>
CompositorPlatform::workspaceWindowAssignments(OutputHandle* outputFilter) const {
  return workspaceWindowAssignments(connectorNameForOutput(outputFilter));
}

std::function<void()>
CompositorPlatform::reserveDockSpace(const std::string& connector, std::string_view edge, int depth) {
  auto release = m_bspwm->reserveDockSpace(connector, edge, depth);
  if (depth <= 0) {
    return release;
  }
  // Counted even when bspwm already had enough padding: the dock's strut still claims that edge.
  ++*m_dockReservations;
  return [count = m_dockReservations, release = std::move(release)] {
    --*count;
    if (release) {
      release();
    }
  };
}

std::vector<WorkspaceWindowAssignment>
CompositorPlatform::workspaceWindowAssignments(const std::string& connector) const {
  const auto windows = m_bspwm->workspaceWindows(connector);

  std::vector<WorkspaceWindowAssignment> result;
  result.reserve(windows.size());
  for (const auto& window : windows) {
    result.push_back(
        WorkspaceWindowAssignment{
            .windowId = window.windowId,
            .workspaceKey = window.workspaceKey,
            .appId = window.appId,
            .title = window.title,
            .x = window.x,
            .y = window.y,
            .iconName = {},
            .iconPixels = m_bspwm->windowIcon(window.windowId),
            .minimizeState = window.minimizeState,
        }
    );
  }
  return result;
}

std::vector<std::string> CompositorPlatform::openOverlayWorkspaceKeys(OutputHandle* outputFilter) const {
  return m_bspwm->openOverlayWorkspaceKeys(outputFilter);
}

bool CompositorPlatform::hasOnScreenOverlay(OutputHandle* outputFilter) const {
  return m_bspwm != nullptr && m_bspwm->hasOnScreenOverlay(connectorNameForOutput(outputFilter));
}

bool CompositorPlatform::supportsTaskbarWorkspaceGrouping() const noexcept {
  return !m_bspwm->workspaceKeys({}).empty();
}

void CompositorPlatform::focusCompositorWindow(const std::string& windowId, bool warpPointer) const {
  m_bspwm->focusWindowById(windowId, warpPointer);
}

void CompositorPlatform::prepareAppLaunchOnOutput(OutputHandle* output) {
  if (output != nullptr) {
    (void)m_bspwm->focusOutput(connectorNameForOutput(output));
  }
}

void CompositorPlatform::prepareAppLaunchOnOutput(const std::string& connector) {
  if (!connector.empty()) {
    (void)m_bspwm->focusOutput(connector);
  }
}

void CompositorPlatform::moveToplevelToOutput(const ToplevelInfo& window, OutputHandle* output) {
  if (output != nullptr) {
    (void)m_bspwm->moveWindowToOutput(window.identifier, connectorNameForOutput(output));
  }
}

bool CompositorPlatform::cycleKeyboardLayout() const {
  return m_keyboardLayoutBackend != nullptr && m_keyboardLayoutBackend->cycleLayout();
}

bool CompositorPlatform::hasKeyboardLayoutBackend() const noexcept {
  return m_keyboardLayoutBackend != nullptr && m_keyboardLayoutBackend->isAvailable();
}

std::optional<KeyboardLayoutState> CompositorPlatform::keyboardLayoutState() const {
  if (m_keyboardLayoutBackend == nullptr) {
    return std::nullopt;
  }
  return m_keyboardLayoutBackend->layoutState();
}

std::string CompositorPlatform::currentKeyboardLayoutName() const {
  if (m_keyboardLayoutBackend != nullptr) {
    if (auto backendName = m_keyboardLayoutBackend->currentLayoutName();
        backendName.has_value() && !backendName->empty()) {
      return *backendName;
    }
  }
  return {};
}

std::vector<std::string> CompositorPlatform::keyboardLayoutNames() const {
  const auto state = keyboardLayoutState();
  return state ? state->names : std::vector<std::string>{};
}

void CompositorPlatform::setKeyboardLayoutChangeCallback(ChangeCallback callback) {
  m_keyboardLayoutChangeCallback = std::move(callback);
  if (m_keyboardLayoutBackend != nullptr) {
    m_keyboardLayoutBackend->setChangeCallback(m_keyboardLayoutChangeCallback);
  }
}

void CompositorPlatform::addKeyboardLayoutPollFds(std::vector<pollfd>& fds) const {
  if (m_keyboardLayoutBackend != nullptr && m_keyboardLayoutBackend->pollFd() >= 0) {
    fds.push_back(
        {.fd = m_keyboardLayoutBackend->pollFd(), .events = m_keyboardLayoutBackend->pollEvents(), .revents = 0}
    );
  }
}

void CompositorPlatform::dispatchKeyboardLayoutPoll(const std::vector<pollfd>& fds, std::size_t startIdx) {
  if (m_keyboardLayoutBackend != nullptr && m_keyboardLayoutBackend->pollFd() >= 0 && startIdx < fds.size()) {
    m_keyboardLayoutBackend->dispatchPoll(fds[startIdx].revents);
  }
}

bool CompositorPlatform::requestSessionExit() const { return m_bspwm->requestSessionExit(); }

bool CompositorPlatform::setOutputPower(bool on) const {
  if (!m_displayConnection.x11Connection || !m_displayConnection.x11Connection->setPower(on)) {
    return false;
  }
  m_lastRequestedOutputPowerState = on;
  return true;
}

bool CompositorPlatform::shouldSuppressLockTransition() const { return m_lastRequestedOutputPowerState == false; }

bool CompositorPlatform::tracksOverviewState() const noexcept { return m_bspwm->canTrackOverviewState(); }

bool CompositorPlatform::hasOverviewState() const noexcept { return m_bspwm->hasOverviewState(); }

bool CompositorPlatform::isOverviewOpen() const noexcept {
  if (m_bspwm == nullptr || !m_bspwm->hasOverviewState()) {
    return true;
  }
  return m_bspwm->isOverviewOpen();
}

std::string CompositorPlatform::connectorNameForOutput(OutputHandle* output) const {
  if (output == nullptr) {
    return {};
  }
  for (const auto& candidate : m_displayConnection.outputs()) {
    if (candidate.output == output) {
      return candidate.connectorName;
    }
  }
  return {};
}

std::vector<CompositorPlatform::WorkspaceModelSnapshot> CompositorPlatform::workspaceModelSnapshot() const {
  auto sortedAssignments = [](std::vector<WorkspaceWindowAssignment> assignments) {
    std::ranges::sort(assignments, [](const auto& lhs, const auto& rhs) {
      if (lhs.windowId != rhs.windowId) {
        return lhs.windowId < rhs.windowId;
      }
      if (lhs.workspaceKey != rhs.workspaceKey) {
        return lhs.workspaceKey < rhs.workspaceKey;
      }
      return lhs.appId < rhs.appId;
    });
    return assignments;
  };

  auto makeSnapshot = [&](const DisplayOutput* output) {
    auto* outputHandle = output != nullptr ? output->output : nullptr;
    return WorkspaceModelSnapshot{
        .outputName = output != nullptr ? output->name : 0,
        .workspaces = workspaces(outputHandle),
        .assignments = sortedAssignments(workspaceWindowAssignments(outputHandle)),
    };
  };

  std::vector<WorkspaceModelSnapshot> snapshot;
  const auto& outputs = m_displayConnection.outputs();
  if (outputs.empty()) {
    snapshot.push_back(makeSnapshot(nullptr));
    return snapshot;
  }

  snapshot.reserve(outputs.size());
  for (const auto& output : outputs) {
    snapshot.push_back(makeSnapshot(&output));
  }
  return snapshot;
}

bool CompositorPlatform::sameWorkspaceModelSnapshot(
    const std::vector<WorkspaceModelSnapshot>& lhs, const std::vector<WorkspaceModelSnapshot>& rhs
) {
  auto sameWorkspace = [](const Workspace& a, const Workspace& b) {
    return a.id == b.id
        && a.name == b.name
        && a.coordinates == b.coordinates
        && a.active == b.active
        && a.urgent == b.urgent
        && a.occupied == b.occupied;
  };
  auto sameAssignment = [](const WorkspaceWindowAssignment& a, const WorkspaceWindowAssignment& b) {
    return a.windowId == b.windowId
        && a.workspaceKey == b.workspaceKey
        && a.appId == b.appId
        && a.title == b.title
        && a.x == b.x
        && a.y == b.y;
  };

  if (lhs.size() != rhs.size()) {
    return false;
  }
  for (std::size_t i = 0; i < lhs.size(); ++i) {
    if (lhs[i].outputName != rhs[i].outputName
        || lhs[i].workspaces.size() != rhs[i].workspaces.size()
        || lhs[i].assignments.size() != rhs[i].assignments.size()) {
      return false;
    }
    for (std::size_t w = 0; w < lhs[i].workspaces.size(); ++w) {
      if (!sameWorkspace(lhs[i].workspaces[w], rhs[i].workspaces[w])) {
        return false;
      }
    }
    for (std::size_t a = 0; a < lhs[i].assignments.size(); ++a) {
      if (!sameAssignment(lhs[i].assignments[a], rhs[i].assignments[a])) {
        return false;
      }
    }
  }
  return true;
}

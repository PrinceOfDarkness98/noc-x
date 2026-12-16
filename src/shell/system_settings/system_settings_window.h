#pragma once

#include "core/timer_manager.h"
#include "render/animation/animation_manager.h"
#include "render/scene/input_dispatcher.h"
#include "render/scene/node.h"
#include "shell/system_settings/system_settings_page.h"
#include "ui/controls/scroll_view.h"
#include "x11/x11_toplevel.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class Box;
class ClipboardService;
class CompositorPlatform;
class ConfigService;
class DisplayConnection;
class Flex;
class Input;
class RenderContext;
class SelectDropdownPopup;
struct KeyboardEvent;
struct PointerEvent;

namespace scripting {
  class PluginManager;
} // namespace scripting

namespace system_settings {
  class DisplaysPage;
  class TilingPage;
} // namespace system_settings

// Opt-in System Settings window ([system_settings] enabled) for X11 desktop controls: displays, bspwm,
// window rules and sxhkd keybinds. Owns its toplevel and scene; pages stage edits until Apply, and closing
// the window discards staged edits.
class SystemSettingsWindow {
public:
  SystemSettingsWindow();
  ~SystemSettingsWindow();

  SystemSettingsWindow(const SystemSettingsWindow&) = delete;
  SystemSettingsWindow& operator=(const SystemSettingsWindow&) = delete;

  void initialize(
      DisplayConnection& displayConnection, ConfigService& config, RenderContext& renderContext,
      CompositorPlatform& platform, scripting::PluginManager& plugins, ClipboardService& clipboard
  );

  [[nodiscard]] bool featureEnabled() const;
  // True when an X11 connection and renderer exist, so open() can create the window.
  [[nodiscard]] bool x11Available() const;
  void open();
  void close();
  void toggle();
  // Steps the focused bspwm workspace to the next or previous enabled Tiling layout, open or not.
  void cycleLayout(bool forward);
  [[nodiscard]] bool isOpen() const noexcept { return m_surface != nullptr && m_surface->isRunning(); }

  void setTextScale(float scale);
  void requestRedraw();
  void onFontChanged();
  void onPluginsChanged();
  void onOutputsChanged();

private:
  struct Category {
    std::string titleKey;
    bool expanded = true;
    std::vector<system_settings::Page*> pages;
  };

  void destroyWindow();
  // Subscribed in initialize(): config reloads refresh rows bound to config keys and close the window when the
  // feature is turned off.
  void onConfigReloaded();
  void onPointerEvent(const PointerEvent& event);
  void onKeyboardEvent(const KeyboardEvent& event);
  void prepareFrame(bool needsUpdate, bool needsLayout);
  void buildScene(float width, float height);
  void resizeSceneChrome(float width, float height);
  void requestSceneRebuild();
  void requestContentRebuild();
  void rebuildContent();
  void clearArmedResets() noexcept;
  void clearGroupJumpRow();
  void updateGroupJumpRowVisibility();
  [[nodiscard]] bool headerDragRegionContains(float sceneX, float sceneY) const;
  [[nodiscard]] float uiScale() const;

  [[nodiscard]] std::unique_ptr<Flex> buildHeaderRow(float scale);
  [[nodiscard]] std::unique_ptr<Flex> buildFilterRow(float scale);
  [[nodiscard]] std::unique_ptr<Node> buildSidebar(float scale);
  [[nodiscard]] std::unique_ptr<Node> buildPageNode(system_settings::Page& page);
  [[nodiscard]] system_settings::PageFilter pageFilter() const;
  [[nodiscard]] system_settings::PageCallbacks pageCallbacks(system_settings::Page& page);
  [[nodiscard]] bool anyPageHasPending() const;

  DisplayConnection* m_displayConnection = nullptr;
  ConfigService* m_config = nullptr;
  RenderContext* m_renderContext = nullptr;
  CompositorPlatform* m_platform = nullptr;
  scripting::PluginManager* m_plugins = nullptr;
  std::optional<float> m_textScale;

  // Declared first so it outlives the scene: ~Node() cancels its animations.
  AnimationManager m_animations;
  std::vector<std::unique_ptr<system_settings::Page>> m_pages;
  system_settings::DisplaysPage* m_displaysPage = nullptr;
  system_settings::TilingPage* m_tilingPage = nullptr;
  std::vector<Category> m_categories;
  system_settings::Page* m_activePage = nullptr;

  std::unique_ptr<x11::Toplevel> m_surface;
  std::unique_ptr<SelectDropdownPopup> m_selectPopup;
  std::unique_ptr<Node> m_sceneRoot;
  InputDispatcher m_inputDispatcher;
  Box* m_background = nullptr;
  Flex* m_mainContainer = nullptr;
  Flex* m_headerRow = nullptr;
  Flex* m_pageContainer = nullptr;
  Flex* m_groupJumpRow = nullptr;
  Input* m_searchInput = nullptr;
  bool m_pointerInside = false;

  ScrollViewState m_sidebarScrollState;
  ScrollViewState m_contentScrollState;

  std::string m_searchQuery;
  Timer m_searchDebounceTimer;
  bool m_focusSearchOnRebuild = false;
  bool m_showAdvanced = false;
  bool m_showOverriddenOnly = false;
  std::string m_armedResetKeyPath;
  bool m_resetPageArmed = false;

  bool m_rebuildRequested = true;
  bool m_contentRebuildRequested = false;
  float m_lastSceneWidth = 0.0F;
  float m_lastSceneHeight = 0.0F;
};

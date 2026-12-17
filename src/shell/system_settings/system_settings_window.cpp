#include "shell/system_settings/system_settings_window.h"

#include "compositors/compositor_platform.h"
#include "config/config_service.h"
#include "config/config_types.h"
#include "core/deferred_call.h"
#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "core/log.h"
#include "core/ui_phase.h"
#include "display/input_events.h"
#include "display_connection.h"
#include "i18n/i18n.h"
#include "render/render_context.h"
#include "render/scene/input_area.h"
#include "shell/system_settings/bspwm_page.h"
#include "shell/system_settings/compositor_page.h"
#include "shell/system_settings/displays_page.h"
#include "shell/system_settings/keybinds_page.h"
#include "shell/system_settings/mouse_page.h"
#include "shell/system_settings/system_settings_rows.h"
#include "shell/system_settings/tiling_page.h"
#include "shell/system_settings/window_rules_page.h"
#include "ui/builders.h"
#include "ui/controls/box.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/select_dropdown_popup.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "util/clamp.h"
#include "util/string_utils.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <linux/input-event-codes.h>
#include <numbers>
#include <utility>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace {

  constexpr Logger kLog("system-settings");

  // Coalesces typing into one cross-page rebuild.
  constexpr auto kSearchDebounceInterval = std::chrono::milliseconds(120);

  constexpr float kWindowOutputFraction = 0.66F;
  constexpr float kGoldenRatio = std::numbers::phi_v<float>;
  constexpr float kWindowWidth = 1100.0F;
  constexpr float kWindowHeight = 620.0F;
  constexpr float kWindowMinWidth = 860.0F;
  constexpr float kWindowMinHeight = 480.0F;

  constexpr float kSidebarWidth = 220.0F;
  constexpr float kSidebarPadding = 6.0F;
  constexpr float kSidebarGap = 2.0F;
  constexpr float kPrimaryNavGlyphSize = 18.0F;
  constexpr float kPrimaryNavGap = 6.0F;
  constexpr float kPrimaryNavPaddingH = 10.0F;
  constexpr float kSearchWidth = 320.0F;

  void removeAllChildren(Flex& flex) {
    while (!flex.children().empty()) {
      (void)flex.removeChild(flex.children().back().get());
    }
  }

} // namespace

SystemSettingsWindow::SystemSettingsWindow() = default;

SystemSettingsWindow::~SystemSettingsWindow() { destroyWindow(); }

void SystemSettingsWindow::initialize(
    DisplayConnection& displayConnection, ConfigService& config, RenderContext& renderContext,
    CompositorPlatform& platform, scripting::PluginManager& plugins, ClipboardService& clipboard
) {
  m_displayConnection = &displayConnection;
  m_config = &config;
  m_renderContext = &renderContext;
  m_platform = &platform;
  m_plugins = &plugins;

  auto displays = std::make_unique<system_settings::DisplaysPage>(system_settings::DisplaysPageContext{
      .config = m_config,
      .platform = m_platform,
      .plugins = m_plugins,
  });
  m_displaysPage = displays.get();
  m_pages.push_back(std::move(displays));
  // Mouse edits the [pointer] config and bspwm's pointer settings, the latter through the same generated file as
  // the bspwm page.
  auto mouse = std::make_unique<system_settings::MousePage>(system_settings::MousePageContext{
      .clipboard = &clipboard,
      .config = m_config,
      .platform = m_platform,
  });
  // Compositor shows the main Settings window's Appearance → Motion rows.
  auto compositor = std::make_unique<system_settings::CompositorPage>(system_settings::CompositorPageContext{
      .config = m_config,
      .platform = m_platform,
  });
  m_categories.push_back(
      Category{
          .titleKey = "system-settings.categories.input-output",
          .expanded = true,
          .pages = {m_displaysPage, mouse.get(), compositor.get()},
      }
  );
  m_pages.push_back(std::move(mouse));
  m_pages.push_back(std::move(compositor));

  // bspwm, window rules and keybinds write Noc-X generated files that bspwmrc and sxhkd load.
  auto bspwm = std::make_unique<system_settings::BspwmPage>(system_settings::BspwmPageContext{
      .config = m_config,
      .platform = m_platform,
      .clipboard = &clipboard,
  });
  auto tiling = std::make_unique<system_settings::TilingPage>(system_settings::TilingPageContext{
      .config = m_config,
      .plugins = m_plugins,
      .clipboard = &clipboard,
  });
  m_tilingPage = tiling.get();
  auto rules = std::make_unique<system_settings::WindowRulesPage>();
  auto keybinds = std::make_unique<system_settings::KeybindsPage>();
  m_categories.push_back(
      Category{
          .titleKey = "system-settings.categories.window-manager",
          .expanded = true,
          .pages = {bspwm.get(), m_tilingPage, rules.get(), keybinds.get()},
      }
  );
  m_pages.push_back(std::move(bspwm));
  m_pages.push_back(std::move(tiling));
  m_pages.push_back(std::move(rules));
  m_pages.push_back(std::move(keybinds));
  m_activePage = m_displaysPage;
  m_config->addReloadCallback([this] { onConfigReloaded(); }, "system-settings");
}

bool SystemSettingsWindow::featureEnabled() const {
  return m_config != nullptr && m_config->config().systemSettings.enabled;
}

float SystemSettingsWindow::uiScale() const {
  return m_config != nullptr ? std::max(0.1F, m_config->config().accessibility.uiScale) : 1.0F;
}

bool SystemSettingsWindow::x11Available() const {
  return m_displayConnection != nullptr && m_renderContext != nullptr && m_displayConnection->x11Connection != nullptr;
}

void SystemSettingsWindow::open() {
  if (!featureEnabled() || m_displayConnection == nullptr || m_renderContext == nullptr) {
    return;
  }
  auto* connection = m_displayConnection->x11Connection;
  if (connection == nullptr) {
    return;
  }
  if (isOpen()) {
    m_surface->focus();
    DeferredCall::callLater([this] {
      if (m_surface != nullptr) {
        m_surface->focus();
      }
    });
    return;
  }

  const auto* info = m_platform != nullptr ? m_platform->focusedX11Output() : nullptr;
  if (info == nullptr && !m_displayConnection->outputs().empty()) {
    info = &m_displayConnection->outputs().front();
  }

  const float scale = uiScale();
  float desiredWidth = kWindowWidth * scale;
  float desiredHeight = kWindowHeight * scale;
  float minWidth = kWindowMinWidth * scale;
  float minHeight = kWindowMinHeight * scale;
  if (info != nullptr && info->hasUsableGeometry()) {
    const auto outputW = static_cast<float>(info->effectiveLogicalWidth());
    const auto outputH = static_cast<float>(info->effectiveLogicalHeight());
    minWidth = std::min(minWidth, outputW);
    minHeight = std::min(minHeight, outputH);
    if (outputW >= outputH) {
      desiredHeight = util::clampOrdered(outputH * kWindowOutputFraction, minHeight, outputH);
      desiredWidth = util::clampOrdered(desiredHeight * kGoldenRatio, minWidth, outputW);
    } else {
      desiredWidth = util::clampOrdered(outputW * kWindowOutputFraction, minWidth, outputW);
      desiredHeight = util::clampOrdered(desiredWidth * kGoldenRatio, minHeight, outputH);
    }
  }

  m_surface = std::make_unique<x11::Toplevel>(*m_displayConnection);
  m_surface->setRenderContext(m_renderContext);
  m_surface->renderTarget().setTextScale(m_textScale);
  m_surface->setAnimationManager(&m_animations);
  m_surface->setClosedCallback([this] { destroyWindow(); });
  m_surface->setConfigureCallback([this](std::uint32_t /*width*/, std::uint32_t /*height*/) {
    if (m_surface != nullptr) {
      m_surface->requestLayout();
    }
  });
  m_surface->setPrepareFrameCallback([this](bool needsUpdate, bool needsLayout) {
    prepareFrame(needsUpdate, needsLayout);
  });
  m_surface->setUpdateCallback([] {});

  const x11::ToplevelConfig cfg{
      .width = std::max<std::uint32_t>(1, static_cast<std::uint32_t>(std::lround(desiredWidth))),
      .height = std::max<std::uint32_t>(1, static_cast<std::uint32_t>(std::lround(desiredHeight))),
      .minWidth = static_cast<std::uint32_t>(std::lround(minWidth)),
      .minHeight = static_cast<std::uint32_t>(std::lround(minHeight)),
      .title = i18n::tr("system-settings.window.title"),
  };
  auto geometry = connection->screenGeometry();
  if (info != nullptr) {
    geometry = {info->logicalX, info->logicalY, info->logicalWidth, info->logicalHeight};
  }
  const bool opened = m_surface->open(
      cfg, geometry, [this](const PointerEvent& event) { onPointerEvent(event); },
      [this](const KeyboardEvent& event) { onKeyboardEvent(event); }
  );
  if (!opened) {
    kLog.warn("system settings: failed to create toplevel surface");
    m_surface.reset();
    return;
  }

  m_selectPopup = std::make_unique<SelectDropdownPopup>(*m_displayConnection, *m_renderContext);
  m_selectPopup->setShadowConfig(m_config->config().shell.shadow);
  m_selectPopup->setTextScale(m_textScale);
  m_selectPopup->setNativeSurfaceFactory(m_surface->menuFactory());

  for (auto& page : m_pages) {
    page->reloadFromDisk();
  }
  m_pointerInside = false;
  m_rebuildRequested = true;
  m_contentRebuildRequested = false;
  m_lastSceneWidth = 0.0F;
  m_lastSceneHeight = 0.0F;
  m_surface->requestLayout();
}

void SystemSettingsWindow::close() {
  if (m_surface == nullptr) {
    return;
  }
  destroyWindow();
}

void SystemSettingsWindow::toggle() {
  if (isOpen()) {
    close();
  } else {
    open();
  }
}

void SystemSettingsWindow::cycleLayout(bool forward) {
  if (m_tilingPage != nullptr) {
    m_tilingPage->cycleLayout(forward);
  }
}

void SystemSettingsWindow::destroyWindow() {
  m_searchDebounceTimer.stop();
  if (m_selectPopup != nullptr) {
    m_selectPopup->closeSelectDropdown();
  }
  if (m_surface != nullptr) {
    m_inputDispatcher.pointerLeave();
    m_inputDispatcher.setSceneRoot(nullptr);
    m_surface->setSceneRoot(nullptr);
  }
  m_background = nullptr;
  m_mainContainer = nullptr;
  m_headerRow = nullptr;
  m_pageContainer = nullptr;
  m_groupJumpRow = nullptr;
  m_searchInput = nullptr;
  m_sceneRoot.reset();
  m_selectPopup.reset();
  m_surface.reset();
  m_pointerInside = false;
  m_focusSearchOnRebuild = false;
  m_searchQuery.clear();
  m_showOverriddenOnly = false;
  clearArmedResets();
  m_sidebarScrollState = {};
  m_contentScrollState = {};
  // Staged edits are discarded on close; reopening reloads current state.
  for (auto& page : m_pages) {
    page->reloadFromDisk();
  }
}

void SystemSettingsWindow::setTextScale(float scale) {
  if (m_textScale == scale) {
    return;
  }
  m_textScale = scale;
  if (m_surface != nullptr) {
    m_surface->renderTarget().setTextScale(m_textScale);
  }
  if (m_selectPopup != nullptr) {
    m_selectPopup->setTextScale(m_textScale);
  }
  requestSceneRebuild();
}

void SystemSettingsWindow::requestRedraw() {
  if (isOpen()) {
    m_surface->requestRedraw();
  }
}

void SystemSettingsWindow::onFontChanged() { requestSceneRebuild(); }

void SystemSettingsWindow::onConfigReloaded() {
  if (!isOpen()) {
    return;
  }
  if (!featureEnabled()) {
    DeferredCall::callLater([this] { close(); });
    return;
  }
  m_focusSearchOnRebuild = m_searchInput != nullptr
      && m_searchInput->inputArea() != nullptr
      && m_inputDispatcher.focusedArea() == m_searchInput->inputArea();
  requestSceneRebuild();
}

void SystemSettingsWindow::onPluginsChanged() { requestSceneRebuild(); }

void SystemSettingsWindow::onOutputsChanged() {
  if (isOpen() && m_displaysPage != nullptr) {
    m_displaysPage->onOutputsChanged();
  }
}

void SystemSettingsWindow::prepareFrame(bool /*needsUpdate*/, bool needsLayout) {
  if (m_renderContext == nullptr || m_surface == nullptr) {
    return;
  }
  const auto width = m_surface->width();
  const auto height = m_surface->height();
  if (width == 0 || height == 0) {
    return;
  }
  m_renderContext->makeCurrent(m_surface->renderTarget());
  Renderer& renderer = m_surface->renderTarget().renderer();

  const auto w = static_cast<float>(width);
  const auto h = static_cast<float>(height);
  const bool firstBuild = m_sceneRoot == nullptr;
  const bool sizeChanged = !firstBuild && (m_lastSceneWidth != w || m_lastSceneHeight != h);
  UiPhaseScope layoutPhase(UiPhase::Layout);
  if (firstBuild || m_rebuildRequested) {
    buildScene(w, h);
    m_rebuildRequested = false;
    m_contentRebuildRequested = false;
  } else if (m_contentRebuildRequested && m_sceneRoot != nullptr) {
    // Content-only rebuild keeps the filter row, so the search input keeps its focus.
    m_inputDispatcher.stashTabFocus();
    rebuildContent();
    m_inputDispatcher.restoreStashedTabFocus();
    m_contentRebuildRequested = false;
    m_sceneRoot->setSize(w, h);
    resizeSceneChrome(w, h);
    m_sceneRoot->layout(renderer);
  } else if (m_sceneRoot != nullptr && (sizeChanged || needsLayout)) {
    m_sceneRoot->setSize(w, h);
    resizeSceneChrome(w, h);
    m_sceneRoot->layout(renderer);
  }
  m_lastSceneWidth = w;
  m_lastSceneHeight = h;
}

void SystemSettingsWindow::resizeSceneChrome(float width, float height) {
  if (m_background != nullptr) {
    m_background->setSize(width, height);
  }
  if (m_mainContainer != nullptr) {
    m_mainContainer->setSize(width, height);
  }
}

void SystemSettingsWindow::requestSceneRebuild() {
  if (m_surface == nullptr) {
    return;
  }
  m_rebuildRequested = true;
  m_surface->requestLayout();
}

void SystemSettingsWindow::requestContentRebuild() {
  if (m_surface == nullptr) {
    return;
  }
  if (m_pageContainer == nullptr) {
    requestSceneRebuild();
    return;
  }
  m_contentRebuildRequested = true;
  m_surface->requestLayout();
}

void SystemSettingsWindow::clearArmedResets() noexcept {
  m_armedResetKeyPath.clear();
  m_resetPageArmed = false;
}

system_settings::PageFilter SystemSettingsWindow::pageFilter() const {
  return system_settings::PageFilter{
      .searchQuery = m_searchQuery,
      .showAdvanced = m_showAdvanced,
      .showOverriddenOnly = m_showOverriddenOnly,
  };
}

system_settings::PageCallbacks SystemSettingsWindow::pageCallbacks(system_settings::Page& page) {
  return system_settings::PageCallbacks{
      .requestRebuild =
          [this] {
            clearArmedResets();
            requestSceneRebuild();
          },
      .requestContentRebuild = [this] { requestContentRebuild(); },
      .armReset =
          [this](std::string keyPath) {
            m_armedResetKeyPath = std::move(keyPath);
            m_resetPageArmed = false;
            requestContentRebuild();
          },
      .confirmReset =
          [this, &page](const std::string& keyPath) {
            clearArmedResets();
            page.resetKeyPath(keyPath);
            requestSceneRebuild();
          },
      .jumpRow = m_groupJumpRow,
  };
}

bool SystemSettingsWindow::anyPageHasPending() const {
  return std::ranges::any_of(m_pages, [](const auto& page) { return page->hasPending(); });
}

bool SystemSettingsWindow::headerDragRegionContains(float sceneX, float sceneY) const {
  if (m_sceneRoot == nullptr || m_headerRow == nullptr) {
    return false;
  }
  float left = 0.0F;
  float top = 0.0F;
  float right = 0.0F;
  float bottom = 0.0F;
  Node::transformedBounds(m_headerRow, left, top, right, bottom);
  return sceneX >= 0.0F && sceneX < m_sceneRoot->width() && sceneY >= 0.0F && sceneY < bottom;
}

std::unique_ptr<Flex> SystemSettingsWindow::buildHeaderRow(float scale) {
  auto row = ui::row(
      {
          .align = FlexAlign::Center,
          .justify = FlexJustify::SpaceBetween,
          .gap = Style::spaceSm * scale,
      },
      ui::label({
          .text = i18n::tr("system-settings.window.title"),
          .fontSize = Style::fontSizeTitle * scale,
          .fontWeight = FontWeight::Bold,
          .color = colorSpecFromRole(ColorRole::OnSurface),
          .flexGrow = 1.0F,
      })
  );
  row->addChild(
      ui::button({
          .glyph = "close",
          .glyphSize = Style::fontSizeBody * scale,
          .variant = ButtonVariant::Default,
          .minWidth = Style::controlHeightSm * scale,
          .minHeight = Style::controlHeightSm * scale,
          .padding = Style::spaceXs * scale,
          .styleRadius = Style::radiusMd,
          .styleRadiusScale = scale,
          .onClick = [this] { DeferredCall::callLater([this] { close(); }); },
          .configure = [](Button& button) { button.setTabStop(false); },
      })
  );
  return row;
}

std::unique_ptr<Flex> SystemSettingsWindow::buildFilterRow(float scale) {
  auto filters = ui::row({
      .align = FlexAlign::Center,
      .justify = FlexJustify::Start,
      .gap = Style::spaceMd * scale,
      .fillWidth = true,
  });

  filters->addChild(
      ui::input({
          .out = &m_searchInput,
          .value = m_searchQuery,
          .placeholder = i18n::tr("settings.window.search-placeholder"),
          .fontSize = Style::fontSizeBody * scale,
          .controlHeight = Style::controlHeight * scale,
          .horizontalPadding = Style::spaceSm * scale,
          .clearButtonEnabled = true,
          .width = kSearchWidth * scale,
          .height = Style::controlHeight * scale,
          .onChange = [this](const std::string& value) {
            const bool wasSearching = !m_searchQuery.empty();
            m_searchQuery = value;
            clearArmedResets();
            if (wasSearching != !m_searchQuery.empty()) {
              // Entering or leaving search changes the filter row and sidebar highlight.
              m_searchDebounceTimer.stop();
              m_focusSearchOnRebuild = true;
              requestSceneRebuild();
            } else {
              m_searchDebounceTimer.start(kSearchDebounceInterval, [this] { requestContentRebuild(); });
            }
          },
      })
  );
  filters->addChild(ui::spacer());

  const auto addFilterToggle = [&](std::string label, bool checked, bool* target) {
    filters->addChild(
        ui::label({
            .text = std::move(label),
            .fontSize = Style::fontSizeBody * scale,
            .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
        })
    );
    filters->addChild(
        ui::toggle({
            .checked = checked,
            .scale = scale,
            .onChange = [this, target](bool value) {
              *target = value;
              clearArmedResets();
              requestContentRebuild();
            },
        })
    );
  };
  addFilterToggle(i18n::tr("settings.badges.advanced"), m_showAdvanced, &m_showAdvanced);
  addFilterToggle(i18n::tr("settings.window.filter-overridden"), m_showOverriddenOnly, &m_showOverriddenOnly);

  if (m_searchQuery.empty() && m_activePage != nullptr && !m_activePage->resettableKeyPaths().empty()) {
    filters->addChild(
        ui::button({
            .text = i18n::tr(m_resetPageArmed ? "settings.window.reset-page-confirm" : "settings.window.reset-page"),
            .fontSize = Style::fontSizeCaption * scale,
            .variant = m_resetPageArmed ? ButtonVariant::Destructive : ButtonVariant::Ghost,
            .minHeight = Style::controlHeightSm * scale,
            .paddingV = Style::spaceXs * scale,
            .paddingH = Style::spaceSm * scale,
            .radius = Style::scaledRadiusMd(scale),
            .onClick = [this] {
              if (!m_resetPageArmed) {
                m_resetPageArmed = true;
                m_armedResetKeyPath.clear();
                requestSceneRebuild();
                return;
              }
              clearArmedResets();
              if (m_activePage != nullptr) {
                m_activePage->resetAll();
              }
              requestSceneRebuild();
            },
        })
    );
  }

  // While searching, results span pages, so Apply flushes every page with staged edits.
  const bool activePending = m_activePage != nullptr && m_activePage->hasPending();
  const bool hasPending = m_searchQuery.empty() ? activePending : anyPageHasPending();
  filters->addChild(
      ui::button({
          .text = i18n::tr("common.actions.apply"),
          .fontSize = Style::fontSizeCaption * scale,
          .enabled = hasPending,
          .variant = ButtonVariant::Primary,
          .minHeight = Style::controlHeightSm * scale,
          .paddingV = Style::spaceXs * scale,
          .paddingH = Style::spaceMd * scale,
          .radius = Style::scaledRadiusMd(scale),
          .onClick = [this] {
            DeferredCall::callLater([this] {
              clearArmedResets();
              if (m_searchQuery.empty()) {
                if (m_activePage != nullptr) {
                  m_activePage->applyAll();
                }
              } else {
                for (auto& page : m_pages) {
                  if (page->hasPending()) {
                    page->applyAll();
                  }
                }
              }
              requestSceneRebuild();
            });
          },
      })
  );
  return filters;
}

std::unique_ptr<Node> SystemSettingsWindow::buildSidebar(float scale) {
  auto sidebarScroll = ui::scrollView({
      .state = &m_sidebarScrollState,
      .scrollbarVisible = true,
      .viewportPaddingH = 0.0F,
      .viewportPaddingV = 0.0F,
      .fill = clearColorSpec(),
      .radius = Style::scaledRadiusXl(scale),
      .minWidth = kSidebarWidth * scale,
      .fillHeight = true,
      .width = kSidebarWidth * scale,
      .height = 0.0F,
      .configure = [](ScrollView& scrollView) { scrollView.clearBorder(); },
  });
  auto* nav = sidebarScroll->content();
  nav->setDirection(FlexDirection::Vertical);
  nav->setAlign(FlexAlign::Stretch);
  nav->setGap(kSidebarGap * scale);
  nav->setPadding(kSidebarPadding * scale);

  for (auto& category : m_categories) {
    nav->addChild(
        ui::button({
            .text = i18n::tr(category.titleKey),
            .glyph = category.expanded ? "chevron-down" : "chevron-right",
            .fontSize = Style::fontSizeBody * scale,
            .glyphSize = kPrimaryNavGlyphSize * scale,
            .contentAlign = ButtonContentAlign::Start,
            .variant = ButtonVariant::Tab,
            .minHeight = Style::controlHeight * scale,
            .paddingV = Style::spaceXs * scale,
            .paddingH = kPrimaryNavPaddingH * scale,
            .gap = kPrimaryNavGap * scale,
            .radius = Style::scaledRadiusMd(scale),
            .onClick =
                [this, expanded = &category.expanded] {
                  *expanded = !*expanded;
                  clearArmedResets();
                  requestSceneRebuild();
                },
            .configure =
                [](Button& button) {
                  if (button.label() != nullptr) {
                    button.label()->setFontWeight(FontWeight::Bold);
                  }
                  button.setTabStop(false);
                },
        })
    );
    if (!category.expanded) {
      continue;
    }
    for (auto* page : category.pages) {
      // No page is highlighted while search results span every page.
      const bool selected = m_searchQuery.empty() && m_activePage == page;
      nav->addChild(
          ui::button({
              .text = page->title(),
              .glyph = std::string(page->glyph()),
              .fontSize = Style::fontSizeCaption * scale,
              .glyphSize = Style::fontSizeCaption * scale,
              .selected = selected,
              .contentAlign = ButtonContentAlign::Start,
              .variant = ButtonVariant::Tab,
              .minHeight = Style::controlHeightSm * scale,
              .paddingTop = Style::spaceXs * scale,
              .paddingRight = Style::spaceMd * scale,
              .paddingBottom = Style::spaceXs * scale,
              .paddingLeft = Style::spaceLg * scale,
              .gap = Style::spaceXs * scale,
              .radius = Style::scaledRadiusMd(scale),
              .onClick =
                  [this, page] {
                    if (m_activePage != page) {
                      page->onActivated();
                    }
                    m_activePage = page;
                    m_searchQuery.clear();
                    clearArmedResets();
                    requestSceneRebuild();
                  },
              .configure =
                  [selected](Button& button) {
                    if (selected && button.label() != nullptr) {
                      button.label()->setFontWeight(FontWeight::Bold);
                    }
                    button.setTabStop(false);
                  },
          })
      );
    }
  }
  return sidebarScroll;
}

std::unique_ptr<Node> SystemSettingsWindow::buildPageNode(system_settings::Page& page) {
  auto filter = pageFilter();
  // A query naming the page shows all of its rows, like section names in the main Settings search.
  if (!filter.searchQuery.empty() && StringUtils::containsInsensitive(page.keywords(), filter.searchQuery)) {
    filter.searchQuery.clear();
  }
  return page.build(uiScale(), filter, m_armedResetKeyPath, pageCallbacks(page));
}

void SystemSettingsWindow::clearGroupJumpRow() {
  if (m_groupJumpRow != nullptr) {
    removeAllChildren(*m_groupJumpRow);
  }
}

void SystemSettingsWindow::updateGroupJumpRowVisibility() {
  if (m_groupJumpRow == nullptr) {
    return;
  }
  const bool show = m_searchQuery.empty() && m_groupJumpRow->children().size() >= 2;
  m_groupJumpRow->setVisible(show);
  m_groupJumpRow->setParticipatesInLayout(show);
}

void SystemSettingsWindow::rebuildContent() {
  if (m_pageContainer == nullptr) {
    return;
  }
  if (m_selectPopup != nullptr) {
    m_selectPopup->closeSelectDropdown();
  }
  clearGroupJumpRow();
  removeAllChildren(*m_pageContainer);
  if (m_searchQuery.empty()) {
    if (m_activePage != nullptr) {
      if (auto node = buildPageNode(*m_activePage); node != nullptr) {
        m_pageContainer->addChild(std::move(node));
      }
    }
    updateGroupJumpRowVisibility();
    return;
  }

  bool any = false;
  for (const auto& category : m_categories) {
    for (auto* page : category.pages) {
      if (auto node = buildPageNode(*page); node != nullptr) {
        m_pageContainer->addChild(std::move(node));
        any = true;
      }
    }
  }
  if (!any) {
    const float scale = uiScale();
    m_pageContainer->addChild(
        ui::column(
            {.align = FlexAlign::Center,
             .justify = FlexJustify::Center,
             .gap = Style::spaceSm * scale,
             .padding = Style::spaceLg * scale,
             .fillWidth = true},
            system_settings::makeLabel(
                i18n::tr("settings.window.no-results"), Style::fontSizeBody * scale,
                colorSpecFromRole(ColorRole::OnSurfaceVariant)
            )
        )
    );
  }
  updateGroupJumpRowVisibility();
}

void SystemSettingsWindow::buildScene(float width, float height) {
  const float scale = uiScale();
  if (m_selectPopup != nullptr) {
    m_selectPopup->closeSelectDropdown();
  }
  m_inputDispatcher.setSceneRoot(nullptr);
  m_background = nullptr;
  m_mainContainer = nullptr;
  m_headerRow = nullptr;
  m_pageContainer = nullptr;
  m_groupJumpRow = nullptr;
  m_searchInput = nullptr;

  m_sceneRoot = ui::node({});
  m_sceneRoot->setSize(width, height);
  m_sceneRoot->setAnimationManager(&m_animations);
  if (m_selectPopup != nullptr) {
    m_sceneRoot->setPopupContext(m_selectPopup.get());
  }

  m_sceneRoot->addChild(
      ui::box({
          .out = &m_background,
          .width = width,
          .height = height,
          .configure = [](Box& box) {
            box.setPanelStyle();
            box.setRadius(0.0F);
            box.setBorder(clearColor(), 0);
            box.setPosition(0.0F, 0.0F);
            box.setFill(colorSpecFromRole(ColorRole::Surface));
          },
      })
  );

  auto main = ui::column({
      .align = FlexAlign::Stretch,
      .justify = FlexJustify::Start,
      .gap = Style::spaceMd * scale,
      .padding = Style::spaceLg * scale,
      .width = width,
      .height = height,
  });
  auto header = buildHeaderRow(scale);
  m_headerRow = header.get();
  main->addChild(std::move(header));
  main->addChild(buildFilterRow(scale));

  auto body = ui::row({.align = FlexAlign::Stretch, .gap = Style::spaceMd * scale, .flexGrow = 1.0F});
  body->addChild(buildSidebar(scale));
  body->addChild(ui::separator());

  auto scroll = ui::scrollView({
      .state = &m_contentScrollState,
      .scrollbarVisible = true,
      .viewportPaddingH = 0.0F,
      .viewportPaddingV = Style::spaceSm * scale,
      .flexGrow = 1.0F,
      .onScrollChanged =
          [this](float /*offset*/) {
            if (m_selectPopup != nullptr) {
              m_selectPopup->closeSelectDropdown();
            }
          },
      .configure =
          [](ScrollView& scrollView) {
            scrollView.clearFill();
            scrollView.clearBorder();
          },
  });
  auto* content = scroll->content();
  content->setDirection(FlexDirection::Vertical);
  content->setAlign(FlexAlign::Stretch);
  content->setGap(Style::spaceMd * scale);
  m_pageContainer = content;

  auto contentColumn = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceSm * scale, .flexGrow = 1.0F});
  contentColumn->addChild(
      ui::row({
          .out = &m_groupJumpRow,
          .align = FlexAlign::Center,
          .wrap = true,
          .gap = Style::spaceXs * scale,
          .fillWidth = true,
          .configure = [scale](Flex& flex) { flex.setPadding(0.0F, Style::spaceLg * scale); },
      })
  );

  rebuildContent();

  contentColumn->addChild(std::move(scroll));
  body->addChild(std::move(contentColumn));
  main->addChild(std::move(body));

  Renderer& renderer = m_surface->renderTarget().renderer();
  main->layout(renderer);
  m_mainContainer = static_cast<Flex*>(m_sceneRoot->addChild(std::move(main)));

  m_inputDispatcher.setCursorShapeCallback([this](std::uint32_t serial, std::uint32_t shape) {
    m_displayConnection->setCursorShape(serial, shape);
  });
  m_inputDispatcher.setSceneRoot(m_sceneRoot.get());
  m_surface->setSceneRoot(m_sceneRoot.get());

  if (m_focusSearchOnRebuild) {
    m_focusSearchOnRebuild = false;
    if (m_searchInput != nullptr && m_searchInput->inputArea() != nullptr) {
      m_inputDispatcher.setFocus(m_searchInput->inputArea());
    }
  }
}

void SystemSettingsWindow::onPointerEvent(const PointerEvent& event) {
  if (!isOpen()) {
    return;
  }
  if (m_selectPopup != nullptr && m_selectPopup->isSelectDropdownOpen()) {
    if (m_selectPopup->onPointerEvent(event)) {
      return;
    }
    if (event.type == PointerEvent::Type::Button && event.pressed) {
      m_selectPopup->closeSelectDropdown();
      return;
    }
  }

  const bool onThis = event.surface == m_surface->surfaceHandle();
  const auto sx = static_cast<float>(event.sx);
  const auto sy = static_cast<float>(event.sy);
  switch (event.type) {
  case PointerEvent::Type::Enter:
    if (onThis) {
      m_pointerInside = true;
      m_inputDispatcher.pointerEnter(sx, sy, event.serial);
    }
    break;
  case PointerEvent::Type::Leave:
    if (onThis) {
      m_pointerInside = false;
      m_inputDispatcher.pointerLeave();
    }
    break;
  case PointerEvent::Type::Motion:
    if (onThis || m_pointerInside) {
      m_pointerInside = m_pointerInside || onThis;
      m_inputDispatcher.pointerMotion(sx, sy, m_displayConnection->lastInputSerial());
    }
    break;
  case PointerEvent::Type::Button:
    if (onThis || m_pointerInside) {
      m_pointerInside = m_pointerInside || onThis;
      m_inputDispatcher.pointerMotion(sx, sy, event.serial);
      if (event.pressed
          && event.button == BTN_LEFT
          && m_inputDispatcher.hoveredArea() == nullptr
          && headerDragRegionContains(sx, sy)) {
        m_surface->move();
        break;
      }
      m_inputDispatcher.pointerButton(sx, sy, event.button, event.pressed, event.serial, event.time, event.touch);
    }
    break;
  case PointerEvent::Type::Axis:
    if (m_pointerInside) {
      m_inputDispatcher.pointerAxis(
          sx, sy, event.axis, event.axisSource, event.axisValue, event.axisDiscrete, event.axisValue120, event.axisLines
      );
    }
    break;
  }

  if (m_sceneRoot != nullptr && m_surface != nullptr) {
    if (m_sceneRoot->layoutDirty()) {
      m_surface->requestLayout();
    } else if (m_sceneRoot->paintDirty()) {
      m_surface->requestRedraw();
    }
  }
}

void SystemSettingsWindow::onKeyboardEvent(const KeyboardEvent& event) {
  if (!isOpen()) {
    return;
  }
  if (m_selectPopup != nullptr && m_selectPopup->isSelectDropdownOpen()) {
    m_selectPopup->onKeyboardEvent(event);
    return;
  }
  if (event.pressed && !event.preedit && KeySymbol::isEscape(event.sym)) {
    if (!m_armedResetKeyPath.empty() || m_resetPageArmed) {
      clearArmedResets();
      requestSceneRebuild();
      return;
    }
    DeferredCall::callLater([this] { close(); });
    return;
  }
  if (event.pressed
      && !event.preedit
      && (event.modifiers & KeyMod::Ctrl) != 0
      && (event.sym == XKB_KEY_f || event.sym == XKB_KEY_F)) {
    if (m_searchInput != nullptr && m_searchInput->inputArea() != nullptr) {
      m_inputDispatcher.setFocus(m_searchInput->inputArea());
    }
    m_surface->requestRedraw();
    return;
  }
  m_inputDispatcher.keyEvent(event.sym, event.utf32, event.modifiers, event.pressed, event.preedit);
  if (m_sceneRoot != nullptr && m_surface != nullptr) {
    if (m_sceneRoot->layoutDirty()) {
      m_surface->requestLayout();
    } else if (m_sceneRoot->paintDirty()) {
      m_surface->requestRedraw();
    }
  }
}

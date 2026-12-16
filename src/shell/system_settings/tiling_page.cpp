#include "shell/system_settings/tiling_page.h"

#include "config/config_service.h"
#include "config/config_types.h"
#include "core/deferred_call.h"
#include "core/log.h"
#include "i18n/i18n.h"
#include "render/scene/node.h"
#include "scripting/plugin_manager.h"
#include "scripting/plugin_registry.h"
#include "scripting/plugin_source_paths.h"
#include "shell/system_settings/system_settings_helper.h"
#include "shell/system_settings/system_settings_rows.h"
#include "ui/builders.h"
#include "ui/controls/flex.h"
#include "ui/controls/stepper.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <utility>

namespace system_settings {

  namespace {

    constexpr Logger kLog("system-settings");

    constexpr std::string_view kBspwmPluginId = "x11/bspwm";

    // Canonical order, as in the helper.
    constexpr std::array<std::string_view, 9> kLayouts = {"tiled", "monocle", "tall",  "rtall", "wide",
                                                          "rwide", "grid",    "rgrid", "even"};
    constexpr std::array<std::string_view, 2> kBspwmLayouts = {"tiled", "monocle"};
    constexpr std::array<std::string_view, 4> kMasterLayouts = {"tall", "rtall", "wide", "rwide"};
    constexpr int kMasterSizeMin = 10;
    constexpr int kMasterSizeMax = 90;
    constexpr int kMasterSizeStep = 5;
    // bsp-layout's own default share for the master window.
    constexpr int kMasterSizeDefault = 60;

    constexpr std::string_view kDesktopKeyPrefix = "tiling:desktop:";
    constexpr std::string_view kLayoutKeyPrefix = "tiling:layout:";
    constexpr std::string_view kFloatingKeyPath = "tiling:floating_default";

    enum class Kind : std::uint8_t { Ratio, Toggle, Choice };

    struct SettingSpec {
      std::string_view key;
      std::string_view section;
      Kind kind;
      int minValue = 0;
      int maxValue = 0;
      // Space-separated bspwm values, in menu order.
      std::string_view choices;
      bool advanced = false;
    };

    constexpr std::array kSpecs = {
        SettingSpec{.key = "split_ratio", .section = "splits", .kind = Kind::Ratio, .minValue = 5, .maxValue = 95},
        SettingSpec{
            .key = "automatic_scheme",
            .section = "splits",
            .kind = Kind::Choice,
            .choices = "longest_side alternate spiral",
        },
        SettingSpec{
            .key = "initial_polarity",
            .section = "splits",
            .kind = Kind::Choice,
            .choices = "first_child second_child",
            .advanced = true,
        },
        SettingSpec{.key = "removal_adjustment", .section = "splits", .kind = Kind::Toggle},
        SettingSpec{.key = "single_monocle", .section = "monocle", .kind = Kind::Toggle},
        SettingSpec{.key = "gapless_monocle", .section = "monocle", .kind = Kind::Toggle},
        SettingSpec{.key = "borderless_monocle", .section = "monocle", .kind = Kind::Toggle},
    };

    constexpr std::array<std::string_view, 5> kSections = {"desktops", "layouts", "windows", "splits", "monocle"};

    const SettingSpec* findSpec(std::string_view key) {
      const auto* const it = std::ranges::find(kSpecs, key, &SettingSpec::key);
      return it == kSpecs.end() ? nullptr : it;
    }

    std::string settingText(std::string_view key, std::string_view field) {
      return i18n::tr("system-settings.tiling.settings." + std::string(key) + "." + std::string(field));
    }

    std::string layoutLabel(std::string_view layout) {
      return i18n::tr("system-settings.tiling.layouts." + std::string(layout) + ".label");
    }

    bool isBspwmLayout(std::string_view layout) { return std::ranges::contains(kBspwmLayouts, layout); }

    bool isMasterLayout(std::string_view layout) { return std::ranges::contains(kMasterLayouts, layout); }

    // `layouts` in canonical order, with `layout` added or removed.
    std::vector<std::string> withLayout(const std::vector<std::string>& layouts, std::string_view layout, bool on) {
      std::vector<std::string> ordered;
      for (const auto name : kLayouts) {
        if (name == layout ? on : std::ranges::contains(layouts, name)) {
          ordered.emplace_back(name);
        }
      }
      return ordered;
    }

  } // namespace

  TilingPage::TilingPage(TilingPageContext context)
      : m_context(context), m_dataDir(scripting::plugin_paths::pluginDataDir(std::string(kBspwmPluginId))),
        m_bspwm(
            context.clipboard,
            [](std::string_view key) {
              return findSpec(key) != nullptr ? settingText(key, "label") : std::string(key);
            },
            {"tiling", m_dataDir}, [this](const nlohmann::json& data) { return readTiling(data); }
        ) {
    // The helper reports floating_default when only a restart drops the floating rule.
    m_bspwm.setRestartNoteFor([](std::string_view key) {
      return key == "floating_default" ? i18n::tr("system-settings.tiling.floating.restart") : std::string{};
    });
  }

  TilingPage::~TilingPage() { *m_alive = false; }

  std::string TilingPage::title() const { return i18n::tr("system-settings.tiling.title"); }

  std::string TilingPage::keywords() const {
    return i18n::tr("system-settings.tiling.title") + " " + i18n::tr("system-settings.tiling.keywords");
  }

  bool TilingPage::readTiling(const nlohmann::json& data) {
    // Results of the shared settings actions carry no tiling state; keep the last one.
    const auto found = data.find("tiling");
    if (found == data.end()) {
      return true;
    }
    JsonReader reader(*found);
    const auto* desktops = reader.field("desktops");
    const auto* saved = reader.field("saved");
    auto enabled = reader.strings("enabledLayouts");
    const bool floating = reader.boolean("floatingDefault");
    const bool bspLayout = reader.boolean("bspLayout");
    if (!reader.ok() || !desktops->is_array() || !saved->is_object()) {
      return false;
    }
    std::vector<Desktop> parsedDesktops;
    for (const auto& item : *desktops) {
      JsonReader desktop(item);
      auto name = desktop.string("name");
      auto monitor = desktop.string("monitor");
      auto userLayout = desktop.string("userLayout");
      if (!desktop.ok()) {
        return false;
      }
      parsedDesktops.push_back(
          Desktop{.name = std::move(name), .monitor = std::move(monitor), .userLayout = std::move(userLayout)}
      );
    }
    std::map<std::string, LayoutChoice, std::less<>> parsedSaved;
    for (const auto& [name, item] : saved->items()) {
      JsonReader entry(item);
      auto layout = entry.string("layout");
      const auto* size = entry.field("master_size", false);
      if (!entry.ok() || (size != nullptr && !size->is_number_integer())) {
        return false;
      }
      parsedSaved[name] = LayoutChoice{
          .layout = std::move(layout),
          .masterSize = size != nullptr ? std::optional<int>(size->get<int>()) : std::nullopt,
      };
    }
    m_desktops = std::move(parsedDesktops);
    m_saved = std::move(parsedSaved);
    m_enabled = std::move(enabled);
    m_floating = floating;
    m_bspLayout = bspLayout;
    // Like BspwmSettings::stage(): an edit that matches the new baseline is no longer pending.
    std::erase_if(m_stagedLayouts, [this](const auto& entry) {
      const auto desktop = std::ranges::find(m_desktops, entry.first, &Desktop::name);
      return desktop == m_desktops.end() || baseline(*desktop) == entry.second;
    });
    if (m_stagedEnabled == m_enabled) {
      m_stagedEnabled.reset();
    }
    if (m_stagedFloating == m_floating) {
      m_stagedFloating.reset();
    }
    return true;
  }

  TilingPage::LayoutChoice TilingPage::baseline(const Desktop& desktop) const {
    if (const auto saved = m_saved.find(desktop.name); saved != m_saved.end()) {
      return saved->second;
    }
    return LayoutChoice{.layout = desktop.userLayout, .masterSize = std::nullopt};
  }

  TilingPage::LayoutChoice TilingPage::shownLayout(const Desktop& desktop) const {
    if (const auto staged = m_stagedLayouts.find(desktop.name); staged != m_stagedLayouts.end()) {
      return staged->second;
    }
    return baseline(desktop);
  }

  std::vector<std::string> TilingPage::shownEnabled() const { return m_stagedEnabled.value_or(m_enabled); }

  bool TilingPage::shownFloating() const { return m_stagedFloating.value_or(m_floating); }

  bool TilingPage::tilingStaged() const {
    return !m_stagedLayouts.empty() || m_stagedEnabled.has_value() || m_stagedFloating.has_value();
  }

  void TilingPage::stageLayout(const Desktop& desktop, LayoutChoice choice) {
    if (baseline(desktop) == choice) {
      m_stagedLayouts.erase(desktop.name);
    } else {
      m_stagedLayouts[desktop.name] = std::move(choice);
    }
    m_bspwm.notifyRebuild();
  }

  void TilingPage::stageEnabled(std::vector<std::string> enabled) {
    if (enabled == m_enabled) {
      m_stagedEnabled.reset();
    } else {
      m_stagedEnabled = std::move(enabled);
    }
    m_bspwm.notifyRebuild();
  }

  void TilingPage::clearTilingStaged() {
    m_stagedLayouts.clear();
    m_stagedEnabled.reset();
    m_stagedFloating.reset();
  }

  void TilingPage::runTiling(std::vector<std::string> args, std::function<void()> onSuccess) {
    args.insert(args.begin() + 1, m_dataDir);
    m_bspwm.run(std::move(args), std::move(onSuccess));
    m_bspwm.notifyRebuild();
  }

  bool TilingPage::hasPending() const { return m_bspwm.hasPending() || (m_bspwm.loaded() && tilingStaged()); }

  void TilingPage::applyAll() {
    if (!hasPending() || m_bspwm.busy()) {
      return;
    }
    nlohmann::json changes = nlohmann::json::object();
    if (m_bspwm.hasPending()) {
      changes["settings"] = m_bspwm.stagedJson();
    }
    if (!m_stagedLayouts.empty()) {
      auto& desktops = changes["desktops"] = nlohmann::json::object();
      for (const auto& [name, choice] : m_stagedLayouts) {
        nlohmann::json entry = {{"layout", choice.layout}};
        if (choice.masterSize.has_value()) {
          entry["master_size"] = *choice.masterSize;
        }
        desktops[name] = std::move(entry);
      }
    }
    if (m_stagedEnabled.has_value()) {
      changes["enabled_layouts"] = *m_stagedEnabled;
    }
    if (m_stagedFloating.has_value()) {
      changes["floating_default"] = *m_stagedFloating;
    }
    runTiling({"tiling-apply", changes.dump()}, [this] { clearTilingStaged(); });
  }

  std::vector<std::string> TilingPage::resettableKeyPaths() const {
    std::vector<std::string> paths;
    for (const auto& spec : kSpecs) {
      if (m_bspwm.modified(spec.key)) {
        paths.push_back(std::string(kBspwmKeyPrefix) + std::string(spec.key));
      }
    }
    for (const auto& desktop : m_desktops) {
      if (m_saved.contains(desktop.name) || m_stagedLayouts.contains(desktop.name)) {
        paths.push_back(std::string(kDesktopKeyPrefix) + desktop.name);
      }
    }
    // A layout row is overridden while it is disabled, saved or staged.
    const auto enabled = shownEnabled();
    for (const auto layout : kLayouts) {
      if (!std::ranges::contains(m_enabled, layout) || !std::ranges::contains(enabled, layout)) {
        paths.push_back(std::string(kLayoutKeyPrefix) + std::string(layout));
      }
    }
    if (m_floating || m_stagedFloating.has_value()) {
      paths.emplace_back(kFloatingKeyPath);
    }
    return paths;
  }

  void TilingPage::resetKeyPath(std::string_view keyPath) {
    if (keyPath.starts_with(kBspwmKeyPrefix)) {
      const auto key = keyPath.substr(kBspwmKeyPrefix.size());
      if (findSpec(key) != nullptr) {
        m_bspwm.resetKeys({std::string(key)});
      }
      return;
    }
    if (keyPath.starts_with(kDesktopKeyPrefix)) {
      const std::string name(keyPath.substr(kDesktopKeyPrefix.size()));
      if (m_stagedLayouts.erase(name) > 0) {
        m_bspwm.notifyRebuild();
      } else if (m_saved.contains(name)) {
        runTiling({"tiling-reset", "desktop:" + name});
      }
      return;
    }
    if (keyPath.starts_with(kLayoutKeyPrefix)) {
      const auto layout = keyPath.substr(kLayoutKeyPrefix.size());
      if (!std::ranges::contains(kLayouts, layout)) {
        return;
      }
      // A staged toggle returns to the saved state; otherwise the saved list enables the layout again.
      const bool saved = std::ranges::contains(m_enabled, layout);
      if (std::ranges::contains(shownEnabled(), layout) != saved) {
        stageEnabled(withLayout(shownEnabled(), layout, saved));
      } else if (!saved) {
        runTiling({"tiling-apply", nlohmann::json{{"enabled_layouts", withLayout(m_enabled, layout, true)}}.dump()});
      }
      return;
    }
    if (keyPath == kFloatingKeyPath) {
      if (m_stagedFloating.has_value()) {
        m_stagedFloating.reset();
        m_bspwm.notifyRebuild();
      } else if (m_floating) {
        runTiling({"tiling-reset", "floating_default"});
      }
    }
  }

  void TilingPage::resetAll() {
    // Drops the staged bspwm edits without running a helper operation.
    m_bspwm.resetAll({});
    clearTilingStaged();
    std::vector<std::string> args = {"tiling-reset"};
    for (const auto& spec : kSpecs) {
      if (m_bspwm.owned(spec.key)) {
        args.emplace_back(spec.key);
      }
    }
    for (const auto& entry : m_saved) {
      args.push_back("desktop:" + entry.first);
    }
    if (m_enabled.size() != kLayouts.size()) {
      args.emplace_back("enabled_layouts");
    }
    if (m_floating) {
      args.emplace_back("floating_default");
    }
    if (args.size() > 1) {
      runTiling(std::move(args));
    } else {
      m_bspwm.notifyRebuild();
    }
  }

  void TilingPage::reloadFromDisk() {
    m_bspwm.reloadFromDisk();
    clearTilingStaged();
  }

  void TilingPage::onActivated() { m_bspwm.refresh(); }

  void TilingPage::cycleLayout(bool forward) {
    if (m_dataDir.empty()) {
      kLog.warn("bspwm layout cycle: no plugin data directory");
      return;
    }
    (void)runHelper(
        kBspwmHelper, {"layout-cycle", m_dataDir, forward ? "next" : "previous"}, m_alive,
        [this](const HelperResult& result) {
          if (!result.error.empty()) {
            kLog.warn("bspwm layout cycle: {}", result.error);
            return;
          }
          if (const auto warning = result.data.find("warning");
              warning != result.data.end() && warning->is_string() && !warning->get<std::string>().empty()) {
            kLog.warn("bspwm layout cycle: {}", warning->get<std::string>());
          }
          m_bspwm.refresh();
        }
    );
  }

  void TilingPage::buildNotices(Flex& root, float scale) {
    if (!m_bspLayout) {
      root.addChild(makeNotice(i18n::tr("system-settings.tiling.bsp-layout-missing"), scale, false));
    }
    if (m_context.config == nullptr) {
      return;
    }
    // Enabled but not found means the bundled plugin's files are missing; enabling again cannot help.
    if (std::ranges::contains(m_context.config->config().plugins.enabled, kBspwmPluginId)) {
      if (!scripting::PluginRegistry::instance().findPluginDir(kBspwmPluginId).has_value()) {
        root.addChild(makeNotice(i18n::tr("system-settings.tiling.plugin.not-installed"), scale, true));
      }
      return;
    }
    const bool enabling = m_context.plugins != nullptr && m_context.plugins->isEnabling(kBspwmPluginId);
    auto button = makeActionButton(
        i18n::tr(enabling ? "system-settings.tiling.plugin.enabling" : "system-settings.tiling.plugin.enable"),
        ButtonVariant::Primary, !enabling && m_context.plugins != nullptr, scale, [plugins = m_context.plugins] {
          DeferredCall::callLater([plugins] {
            if (plugins == nullptr) {
              return;
            }
            if (const auto result = plugins->enable(kBspwmPluginId); !result.ok) {
              kLog.warn("system settings: could not enable {}: {}", kBspwmPluginId, result.error);
            }
          });
        }
    );
    root.addChild(makeNotice(i18n::tr("system-settings.tiling.plugin.required"), scale, false, std::move(button)));
  }

  void TilingPage::buildDesktopRows(Flex& body, const PageFilter& filter, float scale, std::string_view armedResetKey) {
    const auto enabled = shownEnabled();
    const bool busy = m_bspwm.busy();
    for (const auto& desktop : m_desktops) {
      const auto shown = shownLayout(desktop);
      const std::string keyPath = std::string(kDesktopKeyPrefix) + desktop.name;
      const bool overridden = m_saved.contains(desktop.name) || m_stagedLayouts.contains(desktop.name);
      std::string titleText = i18n::tr("system-settings.tiling.desktops.label", "workspace", desktop.name);
      std::string subtitle = i18n::tr("system-settings.tiling.desktops.description", "monitor", desktop.monitor);
      if ((filter.showOverriddenOnly && !overridden)
          || !matchesQuery(filter.searchQuery, {titleText, subtitle, desktop.name})) {
        continue;
      }
      // Tiled and monocle are always offered; bsp-layout layouts only while enabled and installed.
      std::vector<std::string> choices;
      for (const auto layout : kLayouts) {
        if (isBspwmLayout(layout) || (m_bspLayout && std::ranges::contains(enabled, layout))) {
          choices.emplace_back(layout);
        }
      }
      // A saved layout that is now disabled or unavailable stays shown, with a note, until it is changed.
      if (!std::ranges::contains(choices, shown.layout)) {
        subtitle += " "
            + i18n::tr(m_bspLayout ? "system-settings.tiling.desktops.disabled"
                                   : "system-settings.tiling.desktops.unavailable",
                       "layout", layoutLabel(shown.layout));
        choices.push_back(shown.layout);
      }
      std::vector<std::string> labels;
      std::optional<std::size_t> selected;
      for (std::size_t i = 0; i < choices.size(); ++i) {
        labels.push_back(layoutLabel(choices[i]));
        if (choices[i] == shown.layout) {
          selected = i;
        }
      }
      auto controls = ui::row({.align = FlexAlign::Center, .gap = Style::spaceSm * scale});
      if (isMasterLayout(shown.layout)) {
        controls->addChild(
            ui::stepper({
                .minValue = kMasterSizeMin,
                .maxValue = kMasterSizeMax,
                .step = kMasterSizeStep,
                .value = std::clamp(shown.masterSize.value_or(kMasterSizeDefault), kMasterSizeMin, kMasterSizeMax),
                .enabled = !busy,
                .scale = scale,
                .valueSuffix = "%",
                .onValueCommitted = [this, desktop, layout = shown.layout](int committed) {
                  stageLayout(desktop, LayoutChoice{.layout = layout, .masterSize = committed});
                },
            })
        );
      }
      controls->addChild(makeSelect(
          std::move(labels), selected, scale,
          [this, desktop, choices, shown](std::size_t index) {
            if (index >= choices.size() || choices[index] == shown.layout) {
              return;
            }
            const auto& layout = choices[index];
            stageLayout(
                desktop,
                LayoutChoice{.layout = layout, .masterSize = isMasterLayout(layout) ? shown.masterSize : std::nullopt}
            );
          },
          !busy
      ));
      addSettingRow(
          body,
          RowSpec{
              .title = std::move(titleText),
              .subtitle = std::move(subtitle),
              .overridden = overridden,
              .keyPath = keyPath,
          },
          std::move(controls), scale, armedResetKey, m_bspwm.callbacks()
      );
    }
  }

  void TilingPage::buildLayoutRows(Flex& body, const PageFilter& filter, float scale, std::string_view armedResetKey) {
    const auto enabled = shownEnabled();
    for (const auto layout : kLayouts) {
      const bool on = std::ranges::contains(enabled, layout);
      const bool overridden = !on || !std::ranges::contains(m_enabled, layout);
      std::string titleText = layoutLabel(layout);
      std::string subtitle = i18n::tr("system-settings.tiling.layouts." + std::string(layout) + ".description");
      if ((filter.showOverriddenOnly && !overridden)
          || !matchesQuery(filter.searchQuery, {titleText, subtitle, layout})) {
        continue;
      }
      if (!isBspwmLayout(layout) && !m_bspLayout) {
        subtitle += " " + i18n::tr("system-settings.tiling.layouts.needs-bsp-layout");
      }
      // The last enabled layout cannot be turned off.
      const bool last = on && enabled.size() == 1;
      auto control = makeToggle(
          on, scale, [this, layout](bool checked) { stageEnabled(withLayout(shownEnabled(), layout, checked)); },
          !m_bspwm.busy() && !last
      );
      addSettingRow(
          body,
          RowSpec{
              .title = std::move(titleText),
              .subtitle = std::move(subtitle),
              .overridden = overridden,
              .keyPath = std::string(kLayoutKeyPrefix) + std::string(layout),
          },
          std::move(control), scale, armedResetKey, m_bspwm.callbacks()
      );
    }
  }

  void TilingPage::buildFloatingRow(Flex& body, const PageFilter& filter, float scale, std::string_view armedResetKey) {
    const bool overridden = m_floating || m_stagedFloating.has_value();
    std::string titleText = i18n::tr("system-settings.tiling.floating.label");
    std::string subtitle = i18n::tr("system-settings.tiling.floating.description");
    if ((filter.showOverriddenOnly && !overridden) || !matchesQuery(filter.searchQuery, {titleText, subtitle})) {
      return;
    }
    auto control = makeToggle(
        shownFloating(), scale,
        [this](bool checked) {
          if (checked == m_floating) {
            m_stagedFloating.reset();
          } else {
            m_stagedFloating = checked;
          }
          m_bspwm.notifyRebuild();
        },
        !m_bspwm.busy()
    );
    addSettingRow(
        body,
        RowSpec{
            .title = std::move(titleText),
            .subtitle = std::move(subtitle),
            .overridden = overridden,
            .keyPath = std::string(kFloatingKeyPath),
        },
        std::move(control), scale, armedResetKey, m_bspwm.callbacks()
    );
  }

  std::unique_ptr<Node> TilingPage::buildSettingControl(std::string_view key, float scale) {
    const auto* spec = findSpec(key);
    switch (spec->kind) {
    case Kind::Toggle:
      return m_bspwm.buildToggle(key, scale, true);
    case Kind::Choice:
      return m_bspwm.buildChoice(key, splitChoices(spec->choices), "system-settings.tiling.values.", scale, true);
    case Kind::Ratio: {
      const auto value = m_bspwm.shown(key);
      const int current = value.is_number() ? static_cast<int>(std::lround(value.get<double>() * 100.0)) : 0;
      return ui::stepper({
          .minValue = spec->minValue,
          .maxValue = spec->maxValue,
          .step = 1,
          .value = std::clamp(current, spec->minValue, spec->maxValue),
          .enabled = !m_bspwm.busy() && !value.is_null(),
          .scale = scale,
          .valueSuffix = "%",
          .onValueCommitted = [this, name = std::string(key)](int committed) {
            m_bspwm.stage(name, static_cast<double>(committed) / 100.0);
          },
      });
    }
    }
    return nullptr;
  }

  void TilingPage::buildSettingRows(
      Flex& body, std::string_view section, const PageFilter& filter, float scale, std::string_view armedResetKey
  ) {
    for (const auto& spec : kSpecs) {
      if (spec.section != section) {
        continue;
      }
      std::string titleText = settingText(spec.key, "label");
      std::string subtitle = settingText(spec.key, "description");
      if ((spec.advanced && !filter.showAdvanced)
          || (filter.showOverriddenOnly && !m_bspwm.modified(spec.key))
          || !matchesQuery(filter.searchQuery, {titleText, subtitle, spec.key})) {
        continue;
      }
      addSettingRow(
          body,
          m_bspwm.rowSpec(
              std::move(titleText), std::move(subtitle), spec.advanced, {std::string(spec.key)},
              std::string(kBspwmKeyPrefix) + std::string(spec.key)
          ),
          buildSettingControl(spec.key, scale), scale, armedResetKey, m_bspwm.callbacks()
      );
    }
  }

  std::unique_ptr<Node> TilingPage::build(
      float scale, const PageFilter& filter, std::string_view armedResetKey, const PageCallbacks& callbacks
  ) {
    m_bspwm.setCallbacks(callbacks);
    const bool searching = !filter.searchQuery.empty();
    auto root = ui::column({
        .align = FlexAlign::Stretch,
        .gap = Style::spaceSm * scale,
        .padding = Style::spaceLg * scale,
        .fill = clearColorSpec(),
        .fillWidth = true,
    });
    addPageHeading(*root, glyph(), title(), scale);
    SectionBuilder sections(*root, m_expandedGroups, scale, !searching, callbacks.jumpRow);
    const std::size_t headingRows = root->children().size();

    if (!m_bspwm.buildStatus(*root, scale, searching)) {
      if (searching) {
        return nullptr;
      }
      return root;
    }
    if (!searching) {
      buildNotices(*root, scale);
    }

    for (const auto section : kSections) {
      auto staging = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceSm * scale});
      if (section == "desktops") {
        buildDesktopRows(*staging, filter, scale, armedResetKey);
      } else if (section == "layouts") {
        buildLayoutRows(*staging, filter, scale, armedResetKey);
      } else if (section == "windows") {
        buildFloatingRow(*staging, filter, scale, armedResetKey);
      } else {
        buildSettingRows(*staging, section, filter, scale, armedResetKey);
      }
      if (staging->children().empty()) {
        continue;
      }
      const std::string name(section);
      auto* body = sections.begin(i18n::tr("system-settings.tiling.sections." + name), "tiling-" + name);
      if (section == "layouts" && !searching) {
        body->addChild(makeNotice(i18n::tr("system-settings.tiling.layouts.notice"), scale, false));
      }
      body->addChild(std::move(staging));
    }

    if (searching && root->children().size() == headingRows) {
      return nullptr;
    }
    return root;
  }

} // namespace system_settings

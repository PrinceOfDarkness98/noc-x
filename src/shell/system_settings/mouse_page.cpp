#include "shell/system_settings/mouse_page.h"

#include "compositors/compositor_platform.h"
#include "config/config_service.h"
#include "config/config_types.h"
#include "i18n/i18n.h"
#include "render/scene/node.h"
#include "shell/settings/settings_registry.h"
#include "shell/system_settings/system_settings_rows.h"
#include "ui/builders.h"
#include "ui/controls/flex.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace system_settings {

  namespace {

    enum class Kind : std::uint8_t { Toggle, Choice };

    struct SettingSpec {
      std::string_view key;
      std::string_view section;
      Kind kind;
      // Space-separated bspwm values, in menu order.
      std::string_view choices;
      bool advanced = false;
    };

    // The Super-drag row comes first in the "drag" section, before these.
    constexpr std::array kSpecs = {
        SettingSpec{
            .key = "pointer_modifier",
            .section = "drag",
            .kind = Kind::Choice,
            .choices = "mod4 mod1 shift control lock mod2 mod3 mod5",
        },
        SettingSpec{.key = "focus_follows_pointer", .section = "focus", .kind = Kind::Toggle},
        SettingSpec{.key = "pointer_follows_focus", .section = "focus", .kind = Kind::Toggle},
        SettingSpec{
            .key = "click_to_focus",
            .section = "focus",
            .kind = Kind::Choice,
            .choices = "button1 button2 button3 any none",
        },
        SettingSpec{.key = "pointer_follows_monitor", .section = "focus", .kind = Kind::Toggle, .advanced = true},
        SettingSpec{.key = "swallow_first_click", .section = "focus", .kind = Kind::Toggle, .advanced = true},
    };

    constexpr std::array<std::string_view, 2> kSections = {"drag", "focus"};

    // The Super-drag row edits the three button actions together and resets them through one key path.
    constexpr std::array<std::string_view, 3> kDragKeys = {"pointer_action1", "pointer_action2", "pointer_action3"};
    constexpr std::array<std::string_view, 3> kDragDefaults = {"move", "resize_side", "resize_corner"};
    constexpr std::string_view kDragKeyPath = "bspwm:pointer_actions";

    const SettingSpec* findSpec(std::string_view key) {
      const auto* const it = std::ranges::find(kSpecs, key, &SettingSpec::key);
      return it == kSpecs.end() ? nullptr : it;
    }

    std::string settingText(std::string_view key, std::string_view field) {
      return i18n::tr("system-settings.mouse.settings." + std::string(key) + "." + std::string(field));
    }

    std::vector<std::string> dragKeys() { return {kDragKeys.begin(), kDragKeys.end()}; }

    std::string actionLabel(const nlohmann::json& value) {
      return i18n::tr("system-settings.mouse.actions." + value.get<std::string>());
    }

  } // namespace

  MousePage::MousePage(MousePageContext context)
      : m_context(context), m_configRows(context.config), m_bspwm(context.clipboard, [](std::string_view key) {
          if (std::ranges::contains(kDragKeys, key)) {
            return i18n::tr("system-settings.mouse.drag.label");
          }
          return findSpec(key) != nullptr ? settingText(key, "label") : std::string(key);
        }) {}

  std::string MousePage::title() const { return i18n::tr("system-settings.mouse.title"); }

  std::string MousePage::keywords() const {
    return i18n::tr("system-settings.mouse.title") + " " + i18n::tr("system-settings.mouse.keywords");
  }

  bool MousePage::hasPending() const { return m_bspwm.hasPending(); }

  void MousePage::applyAll() { m_bspwm.applyAll(); }

  std::vector<std::string> MousePage::resettableKeyPaths() const {
    std::vector<std::string> paths;
    if (std::ranges::any_of(kDragKeys, [this](std::string_view key) { return m_bspwm.modified(key); })) {
      paths.emplace_back(kDragKeyPath);
    }
    for (const auto& spec : kSpecs) {
      if (m_bspwm.modified(spec.key)) {
        paths.push_back(std::string(kBspwmKeyPrefix) + std::string(spec.key));
      }
    }
    m_configRows.appendResettableKeyPaths(paths);
    return paths;
  }

  void MousePage::resetKeyPath(std::string_view keyPath) {
    if (m_configRows.resetKeyPath(keyPath)) {
      return;
    }
    if (keyPath == kDragKeyPath) {
      m_bspwm.resetKeys(dragKeys());
      return;
    }
    if (!keyPath.starts_with(kBspwmKeyPrefix)) {
      return;
    }
    const auto key = keyPath.substr(kBspwmKeyPrefix.size());
    if (findSpec(key) != nullptr) {
      m_bspwm.resetKeys({std::string(key)});
    }
  }

  void MousePage::resetAll() {
    auto keys = dragKeys();
    for (const auto& spec : kSpecs) {
      keys.emplace_back(spec.key);
    }
    m_bspwm.resetAll(keys);
    m_configRows.resetAll();
  }

  void MousePage::reloadFromDisk() { m_bspwm.reloadFromDisk(); }

  void MousePage::onActivated() { m_bspwm.refresh(); }

  void MousePage::buildDragRow(Flex& body, const PageFilter& filter, float scale, std::string_view armedResetKey) {
    std::array<nlohmann::json, 3> values;
    for (std::size_t i = 0; i < kDragKeys.size(); ++i) {
      values[i] = m_bspwm.shown(kDragKeys[i]);
    }
    const bool known = std::ranges::all_of(values, [](const nlohmann::json& value) { return value.is_string(); });
    bool defaults = known;
    bool off = known;
    for (std::size_t i = 0; known && i < values.size(); ++i) {
      defaults = defaults && values[i].get<std::string>() == kDragDefaults[i];
      off = off && values[i].get<std::string>() == "none";
    }
    const auto keys = dragKeys();
    const bool overridden = std::ranges::any_of(keys, [this](const std::string& key) { return m_bspwm.modified(key); });
    std::string titleText = i18n::tr("system-settings.mouse.drag.label");
    std::string subtitle = i18n::tr("system-settings.mouse.drag.description");
    if ((filter.showOverriddenOnly && !overridden)
        || !matchesQuery(filter.searchQuery, {titleText, subtitle, kDragKeys[0], kDragKeys[1], kDragKeys[2]})) {
      return;
    }
    if (known && !defaults && !off) {
      subtitle += " "
          + i18n::tr("system-settings.mouse.drag.custom", "left", actionLabel(values[0]), "middle",
                     actionLabel(values[1]), "right", actionLabel(values[2]));
    }
    auto control = makeToggle(
        defaults, scale,
        [this](bool checked) {
          std::map<std::string, nlohmann::json, std::less<>> changes;
          for (std::size_t i = 0; i < kDragKeys.size(); ++i) {
            changes.emplace(std::string(kDragKeys[i]), std::string(checked ? kDragDefaults[i] : "none"));
          }
          m_bspwm.stage(changes);
        },
        known && !m_bspwm.busy()
    );
    addSettingRow(
        body, m_bspwm.rowSpec(std::move(titleText), std::move(subtitle), false, keys, std::string(kDragKeyPath)),
        std::move(control), scale, armedResetKey, m_bspwm.callbacks()
    );
  }

  void MousePage::buildPointerRows(
      Flex& body, const PageFilter& filter, float scale, std::string_view armedResetKey, const PageCallbacks& callbacks
  ) {
    m_configRows.clear();
    if (m_context.config == nullptr) {
      return;
    }
    const Config& cfg = m_context.config->config();
    settings::RegistryEnvironment env;
    env.gammaControlAvailable = m_context.platform != nullptr && m_context.platform->hasGammaControl();
    // Keeps the rows that main Settings hides while System Settings is enabled.
    env.systemSettingsWindow = true;
    const auto registry = settings::buildSettingsRegistry(cfg, env);
    std::vector<const settings::SettingEntry*> entries;
    for (const auto& entry : registry) {
      if (entry.path.empty() || entry.path.front() != "pointer") {
        continue;
      }
      if (entry.visibleWhen && !entry.visibleWhen(cfg)) {
        continue;
      }
      entries.push_back(&entry);
      m_configRows.track(entry);
    }
    m_configRows.build(body, entries, filter, armedResetKey, scale, callbacks);
  }

  std::unique_ptr<Node> MousePage::build(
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

    // The bspwm notices go above every section, so the pointer rows are added to the root after them.
    auto pointer = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceSm * scale});
    buildPointerRows(*pointer, filter, scale, armedResetKey, callbacks);
    const bool loaded = m_bspwm.buildStatus(*root, scale, searching);
    if (!pointer->children().empty()) {
      auto* body = sections.begin(i18n::tr("system-settings.mouse.sections.pointer"), "mouse-pointer");
      body->addChild(std::move(pointer));
    }

    if (!loaded) {
      if (searching && root->children().size() == headingRows) {
        return nullptr;
      }
      return root;
    }

    for (const auto section : kSections) {
      auto staging = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceSm * scale});
      if (section == "drag") {
        buildDragRow(*staging, filter, scale, armedResetKey);
      }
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
        auto control = spec.kind == Kind::Toggle
            ? m_bspwm.buildToggle(spec.key, scale, true)
            : m_bspwm.buildChoice(spec.key, splitChoices(spec.choices), "system-settings.mouse.values.", scale, true);
        addSettingRow(
            *staging,
            m_bspwm.rowSpec(
                std::move(titleText), std::move(subtitle), spec.advanced, {std::string(spec.key)},
                std::string(kBspwmKeyPrefix) + std::string(spec.key)
            ),
            std::move(control), scale, armedResetKey, m_bspwm.callbacks()
        );
      }
      if (staging->children().empty()) {
        continue;
      }
      const std::string name(section);
      auto* body = sections.begin(i18n::tr("system-settings.mouse.sections." + name), "mouse-" + name);
      body->addChild(std::move(staging));
    }

    if (searching && root->children().size() == headingRows) {
      return nullptr;
    }
    return root;
  }

} // namespace system_settings

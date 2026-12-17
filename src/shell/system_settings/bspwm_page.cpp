#include "shell/system_settings/bspwm_page.h"

#include "compositors/compositor_platform.h"
#include "config/config_service.h"
#include "config/config_types.h"
#include "core/deferred_call.h"
#include "i18n/i18n.h"
#include "render/scene/node.h"
#include "shell/system_settings/system_settings_rows.h"
#include "ui/builders.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"
#include "ui/controls/stepper.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "util/string_utils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <ranges>
#include <regex>
#include <utility>

namespace system_settings {

  namespace {

    constexpr std::string_view kTemplateId = "bspwm";

    enum class Kind : std::uint8_t { Pixels, Ratio, Toggle, Choice, Color };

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
        SettingSpec{.key = "window_gap", .section = "gaps", .kind = Kind::Pixels, .minValue = -100, .maxValue = 200},
        SettingSpec{.key = "top_padding", .section = "padding", .kind = Kind::Pixels, .maxValue = 500},
        SettingSpec{.key = "right_padding", .section = "padding", .kind = Kind::Pixels, .maxValue = 500},
        SettingSpec{.key = "bottom_padding", .section = "padding", .kind = Kind::Pixels, .maxValue = 500},
        SettingSpec{.key = "left_padding", .section = "padding", .kind = Kind::Pixels, .maxValue = 500},
        SettingSpec{.key = "border_width", .section = "borders", .kind = Kind::Pixels, .maxValue = 50},
        SettingSpec{.key = "borderless_monocle", .section = "borders", .kind = Kind::Toggle},
        SettingSpec{.key = "borderless_singleton", .section = "borders", .kind = Kind::Toggle},
        SettingSpec{.key = "normal_border_color", .section = "colors", .kind = Kind::Color},
        SettingSpec{.key = "active_border_color", .section = "colors", .kind = Kind::Color},
        SettingSpec{.key = "focused_border_color", .section = "colors", .kind = Kind::Color},
        SettingSpec{.key = "presel_feedback_color", .section = "colors", .kind = Kind::Color},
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
        SettingSpec{.key = "single_monocle", .section = "monocle", .kind = Kind::Toggle},
        SettingSpec{.key = "gapless_monocle", .section = "monocle", .kind = Kind::Toggle},
    };

    constexpr std::array<std::string_view, 6> kSections = {"gaps", "padding", "borders", "colors", "splits", "monocle"};

    const SettingSpec* findSpec(std::string_view key) {
      const auto* const it = std::ranges::find(kSpecs, key, &SettingSpec::key);
      return it == kSpecs.end() ? nullptr : it;
    }

    std::string settingText(std::string_view key, std::string_view field) {
      return i18n::tr("system-settings.bspwm.settings." + std::string(key) + "." + std::string(field));
    }

    bool isColor(std::string_view text) {
      static const std::regex kColor("#[0-9a-fA-F]{6}");
      return std::regex_match(text.begin(), text.end(), kColor);
    }

  } // namespace

  BspwmPage::BspwmPage(BspwmPageContext context)
      : m_context(context), m_bspwm(context.clipboard, [](std::string_view key) {
          return findSpec(key) != nullptr ? settingText(key, "label") : std::string(key);
        }) {}

  BspwmPage::~BspwmPage() = default;

  std::string BspwmPage::title() const { return i18n::tr("system-settings.bspwm.title"); }

  std::string BspwmPage::keywords() const {
    return i18n::tr("system-settings.bspwm.title") + " " + i18n::tr("system-settings.bspwm.keywords");
  }

  bool BspwmPage::customColors() const {
    return std::ranges::any_of(kSpecs, [this](const SettingSpec& spec) {
      return spec.kind == Kind::Color && m_bspwm.owned(spec.key);
    });
  }

  bool BspwmPage::paletteTemplateEnabled() const {
    if (m_context.config == nullptr) {
      return false;
    }
    const auto& templates = m_context.config->config().theme.templates;
    return templates.enableBuiltinTemplates && std::ranges::contains(templates.builtinIds, kTemplateId);
  }

  void BspwmPage::setPaletteTemplate(bool enabled) const {
    if (m_context.config == nullptr) {
      return;
    }
    const auto& templates = m_context.config->config().theme.templates;
    auto ids = templates.builtinIds;
    if (std::ranges::contains(ids, kTemplateId) == enabled && (!enabled || templates.enableBuiltinTemplates)) {
      return;
    }
    std::vector<std::pair<std::vector<std::string>, ConfigOverrideValue>> overrides;
    if (enabled) {
      // Turning on built-in templates would also start the other listed ones, so only do it for an empty list.
      if (!templates.enableBuiltinTemplates && ids.empty()) {
        overrides.emplace_back(std::vector<std::string>{"theme", "templates", "enable_builtin_templates"}, true);
      }
      if (!std::ranges::contains(ids, kTemplateId)) {
        ids.emplace_back(kTemplateId);
      }
    } else {
      // The template's undo hook restores the colours it replaced unless they changed since.
      std::erase(ids, std::string(kTemplateId));
    }
    overrides.emplace_back(std::vector<std::string>{"theme", "templates", "builtin_ids"}, std::move(ids));
    DeferredCall::callLater([config = m_context.config, overrides = std::move(overrides)] {
      (void)config->setOverrides(overrides);
    });
  }

  bool BspwmPage::hasPending() const { return m_bspwm.hasPending(); }

  void BspwmPage::applyAll() { m_bspwm.applyAll(); }

  std::vector<std::string> BspwmPage::resettableKeyPaths() const {
    std::vector<std::string> paths;
    for (const auto& spec : kSpecs) {
      // Colours reset through the Palette/Custom switch.
      if (spec.kind != Kind::Color && m_bspwm.modified(spec.key)) {
        paths.push_back(std::string(kBspwmKeyPrefix) + std::string(spec.key));
      }
    }
    return paths;
  }

  void BspwmPage::resetKeyPath(std::string_view keyPath) {
    if (!keyPath.starts_with(kBspwmKeyPrefix)) {
      return;
    }
    m_bspwm.resetKeys({std::string(keyPath.substr(kBspwmKeyPrefix.size()))});
  }

  void BspwmPage::resetAll() {
    std::vector<std::string> keys;
    for (const auto& spec : kSpecs) {
      if (spec.kind != Kind::Color) {
        keys.emplace_back(spec.key);
      }
    }
    m_bspwm.resetAll(keys);
  }

  void BspwmPage::reloadFromDisk() { m_bspwm.reloadFromDisk(); }

  void BspwmPage::onActivated() { m_bspwm.refresh(); }

  std::unique_ptr<Node> BspwmPage::buildControl(std::string_view key, float scale, bool enabled) {
    const auto* spec = findSpec(key);
    const auto value = m_bspwm.shown(key);
    const std::string name(key);
    enabled = enabled && !m_bspwm.busy();
    switch (spec->kind) {
    case Kind::Toggle:
      return m_bspwm.buildToggle(key, scale, enabled);
    case Kind::Choice:
      return m_bspwm.buildChoice(key, splitChoices(spec->choices), "system-settings.bspwm.values.", scale, enabled);
    case Kind::Pixels:
    case Kind::Ratio: {
      const bool ratio = spec->kind == Kind::Ratio;
      int current = 0;
      if (value.is_number()) {
        current = ratio ? static_cast<int>(std::lround(value.get<double>() * 100.0)) : value.get<int>();
      }
      return ui::stepper({
          .minValue = spec->minValue,
          .maxValue = spec->maxValue,
          .step = 1,
          .value = std::clamp(current, spec->minValue, spec->maxValue),
          .enabled = enabled && !value.is_null(),
          .scale = scale,
          .valueSuffix = ratio ? "%" : " px",
          .onValueCommitted = [this, name, ratio](int committed) {
            if (ratio) {
              m_bspwm.stage(name, static_cast<double>(committed) / 100.0);
            } else {
              m_bspwm.stage(name, committed);
            }
          },
      });
    }
    case Kind::Color:
      return ui::input({
          .value = value.is_string() ? value.get<std::string>() : std::string{},
          .placeholder = "#rrggbb",
          .fontSize = Style::fontSizeBody * scale,
          .controlHeight = Style::controlHeight * scale,
          .horizontalPadding = Style::spaceSm * scale,
          .enabled = enabled,
          .width = 120.0F * scale,
          .height = Style::controlHeight * scale,
          .onSubmit =
              [this, name](const std::string& text) {
                const auto trimmed = StringUtils::trim(text);
                if (!isColor(trimmed)) {
                  m_bspwm.setError(i18n::tr("system-settings.bspwm.errors.color"));
                  return;
                }
                m_bspwm.stage(name, StringUtils::toLower(trimmed));
              },
          .submitOnFocusLoss = true,
      });
    }
    return nullptr;
  }

  void BspwmPage::buildColorModeRow(Flex& body, const PageFilter& filter, float scale) {
    const std::string titleText = i18n::tr("system-settings.bspwm.colors.mode.label");
    const bool custom = customColors();
    std::string subtitle = i18n::tr(
        custom ? "system-settings.bspwm.colors.mode.custom-description"
               : (paletteTemplateEnabled() ? "system-settings.bspwm.colors.mode.palette-description"
                                           : "system-settings.bspwm.colors.mode.template-off")
    );
    if (filter.showOverriddenOnly || !matchesQuery(filter.searchQuery, {titleText, subtitle})) {
      return;
    }
    std::vector<std::string> options = {
        i18n::tr("system-settings.bspwm.colors.mode.palette"), i18n::tr("system-settings.bspwm.colors.mode.custom")
    };
    addSettingRow(
        body, RowSpec{.title = titleText, .subtitle = std::move(subtitle)},
        makeSelect(
            std::move(options), std::size_t{custom ? 1U : 0U}, scale,
            [this, custom](std::size_t index) {
              const bool toCustom = index == 1;
              if (toCustom == custom) {
                return;
              }
              DeferredCall::callLater([this, toCustom] {
                std::vector<std::string> args;
                nlohmann::json colors = nlohmann::json::object();
                for (const auto& spec : kSpecs) {
                  if (spec.kind == Kind::Color) {
                    m_bspwm.unstage(spec.key);
                    const auto* setting = m_bspwm.find(spec.key);
                    if (toCustom && setting != nullptr && setting->live.is_string()) {
                      colors[std::string(spec.key)] = setting->live;
                    } else if (!toCustom) {
                      args.emplace_back(spec.key);
                    }
                  }
                }
                if (toCustom && colors.size() != 4) {
                  m_bspwm.setError(i18n::tr("system-settings.bspwm.errors.colors-unavailable"));
                  return;
                }
                args.insert(args.begin(), toCustom ? "settings-apply" : "settings-reset");
                if (toCustom) {
                  args.push_back(colors.dump());
                }
                // The template follows the switch once the helper confirms it.
                m_bspwm.run(std::move(args), [this, toCustom] { setPaletteTemplate(!toCustom); });
                m_bspwm.notifyRebuild();
              });
            },
            !m_bspwm.busy()
        ),
        scale, {}, m_bspwm.callbacks()
    );
  }

  std::unique_ptr<Node> BspwmPage::build(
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
    if (!m_expandedInitialized) {
      m_expandedInitialized = true;
      m_expandedGroups.insert("bspwm-gaps");
      m_expandedGroups.insert("bspwm-borders");
    }
    SectionBuilder sections(*root, m_expandedGroups, scale, !searching, callbacks.jumpRow);
    const std::size_t headingRows = root->children().size();

    if (!m_bspwm.buildStatus(*root, scale, searching)) {
      if (searching) {
        return nullptr;
      }
      return root;
    }

    const bool dockPadding = m_context.platform != nullptr && m_context.platform->dockReservesSpace();
    const bool custom = customColors();
    for (const auto section : kSections) {
      auto staging = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceSm * scale});
      if (section == "colors") {
        buildColorModeRow(*staging, filter, scale);
      }
      for (const auto& spec : kSpecs) {
        if (spec.section != section) {
          continue;
        }
        const bool color = spec.kind == Kind::Color;
        const bool overridden = !color && m_bspwm.modified(spec.key);
        std::string titleText = settingText(spec.key, "label");
        std::string subtitle = settingText(spec.key, "description");
        if ((spec.advanced && !filter.showAdvanced)
            || (filter.showOverriddenOnly && !overridden)
            || !matchesQuery(filter.searchQuery, {titleText, subtitle, spec.key})) {
          continue;
        }
        auto row = m_bspwm.rowSpec(
            std::move(titleText), std::move(subtitle), spec.advanced, {std::string(spec.key)},
            std::string(kBspwmKeyPrefix) + std::string(spec.key)
        );
        // Colours reset through the Palette/Custom switch.
        row.overridden = overridden;
        const bool enabled = color ? custom : !(spec.section == "padding" && dockPadding);
        addSettingRow(*staging, row, buildControl(spec.key, scale, enabled), scale, armedResetKey, m_bspwm.callbacks());
      }
      if (staging->children().empty()) {
        continue;
      }
      const std::string name(section);
      auto* body = sections.begin(i18n::tr("system-settings.bspwm.sections." + name), "bspwm-" + name);
      if (section == "padding" && dockPadding && !searching) {
        body->addChild(makeNotice(i18n::tr("system-settings.bspwm.padding.dock"), scale, false));
      }
      body->addChild(std::move(staging));
    }

    if (searching && root->children().size() == headingRows) {
      return nullptr;
    }
    return root;
  }

} // namespace system_settings

#include "shell/system_settings/bspwm_page.h"

#include "compositors/compositor_platform.h"
#include "config/config_service.h"
#include "config/config_types.h"
#include "core/deferred_call.h"
#include "i18n/i18n.h"
#include "render/scene/node.h"
#include "shell/display/clipboard_service.h"
#include "shell/system_settings/system_settings_helper.h"
#include "shell/system_settings/system_settings_rows.h"
#include "ui/builders.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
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

    constexpr std::string_view kKeyPrefix = "bspwm:";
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
        SettingSpec{.key = "focus_follows_pointer", .section = "focus", .kind = Kind::Toggle},
        SettingSpec{.key = "pointer_follows_focus", .section = "focus", .kind = Kind::Toggle},
        SettingSpec{.key = "pointer_follows_monitor", .section = "focus", .kind = Kind::Toggle, .advanced = true},
        SettingSpec{
            .key = "click_to_focus",
            .section = "focus",
            .kind = Kind::Choice,
            .choices = "button1 button2 button3 any none",
        },
        SettingSpec{.key = "swallow_first_click", .section = "focus", .kind = Kind::Toggle, .advanced = true},
        SettingSpec{
            .key = "pointer_modifier",
            .section = "focus",
            .kind = Kind::Choice,
            .choices = "mod4 mod1 shift control lock mod2 mod3 mod5",
            .advanced = true,
        },
    };

    constexpr std::array<std::string_view, 7> kSections = {"gaps",   "padding", "borders", "colors",
                                                           "splits", "monocle", "focus"};

    const SettingSpec* findSpec(std::string_view key) {
      const auto* const it = std::ranges::find(kSpecs, key, &SettingSpec::key);
      return it == kSpecs.end() ? nullptr : it;
    }

    std::vector<std::string> splitChoices(std::string_view choices) {
      std::vector<std::string> values;
      for (const auto part : std::views::split(choices, ' ')) {
        values.emplace_back(part.begin(), part.end());
      }
      return values;
    }

    std::string settingText(std::string_view key, std::string_view field) {
      return i18n::tr("system-settings.bspwm.settings." + std::string(key) + "." + std::string(field));
    }

    bool isColor(std::string_view text) {
      static const std::regex kColor("#[0-9a-fA-F]{6}");
      return std::regex_match(text.begin(), text.end(), kColor);
    }

    std::string joinLines(const std::vector<std::string>& lines) {
      std::string joined;
      for (const auto& line : lines) {
        joined += line;
        joined += '\n';
      }
      return joined;
    }

  } // namespace

  BspwmPage::BspwmPage(BspwmPageContext context) : m_context(context) {}

  BspwmPage::~BspwmPage() { *m_alive = false; }

  std::string BspwmPage::title() const { return i18n::tr("system-settings.bspwm.title"); }

  std::string BspwmPage::keywords() const {
    return i18n::tr("system-settings.bspwm.title") + " " + i18n::tr("system-settings.bspwm.keywords");
  }

  void BspwmPage::notifyRebuild() const {
    if (m_callbacks.requestRebuild) {
      m_callbacks.requestRebuild();
    }
  }

  void BspwmPage::run(std::vector<std::string> args) {
    if (m_busy) {
      return;
    }
    m_busy = true;
    m_restartArmed = false;
    (void)runHelper(kBspwmHelper, std::move(args), m_alive, [this](const HelperResult& result) {
      onResult(result.data, result.error);
    });
  }

  void BspwmPage::onResult(const nlohmann::json& data, const std::string& error) {
    m_busy = false;
    const auto pendingTemplate = std::exchange(m_pendingTemplate, std::nullopt);
    if (!error.empty()) {
      // Staged edits stay so the user can retry.
      m_message = error;
      m_messageIsError = true;
      m_loaded = true;
      notifyRebuild();
      return;
    }
    JsonReader reader(data);
    if (const auto* settings = reader.field("settings", false); settings != nullptr) {
      std::map<std::string, Setting, std::less<>> parsed;
      bool valid = settings->is_object();
      if (valid) {
        for (const auto& [key, item] : settings->items()) {
          JsonReader setting(item);
          const auto* value = setting.field("value");
          const auto* live = setting.field("live");
          auto owner = setting.string("owner");
          if (!setting.ok()) {
            valid = false;
            break;
          }
          parsed[key] = Setting{.owner = std::move(owner), .value = *value, .live = *live};
        }
      }
      auto install = reader.string("install");
      auto bspwmrc = reader.string("bspwmrc");
      auto installLines = reader.strings("installLines");
      const auto restartNeeded = reader.strings("restartNeeded", false);
      const auto warning = reader.string("warning", false);
      if (!valid || !reader.ok()) {
        m_message = i18n::tr("system-settings.errors.helper-format");
        m_messageIsError = true;
        m_loaded = true;
        notifyRebuild();
        return;
      }
      m_settings = std::move(parsed);
      m_staged.clear();
      m_loaded = true;
      m_install = std::move(install);
      m_bspwmrc = std::move(bspwmrc);
      m_installLines = std::move(installLines);
      for (const auto& key : restartNeeded) {
        if (!std::ranges::contains(m_restartNeeded, key)) {
          m_restartNeeded.push_back(key);
        }
      }
      m_message = warning;
      m_messageIsError = !warning.empty();
    } else {
      // `restart` reports nothing; bspwm re-ran bspwmrc, so re-read everything.
      m_restartNeeded.clear();
      m_loaded = false;
      m_message = i18n::tr("system-settings.bspwm.restart.done");
      m_messageIsError = false;
    }
    if (pendingTemplate.has_value()) {
      setPaletteTemplate(*pendingTemplate);
    }
    notifyRebuild();
  }

  bool BspwmPage::owned(std::string_view key) const {
    const auto it = m_settings.find(key);
    return it != m_settings.end() && (it->second.owner == "noc-x" || it->second.owner == "shadowed");
  }

  bool BspwmPage::customColors() const {
    return std::ranges::any_of(kSpecs, [this](const SettingSpec& spec) {
      return spec.kind == Kind::Color && owned(spec.key);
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

  void BspwmPage::stage(std::string_view key, nlohmann::json value) {
    const auto it = m_settings.find(key);
    const bool unchanged = it != m_settings.end() && (owned(key) ? it->second.value : it->second.live) == value;
    if (unchanged) {
      m_staged.erase(std::string(key));
    } else {
      m_staged[std::string(key)] = std::move(value);
    }
    m_message.clear();
    m_messageIsError = false;
    notifyRebuild();
  }

  nlohmann::json BspwmPage::shown(std::string_view key) const {
    if (const auto staged = m_staged.find(key); staged != m_staged.end()) {
      return staged->second;
    }
    const auto it = m_settings.find(key);
    if (it == m_settings.end()) {
      return nullptr;
    }
    return owned(key) ? it->second.value : it->second.live;
  }

  bool BspwmPage::hasPending() const { return m_loaded && !m_staged.empty(); }

  void BspwmPage::applyAll() {
    if (!hasPending() || m_busy) {
      return;
    }
    nlohmann::json changes = nlohmann::json::object();
    for (const auto& [key, value] : m_staged) {
      changes[key] = value;
    }
    run({"settings-apply", changes.dump()});
  }

  std::vector<std::string> BspwmPage::resettableKeyPaths() const {
    std::vector<std::string> paths;
    for (const auto& spec : kSpecs) {
      // Colours reset through the Palette/Custom switch.
      if (spec.kind != Kind::Color && (owned(spec.key) || m_staged.contains(spec.key))) {
        paths.push_back(std::string(kKeyPrefix) + std::string(spec.key));
      }
    }
    return paths;
  }

  void BspwmPage::resetKeyPath(std::string_view keyPath) {
    if (!keyPath.starts_with(kKeyPrefix)) {
      return;
    }
    const std::string key(keyPath.substr(kKeyPrefix.size()));
    if (m_staged.erase(key) > 0) {
      notifyRebuild();
      return;
    }
    if (owned(key)) {
      run({"settings-reset", key});
    }
  }

  void BspwmPage::resetAll() {
    m_staged.clear();
    std::vector<std::string> args = {"settings-reset"};
    for (const auto& spec : kSpecs) {
      if (spec.kind != Kind::Color && owned(spec.key)) {
        args.emplace_back(spec.key);
      }
    }
    if (args.size() > 1) {
      run(std::move(args));
    }
  }

  void BspwmPage::reloadFromDisk() {
    m_staged.clear();
    m_message.clear();
    m_messageIsError = false;
    m_restartArmed = false;
    m_loaded = false;
  }

  void BspwmPage::buildInstallNotice(Flex& root, float scale) {
    if (m_install == "installed" || m_installLines.empty()) {
      return;
    }
    const std::string lines = joinLines(m_installLines);
    auto actions = ui::row({.align = FlexAlign::Center, .gap = Style::spaceSm * scale});
    if (m_install == "not-installed") {
      actions->addChild(makeActionButton(
          i18n::tr("system-settings.bspwm.install.install"), ButtonVariant::Primary, !m_busy, scale,
          [this] { DeferredCall::callLater([this] { run({"install"}); }); }
      ));
    }
    actions->addChild(makeActionButton(
        i18n::tr("system-settings.bspwm.install.copy"), ButtonVariant::Outline, m_context.clipboard != nullptr, scale,
        [clipboard = m_context.clipboard, lines] {
          if (clipboard != nullptr) {
            (void)clipboard->copyText(lines);
          }
        }
    ));
    auto body = ui::column({.align = FlexAlign::Start, .gap = Style::spaceSm * scale, .fillWidth = true});
    body->addChild(
        ui::selectableLabel({
            .label = {
                .text = lines,
                .fontSize = Style::fontSizeCaption * scale,
                .fontFamily = "monospace",
                .color = colorSpecFromRole(ColorRole::OnSurface),
                .maxLines = 3,
            },
        })
    );
    body->addChild(std::move(actions));
    const std::string text = i18n::tr(
        m_install == "not-installed" ? "system-settings.bspwm.install.not-installed"
                                     : "system-settings.bspwm.install.manual",
        "path", m_bspwmrc
    );
    root.addChild(makeNotice(text, scale, false, std::move(body)));
  }

  void BspwmPage::buildRestartNotice(Flex& root, float scale) {
    if (m_restartNeeded.empty()) {
      return;
    }
    std::string names;
    for (const auto& key : m_restartNeeded) {
      if (!names.empty()) {
        names += ", ";
      }
      names += findSpec(key) != nullptr ? settingText(key, "label") : key;
    }
    const bool armed = m_restartArmed;
    auto action = ui::column({.align = FlexAlign::Start, .gap = Style::spaceXs * scale});
    action->addChild(makeActionButton(
        i18n::tr(armed ? "system-settings.bspwm.restart.confirm" : "system-settings.bspwm.restart.button"),
        armed ? ButtonVariant::Destructive : ButtonVariant::Outline, !m_busy, scale, [this, armed] {
          if (!armed) {
            m_restartArmed = true;
            if (m_callbacks.requestContentRebuild) {
              m_callbacks.requestContentRebuild();
            }
            return;
          }
          DeferredCall::callLater([this] { run({"restart"}); });
        }
    ));
    // Restarting reruns all of bspwmrc, so say what that resets before the second click.
    action->addChild(
        ui::label({
            .text = i18n::tr("system-settings.bspwm.restart.caption"),
            .fontSize = Style::fontSizeCaption * scale,
            .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
            .maxLines = 3,
        })
    );
    root.addChild(
        makeNotice(i18n::tr("system-settings.bspwm.restart.notice", "settings", names), scale, false, std::move(action))
    );
  }

  std::unique_ptr<Node> BspwmPage::buildControl(std::string_view key, float scale, bool enabled) {
    const auto* spec = findSpec(key);
    const auto value = shown(key);
    const std::string name(key);
    enabled = enabled && !m_busy;
    switch (spec->kind) {
    case Kind::Toggle:
      return makeToggle(
          value.is_boolean() && value.get<bool>(), scale, [this, name](bool checked) { stage(name, checked); },
          enabled && !value.is_null()
      );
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
              stage(name, static_cast<double>(committed) / 100.0);
            } else {
              stage(name, committed);
            }
          },
      });
    }
    case Kind::Choice: {
      auto choices = splitChoices(spec->choices);
      std::vector<std::string> labels;
      labels.reserve(choices.size());
      std::optional<std::size_t> selected;
      for (std::size_t i = 0; i < choices.size(); ++i) {
        labels.push_back(i18n::tr("system-settings.bspwm.values." + choices[i]));
        if (value.is_string() && value.get<std::string>() == choices[i]) {
          selected = i;
        }
      }
      return makeSelect(
          std::move(labels), selected, scale,
          [this, name, choices](std::size_t index) {
            if (index < choices.size()) {
              stage(name, choices[index]);
            }
          },
          enabled && !value.is_null()
      );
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
                  m_message = i18n::tr("system-settings.bspwm.errors.color");
                  m_messageIsError = true;
                  notifyRebuild();
                  return;
                }
                stage(name, StringUtils::toLower(trimmed));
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
                    m_staged.erase(std::string(spec.key));
                    const auto it = m_settings.find(spec.key);
                    if (toCustom && it != m_settings.end() && it->second.live.is_string()) {
                      colors[std::string(spec.key)] = it->second.live;
                    } else if (!toCustom) {
                      args.emplace_back(spec.key);
                    }
                  }
                }
                if (toCustom && colors.size() != 4) {
                  m_message = i18n::tr("system-settings.bspwm.errors.colors-unavailable");
                  m_messageIsError = true;
                  notifyRebuild();
                  return;
                }
                args.insert(args.begin(), toCustom ? "settings-apply" : "settings-reset");
                if (toCustom) {
                  args.push_back(colors.dump());
                }
                run(std::move(args));
                if (m_busy) {
                  m_pendingTemplate = !toCustom;
                }
                notifyRebuild();
              });
            },
            !m_busy
        ),
        scale, {}, m_callbacks
    );
  }

  std::unique_ptr<Node> BspwmPage::build(
      float scale, const PageFilter& filter, std::string_view armedResetKey, const PageCallbacks& callbacks
  ) {
    m_callbacks = callbacks;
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
      m_expandedGroups.insert("gaps");
      m_expandedGroups.insert("borders");
    }
    SectionBuilder sections(*root, m_expandedGroups, scale, !searching, callbacks.jumpRow);
    const std::size_t headingRows = root->children().size();

    if (!m_loaded && !m_busy) {
      DeferredCall::callLater([this] {
        if (!m_loaded && !m_busy) {
          run({"settings"});
          notifyRebuild();
        }
      });
    }
    if (!searching) {
      if (!m_message.empty()) {
        root->addChild(makeNotice(m_message, scale, m_messageIsError));
      }
      if (m_loaded) {
        buildInstallNotice(*root, scale);
        buildRestartNotice(*root, scale);
      }
    }
    if (!m_loaded) {
      if (searching) {
        return nullptr;
      }
      if (m_busy) {
        root->addChild(makeNotice(i18n::tr("system-settings.bspwm.status.reading"), scale, false));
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
        const auto it = m_settings.find(spec.key);
        const std::string owner = it != m_settings.end() ? it->second.owner : std::string{};
        const bool color = spec.kind == Kind::Color;
        const bool overridden = !color && (owned(spec.key) || m_staged.contains(spec.key));
        std::string titleText = settingText(spec.key, "label");
        std::string subtitle = settingText(spec.key, "description");
        if ((spec.advanced && !filter.showAdvanced)
            || (filter.showOverriddenOnly && !overridden)
            || !matchesQuery(filter.searchQuery, {titleText, subtitle, spec.key})) {
          continue;
        }
        if (owner == "shadowed") {
          subtitle += " " + i18n::tr("system-settings.bspwm.owner.shadowed");
        } else if (owner == "user") {
          subtitle += " " + i18n::tr("system-settings.bspwm.owner.user");
        }
        const bool enabled = color ? custom : !(spec.section == "padding" && dockPadding);
        addSettingRow(
            *staging,
            RowSpec{
                .title = std::move(titleText),
                .subtitle = std::move(subtitle),
                .advanced = spec.advanced,
                .overridden = overridden,
                .keyPath = std::string(kKeyPrefix) + std::string(spec.key),
                .shadowed = owner == "shadowed",
            },
            buildControl(spec.key, scale, enabled), scale, armedResetKey, m_callbacks
        );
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

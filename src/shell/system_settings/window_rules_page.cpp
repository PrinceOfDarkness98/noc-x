#include "shell/system_settings/window_rules_page.h"

#include "core/deferred_call.h"
#include "i18n/i18n.h"
#include "render/scene/node.h"
#include "shell/system_settings/system_settings_helper.h"
#include "shell/system_settings/system_settings_rows.h"
#include "ui/builders.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "util/string_utils.h"

#include <algorithm>
#include <array>
#include <ranges>
#include <utility>

namespace system_settings {

  namespace {

    constexpr std::string_view kRulesKeyPath = "rules";
    // bspwm copies rule consequences into a 256-byte buffer; the helper refuses longer ones too.
    constexpr std::size_t kMaxEffectBytes = 255;
    constexpr float kFieldWidth = 220.0F;

    struct Consequence {
      std::string_view key;
      // Space-separated values offered in a menu; empty for free text.
      std::string_view choices;
    };

    constexpr std::array<Consequence, 19> kConsequences = {{
        {.key = "monitor", .choices = {}},
        {.key = "desktop", .choices = {}},
        {.key = "node", .choices = {}},
        {.key = "state", .choices = "tiled pseudo_tiled floating fullscreen"},
        {.key = "layer", .choices = "below normal above"},
        {.key = "split_dir", .choices = "north west south east"},
        {.key = "split_ratio", .choices = {}},
        {.key = "rectangle", .choices = {}},
        {.key = "honor_size_hints", .choices = "true false tiled floating"},
        {.key = "hidden", .choices = "on off"},
        {.key = "sticky", .choices = "on off"},
        {.key = "private", .choices = "on off"},
        {.key = "locked", .choices = "on off"},
        {.key = "marked", .choices = "on off"},
        {.key = "center", .choices = "on off"},
        {.key = "follow", .choices = "on off"},
        {.key = "manage", .choices = "on off"},
        {.key = "focus", .choices = "on off"},
        {.key = "border", .choices = "on off"},
    }};

    std::vector<std::string> splitChoices(std::string_view choices) {
      std::vector<std::string> values;
      for (const auto part : std::views::split(choices, ' ')) {
        values.emplace_back(part.begin(), part.end());
      }
      return values;
    }

    std::string field(const std::string& value) { return value.empty() ? std::string("*") : value; }

    std::size_t effectBytes(const WindowRule& rule) {
      std::size_t bytes = 0;
      for (const auto& [key, value] : rule.effects) {
        bytes += (bytes == 0 ? 0 : 1) + key.size() + 1 + value.size();
      }
      return bytes;
    }

    std::string describe(const WindowRule& rule) {
      std::string text = rule.className + ":" + rule.instance + ":" + rule.name + "  →";
      for (const auto& [key, value] : rule.effects) {
        text += ' ';
        text += key;
        text += '=';
        text += value;
      }
      return text;
    }

    nlohmann::json toJson(const std::vector<WindowRule>& rules) {
      auto array = nlohmann::json::array();
      for (const auto& rule : rules) {
        auto effects = nlohmann::json::object();
        for (const auto& [key, value] : rule.effects) {
          effects[key] = value;
        }
        array.push_back({
            {"class", field(rule.className)},
            {"instance", field(rule.instance)},
            {"name", field(rule.name)},
            {"oneShot", rule.oneShot},
            {"effects", std::move(effects)},
        });
      }
      return array;
    }

    // Returns nullopt when a rule is not in the helper's format.
    std::optional<std::vector<WindowRule>> parseRules(const nlohmann::json& rules) {
      if (!rules.is_array()) {
        return std::nullopt;
      }
      std::vector<WindowRule> parsed;
      for (const auto& item : rules) {
        JsonReader reader(item);
        WindowRule rule{
            .className = reader.string("class"),
            .instance = reader.string("instance"),
            .name = reader.string("name"),
            .oneShot = reader.boolean("oneShot"),
            .effects = {},
        };
        const auto* effects = reader.field("effects");
        if (!reader.ok() || !effects->is_object()) {
          return std::nullopt;
        }
        JsonReader effectReader(*effects);
        for (const auto& consequence : kConsequences) {
          if (auto value = effectReader.string(consequence.key, false); !value.empty()) {
            rule.effects.emplace_back(std::string(consequence.key), std::move(value));
          }
        }
        if (!effectReader.ok()) {
          return std::nullopt;
        }
        parsed.push_back(std::move(rule));
      }
      return parsed;
    }

  } // namespace

  WindowRulesPage::WindowRulesPage() = default;

  WindowRulesPage::~WindowRulesPage() { *m_alive = false; }

  std::string WindowRulesPage::title() const { return i18n::tr("system-settings.window-rules.title"); }

  std::string WindowRulesPage::keywords() const {
    return i18n::tr("system-settings.window-rules.title") + " " + i18n::tr("system-settings.window-rules.keywords");
  }

  void WindowRulesPage::notifyRebuild() const {
    if (m_callbacks.requestRebuild) {
      m_callbacks.requestRebuild();
    }
  }

  void WindowRulesPage::notifyContentRebuild() const {
    if (m_callbacks.requestContentRebuild) {
      m_callbacks.requestContentRebuild();
    }
  }

  void WindowRulesPage::run(Action action, std::vector<std::string> args) {
    if (m_busy) {
      return;
    }
    m_busy = true;
    if (action == Action::Detect) {
      m_message = i18n::tr("system-settings.window-rules.detect.waiting");
      m_messageIsError = false;
    }
    (void)runHelper(kBspwmHelper, std::move(args), m_alive, [this, action](const HelperResult& result) {
      onResult(action, result.data, result.error);
    });
  }

  void WindowRulesPage::onResult(Action action, const nlohmann::json& data, const std::string& error) {
    m_busy = false;
    m_message.clear();
    m_messageIsError = false;
    if (!error.empty()) {
      // Staged rules stay so the user can retry.
      m_message = error;
      m_messageIsError = true;
      m_loaded = true;
      notifyRebuild();
      return;
    }
    JsonReader reader(data);
    if (action == Action::Detect) {
      if (!reader.boolean("cancelled", false)) {
        auto className = reader.string("class");
        auto instance = reader.string("instance");
        auto name = reader.string("name");
        if (reader.ok()) {
          m_draft.className = field(className);
          m_draft.instance = field(instance);
          m_draft.name = field(name);
        }
      }
      if (!reader.ok()) {
        m_message = i18n::tr("system-settings.errors.helper-format");
        m_messageIsError = true;
      }
      notifyRebuild();
      return;
    }
    const auto* rules = reader.field("rules");
    auto parsed = rules != nullptr ? parseRules(*rules) : std::nullopt;
    const auto warning = reader.string("warning", false);
    if (!parsed.has_value() || !reader.ok()) {
      m_message = i18n::tr("system-settings.errors.helper-format");
      m_messageIsError = true;
      m_loaded = true;
      notifyRebuild();
      return;
    }
    m_applied = std::move(*parsed);
    m_rules = m_applied;
    m_loaded = true;
    m_pendingDelete.reset();
    m_message =
        action == Action::Apply && warning.empty() ? i18n::tr("system-settings.window-rules.status.applied") : warning;
    m_messageIsError = !warning.empty();
    notifyRebuild();
  }

  bool WindowRulesPage::hasPending() const { return m_loaded && m_rules != m_applied; }

  void WindowRulesPage::applyAll() {
    if (!hasPending() || m_busy) {
      return;
    }
    m_editing.reset();
    run(Action::Apply, {"rules-apply", toJson(m_rules).dump()});
  }

  std::vector<std::string> WindowRulesPage::resettableKeyPaths() const {
    return hasPending() ? std::vector<std::string>{std::string(kRulesKeyPath)} : std::vector<std::string>{};
  }

  void WindowRulesPage::resetKeyPath(std::string_view keyPath) {
    if (keyPath == kRulesKeyPath) {
      resetAll();
    }
  }

  void WindowRulesPage::resetAll() {
    m_rules = m_applied;
    m_editing.reset();
    m_pendingDelete.reset();
  }

  void WindowRulesPage::reloadFromDisk() {
    resetAll();
    m_message.clear();
    m_messageIsError = false;
    m_loaded = false;
  }

  void WindowRulesPage::startEdit(std::optional<std::size_t> index) {
    m_editing = index.value_or(m_rules.size());
    m_draft = index.has_value() && *index < m_rules.size() ? m_rules[*index] : WindowRule{};
    m_pendingDelete.reset();
    m_message.clear();
    m_messageIsError = false;
    notifyRebuild();
  }

  void WindowRulesPage::setEffect(const std::string& key, const std::string& value) {
    auto& effects = m_draft.effects;
    std::erase_if(effects, [&key](const auto& effect) { return effect.first == key; });
    if (value.empty()) {
      return;
    }
    // Keep the canonical consequence order so unchanged rules compare equal.
    const auto rank = [](std::string_view name) {
      return std::ranges::find(kConsequences, name, &Consequence::key) - kConsequences.begin();
    };
    const auto position =
        std::ranges::find_if(effects, [&](const auto& effect) { return rank(effect.first) > rank(key); });
    effects.emplace(position, key, value);
  }

  void WindowRulesPage::buildForm(Flex& root, float scale) {
    auto card = ui::column({
        .align = FlexAlign::Stretch,
        .gap = Style::spaceSm * scale,
        .padding = Style::spaceMd * scale,
        .fillWidth = true,
        .configure = [scale](Flex& section) { section.setCardStyle(scale); },
    });
    const bool adding = m_editing == m_rules.size();
    const char* titleKey =
        adding ? "system-settings.window-rules.form.add-title" : "system-settings.window-rules.form.edit-title";
    card->addChild(makeLabel(
        i18n::tr(titleKey), Style::fontSizeTitle * scale, colorSpecFromRole(ColorRole::OnSurface), FontWeight::Bold
    ));
    const auto textInput =
        [scale](std::string value, std::string placeholder, std::function<void(const std::string&)> set) {
          return ui::input({
              .value = std::move(value),
              .placeholder = std::move(placeholder),
              .fontSize = Style::fontSizeBody * scale,
              .controlHeight = Style::controlHeight * scale,
              .horizontalPadding = Style::spaceSm * scale,
              .width = kFieldWidth * scale,
              .height = Style::controlHeight * scale,
              .onChange = [set = std::move(set)](const std::string& text) { set(StringUtils::trim(text)); },
          });
        };
    for (const auto& [name, member] : {
             std::pair{"class", &WindowRule::className},
             std::pair{"instance", &WindowRule::instance},
             std::pair{"name", &WindowRule::name},
         }) {
      const std::string base = std::string("system-settings.window-rules.form.") + name;
      addSettingRow(
          *card, RowSpec{.title = i18n::tr(base + ".label"), .subtitle = i18n::tr(base + ".description")},
          textInput(
              m_draft.*member == "*" ? std::string{} : m_draft.*member, "*",
              [this, member](const std::string& text) { m_draft.*member = field(text); }
          ),
          scale, {}, m_callbacks
      );
    }
    card->addChild(makeActionButton(
        i18n::tr("system-settings.window-rules.detect.button"), ButtonVariant::Outline, !m_busy, scale,
        [this] { DeferredCall::callLater([this] { run(Action::Detect, {"detect"}); }); }
    ));
    addSettingRow(
        *card,
        RowSpec{
            .title = i18n::tr("system-settings.window-rules.form.one-shot.label"),
            .subtitle = i18n::tr("system-settings.window-rules.form.one-shot.description"),
        },
        makeToggle(m_draft.oneShot, scale, [this](bool value) { m_draft.oneShot = value; }), scale, {}, m_callbacks
    );

    const auto unset = i18n::tr("system-settings.window-rules.form.unset");
    for (const auto& consequence : kConsequences) {
      const std::string key(consequence.key);
      const auto it = std::ranges::find(m_draft.effects, key, &std::pair<std::string, std::string>::first);
      const std::string current = it != m_draft.effects.end() ? it->second : std::string{};
      std::unique_ptr<Node> control;
      if (consequence.choices.empty()) {
        control = textInput(current, unset, [this, key](const std::string& text) { setEffect(key, text); });
      } else {
        auto values = splitChoices(consequence.choices);
        std::vector<std::string> labels = {unset};
        labels.insert(labels.end(), values.begin(), values.end());
        const auto found = std::ranges::find(values, current);
        const std::size_t selected = found == values.end() ? 0 : 1 + static_cast<std::size_t>(found - values.begin());
        control = makeSelect(std::move(labels), selected, scale, [this, key, values](std::size_t index) {
          setEffect(key, index == 0 || index > values.size() ? std::string{} : values[index - 1]);
          notifyContentRebuild();
        });
      }
      addSettingRow(
          *card, RowSpec{
                     .title = i18n::tr("system-settings.window-rules.consequences." + key + ".label"),
                     .subtitle = i18n::tr("system-settings.window-rules.consequences." + key + ".description")
                 },
          std::move(control), scale, {}, m_callbacks
      );
    }

    if (const std::size_t bytes = effectBytes(m_draft); bytes > kMaxEffectBytes) {
      card->addChild(makeNotice(
          i18n::tr("system-settings.window-rules.errors.too-long", "bytes", bytes, "limit", kMaxEffectBytes), scale,
          true
      ));
    }
    auto buttons = ui::row({.align = FlexAlign::Center, .justify = FlexJustify::End, .gap = Style::spaceSm * scale});
    buttons->addChild(makeActionButton(i18n::tr("common.actions.cancel"), ButtonVariant::Ghost, true, scale, [this] {
      DeferredCall::callLater([this] {
        m_editing.reset();
        notifyRebuild();
      });
    }));
    buttons->addChild(makeActionButton(
        i18n::tr("system-settings.window-rules.form.save"), ButtonVariant::Primary, true, scale, [this] {
          DeferredCall::callLater([this] {
            if (!m_editing.has_value()) {
              return;
            }
            const std::size_t length = effectBytes(m_draft);
            if (m_draft.effects.empty() || length > kMaxEffectBytes) {
              m_message = m_draft.effects.empty()
                  ? i18n::tr("system-settings.window-rules.errors.no-effects")
                  : i18n::tr("system-settings.window-rules.errors.too-long", "bytes", length, "limit", kMaxEffectBytes);
              m_messageIsError = true;
              notifyRebuild();
              return;
            }
            m_message.clear();
            m_messageIsError = false;
            if (*m_editing < m_rules.size()) {
              m_rules[*m_editing] = m_draft;
            } else {
              m_rules.push_back(m_draft);
            }
            m_editing.reset();
            notifyRebuild();
          });
        }
    ));
    card->addChild(std::move(buttons));
    root.addChild(std::move(card));
  }

  void WindowRulesPage::buildList(Flex& body, const PageFilter& filter, float scale) {
    const auto iconButton = [scale](std::string_view glyph, bool enabled, std::function<void()> onClick) {
      return ui::button({
          .glyph = std::string(glyph),
          .glyphSize = Style::fontSizeBody * scale,
          .enabled = enabled,
          .variant = ButtonVariant::Ghost,
          .minWidth = Style::controlHeightSm * scale,
          .minHeight = Style::controlHeightSm * scale,
          .padding = Style::spaceXs * scale,
          .radius = Style::scaledRadiusMd(scale),
          .onClick = std::move(onClick),
      });
    };
    const auto deferred = [this](std::function<void()> change) {
      return [this, change = std::move(change)] {
        DeferredCall::callLater([this, change] {
          change();
          notifyRebuild();
        });
      };
    };
    for (std::size_t i = 0; i < m_rules.size(); ++i) {
      const auto& rule = m_rules[i];
      std::string description = describe(rule);
      if (!matchesQuery(filter.searchQuery, {description})) {
        continue;
      }
      const bool changed = i >= m_applied.size() || m_applied[i] != rule;
      if (filter.showOverriddenOnly && !changed) {
        continue;
      }
      auto actions = ui::row({.align = FlexAlign::Center, .gap = Style::spaceXs * scale});
      actions->addChild(makeActionButton(
          i18n::tr("system-settings.window-rules.list.edit"), ButtonVariant::Ghost, !m_busy, scale,
          [this, i] { DeferredCall::callLater([this, i] { startEdit(i); }); }
      ));
      actions->addChild(makeActionButton(
          i18n::tr("system-settings.window-rules.list.duplicate"), ButtonVariant::Ghost, !m_busy, scale,
          deferred([this, i] {
            if (i < m_rules.size()) {
              WindowRule copy = m_rules[i];
              m_rules.insert(m_rules.begin() + static_cast<std::ptrdiff_t>(i) + 1, std::move(copy));
            }
          })
      ));
      const bool armed = m_pendingDelete == i;
      const char* deleteKey =
          armed ? "system-settings.window-rules.list.confirm-delete" : "system-settings.window-rules.list.delete";
      actions->addChild(makeActionButton(
          i18n::tr(deleteKey), armed ? ButtonVariant::Destructive : ButtonVariant::Ghost, !m_busy, scale,
          deferred([this, i, armed] {
            if (!armed) {
              m_pendingDelete = i;
              return;
            }
            m_pendingDelete.reset();
            if (i < m_rules.size()) {
              m_rules.erase(m_rules.begin() + static_cast<std::ptrdiff_t>(i));
            }
          })
      ));
      actions->addChild(iconButton("arrow-up", !m_busy && i > 0, deferred([this, i] {
                                     if (i > 0 && i < m_rules.size()) {
                                       std::swap(m_rules[i - 1], m_rules[i]);
                                     }
                                   })));
      actions->addChild(iconButton("arrow-down", !m_busy && i + 1 < m_rules.size(), deferred([this, i] {
                                     if (i + 1 < m_rules.size()) {
                                       std::swap(m_rules[i], m_rules[i + 1]);
                                     }
                                   })));
      addSettingRow(
          body,
          RowSpec{
              .title = std::move(description),
              .subtitle = rule.oneShot ? i18n::tr("system-settings.window-rules.list.one-shot") : std::string{},
          },
          std::move(actions), scale, {}, m_callbacks
      );
    }
    if (m_rules.empty()) {
      body.addChild(makeLabel(
          i18n::tr("system-settings.window-rules.list.empty"), Style::fontSizeCaption * scale,
          colorSpecFromRole(ColorRole::OnSurfaceVariant)
      ));
    }
    if (filter.searchQuery.empty()) {
      body.addChild(makeActionButton(
          i18n::tr("system-settings.window-rules.list.add"), ButtonVariant::Primary, !m_busy, scale,
          [this] { DeferredCall::callLater([this] { startEdit(std::nullopt); }); }
      ));
    }
  }

  std::unique_ptr<Node> WindowRulesPage::build(
      float scale, const PageFilter& filter, std::string_view /*armedResetKey*/, const PageCallbacks& callbacks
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
      m_expandedGroups.insert("rules");
    }
    SectionBuilder sections(*root, m_expandedGroups, scale, !searching, callbacks.jumpRow);

    if (!m_loaded && !m_busy) {
      DeferredCall::callLater([this] {
        if (!m_loaded && !m_busy) {
          run(Action::Read, {"settings"});
          notifyRebuild();
        }
      });
    }
    if (!searching && !m_message.empty()) {
      root->addChild(makeNotice(m_message, scale, m_messageIsError));
    }
    if (!m_loaded) {
      if (searching) {
        return nullptr;
      }
      return root;
    }
    if (!searching) {
      root->addChild(makeLabel(
          i18n::tr("system-settings.window-rules.hint"), Style::fontSizeCaption * scale,
          colorSpecFromRole(ColorRole::OnSurfaceVariant)
      ));
    }
    if (m_editing.has_value() && !searching) {
      buildForm(*root, scale);
      return root;
    }
    auto staging = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceSm * scale});
    buildList(*staging, filter, scale);
    if (searching && m_rules.empty()) {
      return nullptr;
    }
    if (searching && staging->children().empty()) {
      return nullptr;
    }
    auto* body = sections.begin(i18n::tr("system-settings.window-rules.sections.rules"), "rules");
    body->addChild(std::move(staging));
    return root;
  }

} // namespace system_settings

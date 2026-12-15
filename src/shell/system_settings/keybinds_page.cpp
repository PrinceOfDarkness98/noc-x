#include "shell/system_settings/keybinds_page.h"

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

#include <utility>

namespace system_settings {

  namespace {

    constexpr std::string_view kUnbindCommand = "true";
    constexpr float kFieldWidth = 320.0F;

    std::string lineText(const nlohmann::json& line) {
      if (line.is_number_integer()) {
        return std::to_string(line.get<std::int64_t>());
      }
      return line.is_string() ? line.get<std::string>() : std::string("-1");
    }

  } // namespace

  KeybindsPage::KeybindsPage() = default;

  KeybindsPage::~KeybindsPage() { *m_alive = false; }

  std::string KeybindsPage::title() const { return i18n::tr("system-settings.keybinds.title"); }

  std::string KeybindsPage::keywords() const {
    return i18n::tr("system-settings.keybinds.title") + " " + i18n::tr("system-settings.keybinds.keywords");
  }

  void KeybindsPage::notifyRebuild() const {
    if (m_callbacks.requestRebuild) {
      m_callbacks.requestRebuild();
    }
  }

  void KeybindsPage::run(Action action, std::vector<std::string> args) {
    if (m_busy) {
      return;
    }
    m_busy = true;
    (void)runHelper(kSxhkdHelper, std::move(args), m_alive, [this, action](const HelperResult& result) {
      onResult(action, result.data, result.error);
    });
  }

  void KeybindsPage::onResult(Action action, const nlohmann::json& data, const std::string& error) {
    m_busy = false;
    if (!error.empty()) {
      // The draft stays open so the user can fix it and save again.
      m_message = error;
      m_messageIsError = true;
      m_loaded = true;
      m_reloadAfterSave = false;
      notifyRebuild();
      return;
    }
    const auto malformed = [this] {
      m_message = i18n::tr("system-settings.errors.helper-format");
      m_messageIsError = true;
      m_loaded = true;
      m_reloadAfterSave = false;
      notifyRebuild();
    };
    JsonReader reader(data);
    if (action == Action::Capture) {
      auto chord = reader.string("chord", false);
      if (!reader.ok()) {
        malformed();
        return;
      }
      if (m_draft.has_value() && !chord.empty()) {
        m_draft->keys = std::move(chord);
      }
      notifyRebuild();
      return;
    }
    if (const auto* conflicts = reader.field("conflicts", false); conflicts != nullptr) {
      std::vector<std::string> descriptions;
      for (const auto& conflict : conflicts->is_array() ? *conflicts : nlohmann::json::array({nullptr})) {
        JsonReader item(conflict);
        const auto label = item.string("label");
        const auto source = item.string("source");
        const auto keys = item.string("keys");
        const auto command = item.string("command");
        if (!item.ok()) {
          malformed();
          return;
        }
        const char* key =
            source == "user" ? "system-settings.keybinds.conflict.user" : "system-settings.keybinds.conflict.noc-x";
        descriptions.push_back(i18n::tr(key, "keys", keys, "action", label.empty() ? command : label));
      }
      m_conflicts = std::move(descriptions);
      m_message.clear();
      m_messageIsError = false;
      notifyRebuild();
      return;
    }
    const auto* bindings = reader.field("bindings");
    std::vector<Binding> parsed;
    if (bindings != nullptr && !bindings->is_array()) {
      malformed();
      return;
    }
    for (const auto& item : bindings != nullptr ? *bindings : nlohmann::json::array()) {
      JsonReader binding(item);
      const auto* line = binding.field("line");
      Binding entry{
          .line = line != nullptr ? lineText(*line) : std::string{},
          .section = binding.string("section"),
          .keys = binding.string("keys"),
          .command = binding.string("command"),
          .label = binding.string("label"),
          .source = binding.string("source"),
          .shadowed = binding.boolean("shadowed"),
      };
      if (!binding.ok() || line == nullptr || (!line->is_number_integer() && !line->is_string())) {
        malformed();
        return;
      }
      parsed.push_back(std::move(entry));
    }
    auto path = reader.string("path");
    auto revision = reader.string("revision");
    const bool running = reader.boolean("running");
    const bool first = reader.boolean("first");
    if (!reader.ok()) {
      malformed();
      return;
    }
    m_bindings = std::move(parsed);
    m_path = std::move(path);
    m_revision = std::move(revision);
    m_running = running;
    m_first = first;
    m_loaded = true;
    m_message.clear();
    m_messageIsError = false;
    if (action == Action::Save || action == Action::Replace || action == Action::Remove) {
      m_draft.reset();
      m_conflicts.clear();
      m_pendingRemove.clear();
      m_message = i18n::tr("system-settings.keybinds.status.saved");
      // sxhkd re-reads every config file on SIGUSR1.
      m_reloadAfterSave = m_running;
    } else if (action == Action::Reload) {
      m_message = i18n::tr("system-settings.keybinds.status.reloaded");
    }
    if (std::exchange(m_reloadAfterSave, false)) {
      run(Action::Reload, {"reload", m_path});
    }
    notifyRebuild();
  }

  void KeybindsPage::reloadFromDisk() {
    m_draft.reset();
    m_conflicts.clear();
    m_pendingRemove.clear();
    m_message.clear();
    m_messageIsError = false;
    m_loaded = false;
  }

  void KeybindsPage::save(bool replace) {
    if (!m_draft.has_value()) {
      return;
    }
    const auto& draft = *m_draft;
    const std::string section =
        draft.section.empty() ? i18n::tr("system-settings.keybinds.form.default-section") : draft.section;
    run(replace ? Action::Replace : Action::Save,
        {replace ? "replace" : "save", m_path, m_revision, draft.line, section, draft.keys, draft.command,
         draft.label});
  }

  void KeybindsPage::unbind(const Binding& binding) {
    const std::string name = binding.label.empty() ? binding.command : binding.label;
    run(Action::Replace,
        {"replace", m_path, m_revision, "-1", i18n::tr("system-settings.keybinds.unbound-section"), binding.keys,
         std::string(kUnbindCommand), i18n::tr("system-settings.keybinds.unbound-label", "action", name)});
  }

  void KeybindsPage::buildDaemonNotice(Flex& root, float scale) {
    if (!m_running) {
      root.addChild(makeNotice(i18n::tr("system-settings.keybinds.daemon.not-running"), scale, false));
    } else if (!m_first) {
      root.addChild(makeNotice(i18n::tr("system-settings.keybinds.daemon.order", "path", m_path), scale, true));
    }
  }

  void KeybindsPage::buildForm(Flex& root, float scale) {
    auto& draft = *m_draft;
    auto card = ui::column({
        .align = FlexAlign::Stretch,
        .gap = Style::spaceSm * scale,
        .padding = Style::spaceMd * scale,
        .fillWidth = true,
        .configure = [scale](Flex& section) { section.setCardStyle(scale); },
    });
    const char* titleKey = draft.overrides ? "system-settings.keybinds.form.override-title"
        : draft.line == "-1"               ? "system-settings.keybinds.form.add-title"
                                           : "system-settings.keybinds.form.edit-title";
    card->addChild(makeLabel(
        i18n::tr(titleKey), Style::fontSizeTitle * scale, colorSpecFromRole(ColorRole::OnSurface), FontWeight::Bold
    ));
    const auto textInput = [this, scale](std::string Draft::* member, std::string placeholder) {
      return ui::input({
          .value = (*m_draft).*member,
          .placeholder = std::move(placeholder),
          .fontSize = Style::fontSizeBody * scale,
          .controlHeight = Style::controlHeight * scale,
          .horizontalPadding = Style::spaceSm * scale,
          .width = kFieldWidth * scale,
          .height = Style::controlHeight * scale,
          .onChange = [this, member](const std::string& text) {
            if (m_draft.has_value()) {
              (*m_draft).*member = text;
            }
          },
      });
    };
    auto hotkey = ui::row({.align = FlexAlign::Center, .gap = Style::spaceSm * scale});
    hotkey->addChild(textInput(&Draft::keys, "super + Return"));
    hotkey->addChild(makeActionButton(
        i18n::tr("system-settings.keybinds.form.record"), ButtonVariant::Outline, !m_busy, scale, [this] {
          DeferredCall::callLater([this] {
            run(Action::Capture, {"capture", i18n::tr("system-settings.keybinds.form.record-window")});
          });
        }
    ));
    addSettingRow(
        *card,
        RowSpec{
            .title = i18n::tr("system-settings.keybinds.form.keys.label"),
            .subtitle = i18n::tr("system-settings.keybinds.form.keys.description"),
        },
        std::move(hotkey), scale, {}, m_callbacks
    );
    addSettingRow(
        *card,
        RowSpec{
            .title = i18n::tr("system-settings.keybinds.form.command.label"),
            .subtitle = i18n::tr("system-settings.keybinds.form.command.description"),
        },
        textInput(&Draft::command, "kitty"), scale, {}, m_callbacks
    );
    addSettingRow(
        *card,
        RowSpec{
            .title = i18n::tr("system-settings.keybinds.form.label.label"),
            .subtitle = i18n::tr("system-settings.keybinds.form.label.description"),
        },
        textInput(&Draft::label, i18n::tr("system-settings.keybinds.form.label.placeholder")), scale, {}, m_callbacks
    );
    addSettingRow(
        *card,
        RowSpec{
            .title = i18n::tr("system-settings.keybinds.form.section.label"),
            .subtitle = i18n::tr("system-settings.keybinds.form.section.description"),
        },
        textInput(&Draft::section, i18n::tr("system-settings.keybinds.form.default-section")), scale, {}, m_callbacks
    );

    if (!m_conflicts.empty()) {
      std::string text = i18n::tr("system-settings.keybinds.conflict.title");
      for (const auto& conflict : m_conflicts) {
        text += "\n• " + conflict;
      }
      card->addChild(makeNotice(text, scale, true));
    }
    const bool conflicted = !m_conflicts.empty();
    auto buttons = ui::row({.align = FlexAlign::Center, .justify = FlexJustify::End, .gap = Style::spaceSm * scale});
    buttons->addChild(makeActionButton(i18n::tr("common.actions.cancel"), ButtonVariant::Ghost, true, scale, [this] {
      DeferredCall::callLater([this] {
        // Cancel first dismisses a conflict prompt, then closes the form.
        if (!m_conflicts.empty()) {
          m_conflicts.clear();
        } else {
          m_draft.reset();
        }
        notifyRebuild();
      });
    }));
    buttons->addChild(makeActionButton(
        i18n::tr(conflicted ? "system-settings.keybinds.conflict.replace" : "system-settings.keybinds.form.save"),
        conflicted ? ButtonVariant::Destructive : ButtonVariant::Primary, !m_busy, scale, [this, conflicted] {
          DeferredCall::callLater([this, conflicted] {
            // An override shadows the user's binding on purpose, so it skips the conflict prompt.
            save(conflicted || (m_draft.has_value() && m_draft->overrides));
          });
        }
    ));
    card->addChild(std::move(buttons));
    root.addChild(std::move(card));
  }

  void KeybindsPage::buildList(Flex& body, const PageFilter& filter, float scale) {
    for (const auto& binding : m_bindings) {
      const bool unbound = binding.source == "noc-x" && binding.command == kUnbindCommand;
      std::string titleText = binding.label.empty() ? binding.command : binding.label;
      std::string subtitle = i18n::tr(
          binding.source == "user" ? "system-settings.keybinds.source.user" : "system-settings.keybinds.source.noc-x",
          "keys", binding.keys
      );
      if (filter.showOverriddenOnly && binding.source != "noc-x") {
        continue;
      }
      if (!matchesQuery(filter.searchQuery, {titleText, binding.keys, binding.command, binding.section})) {
        continue;
      }
      auto actions = ui::row({.align = FlexAlign::Center, .gap = Style::spaceXs * scale});
      if (binding.source == "user") {
        actions->addChild(makeActionButton(
            i18n::tr("system-settings.keybinds.list.override"), ButtonVariant::Ghost, !m_busy, scale,
            [this, copy = binding] {
              DeferredCall::callLater([this, copy] {
                m_draft = Draft{
                    .line = "-1",
                    .section = copy.section,
                    .keys = copy.keys,
                    .command = copy.command,
                    .label = copy.label,
                    .overrides = true,
                };
                m_conflicts.clear();
                notifyRebuild();
              });
            }
        ));
        actions->addChild(makeActionButton(
            i18n::tr("system-settings.keybinds.list.unbind"), ButtonVariant::Ghost, !m_busy && !binding.shadowed, scale,
            [this, copy = binding] { DeferredCall::callLater([this, copy] { unbind(copy); }); }
        ));
      } else {
        actions->addChild(makeActionButton(
            i18n::tr("system-settings.keybinds.list.edit"), ButtonVariant::Ghost, !m_busy, scale,
            [this, copy = binding] {
              DeferredCall::callLater([this, copy] {
                m_draft = Draft{
                    .line = copy.line,
                    .section = copy.section,
                    .keys = copy.keys,
                    .command = copy.command,
                    .label = copy.label,
                    .overrides = false,
                };
                m_conflicts.clear();
                notifyRebuild();
              });
            }
        ));
        const bool armed = m_pendingRemove == binding.line;
        actions->addChild(makeActionButton(
            i18n::tr(armed ? "system-settings.keybinds.list.confirm-remove" : "system-settings.keybinds.list.remove"),
            armed ? ButtonVariant::Destructive : ButtonVariant::Ghost, !m_busy, scale,
            [this, armed, line = binding.line] {
              DeferredCall::callLater([this, armed, line] {
                if (!armed) {
                  m_pendingRemove = line;
                  notifyRebuild();
                  return;
                }
                run(Action::Remove, {"remove", m_path, m_revision, line});
              });
            }
        ));
      }
      addSettingRow(
          body,
          RowSpec{
              .title = unbound ? i18n::tr("system-settings.keybinds.list.unbound", "keys", binding.keys)
                               : std::move(titleText),
              .subtitle = std::move(subtitle),
              .shadowed = binding.shadowed,
          },
          std::move(actions), scale, {}, m_callbacks
      );
    }
    if (filter.searchQuery.empty()) {
      body.addChild(makeActionButton(
          i18n::tr("system-settings.keybinds.list.add"), ButtonVariant::Primary, !m_busy, scale, [this] {
            DeferredCall::callLater([this] {
              m_draft = Draft{};
              m_conflicts.clear();
              notifyRebuild();
            });
          }
      ));
    }
  }

  std::unique_ptr<Node> KeybindsPage::build(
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
      m_expandedGroups.insert("shortcuts");
    }
    SectionBuilder sections(*root, m_expandedGroups, scale, !searching, callbacks.jumpRow);

    if (!m_loaded && !m_busy) {
      DeferredCall::callLater([this] {
        if (!m_loaded && !m_busy) {
          run(Action::List, {"list"});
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
      buildDaemonNotice(*root, scale);
    }
    if (m_draft.has_value() && !searching) {
      buildForm(*root, scale);
      return root;
    }
    auto staging = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceSm * scale});
    buildList(*staging, filter, scale);
    if (searching && staging->children().empty()) {
      return nullptr;
    }
    auto* body = sections.begin(i18n::tr("system-settings.keybinds.sections.shortcuts"), "shortcuts");
    body->addChild(std::move(staging));
    return root;
  }

} // namespace system_settings

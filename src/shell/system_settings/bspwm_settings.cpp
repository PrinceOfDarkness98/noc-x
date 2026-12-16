#include "shell/system_settings/bspwm_settings.h"

#include "core/deferred_call.h"
#include "i18n/i18n.h"
#include "render/scene/node.h"
#include "shell/display/clipboard_service.h"
#include "shell/system_settings/system_settings_helper.h"
#include "ui/builders.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <optional>
#include <ranges>
#include <utility>

namespace system_settings {

  namespace {

    std::string joinLines(const std::vector<std::string>& lines) {
      std::string joined;
      for (const auto& line : lines) {
        joined += line;
        joined += '\n';
      }
      return joined;
    }

  } // namespace

  std::vector<std::string> splitChoices(std::string_view choices) {
    std::vector<std::string> values;
    for (const auto part : std::views::split(choices, ' ')) {
      values.emplace_back(part.begin(), part.end());
    }
    return values;
  }

  BspwmSettings::BspwmSettings(ClipboardService* clipboard, LabelFor labelFor)
      : BspwmSettings(clipboard, std::move(labelFor), {"settings"}, {}) {}

  BspwmSettings::BspwmSettings(
      ClipboardService* clipboard, LabelFor labelFor, std::vector<std::string> readArgs, ExtraState extra
  )
      : m_clipboard(clipboard), m_labelFor(std::move(labelFor)), m_readArgs(std::move(readArgs)),
        m_extra(std::move(extra)) {}

  BspwmSettings::~BspwmSettings() { *m_alive = false; }

  void BspwmSettings::notifyRebuild() const {
    if (m_callbacks.requestRebuild) {
      m_callbacks.requestRebuild();
    }
  }

  void BspwmSettings::run(std::vector<std::string> args, std::function<void()> onSuccess) {
    start(std::move(args), std::move(onSuccess), false);
  }

  void BspwmSettings::refresh() {
    if (m_loaded && !m_busy) {
      start(m_readArgs, {}, true);
    }
  }

  void BspwmSettings::start(std::vector<std::string> args, std::function<void()> onSuccess, bool keepStaged) {
    // One operation at a time, so results arrive in the order they were started.
    if (m_busy) {
      return;
    }
    m_busy = true;
    m_restartArmed = false;
    (void)runHelper(
        kBspwmHelper, std::move(args), m_alive,
        [this, onSuccess = std::move(onSuccess), keepStaged](const HelperResult& result) {
          onResult(result.data, result.error, onSuccess, keepStaged);
        }
    );
  }

  void BspwmSettings::onResult(
      const nlohmann::json& data, const std::string& error, const std::function<void()>& onSuccess, bool keepStaged
  ) {
    m_busy = false;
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
      if (valid && reader.ok() && m_extra) {
        valid = m_extra(data);
      }
      if (!valid || !reader.ok()) {
        m_message = i18n::tr("system-settings.errors.helper-format");
        m_messageIsError = true;
        m_loaded = true;
        notifyRebuild();
        return;
      }
      m_settings = std::move(parsed);
      if (keepStaged) {
        // Same rule as stage(): an edit that matches the new baseline is no longer pending.
        std::erase_if(m_staged, [this](const auto& entry) {
          const auto* setting = find(entry.first);
          return setting != nullptr && (owned(entry.first) ? setting->value : setting->live) == entry.second;
        });
      } else {
        m_staged.clear();
      }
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
    if (onSuccess) {
      onSuccess();
    }
    notifyRebuild();
  }

  const BspwmSettings::Setting* BspwmSettings::find(std::string_view key) const {
    const auto it = m_settings.find(key);
    return it == m_settings.end() ? nullptr : &it->second;
  }

  std::string BspwmSettings::owner(std::string_view key) const {
    const auto* setting = find(key);
    return setting != nullptr ? setting->owner : std::string{};
  }

  bool BspwmSettings::owned(std::string_view key) const {
    const auto* setting = find(key);
    return setting != nullptr && (setting->owner == "noc-x" || setting->owner == "shadowed");
  }

  void BspwmSettings::stage(const std::map<std::string, nlohmann::json, std::less<>>& changes) {
    for (const auto& [key, value] : changes) {
      const auto* setting = find(key);
      const bool unchanged = setting != nullptr && (owned(key) ? setting->value : setting->live) == value;
      if (unchanged) {
        m_staged.erase(key);
      } else {
        m_staged[key] = value;
      }
    }
    m_message.clear();
    m_messageIsError = false;
    notifyRebuild();
  }

  void BspwmSettings::stage(std::string_view key, nlohmann::json value) {
    std::map<std::string, nlohmann::json, std::less<>> changes;
    changes.emplace(std::string(key), std::move(value));
    stage(changes);
  }

  nlohmann::json BspwmSettings::shown(std::string_view key) const {
    if (const auto staged = m_staged.find(key); staged != m_staged.end()) {
      return staged->second;
    }
    const auto* setting = find(key);
    if (setting == nullptr) {
      return nullptr;
    }
    return owned(key) ? setting->value : setting->live;
  }

  void BspwmSettings::setError(std::string message) {
    m_message = std::move(message);
    m_messageIsError = true;
    notifyRebuild();
  }

  nlohmann::json BspwmSettings::stagedJson() const {
    nlohmann::json changes = nlohmann::json::object();
    for (const auto& [key, value] : m_staged) {
      changes[key] = value;
    }
    return changes;
  }

  void BspwmSettings::applyAll() {
    if (!hasPending() || m_busy) {
      return;
    }
    run({"settings-apply", stagedJson().dump()});
  }

  void BspwmSettings::resetKeys(const std::vector<std::string>& keys) {
    bool erased = false;
    for (const auto& key : keys) {
      erased = m_staged.erase(key) > 0 || erased;
    }
    if (erased) {
      notifyRebuild();
      return;
    }
    std::vector<std::string> args = {"settings-reset"};
    for (const auto& key : keys) {
      if (owned(key)) {
        args.push_back(key);
      }
    }
    if (args.size() > 1) {
      run(std::move(args));
    }
  }

  void BspwmSettings::resetAll(const std::vector<std::string>& keys) {
    m_staged.clear();
    std::vector<std::string> args = {"settings-reset"};
    for (const auto& key : keys) {
      if (owned(key)) {
        args.push_back(key);
      }
    }
    if (args.size() > 1) {
      run(std::move(args));
    }
  }

  void BspwmSettings::reloadFromDisk() {
    m_staged.clear();
    m_message.clear();
    m_messageIsError = false;
    m_restartArmed = false;
    m_loaded = false;
  }

  bool BspwmSettings::buildStatus(Flex& root, float scale, bool searching) {
    if (!m_loaded && !m_busy) {
      DeferredCall::callLater([this] {
        if (!m_loaded && !m_busy) {
          run(m_readArgs);
          notifyRebuild();
        }
      });
    }
    if (!searching) {
      if (!m_message.empty()) {
        root.addChild(makeNotice(m_message, scale, m_messageIsError));
      }
      if (m_loaded) {
        buildInstallNotice(root, scale);
        buildRestartNotice(root, scale);
      }
    }
    if (!m_loaded && !searching && m_busy) {
      root.addChild(makeNotice(i18n::tr("system-settings.bspwm.status.reading"), scale, false));
    }
    return m_loaded;
  }

  RowSpec BspwmSettings::rowSpec(
      std::string title, std::string subtitle, bool advanced, const std::vector<std::string>& keys, std::string keyPath
  ) const {
    const bool shadowed = std::ranges::any_of(keys, [this](const auto& key) { return owner(key) == "shadowed"; });
    const bool user = std::ranges::any_of(keys, [this](const auto& key) { return owner(key) == "user"; });
    if (shadowed) {
      subtitle += " " + i18n::tr("system-settings.bspwm.owner.shadowed");
    } else if (user) {
      subtitle += " " + i18n::tr("system-settings.bspwm.owner.user");
    }
    return RowSpec{
        .title = std::move(title),
        .subtitle = std::move(subtitle),
        .advanced = advanced,
        .overridden = std::ranges::any_of(keys, [this](const auto& key) { return modified(key); }),
        .keyPath = std::move(keyPath),
        .shadowed = shadowed,
    };
  }

  std::unique_ptr<Node> BspwmSettings::buildToggle(std::string_view key, float scale, bool enabled) {
    const auto value = shown(key);
    return makeToggle(
        value.is_boolean() && value.get<bool>(), scale,
        [this, name = std::string(key)](bool checked) { stage(name, checked); }, enabled && !m_busy && !value.is_null()
    );
  }

  std::unique_ptr<Node> BspwmSettings::buildChoice(
      std::string_view key, std::vector<std::string> choices, std::string_view valuePrefix, float scale, bool enabled
  ) {
    const auto value = shown(key);
    std::vector<std::string> labels;
    labels.reserve(choices.size());
    std::optional<std::size_t> selected;
    for (std::size_t i = 0; i < choices.size(); ++i) {
      labels.push_back(i18n::tr(std::string(valuePrefix) + choices[i]));
      if (value.is_string() && value.get<std::string>() == choices[i]) {
        selected = i;
      }
    }
    return makeSelect(
        std::move(labels), selected, scale,
        [this, name = std::string(key), choices](std::size_t index) {
          if (index < choices.size()) {
            stage(name, choices[index]);
          }
        },
        enabled && !m_busy && !value.is_null()
    );
  }

  void BspwmSettings::buildInstallNotice(Flex& root, float scale) {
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
        i18n::tr("system-settings.bspwm.install.copy"), ButtonVariant::Outline, m_clipboard != nullptr, scale,
        [clipboard = m_clipboard, lines] {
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

  void BspwmSettings::buildRestartNotice(Flex& root, float scale) {
    if (m_restartNeeded.empty()) {
      return;
    }
    // Keys shown on one row share a label, so name it once.
    std::vector<std::string> labels;
    std::vector<std::string> notes;
    for (const auto& key : m_restartNeeded) {
      if (auto note = m_restartNoteFor ? m_restartNoteFor(key) : std::string{}; !note.empty()) {
        if (!std::ranges::contains(notes, note)) {
          notes.push_back(std::move(note));
        }
        continue;
      }
      auto label = m_labelFor(key);
      if (!std::ranges::contains(labels, label)) {
        labels.push_back(std::move(label));
      }
    }
    std::string names;
    for (const auto& label : labels) {
      if (!names.empty()) {
        names += ", ";
      }
      names += label;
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
    std::string text =
        names.empty() ? std::string{} : i18n::tr("system-settings.bspwm.restart.notice", "settings", names);
    for (const auto& note : notes) {
      text += (text.empty() ? "" : " ") + note;
    }
    root.addChild(makeNotice(text, scale, false, std::move(action)));
  }

} // namespace system_settings

#include "shell/system_settings/system_settings_config_rows.h"

#include "config/config_service.h"
#include "config/config_types.h"
#include "core/deferred_call.h"
#include "core/log.h"
#include "render/scene/node.h"
#include "shell/settings/settings_content_common.h"
#include "shell/settings/settings_registry.h"
#include "shell/system_settings/system_settings_rows.h"
#include "ui/builders.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "ui/controls/segmented.h"
#include "ui/controls/slider.h"
#include "ui/controls/stepper.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <string>
#include <utility>
#include <variant>

namespace system_settings {

  namespace {

    constexpr Logger kLog("system-settings");

    constexpr std::string_view kConfigKeyPrefix = "config:";

    using Overrides = std::vector<std::pair<std::vector<std::string>, ConfigOverrideValue>>;

    std::string joinPath(const std::vector<std::string>& path) {
      std::string joined;
      for (const auto& part : path) {
        if (!joined.empty()) {
          joined += '.';
        }
        joined += part;
      }
      return joined;
    }

    void commitOverrides(ConfigService* config, Overrides overrides) {
      DeferredCall::callLater([config, overrides = std::move(overrides)] {
        if (config != nullptr && !config->setOverrides(overrides)) {
          kLog.warn("system settings: could not write {} setting(s)", overrides.size());
        }
      });
    }

    void clearOverride(ConfigService* config, std::vector<std::string> path) {
      DeferredCall::callLater([config, path = std::move(path)] {
        if (config != nullptr) {
          (void)config->clearOverride(path);
        }
      });
    }

    // Commits option `index` of `setting` the way the main Settings window's select does.
    void commitSelect(
        ConfigService* config, const settings::SelectSetting& setting, const std::vector<std::string>& path,
        std::size_t index
    ) {
      if (index >= setting.options.size()) {
        return;
      }
      const auto& value = setting.options[index].value;
      if (setting.groupedCommit) {
        commitOverrides(config, setting.groupedCommit(value, path));
        return;
      }
      if (value.empty()
          && (setting.valueType == settings::SelectValueType::Integer
              || (!setting.segmented && setting.clearOnEmpty))) {
        clearOverride(config, path);
        return;
      }
      switch (setting.valueType) {
      case settings::SelectValueType::Integer:
        commitOverrides(config, {{path, ConfigOverrideValue{static_cast<std::int64_t>(std::stoll(value))}}});
        break;
      case settings::SelectValueType::Boolean:
        commitOverrides(config, {{path, ConfigOverrideValue{value == "true"}}});
        break;
      default:
        commitOverrides(config, {{path, ConfigOverrideValue{value}}});
        break;
      }
    }

  } // namespace

  void ConfigRows::track(const settings::SettingEntry& entry) { m_paths.push_back(entry.path); }

  std::unique_ptr<Node> ConfigRows::buildControl(const settings::SettingEntry& entry, float scale) const {
    auto* config = m_config;
    const auto path = entry.path;
    if (const auto* toggle = std::get_if<settings::ToggleSetting>(&entry.control)) {
      return makeToggle(
          toggle->checked, scale,
          [config, path](bool value) { commitOverrides(config, {{path, ConfigOverrideValue{value}}}); }, toggle->enabled
      );
    }
    if (const auto* stepper = std::get_if<settings::StepperSetting>(&entry.control)) {
      return ui::stepper({
          .minValue = stepper->minValue,
          .maxValue = stepper->maxValue,
          .step = stepper->step,
          .value = stepper->value,
          .scale = scale,
          .valueSuffix = stepper->valueSuffix,
          .onValueCommitted = [config, path](int value) {
            commitOverrides(config, {{path, ConfigOverrideValue{static_cast<std::int64_t>(value)}}});
          },
      });
    }
    if (const auto* slider = std::get_if<settings::SliderSetting>(&entry.control)) {
      const auto format = [integer = slider->integerValue, suffix = slider->valueSuffix](double value) {
        return (integer ? std::format("{:.0f}", value) : std::format("{:.2f}", value)) + suffix;
      };
      auto row = ui::row({.align = FlexAlign::Center, .gap = Style::spaceSm * scale});
      Slider* sliderPtr = nullptr;
      Label* valuePtr = nullptr;
      row->addChild(
          ui::slider({
              .out = &sliderPtr,
              .minValue = slider->minValue,
              .maxValue = slider->maxValue,
              .step = slider->step,
              .value = slider->value,
              .trackHeight = Style::sliderTrackHeight * scale,
              .thumbSize = Style::sliderThumbSize * scale,
              .controlHeight = Style::controlHeight * scale,
              .width = Style::sliderDefaultWidth * scale,
          })
      );
      row->addChild(
          ui::label({
              .out = &valuePtr,
              .text = format(slider->value),
              .fontSize = Style::fontSizeCaption * scale,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              .minWidth = 52.0F * scale,
              .textAlign = TextAlign::End,
          })
      );
      sliderPtr->setOnValueChanged([valuePtr, format](double value) { valuePtr->setText(format(value)); });
      sliderPtr->setOnDragEnd([sliderPtr, config, path, integer = slider->integerValue, linked = slider->linkedCommit] {
        const double value = sliderPtr->value();
        Overrides overrides;
        if (integer) {
          overrides.emplace_back(path, static_cast<std::int64_t>(std::lround(value)));
        } else {
          overrides.emplace_back(path, value);
        }
        if (linked) {
          auto extra = linked(value);
          overrides.insert(
              overrides.end(), std::make_move_iterator(extra.begin()), std::make_move_iterator(extra.end())
          );
        }
        commitOverrides(config, std::move(overrides));
      });
      return row;
    }
    if (const auto* select = std::get_if<settings::SelectSetting>(&entry.control)) {
      const auto selected = settings::optionIndex(select->options, select->selectedValue);
      auto onChanged = [config, path, setting = *select](std::size_t index) {
        commitSelect(config, setting, path, index);
      };
      if (select->segmented) {
        std::vector<ui::SegmentedOption> options;
        options.reserve(select->options.size());
        for (const auto& option : select->options) {
          options.push_back(ui::SegmentedOption{.label = option.label});
        }
        return ui::segmented({
            .options = std::move(options),
            .selectedIndex = selected,
            .scale = scale,
            .onChange = std::move(onChanged),
        });
      }
      std::vector<std::string> labels;
      labels.reserve(select->options.size());
      for (const auto& option : select->options) {
        labels.push_back(option.label);
      }
      return makeSelect(std::move(labels), selected, scale, std::move(onChanged));
    }
    return nullptr;
  }

  void ConfigRows::build(
      Flex& body, const std::vector<const settings::SettingEntry*>& entries, const PageFilter& filter,
      std::string_view armedResetKey, float scale, const PageCallbacks& callbacks
  ) const {
    for (const auto* entry : entries) {
      const bool overridden = m_config != nullptr && m_config->hasOverride(entry->path);
      if ((entry->advanced && !filter.showAdvanced) || (filter.showOverriddenOnly && !overridden)) {
        continue;
      }
      if (!matchesQuery(filter.searchQuery, {entry->title, entry->subtitle, entry->searchText})) {
        continue;
      }
      auto control = buildControl(*entry, scale);
      if (control == nullptr) {
        continue;
      }
      addSettingRow(
          body,
          RowSpec{
              .title = entry->title,
              .subtitle = entry->subtitle,
              .advanced = entry->advanced,
              .overridden = overridden,
              .keyPath = std::string(kConfigKeyPrefix) + joinPath(entry->path),
          },
          std::move(control), scale, armedResetKey, callbacks
      );
    }
  }

  void ConfigRows::appendResettableKeyPaths(std::vector<std::string>& paths) const {
    if (m_config == nullptr) {
      return;
    }
    for (const auto& path : m_paths) {
      if (m_config->hasOverride(path)) {
        paths.push_back(std::string(kConfigKeyPrefix) + joinPath(path));
      }
    }
  }

  bool ConfigRows::resetKeyPath(std::string_view keyPath) const {
    if (!keyPath.starts_with(kConfigKeyPrefix)) {
      return false;
    }
    if (m_config == nullptr) {
      return true;
    }
    const auto joined = keyPath.substr(kConfigKeyPrefix.size());
    for (const auto& path : m_paths) {
      if (joinPath(path) == joined) {
        clearOverride(m_config, path);
        break;
      }
    }
    return true;
  }

  void ConfigRows::resetAll() const {
    if (m_config == nullptr) {
      return;
    }
    std::vector<std::vector<std::string>> overridden;
    for (const auto& path : m_paths) {
      if (m_config->hasOverride(path)) {
        overridden.push_back(path);
      }
    }
    if (!overridden.empty()) {
      DeferredCall::callLater([config = m_config, overridden = std::move(overridden)] {
        bool changed = false;
        (void)config->clearOverrides(overridden, &changed);
      });
    }
  }

} // namespace system_settings

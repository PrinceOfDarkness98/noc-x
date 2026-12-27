#include "shell/system_settings/displays_page.h"

#include "compositors/compositor_platform.h"
#include "config/config_service.h"
#include "config/config_types.h"
#include "core/deferred_call.h"
#include "core/log.h"
#include "i18n/i18n.h"
#include "render/scene/input_area.h"
#include "render/scene/node.h"
#include "scripting/plugin_manager.h"
#include "scripting/plugin_registry.h"
#include "scripting/plugin_source_paths.h"
#include "shell/settings/settings_registry.h"
#include "shell/system_settings/system_settings_rows.h"
#include "system/process.h"
#include "ui/builders.h"
#include "ui/controls/box.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/select.h"
#include "ui/controls/slider.h"
#include "ui/controls/stepper.h"
#include "ui/controls/toggle.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "util/string_utils.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <format>
#include <iterator>
#include <limits>
#include <linux/input-event-codes.h>
#include <nlohmann/json.hpp>
#include <ranges>
#include <system_error>
#include <tuple>
#include <utility>
#include <variant>

namespace system_settings {

  namespace {

    constexpr Logger kLog("system-settings");

    constexpr std::string_view kDisplaysPluginId = "x11/displays";
    constexpr auto kProcessTimeout = std::chrono::milliseconds(20000);
    constexpr float kCanvasWidth = 560.0F;
    constexpr float kCanvasHeight = 240.0F;
    constexpr float kCanvasPadding = 28.0F;
    constexpr float kSnapDistance = 12.0F;
    constexpr float kDragThreshold = 3.0F;
    constexpr float kPositionInputWidth = 104.0F;
    constexpr std::int32_t kMaxPosition = 32767;
    constexpr std::array<std::string_view, 4> kRotations = {"normal", "left", "inverted", "right"};
    constexpr std::array<double, 7> kScales = {0.5, 0.75, 1.0, 1.25, 1.5, 1.75, 2.0};
    constexpr std::array<std::int32_t, 6> kDpiValues = {96, 108, 120, 144, 168, 192};
    constexpr std::string_view kOutputKeyPrefix = "output:";
    constexpr std::string_view kConfigKeyPrefix = "config:";

    std::optional<std::pair<std::int32_t, std::int32_t>> modeSize(std::string_view mode) {
      const auto separator = mode.find('x');
      if (separator == std::string_view::npos) {
        return std::nullopt;
      }
      std::int32_t width = 0;
      std::int32_t height = 0;
      const auto* begin = mode.data();
      const auto widthResult = std::from_chars(begin, begin + separator, width);
      const auto* heightBegin = begin + separator + 1;
      const auto heightResult = std::from_chars(heightBegin, begin + mode.size(), height);
      if (widthResult.ec != std::errc{} || widthResult.ptr != begin + separator || heightResult.ec != std::errc{}) {
        return std::nullopt;
      }
      return std::pair{width, height};
    }

    std::int64_t modeArea(std::string_view mode) {
      const auto size = modeSize(mode);
      return size.has_value() ? static_cast<std::int64_t>(size->first) * size->second : 0;
    }

    bool parseInt(std::string_view text, std::int32_t& out) {
      const auto trimmed = StringUtils::trim(text);
      if (trimmed.empty()) {
        return false;
      }
      const auto* end = trimmed.data() + trimmed.size();
      const auto result = std::from_chars(trimmed.data(), end, out);
      return result.ec == std::errc{} && result.ptr == end;
    }

    std::string formatScale(double scale) { return std::format("{:g}×", scale); }

    std::string rotationLabel(std::string_view rotation) {
      return i18n::tr("system-settings.displays.rotation." + std::string(rotation));
    }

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

    std::vector<RandrOutput> parseOutputs(const nlohmann::json& outputs) {
      std::vector<RandrOutput> parsed;
      if (!outputs.is_array()) {
        return parsed;
      }
      parsed.reserve(outputs.size());
      for (const auto& item : outputs) {
        if (!item.is_object() || !item.contains("name") || !item["name"].is_string()) {
          continue;
        }
        RandrOutput output;
        output.name = item["name"].get<std::string>();
        output.primary = item.value("primary", false);
        output.enabled = item.value("enabled", false);
        output.x = item.value("x", 0);
        output.y = item.value("y", 0);
        output.rotation = item.value("rotation", std::string("normal"));
        output.mode = item.value("mode", std::string{});
        output.rate = item.value("rate", std::string{});
        output.scale = item.value("scale", 1.0);
        if (const auto modes = item.find("modes"); modes != item.end() && modes->is_object()) {
          for (const auto& [mode, rates] : modes->items()) {
            std::vector<std::string> values;
            if (rates.is_array()) {
              for (const auto& rate : rates) {
                if (rate.is_string()) {
                  values.push_back(rate.get<std::string>());
                }
              }
            }
            output.modes.emplace_back(mode, std::move(values));
          }
          std::ranges::stable_sort(output.modes, [](const auto& left, const auto& right) {
            return modeArea(left.first) > modeArea(right.first);
          });
        }
        parsed.push_back(std::move(output));
      }
      return parsed;
    }

    std::string outputsJson(const std::vector<RandrOutput>& outputs) {
      auto array = nlohmann::json::array();
      for (const auto& output : outputs) {
        array.push_back({
            {"name", output.name},
            {"primary", output.primary},
            {"enabled", output.enabled},
            {"x", output.x},
            {"y", output.y},
            {"rotation", output.rotation},
            {"mode", output.mode},
            {"rate", output.rate},
            {"scale", output.scale},
        });
      }
      return array.dump();
    }

    std::string_view actionName(std::uint8_t action) {
      static constexpr std::array<std::string_view, 8> kNames = {"list",           "preview",      "keep",
                                                                 "revert",         "save-profile", "rename-profile",
                                                                 "delete-profile", "set-dpi"};
      return action < kNames.size() ? kNames[action] : std::string_view{};
    }

    void commitOverrides(
        ConfigService* config, std::vector<std::pair<std::vector<std::string>, ConfigOverrideValue>> overrides
    ) {
      DeferredCall::callLater([config, overrides = std::move(overrides)] {
        if (config != nullptr && !config->setOverrides(overrides)) {
          kLog.warn("system settings: could not write {} setting(s)", overrides.size());
        }
      });
    }

    bool isBlankingPath(const std::vector<std::string>& path) {
      static constexpr std::array<std::string_view, 5> kKeys = {
          "manage_screen_blanking", "screen_blank_seconds", "dpms_standby_seconds", "dpms_suspend_seconds",
          "dpms_off_seconds"
      };
      return path.size() == 2 && path[0] == "idle" && std::ranges::contains(kKeys, path[1]);
    }

  } // namespace

  namespace display_layout {

    std::pair<std::int32_t, std::int32_t> outputSize(const RandrOutput& output) {
      const auto size = modeSize(output.mode).value_or(std::pair{1280, 720});
      auto width = static_cast<std::int32_t>(std::lround(size.first * output.scale));
      auto height = static_cast<std::int32_t>(std::lround(size.second * output.scale));
      if (output.rotation == "left" || output.rotation == "right") {
        std::swap(width, height);
      }
      return {std::max(1, width), std::max(1, height)};
    }

    void normalize(std::vector<RandrOutput>& outputs) {
      std::int32_t left = std::numeric_limits<std::int32_t>::max();
      std::int32_t top = std::numeric_limits<std::int32_t>::max();
      for (const auto& output : outputs) {
        if (output.enabled) {
          left = std::min(left, output.x);
          top = std::min(top, output.y);
        }
      }
      for (auto& output : outputs) {
        if (output.enabled) {
          output.x -= left;
          output.y -= top;
        }
      }
    }

    void extend(std::vector<RandrOutput>& outputs) {
      std::int32_t x = 0;
      for (auto& output : outputs) {
        if (output.enabled) {
          output.x = x;
          output.y = 0;
          x += outputSize(output).first;
        }
      }
    }

    void resize(std::vector<RandrOutput>& outputs, std::size_t index, const std::function<void(RandrOutput&)>& change) {
      if (index >= outputs.size()) {
        return;
      }
      auto& target = outputs[index];
      const auto [oldWidth, oldHeight] = outputSize(target);
      change(target);
      const auto [width, height] = outputSize(target);
      for (std::size_t i = 0; i < outputs.size(); ++i) {
        auto& other = outputs[i];
        if (i == index || !other.enabled) {
          continue;
        }
        if (other.x >= target.x + oldWidth) {
          other.x += width - oldWidth;
        }
        if (other.y >= target.y + oldHeight) {
          other.y += height - oldHeight;
        }
      }
      normalize(outputs);
    }

    namespace {
      double align(double value, double start, double length, double otherLength, double tolerance) {
        double best = std::clamp(value, start - length + 1.0, start + otherLength - 1.0);
        for (const double edge : {start, start + otherLength - length, start + (otherLength - length) / 2.0}) {
          if (std::abs(value - edge) <= tolerance) {
            best = edge;
            tolerance = std::abs(value - edge);
          }
        }
        return std::round(best);
      }
    } // namespace

    void move(std::vector<RandrOutput>& outputs, std::size_t index, double targetX, double targetY, double tolerance) {
      if (index >= outputs.size()) {
        return;
      }
      auto& output = outputs[index];
      const auto [width, height] = outputSize(output);
      const double w = width;
      const double h = height;
      double best = std::numeric_limits<double>::infinity();
      double bestX = output.x;
      double bestY = output.y;
      const auto candidate = [&](double cx, double cy) {
        const double distance = std::pow((cx - targetX) / w, 2.0) + std::pow((cy - targetY) / h, 2.0);
        if (distance >= best) {
          return;
        }
        for (std::size_t i = 0; i < outputs.size(); ++i) {
          const auto& other = outputs[i];
          if (i == index || !other.enabled) {
            continue;
          }
          const auto [otherWidth, otherHeight] = outputSize(other);
          if (cx < other.x + otherWidth && other.x < cx + w && cy < other.y + otherHeight && other.y < cy + h) {
            return;
          }
        }
        best = distance;
        bestX = cx;
        bestY = cy;
      };
      for (std::size_t i = 0; i < outputs.size(); ++i) {
        const auto& other = outputs[i];
        if (i == index || !other.enabled) {
          continue;
        }
        const auto [otherWidth, otherHeight] = outputSize(other);
        const double ox = other.x;
        const double oy = other.y;
        const double ow = otherWidth;
        const double oh = otherHeight;
        const double alignedX = align(targetX, ox, w, ow, tolerance);
        const double alignedY = align(targetY, oy, h, oh, tolerance);
        for (const double row : {alignedY, oy, oy + oh - h}) {
          candidate(ox - w, row);
          candidate(ox + ow, row);
        }
        for (const double column : {alignedX, ox, ox + ow - w}) {
          candidate(column, oy - h);
          candidate(column, oy + oh);
        }
      }
      output.x = static_cast<std::int32_t>(std::lround(bestX));
      output.y = static_cast<std::int32_t>(std::lround(bestY));
      normalize(outputs);
    }

  } // namespace display_layout

  DisplaysPage::DisplaysPage(DisplaysPageContext context) : m_context(context) {}

  DisplaysPage::~DisplaysPage() {
    *m_alive = false;
    m_countdown.stop();
  }

  std::string DisplaysPage::title() const { return i18n::tr("system-settings.displays.title"); }

  std::string DisplaysPage::keywords() const {
    return i18n::tr("system-settings.displays.title") + " " + i18n::tr("system-settings.displays.keywords");
  }

  bool DisplaysPage::pluginReady() const {
    if (m_context.config == nullptr) {
      return false;
    }
    const auto& enabled = m_context.config->config().plugins.enabled;
    return std::ranges::contains(enabled, kDisplaysPluginId)
        && scripting::PluginRegistry::instance().findPluginDir(kDisplaysPluginId).has_value();
  }

  void DisplaysPage::notifyRebuild() const {
    if (m_callbacks.requestRebuild) {
      m_callbacks.requestRebuild();
    }
  }

  void DisplaysPage::notifyContentRebuild() const {
    if (m_callbacks.requestContentRebuild) {
      m_callbacks.requestContentRebuild();
    }
  }

  void DisplaysPage::run(Action action, std::string value, std::string extra) {
    if (m_busy) {
      return;
    }
    const auto pluginDir = scripting::PluginRegistry::instance().findPluginDir(kDisplaysPluginId);
    const std::string dataDir = scripting::plugin_paths::pluginDataDir(std::string(kDisplaysPluginId));
    if (!pluginDir.has_value() || dataDir.empty()) {
      m_message = i18n::tr("system-settings.displays.errors.plugin-missing");
      m_messageIsError = true;
      notifyRebuild();
      return;
    }
    std::error_code ec;
    std::filesystem::create_directories(dataDir, ec);
    if (!ec) {
      std::filesystem::permissions(
          dataDir, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace, ec
      );
    }
    if (ec) {
      m_message = ec.message();
      m_messageIsError = true;
      notifyRebuild();
      return;
    }

    std::vector<std::string> args = {
        "python3",
        (*pluginDir / "display.py").string(),
        std::string(actionName(static_cast<std::uint8_t>(action))),
        dataDir,
        std::move(value),
    };
    if (!extra.empty()) {
      args.push_back(std::move(extra));
    }

    m_busy = true;
    m_message = i18n::tr(
        action == Action::Preview ? "system-settings.displays.status.testing"
                                  : "system-settings.displays.status.reading"
    );
    m_messageIsError = false;
    const std::weak_ptr<bool> alive = m_alive;
    const bool started = process::runAsync(
        args,
        process::RunCallbacks{
            .stdOut = nullptr,
            .stdErr = nullptr,
            .onExit =
                [this, alive, action](process::RunResult result) {
                  DeferredCall::callLater([this, alive, action, result = std::move(result)] {
                    if (const auto locked = alive.lock(); locked == nullptr || !*locked) {
                      return;
                    }
                    onResult(action, result.out, result.err, result.timedOut);
                  });
                },
        },
        process::RunOptions{.timeout = kProcessTimeout}
    );
    if (!started) {
      onResult(action, {}, {}, false);
    }
  }

  void
  DisplaysPage::onResult(Action action, const std::string& stdoutText, const std::string& stderrText, bool timedOut) {
    m_busy = false;
    const auto data = nlohmann::json::parse(stdoutText, nullptr, false);
    if (timedOut || data.is_discarded() || !data.is_object() || data.contains("error")) {
      if (action == Action::Preview || action == Action::Keep || action == Action::Revert) {
        m_token.clear();
        stopCountdown();
      }
      if (data.is_object() && data.contains("error") && data["error"].is_string()) {
        m_message = data["error"].get<std::string>();
      } else if (!StringUtils::trim(stderrText).empty()) {
        m_message = std::string(StringUtils::trim(stderrText));
      } else {
        m_message = i18n::tr("system-settings.displays.errors.xrandr");
      }
      m_messageIsError = true;
      // Staged edits are kept so the user can retry after fixing the problem.
      m_loaded = true;
      notifyRebuild();
      return;
    }

    if (data.contains("token") && data["token"].is_string()) {
      m_token = data["token"].get<std::string>();
      const auto seconds = data.value("seconds", 15);
      m_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
      m_message.clear();
      m_messageIsError = false;
      startCountdown();
      notifyRebuild();
      return;
    }

    m_token.clear();
    stopCountdown();
    m_messageIsError = false;
    m_message = action == Action::Keep ? i18n::tr("system-settings.displays.status.saved") : std::string{};
    if (data.contains("outputs")) {
      m_outputs = parseOutputs(data["outputs"]);
      m_staged = m_outputs;
      m_loaded = true;
    }
    if (const auto profiles = data.find("profiles"); profiles != data.end() && profiles->is_array()) {
      m_profiles.clear();
      for (const auto& profile : *profiles) {
        if (profile.is_object()) {
          m_profiles.push_back({
              .key = profile.value("key", std::string{}),
              .name = profile.value("name", std::string{}),
              .current = profile.value("current", false),
          });
        }
      }
    }
    if (const auto dpi = data.find("dpi"); dpi != data.end()) {
      m_dpi = dpi->is_number_integer() ? std::optional<std::int32_t>(dpi->get<std::int32_t>()) : std::nullopt;
    }
    if (m_selected.empty() || stagedOutput(m_selected) == nullptr) {
      const auto preferred = std::ranges::find_if(m_outputs, &RandrOutput::enabled);
      m_selected =
          preferred != m_outputs.end() ? preferred->name : (m_outputs.empty() ? std::string{} : m_outputs.front().name);
    }
    if (m_reloadAfterBusy) {
      m_reloadAfterBusy = false;
      run(Action::List);
    }
    notifyRebuild();
  }

  void DisplaysPage::startCountdown() {
    m_countdown.startRepeating(std::chrono::seconds(1), [this] {
      if (m_token.empty()) {
        stopCountdown();
        return;
      }
      if (secondsRemaining() <= 0) {
        m_token.clear();
        stopCountdown();
        run(Action::List);
        notifyRebuild();
        return;
      }
      notifyContentRebuild();
    });
  }

  void DisplaysPage::stopCountdown() { m_countdown.stop(); }

  std::int64_t DisplaysPage::secondsRemaining() const {
    const auto remaining =
        std::chrono::duration_cast<std::chrono::seconds>(m_deadline - std::chrono::steady_clock::now());
    return std::max<std::int64_t>(0, remaining.count());
  }

  RandrOutput* DisplaysPage::stagedOutput(std::string_view name) {
    const auto it = std::ranges::find(m_staged, name, &RandrOutput::name);
    return it == m_staged.end() ? nullptr : &*it;
  }

  const RandrOutput* DisplaysPage::appliedOutput(std::string_view name) const {
    const auto it = std::ranges::find(m_outputs, name, &RandrOutput::name);
    return it == m_outputs.end() ? nullptr : &*it;
  }

  bool DisplaysPage::outputPending(const RandrOutput& staged) const {
    const auto* applied = appliedOutput(staged.name);
    return applied == nullptr || *applied != staged;
  }

  void DisplaysPage::stageChange(const std::function<void(std::vector<RandrOutput>&, std::size_t)>& change) {
    const auto it = std::ranges::find(m_staged, m_selected, &RandrOutput::name);
    if (it == m_staged.end()) {
      return;
    }
    change(m_staged, static_cast<std::size_t>(it - m_staged.begin()));
    m_message.clear();
    m_messageIsError = false;
    notifyRebuild();
  }

  bool DisplaysPage::hasPending() const { return m_token.empty() && m_loaded && m_staged != m_outputs; }

  void DisplaysPage::applyAll() {
    if (!hasPending() || m_busy) {
      return;
    }
    run(Action::Preview, outputsJson(m_staged));
  }

  std::vector<std::string> DisplaysPage::resettableKeyPaths() const {
    std::vector<std::string> paths;
    for (const auto& output : m_staged) {
      if (outputPending(output)) {
        paths.push_back(std::string(kOutputKeyPrefix) + output.name);
      }
    }
    if (m_context.config != nullptr) {
      for (const auto& path : m_configPaths) {
        if (m_context.config->hasOverride(path)) {
          paths.push_back(std::string(kConfigKeyPrefix) + joinPath(path));
        }
      }
    }
    return paths;
  }

  void DisplaysPage::resetKeyPath(std::string_view keyPath) {
    if (keyPath.starts_with(kOutputKeyPrefix)) {
      const auto name = keyPath.substr(kOutputKeyPrefix.size());
      auto* staged = stagedOutput(name);
      const auto* applied = appliedOutput(name);
      if (staged != nullptr && applied != nullptr) {
        *staged = *applied;
      }
      return;
    }
    if (keyPath.starts_with(kConfigKeyPrefix) && m_context.config != nullptr) {
      const auto joined = keyPath.substr(kConfigKeyPrefix.size());
      for (const auto& path : m_configPaths) {
        if (joinPath(path) == joined) {
          DeferredCall::callLater([config = m_context.config, path] { (void)config->clearOverride(path); });
          return;
        }
      }
    }
  }

  void DisplaysPage::resetAll() {
    m_staged = m_outputs;
    m_message.clear();
    m_messageIsError = false;
    if (m_context.config == nullptr) {
      return;
    }
    std::vector<std::vector<std::string>> overridden;
    for (const auto& path : m_configPaths) {
      if (m_context.config->hasOverride(path)) {
        overridden.push_back(path);
      }
    }
    if (!overridden.empty()) {
      DeferredCall::callLater([config = m_context.config, overridden = std::move(overridden)] {
        bool changed = false;
        (void)config->clearOverrides(overridden, &changed);
      });
    }
  }

  void DisplaysPage::reloadFromDisk() {
    m_renamingProfile.clear();
    m_renameText.clear();
    m_pendingDeleteProfile.clear();
    m_newProfileName.clear();
    // A preview waiting for confirmation keeps running in display.py; keep its state so reopening the
    // window still offers Keep/Revert until the deadline.
    if (!m_token.empty() && secondsRemaining() > 0) {
      return;
    }
    m_token.clear();
    stopCountdown();
    m_staged = m_outputs;
    m_message.clear();
    m_messageIsError = false;
    m_loaded = false;
  }

  void DisplaysPage::onOutputsChanged() {
    if (!m_token.empty()) {
      return;
    }
    if (m_busy) {
      m_reloadAfterBusy = true;
      return;
    }
    m_loaded = false;
    notifyRebuild();
  }

  void DisplaysPage::buildPluginNotice(Flex& root, float scale) {
    // Enabled but not ready means the bundled plugin's files are missing; enabling again cannot help.
    if (m_context.config != nullptr
        && std::ranges::contains(m_context.config->config().plugins.enabled, kDisplaysPluginId)) {
      root.addChild(makeNotice(i18n::tr("system-settings.displays.plugin.not-installed"), scale, true));
      return;
    }
    const bool enabling = m_context.plugins != nullptr && m_context.plugins->isEnabling(kDisplaysPluginId);
    auto button = ui::button({
        .text =
            i18n::tr(enabling ? "system-settings.displays.plugin.enabling" : "system-settings.displays.plugin.enable"),
        .fontSize = Style::fontSizeCaption * scale,
        .enabled = !enabling && m_context.plugins != nullptr,
        .variant = ButtonVariant::Primary,
        .minHeight = Style::controlHeightSm * scale,
        .paddingV = Style::spaceXs * scale,
        .paddingH = Style::spaceMd * scale,
        .radius = Style::scaledRadiusMd(scale),
        .onClick = [plugins = m_context.plugins] {
          DeferredCall::callLater([plugins] {
            if (plugins == nullptr) {
              return;
            }
            if (const auto result = plugins->enable(kDisplaysPluginId); !result.ok) {
              kLog.warn("system settings: could not enable {}: {}", kDisplaysPluginId, result.error);
            }
          });
        },
    });
    root.addChild(makeNotice(i18n::tr("system-settings.displays.plugin.required"), scale, true, std::move(button)));
  }

  void DisplaysPage::buildConfirmation(Flex& root, float scale) {
    auto card = ui::column({
        .align = FlexAlign::Stretch,
        .gap = Style::spaceSm * scale,
        .padding = Style::spaceMd * scale,
        .fillWidth = true,
        .configure = [scale](Flex& section) { section.setCardStyle(scale); },
    });
    card->addChild(makeLabel(
        i18n::tr("system-settings.displays.confirm.title"), Style::fontSizeTitle * scale,
        colorSpecFromRole(ColorRole::OnSurface), FontWeight::Bold
    ));
    card->addChild(makeLabel(
        i18n::tr("system-settings.displays.confirm.countdown", "seconds", secondsRemaining()),
        Style::fontSizeBody * scale, colorSpecFromRole(ColorRole::OnSurfaceVariant)
    ));
    auto buttons = ui::row({.align = FlexAlign::Center, .justify = FlexJustify::End, .gap = Style::spaceSm * scale});
    for (const Action action : {Action::Revert, Action::Keep}) {
      const bool keep = action == Action::Keep;
      buttons->addChild(
          ui::button({
              .text =
                  i18n::tr(keep ? "system-settings.displays.confirm.keep" : "system-settings.displays.confirm.revert"),
              .fontSize = Style::fontSizeCaption * scale,
              .enabled = !m_busy,
              .variant = keep ? ButtonVariant::Primary : ButtonVariant::Outline,
              .minHeight = Style::controlHeightSm * scale,
              .paddingV = Style::spaceXs * scale,
              .paddingH = Style::spaceMd * scale,
              .radius = Style::scaledRadiusMd(scale),
              .onClick = [this, action] { DeferredCall::callLater([this, action] { run(action, m_token); }); },
          })
      );
    }
    card->addChild(std::move(buttons));
    root.addChild(std::move(card));
  }

  std::unique_ptr<Node> DisplaysPage::buildCanvas(float scale) {
    auto canvas = ui::box({
        .fill = colorSpecFromRole(ColorRole::SurfaceContainerLow),
        .border = colorSpecFromRole(ColorRole::OutlineVariant),
        .borderWidth = 1.0F * scale,
        .radius = Style::scaledRadiusMd(scale),
        .width = kCanvasWidth * scale,
        .height = kCanvasHeight * scale,
    });
    canvas->setClipChildren(true);

    std::int32_t right = 1;
    std::int32_t bottom = 1;
    bool anyEnabled = false;
    for (const auto& output : m_staged) {
      if (!output.enabled) {
        continue;
      }
      const auto [width, height] = display_layout::outputSize(output);
      right = std::max(right, output.x + width);
      bottom = std::max(bottom, output.y + height);
      anyEnabled = true;
    }
    if (!anyEnabled) {
      canvas->addChild(
          ui::column(
              {.align = FlexAlign::Center,
               .justify = FlexJustify::Center,
               .width = kCanvasWidth * scale,
               .height = kCanvasHeight * scale},
              makeLabel(
                  i18n::tr("system-settings.displays.canvas.empty"), Style::fontSizeBody * scale,
                  colorSpecFromRole(ColorRole::OnSurfaceVariant)
              )
          )
      );
      return canvas;
    }

    const float availableWidth = std::max(1.0F, (kCanvasWidth - 2.0F * kCanvasPadding) * scale);
    const float availableHeight = std::max(1.0F, (kCanvasHeight - 2.0F * kCanvasPadding) * scale);
    const float canvasScale =
        std::min(availableWidth / static_cast<float>(right), availableHeight / static_cast<float>(bottom));
    const float originX = (kCanvasWidth * scale - static_cast<float>(right) * canvasScale) / 2.0F;
    const float originY = (kCanvasHeight * scale - static_cast<float>(bottom) * canvasScale) / 2.0F;

    for (std::size_t index = 0; index < m_staged.size(); ++index) {
      const auto& output = m_staged[index];
      if (!output.enabled) {
        continue;
      }
      const auto [modelWidth, modelHeight] = display_layout::outputSize(output);
      const float width = std::max(24.0F * scale, static_cast<float>(modelWidth) * canvasScale - 4.0F * scale);
      const float height = std::max(18.0F * scale, static_cast<float>(modelHeight) * canvasScale - 4.0F * scale);
      const float x = originX + static_cast<float>(output.x) * canvasScale + 2.0F * scale;
      const float y = originY + static_cast<float>(output.y) * canvasScale + 2.0F * scale;
      const bool selected = m_selected == output.name;

      auto area = ui::inputArea({
          .acceptedButtons = InputArea::buttonMask(BTN_LEFT),
          .tooltip = output.name,
          .x = x,
          .y = y,
          .width = width,
          .height = height,
          .zIndex = selected ? 11 : 10,
      });
      InputArea* areaPtr = area.get();
      area->addChild(
          ui::box({
              .fill = colorSpecFromRole(selected ? ColorRole::PrimaryContainer : ColorRole::SurfaceContainerHighest),
              .border = colorSpecFromRole(selected ? ColorRole::Primary : ColorRole::OutlineVariant),
              .borderWidth = (selected ? 2.0F : 1.0F) * scale,
              .radius = Style::scaledRadiusSm(scale),
              .width = width,
              .height = height,
          })
      );
      const ColorSpec textColor = colorSpecFromRole(selected ? ColorRole::OnPrimaryContainer : ColorRole::OnSurface);
      auto labels = ui::column({
          .align = FlexAlign::Center,
          .justify = FlexJustify::Center,
          .gap = 1.0F * scale,
          .width = width,
          .height = height,
      });
      labels->addChild(makeLabel(
          output.primary ? output.name + "  ★" : output.name, Style::fontSizeCaption * scale, textColor,
          FontWeight::Bold
      ));
      if (height >= 44.0F * scale) {
        labels->addChild(makeLabel(
            output.scale == 1.0 ? output.mode : output.mode + " · " + formatScale(output.scale),
            Style::fontSizeMini * scale, textColor
        ));
      }
      area->addChild(std::move(labels));

      const std::string name = output.name;
      const auto drag = m_drag;
      area->setOnPress([this, name, index, drag, areaPtr, canvasScale, x, y](const InputArea::PointerData& data) {
        if (data.button != BTN_LEFT) {
          return;
        }
        if (data.pressed) {
          drag->active = true;
          drag->moved = false;
          drag->pressSceneX = data.sceneX;
          drag->pressSceneY = data.sceneY;
          return;
        }
        if (!drag->active) {
          return;
        }
        drag->active = false;
        const float dx = data.sceneX - drag->pressSceneX;
        const float dy = data.sceneY - drag->pressSceneY;
        const bool moved = drag->moved;
        areaPtr->setPosition(x, y);
        DeferredCall::callLater([this, name, index, moved, dx, dy, canvasScale] {
          m_selected = name;
          if (moved && index < m_staged.size() && m_staged[index].name == name) {
            const auto& output = m_staged[index];
            display_layout::move(
                m_staged, index, static_cast<double>(output.x) + static_cast<double>(dx / canvasScale),
                static_cast<double>(output.y) + static_cast<double>(dy / canvasScale),
                static_cast<double>(kSnapDistance / canvasScale)
            );
          }
          notifyRebuild();
        });
      });
      area->setOnMotion([drag, areaPtr, x, y](const InputArea::PointerData& data) {
        if (!drag->active || !areaPtr->pressed()) {
          return;
        }
        const float dx = data.sceneX - drag->pressSceneX;
        const float dy = data.sceneY - drag->pressSceneY;
        if (std::max(std::abs(dx), std::abs(dy)) >= kDragThreshold) {
          drag->moved = true;
        }
        if (drag->moved) {
          areaPtr->setPosition(x + dx, y + dy);
        }
      });
      area->setOnCancel([drag, areaPtr, x, y] {
        drag->active = false;
        areaPtr->setPosition(x, y);
      });
      canvas->addChild(std::move(area));
    }
    return canvas;
  }

  void
  DisplaysPage::buildOutputRows(Flex& body, const PageFilter& filter, std::string_view armedResetKey, float scale) {
    auto* output = stagedOutput(m_selected);
    if (output == nullptr) {
      return;
    }
    const auto* applied = appliedOutput(output->name);
    const bool pending = outputPending(*output);
    const std::string keyPath = std::string(kOutputKeyPrefix) + output->name;
    const auto changed = [applied, output](auto member) {
      return applied == nullptr || applied->*member != output->*member;
    };
    const auto visible = [&](std::string_view title, std::string_view subtitle, bool advanced, bool rowChanged) {
      if (advanced && !filter.showAdvanced) {
        return false;
      }
      if (filter.showOverriddenOnly && !rowChanged) {
        return false;
      }
      return matchesQuery(filter.searchQuery, {title, subtitle, output->name});
    };
    const auto addRow = [&](std::string title, std::string subtitle, bool advanced, bool rowChanged,
                            std::unique_ptr<Node> control) {
      if (!visible(title, subtitle, advanced, rowChanged)) {
        return;
      }
      addSettingRow(
          body,
          RowSpec{
              .title = std::move(title),
              .subtitle = std::move(subtitle),
              .advanced = advanced,
              .overridden = rowChanged && pending,
              .keyPath = keyPath,
          },
          std::move(control), scale, armedResetKey, m_callbacks
      );
    };

    std::vector<std::string> names;
    names.reserve(m_staged.size());
    std::optional<std::size_t> selectedIndex;
    for (std::size_t i = 0; i < m_staged.size(); ++i) {
      names.push_back(m_staged[i].name);
      if (m_staged[i].name == m_selected) {
        selectedIndex = i;
      }
    }
    addRow(
        i18n::tr("system-settings.displays.output.label"), i18n::tr("system-settings.displays.output.description"),
        false, false, makeSelect(names, selectedIndex, scale, [this, names](std::size_t index) {
          if (index < names.size()) {
            m_selected = names[index];
            notifyRebuild();
          }
        })
    );

    addRow(
        i18n::tr("system-settings.displays.enabled.label"), i18n::tr("system-settings.displays.enabled.description"),
        false, changed(&RandrOutput::enabled), makeToggle(output->enabled, scale, [this](bool value) {
          stageChange([value](std::vector<RandrOutput>& outputs, std::size_t index) {
            auto& target = outputs[index];
            target.enabled = value;
            if (value) {
              std::int32_t x = 0;
              for (std::size_t i = 0; i < outputs.size(); ++i) {
                if (i != index && outputs[i].enabled) {
                  x = std::max(x, outputs[i].x + display_layout::outputSize(outputs[i]).first);
                }
              }
              target.x = x;
              target.y = 0;
            } else {
              target.primary = false;
            }
            display_layout::normalize(outputs);
          });
        })
    );
    if (!output->enabled) {
      return;
    }

    std::vector<std::string> modes;
    modes.reserve(output->modes.size());
    std::optional<std::size_t> modeIndex;
    for (std::size_t i = 0; i < output->modes.size(); ++i) {
      modes.push_back(output->modes[i].first);
      if (output->modes[i].first == output->mode) {
        modeIndex = i;
      }
    }
    addRow(
        i18n::tr("system-settings.displays.mode.label"), i18n::tr("system-settings.displays.mode.description"), false,
        changed(&RandrOutput::mode), makeSelect(modes, modeIndex, scale, [this, modes](std::size_t index) {
          if (index >= modes.size()) {
            return;
          }
          stageChange([mode = modes[index]](std::vector<RandrOutput>& outputs, std::size_t target) {
            display_layout::resize(outputs, target, [&mode](RandrOutput& output) {
              output.mode = mode;
              const auto it =
                  std::ranges::find(output.modes, mode, &std::pair<std::string, std::vector<std::string>>::first);
              output.rate = it != output.modes.end() && !it->second.empty() ? it->second.front() : std::string{};
            });
          });
        })
    );

    std::vector<std::string> rates;
    std::optional<std::size_t> rateIndex;
    if (const auto it =
            std::ranges::find(output->modes, output->mode, &std::pair<std::string, std::vector<std::string>>::first);
        it != output->modes.end()) {
      for (std::size_t i = 0; i < it->second.size(); ++i) {
        rates.push_back(it->second[i]);
        if (it->second[i] == output->rate) {
          rateIndex = i;
        }
      }
    }
    std::vector<std::string> rateLabels;
    rateLabels.reserve(rates.size());
    for (const auto& rate : rates) {
      rateLabels.push_back(i18n::tr("system-settings.displays.refresh.value", "rate", rate));
    }
    addRow(
        i18n::tr("system-settings.displays.refresh.label"), i18n::tr("system-settings.displays.refresh.description"),
        false, changed(&RandrOutput::rate), makeSelect(rateLabels, rateIndex, scale, [this, rates](std::size_t index) {
          if (index < rates.size()) {
            stageChange([rate = rates[index]](std::vector<RandrOutput>& outputs, std::size_t target) {
              outputs[target].rate = rate;
            });
          }
        })
    );

    std::vector<std::string> rotationLabels;
    rotationLabels.reserve(kRotations.size());
    std::optional<std::size_t> rotationIndex;
    for (std::size_t i = 0; i < kRotations.size(); ++i) {
      rotationLabels.push_back(rotationLabel(kRotations[i]));
      if (kRotations[i] == output->rotation) {
        rotationIndex = i;
      }
    }
    addRow(
        i18n::tr("system-settings.displays.rotation.label"), i18n::tr("system-settings.displays.rotation.description"),
        false, changed(&RandrOutput::rotation),
        makeSelect(rotationLabels, rotationIndex, scale, [this](std::size_t index) {
          if (index < kRotations.size()) {
            stageChange([rotation =
                             std::string(kRotations[index])](std::vector<RandrOutput>& outputs, std::size_t target) {
              display_layout::resize(outputs, target, [&rotation](RandrOutput& output) { output.rotation = rotation; });
            });
          }
        })
    );

    std::vector<double> scales(kScales.begin(), kScales.end());
    if (!std::ranges::any_of(scales, [output](double value) { return std::abs(value - output->scale) < 0.001; })) {
      scales.push_back(output->scale);
      std::ranges::sort(scales);
    }
    std::vector<std::string> scaleLabels;
    scaleLabels.reserve(scales.size());
    std::optional<std::size_t> scaleIndex;
    for (std::size_t i = 0; i < scales.size(); ++i) {
      scaleLabels.push_back(formatScale(scales[i]));
      if (std::abs(scales[i] - output->scale) < 0.001) {
        scaleIndex = i;
      }
    }
    addRow(
        i18n::tr("system-settings.displays.scale.label"), i18n::tr("system-settings.displays.scale.description"), false,
        changed(&RandrOutput::scale), makeSelect(scaleLabels, scaleIndex, scale, [this, scales](std::size_t index) {
          if (index < scales.size()) {
            stageChange([value = scales[index]](std::vector<RandrOutput>& outputs, std::size_t target) {
              display_layout::resize(outputs, target, [value](RandrOutput& output) { output.scale = value; });
            });
          }
        })
    );

    addRow(
        i18n::tr("system-settings.displays.primary.label"), i18n::tr("system-settings.displays.primary.description"),
        false, changed(&RandrOutput::primary), makeToggle(output->primary, scale, [this](bool value) {
          stageChange([value](std::vector<RandrOutput>& outputs, std::size_t target) {
            for (std::size_t i = 0; i < outputs.size(); ++i) {
              outputs[i].primary = value && i == target;
            }
          });
        })
    );

    auto position = ui::row({.align = FlexAlign::Center, .gap = Style::spaceSm * scale});
    for (const bool horizontal : {true, false}) {
      position->addChild(
          makeLabel(horizontal ? "X" : "Y", Style::fontSizeBody * scale, colorSpecFromRole(ColorRole::OnSurfaceVariant))
      );
      position->addChild(
          ui::input({
              .value = std::to_string(horizontal ? output->x : output->y),
              .fontSize = Style::fontSizeBody * scale,
              .controlHeight = Style::controlHeight * scale,
              .horizontalPadding = Style::spaceSm * scale,
              .width = kPositionInputWidth * scale,
              .height = Style::controlHeight * scale,
              .onSubmit =
                  [this, horizontal](const std::string& text) {
                    std::int32_t value = 0;
                    if (!parseInt(text, value) || value < 0 || value > kMaxPosition) {
                      m_message = i18n::tr("system-settings.displays.errors.position");
                      m_messageIsError = true;
                      notifyRebuild();
                      return;
                    }
                    stageChange([value, horizontal](std::vector<RandrOutput>& outputs, std::size_t target) {
                      (horizontal ? outputs[target].x : outputs[target].y) = value;
                    });
                  },
              .submitOnFocusLoss = true,
          })
      );
    }
    addRow(
        i18n::tr("system-settings.displays.position.label"), i18n::tr("system-settings.displays.position.description"),
        true, changed(&RandrOutput::x) || changed(&RandrOutput::y), std::move(position)
    );
  }

  void DisplaysPage::buildScalingRows(Flex& body, const PageFilter& filter, float scale) {
    const std::string title = i18n::tr("system-settings.displays.dpi.label");
    const std::string subtitle = i18n::tr("system-settings.displays.dpi.description");
    if (filter.showOverriddenOnly || !matchesQuery(filter.searchQuery, {title, subtitle, "dpi xft xrdb"})) {
      return;
    }
    std::vector<std::optional<std::int32_t>> values = {std::nullopt};
    values.insert(values.end(), kDpiValues.begin(), kDpiValues.end());
    if (m_dpi.has_value() && !std::ranges::contains(kDpiValues, *m_dpi)) {
      values.emplace_back(m_dpi);
    }
    std::vector<std::string> labels;
    labels.reserve(values.size());
    std::optional<std::size_t> selected;
    for (std::size_t i = 0; i < values.size(); ++i) {
      labels.push_back(
          values[i].has_value() ? std::to_string(*values[i]) : i18n::tr("system-settings.displays.dpi.unset")
      );
      if (values[i] == m_dpi) {
        selected = i;
      }
    }
    addSettingRow(
        body, RowSpec{.title = title, .subtitle = subtitle},
        makeSelect(
            labels, selected, scale,
            [this, values](std::size_t index) {
              if (index < values.size() && values[index] != m_dpi) {
                const std::string value = values[index].has_value() ? std::to_string(*values[index]) : std::string{};
                DeferredCall::callLater([this, value] { run(Action::SetDpi, value); });
              }
            },
            !m_busy
        ),
        scale, {}, m_callbacks
    );
  }

  void DisplaysPage::buildProfileRows(Flex& body, float scale) {
    const auto smallButton =
        [scale](std::string text, ButtonVariant variant, bool enabled, std::function<void()> onClick) {
          return ui::button({
              .text = std::move(text),
              .fontSize = Style::fontSizeCaption * scale,
              .enabled = enabled,
              .variant = variant,
              .minHeight = Style::controlHeightSm * scale,
              .paddingV = Style::spaceXs * scale,
              .paddingH = Style::spaceSm * scale,
              .radius = Style::scaledRadiusMd(scale),
              .onClick = std::move(onClick),
          });
        };

    if (m_profiles.empty()) {
      body.addChild(makeLabel(
          i18n::tr("system-settings.displays.profiles.empty"), Style::fontSizeCaption * scale,
          colorSpecFromRole(ColorRole::OnSurfaceVariant)
      ));
    }
    for (const auto& profile : m_profiles) {
      auto actions = ui::row({.align = FlexAlign::Center, .gap = Style::spaceSm * scale});
      if (m_renamingProfile == profile.key) {
        actions->addChild(
            ui::input({
                .value = m_renameText,
                .placeholder = i18n::tr("system-settings.displays.profiles.name-placeholder"),
                .fontSize = Style::fontSizeBody * scale,
                .controlHeight = Style::controlHeightSm * scale,
                .horizontalPadding = Style::spaceSm * scale,
                .width = 180.0F * scale,
                .height = Style::controlHeightSm * scale,
                .onChange = [this](const std::string& text) { m_renameText = text; },
            })
        );
        actions->addChild(smallButton(
            i18n::tr("system-settings.displays.profiles.save-name"), ButtonVariant::Primary, !m_busy,
            [this, key = profile.key] {
              DeferredCall::callLater([this, key] {
                const std::string name = m_renameText;
                m_renamingProfile.clear();
                m_renameText.clear();
                run(Action::RenameProfile, key, name);
              });
            }
        ));
        actions->addChild(smallButton(i18n::tr("common.actions.cancel"), ButtonVariant::Ghost, true, [this] {
          m_renamingProfile.clear();
          m_renameText.clear();
          notifyContentRebuild();
        }));
      } else {
        actions->addChild(smallButton(
            i18n::tr("system-settings.displays.profiles.rename"), ButtonVariant::Ghost, !m_busy && m_token.empty(),
            [this, key = profile.key, name = profile.name] {
              m_renamingProfile = key;
              m_renameText = name;
              m_pendingDeleteProfile.clear();
              notifyContentRebuild();
            }
        ));
        const bool armed = m_pendingDeleteProfile == profile.key;
        actions->addChild(smallButton(
            i18n::tr(
                armed ? "system-settings.displays.profiles.confirm-delete" : "system-settings.displays.profiles.delete"
            ),
            armed ? ButtonVariant::Destructive : ButtonVariant::Ghost, !m_busy && m_token.empty(),
            [this, armed, key = profile.key] {
              if (!armed) {
                m_pendingDeleteProfile = key;
                notifyContentRebuild();
                return;
              }
              m_pendingDeleteProfile.clear();
              DeferredCall::callLater([this, key] { run(Action::DeleteProfile, key); });
            }
        ));
      }
      std::string subtitle = profile.key;
      if (profile.current) {
        subtitle = i18n::tr("system-settings.displays.profiles.current", "outputs", profile.key);
      }
      addSettingRow(
          body, RowSpec{.title = profile.name, .subtitle = std::move(subtitle)}, std::move(actions), scale, {},
          m_callbacks
      );
    }

    auto save = ui::row({.align = FlexAlign::Center, .gap = Style::spaceSm * scale});
    save->addChild(
        ui::input({
            .value = m_newProfileName,
            .placeholder = i18n::tr("system-settings.displays.profiles.name-placeholder"),
            .fontSize = Style::fontSizeBody * scale,
            .controlHeight = Style::controlHeightSm * scale,
            .horizontalPadding = Style::spaceSm * scale,
            .width = 180.0F * scale,
            .height = Style::controlHeightSm * scale,
            .onChange = [this](const std::string& text) { m_newProfileName = text; },
        })
    );
    save->addChild(smallButton(
        i18n::tr("system-settings.displays.profiles.save"), ButtonVariant::Primary, !m_busy && m_token.empty(), [this] {
          DeferredCall::callLater([this] {
            const std::string name = m_newProfileName;
            m_newProfileName.clear();
            run(Action::SaveProfile, name);
          });
        }
    ));
    addSettingRow(
        body,
        RowSpec{
            .title = i18n::tr("system-settings.displays.profiles.save-label"),
            .subtitle = i18n::tr("system-settings.displays.profiles.save-description"),
        },
        std::move(save), scale, {}, m_callbacks
    );
  }

  std::unique_ptr<Node> DisplaysPage::buildConfigControl(const settings::SettingEntry& entry, float scale) {
    auto* config = m_context.config;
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
        std::vector<std::pair<std::vector<std::string>, ConfigOverrideValue>> overrides;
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
    return nullptr;
  }

  void DisplaysPage::buildConfigRows(
      Flex& body, const std::vector<const settings::SettingEntry*>& entries, const PageFilter& filter,
      std::string_view armedResetKey, float scale
  ) {
    for (const auto* entry : entries) {
      const bool overridden = m_context.config != nullptr && m_context.config->hasOverride(entry->path);
      if ((entry->advanced && !filter.showAdvanced) || (filter.showOverriddenOnly && !overridden)) {
        continue;
      }
      if (!matchesQuery(filter.searchQuery, {entry->title, entry->subtitle, entry->searchText})) {
        continue;
      }
      auto control = buildConfigControl(*entry, scale);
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
          std::move(control), scale, armedResetKey, m_callbacks
      );
    }
  }

  std::unique_ptr<Node> DisplaysPage::build(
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
      m_expandedGroups.insert("arrangement");
      m_expandedGroups.insert("output");
    }
    SectionBuilder sections(*root, m_expandedGroups, scale, !searching, callbacks.jumpRow);
    const auto rowCount = [&root] { return root->children().size(); };
    const std::size_t headingRows = rowCount();

    const bool ready = pluginReady();
    if (!ready) {
      if (!searching) {
        buildPluginNotice(*root, scale);
      }
    } else {
      if (!m_loaded && !m_busy) {
        DeferredCall::callLater([this] {
          if (!m_loaded && !m_busy) {
            run(Action::List);
            notifyRebuild();
          }
        });
      }
      if (!m_message.empty() && !searching) {
        root->addChild(makeNotice(m_message, scale, m_messageIsError));
      }
      if (!m_token.empty() && !searching) {
        buildConfirmation(*root, scale);
      } else if (m_loaded && !m_staged.empty()) {
        if (!searching && !filter.showOverriddenOnly) {
          auto* arrangement = sections.begin(i18n::tr("system-settings.displays.sections.arrangement"), "arrangement");
          arrangement->addChild(makeLabel(
              i18n::tr("system-settings.displays.canvas.hint"), Style::fontSizeCaption * scale,
              colorSpecFromRole(ColorRole::OnSurfaceVariant)
          ));
          arrangement->addChild(buildCanvas(scale));
          auto buttons = ui::row({.align = FlexAlign::Center, .gap = Style::spaceSm * scale});
          const auto enabledCount = std::ranges::count_if(m_staged, &RandrOutput::enabled);
          buttons->addChild(
              ui::button({
                  .text = i18n::tr("system-settings.displays.canvas.extend"),
                  .fontSize = Style::fontSizeCaption * scale,
                  .enabled = !m_busy && enabledCount > 1,
                  .variant = ButtonVariant::Outline,
                  .minHeight = Style::controlHeightSm * scale,
                  .paddingV = Style::spaceXs * scale,
                  .paddingH = Style::spaceSm * scale,
                  .radius = Style::scaledRadiusMd(scale),
                  .onClick = [this] {
                    DeferredCall::callLater([this] {
                      display_layout::extend(m_staged);
                      notifyRebuild();
                    });
                  },
              })
          );
          buttons->addChild(
              ui::button({
                  .text = i18n::tr("system-settings.displays.canvas.refresh"),
                  .fontSize = Style::fontSizeCaption * scale,
                  .enabled = !m_busy,
                  .variant = ButtonVariant::Ghost,
                  .minHeight = Style::controlHeightSm * scale,
                  .paddingV = Style::spaceXs * scale,
                  .paddingH = Style::spaceSm * scale,
                  .radius = Style::scaledRadiusMd(scale),
                  .onClick = [this] {
                    DeferredCall::callLater([this] {
                      m_staged = m_outputs;
                      run(Action::List);
                      notifyRebuild();
                    });
                  },
              })
          );
          arrangement->addChild(std::move(buttons));
        }

        {
          auto staging = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceSm * scale});
          buildOutputRows(*staging, filter, armedResetKey, scale);
          if (!staging->children().empty()) {
            auto* body = sections.begin(i18n::tr("system-settings.displays.sections.output"), "output");
            body->addChild(std::move(staging));
          }
        }
        {
          auto staging = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceSm * scale});
          buildScalingRows(*staging, filter, scale);
          if (!staging->children().empty()) {
            auto* body = sections.begin(i18n::tr("system-settings.displays.sections.scaling"), "scaling");
            body->addChild(std::move(staging));
          }
        }
        if (!filter.showOverriddenOnly
            && matchesQuery(
                filter.searchQuery,
                {i18n::tr("system-settings.displays.sections.profiles"), "profile profiles hotplug layout"}
            )) {
          auto* body = sections.begin(i18n::tr("system-settings.displays.sections.profiles"), "profiles");
          buildProfileRows(*body, scale);
        }
      } else if (!searching && (!m_messageIsError || m_message.empty())) {
        root->addChild(makeNotice(i18n::tr("system-settings.displays.status.reading"), scale, false));
      }
    }

    // Existing config entries rendered here, bound to the same keys as the main Settings window.
    if (m_context.config != nullptr) {
      const Config& cfg = m_context.config->config();
      settings::RegistryEnvironment env;
      env.gammaControlAvailable = m_context.platform != nullptr && m_context.platform->hasGammaControl();
      const auto registry = settings::buildSettingsRegistry(cfg, nullptr, nullptr, env);
      std::vector<const settings::SettingEntry*> nightLight;
      std::vector<const settings::SettingEntry*> blanking;
      m_configPaths.clear();
      for (const auto& entry : registry) {
        if (entry.visibleWhen && !entry.visibleWhen(cfg)) {
          continue;
        }
        if (entry.section == settings::SettingsSection::Location && entry.group == "night-light") {
          nightLight.push_back(&entry);
        } else if (isBlankingPath(entry.path)) {
          blanking.push_back(&entry);
        } else {
          continue;
        }
        m_configPaths.push_back(entry.path);
      }
      for (const auto& [entries, titleKey, key] : {
               std::tuple{&nightLight, "system-settings.displays.sections.night-light", "night-light"},
               std::tuple{&blanking, "system-settings.displays.sections.blanking", "blanking"},
           }) {
        auto staging = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceSm * scale});
        buildConfigRows(*staging, *entries, filter, armedResetKey, scale);
        if (!staging->children().empty()) {
          auto* body = sections.begin(i18n::tr(titleKey), key);
          body->addChild(std::move(staging));
        }
      }
    }

    if (searching && rowCount() == headingRows) {
      return nullptr;
    }
    return root;
  }

} // namespace system_settings

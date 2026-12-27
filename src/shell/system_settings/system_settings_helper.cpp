#include "shell/system_settings/system_settings_helper.h"

#include "core/deferred_call.h"
#include "core/files/resource_paths.h"
#include "i18n/i18n.h"
#include "system/process.h"
#include "util/string_utils.h"

#include <chrono>
#include <utility>

namespace system_settings {

  namespace {
    constexpr auto kHelperTimeout = std::chrono::milliseconds(20000);

    HelperResult parseResult(const process::RunResult& result) {
      HelperResult parsed;
      parsed.data = nlohmann::json::parse(result.out, nullptr, false);
      if (result.timedOut) {
        parsed.error = i18n::tr("system-settings.errors.helper-timeout");
      } else if (parsed.data.is_object() && parsed.data.contains("error") && parsed.data["error"].is_string()) {
        parsed.error = parsed.data["error"].get<std::string>();
      } else if (parsed.data.is_discarded() || !parsed.data.is_object()) {
        auto stderrText = StringUtils::trim(result.err);
        parsed.error = stderrText.empty() ? i18n::tr("system-settings.errors.helper") : std::move(stderrText);
      }
      return parsed;
    }
  } // namespace

  JsonReader::JsonReader(const nlohmann::json& object) : m_object(&object), m_ok(object.is_object()) {}

  const nlohmann::json* JsonReader::field(std::string_view key, bool required) {
    if (!m_object->is_object()) {
      m_ok = false;
      return nullptr;
    }
    const auto it = m_object->find(key);
    if (it == m_object->end()) {
      m_ok = m_ok && !required;
      return nullptr;
    }
    return &*it;
  }

  std::string JsonReader::string(std::string_view key, bool required) {
    const auto* value = field(key, required);
    if (value == nullptr) {
      return {};
    }
    if (!value->is_string()) {
      m_ok = false;
      return {};
    }
    return value->get<std::string>();
  }

  bool JsonReader::boolean(std::string_view key, bool required) {
    const auto* value = field(key, required);
    if (value == nullptr) {
      return false;
    }
    if (!value->is_boolean()) {
      m_ok = false;
      return false;
    }
    return value->get<bool>();
  }

  std::vector<std::string> JsonReader::strings(std::string_view key, bool required) {
    std::vector<std::string> values;
    const auto* value = field(key, required);
    if (value == nullptr) {
      return values;
    }
    if (!value->is_array()) {
      m_ok = false;
      return values;
    }
    for (const auto& item : *value) {
      if (!item.is_string()) {
        m_ok = false;
        return {};
      }
      values.push_back(item.get<std::string>());
    }
    return values;
  }

  bool runHelper(
      std::string_view script, std::vector<std::string> args, const std::weak_ptr<bool>& alive,
      std::function<void(HelperResult)> done
  ) {
    args.insert(args.begin(), {"python3", paths::assetPath(script).string()});
    const bool started = process::runAsync(
        args,
        process::RunCallbacks{
            .stdOut = nullptr,
            .stdErr = nullptr,
            .onExit =
                [alive, done](process::RunResult result) {
                  DeferredCall::callLater([alive, done, result = std::move(result)] {
                    if (const auto locked = alive.lock(); locked == nullptr || !*locked) {
                      return;
                    }
                    done(parseResult(result));
                  });
                },
        },
        process::RunOptions{.timeout = kHelperTimeout}
    );
    if (!started) {
      DeferredCall::callLater([alive, done = std::move(done)] {
        if (const auto locked = alive.lock(); locked != nullptr && *locked) {
          done(HelperResult{.data = nullptr, .error = i18n::tr("system-settings.errors.helper")});
        }
      });
    }
    return started;
  }

} // namespace system_settings

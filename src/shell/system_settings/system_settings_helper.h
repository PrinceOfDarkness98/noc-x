#pragma once

#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace system_settings {

  struct HelperResult {
    nlohmann::json data;
    // Set when the helper could not start, timed out, printed no JSON object, or reported {"error": ...}.
    std::string error;
  };

  // Runs a bundled plugin helper as `python3 <assets>/<script> args...` and delivers its JSON stdout on the main
  // loop, unless `alive` expired first. Returns false when the process could not start; `done` still runs.
  bool runHelper(
      std::string_view script, std::vector<std::string> args, const std::weak_ptr<bool>& alive,
      std::function<void(HelperResult)> done
  );

  // Type-checked reads from one helper JSON object. A missing required field or a field of another type clears
  // ok(); the reads then return empty values instead of throwing.
  class JsonReader {
  public:
    explicit JsonReader(const nlohmann::json& object);

    [[nodiscard]] bool ok() const noexcept { return m_ok; }
    [[nodiscard]] std::string string(std::string_view key, bool required = true);
    [[nodiscard]] bool boolean(std::string_view key, bool required = true);
    [[nodiscard]] std::vector<std::string> strings(std::string_view key, bool required = true);
    // Any JSON value, or nullptr when missing.
    [[nodiscard]] const nlohmann::json* field(std::string_view key, bool required = true);

  private:
    const nlohmann::json* m_object;
    bool m_ok;
  };

  inline constexpr std::string_view kBspwmHelper = "plugins/bspwm/bspwm_config.py";
  inline constexpr std::string_view kSxhkdHelper = "plugins/sxhkd/key_editor.py";

} // namespace system_settings

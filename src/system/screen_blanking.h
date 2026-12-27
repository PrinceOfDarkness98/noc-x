#pragma once

#include <optional>
#include <string>
#include <vector>

struct Config;
struct IdleConfig;

namespace screen_blanking {

  // `xset` argument vectors that set the X11 screen saver and DPMS timeouts from `idle`, in the
  // order they must run. A zero timeout disables that stage; DPMS is disabled when all three of its
  // timeouts are zero.
  [[nodiscard]] std::vector<std::vector<std::string>> xsetCommands(const IdleConfig& idle);

  // Runs xsetCommands(idle) in order on a worker thread. Failures are logged.
  void apply(const IdleConfig& idle);

  // Applies the [idle] screen saver and DPMS timeouts with xset when the System Settings feature manages them,
  // only at startup and when the effective values change, so other tools' xset state survives unrelated reloads.
  class Manager {
  public:
    void sync(const Config& cfg);

  private:
    // xset commands last run by sync(); empty while Noc-X does not manage blanking.
    std::optional<std::vector<std::vector<std::string>>> m_applied;
  };

} // namespace screen_blanking

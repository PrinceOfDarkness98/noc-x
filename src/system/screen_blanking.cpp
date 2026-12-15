#include "system/screen_blanking.h"

#include "config/config_types.h"
#include "core/log.h"
#include "system/process.h"

#include <chrono>
#include <thread>
#include <utility>

namespace screen_blanking {

  namespace {
    constexpr Logger kLog("screen-blanking");
    constexpr auto kXsetTimeout = std::chrono::milliseconds(3000);
  } // namespace

  std::vector<std::vector<std::string>> xsetCommands(const IdleConfig& idle) {
    const std::string blank = idle.screenBlankSeconds > 0 ? std::to_string(idle.screenBlankSeconds) : "off";
    const bool dpms = idle.dpmsStandbySeconds > 0 || idle.dpmsSuspendSeconds > 0 || idle.dpmsOffSeconds > 0;
    return {
        {"xset", "s", blank},
        {"xset", "dpms", std::to_string(idle.dpmsStandbySeconds), std::to_string(idle.dpmsSuspendSeconds),
         std::to_string(idle.dpmsOffSeconds)},
        {"xset", dpms ? "+dpms" : "-dpms"},
    };
  }

  void apply(const IdleConfig& idle) {
    std::thread([commands = xsetCommands(idle)] {
      for (const auto& args : commands) {
        const auto result = process::runSyncWithTimeout(args, kXsetTimeout);
        if (!result) {
          kLog.warn("xset {} failed: {}", args.size() > 1 ? args[1] : std::string{}, result.err);
          return;
        }
      }
    }).detach();
  }

  void Manager::sync(const IdleConfig& idle) {
    if (!idle.manageScreenBlanking) {
      m_applied.reset();
      return;
    }
    if (!idle.dpmsTimeoutsOrdered()) {
      kLog.error(
          "not applying screen blanking: non-zero dpms_standby_seconds ({}), dpms_suspend_seconds ({}) and "
          "dpms_off_seconds ({}) must satisfy standby <= suspend <= off",
          idle.dpmsStandbySeconds, idle.dpmsSuspendSeconds, idle.dpmsOffSeconds
      );
      m_applied.reset();
      return;
    }
    auto commands = xsetCommands(idle);
    if (m_applied == commands) {
      return;
    }
    m_applied = std::move(commands);
    apply(idle);
  }

} // namespace screen_blanking

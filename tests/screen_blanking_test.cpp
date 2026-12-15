#include "config/config_types.h"
#include "system/screen_blanking.h"
#include "tests/test_check.h"

#include <cstdint>
#include <string>
#include <vector>

namespace {

  using Commands = std::vector<std::vector<std::string>>;

  IdleConfig idleWith(std::int32_t blank, std::int32_t standby, std::int32_t suspend, std::int32_t off) {
    IdleConfig idle;
    idle.manageScreenBlanking = true;
    idle.screenBlankSeconds = blank;
    idle.dpmsStandbySeconds = standby;
    idle.dpmsSuspendSeconds = suspend;
    idle.dpmsOffSeconds = off;
    return idle;
  }

  void zeroScreenBlankIsOff() {
    const auto commands = screen_blanking::xsetCommands(idleWith(0, 600, 600, 600));
    TEST_CHECK(commands.at(0) == std::vector<std::string>{"xset", "s", "off"});
  }

  void allDpmsZeroDisablesDpms() {
    const IdleConfig idle = idleWith(300, 0, 0, 0);
    TEST_CHECK(idle.dpmsTimeoutsOrdered());
    TEST_CHECK(
        screen_blanking::xsetCommands(idle)
        == Commands{{"xset", "s", "300"}, {"xset", "dpms", "0", "0", "0"}, {"xset", "-dpms"}}
    );
  }

  void normalValuesEnableDpms() {
    const IdleConfig idle = idleWith(600, 300, 600, 900);
    TEST_CHECK(idle.dpmsTimeoutsOrdered());
    TEST_CHECK(
        screen_blanking::xsetCommands(idle)
        == Commands{{"xset", "s", "600"}, {"xset", "dpms", "300", "600", "900"}, {"xset", "+dpms"}}
    );
  }

  void outOfOrderIsRejected() {
    TEST_CHECK(!idleWith(600, 900, 300, 600).dpmsTimeoutsOrdered());
    TEST_CHECK(!idleWith(600, 300, 900, 600).dpmsTimeoutsOrdered());
    TEST_CHECK(!idleWith(600, 900, 0, 300).dpmsTimeoutsOrdered());
  }

  void zerosInBetweenAreAllowed() {
    TEST_CHECK(idleWith(600, 300, 0, 900).dpmsTimeoutsOrdered());
    TEST_CHECK(idleWith(600, 0, 600, 600).dpmsTimeoutsOrdered());
    TEST_CHECK(idleWith(600, 900, 0, 0).dpmsTimeoutsOrdered());
  }

} // namespace

int main() {
  zeroScreenBlankIsOff();
  allDpmsZeroDisablesDpms();
  normalValuesEnableDpms();
  outOfOrderIsRejected();
  zerosInBetweenAreAllowed();
  return 0;
}

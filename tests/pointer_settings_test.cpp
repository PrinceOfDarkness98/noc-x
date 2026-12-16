#include "system/pointer_settings.h"
#include "tests/test_check.h"
#include "x11/x11_connection.h"

#include <vector>

namespace {
  // The manager passes this field straight to pointerWrites, so a type mismatch fails here too.
  using Profiles = decltype(x11::LibinputPointer::availableProfiles);
} // namespace

int main() {
  const Profiles threeProfiles{true, true, false};
  const Profiles twoProfiles{true, true};

  // Unmanaged config writes nothing.
  TEST_CHECK(!pointerWrites(PointerConfig{}, threeProfiles).has_value());

  // Speed is clamped to libinput's -1..1.
  {
    const auto fast = pointerWrites({.manage = true, .speed = 3.0F}, threeProfiles);
    TEST_CHECK(fast.has_value() && fast->speed == 1.0F);
    const auto slow = pointerWrites({.manage = true, .speed = -2.0F}, threeProfiles);
    TEST_CHECK(slow.has_value() && slow->speed == -1.0F);
    const auto mid = pointerWrites({.manage = true, .speed = 0.25F}, threeProfiles);
    TEST_CHECK(mid.has_value() && mid->speed == 0.25F);
  }

  // The profile vector matches the device's profile count with only the chosen profile set.
  {
    const auto adaptive =
        pointerWrites({.manage = true, .speed = 0.0F, .acceleration = PointerAcceleration::Adaptive}, threeProfiles);
    TEST_CHECK(adaptive.has_value() && adaptive->profile == std::vector<bool>({true, false, false}));
    const auto flat =
        pointerWrites({.manage = true, .speed = 0.0F, .acceleration = PointerAcceleration::Flat}, twoProfiles);
    TEST_CHECK(flat.has_value() && flat->profile == std::vector<bool>({false, true}));
  }

  // An unavailable profile skips the profile write but keeps the speed write.
  {
    const Profiles adaptiveOnly{true, false, false};
    const auto flat =
        pointerWrites({.manage = true, .speed = 0.5F, .acceleration = PointerAcceleration::Flat}, adaptiveOnly);
    TEST_CHECK(flat.has_value() && flat->speed == 0.5F && flat->profile.empty());
    const auto none = pointerWrites({.manage = true, .speed = 0.5F}, Profiles{});
    TEST_CHECK(none.has_value() && none->profile.empty());
  }

  return 0;
}

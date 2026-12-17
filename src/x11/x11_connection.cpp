#include "x11/x11_connection.h"

#include "core/display_types.h"
#include "core/input/key_modifiers.h"
#include "display/surface.h"
#include "display_connection.h"
#include "system/process.h"

#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/dpms.h>
#include <X11/extensions/shape.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <linux/input-event-codes.h>
#include <memory>
#include <ranges>
#include <span>
#include <stdexcept>
#include <utility>
#include <xcb/screensaver.h>
#include <xkbcommon/xkbcommon.h>

namespace x11 {
  namespace {

    template <typename T> auto owned(T* reply) { return std::unique_ptr<T, decltype(&std::free)>(reply, &std::free); }

    // Xlib's default error handler exits the process. While an ErrorTrap is alive, X errors are
    // recorded instead; the constructor flushes earlier requests first so their errors still reach
    // the previous handler. Traps nest: an inner trap's errors also count as failures of the outer.
    class ErrorTrap {
    public:
      explicit ErrorTrap(Display* display) : m_display(display) {
        XSync(m_display, False);
        m_outerFailed = std::exchange(s_failed, false);
        m_previous = XSetErrorHandler(&ErrorTrap::record);
      }
      ~ErrorTrap() {
        XSync(m_display, False);
        XSetErrorHandler(m_previous);
        s_failed = s_failed || m_outerFailed;
      }
      ErrorTrap(const ErrorTrap&) = delete;
      ErrorTrap& operator=(const ErrorTrap&) = delete;

      bool failed() {
        XSync(m_display, False);
        return s_failed;
      }

    private:
      static int record(Display* /*display*/, XErrorEvent* /*error*/) {
        s_failed = true;
        return 0;
      }

      static inline bool s_failed = false;
      Display* m_display;
      XErrorHandler m_previous = nullptr;
      bool m_outerFailed = false;
    };

    // An XInput2 device property, holding `count` items of `format` bits each.
    struct XiProperty {
      Atom type = None;
      int format = 0;
      unsigned long count = 0;
      std::vector<unsigned char> data;
    };

    std::optional<XiProperty> getXiProperty(Display* display, int device, Atom property) {
      if (property == None) {
        return std::nullopt;
      }
      Atom type = None;
      int format = 0;
      unsigned long count = 0;
      unsigned long remaining = 0;
      unsigned char* raw = nullptr;
      ErrorTrap trap(display);
      const Status status = XIGetProperty(
          display, device, property, 0, 64, False, AnyPropertyType, &type, &format, &count, &remaining, &raw
      );
      const std::unique_ptr<unsigned char, decltype(&XFree)> data(raw, &XFree);
      if (trap.failed() || status != Success || type == None || raw == nullptr) {
        return std::nullopt;
      }
      if (format != 8 && format != 16 && format != 32) {
        return std::nullopt;
      }
      XiProperty result{.type = type, .format = format, .count = count, .data = {}};
      result.data.assign(raw, raw + count * static_cast<unsigned long>(format / 8));
      return result;
    }

    bool changeXiProperty(Display* display, int device, Atom property, XiProperty& value) {
      ErrorTrap trap(display);
      XIChangeProperty(
          display, device, property, value.type, value.format, PropModeReplace, value.data.data(),
          static_cast<int>(value.count)
      );
      return !trap.failed();
    }

    long xiItem(const XiProperty& property, unsigned long index) {
      const auto* item = property.data.data() + index * static_cast<unsigned long>(property.format / 8);
      switch (property.format) {
      case 8:
        return *item;
      case 16: {
        std::int16_t value = 0;
        std::memcpy(&value, item, sizeof(value));
        return value;
      }
      default: {
        std::int32_t value = 0;
        std::memcpy(&value, item, sizeof(value));
        return value;
      }
      }
    }

    void setXiItem(XiProperty& property, unsigned long index, long value) {
      auto* item = property.data.data() + index * static_cast<unsigned long>(property.format / 8);
      switch (property.format) {
      case 8:
        *item = static_cast<unsigned char>(value);
        break;
      case 16: {
        const auto narrow = static_cast<std::int16_t>(value);
        std::memcpy(item, &narrow, sizeof(narrow));
        break;
      }
      default: {
        const auto narrow = static_cast<std::int32_t>(value);
        std::memcpy(item, &narrow, sizeof(narrow));
        break;
      }
      }
    }

    std::uint32_t keyboardModifiers(unsigned int state) {
      return ((state & ShiftMask) ? KeyMod::Shift : 0)
          | ((state & ControlMask) ? KeyMod::Ctrl : 0)
          | ((state & Mod1Mask) ? KeyMod::Alt : 0)
          | ((state & Mod4Mask) ? KeyMod::Super : 0);
    }

    unsigned int cursorGlyph(std::uint32_t shape) {
      switch (shape) {
      case CursorIcon::Text:
        return XC_xterm;
      case CursorIcon::Pointer:
        return XC_hand2;
      case CursorIcon::Grab:
        return XC_hand1;
      case CursorIcon::Grabbing:
        return XC_fleur;
      case CursorIcon::AllScroll:
      case CursorIcon::Move:
        return XC_fleur;
      case CursorIcon::Crosshair:
        return XC_crosshair;
      case CursorIcon::NsResize:
        return XC_sb_v_double_arrow;
      case CursorIcon::EwResize:
        return XC_sb_h_double_arrow;
      case CursorIcon::NeswResize:
        return XC_top_right_corner;
      case CursorIcon::NwseResize:
        return XC_top_left_corner;
      default:
        return XC_left_ptr;
      }
    }

    constexpr std::array<unsigned long, 12> panelStrut(Geometry screen, Geometry panel, Edge edge, int depth) {
      std::array<unsigned long, 12> strut{};
      const bool vertical = edge == Edge::Left || edge == Edge::Right;
      const bool leading = edge == Edge::Left || edge == Edge::Top;
      const long long screenStart = vertical ? screen.x : screen.y;
      const int screenExtent = vertical ? screen.width : screen.height;
      const long long panelStart = vertical ? panel.x : panel.y;
      const int panelExtent = vertical ? panel.width : panel.height;
      const long long alongOrigin = vertical ? screen.y : screen.x;
      const long long alongExtent = vertical ? screen.height : screen.width;
      const long long alongStart = vertical ? panel.y : panel.x;
      const long long start = std::max(0LL, alongStart - alongOrigin);
      const long long end = std::min(alongExtent, alongStart + (vertical ? panel.height : panel.width) - alongOrigin);

      if (depth <= 0
          || screenExtent <= 0
          || panelExtent <= 0
          || start >= end
          || (leading ? panelStart > screenStart : panelStart + panelExtent < screenStart + screenExtent)) {
        return strut;
      }

      const auto side = static_cast<std::size_t>(edge);
      strut[side] = static_cast<unsigned long>(std::min(depth, screenExtent));
      strut[4 + 2 * side] = static_cast<unsigned long>(start);
      strut[5 + 2 * side] = static_cast<unsigned long>(end - 1);
      return strut;
    }

    constexpr Geometry kTestScreen{0, 0, 1920, 1080};
    static_assert(
        panelStrut(kTestScreen, {100, 0, 640, 24}, Edge::Top, 24)
        == std::array<unsigned long, 12>{0, 0, 24, 0, 0, 0, 0, 0, 100, 739, 0, 0}
    );
    static_assert(
        panelStrut(kTestScreen, {1890, -10, 30, 200}, Edge::Right, 30)
        == std::array<unsigned long, 12>{0, 30, 0, 0, 0, 0, 0, 189, 0, 0, 0, 0}
    );
    static_assert(panelStrut(kTestScreen, {0, 200, 100, 24}, Edge::Top, 24) == std::array<unsigned long, 12>{});

  } // namespace

  void dispatchInput(
      const _XEvent& event, const std::function<void(const PointerEvent&)>& input,
      const std::function<void(const KeyboardEvent&)>& keyboard
  ) {
    // A callback may release its grab or destroy its surface while handling the event.
    if (event.type == KeyPress || event.type == KeyRelease) {
      if (const auto callback = keyboard) {
        const auto& key = event.xkey;
        unsigned int consumed = 0;
        KeySym sym = NoSymbol;
        if (XkbLookupKeySym(key.display, static_cast<KeyCode>(key.keycode), key.state, &consumed, &sym)) {
          callback(
              KeyboardEvent{
                  .sym = static_cast<std::uint32_t>(sym),
                  .utf32 = xkb_keysym_to_utf32(static_cast<xkb_keysym_t>(sym)),
                  .key = key.keycode >= 8 ? key.keycode - 8 : 0,
                  .modifiers = keyboardModifiers(key.state),
                  .pressed = event.type == KeyPress,
              }
          );
        }
      }
      return;
    }
    if (!input) {
      return;
    }
    PointerEvent pointer{};
    pointer.serial = static_cast<std::uint32_t>(event.xany.serial);
    switch (event.type) {
    case EnterNotify:
    case LeaveNotify:
      if (event.xcrossing.detail == NotifyInferior) {
        return;
      }
      pointer.type = event.type == EnterNotify ? PointerEvent::Type::Enter : PointerEvent::Type::Leave;
      pointer.sx = event.xcrossing.x;
      pointer.sy = event.xcrossing.y;
      pointer.time = static_cast<std::uint32_t>(event.xcrossing.time);
      break;
    case MotionNotify:
      pointer.type = PointerEvent::Type::Motion;
      pointer.sx = event.xmotion.x;
      pointer.sy = event.xmotion.y;
      pointer.time = static_cast<std::uint32_t>(event.xmotion.time);
      break;
    case ButtonPress:
    case ButtonRelease: {
      const auto button = event.xbutton.button;
      pointer.sx = event.xbutton.x;
      pointer.sy = event.xbutton.y;
      pointer.time = static_cast<std::uint32_t>(event.xbutton.time);
      pointer.pressed = event.type == ButtonPress;
      if (button >= 4 && button <= 7) {
        if (!pointer.pressed) {
          return;
        }
        pointer.type = PointerEvent::Type::Axis;
        pointer.axis = button <= 5 ? PointerAxis::VerticalScroll : PointerAxis::HorizontalScroll;
        pointer.axisSource = AxisSource::Wheel;
        pointer.axisDiscrete = button == 4 || button == 6 ? -1 : 1;
        pointer.axisLines = static_cast<float>(pointer.axisDiscrete);
        pointer.axisValue120 = pointer.axisDiscrete * 120;
      } else {
        pointer.type = PointerEvent::Type::Button;
        if (button == 1) {
          pointer.button = BTN_LEFT;
        } else if (button == 2) {
          pointer.button = BTN_MIDDLE;
        } else if (button == 3) {
          pointer.button = BTN_RIGHT;
        } else if (button == 8) {
          pointer.button = BTN_SIDE;
        } else if (button == 9) {
          pointer.button = BTN_EXTRA;
        } else {
          return;
        }
      }
      break;
    }
    default:
      return;
    }
    const auto callback = input;
    callback(pointer);
  }

  std::uint32_t windowIdFromSelector(std::string_view id) {
    if (!id.starts_with("0x")) {
      return 0;
    }
    id.remove_prefix(2);
    std::uint32_t value = 0;
    const auto result = std::from_chars(id.data(), id.data() + id.size(), value, 16);
    return result.ec == std::errc{} && result.ptr == id.data() + id.size() ? value : 0;
  }

  class Connection::Keyboard final : public KeyboardLayoutBackend {
  public:
    explicit Keyboard(Connection& connection) : m_connection(connection) {
      int opcode, error, major = XkbMajorVersion, minor = XkbMinorVersion;
      auto* display = m_connection.display();
      if (!XkbQueryExtension(display, &opcode, &m_event, &error, &major, &minor)) {
        return;
      }
      const unsigned events = XkbNamesNotifyMask | XkbNewKeyboardNotifyMask;
      XkbSelectEvents(display, XkbUseCoreKbd, events, events);
      XkbSelectEventDetails(display, XkbUseCoreKbd, XkbStateNotify, XkbGroupStateMask, XkbGroupStateMask);
      refresh();
      m_connection.m_keyboard = this;
    }

    ~Keyboard() override { m_connection.m_keyboard = nullptr; }

    bool isAvailable() const noexcept override { return !m_state.names.empty(); }
    std::optional<KeyboardLayoutState> layoutState() const override {
      return isAvailable() ? std::optional(m_state) : std::nullopt;
    }
    std::optional<std::string> currentLayoutName() const override {
      if (m_state.currentIndex < 0 || static_cast<std::size_t>(m_state.currentIndex) >= m_state.names.size()) {
        return std::nullopt;
      }
      return m_state.names[static_cast<std::size_t>(m_state.currentIndex)];
    }
    bool cycleLayout() const override {
      if (m_state.names.size() < 2 || m_state.currentIndex < 0) {
        return false;
      }
      const auto next = static_cast<unsigned>(m_state.currentIndex + 1) % static_cast<unsigned>(m_state.names.size());
      return XkbLockGroup(m_connection.display(), XkbUseCoreKbd, next);
    }
    void setChangeCallback(ChangeCallback callback) override { m_changed = std::move(callback); }

    bool handle(const XEvent& event) {
      if (event.type != m_event) {
        return false;
      }
      const auto& xkb = reinterpret_cast<const XkbEvent&>(event);
      if (xkb.any.xkb_type == XkbStateNotify) {
        m_state.currentIndex = xkb.state.group;
      } else {
        refresh();
      }
      if (m_changed) {
        m_changed();
      }
      return true;
    }

  private:
    void refresh() {
      auto* display = m_connection.display();
      auto* keyboard = XkbGetMap(display, 0, XkbUseCoreKbd);
      if (!keyboard) {
        return;
      }
      m_state = {};
      if (XkbGetControls(display, XkbAllControlsMask, keyboard) == Success
          && XkbGetNames(display, XkbGroupNamesMask, keyboard) == Success
          && keyboard->names
          && keyboard->ctrls) {
        for (int i = 0; i < std::min<int>(keyboard->ctrls->num_groups, XkbNumKbdGroups); ++i) {
          const auto atom = keyboard->names->groups[i];
          const std::unique_ptr<char, decltype(&XFree)> name(atom ? XGetAtomName(display, atom) : nullptr, XFree);
          m_state.names.emplace_back(name ? name.get() : std::to_string(i + 1));
        }
      }
      XkbFreeKeyboard(keyboard, XkbAllComponentsMask, True);
      XkbStateRec state{};
      if (XkbGetState(display, XkbUseCoreKbd, &state) == Success) {
        m_state.currentIndex = state.group;
      }
    }

    Connection& m_connection;
    int m_event = -1;
    KeyboardLayoutState m_state;
    ChangeCallback m_changed;
  };

  std::unique_ptr<KeyboardLayoutBackend> Connection::keyboardBackend() { return std::make_unique<Keyboard>(*this); }

  std::optional<unsigned> Connection::indicators() const {
    unsigned state = 0;
    return XkbGetIndicatorState(m_display, XkbUseCoreKbd, &state) == Success ? std::optional(state) : std::nullopt;
  }

  Connection::~Connection() {
    if (m_xcb != nullptr) {
      xcb_disconnect(m_xcb);
    }
    if (m_display != nullptr) {
      restoreGamma();
      XCloseDisplay(m_display);
    }
  }

  bool Connection::connect() {
    if (m_display != nullptr) {
      return true;
    }
    m_display = XOpenDisplay(nullptr);
    if (m_display == nullptr) {
      return false;
    }

    m_xcb = xcb_connect(nullptr, nullptr);
    if (xcb_connection_has_error(m_xcb)) {
      return false;
    }
    m_screen = DefaultScreen(m_display);
    m_root = RootWindow(m_display, m_screen);
    m_wmCheckAtom = XInternAtom(m_display, "_NET_SUPPORTING_WM_CHECK", False);
    m_clientStackingAtom = static_cast<xcb_atom_t>(XInternAtom(m_display, "_NET_CLIENT_LIST_STACKING", False));
    m_windowStateAtom = static_cast<xcb_atom_t>(XInternAtom(m_display, "_NET_WM_STATE", False));
    m_fullscreenAtom = static_cast<xcb_atom_t>(XInternAtom(m_display, "_NET_WM_STATE_FULLSCREEN", False));
    XSelectInput(m_display, m_root, PropertyChangeMask | StructureNotifyMask);
    int errorBase = 0;
    int major = 0;
    int minor = 0;
    m_hasRandr = XRRQueryExtension(m_display, &m_randrEvent, &errorBase) && XRRQueryVersion(m_display, &major, &minor);
    if (m_hasRandr) {
      m_hasRandrMonitors = major > 1 || (major == 1 && minor >= 5);
      int events = RRScreenChangeNotifyMask;
      if (major > 1 || (major == 1 && minor >= 2)) {
        m_hasRandrGamma = true;
        events |= RRCrtcChangeNotifyMask | RROutputChangeNotifyMask;
      }
      if (major > 1 || (major == 1 && minor >= 5)) {
        events |= RRResourceChangeNotifyMask;
      }
      XRRSelectInput(m_display, m_root, events);
    }
    int eventBase = 0;
    m_hasInputShape = XShapeQueryExtension(m_display, &eventBase, &errorBase)
        && XShapeQueryVersion(m_display, &major, &minor)
        && (major > 1 || (major == 1 && minor >= 1));
    int xiEvent = 0;
    if (XQueryExtension(m_display, "XInputExtension", &m_xiOpcode, &xiEvent, &errorBase)) {
      int xiMajor = 2;
      int xiMinor = 0;
      m_hasXi2 = XIQueryVersion(m_display, &xiMajor, &xiMinor) == Success;
    }
    if (m_hasXi2) {
      std::array<unsigned char, XIMaskLen(XI_LASTEVENT)> mask{};
      XISetMask(mask.data(), XI_HierarchyChanged);
      XIEventMask eventMask{.deviceid = XIAllDevices, .mask_len = static_cast<int>(mask.size()), .mask = mask.data()};
      XISelectEvents(m_display, m_root, &eventMask, 1);
    }
    m_nxBlurAtom = XInternAtom(m_display, "_NX_PICOM_BLUR_REGION", False);
    m_nxBlurSelection = XInternAtom(m_display, ("_NX_PICOM_BLUR_S" + std::to_string(m_screen)).c_str(), False);
    const Atom blur = XInternAtom(m_display, "_KDE_NET_WM_BLUR_BEHIND_REGION", True);
    if (blur != None) {
      Atom type = None;
      int format = 0;
      unsigned long count = 0;
      unsigned long remaining = 0;
      unsigned char* data = nullptr;
      if (XGetWindowProperty(
              m_display, m_root, XInternAtom(m_display, "_NET_SUPPORTED", False), 0, 4096, False, XA_ATOM, &type,
              &format, &count, &remaining, &data
          ) == Success
          && type == XA_ATOM
          && format == 32
          && data) {
        const auto* atoms = reinterpret_cast<const Atom*>(data);
        if (std::find(atoms, atoms + count, blur) != atoms + count) {
          m_blurAtom = blur;
        }
      }
      XFree(data);
    }
    updateOutputs();
    return true;
  }

  std::optional<std::uint32_t> Connection::idleTime() const {
    const auto* ext = xcb_get_extension_data(m_xcb, &xcb_screensaver_id);
    if (!ext || !ext->present) {
      return std::nullopt;
    }
    const auto cookie = xcb_screensaver_query_info(m_xcb, static_cast<xcb_drawable_t>(m_root));
    const std::unique_ptr<xcb_screensaver_query_info_reply_t, decltype(&std::free)> reply(
        xcb_screensaver_query_info_reply(m_xcb, cookie, nullptr), &std::free
    );
    return reply ? std::optional{reply->ms_since_user_input} : std::nullopt;
  }

  void Connection::inhibitIdle(bool enabled) {
    if (idleTime()) {
      xcb_screensaver_suspend(m_xcb, enabled);
      xcb_flush(m_xcb);
    }
  }

  bool Connection::setGamma(double red, double green, double blue) {
    if (!m_hasRandrGamma) {
      return false;
    }
    const std::unique_ptr<XRRScreenResources, decltype(&XRRFreeScreenResources)> resources(
        XRRGetScreenResources(m_display, m_root), XRRFreeScreenResources
    );
    if (!resources) {
      return false;
    }
    bool applied = false;
    for (int i = 0; i < resources->ncrtc; ++i) {
      const auto crtc = resources->crtcs[i];
      const std::unique_ptr<XRRCrtcInfo, decltype(&XRRFreeCrtcInfo)> info(
          XRRGetCrtcInfo(m_display, resources.get(), crtc), XRRFreeCrtcInfo
      );
      if (!info || !info->mode) {
        continue;
      }
      if (!m_savedGamma.contains(crtc)) {
        Gamma original(XRRGetCrtcGamma(m_display, crtc), XRRFreeGamma);
        if (!original || original->size < 2) {
          continue;
        }
        m_savedGamma.emplace(crtc, std::move(original));
      }
      const auto& base = m_savedGamma.at(crtc);
      Gamma ramp(XRRAllocGamma(base->size), XRRFreeGamma);
      if (!ramp || XRRGetCrtcGammaSize(m_display, crtc) != base->size) {
        continue;
      }
      for (int j = 0; j < base->size; ++j) {
        ramp->red[j] = static_cast<unsigned short>(base->red[j] * red);
        ramp->green[j] = static_cast<unsigned short>(base->green[j] * green);
        ramp->blue[j] = static_cast<unsigned short>(base->blue[j] * blue);
      }
      XRRSetCrtcGamma(m_display, crtc, ramp.get());
      applied = true;
    }
    return applied;
  }

  void Connection::restoreGamma() {
    for (const auto& [crtc, ramp] : m_savedGamma) {
      if (XRRGetCrtcGammaSize(m_display, crtc) == ramp->size) {
        XRRSetCrtcGamma(m_display, crtc, ramp.get());
      }
    }
    m_savedGamma.clear();
  }

  bool Connection::setPower(bool on) {
    int eventBase, errorBase;
    CARD16 level;
    BOOL enabled;
    if (!DPMSQueryExtension(m_display, &eventBase, &errorBase)
        || !DPMSCapable(m_display)
        || !DPMSInfo(m_display, &level, &enabled)
        || (!enabled && !DPMSEnable(m_display))) {
      return false;
    }
    return DPMSForceLevel(m_display, on ? DPMSModeOn : DPMSModeOff) != 0;
  }

  Geometry Connection::screenGeometry() const noexcept {
    if (m_display == nullptr) {
      return {};
    }
    return {0, 0, DisplayWidth(m_display, m_screen), DisplayHeight(m_display, m_screen)};
  }

  std::optional<std::pair<int, int>> Connection::pointerPosition() const noexcept {
    if (m_display == nullptr) {
      return std::nullopt;
    }
    WindowId root, child;
    int x, y, windowX, windowY;
    unsigned int state;
    if (XQueryPointer(m_display, m_root, &root, &child, &x, &y, &windowX, &windowY, &state) == False) {
      return std::nullopt;
    }
    return std::pair{x, y};
  }

  void Connection::setOutputsChangedCallback(std::function<void()> callback) { m_outputsChanged = std::move(callback); }

  void Connection::setInputDevicesChangedCallback(std::function<void()> callback) {
    m_inputDevicesChanged = std::move(callback);
  }

  std::vector<LibinputPointer> Connection::libinputPointers() const {
    std::vector<LibinputPointer> pointers;
    if (m_display == nullptr || !m_hasXi2) {
      return pointers;
    }
    ErrorTrap trap(m_display);
    // Atoms that do not exist yet mean no libinput device has registered the property.
    const Atom speedAtom = XInternAtom(m_display, "libinput Accel Speed", True);
    if (speedAtom == None) {
      return pointers;
    }
    const Atom availableAtom = XInternAtom(m_display, "libinput Accel Profiles Available", True);
    int count = 0;
    const std::unique_ptr<XIDeviceInfo, decltype(&XIFreeDeviceInfo)> devices(
        XIQueryDevice(m_display, XIAllDevices, &count), &XIFreeDeviceInfo
    );
    if (trap.failed()) {
      return pointers;
    }
    for (int i = 0; devices != nullptr && i < count; ++i) {
      const auto& info = devices.get()[i];
      if (info.use != XISlavePointer || !info.enabled || !getXiProperty(m_display, info.deviceid, speedAtom)) {
        continue;
      }
      LibinputPointer pointer{
          .id = info.deviceid, .name = info.name != nullptr ? info.name : "", .availableProfiles = {}
      };
      if (const auto available = getXiProperty(m_display, info.deviceid, availableAtom);
          available && available->type == XA_INTEGER) {
        for (unsigned long j = 0; j < available->count; ++j) {
          pointer.availableProfiles.push_back(xiItem(*available, j) != 0);
        }
      }
      pointers.push_back(std::move(pointer));
    }
    return pointers;
  }

  bool Connection::setLibinputSpeed(int device, float speed) const {
    static_assert(sizeof(float) == 4);
    if (m_display == nullptr || !m_hasXi2) {
      return false;
    }
    ErrorTrap trap(m_display);
    const Atom speedAtom = XInternAtom(m_display, "libinput Accel Speed", True);
    const Atom floatAtom = XInternAtom(m_display, "FLOAT", True);
    auto property = getXiProperty(m_display, device, speedAtom);
    if (!property
        || floatAtom == None
        || property->type != floatAtom
        || property->format != 32
        || property->count < 1) {
      return false;
    }
    std::memcpy(property->data.data(), &speed, sizeof(speed));
    return changeXiProperty(m_display, device, speedAtom, *property) && !trap.failed();
  }

  bool Connection::setLibinputProfile(int device, const std::vector<bool>& profile) const {
    if (m_display == nullptr || !m_hasXi2) {
      return false;
    }
    ErrorTrap trap(m_display);
    const Atom enabledAtom = XInternAtom(m_display, "libinput Accel Profile Enabled", True);
    auto property = getXiProperty(m_display, device, enabledAtom);
    if (!property || property->type != XA_INTEGER || property->count != profile.size()) {
      return false;
    }
    for (std::size_t i = 0; i < profile.size(); ++i) {
      setXiItem(*property, i, profile[i] ? 1 : 0);
    }
    return changeXiProperty(m_display, device, enabledAtom, *property) && !trap.failed();
  }

  void Connection::updateOutputs() {
    std::vector<Output> outputs;
    if (m_hasRandrMonitors) {
      int count = 0;
      const std::unique_ptr<XRRMonitorInfo, decltype(&XRRFreeMonitors)> monitors(
          XRRGetMonitors(m_display, m_root, True, &count), &XRRFreeMonitors
      );
      for (int i = 0; monitors != nullptr && i < count; ++i) {
        const auto& monitor = monitors.get()[i];
        if (monitor.width <= 0 || monitor.height <= 0) {
          continue;
        }
        const std::unique_ptr<char, decltype(&XFree)> name(XGetAtomName(m_display, monitor.name), &XFree);
        if (name != nullptr) {
          outputs.push_back(
              {monitor.name,
               name.get(),
               {monitor.x, monitor.y, monitor.width, monitor.height},
               monitor.primary != False}
          );
        }
      }
    }
    if (outputs.empty()) {
      outputs.push_back({m_root, "default", screenGeometry(), true});
    }
    if (m_outputs != outputs) {
      m_outputs = std::move(outputs);
      if (m_outputsChanged) {
        m_outputsChanged();
      }
    }
  }

  std::vector<unsigned long> Connection::argbVisuals() const {
    XVisualInfo requested{};
    requested.screen = m_screen;
    requested.depth = 32;
    requested.c_class = TrueColor;
    int count = 0;
    const std::unique_ptr<XVisualInfo, decltype(&XFree)> visuals(
        XGetVisualInfo(m_display, VisualScreenMask | VisualDepthMask | VisualClassMask, &requested, &count), XFree
    );
    std::vector<unsigned long> ids;
    for (int i = 0; visuals && i < count; ++i) {
      const auto& visual = visuals.get()[i];
      if ((visual.red_mask | visual.green_mask | visual.blue_mask) == 0xffffffUL) {
        ids.push_back(visual.visualid);
      }
    }
    return ids;
  }

  WindowId Connection::createWindow(
      unsigned long visualId, Geometry geometry, WindowRole role, const std::string& title, EventHandler handler
  ) {
    if (m_display == nullptr || geometry.width <= 0 || geometry.height <= 0) {
      throw std::runtime_error("X11 window requires a connected display and positive dimensions");
    }
    XVisualInfo requested{};
    requested.visualid = visualId;
    requested.screen = m_screen;
    int count = 0;
    const std::unique_ptr<XVisualInfo, decltype(&XFree)> visual(
        XGetVisualInfo(m_display, VisualIDMask | VisualScreenMask, &requested, &count), &XFree
    );
    if (visual == nullptr) {
      throw std::runtime_error("X11 visual does not match the EGL configuration");
    }

    XSetWindowAttributes attrs{};
    attrs.colormap = XCreateColormap(m_display, m_root, visual->visual, AllocNone);
    attrs.event_mask = ExposureMask
        | StructureNotifyMask
        | FocusChangeMask
        | EnterWindowMask
        | LeaveWindowMask
        | PointerMotionMask
        | ButtonPressMask
        | ButtonReleaseMask
        | KeyPressMask
        | KeyReleaseMask;
    if (title == "noctalia-dock" || title.starts_with("noctalia-bar-")) {
      attrs.event_mask |= VisibilityChangeMask;
    }
    attrs.override_redirect = role == WindowRole::Popup;
    const WindowId window = XCreateWindow(
        m_display, m_root, geometry.x, geometry.y, static_cast<unsigned>(geometry.width),
        static_cast<unsigned>(geometry.height), 0, visual->depth, InputOutput, visual->visual,
        CWBorderPixel | CWColormap | CWEventMask | CWOverrideRedirect, &attrs
    );
    m_windows.emplace(window, Window{attrs.colormap, std::move(handler)});

    XClassHint classHint{const_cast<char*>("noctalia"), const_cast<char*>("Noctalia")};
    XSetClassHint(m_display, window, &classHint);
    XStoreName(m_display, window, title.c_str());
    if (role == WindowRole::Popup || role == WindowRole::Dock) {
      setBlurRegion(window, {});
    }
    if (role == WindowRole::Toplevel) {
      Atom protocol = XInternAtom(m_display, "WM_DELETE_WINDOW", False);
      XSetWMProtocols(m_display, window, &protocol, 1);
      XChangeProperty(
          m_display, window, XInternAtom(m_display, "_NET_WM_NAME", False),
          XInternAtom(m_display, "UTF8_STRING", False), 8, PropModeReplace,
          reinterpret_cast<const unsigned char*>(title.data()), static_cast<int>(title.size())
      );
    }
    if (role == WindowRole::Dock || role == WindowRole::Desktop) {
      const Atom type = XInternAtom(
          m_display, role == WindowRole::Dock ? "_NET_WM_WINDOW_TYPE_DOCK" : "_NET_WM_WINDOW_TYPE_DESKTOP", False
      );
      XChangeProperty(
          m_display, window, XInternAtom(m_display, "_NET_WM_WINDOW_TYPE", False), XA_ATOM, 32, PropModeReplace,
          reinterpret_cast<const unsigned char*>(&type), 1
      );
    }
    return window;
  }

  void Connection::focusWindow(WindowId window) {
    XMapRaised(m_display, window);
    XEvent event{};
    event.xclient.type = ClientMessage;
    event.xclient.window = window;
    event.xclient.message_type = XInternAtom(m_display, "_NET_ACTIVE_WINDOW", False);
    event.xclient.format = 32;
    event.xclient.data.l[0] = 2;
    XSendEvent(m_display, m_root, False, SubstructureRedirectMask | SubstructureNotifyMask, &event);
  }

  void Connection::moveWindow(WindowId window) {
    if (const auto pos = pointerPosition()) {
      XEvent event{};
      event.xclient.type = ClientMessage;
      event.xclient.window = window;
      event.xclient.message_type = XInternAtom(m_display, "_NET_WM_MOVERESIZE", False);
      event.xclient.format = 32;
      event.xclient.data.l[0] = pos->first;
      event.xclient.data.l[1] = pos->second;
      event.xclient.data.l[2] = 8;
      event.xclient.data.l[3] = Button1;
      event.xclient.data.l[4] = 1;
      XUngrabPointer(m_display, CurrentTime);
      XSendEvent(m_display, m_root, False, SubstructureRedirectMask | SubstructureNotifyMask, &event);
    }
  }

  void Connection::bindInput(DisplayConnection& context) {
    m_context = &context;
    context.x11Connection = this;
    m_nxShadowAtom = XInternAtom(m_display, "_NX_PICOM_SHADOW_REGION", False);
    m_nxShadowSelection = XInternAtom(m_display, ("_NX_PICOM_SHADOW_S" + std::to_string(m_screen)).c_str(), False);
    context.modifiers = [this] {
      XkbStateRec state{};
      return XkbGetState(m_display, XkbUseCoreKbd, &state) == Success ? keyboardModifiers(state.mods) : 0U;
    };
    context.cursor = [this](std::uint32_t shape) {
      const auto it = m_windows.find(m_pointerWindow);
      if (it == m_windows.end() || it->second.cursor == shape) {
        return;
      }
      Cursor cursor;
      if (!shape) {
        const char blank = 0;
        const Pixmap mask = XCreateBitmapFromData(m_display, m_pointerWindow, &blank, 1, 1);
        XColor color{};
        cursor = XCreatePixmapCursor(m_display, mask, mask, &color, &color, 0, 0);
        XFreePixmap(m_display, mask);
      } else {
        cursor = XCreateFontCursor(m_display, cursorGlyph(shape));
      }
      XDefineCursor(m_display, m_pointerWindow, cursor);
      XFreeCursor(m_display, cursor);
      it->second.cursor = shape;
    };
  }

  void Connection::destroyWindow(WindowId window) {
    if (m_pointerWindow == window) {
      m_pointerWindow = 0;
    }
    releaseInput(window);
    const auto node = m_windows.extract(window);
    if (!node.empty()) {
      XDestroyWindow(m_display, window);
      XFreeColormap(m_display, node.mapped().colormap);
    }
  }

  void Connection::setDockStacking(WindowId window, Geometry output, bool aboveFullscreen) {
    m_windows.at(window).dockStacking = DockStacking{output, aboveFullscreen};
  }

  void Connection::setDockAboveFullscreen(WindowId window, bool aboveFullscreen) {
    if (const auto it = m_windows.find(window); it != m_windows.end() && it->second.dockStacking) {
      it->second.dockStacking->aboveFullscreen = aboveFullscreen;
      restackDocks();
    }
  }

  void Connection::restackDocks() {
    if (m_locker
        || std::ranges::none_of(m_windows, [](const auto& entry) { return entry.second.dockStacking.has_value(); })) {
      return;
    }

    const auto root = static_cast<xcb_window_t>(m_root);
    const auto treeCookie = xcb_query_tree(m_xcb, root);
    const auto managedCookie = xcb_get_property(m_xcb, false, root, m_clientStackingAtom, XCB_ATOM_WINDOW, 0, 65536);
    const auto tree = owned(xcb_query_tree_reply(m_xcb, treeCookie, nullptr));
    const auto managed = owned(xcb_get_property_reply(m_xcb, managedCookie, nullptr));
    if (!tree || !managed || managed->format != 32 || managed->value_len == 0) {
      return;
    }

    const std::span children(
        xcb_query_tree_children(tree.get()), static_cast<std::size_t>(xcb_query_tree_children_length(tree.get()))
    );
    const std::span clients(
        static_cast<const xcb_window_t*>(xcb_get_property_value(managed.get())), managed->value_len
    );
    struct ClientQuery {
      std::size_t index;
      xcb_get_window_attributes_cookie_t attributes;
      xcb_get_geometry_cookie_t geometry;
      xcb_get_property_cookie_t state;
    };
    std::vector<ClientQuery> queries;
    for (std::size_t i = 0; i < children.size(); ++i) {
      const auto child = children[i];
      if (std::ranges::find(clients, child) != clients.end()) {
        queries.push_back({
            i,
            xcb_get_window_attributes(m_xcb, child),
            xcb_get_geometry(m_xcb, child),
            xcb_get_property(m_xcb, false, child, m_windowStateAtom, XCB_ATOM_ATOM, 0, 32),
        });
      }
    }

    struct MappedClient {
      std::size_t index;
      Geometry bounds;
      bool fullscreen;
    };
    std::vector<MappedClient> mapped;
    for (const auto& query : queries) {
      const auto attributes = owned(xcb_get_window_attributes_reply(m_xcb, query.attributes, nullptr));
      const auto geometry = owned(xcb_get_geometry_reply(m_xcb, query.geometry, nullptr));
      const auto state = owned(xcb_get_property_reply(m_xcb, query.state, nullptr));
      if (!attributes || !geometry || attributes->map_state != XCB_MAP_STATE_VIEWABLE) {
        continue;
      }
      const int border = geometry->border_width;
      const std::span atoms(
          state && state->format == 32 ? static_cast<const xcb_atom_t*>(xcb_get_property_value(state.get())) : nullptr,
          state && state->format == 32 ? state->value_len : 0U
      );
      mapped.push_back({
          query.index,
          {geometry->x, geometry->y, geometry->width + 2 * border, geometry->height + 2 * border},
          std::ranges::find(atoms, m_fullscreenAtom) != atoms.end(),
      });
    }

    for (const auto& [window, data] : m_windows) {
      if (!data.dockStacking) {
        continue;
      }
      const auto dock = static_cast<xcb_window_t>(window);
      const auto position = std::ranges::find(children, dock);
      if (position == children.end()) {
        continue;
      }
      const auto index = static_cast<std::size_t>(position - children.begin());
      const auto& output = data.dockStacking->output;
      std::optional<std::size_t> sibling;
      bool above = true;
      for (const auto& client : mapped | std::views::reverse) {
        const auto& bounds = client.bounds;
        if (bounds.x >= output.x + output.width
            || output.x >= bounds.x + bounds.width
            || bounds.y >= output.y + output.height
            || output.y >= bounds.y + bounds.height) {
          continue;
        }
        if (client.fullscreen && !data.dockStacking->aboveFullscreen) {
          sibling = client.index;
          above = false;
          break;
        }
        if (!sibling) {
          sibling = client.index;
        }
        if (data.dockStacking->aboveFullscreen) {
          break;
        }
      }

      if (sibling && ((above && index < *sibling) || (!above && index > *sibling))) {
        // Stack relative to clients so shell popups and overlays can stay above the dock.
        const std::uint32_t values[]{children[*sibling], above ? XCB_STACK_MODE_ABOVE : XCB_STACK_MODE_BELOW};
        const auto request =
            xcb_configure_window_checked(m_xcb, dock, XCB_CONFIG_WINDOW_SIBLING | XCB_CONFIG_WINDOW_STACK_MODE, values);
        std::free(xcb_request_check(m_xcb, request));
      }
    }
  }

  void Connection::restoreInput() {
    XSelectInput(m_display, m_root, PropertyChangeMask | StructureNotifyMask);
    if (!m_pointerGrabs.empty()) {
      const auto [window, ownerEvents] = m_pointerGrabs.back();
      grabPointer(window, ownerEvents);
    }
    if (!m_keyboardGrabs.empty()) {
      grabKeyboard(m_keyboardGrabs.back());
    }
  }

  bool Connection::lockSession(std::function<void()> onUnlock) {
    if (m_locker) {
      return true;
    }
    XSelectInput(m_display, m_root, PropertyChangeMask | StructureNotifyMask | SubstructureNotifyMask);
    XUngrabKeyboard(m_display, CurrentTime);
    XUngrabPointer(m_display, CurrentTime);
    XSync(m_display, False);

    // i3lock's parent exits successfully only after the locker has acquired input.
    const auto result = process::runSyncWithTimeout(
        {"sh", "-c", "exec i3lock -c 101010 >/dev/null 2>&1"}, std::chrono::milliseconds(1200)
    );
    if (result) {
      const auto treeCookie = xcb_query_tree(m_xcb, static_cast<xcb_window_t>(m_root));
      const std::unique_ptr<xcb_query_tree_reply_t, decltype(&std::free)> tree(
          xcb_query_tree_reply(m_xcb, treeCookie, nullptr), std::free
      );
      if (tree) {
        const auto* children = xcb_query_tree_children(tree.get());
        for (int i = xcb_query_tree_children_length(tree.get()) - 1; i >= 0; --i) {
          const auto cookie = xcb_get_property(m_xcb, false, children[i], XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 0, 16);
          const std::unique_ptr<xcb_get_property_reply_t, decltype(&std::free)> prop(
              xcb_get_property_reply(m_xcb, cookie, nullptr), std::free
          );
          if (prop
              && prop->format == 8
              && prop->value_len == 14
              && std::string_view(static_cast<char*>(xcb_get_property_value(prop.get())), 14)
                  == std::string_view("i3lock\0i3lock\0", 14)) {
            m_locker = children[i];
            m_onUnlock = std::move(onUnlock);
            return true;
          }
        }
      }
    }
    restoreInput();
    return false;
  }

  bool Connection::grabPointer(WindowId window, bool ownerEvents) {
    const auto mask = ButtonPressMask | ButtonReleaseMask | EnterWindowMask | LeaveWindowMask | PointerMotionMask;
    if (XGrabPointer(m_display, window, ownerEvents, mask, GrabModeAsync, GrabModeAsync, 0, 0, CurrentTime)
        != GrabSuccess) {
      return false;
    }
    std::erase_if(m_pointerGrabs, [window](const auto& grab) { return grab.first == window; });
    m_pointerGrabs.emplace_back(window, ownerEvents);
    return true;
  }

  bool Connection::grabKeyboard(WindowId window) {
    if (XGrabKeyboard(m_display, window, False, GrabModeAsync, GrabModeAsync, CurrentTime) != GrabSuccess) {
      return false;
    }
    std::erase(m_keyboardGrabs, window);
    m_keyboardGrabs.push_back(window);
    return true;
  }

  void Connection::releaseInput(WindowId window) {
    const bool hadPointer = !m_pointerGrabs.empty() && m_pointerGrabs.back().first == window;
    const bool hadKeyboard = !m_keyboardGrabs.empty() && m_keyboardGrabs.back() == window;
    std::erase_if(m_pointerGrabs, [window](const auto& grab) { return grab.first == window; });
    std::erase(m_keyboardGrabs, window);
    if (m_locker) {
      return;
    }
    if (hadPointer) {
      while (!m_pointerGrabs.empty()) {
        const auto [previous, ownerEvents] = m_pointerGrabs.back();
        if (grabPointer(previous, ownerEvents)) {
          break;
        }
        m_pointerGrabs.pop_back();
      }
      if (m_pointerGrabs.empty()) {
        XUngrabPointer(m_display, CurrentTime);
      }
    }
    if (hadKeyboard) {
      while (!m_keyboardGrabs.empty()) {
        if (grabKeyboard(m_keyboardGrabs.back())) {
          break;
        }
        m_keyboardGrabs.pop_back();
      }
      if (m_keyboardGrabs.empty()) {
        XUngrabKeyboard(m_display, CurrentTime);
      }
    }
  }

  void Connection::setPanelStrut(WindowId window, Geometry panel, Edge edge, int depth) {
    const auto strut = panelStrut(screenGeometry(), panel, edge, depth);
    const auto* bytes = reinterpret_cast<const unsigned char*>(strut.data());
    XChangeProperty(
        m_display, window, XInternAtom(m_display, "_NET_WM_STRUT", False), XA_CARDINAL, 32, PropModeReplace, bytes, 4
    );
    XChangeProperty(
        m_display, window, XInternAtom(m_display, "_NET_WM_STRUT_PARTIAL", False), XA_CARDINAL, 32, PropModeReplace,
        bytes, static_cast<int>(strut.size())
    );
  }

  bool Connection::hasCompositor() const {
    const auto selection = XInternAtom(m_display, ("_NET_WM_CM_S" + std::to_string(m_screen)).c_str(), False);
    return XGetSelectionOwner(m_display, selection) != None;
  }

  void Connection::selectionChanged(std::uint32_t selection) {
    if (selection != m_nxShadowSelection || !m_context) {
      return;
    }
    const auto owner = XGetSelectionOwner(m_display, selection);
    const bool active = owner != None && owner == XGetSelectionOwner(m_display, m_nxBlurSelection);
    if (active == static_cast<bool>(m_context->setWindowShadow)) {
      return;
    }
    m_context->setWindowShadow = {};
    if (active) {
      m_context->setWindowShadow = [this](WindowId id, const SurfaceShadow& shadow) {
        auto& cached = m_windows.at(id).shadow;
        std::vector<long> values;
        if (!shadow.region.empty()) {
          values.reserve(1 + shadow.region.size() * 4);
          values.push_back(std::lround(std::clamp(shadow.opacity, 0.0F, 1.0F) * 65535.0F));
          for (const auto& rect : shadow.region) {
            values.insert(values.end(), {rect.x, rect.y, rect.width, rect.height});
          }
        }
        if (cached != values) {
          XChangeProperty(
              m_display, id, m_nxShadowAtom, XA_CARDINAL, 32, PropModeReplace,
              reinterpret_cast<const unsigned char*>(values.data()), static_cast<int>(values.size())
          );
          cached = std::move(values);
        }
      };
    }
    for (auto& [id, window] : m_windows) {
      if (!active && !window.shadow.empty()) {
        XDeleteProperty(m_display, id, m_nxShadowAtom);
        window.shadow.clear();
      }
      XEvent event{};
      event.xexpose.type = Expose;
      event.xexpose.window = id;
      XSendEvent(m_display, id, False, ExposureMask, &event);
    }
  }

  bool Connection::supportsBlur() const noexcept {
    return m_blurAtom != None || (m_display && XGetSelectionOwner(m_display, m_nxBlurSelection) != None);
  }

  void Connection::setBlurRegion(WindowId window, const std::vector<InputRect>& rects) {
    std::vector<long> values;
    values.reserve(rects.size() * 4);
    for (const auto& rect : rects) {
      if (rect.width > 0 && rect.height > 0) {
        values.insert(values.end(), {rect.x, rect.y, rect.width, rect.height});
      }
    }
    // Publish even before nx-picom starts. An empty region disables blur on transparent padding.
    XChangeProperty(
        m_display, window, m_nxBlurAtom, XA_CARDINAL, 32, PropModeReplace,
        reinterpret_cast<const unsigned char*>(values.data()), static_cast<int>(values.size())
    );
    if (m_blurAtom == None) {
      return;
    }
    if (values.empty()) {
      XDeleteProperty(m_display, window, m_blurAtom);
    } else {
      XChangeProperty(
          m_display, window, m_blurAtom, XA_CARDINAL, 32, PropModeReplace,
          reinterpret_cast<const unsigned char*>(values.data()), static_cast<int>(values.size())
      );
    }
  }

  static void setWindowShape(Display* display, WindowId window, int kind, const std::vector<InputRect>& rects) {
    std::vector<XRectangle> region;
    region.reserve(rects.size());
    for (const auto& rect : rects) {
      if (rect.width > 0 && rect.height > 0) {
        region.push_back({
            static_cast<short>(
                std::clamp<int>(rect.x, std::numeric_limits<short>::min(), std::numeric_limits<short>::max())
            ),
            static_cast<short>(
                std::clamp<int>(rect.y, std::numeric_limits<short>::min(), std::numeric_limits<short>::max())
            ),
            static_cast<unsigned short>(std::min<int>(rect.width, std::numeric_limits<unsigned short>::max())),
            static_cast<unsigned short>(std::min<int>(rect.height, std::numeric_limits<unsigned short>::max())),
        });
      }
    }
    XShapeCombineRectangles(
        display, window, kind, 0, 0, region.data(), static_cast<int>(region.size()), ShapeSet, Unsorted
    );
  }

  void Connection::setInputRegion(WindowId window, const std::vector<InputRect>& rects) {
    if (m_hasInputShape) {
      setWindowShape(m_display, window, ShapeInput, rects);
    }
  }

  void Connection::setBoundingRegion(WindowId window, const std::vector<InputRect>& rects) {
    if (m_hasInputShape) {
      setWindowShape(m_display, window, ShapeBounding, rects);
    }
  }

  void Connection::resetInputRegion(WindowId window) {
    if (m_hasInputShape) {
      XShapeCombineMask(m_display, window, ShapeInput, 0, 0, None, ShapeSet);
    }
  }

  void Connection::doAddPollFds(std::vector<pollfd>& fds) {
    if (m_display != nullptr) {
      XFlush(m_display);
      fds.push_back({.fd = ConnectionNumber(m_display), .events = POLLIN, .revents = 0});
    }
  }

  int Connection::pollTimeoutMs() const {
    return m_display != nullptr && XEventsQueued(m_display, QueuedAlready) > 0 ? 0 : -1;
  }

  void Connection::dispatch(const std::vector<pollfd>& fds, std::size_t startIdx) {
    if (m_display == nullptr || startIdx >= fds.size()) {
      return;
    }
    const short events = fds[startIdx].revents;
    if ((events & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
      throw std::runtime_error("X11 display disconnected");
    }
    if ((events & POLLIN) != 0) {
      XEventsQueued(m_display, QueuedAfterReading);
    }
    bool outputsChanged = false;
    bool clientStackingChanged = false;
    bool inputDevicesChanged = false;
    while (XEventsQueued(m_display, QueuedAlready) > 0) {
      XEvent event{};
      XNextEvent(m_display, &event);
      if (m_hasXi2 && event.type == GenericEvent && event.xcookie.extension == m_xiOpcode) {
        if (XGetEventData(m_display, &event.xcookie)) {
          if (event.xcookie.evtype == XI_HierarchyChanged) {
            const auto* hierarchy = static_cast<const XIHierarchyEvent*>(event.xcookie.data);
            inputDevicesChanged = inputDevicesChanged || (hierarchy->flags & (XISlaveAdded | XIDeviceEnabled)) != 0;
          }
          XFreeEventData(m_display, &event.xcookie);
        }
        continue;
      }
      if (m_locker
          && event.type == DestroyNotify
          && !event.xdestroywindow.send_event
          && event.xdestroywindow.window == m_locker) {
        m_locker = 0;
        clientStackingChanged = true;
        restoreInput();
        if (auto unlocked = std::exchange(m_onUnlock, {})) {
          unlocked();
        }
        continue;
      }
      if (m_keyboard && m_keyboard->handle(event)) {
        continue;
      }
      if (event.type == MappingNotify) {
        XRefreshKeyboardMapping(&event.xmapping);
        continue;
      }
      if (m_hasRandr && (event.type == m_randrEvent + RRScreenChangeNotify || event.type == m_randrEvent + RRNotify)) {
        XRRUpdateConfiguration(&event);
        outputsChanged = true;
        continue;
      }
      if (event.type == PropertyNotify
          && event.xproperty.window == m_root
          && event.xproperty.atom == m_wmCheckAtom
          && event.xproperty.state == PropertyNewValue) {
        if (m_windowManagerChanged) {
          m_windowManagerChanged();
        }
        continue;
      }
      if (event.type == PropertyNotify
          && event.xproperty.window == m_root
          && event.xproperty.atom == m_clientStackingAtom) {
        clientStackingChanged = true;
        continue;
      }
      if (event.type == ConfigureNotify && event.xconfigure.window == m_root) {
        if (m_hasRandr) {
          XRRUpdateConfiguration(&event);
        }
        outputsChanged = true;
        continue;
      }
      if (const auto it = m_windows.find(event.xany.window); it != m_windows.end() && it->second.handler) {
        if ((event.type == MapNotify || event.type == VisibilityNotify) && it->second.dockStacking) {
          clientStackingChanged = true;
        }
        if (m_context) {
          const auto serial = static_cast<std::uint32_t>(event.xany.serial);
          if (event.type == KeyPress || event.type == KeyRelease) {
            m_context->recordInput(InputSeat::InputSource::Keyboard, serial, 0, 0);
          } else if (
              event.type == EnterNotify
              || event.type == MotionNotify
              || event.type == ButtonPress
              || event.type == ButtonRelease
          ) {
            m_pointerWindow = event.xany.window;
            const auto record = [&](const auto& pointer) {
              m_context->recordInput(InputSeat::InputSource::Pointer, serial, pointer.x, pointer.y);
            };
            if (event.type == EnterNotify) {
              record(event.xcrossing);
            } else if (event.type == MotionNotify) {
              record(event.xmotion);
            } else {
              record(event.xbutton);
            }
          }
        }
        auto handler = it->second.handler;
        handler(event);
      }
    }
    if (outputsChanged) {
      updateOutputs();
    }
    if (clientStackingChanged) {
      restackDocks();
    }
    if (inputDevicesChanged && m_inputDevicesChanged) {
      m_inputDevicesChanged();
    }
  }

} // namespace x11

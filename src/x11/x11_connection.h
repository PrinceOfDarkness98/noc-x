#pragma once

#include "compositors/keyboard_backend.h"
#include "core/poll_source.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

class DisplayConnection;
struct xcb_connection_t;
struct _XDisplay;
struct _XRRCrtcGamma;
union _XEvent;
struct InputRect;
struct PointerEvent;
struct KeyboardEvent;

namespace x11 {

  using WindowId = unsigned long;

  std::uint32_t windowIdFromSelector(std::string_view id);

  void dispatchInput(
      const _XEvent& event, const std::function<void(const PointerEvent&)>& input,
      const std::function<void(const KeyboardEvent&)>& keyboard
  );

  struct Geometry {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    bool operator==(const Geometry&) const = default;
  };

  struct Output {
    unsigned long id;
    std::string name;
    Geometry geometry;
    bool primary;

    bool operator==(const Output&) const = default;
  };

  // An enabled XInput2 slave pointer that exposes `libinput Accel Speed`.
  struct LibinputPointer {
    int id = 0;
    std::string name;
    // `libinput Accel Profiles Available` in driver order (adaptive, flat, then custom on newer
    // drivers); empty when the device does not expose it.
    std::vector<bool> availableProfiles;
  };

  enum class WindowRole { Dock, Popup, Desktop, Toplevel };
  enum class Edge { Left, Right, Top, Bottom };

  class Connection final : public PollSource {
  public:
    using EventHandler = std::function<void(const _XEvent&)>;

    Connection() = default;
    ~Connection() override;
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    bool connect();
    void bindInput(DisplayConnection& context);
    bool setPower(bool on);
    std::unique_ptr<KeyboardLayoutBackend> keyboardBackend();
    std::optional<unsigned> indicators() const;
    bool hasGammaControl() const noexcept { return m_hasRandrGamma; }
    bool setGamma(double red, double green, double blue);
    void restoreGamma();
    xcb_connection_t* xcb() const noexcept { return m_xcb; }
    std::optional<std::uint32_t> idleTime() const;
    void inhibitIdle(bool enabled);
    _XDisplay* display() const noexcept { return m_display; }
    int screen() const noexcept { return m_screen; }
    std::vector<unsigned long> argbVisuals() const;
    WindowId root() const noexcept { return m_root; }
    Geometry screenGeometry() const noexcept;
    std::optional<std::pair<int, int>> pointerPosition() const noexcept;
    const std::vector<Output>& outputs() const noexcept { return m_outputs; }
    void setWindowManagerCallback(std::function<void()> callback) { m_windowManagerChanged = std::move(callback); }
    void setOutputsChangedCallback(std::function<void()> callback);
    // Called after an XInput2 hierarchy change adds or enables a device. Never called when the
    // server lacks XInput 2.0.
    void setInputDevicesChangedCallback(std::function<void()> callback);
    // Queries the device list afresh on every call. X errors from devices that disappear
    // mid-query are trapped and the device is skipped.
    std::vector<LibinputPointer> libinputPointers() const;
    bool hasXi2() const noexcept { return m_hasXi2; }
    // Writes `libinput Accel Speed`; false when the property is missing or the write fails.
    bool setLibinputSpeed(int device, float speed) const;
    // Writes `libinput Accel Profile Enabled`; `profile` must match the device's profile count.
    bool setLibinputProfile(int device, const std::vector<bool>& profile) const;

    WindowId createWindow(
        unsigned long visualId, Geometry geometry, WindowRole role, const std::string& title, EventHandler handler
    );
    void focusWindow(WindowId window);
    void moveWindow(WindowId window);
    void destroyWindow(WindowId window);
    void setDockStacking(WindowId window, Geometry output, bool aboveFullscreen);
    void setDockAboveFullscreen(WindowId window, bool aboveFullscreen);
    void setPanelStrut(WindowId window, Geometry panel, Edge edge, int depth);
    bool hasCompositor() const;
    bool supportsBlur() const noexcept;
    std::uint32_t shadowSelection() const noexcept { return static_cast<std::uint32_t>(m_nxShadowSelection); }
    void selectionChanged(std::uint32_t selection);
    void setBlurRegion(WindowId window, const std::vector<InputRect>& rects);
    void setInputRegion(WindowId window, const std::vector<InputRect>& rects);
    void setBoundingRegion(WindowId window, const std::vector<InputRect>& rects);
    void resetInputRegion(WindowId window);
    bool grabPointer(WindowId window, bool ownerEvents);
    bool grabKeyboard(WindowId window);
    void releaseInput(WindowId window);
    bool lockSession(std::function<void()> onUnlock);
    int pollTimeoutMs() const override;
    void dispatch(const std::vector<pollfd>& fds, std::size_t startIdx) override;

  protected:
    void doAddPollFds(std::vector<pollfd>& fds) override;

  private:
    class Keyboard;
    Keyboard* m_keyboard = nullptr;
    struct DockStacking {
      Geometry output;
      bool aboveFullscreen;
    };
    struct Window {
      unsigned long colormap;
      EventHandler handler;
      std::uint32_t cursor = 1;
      std::vector<long> shadow = {};
      std::optional<DockStacking> dockStacking = std::nullopt;
    };

    void updateOutputs();
    void restackDocks();
    void restoreInput();

    xcb_connection_t* m_xcb = nullptr;
    _XDisplay* m_display = nullptr;
    DisplayConnection* m_context = nullptr;
    WindowId m_pointerWindow = 0;
    WindowId m_root = 0;
    unsigned long m_wmCheckAtom = 0;
    std::uint32_t m_clientStackingAtom = 0;
    std::uint32_t m_windowStateAtom = 0;
    std::uint32_t m_fullscreenAtom = 0;
    unsigned long m_blurAtom = 0;
    unsigned long m_nxShadowAtom = 0;
    unsigned long m_nxShadowSelection = 0;
    unsigned long m_nxBlurAtom = 0;
    unsigned long m_nxBlurSelection = 0;
    WindowId m_locker = 0;
    std::function<void()> m_onUnlock;
    int m_screen = 0;
    int m_randrEvent = 0;
    bool m_hasRandr = false;
    using Gamma = std::unique_ptr<_XRRCrtcGamma, void (*)(_XRRCrtcGamma*)>;
    std::unordered_map<unsigned long, Gamma> m_savedGamma;
    bool m_hasRandrGamma = false;
    bool m_hasRandrMonitors = false;
    bool m_hasInputShape = false;
    int m_xiOpcode = 0;
    bool m_hasXi2 = false;
    std::vector<Output> m_outputs;
    std::unordered_map<WindowId, Window> m_windows;
    std::vector<std::pair<WindowId, bool>> m_pointerGrabs;
    std::vector<WindowId> m_keyboardGrabs;
    std::function<void()> m_outputsChanged;
    std::function<void()> m_inputDevicesChanged;
    std::function<void()> m_windowManagerChanged;
  };

} // namespace x11

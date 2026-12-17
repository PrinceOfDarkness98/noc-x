#include "shell/display/layer_surface.h"

#include "core/log.h"
#include "display_connection.h"
#include "render/gl_shared_context.h"

#include <X11/Xlib.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <utility>

namespace {

  constexpr Logger kLog("layer");

} // namespace

SurfaceLayer surfaceLayerFromConfig(std::string_view layer) {
  if (layer == "overlay") {
    return SurfaceLayer::Overlay;
  }
  if (layer == "top") {
    return SurfaceLayer::Top;
  }
  kLog.warn("invalid window layer '{}'; expected top or overlay", layer);
  return SurfaceLayer::Top;
}

LayerSurface::LayerSurface(DisplayConnection& connection, LayerSurfaceConfig config)
    : DisplaySurface(connection), m_config(std::move(config)) {
  setDebugName("layer:" + m_config.nameSpace);
}

LayerSurface::~LayerSurface() {
  if (m_x11 != nullptr) {
    releaseX11Input();
    destroySurface();
    m_x11->destroyWindow(m_window);
  }
}

bool LayerSurface::initialize() {
  const auto& outputs = m_connection.outputs();
  return !outputs.empty() && initialize(outputs.front());
}

bool LayerSurface::initialize(const DisplayOutput& output, std::function<void(const PointerEvent&)> input) {
  if (auto* connection = m_connection.x11Connection; connection && m_connection.x11Egl) {
    const auto& outputs = connection->outputs();
    const auto it = std::ranges::find(outputs, output.name, &x11::Output::id);
    const bool desktop = m_config.layer == SurfaceLayer::Background || m_config.layer == SurfaceLayer::Bottom;
    return it != outputs.end()
        && initializeX11(
               *connection, *m_connection.x11Egl, *it, std::move(input),
               desktop ? x11::WindowRole::Desktop : x11::WindowRole::Popup
        );
  }
  return false;
}

void LayerSurface::syncOutput(const DisplayOutput& output) {
  if (m_x11 != nullptr) {
    const auto& outputs = m_x11->outputs();
    auto it = std::ranges::find(outputs, output.name, &x11::Output::id);
    if (it != outputs.end() && it->geometry != m_x11OutputGeometry) {
      m_x11OutputGeometry = it->geometry;
      updateX11Geometry();
    }
  }
}

bool LayerSurface::initialize(OutputHandle* output) {
  const auto* target = m_connection.findOutputByHandle(output);
  return target && initialize(*target);
}

bool LayerSurface::initializeX11(
    x11::Connection& connection, const GlSharedContext& egl, const x11::Output& output,
    std::function<void(const PointerEvent&)> input, x11::WindowRole role
) {
  EGLint visualId = 0;
  if (eglGetConfigAttrib(egl.display(), egl.config(), EGL_NATIVE_VISUAL_ID, &visualId) != EGL_TRUE || visualId == 0) {
    return false;
  }
  m_x11 = &connection;
  m_x11Role = role;
  m_x11OutputGeometry = output.geometry;
  m_x11Input = std::move(input);
  const auto geometry = x11Geometry();
  m_window = connection.createWindow(
      static_cast<unsigned long>(visualId), geometry, role, m_config.nameSpace,
      [this](const _XEvent& event) { handleX11Event(event); }
  );
  // Switcher tiles have internal shadows that belong inside the scene.
  const bool surfaceShadow = role != x11::WindowRole::Desktop && m_config.nameSpace != "noctalia-window-switcher";
  attachX11Window(m_window, surfaceShadow ? &m_connection : nullptr);
  updateX11Strut();
  applyInputRegion();
  // Keep transparent padding out of the compositor until the first layout supplies the shape.
  if (m_config.nameSpace == "noctalia-dock" || m_config.nameSpace == "noctalia-notification") {
    setBoundingRegion({});
  }
  if (m_config.nameSpace == "noctalia-dock" || m_config.nameSpace.starts_with("noctalia-bar-")) {
    connection.setDockStacking(m_window, output.geometry, m_config.layer == SurfaceLayer::Overlay);
  }
  XMapWindow(connection.display(), m_window);
  if (role == x11::WindowRole::Desktop && m_config.nameSpace == "noctalia-wallpaper") {
    XLowerWindow(connection.display(), m_window);
  }
  setRunning(true);
  onConfigure(static_cast<std::uint32_t>(geometry.width), static_cast<std::uint32_t>(geometry.height));
  return true;
}

x11::Geometry LayerSurface::x11Geometry() const {
  const bool left = (m_config.anchor & SurfaceAnchor::Left) != 0;
  const bool right = (m_config.anchor & SurfaceAnchor::Right) != 0;
  const bool top = (m_config.anchor & SurfaceAnchor::Top) != 0;
  const bool bottom = (m_config.anchor & SurfaceAnchor::Bottom) != 0;
  const auto fit = [](int extent, int before, int after, std::uint32_t requested, std::uint32_t fallback,
                      bool stretch) {
    const auto size = stretch && requested == 0 ? static_cast<long long>(extent) - before - after
                                                : static_cast<long long>(requested == 0 ? fallback : requested);
    return static_cast<int>(std::clamp(size, 1LL, 65535LL));
  };
  const auto offset = [](int extent, int size, int before, int after, bool start, bool end) {
    if (start != end) {
      return start ? before : extent - size - after;
    }
    return start ? before + (extent - before - after - size) / 2 : (extent - size) / 2 + before - after;
  };
  const auto& output = m_x11OutputGeometry;
  const int width =
      fit(output.width, m_config.marginLeft, m_config.marginRight, m_config.width, m_config.defaultWidth,
          left && right);
  const int height =
      fit(output.height, m_config.marginTop, m_config.marginBottom, m_config.height, m_config.defaultHeight,
          top && bottom);
  return {
      output.x + offset(output.width, width, m_config.marginLeft, m_config.marginRight, left, right),
      output.y + offset(output.height, height, m_config.marginTop, m_config.marginBottom, top, bottom), width, height
  };
}

void LayerSurface::updateX11Geometry() {
  const auto geometry = x11Geometry();
  XMoveResizeWindow(
      m_x11->display(), m_window, geometry.x, geometry.y, static_cast<unsigned>(geometry.width),
      static_cast<unsigned>(geometry.height)
  );
  updateX11Strut();
}

void LayerSurface::updateX11Strut() {
  if (m_x11Role != x11::WindowRole::Dock) {
    return;
  }
  using namespace SurfaceAnchor;
  auto panel = x11Geometry();
  const auto output = m_x11OutputGeometry;
  const auto anchor = m_config.anchor;
  x11::Edge edge = x11::Edge::Top;
  int margin = 0;
  if ((anchor & (Left | Right)) == Left && (anchor & (Top | Bottom)) != Top && (anchor & (Top | Bottom)) != Bottom) {
    edge = x11::Edge::Left;
    margin = m_config.marginLeft;
    panel.x = output.x;
  } else if (
      (anchor & (Left | Right)) == Right && (anchor & (Top | Bottom)) != Top && (anchor & (Top | Bottom)) != Bottom
  ) {
    edge = x11::Edge::Right;
    margin = m_config.marginRight;
    panel.x = output.x + output.width - panel.width;
  } else if ((anchor & (Top | Bottom)) == Bottom) {
    edge = x11::Edge::Bottom;
    margin = m_config.marginBottom;
    panel.y = output.y + output.height - panel.height;
  } else {
    margin = m_config.marginTop;
    panel.y = output.y;
  }
  const int depth = m_config.exclusiveZone > 0 ? m_config.exclusiveZone + margin : 0;
  m_x11->setPanelStrut(m_window, panel, edge, depth);
}

void LayerSurface::setBoundingRegion(const std::vector<InputRect>& rects) {
  if (m_x11 && m_window) {
    m_x11->setBoundingRegion(m_window, rects);
  }
}

void LayerSurface::setInputRegion(const std::vector<InputRect>& rects) {
  if (m_x11 != nullptr) {
    m_x11InputRegion = rects;
    m_x11->setInputRegion(m_window, rects);
  }
}

bool LayerSurface::grabX11Input(
    bool pointer, std::function<void(const KeyboardEvent&)> keyboard, bool ownerPointerEvents
) {
  bool ok = true;
  if (keyboard) {
    m_keyboardGrabRetry.stop();
    if (m_x11->grabKeyboard(m_window)) {
      m_x11Keyboard = std::move(keyboard);
    } else if (m_config.retryKeyboardGrab) {
      // A shortcut daemon can own the keyboard until the triggering key is released.
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
      m_keyboardGrabRetry.startRepeating(
          std::chrono::milliseconds(10), [this, deadline, keyboard = std::move(keyboard)] {
            if (m_x11->grabKeyboard(m_window)) {
              m_x11Keyboard = keyboard;
            } else if (std::chrono::steady_clock::now() < deadline) {
              return;
            } else {
              kLog.warn("could not grab X11 keyboard input for '{}'", m_config.nameSpace);
            }
            m_keyboardGrabRetry.stop();
          }
      );
      ok = false;
    } else {
      ok = false;
      kLog.warn("could not grab X11 keyboard input for '{}'", m_config.nameSpace);
    }
  }
  if (pointer && !m_x11->grabPointer(m_window, ownerPointerEvents)) {
    kLog.warn("could not grab X11 pointer input for '{}'", m_config.nameSpace);
    return false;
  }
  return ok;
}

void LayerSurface::releaseX11Input() {
  m_keyboardGrabRetry.stop();
  if (m_x11 != nullptr) {
    m_x11->releaseInput(m_window);
  }
  m_x11Keyboard = {};
}

bool LayerSurface::x11ContainsInputPoint(double x, double y) const {
  if (x < 0 || y < 0 || x >= width() || y >= height()) {
    return false;
  }
  return !m_x11InputRegion || std::ranges::any_of(*m_x11InputRegion, [x, y](const InputRect& rect) {
    return x >= rect.x && y >= rect.y && x - rect.x < rect.width && y - rect.y < rect.height;
  });
}

void LayerSurface::handleX11Event(const _XEvent& event) {
  if (event.type == UnmapNotify) {
    releaseX11Input();
    return;
  }
  if (event.type == ConfigureNotify) {
    const auto width = static_cast<std::uint32_t>(event.xconfigure.width);
    const auto height = static_cast<std::uint32_t>(event.xconfigure.height);
    if (width != this->width() || height != this->height()) {
      onConfigure(width, height);
    }
    return;
  }
  if (event.type == Expose) {
    if (event.xexpose.count == 0) {
      requestRedraw();
    }
    return;
  }
  x11::dispatchInput(event, m_x11Input, m_x11Keyboard);
}

bool LayerSurface::regionIntersectsBounds(
    const std::vector<InputRect>& rects, std::uint32_t width, std::uint32_t height
) {
  if (width == 0 || height == 0) {
    return false;
  }
  return std::ranges::any_of(rects, [&](const auto& r) {
    const std::int64_t right = static_cast<std::int64_t>(r.x) + r.width;
    const std::int64_t bottom = static_cast<std::int64_t>(r.y) + r.height;
    return r.width > 0
        && r.height > 0
        && right > 0
        && bottom > 0
        && static_cast<std::int64_t>(r.x) < width
        && static_cast<std::int64_t>(r.y) < height;
  });
}

void LayerSurface::setBlurRegion(const std::vector<InputRect>& rects) {
  if (!m_x11 || !m_window) {
    return;
  }
  if (!regionIntersectsBounds(rects, width(), height())) {
    releaseBlurEffect();
    return;
  }
  m_x11->setBlurRegion(m_window, rects);
}

void LayerSurface::releaseBlurEffect() {
  if (m_x11 && m_window) {
    m_x11->setBlurRegion(m_window, {});
  }
}

void LayerSurface::requestSize(std::uint32_t width, std::uint32_t height) {
  if (!m_x11) {
    return;
  }

  std::uint32_t resolvedWidth = width;
  std::uint32_t resolvedHeight = height;
  if (resolvedWidth == 0) {
    const bool stretchWidth =
        (m_config.anchor & SurfaceAnchor::Left) != 0 && (m_config.anchor & SurfaceAnchor::Right) != 0;
    if (stretchWidth) {
      resolvedWidth = 0;
    } else if (m_config.width != 0) {
      resolvedWidth = m_config.width;
    } else if (Surface::width() != 0) {
      resolvedWidth = Surface::width();
    } else {
      resolvedWidth = std::max(m_config.defaultWidth, 1U);
    }
  }
  if (resolvedHeight == 0) {
    const bool stretchHeight =
        (m_config.anchor & SurfaceAnchor::Top) != 0 && (m_config.anchor & SurfaceAnchor::Bottom) != 0;
    if (stretchHeight) {
      resolvedHeight = 0;
    } else if (m_config.height != 0) {
      resolvedHeight = m_config.height;
    } else if (Surface::height() != 0) {
      resolvedHeight = Surface::height();
    } else {
      resolvedHeight = std::max(m_config.defaultHeight, 1U);
    }
  }

  if (resolvedWidth == m_config.width && resolvedHeight == m_config.height) {
    return;
  }

  m_config.width = resolvedWidth;
  m_config.height = resolvedHeight;
  if (resolvedWidth != 0) {
    m_config.defaultWidth = resolvedWidth;
  }
  if (resolvedHeight != 0) {
    m_config.defaultHeight = resolvedHeight;
  }
  updateX11Geometry();
}

void LayerSurface::setAnchorAndSize(std::uint32_t anchor, std::uint32_t width, std::uint32_t height) {
  if (m_config.anchor == anchor && m_config.width == width && m_config.height == height) {
    return;
  }
  m_config.anchor = anchor;
  m_config.width = width;
  m_config.height = height;
  if (width != 0) {
    m_config.defaultWidth = width;
  }
  if (height != 0) {
    m_config.defaultHeight = height;
  }
  if (m_x11 != nullptr) {
    updateX11Geometry();
  }
}

void LayerSurface::setLayer(SurfaceLayer layer) {
  if (m_config.layer == layer) {
    return;
  }
  m_config.layer = layer;
  if (m_x11) {
    m_x11->setDockAboveFullscreen(m_window, layer == SurfaceLayer::Overlay);
  }
  if (m_x11 && layer == SurfaceLayer::Overlay) {
    XRaiseWindow(m_x11->display(), m_window);
  }
}

void LayerSurface::setMargins(std::int32_t top, std::int32_t right, std::int32_t bottom, std::int32_t left) {
  if (m_config.marginTop == top
      && m_config.marginRight == right
      && m_config.marginBottom == bottom
      && m_config.marginLeft == left) {
    return;
  }
  m_config.marginTop = top;
  m_config.marginRight = right;
  m_config.marginBottom = bottom;
  m_config.marginLeft = left;
  if (m_x11 != nullptr) {
    updateX11Geometry();
  }
}

void LayerSurface::setExclusiveZone(std::int32_t exclusiveZone) {
  if (m_config.exclusiveZone == exclusiveZone) {
    return;
  }
  m_config.exclusiveZone = exclusiveZone;
  if (m_x11 != nullptr) {
    updateX11Strut();
  }
}

void LayerSurface::setClosedCallback(std::function<void()> callback) { m_closedCallback = std::move(callback); }

void LayerSurface::setKeyboardInteractivity(SurfaceKeyboard mode) {
  if (m_config.keyboard == mode) {
    return;
  }
  m_config.keyboard = mode;
}

void LayerSurface::setClickThrough(bool clickThrough) {
  if (m_clickThrough == clickThrough) {
    return;
  }
  m_clickThrough = clickThrough;
  applyInputRegion();
}

void LayerSurface::applyInputRegion() {
  if (m_x11 != nullptr) {
    if (m_clickThrough) {
      setInputRegion({});
    } else {
      m_x11InputRegion.reset();
      m_x11->resetInputRegion(m_window);
    }
  }
}

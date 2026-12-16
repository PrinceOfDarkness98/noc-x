#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class Flex;
class Node;

namespace system_settings {

  struct PageFilter {
    std::string searchQuery;
    bool showAdvanced = false;
    bool showOverriddenOnly = false;
  };

  struct PageCallbacks {
    // Staged state changed: rebuilds the whole scene so the filter row's Apply/Reset state follows.
    std::function<void()> requestRebuild;
    // Page-local change that does not affect the filter row.
    std::function<void()> requestContentRebuild;
    // Two-stage per-setting reset: the first click arms `keyPath`, the second confirms it.
    std::function<void(std::string keyPath)> armReset;
    std::function<void(std::string keyPath)> confirmReset;
    // Window-owned section jump row; collapsible cards add a pill to it when set.
    Flex* jumpRow = nullptr;
  };

  // One System Settings page. Edits stay staged in the page until applyAll(); closing the window
  // discards them through reloadFromDisk().
  class Page {
  public:
    virtual ~Page() = default;

    [[nodiscard]] virtual std::string title() const = 0;
    [[nodiscard]] virtual std::string_view glyph() const = 0;
    // Words folded into global search: a query naming the page shows all of its rows.
    [[nodiscard]] virtual std::string keywords() const = 0;

    // Returns nullptr when the filter leaves nothing to show (only during a global search).
    [[nodiscard]] virtual std::unique_ptr<Node>
    build(float scale, const PageFilter& filter, std::string_view armedResetKey, const PageCallbacks& callbacks) = 0;

    [[nodiscard]] virtual bool hasPending() const = 0;
    virtual void applyAll() = 0;
    [[nodiscard]] virtual std::vector<std::string> resettableKeyPaths() const = 0;
    virtual void resetKeyPath(std::string_view keyPath) = 0;
    virtual void resetAll() = 0;
    // Drops staged edits and re-reads current state on the next build().
    virtual void reloadFromDisk() = 0;
    // The user switched to this page. Pages whose state another page can change re-read it here.
    virtual void onActivated() {}
  };

} // namespace system_settings

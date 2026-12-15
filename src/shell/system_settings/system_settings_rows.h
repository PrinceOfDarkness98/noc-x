#pragma once

#include "render/core/renderer.h"
#include "render/scene/node.h"
#include "shell/system_settings/system_settings_page.h"
#include "ui/controls/button.h"
#include "ui/palette.h"

#include <cstddef>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

class Flex;
class Label;
class Node;

namespace system_settings {

  [[nodiscard]] std::unique_ptr<Label>
  makeLabel(std::string_view text, float size, const ColorSpec& color, FontWeight weight = FontWeight::Normal);

  // Case-insensitive: true when the query is empty or any text contains it.
  [[nodiscard]] bool matchesQuery(std::string_view query, std::initializer_list<std::string_view> texts);

  // Page heading: glyph and bold primary title.
  void addPageHeading(Flex& parent, std::string_view glyph, std::string_view title, float scale);

  // Groups rows into collapsible cards, or into flat headed sections during a global search so every
  // match stays visible. `expandedGroups` is owned by the page so it survives scene rebuilds.
  class SectionBuilder {
  public:
    SectionBuilder(
        Flex& root, std::unordered_set<std::string>& expandedGroups, float scale, bool collapsible, Flex* jumpRow
    );

    // Starts a section and returns the body to add its rows to.
    Flex* begin(std::string_view title, std::string_view key);

  private:
    Flex* m_root;
    std::unordered_set<std::string>* m_expandedGroups;
    float m_scale;
    bool m_collapsible;
    bool m_first = true;
    Flex* m_jumpRow;
  };

  struct RowSpec {
    std::string title;
    std::string subtitle;
    bool advanced = false;
    // Overridden rows show the Override badge and a two-stage Reset button for `keyPath`.
    bool overridden = false;
    std::string keyPath;
    // A later config line wins over this row's value at startup; shows the Shadowed badge.
    bool shadowed = false;
  };

  // Bold title and caption subtitle on the left; [Override badge][Reset][control] on the right.
  void addSettingRow(
      Flex& parent, const RowSpec& spec, std::unique_ptr<Node> control, float scale, std::string_view armedResetKey,
      const PageCallbacks& callbacks
  );

  // Inline notice. Error notices use the error container role; `action` is appended under the text.
  [[nodiscard]] std::unique_ptr<Node>
  makeNotice(std::string_view text, float scale, bool error, std::unique_ptr<Node> action = nullptr);

  [[nodiscard]] std::unique_ptr<Node> makeSelect(
      std::vector<std::string> options, std::optional<std::size_t> selected, float scale,
      std::function<void(std::size_t)> onChanged, bool enabled = true
  );

  [[nodiscard]] std::unique_ptr<Node>
  makeToggle(bool checked, float scale, std::function<void(bool)> onChanged, bool enabled = true);

  // Compact caption-size button for row and notice actions.
  [[nodiscard]] std::unique_ptr<Node>
  makeActionButton(std::string text, ButtonVariant variant, bool enabled, float scale, std::function<void()> onClick);

} // namespace system_settings

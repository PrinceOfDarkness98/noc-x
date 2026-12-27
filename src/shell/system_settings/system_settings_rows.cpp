#include "shell/system_settings/system_settings_rows.h"

#include "i18n/i18n.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/collapsible.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "ui/controls/scroll_view.h"
#include "ui/scroll_into_view.h"
#include "ui/style.h"
#include "util/string_utils.h"

#include <algorithm>
#include <utility>

namespace system_settings {

  namespace {
    constexpr int kSettingDescriptionMaxLines = 4;
    constexpr float kControlWidth = 220.0F;

    std::unique_ptr<Node> makeBadge(std::string_view text, float scale, ColorRole fill, ColorRole content) {
      return ui::row(
          {.align = FlexAlign::Center,
           .paddingV = 1.0F * scale,
           .paddingH = Style::spaceXs * scale,
           .fill = colorSpecFromRole(fill),
           .radius = Style::scaledRadiusMd(scale)},
          makeLabel(text, Style::fontSizeMini * scale, colorSpecFromRole(content), FontWeight::Bold)
      );
    }
  } // namespace

  std::unique_ptr<Label> makeLabel(std::string_view text, float size, const ColorSpec& color, FontWeight weight) {
    return ui::label({
        .text = std::string(text),
        .fontSize = size,
        .fontWeight = weight,
        .color = color,
    });
  }

  bool matchesQuery(std::string_view query, std::initializer_list<std::string_view> texts) {
    return query.empty() || std::ranges::any_of(texts, [query](std::string_view text) {
             return StringUtils::containsInsensitive(text, query);
           });
  }

  void addPageHeading(Flex& parent, std::string_view glyph, std::string_view title, float scale) {
    parent.addChild(
        ui::row(
            {.align = FlexAlign::Center, .gap = Style::spaceSm * scale},
            ui::glyph({
                .glyph = std::string(glyph),
                .glyphSize = Style::fontSizeHeader * scale,
                .color = colorSpecFromRole(ColorRole::Primary),
            }),
            makeLabel(title, Style::fontSizeHeader * scale, colorSpecFromRole(ColorRole::Primary), FontWeight::Bold)
        )
    );
  }

  SectionBuilder::SectionBuilder(
      Flex& root, std::unordered_set<std::string>& expandedGroups, float scale, bool collapsible, Flex* jumpRow
  )
      : m_root(&root), m_expandedGroups(&expandedGroups), m_scale(scale), m_collapsible(collapsible),
        m_jumpRow(jumpRow) {}

  Flex* SectionBuilder::begin(std::string_view title, std::string_view key) {
    const float scale = m_scale;
    if (!m_collapsible) {
      auto header = ui::column({
          .align = FlexAlign::Stretch,
          .gap = Style::spaceSm * scale,
          .configure = [scale, first = m_first](Flex& flex) {
            flex.setPadding(first ? 0.0F : Style::spaceSm * scale, 0.0F, 0.0F, 0.0F);
          },
      });
      if (!m_first) {
        header->addChild(ui::separator());
      }
      header->addChild(
          makeLabel(title, Style::fontSizeBody * scale, colorSpecFromRole(ColorRole::Secondary), FontWeight::Bold)
      );
      m_root->addChild(std::move(header));
      m_first = false;
      return m_root;
    }
    m_first = false;

    const std::string groupKey(key);
    auto* expandedGroups = m_expandedGroups;

    auto card = ui::column({
        .align = FlexAlign::Stretch,
        .gap = Style::spaceSm * scale,
        .configure = [scale](Flex& container) {
          container.setPadding(Style::spaceSm * scale, Style::spaceMd * scale);
          container.setCardStyle(scale);
        },
    });

    auto body = ui::column({
        .align = FlexAlign::Stretch,
        .gap = Style::spaceSm * scale,
        .configure = [scale](Flex& container) { container.setPadding(Style::spaceSm * scale, 0.0F, 0.0F, 0.0F); },
    });
    Flex* bodyRaw = body.get();

    auto collapsible = std::make_unique<Collapsible>();
    collapsible->setScale(scale);
    collapsible->setHeaderPadding(Style::spaceXs, 0.0F);
    collapsible->setHeader(
        makeLabel(title, Style::fontSizeTitle * scale, colorSpecFromRole(ColorRole::OnSurface), FontWeight::Bold)
    );
    collapsible->setBody(std::move(body));
    collapsible->setExpandedImmediate(expandedGroups->contains(groupKey));

    Button* pill = nullptr;
    if (m_jumpRow != nullptr) {
      m_jumpRow->addChild(
          ui::button({
              .out = &pill,
              .text = std::string(title),
              .fontSize = Style::fontSizeCaption * scale,
              .variant = expandedGroups->contains(groupKey) ? ButtonVariant::Primary : ButtonVariant::Default,
              .radius = Style::scaledRadiusMd(scale),
          })
      );
    }

    Collapsible* collapsibleRaw = collapsible.get();
    if (pill != nullptr) {
      pill->setOnClick([expandedGroups, groupKey, pill, collapsibleRaw, scale] {
        if (expandedGroups->contains(groupKey)) {
          expandedGroups->erase(groupKey);
          pill->setVariant(ButtonVariant::Default);
          collapsibleRaw->setExpanded(false);
          return;
        }
        expandedGroups->insert(groupKey);
        pill->setVariant(ButtonVariant::Primary);
        collapsibleRaw->setExpandedImmediate(true);
        if (ScrollView* scrollView = findEnclosingScrollView(collapsibleRaw)) {
          scrollNodeToScrollViewTop(*scrollView, *collapsibleRaw, Style::spaceMd * scale);
        }
      });
    }
    collapsible->setOnToggle([expandedGroups, groupKey, pill](bool expanded) {
      if (expanded) {
        expandedGroups->insert(groupKey);
      } else {
        expandedGroups->erase(groupKey);
      }
      if (pill != nullptr) {
        pill->setVariant(expanded ? ButtonVariant::Primary : ButtonVariant::Default);
      }
    });

    card->addChild(std::move(collapsible));
    m_root->addChild(std::move(card));
    return bodyRaw;
  }

  void addSettingRow(
      Flex& parent, const RowSpec& spec, std::unique_ptr<Node> control, float scale, std::string_view armedResetKey,
      const PageCallbacks& callbacks
  ) {
    auto titleRow = ui::row({.align = FlexAlign::Center, .gap = Style::spaceSm * scale, .fillWidth = true});
    titleRow->addChild(
        makeLabel(spec.title, Style::fontSizeBody * scale, colorSpecFromRole(ColorRole::OnSurface), FontWeight::Bold)
    );
    if (spec.advanced) {
      titleRow->addChild(makeBadge(
          i18n::tr("settings.badges.advanced"), scale, ColorRole::SecondaryContainer, ColorRole::OnSecondaryContainer
      ));
    }

    auto copy = ui::column({.align = FlexAlign::Start, .gap = Style::spaceXs * scale, .flexGrow = 1.0F});
    copy->addChild(std::move(titleRow));
    if (!spec.subtitle.empty()) {
      copy->addChild(
          ui::label({
              .text = spec.subtitle,
              .fontSize = Style::fontSizeCaption * scale,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              .maxLines = kSettingDescriptionMaxLines,
          })
      );
    }

    auto actions = ui::row({.align = FlexAlign::Center, .gap = Style::spaceSm * scale});
    if (spec.shadowed) {
      actions->addChild(makeBadge(
          i18n::tr("system-settings.badges.shadowed"), scale, ColorRole::TertiaryContainer,
          ColorRole::OnTertiaryContainer
      ));
    }
    if (spec.overridden && !spec.keyPath.empty()) {
      actions->addChild(makeBadge(
          i18n::tr("settings.badges.override"), scale, ColorRole::PrimaryContainer, ColorRole::OnPrimaryContainer
      ));
      const bool armed = armedResetKey == spec.keyPath;
      actions->addChild(
          ui::button({
              .text = i18n::tr(armed ? "settings.actions.confirm-reset" : "settings.actions.reset"),
              .fontSize = Style::fontSizeCaption * scale,
              .variant = armed ? ButtonVariant::Destructive : ButtonVariant::Ghost,
              .minHeight = Style::controlHeightSm * scale,
              .paddingV = Style::spaceXs * scale,
              .paddingH = Style::spaceSm * scale,
              .radius = Style::scaledRadiusMd(scale),
              .onClick = [armed, keyPath = spec.keyPath, callbacks] {
                if (armed) {
                  if (callbacks.confirmReset) {
                    callbacks.confirmReset(keyPath);
                  }
                } else if (callbacks.armReset) {
                  callbacks.armReset(keyPath);
                }
              },
          })
      );
    }
    if (control != nullptr) {
      actions->addChild(std::move(control));
    }

    auto row = ui::row({
        .align = FlexAlign::Center,
        .justify = FlexJustify::SpaceBetween,
        .gap = Style::spaceXs * scale,
        .paddingV = 2.0F * scale,
        .fillWidth = true,
    });
    row->addChild(std::move(copy));
    row->addChild(std::move(actions));
    parent.addChild(std::move(row));
  }

  std::unique_ptr<Node> makeNotice(std::string_view text, float scale, bool error, std::unique_ptr<Node> action) {
    auto notice = ui::column({
        .align = FlexAlign::Start,
        .gap = Style::spaceSm * scale,
        .padding = Style::spaceMd * scale,
        .fill = colorSpecFromRole(error ? ColorRole::ErrorContainer : ColorRole::SurfaceContainerHigh),
        .radius = Style::scaledRadiusMd(scale),
        .fillWidth = true,
    });
    notice->addChild(
        ui::label({
            .text = std::string(text),
            .fontSize = Style::fontSizeBody * scale,
            .color = colorSpecFromRole(error ? ColorRole::OnErrorContainer : ColorRole::OnSurfaceVariant),
            .maxLines = kSettingDescriptionMaxLines,
        })
    );
    if (action != nullptr) {
      notice->addChild(std::move(action));
    }
    return notice;
  }

  std::unique_ptr<Node> makeSelect(
      std::vector<std::string> options, std::optional<std::size_t> selected, float scale,
      std::function<void(std::size_t)> onChanged, bool enabled
  ) {
    const bool hasSelection = selected.has_value();
    return ui::select({
        .options = std::move(options),
        .selectedIndex = selected,
        .clearSelection = !hasSelection,
        .fontSize = Style::fontSizeBody * scale,
        .controlHeight = Style::controlHeight * scale,
        .glyphSize = Style::fontSizeBody * scale,
        .enabled = enabled,
        .width = kControlWidth * scale,
        .height = Style::controlHeight * scale,
        .onSelectionChanged = [onChanged = std::move(onChanged)](std::size_t index, std::string_view /*label*/) {
          if (onChanged) {
            onChanged(index);
          }
        },
    });
  }

  std::unique_ptr<Node> makeToggle(bool checked, float scale, std::function<void(bool)> onChanged, bool enabled) {
    return ui::toggle({
        .checked = checked,
        .enabled = enabled,
        .scale = scale,
        .onChange = std::move(onChanged),
    });
  }

  std::unique_ptr<Node>
  makeActionButton(std::string text, ButtonVariant variant, bool enabled, float scale, std::function<void()> onClick) {
    return ui::button({
        .text = std::move(text),
        .fontSize = Style::fontSizeCaption * scale,
        .enabled = enabled,
        .variant = variant,
        .minHeight = Style::controlHeightSm * scale,
        .paddingV = Style::spaceXs * scale,
        .paddingH = Style::spaceSm * scale,
        .radius = Style::scaledRadiusMd(scale),
        .onClick = std::move(onClick),
    });
  }

} // namespace system_settings

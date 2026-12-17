#include "shell/system_settings/compositor_page.h"

#include "compositors/compositor_platform.h"
#include "config/config_service.h"
#include "config/config_types.h"
#include "i18n/i18n.h"
#include "render/scene/node.h"
#include "shell/settings/settings_registry.h"
#include "shell/system_settings/system_settings_rows.h"
#include "ui/builders.h"
#include "ui/controls/flex.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <cstddef>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace system_settings {

  CompositorPage::CompositorPage(CompositorPageContext context) : m_context(context), m_configRows(context.config) {}

  std::string CompositorPage::title() const { return i18n::tr("system-settings.compositor.title"); }

  std::string CompositorPage::keywords() const {
    return i18n::tr("system-settings.compositor.title") + " " + i18n::tr("system-settings.compositor.keywords");
  }

  std::vector<std::string> CompositorPage::resettableKeyPaths() const {
    std::vector<std::string> paths;
    m_configRows.appendResettableKeyPaths(paths);
    return paths;
  }

  void CompositorPage::resetKeyPath(std::string_view keyPath) { (void)m_configRows.resetKeyPath(keyPath); }

  void CompositorPage::resetAll() { m_configRows.resetAll(); }

  std::unique_ptr<Node> CompositorPage::build(
      float scale, const PageFilter& filter, std::string_view armedResetKey, const PageCallbacks& callbacks
  ) {
    const bool searching = !filter.searchQuery.empty();
    auto root = ui::column({
        .align = FlexAlign::Stretch,
        .gap = Style::spaceSm * scale,
        .padding = Style::spaceLg * scale,
        .fill = clearColorSpec(),
        .fillWidth = true,
    });
    addPageHeading(*root, glyph(), title(), scale);
    SectionBuilder sections(*root, m_expandedGroups, scale, !searching, callbacks.jumpRow);
    const std::size_t headingRows = root->children().size();

    m_configRows.clear();
    if (m_context.config != nullptr) {
      const Config& cfg = m_context.config->config();
      settings::RegistryEnvironment env;
      env.gammaControlAvailable = m_context.platform != nullptr && m_context.platform->hasGammaControl();
      // Keeps the rows that main Settings hides while System Settings is enabled.
      env.systemSettingsWindow = true;
      const auto registry = settings::buildSettingsRegistry(cfg, env);
      // Builds without nx-picom have no {"shell", "nx_picom", …} entries, so only the animation section shows.
      std::vector<const settings::SettingEntry*> animations;
      std::vector<const settings::SettingEntry*> nxPicom;
      for (const auto& entry : registry) {
        if (entry.section != settings::SettingsSection::Appearance || entry.group != "motion") {
          continue;
        }
        if (entry.visibleWhen && !entry.visibleWhen(cfg)) {
          continue;
        }
        const bool picom = entry.path.size() > 1 && entry.path[1] == "nx_picom";
        (picom ? nxPicom : animations).push_back(&entry);
        m_configRows.track(entry);
      }
      for (const auto& [entries, name] : {
               std::tuple{&animations, "animations"},
               std::tuple{&nxPicom, "nx-picom"},
           }) {
        auto staging = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceSm * scale});
        m_configRows.build(*staging, *entries, filter, armedResetKey, scale, callbacks);
        if (staging->children().empty()) {
          continue;
        }
        const std::string section(name);
        auto* body =
            sections.begin(i18n::tr("system-settings.compositor.sections." + section), "compositor-" + section);
        body->addChild(std::move(staging));
      }
    }

    if (searching && root->children().size() == headingRows) {
      return nullptr;
    }
    return root;
  }

} // namespace system_settings

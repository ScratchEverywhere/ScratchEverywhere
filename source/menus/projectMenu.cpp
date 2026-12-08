#include "projectMenu.hpp"
#include "filesystem.hpp"
#include "input.hpp"
#include "menuManager.hpp"
#include "os.hpp"
#include "projectSettings.hpp"
#include "theme.hpp"
#include "types.hpp"
#include <algorithm>
#include <log.hpp>
#include <memory>
#include <translation.hpp>
#include <unzip.hpp>

ProjectMenu::ProjectMenu() {
    Unzip::migrateLegacyUnpacked();
    loadFolder("");
}

int ProjectMenu::entryCount() const {
    return (currentFolder.empty() ? 0 : 1) + folders.size() + projectFiles.size();
}

void ProjectMenu::loadFolder(const std::string &folder) {
    currentFolder = folder;
    projectFiles = Unzip::getProjectFiles(OS::getScratchFolderLocation() + folder);
    folders = Unzip::getProjectFolders(OS::getScratchFolderLocation() + folder);
    page = 0;
    maxPages = std::max(1, (entryCount() + projectsPerPage - 1) / projectsPerPage);
}

void ProjectMenu::refresh() {
    const uint8_t oldPage = page;
    if (!currentFolder.empty() && !FileSystem::isDirectory(OS::getScratchFolderLocation() + currentFolder)) currentFolder.clear();
    loadFolder(currentFolder);
    page = std::min<int>(oldPage, maxPages - 1);
    MenuManager::builder.dirty = true;
}

void ProjectMenu::deleteCurrentGroup() {
    if (currentFolder.empty() || !folders.empty() || !projectFiles.empty()) return;
    auto leftovers = FileSystem::listDirectory(OS::getScratchFolderLocation() + currentFolder);
    if (!leftovers.has_value() || !leftovers.value().empty()) return;
    FileSystem::removeDirectory(OS::getScratchFolderLocation() + currentFolder);
    std::string parent = currentFolder.substr(0, currentFolder.size() - 1);
    const size_t slash = parent.find_last_of('/');
    loadFolder(slash == std::string::npos ? "" : parent.substr(0, slash + 1));
}

void ProjectMenu::callback(UI::Builder &b) {
    if (!currentFolder.empty() && Input::keyHeldDuration["b"] == 1) {
        std::string parent = currentFolder.substr(0, currentFolder.size() - 1);
        const size_t slash = parent.find_last_of('/');
        loadFolder(slash == std::string::npos ? "" : parent.substr(0, slash + 1));
        b.dirty = true;
    }
}

ProjectMenu::~ProjectMenu() {
}

void ProjectMenu::buildProjects(UI::Builder &b) {
    std::string title = std::to_string(projectFiles.size()) + " " + TranslationManager::getTranslation("ui.menu.projects");
    if (!currentFolder.empty()) title = currentFolder.substr(0, currentFolder.size() - 1) + " - " + title;
    b.text({.text = title, .scale = 1.15, .color = {255, 255, 255, 255}, .hAlign = UI::Align::Center});

    const auto actionButton = [&](const std::string &label, std::function<void()> onClick) {
        b.element({.flags = UI::Flag::Focusable,
                   .w = UI::Size::fit(),
                   .h = UI::Size::fit(),
                   .padding = UI::Padding::axis(6, 14),
                   .hAlign = UI::Align::Center,
                   .vAlign = UI::Align::Center,
                   .style = UI::StyleId::Button,
                   .onClick = [&b, onClick] {
                       onClick();
                       b.dirty = true;
                   }},
                  [&] {
                      b.text({.text = TranslationManager::getTranslation(label), .color = {255, 255, 255, 255}, .hAlign = UI::Align::Center});
                  });
    };

    if (currentFolder.empty()) {
        actionButton("ui.groups.new", [this] {
            const std::string name = Unzip::sanitizeGroupName(Input::openSoftwareKeyboard(TranslationManager::getTranslation("ui.groups.enterName").c_str()));
            if (name.empty()) return;
            FileSystem::createDirectory(OS::getScratchFolderLocation() + name + "/");
            loadFolder("");
        });
    } else if (entryCount() == 1) {
        b.text({.text = TranslationManager::getTranslation("ui.groups.empty"), .fontId = 1, .scale = 0.85, .color = {255, 255, 255, 255}, .hAlign = UI::Align::Center});
        actionButton("ui.groups.delete", [this] { deleteCurrentGroup(); });
    }

    b.element({.flags = UI::Flag::ScrollY | UI::Flag::EqualRowHeight,
               .w = UI::Size::grow(),
               .h = UI::Size::grow(),
               .childDirection = UI::ChildDir::Grid,
               .childGap = 20,
               .padding = {8, 8, 12, 12},
               .hAlign = UI::Align::Center,
               .vAlign = UI::Align::Center,
               .id = 1},
              [&] {
                  const bool hasBack = !currentFolder.empty();
                  const int total = entryCount();
                  const int first = projectsPerPage * page;
                  for (int i = first; i < total && i - first < projectsPerPage; i++) {
                      const bool isBack = hasBack && i == 0;
                      const int folderIndex = i - (hasBack ? 1 : 0);
                      const bool isFolder = !isBack && folderIndex < (int)folders.size();

                      if (isBack || isFolder) {
                          const std::string target = isBack ? "" : currentFolder + folders[folderIndex] + "/";
                          const std::string label = isBack ? TranslationManager::getTranslation("ui.action.back") : folders[folderIndex];
                          b.element({.flags = UI::Flag::Focusable,
                                     .w = UI::Size::fixed(300),
                                     .h = UI::Size::fit(),
                                     .padding = UI::Padding::axis(8, 12),
                                     .hAlign = UI::Align::Center,
                                     .vAlign = UI::Align::Center,
                                     .style = UI::StyleId::Button,
                                     .onClick = [this, isBack, target, &b] {
                                         if (isBack) {
                                             std::string parent = currentFolder.substr(0, currentFolder.size() - 1);
                                             const size_t slash = parent.find_last_of('/');
                                             loadFolder(slash == std::string::npos ? "" : parent.substr(0, slash + 1));
                                         } else {
                                             loadFolder(target);
                                         }
                                         b.dirty = true;
                                     }},
                                    [&] {
                                        b.text({.text = label, .fontId = 1, .color = {255, 255, 255, 255}, .hAlign = UI::Align::Center});
                                    });
                          continue;
                      }

                      const std::string project = currentFolder + projectFiles[folderIndex - folders.size()];
                      const std::string &file = projectFiles[folderIndex - folders.size()];
                      b.element({.flags = UI::Flag::Focusable,
                                 .w = UI::Size::fixed(300),
                                 .h = UI::Size::fit(),
                                 .padding = UI::Padding::axis(8, 12),
                                 .hAlign = UI::Align::Center,
                                 .vAlign = UI::Align::Center,
                                 .color = {225, 225, 235, 255},
                                 .style = UI::StyleId::ProjectButton,
                                 .onClick = [project] {
                                     MenuManager::unloadMenu(MenuId::ProjectSettingsMenu);
                                     MenuManager::loadedMenus[MenuId::ProjectSettingsMenu] = std::make_unique<ProjectSettingsMenu>(project);
                                     MenuManager::changeMenu(MenuId::ProjectSettingsMenu);
                                     return;
                                 }},
                                [&] {
                                    b.text({.text = file.substr(0, file.size() - 4), .fontId = 1, .color = {0, 0, 0, 255}, .hAlign = UI::Align::Center});
                                });
                  }

                  b.element({
                                .w = UI::Size::grow(),
                                .childDirection = UI::ChildDir::LeftRight,
                                .childGap = 10,
                                .hAlign = UI::Align::Center,
                                .vAlign = UI::Align::Center,
                            },
                            [&] {
                                if (entryCount() > projectsPerPage) {

                                    if (page != 0)
                                        b.element({
                                                      .flags = UI::Flag::Focusable,
                                                      .w = UI::Size::fixed(32),
                                                      .h = UI::Size::fixed(32),
                                                      .style = UI::StyleId::PageButton,
                                                      .onClick = [&] {
                                                          page--;
                                                          b.dirty = true;
                                                      },
                                                  },
                                                  [&] {
                                                      b.text({.text = "<", .color = {0, 0, 0, 255}, .hAlign = UI::Align::Center});
                                                  });

                                    b.text({
                                        .text = "Page " + std::to_string(page + 1) + "/" + std::to_string(maxPages),
                                        .color = {255, 255, 255, 255},
                                    });

                                    if (page != maxPages - 1)
                                        b.element({
                                                      .flags = UI::Flag::Focusable,
                                                      .w = UI::Size::fixed(32),
                                                      .h = UI::Size::fixed(32),
                                                      .style = UI::StyleId::PageButton,
                                                      .onClick = [&] {
                                                          page++;
                                                          b.dirty = true;
                                                      },
                                                  },
                                                  [&] {
                                                      b.text({.text = ">", .color = {0, 0, 0, 255}, .hAlign = UI::Align::Center});
                                                  });
                                }
                            });
              });
}

void ProjectMenu::noProjects(UI::Builder &b) {
    b.image({.imagePath = "gfx/menu/noProjects.svg", .hAlign = UI::Align::Center});
    b.text({.text = TranslationManager::getTranslation("ui.projects.noProjects"), .color = {255, 255, 255, 255}});
    b.text({.text = TranslationManager::getTranslation("ui.projects.path"), .color = {255, 255, 255, 255}});
    b.text({.text = OS::getScratchFolderLocation(), .color = {255, 255, 255, 255}, .hAlign = UI::Align::Start});
}

void ProjectMenu::build(UI::Builder &b) {
    b.element({
                  .w = UI::Size::grow(),
                  .h = UI::Size::grow(),
                  .childGap = 15,
                  .padding = {5, 5, 15, 0},
                  .hAlign = UI::Align::Center,
                  .vAlign = UI::Align::Center,
              },
              [&] {
                  if (projectFiles.empty() && folders.empty() && currentFolder.empty()) {
                      noProjects(b);
                  } else {
                      buildProjects(b);
                  }
              });
}

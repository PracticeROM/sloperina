#include "features/saves/memfile.hpp"

#include <algorithm>
#include <array>
#include <string_view>

#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "app/ui/osk.hpp"
#include "core/string.hpp"
#include "platform/fs.hpp"
#include "render/cpu_ui.hpp"

namespace gz::features {

namespace {

bool ascii_less(std::string_view a, std::string_view b) noexcept {
  const usize n = a.size() < b.size() ? a.size() : b.size();
  for (usize i = 0; i < n; ++i) {
    const char ca = ascii_lower(a[i]);
    const char cb = ascii_lower(b[i]);
    if (ca != cb)
      return ca < cb;
  }
  return a.size() < b.size();
}

bool valid_item_name(std::string_view name) noexcept {
  if (name.empty() || name.size() > kMemfileNameMax)
    return false;
  if (name == "." || name == "..")
    return false;
  for (char c : name) {
    if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' ||
        c == '>' || c == '|') {
      return false;
    }
  }
  return true;
}

}  // namespace

void MemfileFeature::build_sd_path(FixedString<256>& out, std::string_view name,
                                   std::string_view ext) const noexcept {
  out.clear();
  out.cat(kSzmDir);
  if (!browsing_.empty()) {
    out.cat('/', browsing_.view());
  }
  if (!name.empty()) {
    out.cat('/', name, ext);
  }
}

i32 MemfileFeature::list_files(platform::IFileSystem& fs) noexcept {
  file_count_ = 0;
  folder_count_ = 0;
  FixedString<256> dir{};
  build_sd_path(dir, {}, {});
  auto dh = fs.open_dir(dir.view(), platform::OpenDirMode::All);
  if (!dh.has_value())
    return 0;
  platform::ScopedDir guard(fs, *dh);

  // Folders fill file_names from the front and .szm stems from the back, in place (no ~23 KiB of
  // stack copies); a folder found once the list is full takes the place of a file.
  auto& names = store().file_names;
  usize ndirs = 0;
  usize nfiles = 0;
  platform::DirEntry e{};
  while (true) {
    auto got = fs.read_dir(guard.handle(), {&e, 1});
    if (!got.has_value() || *got == 0)
      break;
    const auto sv = e.name_view();
    if (e.type == platform::DirEntryType::Directory) {
      if (!valid_item_name(sv))
        continue;
      if (ndirs + nfiles == names.size()) {
        if (nfiles == 0)
          continue;
        --nfiles;
      }
      names[ndirs++].assign(sv);
    } else if (sv.size() > kSzmExt.size() && sv.ends_with(kSzmExt)) {
      const auto stem = sv_slice(sv, 0, sv.size() - kSzmExt.size());
      if (valid_item_name(stem) && ndirs + nfiles < names.size())
        names[names.size() - 1 - nfiles++].assign(stem);
    }
  }

  const auto by_name = [](const auto& a, const auto& b) { return ascii_less(a.view(), b.view()); };
  const auto files_begin = names.end() - static_cast<std::ptrdiff_t>(nfiles);
  std::sort(names.begin(), names.begin() + static_cast<std::ptrdiff_t>(ndirs), by_name);
  std::sort(files_begin, names.end(), by_name);
  std::move(files_begin, names.end(), names.begin() + static_cast<std::ptrdiff_t>(ndirs));
  folder_count_ = static_cast<i32>(ndirs);
  file_count_ = static_cast<i32>(ndirs + nfiles);
  return file_count_;
}

std::string_view MemfileFeature::file_name(i32 i) const noexcept {
  if (i < 0 || i >= file_count_)
    return {};
  return store().file_names[i].view();
}

bool MemfileFeature::browse_into(i32 i, platform::IFileSystem& fs) noexcept {
  if (i < 0 || i >= folder_count_)
    return false;
  const auto sub = store().file_names[i].view();
  const usize need = browsing_.size() + (browsing_.empty() ? 0 : 1) + sub.size();
  if (need >= kMemfileFolderLen)
    return false;
  if (!browsing_.empty())
    browsing_.push_back('/');
  browsing_.cat(sub);
  (void)list_files(fs);
  return true;
}

void MemfileFeature::browse_up(platform::IFileSystem& fs) noexcept {
  if (browsing_.empty())
    return;
  const auto sv = browsing_.view();
  const usize slash = sv.rfind('/');
  if (slash != std::string_view::npos)
    browsing_.assign(sv_slice(sv, 0, slash));
  else
    browsing_.clear();
  (void)list_files(fs);
}

void MemfileFeature::browse_top(platform::IFileSystem& fs) noexcept {
  browsing_.clear();
  (void)list_files(fs);
}

bool MemfileFeature::make_folder(std::string_view name, platform::IFileSystem& fs) noexcept {
  if (!valid_item_name(name)) {
    render::post_notice("no name: no folder made");
    return false;
  }
  (void)platform::ensure_dir_path(fs, kSzmDir);
  FixedString<256> path{};
  build_sd_path(path, name, {});
  if (!fs.create_dir(path.view()).has_value()) {
    render::post_notice("folder not made (see the log)");
    return false;
  }
  (void)list_files(fs);
  FixedString<48> nbuf{};
  nbuf.assign(name);
  render::post_noticef("folder made: %s", nbuf.c_str());
  return true;
}

bool MemfileFeature::delete_folder(platform::IFileSystem& fs) noexcept {
  if (browsing_.empty()) {
    render::post_notice("the top folder can't be deleted");
    return false;
  }
  FixedString<256> path{};
  build_sd_path(path, {}, {});
  if (!fs.delete_tree(path.view()).has_value()) {
    render::post_notice("folder not deleted (see the log)");
    return false;
  }
  browse_up(fs);
  render::post_notice("folder deleted");
  return true;
}

bool MemfileFeature::export_named(usize idx, std::string_view name,
                                  platform::IFileSystem& fs) noexcept {
  if (!valid_item_name(name)) {
    render::post_notice("a memfile needs a name to export");
    return false;
  }
  FixedString<256> path{};
  build_sd_path(path, name, kSzmExt);
  return export_slot(idx, fs, path.view(), name);
}

bool MemfileFeature::import_listed(i32 i, usize idx, platform::IFileSystem& fs) noexcept {
  if (i < folder_count_ || i >= file_count_)
    return false;
  FixedString<256> path{};
  build_sd_path(path, store().file_names[i].view(), kSzmExt);
  const bool ok = import_slot(idx, fs, path.view());
  if (ok) {
    render::post_noticef("%s imported to memfile %u", store().file_names[i].c_str(),
                         static_cast<unsigned>(idx + 1));
  }
  return ok;
}

bool MemfileFeature::delete_listed(i32 i, platform::IFileSystem& fs) noexcept {
  if (i < folder_count_ || i >= file_count_)
    return false;
  FixedString<48> deleted_name{};
  deleted_name.assign(store().file_names[i].view());
  FixedString<256> path{};
  build_sd_path(path, store().file_names[i].view(), kSzmExt);
  if (!fs.delete_file(path.view()).has_value()) {
    render::post_notice("memfile not deleted (see the log)");
    return false;
  }
  (void)list_files(fs);
  render::post_noticef("deleted %s", deleted_name.c_str());
  return true;
}

void MemfileFeature::rebuild_delete_page() noexcept {
  if (delete_page_id_ == 0xFFFFu)
    return;
  auto& ms = app::menu_system();
  auto* page = ms.page(delete_page_id_);
  if (!page)
    return;
  page->items.clear();

  static constinit FixedString<96> s_del_title{};
  s_del_title.clear();
  s_del_title.cat("delete memfiles");
  if (!browsing_.empty()) {
    s_del_title.cat("/", browsing_.view());
  }
  static constinit FixedString<96> s_del_counts{};
  s_del_counts.clear();
  const i32 n_files = file_count_ - folder_count_;
  s_del_counts.cat("and everything in it: ", n_files, n_files == 1 ? " memfile, " : " memfiles, ");
  s_del_counts.cat(folder_count_, folder_count_ == 1 ? " folder" : " folders");

  app::MenuBuilder b(ms, delete_page_id_);
  b.label(s_del_title.view(), true)
      .label(s_del_counts.view(), true)
      .label("this can't be undone", false)
      .end_group()
      .action("no",
              [this]() noexcept {
                render::post_notice("folder kept");
                app::menu_system().goto_page(browser_page_id_);
              })
      .hint("L: back to the folder, nothing deleted")
      .action("yes, delete folder",
              [this]() noexcept {
                (void)delete_folder(platform::sd_fs());
                rebuild_browser_page();
                app::menu_system().goto_page(browser_page_id_);
              })
      .hint("L: delete the folder and everything in it from the SD card");
  page->cursor = 3;  // default to "no"
  ms.refresh_page(delete_page_id_);
}

// new folder, export here and (in a subfolder) delete this folder.
void MemfileFeature::add_browser_actions(app::MenuBuilder& b, bool top) noexcept {
  b.action("new folder", [this]() noexcept {
    app::ui::open_text_input("folder name", "", kMemfileNameMax,
                             app::core_settings().system_keyboard, [this]() noexcept {
      const auto txt = app::ui::osk().text();
      if (!txt.empty()) {
        (void)make_folder(txt, platform::sd_fs());
        rebuild_browser_page();
      }
    });
  }).gfx_icon(render::gfx_icon::kFolderAdd)
      .hint("new folder: {bind_select} names a folder, made in this one");

  b.action("export here", [this]() noexcept {
    if (!store().slots[active_slot_].occupied) {
      render::post_notice("that memfile is empty");
      return;
    }
    const std::string_view def = store().slots[active_slot_].map.view();
    app::ui::open_text_input(
        "memfile name", def, kMemfileNameMax, app::core_settings().system_keyboard,
        [this]() noexcept {
          const auto txt = app::ui::osk().text();
          if (!txt.empty()) {
            (void)export_named(active_slot_, txt, platform::sd_fs());
            rebuild_browser_page();
          }
        });
  }).gfx_icon(render::gfx_icon::kSaveAdd)
      .hint("export here: {bind_select} names the selected slot's memfile, then writes it into this folder");

  if (!top && delete_page_id_ != 0xFFFFu) {
    b.action("delete this folder", [this]() noexcept {
      rebuild_delete_page();
      app::menu_system().goto_page(delete_page_id_);
    }).gfx_icon(render::gfx_icon::kFolderRemove)
        .hint("delete this folder: asks first, then deletes it and every memfile and folder in it");
  }
}

// One listed memfile: L imports it, d-left/right switches to delete.
void MemfileFeature::add_file_row(app::MenuBuilder& b, i32 i) noexcept {
  b.dynamic_value(
       store().file_names[i].view(),
       [this, i](StringSink& out) noexcept {
         if (armed_delete_ == i) {
           out.cat("press again: delete");
         } else if (armed_import_ == i) {
           out.cat("press again: replace");
         } else if (file_part_idx_ == i && file_part_ == 1) {
           out.cat("[delete]");
         } else {
           out.cat("import");
         }
       },
       true,
       [this, i]() noexcept {
         const bool del_mode = (file_part_idx_ == i && file_part_ == 1);
         if (del_mode) {
           armed_import_ = -1;
           if (armed_delete_ != i) {
             armed_delete_ = i;
             return;
           }
           armed_delete_ = -1;
           if (delete_listed(i, platform::sd_fs()))
             rebuild_browser_page();
           return;
         }
         armed_delete_ = -1;
         if (store().slots[active_slot_].occupied && armed_import_ != i) {
           armed_import_ = i;
           return;
         }
         armed_import_ = -1;
         if (import_listed(i, active_slot_, platform::sd_fs()))
           app::menu_system().goto_page(slot_page_id_);
       },
       [this, i](int delta) noexcept {
         if (file_part_idx_ != i) {
           file_part_idx_ = i;
           file_part_ = delta > 0 ? 1 : 0;
         } else {
           file_part_ = (file_part_ == 0) ? 1 : 0;
         }
         armed_import_ = -1;
         armed_delete_ = -1;
       })
      .indent(1)
      .gfx_icon(render::gfx_icon::kSave)
      .hint("{bind_select}: import or delete   d-left/right: switch import / delete");
}

// This folder's own row (named `folder`), its folders, then its memfiles.
void MemfileFeature::add_browser_entries(app::MenuBuilder& b, bool top,
                                         std::string_view folder) noexcept {
  // Current folder's own row (at top: memfiles; in subfolder: up a folder).
  b.action(folder, [this]() noexcept {
    if (browsing_.empty())
      return;
    browse_up(platform::sd_fs());
    rebuild_browser_page();
  }).gfx_icon(top ? render::gfx_icon::kFolder : render::gfx_icon::kFolderUp)
      .hint(top ? "sloperinaGZ/memfiles: the top folder"
                : "L: up a folder, to the one this is in");

  for (i32 i = 0; i < folder_count_; ++i) {
    b.action(store().file_names[i].view(), [this, i]() noexcept {
      if (browse_into(i, platform::sd_fs()))
        rebuild_browser_page();
    }).indent(1)
        .gfx_icon(render::gfx_icon::kFolder)
        .hint("L: open this folder");
  }

  for (i32 i = folder_count_; i < file_count_; ++i)
    add_file_row(b, i);

  if (file_count_ == 0) {
    b.label("(empty)", false).indent(1);
  }
}

void MemfileFeature::rebuild_browser_page() noexcept {
  if (browser_page_id_ == 0xFFFFu)
    return;
  auto& ms = app::menu_system();
  auto* page = ms.page(browser_page_id_);
  if (!page)
    return;
  const usize saved_cursor = page->cursor;
  page->items.clear();
  armed_import_ = -1;
  armed_delete_ = -1;
  file_part_idx_ = -1;
  file_part_ = 0;

  auto& fs = platform::sd_fs();
  (void)list_files(fs);

  const bool top = browsing_.empty();
  static constinit FixedString<96> s_path_label{};
  s_path_label.clear();
  s_path_label.cat("memfiles");
  if (!top) {
    s_path_label.cat("/", browsing_.view());
  }

  static constinit FixedString<96> s_slot_line{};
  s_slot_line.clear();
  s_slot_line.cat("slot ", static_cast<i64>(active_slot_ + 1));
  s_slot_line.cat(": select a file to import, export here writes it");

  static constinit FixedString<48> s_cur_folder{};
  s_cur_folder.clear();
  if (top) {
    s_cur_folder.cat("memfiles");
  } else {
    const auto sv = browsing_.view();
    const usize slash = sv.rfind('/');
    s_cur_folder.cat(slash == std::string_view::npos ? sv : sv_slice(sv, slash + 1));
  }

  app::MenuBuilder b(ms, browser_page_id_);
  b.label(s_path_label.view(), true);
  add_browser_actions(b, top);

  b.label(s_slot_line.view(), true);
  b.heading("files").end_group();

  add_browser_entries(b, top, s_cur_folder.view());
  b.end_group().back("return");
  ms.refresh_page(browser_page_id_);
  if (!page->items.empty())
    page->cursor = saved_cursor < page->items.size() ? saved_cursor : (page->items.size() - 1);
}

void MemfileFeature::on_menu(app::MenuBuilder& root) noexcept {
  static constexpr std::array<std::string_view, 5> kSlotChoiceLabels = {"1", "2", "3", "4", "5"};

  root.submenu("save / memfile management", [this](app::MenuBuilder& sm) {
    sm.submenu("memfiles", [this](app::MenuBuilder& m) {
      slot_page_id_ = m.page_id();
      // Bound to active_slot_ itself, so slot binds changing it show up here too.
      m.choice(
           "slot", [this]() noexcept { return static_cast<i32>(active_slot_); },
           [this](i32 i) noexcept { active_slot_ = static_cast<usize>(i); }, kSlotChoiceLabels)
          .hint("the memfile save, load, export and import use")
          .action("save memfile", [this]() noexcept { (void)save_slot(active_slot_); })
          .hint("L: keep the game data, map, time, Link and the camera (until the game is closed)")
          .action("load memfile",
                  [this]() noexcept {
                    if (load_slot(active_slot_))
                      app::menu_system().set_open(false);
                  })
          .hint("L: restore the memfile's game data, map, Link and camera")
          .submenu("import/export",
                   [this](app::MenuBuilder& fm) {
                     browser_page_id_ = fm.page_id();
                     delete_page_id_ = app::menu_system()
                                           .create_page("delete folder")
                                           .value_or(app::MenuBuilder::kNoPage);
                     fm.on_enter([this]() noexcept {
                       if (busy()) {
                         render::post_notice("memfile is busy");
                         app::menu_system().go_back();
                         return;
                       }
                       rebuild_browser_page();
                     });
                   })
          .gfx_icon(render::gfx_icon::kFolder)
          .hint("L: export to and import from sloperinaGZ/memfiles on the SD card, in folders")
          .setting_toggle("fast same-map", fast_reload_)
          .hint("same map and age: reset actors in place without a loading screen")
          .setting_toggle("session flags", session_)
          .hint("loads also restore what the game doesn't save: npc talks, minigames, things broken in a map")
          .setting_toggle("restore actors", actors_)
          .hint("loads also restore scene actors' positions, rotations, HP and dead/alive state")
          .back("return");
      for (usize i = 0; i < kMemfileSlots; ++i) {
        m.dynamic_value(
            "", [this, i](StringSink& out) noexcept { format_slot_text(i, out); }, false);
      }
      m.dynamic_value(
           "", [this](StringSink& out) noexcept { out.append(status_text()); }, false)
          .footer_rows(kMemfileSlots + 1);
    });
  });
}

}  // namespace gz::features

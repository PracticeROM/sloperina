#include "features/saves/memfile.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <string_view>

#include "app/binds.hpp"
#include "app/lang.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "app/ui/osk.hpp"
#include "core/string.hpp"
#include "platform/fs.hpp"
#include "platform/log.hpp"
#include "render/cpu_ui.hpp"

namespace gz::features {

namespace {

char lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

// Case-insensitive, as the SD card's names compare.
int compare_names(std::string_view a, std::string_view b) noexcept {
  usize i = 0;
  while (i < a.size() && i < b.size() && lower(a[i]) == lower(b[i]))
    i++;
  const u8 ca = i < a.size() ? static_cast<u8>(lower(a[i])) : 0;
  const u8 cb = i < b.size() ? static_cast<u8>(lower(b[i])) : 0;
  return static_cast<int>(ca) - static_cast<int>(cb);
}

// The name typed, as a file name: no characters the SD card can't hold, no spaces or dots at
// either end.
FixedString<kMemfileNameMax + 1> clean_file_name(std::string_view typed) noexcept {
  FixedString<kMemfileNameMax + 1> out{};
  usize i = 0;
  while (i < typed.size() && typed[i] == ' ')
    i++;
  usize n = 0;
  std::array<char, kMemfileNameMax> buf{};
  for (; i < typed.size() && typed[i] && n < kMemfileNameMax; i++) {
    const char c = typed[i];
    buf[n++] = (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' ||
                c == '|' || static_cast<u8>(c) < 0x20)
                   ? '_'
                   : c;
  }
  while (n > 0 && (buf[n - 1] == ' ' || buf[n - 1] == '.'))
    n--;
  out.assign(std::string_view(buf.data(), n));
  return out;
}

bool dir_exists(platform::IFileSystem& fs, std::string_view path) noexcept {
  return fs.open_scoped_dir(path, platform::OpenDirMode::All).has_value();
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

// The folder's folders first, then its .szm files (without the extension), each A to Z, as many
// as fit in the order the card lists them.
i32 MemfileFeature::list_files(platform::IFileSystem& fs) noexcept {
  file_count_ = 0;
  folder_count_ = 0;
  if (!fs.is_mounted())
    return 0;
  FixedString<256> dir{};
  build_sd_path(dir, {}, {});
  auto dh = fs.open_dir(dir.view(), platform::OpenDirMode::All);
  if (!dh.has_value())
    return 0;
  platform::ScopedDir guard(fs, *dh);

  auto& names = store().file_names;
  platform::DirEntry e{};
  while (file_count_ < static_cast<i32>(kMemfileFilesMax)) {
    auto got = fs.read_dir(guard.handle(), {&e, 1});
    if (!got.has_value() || *got != 1)
      break;
    auto name = e.name_view();
    const bool folder = e.type == platform::DirEntryType::Directory;
    if (folder) {
      if (name.size() > kMemfileNameMax)
        continue;
    } else if (e.type != platform::DirEntryType::File || name.size() <= kSzmExt.size() ||
               name.size() - kSzmExt.size() > kMemfileNameMax ||
               compare_names(sv_slice(name, name.size() - kSzmExt.size(), kSzmExt.size()), kSzmExt) != 0) {
      continue;
    } else {
      name = sv_slice(name, 0, name.size() - kSzmExt.size());
    }
    // Sorted as they come in: a folder among the folders (the list's start), a file among the files.
    const i32 lo = folder ? 0 : folder_count_;
    i32 i = folder ? folder_count_ : file_count_;
    for (i32 k = file_count_; k > i; k--)
      names[static_cast<usize>(k)] = names[static_cast<usize>(k - 1)];
    file_count_++;
    folder_count_ += folder ? 1 : 0;
    for (; i > lo && compare_names(names[static_cast<usize>(i - 1)].view(), name) > 0; i--)
      names[static_cast<usize>(i)] = names[static_cast<usize>(i - 1)];
    names[static_cast<usize>(i)].assign(name);
  }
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
  if (need >= kMemfileFolderLen) {
    render::post_notice("that folder is too deep to open here");
    return false;
  }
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

bool MemfileFeature::make_folder(std::string_view typed, platform::IFileSystem& fs) noexcept {
  if (!fs.is_mounted()) {
    render::post_notice("no SD card: no folder made");
    return false;
  }
  const auto name = clean_file_name(typed);
  if (name.empty()) {
    render::post_notice("no name: no folder made");
    return false;
  }
  if (browsing_.size() + 1 + name.size() >= kMemfileFolderLen) {
    render::post_notice("that folder would be too deep");
    return false;
  }
  FixedString<256> path{};
  build_sd_path(path, name.view(), {});
  if (dir_exists(fs, path.view())) {
    render::post_noticef("%s is already a folder here", name.c_str());
    return false;
  }
  (void)platform::ensure_dir_path(fs, kSzmDir);
  (void)fs.create_dir(path.view());
  if (!dir_exists(fs, path.view())) {
    platform::log_printf("memfiles: couldn't make the folder %s", path.c_str());
    render::post_notice("folder not made (see the log)");
    return false;
  }
  platform::log_printf("memfiles: made the folder %s", path.c_str());
  (void)list_files(fs);
  render::post_noticef("folder made: %s", name.c_str());
  return true;
}

bool MemfileFeature::delete_folder(platform::IFileSystem& fs) noexcept {
  if (browsing_.empty()) {
    render::post_notice("the top folder can't be deleted");
    return false;
  }
  if (!fs.is_mounted() || !fs.can_delete_tree()) {
    render::post_notice("no SD card: folder not deleted");
    return false;
  }
  FixedString<256> path{};
  build_sd_path(path, {}, {});
  if (!fs.delete_tree(path.view()).has_value()) {
    platform::log_printf("memfiles: couldn't delete the folder %s", path.c_str());
    render::post_notice("folder not deleted (see the log)");
    return false;
  }
  platform::log_printf("memfiles: deleted the folder %s", path.c_str());
  browse_up(fs);
  render::post_notice("folder deleted");
  return true;
}

bool MemfileFeature::export_named(usize idx, std::string_view typed, platform::IFileSystem& fs) noexcept {
  if (idx >= kMemfileSlots || !slot(idx).occupied || !slot(idx).save_buf) {
    render::post_notice("that memfile is empty");
    return false;
  }
  if (busy()) {
    render::post_notice("memfile is busy");
    return false;
  }
  if (!fs.is_mounted()) {
    render::post_notice("no SD card: memfiles can't be exported");
    return false;
  }
  const auto name = clean_file_name(typed);
  if (name.empty()) {
    render::post_notice("a memfile needs a name to export");
    return false;
  }
  FixedString<256> path{};
  build_sd_path(path, name.view(), kSzmExt);
  return export_slot(idx, fs, path.view(), name.view());
}

bool MemfileFeature::import_listed(i32 i, usize idx, platform::IFileSystem& fs) noexcept {
  if (i < folder_count_ || i >= file_count_ || idx >= kMemfileSlots)
    return false;
  if (busy()) {
    render::post_notice("memfile is busy");
    return false;
  }
  if (!fs.is_mounted()) {
    render::post_notice("no SD card: memfiles can't be imported");
    return false;
  }
  FixedString<256> path{};
  build_sd_path(path, store().file_names[i].view(), kSzmExt);
  const bool ok = import_slot(idx, fs, path.view());
  if (ok) {
    render::post_noticef("%s imported to memfile %d", store().file_names[i].c_str(), static_cast<int>(idx + 1));
  }
  return ok;
}

bool MemfileFeature::delete_listed(i32 i, platform::IFileSystem& fs) noexcept {
  if (i < folder_count_ || i >= file_count_)
    return false;
  if (!fs.is_mounted()) {
    render::post_notice("no SD card: memfile not deleted");
    return false;
  }
  FixedString<kMemfileNameMax + 1> deleted_name{};
  deleted_name.assign(store().file_names[i].view());
  FixedString<256> path{};
  build_sd_path(path, store().file_names[i].view(), kSzmExt);
  if (!fs.delete_file(path.view()).has_value()) {
    platform::log_printf("memfiles: couldn't delete %s", path.c_str());
    render::post_notice("memfile not deleted (see the log)");
    return false;
  }
  platform::log_printf("memfiles: deleted %s", path.c_str());
  render::post_noticef("deleted %s", deleted_name.c_str());
  (void)list_files(fs);
  return true;
}

namespace {

// The browser's buttons: new folder, export here and (in a folder) delete this folder.
enum MfButton : u8 { kMfNew, kMfExport, kMfDelete, kMfButtons };
constexpr std::array<std::string_view, kMfButtons> kMfButtonHints = {{
    "new folder: L names a folder, made in this one",
    "export here: L names the selected slot's memfile, then writes it into this folder",
    "delete this folder: asks first, then deletes it and every memfile and folder in it",
}};
constexpr std::array<u8, kMfButtons> kMfIcons = {
    {render::gfx_icon::kFolderAdd, render::gfx_icon::kSaveAdd, render::gfx_icon::kFolderRemove}};
constexpr char kWideRest = '\x03';  // the second cell of a two-cell icon
constinit std::array<MfButton, kMfButtons> g_mf_buttons{};
constinit usize g_n_mf_buttons = 0;
constinit std::array<std::string_view, kMfButtons> g_mf_hints{};

// A file's row: its name (L: import), then an x (L: delete).
enum MfFilePart : u8 { kMfPartImport, kMfPartDelete, kMfFileParts };
constexpr std::array<std::string_view, kMfFileParts> kMfFileHints = {{
    "L: read this file into the selected memfile slot",
    "delete this memfile: L, then L again to delete it from the SD card",
}};
// On the grid, so its x is in the same column on every row: "- <name, kMemfileNameMax wide> x".
constexpr i16 kMfNameCol = 2;  // after "- "
constexpr i16 kMfXCol = kMfNameCol + static_cast<i16>(kMemfileNameMax) + 1;
constexpr usize kMfDeleteNo = 4;  // the delete page's: three lines of warning, a blank, then no

constinit usize g_mf_first_entry = 0;  // the browser's row of its first folder or file

// "memfiles" or "memfiles/<folder>".
void memfile_path_text(std::string_view rel, StringSink& out) noexcept {
  out.cat("memfiles");  // not menu text
  if (!rel.empty())
    out.cat("/", rel);
}

// The browser's row now selected, and its part.
bool mf_selected(usize row, u8 part) noexcept {
  const auto* p = app::menu_system().page(app::menu_system().current_page());
  if (!p || p->cursor != row || row >= p->items.size())
    return false;
  const auto* bd = std::get_if<app::ButtonsData>(&p->items[row].data);
  return bd && bd->part == part;
}

}  // namespace

void MemfileFeature::rebuild_delete_page() noexcept {
  if (delete_page_id_ == 0xFFFFu)
    return;
  auto& ms = app::menu_system();
  auto* page = ms.page(delete_page_id_);
  if (!page)
    return;
  page->items.clear();
  app::MenuBuilder b(ms, delete_page_id_);
  for (int line = 0; line < 3; ++line) {
    b.dynamic_value("", [this, line](StringSink& out) noexcept {
      const i32 files = file_count_ - folder_count_;
      if (line == 0) {
        FixedString<kMemfileFolderLen + 16> where;
        auto ws = where.sink();
        memfile_path_text(browsing_.view(), ws);
        app::trf(out, "delete %s", where.c_str());
      } else if (line == 1) {
        app::trf(out, "and everything in it: %d memfile%s, %d folder%s (with what they hold)",
                 static_cast<int>(files), files == 1 ? "" : "s", static_cast<int>(folder_count_),
                 folder_count_ == 1 ? "" : "s");
      } else {
        out.cat(app::tr("this can't be undone"));
      }
    });
    if (auto* dv = std::get_if<app::DynamicValueData>(&page->items.back().data))
      dv->plain = true;
  }
  b.blank()
      .action("no, keep it",
              []() noexcept {
                render::post_notice("folder kept");
                app::menu_system().go_back();
              })
      .hint("L: back to the folder, nothing deleted")
      .log_label("")
      .action("yes, delete it",
              [this]() noexcept {
                // then up a folder, or (failed) still on it; its notice says which
                (void)delete_folder(platform::sd_fs());
                rebuild_browser_page();
                if (auto* p = app::menu_system().page(browser_page_id_))
                  p->cursor = 1;
                app::menu_system().go_back();
              })
      .hint("L: delete the folder and everything in it from the SD card")
      .log_label("");
  page->cursor = kMfDeleteNo;
  ms.refresh_page(delete_page_id_);
}

// new folder, export here and (in a folder) delete this folder, as gz's buttons in a row.
void MemfileFeature::add_browser_actions(app::MenuBuilder& b, bool top) noexcept {
  g_n_mf_buttons = 0;
  g_mf_buttons[g_n_mf_buttons++] = kMfNew;
  g_mf_buttons[g_n_mf_buttons++] = kMfExport;
  if (!top)
    g_mf_buttons[g_n_mf_buttons++] = kMfDelete;
  for (usize i = 0; i < g_n_mf_buttons; ++i)
    g_mf_hints[i] = kMfButtonHints[g_mf_buttons[i]];
  b.buttons(
       "", static_cast<u8>(g_n_mf_buttons),
       [this](int part) noexcept {
         switch (static_cast<usize>(part) < g_n_mf_buttons ? g_mf_buttons[static_cast<usize>(part)]
                                                           : kMfNew) {
           case kMfExport: {
             if (!store().slots[active_slot_].occupied) {
               render::post_notice("that memfile is empty");
               return;
             }
             const std::string_view def = store().slots[active_slot_].map.view();
             app::ui::open_text_input("memfile name", def, kMemfileNameMax,
                                      app::core_settings().system_keyboard, [this]() noexcept {
                                        if (export_named(active_slot_, app::ui::osk().text(),
                                                         platform::sd_fs()))
                                          rebuild_browser_page();  // the new file in the list
                                      });
             return;
           }
           case kMfDelete:
             rebuild_delete_page();
             app::menu_system().goto_page(delete_page_id_);
             return;
           default:
             app::ui::open_text_input("folder name", "", kMemfileNameMax,
                                      app::core_settings().system_keyboard, [this]() noexcept {
                                        if (make_folder(app::ui::osk().text(), platform::sd_fs()))
                                          rebuild_browser_page();
                                      });
             return;
         }
       },
       [](StringSink& out) noexcept {
         for (usize i = 0; i < g_n_mf_buttons; ++i) {
           if (i)
             out.push_back(' ');
           out.push_back(static_cast<char>(kMfIcons[g_mf_buttons[i]]));
           out.push_back(kWideRest);
         }
       })
      .part_hints(std::span<const std::string_view>(g_mf_hints.data(), g_n_mf_buttons))
      .item_cursor([](const app::MenuItem& it, i16& start, i16& len) noexcept {
        const auto* bd = std::get_if<app::ButtonsData>(&it.data);
        start = static_cast<i16>(3 * (bd ? bd->part : 0));  // each two cells and a space
        len = 2;
        return true;
      })
      .grid()  // the icons on gz's grid, so the cursor's columns are theirs
      .hint(g_mf_hints[0])
      .log_label("");
  if (auto* p = app::menu_system().page(b.page_id()); p && !p->items.empty())
    if (auto* bd = std::get_if<app::ButtonsData>(&p->items.back().data))
      bd->part = kMfExport;  // on export here
}

// One listed memfile: its name (L: import, L again if the slot is used) and an x (L, L again:
// delete it); either armed shows "L again: ..." in the name's place.
void MemfileFeature::add_file_row(app::MenuBuilder& b, i32 i) noexcept {
  b.buttons(
       "", kMfFileParts,
       [this, i](int part) noexcept {
         if (part != kMfPartDelete) {
           armed_delete_ = -1;
           if (store().slots[active_slot_].occupied && armed_import_ != i) {
             armed_import_ = i;
             return;
           }
           armed_import_ = -1;
           if (import_listed(i, active_slot_, platform::sd_fs()))
             app::menu_system().go_back();  // to the memfiles
           return;
         }
         armed_import_ = -1;
         if (armed_delete_ != i) {
           armed_delete_ = i;
           return;
         }
         armed_delete_ = -1;
         auto& ms = app::menu_system();
         const usize selected = ms.page(browser_page_id_) ? ms.page(browser_page_id_)->cursor : 0;
         if (delete_listed(i, platform::sd_fs())) {
           rebuild_browser_page();
           // the cursor where the file was: on the next one, or the one before at the end
           if (auto* pg = ms.page(browser_page_id_); pg && pg->items.size() >= 2)
             pg->cursor = selected < pg->items.size() - 1 ? selected : pg->items.size() - 2;
           ms.refresh_page(browser_page_id_);
         }
       },
       [this, i](StringSink& out) noexcept {
         const usize row = g_mf_first_entry + static_cast<usize>(i);
         if (armed_import_ == i && !mf_selected(row, kMfPartImport))
           armed_import_ = -1;  // the cursor moved off it
         if (armed_delete_ == i && !mf_selected(row, kMfPartDelete))
           armed_delete_ = -1;
         const std::string_view armed = armed_import_ == i   ? "L again: replace"
                                        : armed_delete_ == i ? "L again: delete"
                                                             : std::string_view{};
         FixedString<96> name;
         auto ns = name.sink();
         if (armed.empty())
           ns.cat(store().file_names[i].view());
         else
           app::binds().expand(app::tr(armed), ns);
         std::array<char, 128> buf{};
         constexpr int kW = static_cast<int>(kMemfileNameMax);
         const int n = std::snprintf(buf.data(), buf.size(), "- %-*.*s %c", kW, kW, name.c_str(),
                                     render::gfx_icon::kRemove);
         if (n > 0) {
           const usize len = static_cast<usize>(n) < buf.size() ? static_cast<usize>(n) : buf.size() - 1;
           out.append({buf.data(), len});
         }
       })
      .part_hints(kMfFileHints, false, true)  // on its name, never straight onto the x from above
      .item_cursor([](const app::MenuItem& it, i16& start, i16& len) noexcept {
        const auto* bd = std::get_if<app::ButtonsData>(&it.data);
        if (bd && bd->part == kMfPartDelete) {
          start = kMfXCol;
          len = 1;
          return true;
        }
        // the name, without the padding after it
        FixedString<160> line;
        auto ls = line.sink();
        app::MenuSystem::item_line(it, ls);
        i16 n = kMfNameCol + static_cast<i16>(kMemfileNameMax);
        while (n > kMfNameCol &&
               (static_cast<usize>(n) > line.size() || line.view()[static_cast<usize>(n) - 1] == ' '))
          --n;
        start = 0;
        len = n;
        return true;
      })
      .grid()  // a character a cell: the x in one column
      .indent(1)  // under the folder's own row
      .hint(kMfFileHints[kMfPartImport])
      .log_label("");
}

// This folder's own row (named `folder`: L goes up a folder), its folders, then its memfiles.
void MemfileFeature::add_browser_entries(app::MenuBuilder& b, bool top,
                                         std::string_view folder) noexcept {
  static constinit FixedString<48> s_folder{};
  s_folder.assign(folder);
  b.dynamic_value("",
       [](StringSink& out) noexcept { out.cat(s_folder.view()); }, true,
       [this]() noexcept {
         if (browsing_.empty())
           return;
         browse_up(platform::sd_fs());
         rebuild_browser_page();
       })
      .gfx_icon(top ? render::gfx_icon::kFolder : render::gfx_icon::kFolderUp)
      .hint(top ? "sloperinaGZ/memfiles: the top folder" : "L: up a folder, to the one this is in")
      .log_label("");
  if (const auto* p = app::menu_system().page(b.page_id()))
    g_mf_first_entry = p->items.size();
  for (i32 i = 0; i < folder_count_; ++i) {
    b.dynamic_value("",
         [this, i](StringSink& out) noexcept { out.cat(store().file_names[i].view()); }, true,
         [this, i]() noexcept {
           if (browse_into(i, platform::sd_fs())) {
             rebuild_browser_page();
             if (auto* p = app::menu_system().page(browser_page_id_))
               p->cursor = 4;  // the folder's own row: L again goes back up
             app::menu_system().refresh_page(browser_page_id_);
           }
         })
        .indent(1)
        .gfx_icon(render::gfx_icon::kFolder)
        .hint("L: open this folder")
        .log_label("");
  }
  for (i32 i = folder_count_; i < file_count_; ++i)
    add_file_row(b, i);
  if (file_count_ == 0)
    b.label("(empty)").indent(1);
}

// The folder looked at: where it is; what to do with it; then it and what's in it, as a tree.
void MemfileFeature::rebuild_browser_page() noexcept {
  if (browser_page_id_ == 0xFFFFu)
    return;
  auto& ms = app::menu_system();
  auto* page = ms.page(browser_page_id_);
  if (!page)
    return;
  page->items.clear();
  armed_import_ = -1;
  armed_delete_ = -1;
  (void)list_files(platform::sd_fs());

  const bool top = browsing_.empty();
  static constinit FixedString<kMemfileFolderLen + 16> s_path{};
  s_path.clear();
  {
    auto ps = s_path.sink();
    memfile_path_text(browsing_.view(), ps);
  }
  FixedString<48> folder;
  if (top) {
    folder.assign("memfiles");  // not menu text
  } else {
    const auto sv = browsing_.view();
    const usize slash = sv.rfind('/');
    folder.assign(slash == std::string_view::npos ? sv : sv_slice(sv, slash + 1));
  }

  app::MenuBuilder b(ms, browser_page_id_);
  b.label(s_path.view(), true);
  add_browser_actions(b, top);
  b.dynamic_value("", [this](StringSink& out) noexcept {
    app::trf(out, "slot %d: L on a file imports it, export here writes it",
             static_cast<int>(active_slot_ + 1));
  });
  if (auto* dv = std::get_if<app::DynamicValueData>(&page->items.back().data))
    dv->plain = true;
  b.heading("files").end_group();
  add_browser_entries(b, top, folder.view());
  b.back("return");
  // the folder's path, its buttons, the slot line, the rule and the folder's own row stay at the
  // top and its return at the bottom; what's in it scrolls between
  b.pinned(5, 1);
  page->scroll = 0;
  ms.refresh_page(browser_page_id_);
}

void MemfileFeature::on_menu(app::MenuBuilder& root) noexcept {
  static constexpr std::array<std::string_view, 5> kSlotChoiceLabels = {"1", "2", "3", "4", "5"};

  root.submenu("save / memfile management", [this](app::MenuBuilder& sm) {
    sm.submenu("memfiles", [this](app::MenuBuilder& m) {
      slot_page_id_ = m.page_id();
      browser_page_id_ =
          app::menu_system().create_page("import/export").value_or(app::MenuBuilder::kNoPage);
      delete_page_id_ =
          app::menu_system().create_page("delete this folder?").value_or(app::MenuBuilder::kNoPage);
      // Bound to active_slot_ itself, so slot binds changing it show up here too.
      m.choice(
           "slot", [this]() noexcept { return static_cast<i32>(active_slot_); },
           [this](i32 i) noexcept { active_slot_ = static_cast<usize>(i); }, kSlotChoiceLabels)
          .hint("the memfile save, load, export and import use")
          .log_label("memfile slot:")
          .action("save memfile", [this]() noexcept { (void)save_slot(active_slot_); })
          .hint("L: keep the game data, map, time, Link and the camera (until the game is closed)")
          .action("load memfile",
                  [this]() noexcept {
                    if (load_slot(active_slot_))
                      app::menu_system().set_open(false);
                  })
          .hint("L: restore the memfile's game data, map, Link and camera")
          .action("import/export",
                  [this]() noexcept {
                    if (busy()) {
                      render::post_notice("memfile is busy");
                      return;
                    }
                    // the folder last looked at (sloperinaGZ/memfiles to start with)
                    rebuild_browser_page();
                    auto& ms = app::menu_system();
                    if (auto* p = ms.page(browser_page_id_))
                      p->cursor = 1;
                    ms.refresh_page(browser_page_id_);
                    ms.goto_page(browser_page_id_);
                  })
          .gfx_icon(render::gfx_icon::kFolder)
          .hint("L: export to and import from sloperinaGZ/memfiles on the SD card, in folders")
          .setting_toggle("fast same-map", fast_reload_)
          .hint("same map and age: reset actors in place without a loading screen")
          .log_label("memfile fast same-map:")
          .setting_toggle("session flags", session_)
          .hint("loads also restore what the game doesn't save: npc talks, minigames, things broken in a map")
          .log_label("memfile session flags:")
          .setting_toggle("restore actors", actors_)
          .hint("loads also restore scene actors' positions, rotations, HP and dead/alive state")
          .log_label("memfile restore actors:")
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

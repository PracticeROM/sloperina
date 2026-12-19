#include "app/remote_menu.hpp"

#include <algorithm>
#include <limits>
#include <variant>

#include "app/binds.hpp"
#include "app/lang.hpp"
#include "app/menu_path.hpp"
#include "app/menu_rows.hpp"
#include "app/remote_args.hpp"
#include "app/ui/menu.hpp"
#include "app/ui/osk.hpp"
#include "core/containers.hpp"
#include "render/game_image.hpp"

namespace gz::app::remote {

namespace {

// A named value row that steps (with on_change) and starts with a whole number ("-" while unknown) is a
// number to a script, set by stepping it there. Rows that step through parts or lines (a watch, a
// memory row, a filter) aren't.
bool is_number_row(const MenuItem& it, const DynamicValueData& dv) noexcept {
  if (!dv.on_change || !dv.format || it.label.empty())
    return false;
  FixedString<80> shown;
  auto s = shown.sink();
  dv.format(s);
  std::string_view text = shown.view();
  if (text == "-")
    return true;
  if (text.starts_with('-'))
    text.remove_prefix(1);
  usize n = 0;
  while (n < text.size() && text[n] >= '0' && text[n] <= '9')
    ++n;
  return n > 0 && (n == text.size() || text[n] == ' ');  // "12", "5 / 9"
}

std::optional<i32> number_row_value(const DynamicValueData& dv) noexcept {
  FixedString<80> shown;
  auto s = shown.sink();
  dv.format(s);
  const std::string_view text = shown.view();
  usize n = text.starts_with('-') ? 1 : 0;
  while (n < text.size() && text[n] >= '0' && text[n] <= '9')
    ++n;
  return parse_int(sv_slice(text, 0, n));
}

std::string_view kind_name(const MenuItem& it) noexcept {
  return std::visit(Overloaded{
                        [](const SubmenuData&) -> std::string_view { return "menu"; },
                        [](const ActionData&) -> std::string_view { return "action"; },
                        [](const ToggleData&) -> std::string_view { return "check"; },
                        [](const ChoiceData&) -> std::string_view { return "option"; },
                        [](const IntRangeData&) -> std::string_view { return "number"; },
                        [](const BackData&) -> std::string_view { return "back"; },
                        [](const BindData&) -> std::string_view { return "action"; },
                        [](const NumberData&) -> std::string_view { return "number"; },
                        [](const ButtonsData&) -> std::string_view { return "action"; },
                        [&it](const DynamicValueData& dv) -> std::string_view {
                          return is_number_row(it, dv) ? "number" : dv.selectable ? "action" : "text";
                        },
                        [](const auto&) -> std::string_view { return "text"; },
                    },
                    it.data);
}

// A label as the menu shows it: translated, its binds' buttons in place of their {key}.
void shown_label(const MenuItem& it, StringSink& out) noexcept {
  FixedString<160> text;
  auto ts = text.sink();
  binds().expand(tr(it.label), ts);
  plain_name(text.view(), out);
}

void choice_name(const ChoiceData& ch, i32 index, StringSink& out) noexcept {
  if (index >= 0 && static_cast<usize>(index) < ch.options.size())
    plain_name(ch.options[static_cast<usize>(index)], out);
}

// "on", "2 (medium)", "150", a read-only line's text; nothing for an action or a menu.
void item_value(const MenuItem& it, StringSink& out) noexcept {
  std::visit(Overloaded{
                 [&](const ToggleData& t) noexcept {
                   if (t.has_binding())
                     out.cat(t.read() ? "on" : "off");
                 },
                 [&](const ChoiceData& ch) noexcept {
                   if (!ch.has_binding())
                     return;
                   const i32 idx = ch.read_index();
                   out.cat(idx, " (");
                   choice_name(ch, idx, out);
                   out.push_back(')');
                 },
                 [&](const IntRangeData& ir) noexcept {
                   if (ir.ptr)
                     out.cat(*ir.ptr);
                 },
                 [&](const NumberData& nd) noexcept {
                   if (!nd.get)
                     return;
                   if (const i32 v = nd.get(); v == kNumUnknown)
                     out.cat("unknown");
                   else
                     out.cat(v);
                 },
                 [&](const ButtonsData& b) noexcept {
                   if (!b.text)
                     return;
                   FixedString<160> shown;
                   auto s = shown.sink();
                   b.text(s);
                   plain_name(shown.view(), out);
                 },
                 [&](const HeadingData&) noexcept { shown_label(it, out); },
                 [&](const LabelData&) noexcept { shown_label(it, out); },
                 [&](const BindData& bd) noexcept {
                   if (!bd.valid())
                     return;
                   FixedString<80> shown("< ");
                   shown.cat(format_bind(bd.bind()).view(), " >");
                   plain_name(shown.view(), out);
                 },
                 [&](const DynamicValueData& dv) noexcept {
                   if (!dv.format)
                     return;
                   if (is_number_row(it, dv)) {
                     if (const auto v = number_row_value(dv); v.has_value())
                       out.cat(*v);
                     else
                       out.cat("unknown");
                     return;
                   }
                   FixedString<80> shown;
                   auto s = shown.sink();
                   dv.format(s);
                   plain_name(shown.view(), out);
                 },
                 [](const auto&) noexcept {},
             },
             it.data);
}

std::string_view assign(MenuItem& it, std::string_view value) noexcept {
  const auto number = parse_int(value);
  return std::visit(
      Overloaded{
          [&](ToggleData& t) noexcept -> std::string_view {
            const bool on = iequals(value, "on") || iequals(value, "true") ||
                            iequals(value, "yes") || (number && *number == 1);
            const bool off = iequals(value, "off") || iequals(value, "false") ||
                             iequals(value, "no") || (number && *number == 0);
            if (!t.has_binding() || (!on && !off))
              return "a checkbox: on or off";
            t.write(on);
            t.on_change();
            return {};
          },
          [&](ChoiceData& ch) noexcept -> std::string_view {
            if (!ch.has_binding())
              return "can't be changed";
            i32 choice = number ? *number : -1;
            const auto wanted = plain_label(value);
            for (usize i = 0; choice < 0 && i < ch.options.size(); ++i) {
              if (iequals(plain_label(ch.options[i]).view(), wanted.view()))
                choice = static_cast<i32>(i);
            }
            if (choice < 0 || static_cast<usize>(choice) >= ch.options.size())
              return "not one of its choices (get shows the current one, by number and name)";
            ch.write_index(choice);
            ch.on_change();
            return {};
          },
          [&](IntRangeData& ir) noexcept -> std::string_view {
            if (!ir.ptr || !number)
              return "a number";
            if (*number < ir.min_val || *number > ir.max_val)
              return "out of its range";
            *ir.ptr = *number;
            ir.on_change();
            return {};
          },
          [&](NumberData& nd) noexcept -> std::string_view {
            if (!nd.set || !number)
              return "a number";
            const i32 max = nd.max ? nd.max() : std::numeric_limits<i32>::max();
            if (*number < nd.min_val || (max != kNumUnknown && *number > max))
              return "out of its range";
            nd.set(*number);
            return {};
          },
          [&](DynamicValueData& dv) noexcept -> std::string_view {
            if (!is_number_row(it, dv))
              return "not something with a value: do chooses it";
            if (!number)
              return "a number";
            const auto now = number_row_value(dv);
            if (!now)
              return "can't be changed";
            if (*number != *now)
              dv.on_change(*number - *now);
            return {};
          },
          [](auto&) noexcept -> std::string_view {
            return "not something with a value: do chooses it";
          },
      },
      it.data);
}

bool fail(StringSink& out, std::string_view verb, std::string_view problem) noexcept {
  return reply_err(out, verb, ": ", problem);
}

void kind_and_value(const MenuItem& it, StringSink& out, bool always_eq) noexcept {
  FixedString<160> value;
  auto vs = value.sink();
  item_value(it, vs);
  out.cat(kind_name(it));
  if (always_eq || !value.empty()) {
    out.cat(" = ", value.view());
  }
  out.push_back('\n');
}

void list_page(const MenuPage& page, StringSink& out) noexcept {
  for (usize i = 0; i < page.items.size(); ++i) {
    const MenuItem& it = page.items[i];
    out.cat("| @", i, ' ', kind_name(it), ' ');
    if (!std::holds_alternative<LabelData>(it.data))
      plain_name(it.label, out);
    FixedString<160> value;
    auto vs = value.sink();
    item_value(it, vs);
    if (!value.empty()) {
      out.cat(" = ", value.view());
    }
    out.push_back('\n');
  }
  out.cat(page.items.size(), " items in ");
  out.cat(page.title.empty() ? std::string_view("the menu") : page.title, '\n');
}

// The game's picture of the item is drawn (its own, or an option's choices'): not lost.
bool picture_shown(const MenuItem& it) noexcept {
  if (it.icon == render::GamePic::None)
    return false;
  if (!render::game_image_lost(it.icon))
    return true;
  if (const auto* ch = std::get_if<ChoiceData>(&it.data)) {
    for (const render::GamePic pic : ch->choice_icons)
      if (pic != render::GamePic::None && !render::game_image_lost(pic))
        return true;
  }
  return false;
}

// An item's line as the menu draws it: the label with its binds' buttons, then its value
// ("name >", a checkbox's box, "name  < choice >", "name  < 150 > / 999"). The game's pictures
// before some labels are left out.
void item_line(const MenuItem& it, StringSink& out) noexcept {
  FixedString<160> label;
  auto ls = label.sink();
  // the game's picture of the item before its label (0x0E, then 0x81 + its number)
  render::GamePic pic = it.icon;
  if (const auto* ch = std::get_if<ChoiceData>(&it.data);
      ch && pic != render::GamePic::None && !ch->choice_icons.empty()) {
    const i32 idx = ch->has_binding() ? ch->read_index() : -1;
    if (idx >= 0 && static_cast<usize>(idx) < ch->choice_icons.size())
      pic = ch->choice_icons[static_cast<usize>(idx)];
  }
  if (picture_shown(it)) {
    const i32 number = std::max(static_cast<i32>(pic) - 1, 0);
    ls.push_back('\x0E');
    ls.push_back(static_cast<char>(0x81 + number));
    ls.push_back(' ');
  }
  binds().expand(tr(it.label), ls);
  // gz's icon before the whole line, two cells for a folder or a floppy
  if (it.gfx_icon != 0) {
    const u8 k = it.gfx_icon;
    out.push_back(static_cast<char>(k));
    if (k == render::gfx_icon::kFolder || (k >= render::gfx_icon::kFolderAdd && k <= render::gfx_icon::kSaveAdd))
      out.push_back('\x03');
    out.push_back(' ');
  }
  std::visit(Overloaded{
                 [&](const SubmenuData&) noexcept { out.cat(label.view(), " >"); },
                 [&](const ToggleData& t) noexcept {
                   out.push_back(t.has_binding() && t.read() ? '\x02' : '\x01');
                   out.cat('\x03', label.view());
                   if (t.text) {  // the label in 13 columns, then the value
                     for (usize k = label.size(); k < 13; ++k)
                       out.push_back(' ');
                     out.push_back(' ');
                     t.text(out);
                   }
                 },
                 [&](const ChoiceData& ch) noexcept {
                   const i32 idx = ch.has_binding() ? ch.read_index() : -1;
                   out.cat(label.view(), "  < ");
                   if (idx >= 0 && static_cast<usize>(idx) < ch.options.size())
                     out.cat(tr(ch.options[static_cast<usize>(idx)]));
                   else
                     out.cat('-');
                   out.cat(" >");
                 },
                 [&](const IntRangeData& ir) noexcept {
                   out.cat(label.view(), "  < ");
                   if (ir.ptr)
                     out.cat(*ir.ptr, " > / ", ir.max_val);
                   else
                     out.cat("- >");
                 },
                 [&](const DynamicValueData& dv) noexcept {
                   FixedString<80> shown;
                   auto s = shown.sink();
                   if (dv.format)
                     dv.format(s);
                   if (is_number_row(it, dv))
                     out.cat(label.view(), "  < ", shown.empty() ? std::string_view("-") : shown.view(), " >");
                   else if (label.empty())
                     out.cat(shown.view());
                   else
                     out.cat(label.view(), "  ", shown.view());
                 },
                 [&](const NumberData& nd) noexcept {
                   const i32 v = nd.get ? nd.get() : kNumUnknown;
                   out.cat(label.view(), "  < ");
                   if (v == kNumUnknown)
                     out.cat('-');
                   else if (nd.format)
                     nd.format(v, out);
                   else
                     out.cat(v);
                   out.cat(" >");
                   const i32 max = nd.max ? nd.max() : kNumUnknown;
                   if (max != kNumUnknown && v != kNumUnknown && !nd.format)
                     out.cat(" / ", max);
                 },
                 [&](const ButtonsData& b) noexcept {
                   if (b.text)
                     b.text(out);
                   else
                     out.cat(label.view());
                 },
                 [&](const ActionData& a) noexcept {
                   out.cat(label.view());
                   if (a.text) {
                     out.cat("  ");
                     a.text(out);
                   }
                 },
                 [&](const BindData& bd) noexcept {
                   out.cat(label.view(), "  < ");
                   if (bd.valid())
                     out.cat(format_bind(bd.bind()).view());
                   out.cat(" >");
                 },
                 [&](const auto&) noexcept { out.cat(label.view()); },
             },
             it.data);
}

// "menu open path=[a/b] cursor=@n kind=k editing=0|1 line=[the item's line]", or "menu closed".
void menu_line(StringSink& out) noexcept {
  auto& ms = menu_system();
  if (!ms.is_open()) {
    out.cat("menu closed\n");
    return;
  }
  out.cat("menu open path=[");
  const auto stack = ms.page_stack();
  for (usize i = 1; i < stack.size(); ++i) {
    if (i > 1)
      out.push_back('/');
    if (const MenuPage* p = ms.page(stack[i]))
      out.cat(p->title);
  }
  if (const auto& k = ui::osk(); k.active()) {  // the keyboard: a page over the one it came from
    out.cat(stack.size() > 1 ? "/" : "", k.title(), "] cursor=@", k.row(), " kind=", k.on_return() ? "back" : "action",
            " editing=0 line=[");
    k.row_line(out);
    out.cat("]\n");
    return;
  }
  const MenuPage* p = ms.page(ms.current_page());
  const MenuItem* it = p && p->cursor < p->items.size() ? &p->items[p->cursor] : nullptr;
  out.cat("] cursor=@", p ? p->cursor : 0, " kind=", it ? kind_name(*it) : std::string_view("-"));
  out.cat(" editing=", ms.editing() ? 1 : 0, " line=[");
  if (it)
    item_line(*it, out);
  out.cat("]\n");
}

}  // namespace

bool menu_path_value(std::string_view path, StringSink& out) noexcept {
  MenuTarget t;
  FixedString<200> problem;
  auto ps = problem.sink();
  const MenuItem* it = resolve_menu_item(path, t, ps);
  if (!it)
    return false;
  item_value(*it, out);
  return true;
}

namespace {

bool verb_do(std::string_view args, StringSink& out) noexcept {
  MenuTarget t;
  FixedString<200> problem;
  auto ps = problem.sink();
  MenuItem* it = resolve_menu_item(args, t, ps);
  if (!it)
    return fail(out, "do", problem.view());
  MenuItem item = *it;  // run from a copy: the action may build its page again over it
  if (const auto p = choose_menu_item(item); !p.empty())
    return fail(out, "do", p);
  const MenuItem* now = t.item();
  kind_and_value(now ? *now : item, out, false);
  return true;
}

bool verb_set(std::string_view args, StringSink& out) noexcept {
  MenuTarget t;
  FixedString<200> problem;
  auto ps = problem.sink();
  const usize eq = args.find('=');
  if (eq == std::string_view::npos)
    return fail(out, "set", "<menu path> = <value>");
  MenuItem* it = resolve_menu_item(trim_ascii(sv_slice(args, 0, eq)), t, ps);
  if (!it)
    return fail(out, "set", problem.view());
  MenuItem item = *it;  // run from a copy: the setter may build its page again over it
  if (const auto p = assign(item, trim_ascii(sv_slice(args, eq + 1))); !p.empty())
    return fail(out, "set", p);
  const MenuItem* now = t.item();
  kind_and_value(now ? *now : item, out, true);
  return true;
}

bool verb_get(std::string_view args, StringSink& out) noexcept {
  MenuTarget t;
  FixedString<200> problem;
  auto ps = problem.sink();
  const MenuItem* it = resolve_menu_item(args, t, ps);
  if (!it)
    return fail(out, "get", problem.view());
  kind_and_value(*it, out, true);
  return true;
}

bool verb_list(std::string_view args, StringSink& out) noexcept {
  auto& ms = menu_system();
  MenuTarget t;
  FixedString<200> problem;
  auto ps = problem.sink();
  if (!resolve_menu_path(args, t, ps))
    return fail(out, "list", problem.view());
  const MenuPage* page = t.page();
  if (const MenuItem* it = t.item()) {
    const auto* sm = std::get_if<SubmenuData>(&it->data);
    if (!sm)
      return fail(out, "list", "not a menu");
    page = ms.page(sm->target_page);
  }
  if (!page)
    return fail(out, "list", "not a menu");
  list_page(*page, out);
  return true;
}

bool verb_open(std::string_view args, StringSink& out) noexcept {
  auto& ms = menu_system();
  MenuTarget t;
  FixedString<200> problem;
  auto ps = problem.sink();
  if (!resolve_menu_path(args, t, ps))
    return fail(out, "open", problem.view());
  const MenuItem* it = t.item();
  const auto* sm = it ? std::get_if<SubmenuData>(&it->data) : nullptr;
  if (sm && !t.chain.full())
    t.chain.push_back(sm->target_page);
  ms.open_chain(t.chain.span());
  MenuPage* page = ms.page(ms.current_page());
  if (it && !sm && page)
    ms.show_item(static_cast<usize>(t.index));  // on that row, a line of text too
  out.cat("open ", page ? page->title : std::string_view("?"), '\n');
  return true;
}

// "menu": where the menu on screen is, and the item under the cursor.
// The path of the row a script names, as the menu writes it ("~/x", "@7", "name#1" made plain); false,
// with why in `out`, if it names no row that can be added.
bool addable_path(std::string_view verb, std::string_view text, FixedString<kRowPathMax>& path,
                  StringSink& out) noexcept {
  MenuTarget t;
  FixedString<200> problem;
  auto ps = problem.sink();
  const MenuItem* it = resolve_menu_item(text, t, ps);
  if (!it)
    return fail(out, verb, problem.view());
  if (const auto why = menu_item_runnable(*it); !why.empty())
    return fail(out, verb, why);
  path.clear();
  auto pk = path.sink();
  if (!menu_chain_path(t.chain.span(), static_cast<usize>(t.index), pk))  // as the menu writes it
    return fail(out, verb, "no path from the top menu");
  return true;
}

// The menu row added for `path`; -1 if none is.
int added_row(std::string_view path) noexcept {
  const int r = binds().row_for_path(path);
  return r >= 0 && binds().row_path(static_cast<usize>(r)) == path ? r : -1;
}

// The menu row added for the row a script names: by the menu's own path when it names a row now, else
// as written (a row that's gone); -1 if none is.
int added_row_named(std::string_view text) noexcept {
  MenuTarget t;
  FixedString<200> problem;
  auto ps = problem.sink();
  if (resolve_menu_item(text, t, ps)) {
    FixedString<kRowPathMax> path;
    auto pk = path.sink();
    if (menu_chain_path(t.chain.span(), static_cast<usize>(t.index), pk))
      return added_row(path.view());
  }
  return added_row(plain_path(text).view());
}

void row_line(usize r, StringSink& out) noexcept {
  out.cat("row ", r + 1, " = ", format_bind(binds().row_bind(r), false).view(), "  ", binds().row_path(r), '\n');
}

// addrow <path>: the row added to rebind commands (unbound), as "add menu rows to rebind" does.
bool verb_addrow(std::string_view args, StringSink& out) noexcept {
  FixedString<kRowPathMax> path;
  if (!addable_path("addrow", args, path, out))
    return false;
  int r = added_row(path.view());
  if (r < 0) {
    r = binds().row_for_path(path.view());
    if (r < 0)
      return fail(out, "addrow", "every menu row of rebind commands is in use");
    binds().set_row(static_cast<usize>(r), kBindNone, path.view());
    sync_rebind_page();
  }
  row_line(static_cast<usize>(r), out);
  return true;
}

// droprow <path>: the row taken off rebind commands.
bool verb_droprow(std::string_view args, StringSink& out) noexcept {
  const int r = added_row_named(args);
  if (r < 0)
    return fail(out, "droprow", "not in rebind commands");
  binds().set_row(static_cast<usize>(r), kBindNone, {});
  sync_rebind_page();
  out.cat("row ", r + 1, " taken off\n");
  return true;
}

// bindrow <path> = <buttons>: an added row's buttons (unbound too), as L on it in rebind commands.
bool verb_bindrow(std::string_view args, StringSink& out) noexcept {
  const usize eq = args.find('=');
  if (eq == std::string_view::npos)
    return fail(out, "bindrow", "bindrow <menu path> = <buttons> (or unbound)");
  const auto keys = parse_bind(sv_slice(args, eq + 1));
  if (!keys)
    return fail(out, "bindrow", "buttons: names with + between (R + d-up), or unbound");
  const int r = added_row_named(sv_slice(args, 0, eq));
  if (r < 0)
    return fail(out, "bindrow", "not in rebind commands (addrow adds it)");
  const FixedString<kRowPathMax> path(binds().row_path(static_cast<usize>(r)));
  binds().set_row(static_cast<usize>(r), *keys, path.view());
  sync_rebind_page();
  row_line(static_cast<usize>(r), out);
  return true;
}

// rowbinds: the rows added to rebind commands, "| row <n> = <buttons>  <path>".
bool verb_rowbinds(std::string_view /*args*/, StringSink& out) noexcept {
  const auto& bm = binds();
  usize used = 0;
  for (usize r = 0; r < kRowBindCount; ++r) {
    if (bm.row_path(r).empty())
      continue;
    out.cat("| ");
    row_line(r, out);
    ++used;
  }
  out.cat(used, " of ", kRowBindCount, " menu rows in rebind commands\n");
  return true;
}

bool verb_menu(std::string_view /*args*/, StringSink& out) noexcept {
  menu_line(out);
  return true;
}

}  // namespace

std::span<const RemoteVerb> menu_verbs() noexcept {
  static constexpr std::array<RemoteVerb, 10> kVerbs{{
    {"do", verb_do},
    {"set", verb_set},
    {"get", verb_get},
    {"list", verb_list},
    {"open", verb_open},
    {"menu", verb_menu},
    {"addrow", verb_addrow},
    {"droprow", verb_droprow},
    {"bindrow", verb_bindrow},
    {"rowbinds", verb_rowbinds},
  }};
  return kVerbs;
}

}  // namespace gz::app::remote

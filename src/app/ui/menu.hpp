#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <variant>

#include "app/binds.hpp"
#include "core/containers.hpp"
#include "core/string.hpp"
#include "core/types.hpp"
#include "render/cpu_ui.hpp"
#include "render/game_image.hpp"

namespace gz::app {

inline constexpr usize kMaxMenuPages = 256;
inline constexpr usize kMaxItemsPerPage = 64;
// Page items come in chunks of kMenuChunkItems from one pool of kMenuChunks shared by every page.
inline constexpr usize kMenuChunkItems = 8;
inline constexpr usize kMenuChunks = 512;
inline constexpr usize kMaxMenuDepth = 8;

// Zero-heap, trivially-copyable small-buffer callable for MenuBuilder actions & callbacks.
//
// The callable is placement-new'd into `storage_` (beginning its lifetime) and reached through
// std::launder. Copying a SmallFn copies the byte array, which implicitly creates the (trivially
// copyable, implicit-lifetime) callable in the copy, so SmallFn itself stays trivially copyable and
// can sit inside the MenuItemPayload variant.
template <typename Sig, usize MaxSize = 24>
class SmallFn;

template <typename R, typename... Args, usize MaxSize>
class SmallFn<R(Args...), MaxSize> {
  static constexpr usize kAlign = 8;

 public:
  constexpr SmallFn() noexcept = default;
  constexpr SmallFn(std::nullptr_t) noexcept {}

  template <typename F>
    requires(!std::same_as<std::decay_t<F>, SmallFn> &&
             !std::same_as<std::decay_t<F>, std::nullptr_t> &&
             std::is_trivially_copyable_v<std::decay_t<F>> &&
             std::is_trivially_destructible_v<std::decay_t<F>> &&
             sizeof(std::decay_t<F>) <= MaxSize && alignof(std::decay_t<F>) <= kAlign &&
             std::is_invocable_r_v<R, const std::decay_t<F>&, Args...>)
  SmallFn(F fn) noexcept {
    using Fn = std::decay_t<F>;
    ::new (static_cast<void*>(storage_)) Fn(fn);
    invoke_ = [](const std::byte* buf, Args... args) noexcept -> R {
      const Fn& f = *std::launder(reinterpret_cast<const Fn*>(buf));
      return static_cast<R>(f(static_cast<Args&&>(args)...));
    };
  }

  constexpr explicit operator bool() const noexcept { return invoke_ != nullptr; }
  R operator()(Args... args) const noexcept {
    if (invoke_)
      return invoke_(storage_, static_cast<Args&&>(args)...);
    if constexpr (!std::is_void_v<R>)
      return R{};
  }

 private:
  alignas(kAlign) std::byte storage_[MaxSize]{};
  R (*invoke_)(const std::byte*, Args...) noexcept = nullptr;
};

template <usize MaxSize = 24>
using SmallAction = SmallFn<void(), MaxSize>;

static_assert(std::is_trivially_copyable_v<SmallAction<>>);

struct LabelData {
  bool plain = false;  // true = normal white, false = dim
};
struct HeadingData {};
struct SubmenuData {
  u16 target_page = 0;
};
struct ToggleData {
  bool* ptr = nullptr;
  SmallAction<> on_change{};
  SmallFn<bool(), 16> get{};
  SmallFn<void(bool), 16> set{};

  bool has_binding() const noexcept { return ptr != nullptr || (bool(get) && bool(set)); }
  bool read() const noexcept { return ptr ? *ptr : get(); }
  void write(bool on) const noexcept {
    if (ptr)
      *ptr = on;
    else
      set(on);
  }
};
struct IntRangeData {
  i32* ptr = nullptr;
  i32 min_val = 0;
  i32 max_val = 0;
  i32 step = 1;
  bool wrap = true;
  i32 big_step = 10;
  SmallAction<> on_change{};
  SmallAction<> on_fill{};
  void (*format)(i32 val, StringSink& out) noexcept = nullptr;
};
struct ActionData {
  SmallAction<> fn{};
};
struct BackData {};
struct BindData {
  Command cmd = Command::Count;
};
struct ChoiceData {
  i32* ptr = nullptr;
  std::span<const std::string_view> options{};
  std::span<const render::GamePic> choice_icons{};
  SmallAction<> on_change{};
  SmallFn<i32(), 8> get{};
  SmallFn<void(i32), 8> set{};

  bool has_binding() const noexcept { return ptr != nullptr || (bool(get) && bool(set)); }
  i32 read_index() const noexcept { return ptr ? *ptr : (get ? get() : 0); }
  void write_index(i32 v) const noexcept {
    if (ptr)
      *ptr = v;
    else if (set)
      set(v);
  }
};
struct DynamicValueData {
  SmallFn<void(StringSink&)> format{};
  bool selectable = false;
  bool plain = false;
  // L activates the row when pressed, even with on_change set.
  bool activate_on_press = false;
  // While selected on a grid row: sets the cursor to `len` characters from `start` of the row's
  // text and returns true, or returns false for the usual cursor.
  bool (*cursor)(i16& start, i16& len) noexcept = nullptr;
  SmallAction<> on_activate{};
  SmallFn<void(int)> on_change{};
};

using MenuItemPayload = std::variant<LabelData, HeadingData, SubmenuData, ToggleData, IntRangeData,
                                     ActionData, BackData, BindData, ChoiceData, DynamicValueData>;

// Under -fno-exceptions a non-trivial alternative makes std::visit emit the
// valueless_by_exception -> abort() path (rejected by the lib/imports.txt link check).
static_assert(std::is_trivially_copyable_v<MenuItemPayload> &&
              std::is_trivially_destructible_v<MenuItemPayload>);

struct MenuItem {
  std::string_view label{};
  std::string_view hint{};
  u8 indent = 0;
  u8 gfx_icon = 0;
  bool grid = false;
  u8 squeeze_from = 0;
  render::GamePic icon = render::GamePic::None;
  MenuItemPayload data = LabelData{};
};

// A page's items, held in chunks of the shared item pool.
class MenuItems {
 public:
  template <typename Item>
  class Iter {
   public:
    Item& operator*() const noexcept { return (*items_)[i_]; }
    Iter& operator++() noexcept {
      ++i_;
      return *this;
    }
    bool operator==(const Iter& o) const noexcept { return i_ == o.i_; }

   private:
    friend class MenuItems;
    using Owner = std::conditional_t<std::is_const_v<Item>, const MenuItems, MenuItems>;
    Iter(Owner* items, usize i) noexcept : items_(items), i_(i) {}
    Owner* items_;
    usize i_;
  };

  usize size() const noexcept { return count_; }
  bool empty() const noexcept { return count_ == 0; }
  // At kMaxItemsPerPage, or the next item needs a chunk and the pool has none left.
  bool full() const noexcept;
  MenuItem& operator[](usize i) noexcept;
  const MenuItem& operator[](usize i) const noexcept;
  MenuItem& back() noexcept { return (*this)[count_ - 1]; }
  bool push_back(const MenuItem& it) noexcept;
  // Empties the page, giving its chunks back to the pool.
  void clear() noexcept;
  // Empties the pool, for when every page is dropped.
  static void reset_pool() noexcept;

  Iter<MenuItem> begin() noexcept { return {this, 0}; }
  Iter<MenuItem> end() noexcept { return {this, count_}; }
  Iter<const MenuItem> begin() const noexcept { return {this, 0}; }
  Iter<const MenuItem> end() const noexcept { return {this, count_}; }

 private:
  std::array<u16, kMaxItemsPerPage / kMenuChunkItems> chunks_{};  // pool chunk + 1, 0 for none
  u16 count_ = 0;
};

struct MenuPage {
  std::string_view title{};
  MenuItems items{};
  SmallAction<> on_enter{};
  usize cursor = 0;
  usize scroll = 0;
  usize pinned = 0;
  usize pinned_end = 0;
  usize footer = 0;
};

// Modal per-frame input handler for a row being edited in place; returns false to stop editing.
using MenuEditFn = SmallFn<bool(u32 held, u32 pressed, u32 fired), 24>;

class MenuBuilder;

class MenuSystem {
 public:
  constexpr MenuSystem() noexcept = default;

  void reset() noexcept;
  // nullopt once all kMaxMenuPages are in use.
  std::optional<u16> create_page(std::string_view title) noexcept;
  MenuPage* page(u16 id) noexcept;
  // Clears `page_id`'s items and repopulates them through `build`, keeping the cursor in range
  // (for dynamic pages such as SD browsers that are rebuilt on entry).
  void rebuild_page(u16 page_id, SmallFn<void(MenuBuilder&)> build) noexcept;
  void finalize_pages() noexcept;

  bool is_open() const noexcept { return open_; }
  void set_open(bool o) noexcept;
  void toggle_open() noexcept { set_open(!open_); }

  void set_visible_rows(usize rows) noexcept;
  void goto_page(u16 page_id) noexcept;
  // Opens the menu on `page_id` alone: return or B closes the menu.
  void open_alone(u16 page_id) noexcept;
  void refresh_page(u16 page_id) noexcept;

  void start_edit(MenuEditFn fn, std::string_view hint, bool alone = false) noexcept;
  void stop_edit() noexcept;

  void handle_input(u32 fired, bool select_pressed, bool back_pressed) noexcept;
  // Leaves the page on screen for the one under it (closes the menu at the top).
  void go_back() noexcept;
  void handle_binds(BindManager& bm, u32 held, u32 pressed) noexcept;
  void render(render::TextPanel& out, i32 scale) const noexcept;

  u16 root_page() const noexcept { return 0; }
  u16 current_page() const noexcept { return stack_.empty() ? 0 : stack_.back(); }
  // The pages from the root to the one on screen.
  std::span<const u16> page_stack() const noexcept { return stack_.span(); }
  bool editing() const noexcept { return bool(edit_fn_); }
  // Opens the menu on the last page of `chain` (root first), return going back through the rest.
  void open_chain(std::span<const u16> chain) noexcept;
  // As the return button: up a page, closing the menu from the root.
  void back() noexcept { go_back(); }

 private:
  static bool is_selectable(const MenuItem& it) noexcept {
    if (std::holds_alternative<LabelData>(it.data) ||
        std::holds_alternative<HeadingData>(it.data)) {
      return false;
    }
    if (const auto* dv = std::get_if<DynamicValueData>(&it.data))
      return dv->selectable;
    return true;
  }

  // Rows of a page split into pinned-top / scrolled / pinned-bottom bands and how many scrolled
  // rows fit on screen.
  struct ScrollLayout {
    usize list_end = 0;
    usize scroll_start = 0;
    usize scroll_end = 0;
    usize scroll_count = 0;
    usize avail = 1;
  };
  ScrollLayout compute_scroll_layout(const MenuPage& p) const noexcept;

  void ensure_valid_cursor(MenuPage& p) noexcept;
  void update_scroll(MenuPage& p) noexcept;
  void move_cursor(int delta) noexcept;
  void adjust_item(int delta, bool big = false) noexcept;
  void activate_item() noexcept;

  static constexpr usize kDefaultVisibleRows = 16;
  usize effective_visible_rows() const noexcept {
    return visible_rows_ != 0 ? visible_rows_ : kDefaultVisibleRows;
  }

  FixedVec<MenuPage, kMaxMenuPages> pages_{};
  FixedVec<u16, kMaxMenuDepth> stack_{};
  bool open_ = false;
  usize visible_rows_ = 0;  // 0 -> kDefaultVisibleRows (keeps g_menu in .bss)
  mutable i8 nav_dir_ = 0;
  bool select_held_ = false;
  bool select_used_as_mod_ = false;
  MenuEditFn edit_fn_{};
  std::string_view edit_hint_{};
  bool edit_alone_ = false;
};

MenuSystem& menu_system() noexcept;

}  // namespace gz::app

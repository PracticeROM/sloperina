#include <cassert>
#include <cstdio>
#include <string_view>

#include "app/settings.hpp"
#include "core/string.hpp"
#include "features/views/airwall.hpp"
#include "features/views/hitview.hpp"
#include "features/views/interactview.hpp"
#include "render/overlay3d.hpp"

using namespace gz;
using namespace gz::render;

namespace {

// A line whose first end's x tells which it is.
f32 id_of(const OverlayLine& l) { return l.a.x; }

void line_id(Overlay3D& ov, f32 id) { ov.line({id, 0.0f, 0.0f}, {id, 1.0f, 0.0f}, 0xFFFFFFFFu); }

// A settings file holding only hitbox_styles and hitbox_collectables.
class HitStyleLoader final : public app::SettingsVisitor {
 public:
  HitStyleLoader(std::string_view styles, std::string_view pickup) : styles_(styles), pickup_(pickup) {}
  bool is_loading() const noexcept override { return true; }
  std::optional<std::string_view> read(std::string_view key) const noexcept override {
    if (key == "hitbox_styles")
      return styles_;
    if (key == "hitbox_collectables")
      return pickup_;
    return std::nullopt;
  }
  void write(std::string_view, std::string_view) noexcept override {}

 private:
  std::string_view styles_, pickup_;
};

}  // namespace

int main() {
  // 1. Lines drawn as `last` (the air walls) make way for the others' when the list is full, the
  //    farthest (last added) first, and end up behind them.
  {
    static Overlay3DList list{};
    list.clear();
    Overlay3D ov(list);
    ov.set_hit(false);
    for (int i = 0; i < 10; ++i)  // a feature before the walls
      line_id(ov, 1000.0f + static_cast<f32>(i));
    ov.set_hit(false);
    ov.set_last(true);
    const int walls = static_cast<int>(kMaxOverlayLines) - 10;
    for (int i = 0; i < walls; ++i)  // the walls fill the rest, nearest first
      line_id(ov, static_cast<f32>(i));
    line_id(ov, -1.0f);  // past the end: dropped
    ov.set_last(false);
    assert(list.lines.size() == kMaxOverlayLines);
    ov.set_hit(false);
    for (int i = 0; i < 5; ++i)  // a later feature (void out): takes the farthest walls' places
      line_id(ov, 2000.0f + static_cast<f32>(i));
    ov.set_hit(false);
    assert(list.lines.size() == kMaxOverlayLines);
    for (int i = 0; i < 10; ++i)
      assert(id_of(list.lines[static_cast<usize>(i)]) == 1000.0f + static_cast<f32>(i));
    for (int i = 0; i < 5; ++i)
      assert(id_of(list.lines[static_cast<usize>(10 + i)]) == 2000.0f + static_cast<f32>(i));
    for (int i = 0; i < walls - 5; ++i)
      assert(id_of(list.lines[static_cast<usize>(15 + i)]) == static_cast<f32>(i));
  }

  // 2. With room to spare nothing is dropped, and the later features' lines still come first.
  {
    static Overlay3DList list{};
    list.clear();
    Overlay3D ov(list);
    ov.set_hit(false);
    line_id(ov, 1.0f);
    ov.set_hit(false);
    ov.set_last(true);
    line_id(ov, 10.0f);
    line_id(ov, 11.0f);
    ov.set_last(false);
    ov.set_hit(false);
    line_id(ov, 2.0f);
    ov.set_hit(false);
    line_id(ov, 3.0f);
    ov.set_hit(false);
    assert(list.lines.size() == 5);
    const f32 want[] = {1.0f, 2.0f, 3.0f, 10.0f, 11.0f};
    for (usize i = 0; i < 5; ++i)
      assert(id_of(list.lines[i]) == want[i]);
  }

  // 3. Lines added before the list filled keep their order ahead of those that took walls' places.
  {
    static Overlay3DList list{};
    list.clear();
    Overlay3D ov(list);
    ov.set_hit(false);
    ov.set_last(true);
    const int walls = static_cast<int>(kMaxOverlayLines) - 2;
    for (int i = 0; i < walls; ++i)
      line_id(ov, static_cast<f32>(i));
    ov.set_last(false);
    ov.set_hit(false);
    for (int i = 0; i < 6; ++i)  // two fit, four take walls' places
      line_id(ov, 5000.0f + static_cast<f32>(i));
    ov.set_hit(false);
    for (int i = 0; i < 6; ++i)
      assert(id_of(list.lines[static_cast<usize>(i)]) == 5000.0f + static_cast<f32>(i));
    for (int i = 0; i < walls - 4; ++i)
      assert(id_of(list.lines[static_cast<usize>(6 + i)]) == static_cast<f32>(i));
  }

  // 4. The faces have room for every feature's own budget at once (0.0.18's).
  static_assert(kMaxOverlayTris == 960 + 160 + 1200 + 900 + 2400 + 384);

  // 5. A hitbox style out of range in the settings file is read as fill.
  {
    auto& hv = features::hitview_feature();
    HitStyleLoader bad("255", "5");  // every part 3: fill
    hv.on_settings(bad);
    for (const i32 st : hv.style)
      assert(st == features::kHitFill);
    HitStyleLoader neg("0", "-1");
    hv.on_settings(neg);
    for (usize p = 0; p < features::kHitPickup; ++p)
      assert(hv.style[p] == features::kHitOff);
    assert(hv.style[features::kHitPickup] == features::kHitFill);
    HitStyleLoader outline("85", "1");  // 0b01'01'01'01
    hv.on_settings(outline);
    for (const i32 st : hv.style)
      assert(st == features::kHitOutline);
  }

  // 6. Remote replies with no game: doortimer takes the first word and fails with an error, hitlist
  //    ends with its count, the air wall text says there are no walls.
  {
    FixedString<512> text;
    auto out = text.sink();
    assert(!features::interactview_feature().remote_doortimer("Obj_Door_A_01 extra", out));
    assert(text.view() == "err: doortimer: none named Obj_Door_A_01\n");
    text.clear();
    out = text.sink();
    assert(features::hitview_feature().remote_hitlist("", out));
    assert(text.view() == "hitlist: 0\n");
    text.clear();
    out = text.sink();
    features::airwall_feature().link_text(out);
    assert(text.view() == "no walls here");
  }

  std::puts("test_views: ok");
  return 0;
}

#include <cassert>
#include <cstdio>
#include <iterator>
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

// A camera whose picture holds x and y within +-10000, z from 0 on.
Mat44 test_camera() {
  Mat44 m{};
  m.m[0][0] = 1e-4f;
  m.m[1][1] = 1e-4f;
  return m;
}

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
  // 1. The air walls' lines make way for the others' when the list is full, the farthest (last
  //    added) first, and end up behind them.
  {
    static Overlay3DList list{};
    list.clear();
    Overlay3D ov(list);
    ov.set_camera(test_camera());
    ov.set_hit(false);
    ov.set_source(OverlaySource::Placer);
    for (int i = 0; i < 10; ++i)  // a feature before the walls
      line_id(ov, 1000.0f + static_cast<f32>(i));
    ov.set_hit(false);
    ov.set_source(OverlaySource::Walls);
    const int walls = static_cast<int>(kMaxOverlayLines) - 10;
    for (int i = 0; i < walls; ++i)  // the walls fill the rest, nearest first
      line_id(ov, static_cast<f32>(i));
    line_id(ov, -1.0f);  // past the end: dropped
    assert(list.lines.size() == kMaxOverlayLines);
    ov.set_hit(false);
    ov.set_source(OverlaySource::VoidMap);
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

  // 2. The features draw in the registry's order (placer, hookshot, guards, interaction ranges,
  //    hitboxes, void out, save position, respawn points, trail, markers) and the list holds
  //    0.0.18's: placer, save position, respawn points, markers, trail, hookshot, void out, guards,
  //    interaction ranges, hitboxes, walls.
  {
    static Overlay3DList list{};
    list.clear();
    Overlay3D ov(list);
    ov.set_camera(test_camera());
    const auto draw = [&](OverlaySource src, f32 id, bool hit = false) {
      ov.set_hit(hit);
      ov.set_source(src);
      line_id(ov, id);
      line_id(ov, id + 0.5f);
    };
    draw(OverlaySource::Placer, 1.0f);
    ov.set_hit(false);  // the hookshot sets no source
    line_id(ov, 6.0f);
    draw(OverlaySource::Walls, 11.0f);
    draw(OverlaySource::Guards, 8.0f);
    draw(OverlaySource::Interact, 9.0f);
    draw(OverlaySource::Hitboxes, 10.0f, true);
    draw(OverlaySource::VoidMap, 7.0f);
    draw(OverlaySource::SavePos, 2.0f);
    draw(OverlaySource::Respawn, 3.0f);
    draw(OverlaySource::Trail, 5.0f);
    draw(OverlaySource::Markers, 4.0f);
    ov.set_hit(false);
    const f32 want[] = {1, 1.5f, 2, 2.5f, 3, 3.5f, 4, 4.5f, 5, 5.5f, 6, 7, 7.5f, 8, 8.5f, 9, 9.5f,
                        10, 10.5f, 11, 11.5f};
    assert(list.lines.size() == std::size(want));
    for (usize i = 0; i < std::size(want); ++i)
      assert(id_of(list.lines[i]) == want[i]);
    assert(list.lines[17].hit && !list.lines[16].hit && !list.lines[19].hit);
  }

  // 3. Lines added before the list filled keep their order ahead of those that took walls' places,
  //    and when the list is full a later feature's lines are cut, not an earlier one's: hitboxes
  //    drawn before void out lose their places to it.
  {
    static Overlay3DList list{};
    list.clear();
    Overlay3D ov(list);
    ov.set_camera(test_camera());
    ov.set_hit(false);
    ov.set_source(OverlaySource::Walls);
    const int walls = static_cast<int>(kMaxOverlayLines) - 2;
    for (int i = 0; i < walls; ++i)
      line_id(ov, static_cast<f32>(i));
    ov.set_hit(false);
    ov.set_source(OverlaySource::Hitboxes);
    for (int i = 0; i < 6; ++i)  // two fit, four take walls' places
      line_id(ov, 5000.0f + static_cast<f32>(i));
    ov.set_hit(false);
    for (int i = 0; i < 6; ++i)
      assert(id_of(list.lines[static_cast<usize>(i)]) == 5000.0f + static_cast<f32>(i));
    for (int i = 0; i < walls - 4; ++i)
      assert(id_of(list.lines[static_cast<usize>(6 + i)]) == static_cast<f32>(i));
    ov.set_source(OverlaySource::VoidMap);
    for (int i = 0; i < static_cast<int>(kMaxOverlayLines); ++i)  // fills the whole list
      line_id(ov, -1000.0f - static_cast<f32>(i) * 0.25f);
    ov.set_source(OverlaySource::Guards);
    line_id(ov, 4000.0f);  // no room left before it
    ov.set_hit(false);
    assert(list.lines.size() == kMaxOverlayLines);
    for (usize i = 0; i < kMaxOverlayLines; ++i)
      assert(list.lines[i].rank == static_cast<u8>(OverlaySource::VoidMap));
    assert(id_of(list.lines[kMaxOverlayLines - 1]) ==
           -1000.0f - static_cast<f32>(kMaxOverlayLines - 1) * 0.25f);
  }

  // 3b. Only lines on the picture take a place: behind the camera or off its sides they are left
  //     out; one that crosses the near plane or the picture's edge is kept. No camera: no lines.
  {
    static Overlay3DList list{};
    list.clear();
    Overlay3D ov(list);
    ov.line({0, 0, 0}, {1, 0, 0}, 0xFFFFFFFFu);
    assert(list.lines.empty());
    ov.set_camera(test_camera());
    ov.set_hit(false);
    ov.line({20000, 0, 0}, {30000, 0, 0}, 0xFFFFFFFFu);    // right of the picture
    ov.line({-20000, 0, 0}, {-20000, 5, 0}, 0xFFFFFFFFu);  // left of it
    ov.line({0, 0, -2}, {1, 0, -1}, 0xFFFFFFFFu);          // behind the near plane
    assert(list.lines.empty());
    ov.line({-20000, 0, 0}, {20000, 0, 0}, 0xFFFFFFFFu);  // across it
    ov.line({0, 0, -1}, {0, 0, 1}, 0xFFFFFFFFu);          // through the near plane
    assert(list.lines.size() == 2);
    Mat44 persp{};  // w = z: ahead of the camera only past 0.05
    persp.m[3][2] = 1.0f;
    persp.m[3][3] = 0.0f;
    ov.set_camera(persp);
    ov.line({0, 0, 0.01f}, {0, 0, 0.04f}, 0xFFFFFFFFu);
    assert(list.lines.size() == 2);
    ov.line({0, 0, 0.01f}, {0, 0, 0.06f}, 0xFFFFFFFFu);
    assert(list.lines.size() == 3);
  }

  // 3c. A void area whose outline began once the list was full gets no faces; one that began
  //     before keeps them, as 0.0.18's walls stop at the full list.
  {
    static Overlay3DList list{};
    list.clear();
    Overlay3D ov(list);
    ov.set_camera(test_camera());
    ov.set_hit(false);
    ov.set_source(OverlaySource::Walls);
    const int per_area = 100;
    for (int area = 0; area < 30; ++area) {  // 3000 lines: the list fills during area 20
      ov.begin_group();
      for (int i = 0; i < per_area; ++i)
        line_id(ov, static_cast<f32>(area * per_area + i));
      ov.tri({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, static_cast<u32>(area));
    }
    ov.set_hit(false);
    assert(list.tris.size() == 21);
    ov.set_source(OverlaySource::Guards);
    for (int i = 0; i < 450; ++i)  // takes the place of areas 15 (in part) to 20's lines
      line_id(ov, -1.0f - static_cast<f32>(i));
    ov.tri({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, 1000u);
    ov.set_hit(false);
    assert(list.lines.size() == kMaxOverlayLines);
    assert(list.tris.size() == 17);
    assert(list.tris[0].rgba == 1000u);
    for (u32 i = 1; i < 17; ++i)
      assert(list.tris[i].rgba == i - 1);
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

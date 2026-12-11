#include <cassert>
#include <cstdio>
#include <cstring>

#include "app/binds.hpp"
#include "app/job_queue.hpp"
#include "app/lang.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "app/ui/osk.hpp"
#include "fakes/fake_fs.hpp"
#include "render/cpu_ui.hpp"
#include "render/nvn_types.hpp"

using namespace gz;
using namespace gz::app;

int main() {
  // 1. Settings round-trip via FakeFileSystem.
  test::FakeFileSystem fs;
  core_settings().menu_scale = 3;
  core_settings().frame_advance = true;
  binds().set_mask(Command::MenuOpen, btn::L | btn::R);

  assert(save_settings(fs).has_value());
  const auto saved = fs.read_text(kSettingsPath);
  assert(saved.find("menu_scale=3") != std::string::npos);
  assert(saved.find("frame_advance=1") != std::string::npos);

  // Reset and reload.
  core_settings().menu_scale = 1;
  core_settings().frame_advance = false;
  binds().reset_defaults();
  assert(load_settings(fs).has_value());
  assert(core_settings().menu_scale == 3);
  assert(core_settings().frame_advance == true);
  assert(binds().mask(Command::MenuOpen) == (btn::L | btn::R));

  // 2. Declarative MenuBuilder + navigation + CPU rasterizer across NVN formats.
  auto& ms = menu_system();
  ms.reset();
  bool flag = false;
  i32 num = 2;
  MenuBuilder root(ms, ms.root_page());
  root.toggle("test toggle", flag).int_range("scale", num, 1, 3, 1);

  ms.set_open(true);
  ms.handle_input(0, true, false);  // toggle item 0
  assert(flag == true);
  ms.handle_input(btn::DDown, false, false);
  ms.handle_input(btn::DRight, false, false);
  assert(num == 3);

  render::TextPanel panel{};
  ms.render(panel, 2);
  assert(panel.visible && panel.cols > 0 && panel.rows > 0);

  std::vector<u8> pixels(1024 * 1024 * 8, 0);
  for (int fmt : {render::kNvnFmtRgba8, render::kNvnFmtRgba8Srgb, render::kNvnFmtRgb10A2, render::kNvnFmtRgba16F}) {
    auto sz = render::rasterize_panel(panel, fmt, pixels.data(), pixels.size());
    assert(sz.w > 0 && sz.h > 0);
  }
  // Unsupported format rejected cleanly.
  auto bad = render::rasterize_panel(panel, 999, pixels.data(), pixels.size());
  assert(bad.w == 0 && bad.h == 0);

  // 3. Keyed JobQueue deduplication, multi-step execution & cancellation.
  JobQueue jq;
  const JobKey k1 = make_job_key(1, 0x42);
  const JobKey k2 = make_job_key(1, 0x99);
  static int ran_arg = 0;
  ran_arg = 0;
  auto step_fn = [](JobState& st) noexcept -> JobStatus {
    ran_arg = static_cast<int>(st.args[0]);
    return st.step >= 1 ? JobStatus::Done : JobStatus::Continue;
  };
  assert(jq.submit(k1, step_fn, {10, 0, 0, 0}));
  assert(jq.submit(k1, step_fn, {20, 0, 0, 0}));  // replaces k1
  assert(jq.size() == 1 && jq.is_pending(k1));
  assert(jq.submit(k2, step_fn, {30, 0, 0, 0}));
  assert(jq.cancel(k2) && !jq.is_pending(k2));
  jq.tick();
  assert(ran_arg == 20 && jq.is_pending(k1));
  jq.tick();
  assert(jq.empty());
  // A job re-submitting its own key restarts from step 0 with the new args; one cancelling
  // itself is gone, and neither disturbs the job queued behind it.
  static JobQueue* self_jq = nullptr;
  self_jq = &jq;
  auto resubmit_fn = [](JobState& st) noexcept -> JobStatus {
    ran_arg = static_cast<int>(st.args[0]);
    if (st.args[0] == 1)
      (void)self_jq->submit(make_job_key(1, 0x42), +[](JobState& s) noexcept -> JobStatus {
        ran_arg = static_cast<int>(s.args[0] + s.step);
        return s.step >= 1 ? JobStatus::Done : JobStatus::Continue;
      }, {100, 0, 0, 0});
    else
      (void)self_jq->cancel(make_job_key(1, 0x99));
    return JobStatus::Done;
  };
  assert(jq.submit(k1, resubmit_fn, {1, 0, 0, 0}));
  assert(jq.submit(k2, resubmit_fn, {2, 0, 0, 0}));
  jq.tick();  // k1 replaced itself: not erased by its own Done
  assert(ran_arg == 1 && jq.is_pending(k1) && jq.is_pending(k2));
  jq.tick();
  assert(ran_arg == 100 && jq.is_pending(k1));
  jq.tick();
  assert(ran_arg == 101 && !jq.is_pending(k1) && jq.is_pending(k2));
  jq.tick();  // k2 cancels itself: the queue is left empty rather than erasing another job
  assert(ran_arg == 2 && jq.empty());

  // 4. LangTable JSON loading, Latin-1 folding & format-specifier safety.
  static LangTable lt;  // 48 KiB slot table: keep it off the stack, as the real one is in .bss
  char flat[] = R"({"hello":"caf\u00e9","fmt %d":"val %d","bad %d":"val %s"})";
  assert(lt.load_json(flat));
  assert(lt.translate("hello") == "cafe");
  assert(lt.translate_fmt("fmt %d") == "val %d");
  assert(lt.translate_fmt("bad %d") == "bad %d");  // rejected unsafe format mismatch
  // lang/template.json layout: nested "strings" object, untranslated "" entries, UTF-8 & escapes.
  char nested[] =
      "{\n  \"language\": \"fran\xC3\xA7\x61is\",\n  \"strings\": {\n"
      "    \"untranslated\": \"\",\n"
      "    \"tab\": \"a\\tb\\rc\",\n"
      "    \"euro\": \"\xE2\x82\xAC" "5\",\n"
      "    \"quote\": \"say \\\"hi\\\"\"\n  }\n}\n";
  assert(lt.load_json(nested));
  assert(lt.language_name() == "francais");
  assert(lt.count() == 3);
  assert(lt.translate("untranslated") == "untranslated");
  assert(lt.translate("tab") == "a brc");  // \\r is kept as r
  assert(lt.translate("euro") == "?5");
  assert(lt.translate("quote") == "say \"hi\"");
  assert(lt.translate("missing") == "missing");

  // 5. Legacy settings.ini migration from sd:/ootgz/settings.ini.
  test::FakeFileSystem fs2;
  const std::string_view legacy_ini = "menu_scale=3\n";
  assert(fs2.write_file(kLegacySettingsPath,
                        {reinterpret_cast<const u8*>(legacy_ini.data()), legacy_ini.size()})
             .has_value());
  core_settings().menu_scale = 1;
  assert(load_settings(fs2).has_value());
  assert(core_settings().menu_scale == 3 && core_settings().dirty);

  // 6. BindManager::expand & OskState cursor insert/erase.
  FixedString<64> expanded;
  auto exp_sink = expanded.sink();
  binds().reset_defaults();
  binds().expand("press {bind_menu} to open", exp_sink);
  assert(expanded.view().find("press ") == 0 && expanded.view().find('{') == std::string_view::npos);

  ui::OskState osk;
  osk.open("name", "ab", 16);
  assert(osk.cursor() == 2);
  (void)osk.update(btn::L);  // cursor -> 1
  assert(osk.cursor() == 1);
  (void)osk.update(btn::X);  // erase 'a' -> "b", cursor -> 0
  assert(osk.text() == "b" && osk.cursor() == 0);

  std::printf("test_settings: all checks passed\n");
  return 0;
}

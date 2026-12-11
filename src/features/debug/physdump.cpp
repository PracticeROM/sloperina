#include "features/debug/physdump.hpp"

#include <array>

#include "app/remote_args.hpp"
#include "core/alloc.hpp"
#include "core/string.hpp"
#include "game/actors.hpp"
#include "game/link.hpp"
#include "platform/fs.hpp"

namespace gz::features {

constinit PhysDumpFeature g_physdump{};

bool PhysDumpFeature::dump(std::string_view name, i32* records, i64* bytes) noexcept {
  auto& fs = platform::sd_fs();
  (void)platform::ensure_dir_path(fs, platform::sd_path<"dump">());

  FixedString<128> path{};
  path.cat(platform::sd_path<"dump">(), "/", name.empty() ? std::string_view{"scene"} : name, ".phd");

  // A rare remote-only dump: the text is built on the heap, not the game thread's stack.
  auto buf = GameBuf::alloc(16 * 1024);
  if (!buf)
    return false;
  StringSink out({reinterpret_cast<char*>(buf.data()), buf.size()});
  const auto put_pos = [&out](Vec3 p) noexcept {
    for (const f32 v : {p.x, p.y, p.z}) {
      out.cat(' ', Fixed{v, 3});
    }
    out.push_back('\n');
  };
  out.cat("# sloperinaGZ physdump\n");
  i32 n = 0;
  if (const auto lp = game::link_drawn_pos(); lp.has_value()) {
    out.cat("link");
    put_pos(*lp);
    ++n;
  }
  game::for_each_actor([&](const game::ActorInfo& a) noexcept {
    out.cat("actor ", a.name.view());
    put_pos(a.pos);
    ++n;
  });
  if (records)
    *records = n;
  if (bytes)
    *bytes = static_cast<i64>(out.size());
  return fs.write_file(path.view(), {buf.data(), out.size()}).has_value();
}

// "physdump [name]": dump/<name>.phd ("phys" unless said).
bool PhysDumpFeature::remote_physdump(std::string_view args, StringSink& out) noexcept {
  const std::string_view name = next_token(args);
  i32 records = 0;
  i64 bytes = 0;
  const bool ok = dump(name.empty() ? std::string_view("phys") : name, &records, &bytes);
  return app::reply_printf(out, ok, "physdump: %d records, %lld bytes", records,
                           static_cast<long long>(bytes));
}

std::span<const app::FeatureVerb> PhysDumpFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb("physdump", &PhysDumpFeature::remote_physdump)};
  return kVerbs;
}

}  // namespace gz::features

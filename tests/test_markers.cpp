// The markers file (debug > mark coordinates): reading hand-written lines, writing then reading
// back, cutting to fit, and a file larger than what is read.
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "fakes/fake_fs.hpp"
#include "features/views/markers.hpp"

using namespace gz;
using namespace gz::features;

namespace {

bool near(f32 a, f32 b) { return std::fabs(a - b) < 0.005f; }

void test_parse() {
  const char* text =
      "# a comment\n"
      "\n"
      "1, -6.78, 121.32, -17.84, Field, hook by the tree\r\n"
      "  0 ,12,0.5,-.25 , Kakariko ,  well, east side  \n"
      "1, 1, 2, 3, , \n"              // no map, no name
      "1, 1, 2, 3, Map\n"             // no name field at all
      "1, 4, 5, 6,\n"                 // a comma after z, nothing more
      "2, 1, 2, 3, Map, bad shown\n"  // left out
      "1, 1, x, 3, Map, bad number\n" // left out
      "1, 1, 2\n";                    // left out: too short
  std::array<Marker, kMarkersMax> m{};
  const usize n = markers_parse(text, m);
  assert(n == 5);
  assert(!m[0].hidden && near(m[0].pos.x, -6.78f) && near(m[0].pos.y, 121.32f) &&
         near(m[0].pos.z, -17.84f));
  assert(m[0].map.view() == "Field" && m[0].name.view() == "hook by the tree");
  assert(m[1].hidden && near(m[1].pos.x, 12) && near(m[1].pos.y, 0.5f) && near(m[1].pos.z, -0.25f));
  assert(m[1].map.view() == "Kakariko" && m[1].name.view() == "well, east side");
  assert(m[2].map.view().empty() && m[2].name.view().empty());
  assert(m[3].map.view() == "Map" && m[3].name.view().empty());
  assert(near(m[4].pos.z, 6) && m[4].map.view().empty() && m[4].name.view().empty());
  assert(markers_parse(text, std::span<Marker>(m.data(), 2)) == 2);  // up to max
}

void test_round_trip() {
  std::array<Marker, 3> in{};
  in[0].pos = {-6.78f, 121.32f, -17.84f};
  in[0].map.assign("Field");
  in[0].name.assign("hook 1");
  in[1].hidden = true;
  in[1].pos = {1000.5f, -0.01f, 0};
  in[1].map.assign("Odd,map");
  in[1].name.assign("a, b");
  in[2].name.assign("01234567890123456789");

  std::array<char, 4096> buf{};
  const usize len = markers_format(in, buf);
  assert(len == std::strlen(buf.data()));
  assert(std::string(buf.data()).starts_with(
      "# sloperinaGZ markers (debug > mark coordinates), one a line:\n"
      "# <shown 0|1>, <x>, <y>, <z>, <map it was marked in>, <name>\n"
      "1, -6.78, 121.32, -17.84, Field, hook 1\n"
      "0, 1000.50, -0.01, 0.00, Odd map, a, b\n"));
  std::array<Marker, kMarkersMax> out{};
  const usize n = markers_parse({buf.data(), len}, out);
  assert(n == 3);
  for (usize i = 0; i < n; ++i) {
    assert(out[i].hidden == in[i].hidden);
    assert(out[i].name.view() == in[i].name.view());
    assert(near(out[i].pos.x, in[i].pos.x) && near(out[i].pos.y, in[i].pos.y) &&
           near(out[i].pos.z, in[i].pos.z));
  }
  assert(out[0].map.view() == "Field");
  assert(out[1].map.view() == "Odd map");  // a comma would end the field: written as a space

  std::array<char, 40> small{};  // cut to fit, and still a string
  const usize cut = markers_format(in, small);
  assert(cut == std::strlen(small.data()) && cut < small.size());
}

// A file over the 4 KiB read: the markers in its first 4095 bytes are kept.
void test_large_file() {
  test::FakeFileSystem fs;
  (void)fs.mount();
  std::string text = "1, 1.00, 2.00, 3.00, Map, first\n";
  text += "# " + std::string(5000, 'x') + "\n";
  text += "1, 4.00, 5.00, 6.00, Map, past the cut\n";
  assert(fs.write_file(kMarkersPath, std::span<const u8>(reinterpret_cast<const u8*>(text.data()),
                                                          text.size()))
             .has_value());
  auto& mk = markers_feature();
  mk.clear();
  assert(mk.load_file(fs));
  assert(mk.save_file(fs));
  const std::string saved = fs.read_text(kMarkersPath);
  assert(saved.find("1, 1.00, 2.00, 3.00, Map, first\n") != std::string::npos);
  assert(saved.find("past the cut") == std::string::npos);
}

}  // namespace

int main() {
  test_parse();
  test_round_trip();
  test_large_file();
  std::printf("markers: all passed\n");
  return 0;
}

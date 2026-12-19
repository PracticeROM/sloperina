#pragma once

#include <string_view>

namespace gz::app {

// What docs/REMOTE.md says of a remote script line: how it is written (`usage`) and what it does
// (`what`, a Markdown table cell). Every verb table entry carries one, so a verb can't be added
// without it. The text is kept only in a host build (GZ_REMOTE_DOCS), for src/host/remote_doc.cpp;
// in the module a VerbDoc is empty and the strings are not emitted.
struct VerbDoc {
#ifdef GZ_REMOTE_DOCS
  std::string_view usage;
  std::string_view what;
#endif
  consteval VerbDoc(std::string_view usage_, std::string_view what_) noexcept
#ifdef GZ_REMOTE_DOCS
      : usage(usage_), what(what_)
#endif
  {
    if (usage_.empty() || what_.empty())
      __builtin_trap();  // not a constant expression: a verb without its text doesn't compile
  }
};

}  // namespace gz::app

#pragma once
// Bundled static Inter (Generic::Sans) and JetBrains Mono (Generic::Mono) fonts
// embedded in-memory, layered onto a system FontCollection so symbols, emoji,
// and CJK continue to resolve via system fallback.
#include "text/fonts.h"

namespace editor_app {

// Creates a system FontCollection with bundled Inter (400/500/600/700) as
// Generic::Sans and JetBrains Mono (400/500/600/700) as Generic::Mono.
// Caller owns the returned collection and must destroy it with
// iw::text::fonts_destroy() after any ui::Runtime referencing it is destroyed.
iw::text::FontCollection* create_editor_fonts();

}  // namespace editor_app

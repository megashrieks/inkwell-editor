#include "editor_fonts.h"

namespace editor_app {
namespace {

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"

static const iw::u8 kInterRegular[] = {
#embed <Inter-Regular.ttf>
};
static const iw::u8 kInterMedium[] = {
#embed <Inter-Medium.ttf>
};
static const iw::u8 kInterSemiBold[] = {
#embed <Inter-SemiBold.ttf>
};
static const iw::u8 kInterBold[] = {
#embed <Inter-Bold.ttf>
};

static const iw::u8 kJetBrainsMonoRegular[] = {
#embed <JetBrainsMono-Regular.ttf>
};
static const iw::u8 kJetBrainsMonoMedium[] = {
#embed <JetBrainsMono-Medium.ttf>
};
static const iw::u8 kJetBrainsMonoSemiBold[] = {
#embed <JetBrainsMono-SemiBold.ttf>
};
static const iw::u8 kJetBrainsMonoBold[] = {
#embed <JetBrainsMono-Bold.ttf>
};

#pragma clang diagnostic pop

struct EmbeddedFont {
  iw::text::Generic family;
  const char* name;
  const iw::u8* data;
  iw::usize size;
};

constexpr EmbeddedFont kEmbeddedFonts[] = {
    {iw::text::Generic::Sans, "Inter-Regular.ttf", kInterRegular, sizeof(kInterRegular)},
    {iw::text::Generic::Sans, "Inter-Medium.ttf", kInterMedium, sizeof(kInterMedium)},
    {iw::text::Generic::Sans, "Inter-SemiBold.ttf", kInterSemiBold, sizeof(kInterSemiBold)},
    {iw::text::Generic::Sans, "Inter-Bold.ttf", kInterBold, sizeof(kInterBold)},
    {iw::text::Generic::Mono, "JetBrainsMono-Regular.ttf", kJetBrainsMonoRegular, sizeof(kJetBrainsMonoRegular)},
    {iw::text::Generic::Mono, "JetBrainsMono-Medium.ttf", kJetBrainsMonoMedium, sizeof(kJetBrainsMonoMedium)},
    {iw::text::Generic::Mono, "JetBrainsMono-SemiBold.ttf", kJetBrainsMonoSemiBold, sizeof(kJetBrainsMonoSemiBold)},
    {iw::text::Generic::Mono, "JetBrainsMono-Bold.ttf", kJetBrainsMonoBold, sizeof(kJetBrainsMonoBold)},
};

}  // namespace

iw::text::FontCollection* create_editor_fonts() {
  iw::text::FontCollection* fc = iw::text::fonts_create_system();
  for (const EmbeddedFont& f : kEmbeddedFonts) {
    if (!iw::text::fonts_add(fc, f.family, false, iw::cstr(f.name), f.data, f.size)) {
      iw::text::fonts_destroy(fc);
      return nullptr;
    }
  }
  return fc;
}

}  // namespace editor_app

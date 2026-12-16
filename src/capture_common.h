#pragma once
// Headless PNG capture shared by the apps' debug --screenshot commands (gallery, playground, files)
// and their tests: the options, selectors, states, settling and the CPU canvas readback. Each app
// mounts its own fixture. No window system initialization.
#include "platform/fs.h"
#include "platform/platform_util.h"
#include "ui/testing.h"

#include <stdlib.h>

namespace iw::ui::capture {

constexpr u32 kMaxMs = 60000;
constexpr i64 kCanvasPixels = 16 * 1024 * 1024, kStripPixels = 32 * 1024 * 1024;
constexpr Str kSelectors = "use a test id, #id, [attribute=value], text=label or role=button:name";

struct Options {
  u32 width = 1280, height = 820;
  f32 scale = 1;
  ThemeMode theme = ThemeMode::Light;
  Str palette;
  Str state, element;
  Array<u32> times;  // empty: settle
  bool fail_on_unknown_classes = true;  // off for captures of classes typed on purpose (the playground's class editor)
  text::FontCollection* fonts = nullptr;  // borrowed for the capture; null: the system fonts
};

inline bool number(Str s, u32 limit, u32& out) {
  out = 0;
  if (s.empty()) return false;
  for (char c : s) {
    if (c < '0' || c > '9') return false;
    out = out * 10 + (u32)(c - '0');
    if (out > limit) return false;
  }
  return true;
}

inline bool parse(Options& o, Slice<const char* const> args, String& err) {
  for (usize i = 0; i < args.len; i++) {
    Str key = cstr(args[i]);
    if (++i == args.len || starts_with(cstr(args[i]), "--") || !*args[i]) {
      err.appendf("%.*s needs a value; see --screenshot <route> <out.png> [options]", (int)key.len(), key.ptr);
      return false;
    }
    Str v = cstr(args[i]);
    if (key == "--size") {
      isize x = find(v, 'x');
      if (x < 0 || !number(sub(v, 0, x), 8192, o.width) || !number(sub(v, x + 1), 8192, o.height) || !o.width ||
          !o.height) {
        err.appendf("--size '%s': use WIDTHxHEIGHT (1..8192 each), for example 1280x820", v.ptr);
        return false;
      }
    } else if (key == "--scale") {
      char* end;
      o.scale = strtof(v.ptr, &end);
      if (*end || !(o.scale >= 0.125f && o.scale <= 8)) {
        err.appendf("--scale '%s': use a number between 0.125 and 8, for example 1.5", v.ptr);
        return false;
      }
    } else if (key == "--theme" && (v == "light" || v == "dark")) {
      o.theme = v == "light" ? ThemeMode::Light : ThemeMode::Dark;
    } else if (key == "--palette") {
      if (!theme_find(v)) {
        err.appendf("--palette '%s': unknown theme palette slug (for example fathom-gold or blue)", v.ptr);
        return false;
      }
      o.palette = v;
    } else if (key == "--element") {
      o.element = v;
    } else if (key == "--state" && (starts_with(v, "hover=") || starts_with(v, "focus=") || starts_with(v, "open=") ||
                                    starts_with(v, "right-click=") || starts_with(v, "select=") ||
                                    starts_with(v, "drag="))) {
      o.state = v;
    } else if (key == "--at" || key == "--frames") {
      if (o.times.len) {
        err.append("choose either --at MS or --frames MS,MS,... once");
        return false;
      }
      for (;;) {
        isize comma = find(v, ',');
        u32 t;
        if (!number(sub(v, 0, comma), kMaxMs, t) || (o.times.len && t < o.times.last()) ||
            (key == "--at" && comma >= 0) || o.times.len >= 128) {
          err.appendf("invalid %.*s '%s': use ascending integer milliseconds (0..%u), up to 128 frames", (int)key.len(),
                      key.ptr, args[i], kMaxMs);
          return false;
        }
        o.times.push(t);
        if (comma < 0) break;
        v = sub(v, comma + 1);
      }
    } else {
      err.appendf(
          "invalid %.*s '%s'; options: --size WxH, --scale N, --theme light|dark, --palette SLUG, "
          "--state hover=SELECTOR|focus=SELECTOR|open=SELECTOR|right-click=SELECTOR|select=[FROM-TO:]SELECTOR|drag=SELECTOR, "
          "--element SELECTOR, --at MS or --frames MS,MS",
          (int)key.len(), key.ptr, args[i]);
      return false;
    }
  }
  if ((i64)ceilf(o.width * o.scale) * (i64)ceilf(o.height * o.scale) > kCanvasPixels) {
    err.append("--size and --scale exceed 16 megapixels; reduce the viewport or scale");
    return false;
  }
  return true;
}

inline void by_attr(Element* el, Str name, Str value, Array<Element*>& out) {
  if (const Attr* a = find_attr(el, name); a && a->value == value) out.push(el);
  for (auto* c = el->first; c; c = c->next) by_attr(c, name, value, out);
}

inline Element* select(testing::Screen& s, Str q, String& err, bool allow_missing = false) {
  Array<Element*> hits;
  if (starts_with(q, "text=")) {
    hits = s.query_all_by_text(sub(q, 5));
  } else if (starts_with(q, "role=")) {
    Str spec = sub(q, 5);
    isize colon = find(spec, ':');
    for (u32 i = 1; i < (u32)testing::Role::Count; i++) {
      auto role = (testing::Role)i;
      if (testing::role_name(role) == sub(spec, 0, colon)) {
        hits = s.query_all_by_role(role, colon < 0 ? Str() : sub(spec, colon + 1));
        break;
      }
    }
  } else {
    Str name = "data-testid", value = q;
    if (starts_with(q, "#")) {
      name = "id";
      value = sub(q, 1);
    } else if (starts_with(q, "[")) {
      isize eq = find(q, '=');
      if (eq <= 1 || !ends_with(q, "]")) {
        err.appendf("invalid selector '%.*s': %s", (int)q.len(), q.ptr, kSelectors.ptr);
        return nullptr;
      }
      name = sub(q, 1, eq - 1);
      value = sub(q, eq + 1, q.len() - eq - 2);
      if (value.len() >= 2 && (value[0] == '"' || value[0] == '\'') && value[value.len() - 1] == value[0])
        value = sub(value, 1, value.len() - 2);
    }
    if (!q.empty()) by_attr(s.doc.root, name, value, hits);
  }
  if (hits.len == 1) return hits[0];
  if (allow_missing && hits.empty()) return nullptr;
  err.appendf("selector '%.*s' matched %u elements; expected one. %s", (int)q.len(), q.ptr, hits.len, kSelectors.ptr);
  return nullptr;
}

// The first text leaf under el, and the total length of its text leaves.
inline Element* text_leaves(Element* el, u32* len) {
  Element* first = nullptr;
  *len = 0;
  for (Element* e = el; e;) {
    if (e->tag == Tag::Text) {
      if (!first) first = e;
      *len += (u32)e->text.len();
    } else if (e->first) {
      e = e->first;
      continue;
    }
    while (e != el && !e->next) e = e->parent;
    e = e == el ? nullptr : e->next;
  }
  return first;
}

inline bool state(testing::Screen& s, Str spec, String& err) {
  Str q = sub(spec, find(spec, '=') + 1);
  // select=FROM-TO:SELECTOR selects bytes FROM..TO of the element's text leaves.
  u32 from = 0, to = 0;
  bool range = false;
  if (starts_with(spec, "select=")) {
    isize dash = find(q, '-'), colon = find(q, ':');
    if (dash > 0 && colon > dash && number(sub(q, 0, dash), ~0u >> 1, from) &&
        number(sub(q, dash + 1, colon - dash - 1), ~0u >> 1, to)) {
      range = true;
      q = sub(q, colon + 1);
    }
  }
  auto* el = select(s, q, err);
  if (!el) return false;
  if (starts_with(spec, "select=")) {
    u32 len;
    text_leaves(el, &len);
    if (!range) to = len;
    if (from > to || to > len) {
      err.appendf("--state '%s': FROM-TO must be ascending byte offsets within the element's %u bytes of text", spec.ptr, len);
      return false;
    }
    if (!s.select_text(el, from, to)) {
      err.appendf("--state '%s': select text inside a select-text region", spec.ptr);
      return false;
    }
  } else if (starts_with(spec, "drag=")) {
    // Press at the start of the element's text and hold the button past its scroller's bottom edge.
    u32 len;
    Element *leaf = nullptr, *sc = nullptr;
    auto targets = [&] {
      leaf = text_leaves(el, &len);
      sc = leaf ? leaf->parent : nullptr;
      while (sc && !(sc->style && is_scroll_container(sc->style) && user_scrollable(sc->style, 1))) sc = sc->parent;
    };
    targets();
    if (sc && scroll_into_view(sc)) {
      s.act();
      el = select(s, q, err);
      if (!el) return false;
      targets();
    }
    if (!sc) {
      err.appendf("--state '%s': select text inside a vertical scroll container, and capture with --frames", spec.ptr);
      return false;
    }
    Rect text = s.box(leaf), view = s.box(sc);
    V2 at = {text.x0 + 1, (text.y0 + text.y1) * 0.5f};
    s.pointer_down(at);
    s.pointer_move({at.x, view.y1 + 24});
  } else if (starts_with(spec, "hover=")) {
    s.hover(el);
  } else if (starts_with(spec, "right-click=")) {
    s.press(el, platform::MouseButton::Right);
  } else if (starts_with(spec, "focus=")) {
    if (scroll_into_view(el)) {
      s.act();
      el = select(s, q, err);
      if (!el) return false;
    }
    ui::focus(&s.doc, el, true);
    if (s.doc.focus != el) {
      err.appendf("--state '%s': select an enabled focusable control", spec.ptr);
      return false;
    }
    s.act();
  } else {
    const Attr* expanded = find_attr(el, "aria-expanded");
    if (!expanded || (el->state & StateDisabled)) {
      err.appendf(
          "--state '%s': select an enabled trigger with aria-expanded, for example role=button:Shipping Details",
          spec.ptr);
      return false;
    }
    if (expanded->value != "true") s.click(el);
  }
  return !s.errors;
}

// Finite transitions are instant in settle mode. Drain other scheduled visual work (timers,
// scrollbars and the caret); perpetual keyframes alone never delay a capture.
inline bool settle(testing::Screen& s, String& err) {
  u64 start = s.clock;
  for (u32 i = 0; i < 4096; i++) {
    s.act();
    if (s.errors) return false;
    u64 due = s.rt.stats.paint.wake_at, timer;
    if (s.ui.next_timer(&timer) && (!due || timer < due)) due = timer;
    if (u64 blink = text_input_wake_at(&s.rt.text_input); blink && (!due || blink < due)) due = blink;
    if (!due) return true;
    if (due <= s.clock || due - start > (u64)kMaxMs * 1000000) break;
    s.advance((due - s.clock) * 1e-6);
  }
  err.append("route did not settle; choose an explicit --at MS for recurring work");
  return false;
}

struct Tile {
  i32 w = 0, h = 0;
  Array<u8> bytes;
};

inline Rect visible_crop(testing::Screen& s, const Element* el) {
  if (!el->style || el->style->visibility != Visibility::Visible ||
      el->style->layout.display == Display::Contents || !el->paint_cache || paint_stale(el)) return {};
  for (auto* p = el; p; p = p->parent)
    if (!p->style || p->style->clip_all || p->style->layout.display == Display::None || p->style->opacity <= 0) return {};
  ElementBox b = element_box(el, &s.doc);
  Rect clip = intersect(b.clip, {0, 0, s.doc.viewport.x, s.doc.viewport.y});
  if (intersect(intersect(b.border, clip), el->painted).empty()) return {};
  return intersect(inset(b.border, -4), clip);
}

// Mounts a fixture with mount(screen) on a private CPU screen and encodes the requested state,
// element crop and times into png (in arena). Screen teardown may still append to err after a
// true return: check err before using png.
template<class Mount>
inline bool render_png(const Options& o, Arena& arena, Slice<const u8>& png, String& err, Mount mount) {
  testing::Screen s(
      {.viewport = {(f32)o.width, (f32)o.height}, .scale = o.scale, .pixels = true, .animate = !o.times.empty(),
       .fail_on_unknown_classes = o.fail_on_unknown_classes, .fonts = o.fonts});
  s.on_error = [&err](const char* msg) { err.append(cstr(msg)); };
  if (const ThemeRow* row = !o.palette.empty() ? theme_find(o.palette) : nullptr) s.rt.theme.set_row(*row);
  s.rt.theme.set_mode(o.theme);
  s.window_frame({.title_bar = platform::TitleBar::Custom, .active = true});
  mount(s);
  if (s.errors || (!o.state.empty() && !state(s, o.state, err))) return false;

  // An offscreen infinite animation is sampled only after paint reveals it. Reveal at time
  // zero when possible; a timer or entrance animation can introduce the target later.
  if (!o.element.empty()) {
    Element* el = select(s, o.element, err, true);
    if (err.len()) return false;
    if (el && scroll_into_view(el)) s.act();
  }

  RectI full = {0, 0, (i32)ceilf(o.width * o.scale), (i32)ceilf(o.height * o.scale)};
  Array<Tile> tiles;
  u32 count = max(1u, o.times.len), prev = 0;
  i32 w = 0, h = 0;
  for (u32 i = 0; i < count; i++) {
    if (o.times.len) {
      s.advance(o.times[i] - prev);
      prev = o.times[i];
    } else if (!settle(s, err))
      return false;
    RectI crop = full;
    if (!o.element.empty()) {
      Element* el = select(s, o.element, err);
      if (!el) return false;
      if (scroll_into_view(el)) {
        s.act();
        if (o.times.empty() && !settle(s, err)) return false;
      }
      // Paint has now updated visibility. Tick again at exactly this time (not the next vsync)
      // so newly visible animations have their current pose before reading pixels.
      s.rt.frame(s.canvas);
      s.act();
      el = select(s, o.element, err);
      if (!el) return false;
      Rect box = visible_crop(s, el);
      if (box.empty()) {
        err.appendf("--element '%s' has no visible painted border box; choose a visible element or a larger --size",
                    o.element.ptr);
        return false;
      }
      crop = intersect(full, rect_cover({box.x0 * o.scale, box.y0 * o.scale, box.x1 * o.scale, box.y1 * o.scale}));
    }
    if (s.errors) return false;
    w = max(w, crop.w());
    h = max(h, crop.h());
    if ((i64)w * h * count > kStripPixels) {
      err.append("frame strip exceeds 32 megapixels; reduce --size, --scale or the number of frames");
      return false;
    }
    Tile& tile = tiles.emplace();
    tile.w = crop.w();
    tile.h = crop.h();
    if (!s.canvas->read_pixels(crop, tile.bytes.push_uninit(tile.w * tile.h * 4))) {
      err.append("CPU canvas read failed; check the scaled capture bounds");
      return false;
    }
  }
  Array<u8> strip;
  const u8* pixels = tiles[0].bytes.data;
  if (count > 1) {
    strip.resize(w * count * h * 4);
    for (u32 i = 0; i < count; i++)
      for (i32 y = 0; y < tiles[i].h; y++)
        memcpy(strip.data + (y * count + i) * w * 4, tiles[i].bytes.data + y * tiles[i].w * 4, tiles[i].w * 4);
    pixels = strip.data;
  }
  png = platform::util::png_encode_rgba(arena, pixels, w * count, h, w * count * 4);
  if (png.empty()) err.append("PNG encoding failed; reduce --size or the number of frames");
  return !png.empty();
}

using Output = Fn<bool(Str, Slice<const u8>)>;

// The commands' default output: paths beyond MAX_PATH work on Windows too.
inline bool write_png(Str path, Slice<const u8> png) { return fs::write_file(path, png); }

// Renders with render_png and saves the PNG with save(file, png). 0, or 1 with err naming the app's
// route (for example "gallery route '/button'") or the file.
template<class Mount>
inline int capture_and_save(Str app, Str path, Str file, const Options& o, String& err, Output save, Mount mount) {
  ArenaScope scope(scratch());
  Slice<const u8> png;
  // Screen teardown may have appended a diagnostic after rendering a valid PNG.
  if (!render_png(o, scratch(), png, err, mount) || err.len()) {
    err.appendf(" (%.*s route '%.*s')", (int)app.len(), app.ptr, (int)path.len(), path.ptr);
    return 1;
  }
  if (!save(file, png)) {
    err.appendf("cannot write '%.*s'; create the parent directory and check permissions and disk space", (int)file.len(), file.ptr);
    return 1;
  }
  return 0;
}

}  // namespace iw::ui::capture

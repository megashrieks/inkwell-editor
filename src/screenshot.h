#pragma once
// The editor's debug --screenshot: the app headless on the shared capture (capture_common.h), with
// a document installed in memory as /Fixtures/Notes.md. No window system, file read, watch, folder
// listing, file dialog or user profile; the tests call command() directly.
//
//   editor --screenshot /mention mention.png --theme dark
//
// The routes, each at its default --size (--size overrides it):
//   /          the sample document at 1366x768: headings, marks, lists, a table, a quote, code, a
//              mention and a page link, with the outline ("On this page") beside the text
//   /dirty     " Thanks" typed after "Send it to the team": the dot after the name
//   /mention   " @Da" typed there: People lists Dana Whitfield and Dario Costa
//   /slash     "/" in a new paragraph after "Before the review:": the blocks to insert
//   /link      Ctrl+K on "summary" and "example.com" typed in the link field
//   /find      Ctrl+F and "the": the first match selected, "1 of 28"
//   /close     the window's close with unsaved changes: Save, Don't Save, Cancel
//   /changed   the file changed on disk while the document has unsaved changes: Reload, Keep mine
//   /readonly  a file whose byte 12 is not UTF-8: the read-only banner
//   /wrap      420x360: mentions and page links at the ends of the lines
//   /outline   a click on "Dates" in the outline: the view scrolled to it, the entry marked
//   /popover   800x600: the outline's button opened (below 900 px the outline is a popover)
#include "editor_app.h"
#include "capture_common.h"

namespace editor_app::shots {

struct Route {
  Str name;  // after the "/": "" is /
  u32 width = 1366, height = 768;
};

inline constexpr Route kRoutes[] = {{""},        {"dirty"},          {"mention"}, {"slash"},  {"link"},
                                    {"find"},    {"close"},          {"changed"}, {"readonly"}, {"wrap", 420, 360},
                                    {"outline"}, {"popover", 800, 600}};

inline constexpr Str kSample =
    "# Release notes\n"
    "\n"
    "The **spring update** ships on *Friday*. Run `tests --quick` before the [review](https://example.com \"Review\"), "
    "and ask [@Dana Whitfield](mention:dana?kind=user) about the dates. The setup is in [[Quick start]].\n"
    "\n"
    "## Plans\n"
    "\n"
    "- Draft the summary\n"
    "- Send it to the team\n"
    "\n"
    "Before the review:\n"
    "\n"
    "- [ ] Book the room\n"
    "- [x] Order the cards\n"
    "\n"
    "### Dates\n"
    "\n"
    "1. Freeze the branch on May 2\n"
    "2. Ship on May 9\n"
    "\n"
    "| Task | Owner |\n"
    "| --- | --- |\n"
    "| Notes | Dana |\n"
    "| Slides | Dario |\n"
    "\n"
    "> Keep each change small enough to review in one sitting.\n"
    "\n"
    "## Checks\n"
    "\n"
    "```\n"
    "total = 0\n"
    "for n in items: total += n\n"
    "```\n"
    "\n"
    "---\n"
    "\n"
    "## Risks\n"
    "\n"
    "The export can be slow on large files, so we measure it on the test set first.\n"
    "\n"
    "Ask before you change the file format: other teams read it.\n"
    "\n"
    "## Follow-up\n"
    "\n"
    "- Write down what went well\n"
    "- Move the open tasks to the next update\n"
    "- Thank the reviewers\n"
    "\n"
    "The next update starts on May 12:\n"
    "\n"
    "1. Collect the open tasks by May 10\n"
    "2. Sort them by owner\n"
    "3. Pick the three that matter most\n"
    "4. Write a short plan for each\n"
    "5. Share the plan with the team\n"
    "6. Review it on May 12\n"
    "\n"
    "Dana keeps the list of open tasks, and Dario books the room for the review.\n"
    "\n"
    "Questions about the dates go to Dana; questions about the slides go to Dario.\n";

inline constexpr Str kWrap =
    "Ask [@Dana Whitfield](mention:dana?kind=user) about the plan, then read [[Quick start]] and send "
    "[@Dario Costa](mention:dario?kind=user) the [[Release checklist]] before Friday.\n";

// Byte 12 (the 0xE9 of a Latin-1 "Cafe") is not UTF-8.
inline constexpr Str kInvalid = "# Notes\n\nCaf\xE9 opens at nine.\n";

constexpr u8 kMod = model::kMacKeys ? platform::ModSuper : platform::ModCtrl;

inline const Route* find_route(Str name) {
  for (const Route& r : kRoutes)
    if (r.name == name) return &r;
  return nullptr;
}

// The first textblock that contains needle: needle's positions, the caret's when needle is at its
// end. The text before needle has no inline node (a mention would shift the positions).
inline bool find_text(const model::Node* doc, Str needle, i32& from, i32& to) {
  from = to = -1;
  doc->descendants([&](const model::Node* n, i32 pos, const model::Node*, i32) {
    if (from >= 0) return false;
    if (!n->is_textblock()) return true;
    const isize at = find(n->text_content().str(), needle);
    if (at >= 0) {
      from = pos + 1 + (i32)at;
      to = from + (i32)needle.len();
    }
    return false;
  });
  return from >= 0;
}

// A route's document, its keys and clicks. Mounted on the capture's screen, which goes before it.
struct Fixture {
  App app;
  Str route;

  explicit Fixture(Str name) : route(name) {
    app.path.append("/Fixtures/Notes.md");
    const Str text = route == "wrap" ? kWrap : route == "readonly" ? kInvalid : kSample;
    install(&app, {(const u8*)text.ptr, text.len()});
  }

  void type(testing::Screen& s, Str text) {
    for (usize i = 0; i < text.len(); ++i) {
      s.rt.input({.kind = platform::EventKind::Text, .codepoint = (u8)text[i], .time = s.clock});
      s.act();
    }
  }

  // Selects needle (the caret after it when caret is set); false when the document lacks it.
  bool select(testing::Screen& s, Str needle, bool caret) {
    i32 from, to;
    if (!find_text(app.ed.state()->doc.get(), needle, from, to)) return false;
    model::Transaction tr = app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), caret ? to : from, to));
    app.ed.dispatch(tr);
    s.act();
    return true;
  }

  void mount(testing::Screen& s) {
    s.mount(EditorApp, EditorAppProps{&app});
    s.act();
    if (route == "dirty" || route == "close" || route == "changed") {
      if (!select(s, "Send it to the team", true)) return;
      type(s, " Thanks");
      if (route == "close") request_close(&app);
      if (route == "changed") {
        app.banner = Banner::Changed;
        bump(&app);
      }
    } else if (route == "mention") {
      if (!select(s, "Send it to the team", true)) return;
      type(s, " @Da");
    } else if (route == "slash") {
      if (!select(s, "Before the review:", true)) return;
      s.key(platform::Key::Enter);
      type(s, "/");
    } else if (route == "link") {
      if (!select(s, "summary", false)) return;
      s.key(platform::Key::K, kMod);
      type(s, "example.com");
    } else if (route == "find") {
      s.key(platform::Key::F, kMod);
      type(s, "the");
    } else if (route == "outline") {
      Element* column = s.get_by_test_id("editor-outline");
      if (Element* entry = column ? s.within(column).get_by_role(testing::Role::Button, "Dates") : nullptr) s.click(entry);
    } else if (route == "popover") {
      if (Element* button = s.get_by_test_id("editor-outline-button")) s.click(button);
    }
    s.act();
  }
};

inline int command(Slice<const char* const> args, String& err, capture::Output save = capture::write_png) {
  if (args.len < 2 || !*args[1] || starts_with(cstr(args[1]), "--")) {
    err.append("usage: editor --screenshot ROUTE OUT.png [options]");
    return 2;
  }
  Str name = cstr(args[0]);
  if (starts_with(name, "/")) name = sub(name, 1);
  const Route* route = find_route(name);
  if (!route) {
    err.append(
        "unknown editor route; choose /, /dirty, /mention, /slash, /link, /find, /close, /changed, /readonly, /wrap, "
        "/outline or /popover (not a file path)");
    return 2;
  }
  capture::Options o;
  o.width = route->width;
  o.height = route->height;
  if (!capture::parse(o, {args.data + 2, args.len - 2}, err)) return 2;
  // The outline is a column from 900 px and a button below it (editor_app.h): "/outline" clicks an
  // entry in the column, "/popover" the button. "/popover x.png --size 1000x600" would click nothing.
  if (route->name == "outline" && o.width < 900) {
    err.append("/outline needs a --size at least 900 px wide; below that the outline is a button (/popover)");
    return 2;
  }
  if (route->name == "popover" && o.width >= 900) {
    err.append("/popover needs a --size below 900 px wide; from 900 px the outline is a column (/outline)");
    return 2;
  }
#if IW_OS_LINUX
  // Linux system discovery also scans per-user font directories. Use only a system face.
  struct Fonts {
    text::FontCollection* collection = text::fonts_create();
    ~Fonts() { text::fonts_destroy(collection); }
  } fonts;
  if (!text::fonts_add(fonts.collection, text::Generic::Sans, false, "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf")) {
    err.append("Editor capture requires system DejaVu Sans at /usr/share/fonts/truetype/dejavu");
    return 1;
  }
  o.fonts = fonts.collection;
#endif

  Fixture f(route->name);
  String path("/");
  path.append(route->name);
  return capture::capture_and_save("Editor", path.str(), cstr(args[1]), o, err, save,
                                   [&](testing::Screen& s) { f.mount(s); });
}

}  // namespace editor_app::shots

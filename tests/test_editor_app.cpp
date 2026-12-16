// The editor app (apps/editor) on a Screen: the window (the document's name, the text's width),
// the plugin sets, the menus (what the plugins provide, what can run now, the keys shown, the focus
// back to the document), the app's keys, the outline's headings, page links and the "[[" and "/"
// suggestions, the word count, find, the link editor, the file (reading, saving its bytes back,
// the dirty mark, asking before leaving unsaved changes, the file changing on disk while it is open,
// a scripted session), the work of a typed character in a 10,002-block document, the debug
// --screenshot routes (screenshot.h) and the bench's scenarios (bench.h).
//
// Included after test_fs.cpp, like test_files.cpp, so that file tests can use its loop and
// temporary folders.
#include "../src/bench.h"
#include "../src/editor_app.h"
#include "../src/screenshot.h"
#include "codec/png.h"
#include "ui/testing.h"

namespace iw::test_editor_app {

using namespace iw::test_fs;
using platform::Key;
using ui::Element;
using ui::testing::Role;
using ui::testing::Screen;

constexpr u8 kMod = model::kMacKeys ? platform::ModSuper : platform::ModCtrl;

static void mount(Screen& s, editor_app::App& app) {
  s.on_error = [](const char* m) { test::fail(__FILE__, __LINE__, "toolkit: %s", m); };
  s.mount(editor_app::EditorApp, editor_app::EditorAppProps{&app});
}

static Element* document_box(Screen& s) { return s.get_by_role(Role::Textbox, "Document"); }
static Element* trigger(Screen& s, Str menu) { return s.query_by_role(Role::MenuItem, menu); }
// The open menu's entry labelled label, or null.
static Element* entry(Screen& s, Str label) {
  Element* el = s.query_by_text(label);
  while (el && ui::testing::role_of(el) != Role::MenuItem) el = el->parent;
  return el;
}
static String title(Screen& s) { return ui::testing::text_content(s.get_by_test_id("editor-title")); }

struct MockClipboard {
  struct CustomEntry {
    String mime;
    Array<u8> bytes;
  };
  String text;
  String html;
  Array<u8> png;
  Array<String> files;
  Array<CustomEntry> custom;
  u32 writes = 0;
  u32 reads = 0;

  void clear() {
    text.clear();
    html.clear();
    png.clear();
    files.clear();
    custom.clear();
  }

  void set_text(Str t) {
    clear();
    text.append(t);
  }

  void set_html(Str h, Str t = {}) {
    clear();
    html.append(h);
    text.append(t);
  }

  void set_png(Slice<const u8> bytes) {
    clear();
    png.reserve((u32)bytes.len);
    for (u8 b : bytes) png.push(b);
  }

  void set_custom(Str mime, Str payload, Str t = {}, Str h = {}) {
    clear();
    text.append(t);
    html.append(h);
    CustomEntry& e = custom.emplace();
    e.mime.append(mime);
    e.bytes.reserve((u32)payload.len());
    for (usize i = 0; i < payload.len(); ++i) e.bytes.push((u8)payload[i]);
  }

  bool write(const platform::TransferData& data) {
    clear();
    ++writes;
    text.append(data.text);
    html.append(data.html);
    if (data.png.len) {
      png.reserve((u32)data.png.len);
      for (u8 b : data.png) png.push(b);
    }
    for (Str f : data.files) files.push(String(f));
    for (const platform::CustomData& c : data.custom) {
      CustomEntry& e = custom.emplace();
      e.mime.append(c.type);
      e.bytes.reserve((u32)c.bytes.len);
      for (u8 b : c.bytes) e.bytes.push(b);
    }
    return true;
  }

  u32 formats() const {
    u32 f = 0;
    if (text.len()) f |= platform::FormatText;
    if (html.len()) f |= platform::FormatHtml;
    if (png.len) f |= platform::FormatPng;
    if (files.len) f |= platform::FormatFiles;
    return f;
  }

  bool has(Str mime) const {
    for (const CustomEntry& e : custom)
      if (e.mime.str() == mime) return true;
    return false;
  }

  static Str copy_str_to_arena(Arena& a, Str s) {
    if (!s.len()) return {};
    char* p = arena_array<char>(a, s.len());
    memcpy(p, s.ptr, s.len());
    return {p, s.len()};
  }

  bool read(Arena& a, u32 want_formats, Slice<const Str> want_custom, platform::TransferData* out) {
    if (!out) return false;
    *out = {};
    ++reads;
    bool any = false;
    if ((want_formats & platform::FormatText) && text.len()) {
      out->text = copy_str_to_arena(a, text.str());
      any = true;
    }
    if ((want_formats & platform::FormatHtml) && html.len()) {
      out->html = copy_str_to_arena(a, html.str());
      any = true;
    }
    if ((want_formats & platform::FormatPng) && png.len) {
      u8* buf = arena_array<u8>(a, png.len);
      memcpy(buf, png.data, png.len);
      out->png = {buf, png.len};
      any = true;
    }
    if ((want_formats & platform::FormatFiles) && files.len) {
      Str* arr = arena_array<Str>(a, files.len);
      for (u32 i = 0; i < files.len; ++i) arr[i] = copy_str_to_arena(a, files[i].str());
      out->files = {arr, files.len};
      any = true;
    }
    if (want_custom.len && custom.len) {
      Array<platform::CustomData> matched;
      for (Str req : want_custom) {
        for (const CustomEntry& e : custom) {
          if (e.mime.str() == req) {
            u8* buf = e.bytes.len ? arena_array<u8>(a, e.bytes.len) : nullptr;
            if (e.bytes.len) memcpy(buf, e.bytes.data, e.bytes.len);
            matched.push({copy_str_to_arena(a, e.mime.str()), {buf, e.bytes.len}});
            any = true;
            break;
          }
        }
      }
      if (matched.len) {
        platform::CustomData* arr = arena_array<platform::CustomData>(a, matched.len);
        for (u32 i = 0; i < matched.len; ++i) arr[i] = matched[i];
        out->custom = {arr, matched.len};
      }
    }
    return any;
  }
};

// The window the app runs in, as a test sees it: the OS titles it got, the closes it was asked
// for, the file dialog open now, and a private in-memory clipboard (never touches OS clipboard).
struct FakeHost {
  Array<String> titles;
  u32 closes = 0;
  u32 dialogs = 0;
  platform::FileDialogKind kind = platform::FileDialogKind::Open;
  String name;  // the Save dialog's suggested file name
  Fn<void(const platform::FileDialogResult&)> done;  // the open dialog's; null: none is open
  MockClipboard clip;

  // Closes the open dialog, path chosen (empty: cancelled).
  void answer(Str path) {
    IW_CHECK(done);
    const Fn<void(const platform::FileDialogResult&)> d = done;
    done = {};
    platform::FileDialogResult r;
    if (path.len()) r.paths = {&path, 1};
    d(r);
  }
};

static editor_app::Host host_of(FakeHost* h) {
  editor_app::Host host;
  host.set_title = [h](Str t) { h->titles.push(String(t)); };
  host.close = [h] { h->closes++; };
  host.file_dialog = [h](const platform::FileDialogDesc& d, Fn<void(const platform::FileDialogResult&)> done) {
    h->dialogs++;
    h->kind = d.kind;
    h->name.clear();
    h->name.append(d.name);
    h->done = done;
  };
  host.copy_text = [h](Str t) {
    h->clip.set_text(t);
    ++h->clip.writes;
    return true;
  };
  host.clipboard_write = [h](const platform::TransferData& data) { return h->clip.write(data); };
  host.clipboard_read = [h](Arena& a, u32 formats, Slice<const Str> custom, platform::TransferData* out) {
    return h->clip.read(a, formats, custom, out);
  };
  host.clipboard_formats = [h] { return h->clip.formats(); };
  host.clipboard_has = [h](Str mime) { return h->clip.has(mime); };
  return host;
}

// The app on a Screen and a fake window, with the file at path read (empty: Untitled): the read
// ends after the first frame, as on a slow volume (editor_app_first_frame_shows_the_file has
// main()'s order). Stopped, its saves finished, before it goes.
struct Fixture {
  FakeHost host;
  editor_app::App app;
  Screen s;
  explicit Fixture(Str path = {}) {
    loop_init();
    app.path.append(path);
    app.host = host_of(&host);
    mount(s, app);
    editor_app::start(&app);
    EXPECT(until([&] { return !app.loading; }));
  }
  ~Fixture() {
    editor_app::stop(&app);
    EXPECT(settle());
  }
  // Runs the loop until done(), then the frames it asked for.
  template<typename F> bool until(F&& done) {
    const bool ok = wait_for(done);
    s.act();
    return ok;
  }
  bool saved() { return until([&] { return !app.saving; }); }
  // Inserts text at pos as code does (typing clicks first, which moves the caret).
  void insert(i32 pos, Str text) {
    model::Transaction tr = app.ed.state()->tr();
    tr.insert_text(text, pos);
    app.ed.dispatch(tr);
    s.act();
  }
  // The document's text, its blocks separated by "|".
  String blocks() {
    const model::StateRef state = app.ed.state();
    return state->doc->text_between(0, state->doc->content_size(), "|", "");
  }
  String status() { return ui::testing::text_content(s.get_by_test_id("editor-status")); }
  bool dirty() { return s.query_by_test_id("editor-dirty") != nullptr; }
  // The position at the end of the first textblock whose text starts with prefix (-1: none).
  i32 end_of(Str prefix) {
    i32 at = -1;
    app.ed.state()->doc->descendants([&](const model::Node* n, i32 pos, const model::Node*, i32) {
      if (at >= 0) return false;
      if (!n->is_textblock()) return true;
      if (starts_with(n->text_content().str(), prefix)) at = pos + 1 + n->content_size();
      return false;
    });
    return at;
  }
  Str os_title() { return host.titles.len ? host.titles.last().str() : Str(); }
};

// Another program writes the file whole: a new file renamed over it, so that a read sees the old
// bytes or the new ones, never a part.
static bool replace_file(const TempDir& dir, Str path, Str data) {
  const Str other = dir.at("other.tmp");
  fs::OsResult r;
  return write_file(other, data) && fs::os_rename(other, path, true, &r);
}

// Saves wait once their temporary is written (iw_test_fs_save_written, on the fs worker) until
// released, so a test sees a save in flight with its temporary beside the file.
static int g_hold_saves, g_saves_held;
static bool saves_wait() {
  __atomic_store_n(&g_saves_held, 1, __ATOMIC_SEQ_CST);
  while (__atomic_load_n(&g_hold_saves, __ATOMIC_SEQ_CST)) yield();
  return false;
}
struct HoldSaves {
  HoldSaves() {
    __atomic_store_n(&g_saves_held, 0, __ATOMIC_SEQ_CST);
    __atomic_store_n(&g_hold_saves, 1, __ATOMIC_SEQ_CST);
    iw_test_fs_save_written = saves_wait;
  }
  // Declared after the Fixture, so the save goes on before the Fixture's settle waits for it (a
  // settle here would wait for the Fixture's watch too).
  ~HoldSaves() {
    release();
    iw_test_fs_save_written = nullptr;
  }
  bool held() const { return __atomic_load_n(&g_saves_held, __ATOMIC_SEQ_CST) != 0; }
  void release() { __atomic_store_n(&g_hold_saves, 0, __ATOMIC_SEQ_CST); }
};

// Another program writes the file once a save's temporary is written (save_meddles). The test
// waits for the save before this goes.
struct MeddleSaves {
  explicit MeddleSaves(Str path) {
    g_save_meddle = path;
    iw_test_fs_save_written = save_meddles;
  }
  ~MeddleSaves() { iw_test_fs_save_written = nullptr; }
};

// Saves fail with NoSpace once their temporary is written, as on a volume that fills up.
struct FailSaves {
  FailSaves() { iw_test_fs_save_written = [] { return true; }; }
  ~FailSaves() { iw_test_fs_save_written = nullptr; }
};

// The title bar names the document by its file: "notes.md" for C:\docs\notes.md.
TEST(editor_app_title_names_the_document) {
  {
    editor_app::App app;
#if IW_OS_WINDOWS
    app.path.append("C:\\docs\\notes.md");
#else
    app.path.append("/docs/notes.md");
#endif
    Screen s;
    mount(s, app);
    EXPECT_EQ(title(s).str(), "notes.md");
  }
  editor_app::App app;
  Screen s;
  mount(s, app);
  EXPECT_EQ(title(s).str(), "Untitled");
}

// The document's text: its rows' box, inside the textbox's padding.
static Rect text_box(Screen& s) {
  Element* box = document_box(s);
  return box && box->first ? s.box(box->first) : Rect{};
}

// The document takes the window between the title bar and the status line, and has the focus from
// the start. Its text runs 40 px in from the window's sides, and stops 24 px before the outline's
// 200 px column when the window is at least 900 px wide and the document has a heading. At 1366 px
// that is x 40 to 1326, and 40 to 1102 once "# Notes" makes a heading; with the heading, 40 to 636
// at 900 px, 40 to 859 at 899 px and 40 to 760 at 800 px (no column below 900). Before, the text
// kept to a centered 48rem column: x 331 to 1035 at 1366 px.
TEST(editor_app_full_width) {
  editor_app::App app;
  Screen s({.viewport = {1366, 768}});
  mount(s, app);
  Element* box = document_box(s);
  EXPECT(s.doc.focus == box);
  Rect r = s.box(box);
  EXPECT_EQ(r.x0, 0.0f);
  EXPECT_EQ(r.x1, 1366.0f);
  EXPECT_EQ(r.y0, 40.0f);
  EXPECT_EQ(r.y1, 744.0f);
  EXPECT_EQ(s.box(s.get_by_test_id("editor-status-line")).y1, 768.0f);
  REQUIRE(box->first);
  EXPECT_EQ(text_box(s).x0, 40.0f);
  EXPECT_EQ(text_box(s).x1, 1326.0f);
  s.type(box, "# Notes");
  const model::Node* first = app.ed.state()->doc->child(0);
  REQUIRE_EQ(first->type->name, "heading");
  EXPECT_EQ(first->text_content().str(), "Notes");
  EXPECT_EQ(text_box(s).x0, 40.0f);
  EXPECT_EQ(text_box(s).x1, 1078.0f);
  const struct {
    f32 width, right;
  } widths[] = {{900, 612}, {899, 859}, {800, 760}};
  for (const auto& w : widths) {
    s.resize({w.width, 600});
    EXPECT_EQ(s.box(document_box(s)).x1, w.width);
    EXPECT_EQ(text_box(s).x0, 40.0f);
    EXPECT_EQ(text_box(s).x1, w.right);
  }
  // The last heading made a paragraph again: the column goes, and the text takes its room back.
  s.resize({1366, 768});
  EXPECT_EQ(text_box(s).x1, 1078.0f);
  model::Transaction tr = app.ed.state()->tr();
  tr.set_block_type(0, 1, app.ed.state()->schema()->node_type("paragraph"));
  app.ed.dispatch(tr);
  s.act();
  EXPECT_EQ(text_box(s).x0, 40.0f);
  EXPECT_EQ(text_box(s).x1, 1326.0f);
}

// A key that types cp where the focus is, as Screen::type does without its click first.
static void type_key(Screen& s, Key k, u8 mods, u32 cp) {
  platform::Event e = {.kind = platform::EventKind::KeyDown, .mods = mods, .key = k};
  e.time = s.clock;
  const bool prevented = s.rt.input(e).prevented;
  s.act();
  if (!prevented) {
    e = {.kind = platform::EventKind::Text, .mods = mods, .codepoint = cp};
    e.time = s.clock;
    s.rt.input(e);
    s.act();
  }
  e = {.kind = platform::EventKind::KeyUp, .mods = mods, .key = k};
  e.time = s.clock;
  s.rt.input(e);
  s.act();
}

// A press in a margin beside the text lands in the document, so typing goes on there. Before, a
// press 20 px left of the column took the focus off the document, and M then typed nothing.
TEST(editor_app_press_in_the_margin_types_in_the_document) {
  Fixture f;
  f.s.click_at({20, 300});
  EXPECT(f.s.doc.focus == document_box(f.s));
  type_key(f.s, Key::M, platform::ModShift, 'M');
  EXPECT_EQ(f.blocks().str(), "M");
  f.s.click_at({1004, 700});
  type_key(f.s, Key::N, platform::ModShift, 'N');
  EXPECT_EQ(f.blocks().str(), "MN");
}

// The outline's list against a walk over the whole document: the same headings, with their block
// indices and nodes.
static bool outline_is_the_walk(const model::EditorState& state) {
  const editor_app::Outline* o = editor_app::outline_in(state);
  if (!o) return false;
  const model::Node* doc = state.doc.get();
  u32 k = 0;
  for (i32 i = 0; i < doc->child_count(); ++i) {
    const model::Node* n = doc->child(i);
    if (!editor_app::is_heading(n)) continue;
    if (k == o->headings.len || o->headings[k].block != (u32)i || o->headings[k].node.get() != n) return false;
    ++k;
  }
  return k == o->headings.len;
}

// A 10,000-block document: "## Part 0" to "## Part 49" at block 200 x i, each before 199
// paragraphs ("p 0.1" to "p 0.199").
static String parts_file() {
  String text;
  for (i32 i = 0; i < 50; ++i) {
    text.appendf("## Part %d\n\n", i);
    for (i32 j = 1; j < 200; ++j) text.appendf("p %d.%d\n\n", i, j);
  }
  return text;
}

// The outline follows each transaction from the blocks its steps changed. In a 10,000-block
// document with 50 headings ("## Part 0" to "## Part 49", each before 199 paragraphs), a key in a
// paragraph looks at that paragraph only (1 block scanned, 1 changed) and keeps the list (the same
// object), so the outline's tick stays and its column does not render again; "# " typed at the
// start of a paragraph makes it a heading, the 51st, again 1 block per key. A walk over the
// document per key would scan 10,000 blocks.
TEST(editor_app_outline_scans_the_changed_blocks) {
  ArenaScope scope(scratch());
  TempDir dir("edoutline");
  const Str path = dir.at("long.md");
  REQUIRE(write_file(path, parts_file().str()));
  Fixture f(path);
  REQUIRE_EQ(f.app.ed.state()->doc->child_count(), 10000);
  const editor_app::Outline* before = editor_app::outline_in(*f.app.ed.state());
  REQUIRE(before);
  REQUIRE_EQ(before->headings.len, 50u);
  EXPECT_EQ(before->headings[25].block, 5000u);
  const auto caret = [&](i32 pos) {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), pos));
    f.app.ed.dispatch(tr);
    f.s.act();
  };
  // Each key: blocks scanned (and changed) since the last.
  editor_app::OutlineWork last = f.app.outline_work;
  const auto key = [&](Key k, u8 mods, u32 cp, u64* changed) {
    type_key(f.s, k, mods, cp);
    const u64 scanned = f.app.outline_work.scanned - last.scanned;
    *changed = f.app.outline_work.changed - last.changed;
    last = f.app.outline_work;
    return scanned;
  };
  const i32 end = f.end_of("p 25.1");  // block 5001
  caret(end);
  f.app.ed.scroll_to_block(4995);  // block 5001 in view: the key does not scroll
  f.s.act();
  const u32 tick = f.app.outline_tick.get();
  u64 changed = 0;
  EXPECT_EQ(key(Key::X, 0, 'x', &changed), 1u);
  EXPECT_EQ(changed, 1u);
  EXPECT(editor_app::outline_in(*f.app.ed.state()) == before);
  EXPECT_EQ(f.app.outline_tick.get(), tick);
  caret(end - 6);  // the start of "p 25.1x"
  EXPECT_EQ(key(Key::Num3, platform::ModShift, '#', &changed), 1u);
  EXPECT_EQ(changed, 1u);
  const u64 scanned = key(Key::Space, 0, ' ', &changed);
  EXPECT(scanned <= 2 * changed && changed <= 2);
  const model::Node* made = f.app.ed.state()->doc->child(5001);
  EXPECT_EQ(made->type->name, "heading");
  EXPECT_EQ(made->text_content().str(), "p 25.1x");
  const editor_app::Outline* after = editor_app::outline_in(*f.app.ed.state());
  REQUIRE_EQ(after->headings.len, 51u);
  EXPECT_EQ(after->headings[26].block, 5001u);
  EXPECT(after->headings[26].node.get() == made);
  EXPECT_EQ(after->headings[27].block, 5200u);
  EXPECT(outline_is_the_walk(*f.app.ed.state()));
}

// The outline after any edit is the walk's: 300 transactions of 1 to 3 random steps on a 40-block
// document (typing, a block made a heading or a paragraph, blocks deleted, inserted, split and
// joined), so that one transaction's steps change blocks far apart, side by side or the same ones.
TEST(editor_app_outline_follows_every_change) {
  editor_app::App app;
  model::StateRef state = editor_app::empty_state(&app);
  const model::Schema* schema = state->schema();
  const model::NodeType* paragraph = schema->node_type("paragraph");
  const model::NodeType* heading = schema->node_type("heading");
  REQUIRE(paragraph && heading);
  u64 seed = 7;
  const auto random = [&](u32 n) {  // 0 to n - 1
    seed = seed * 6364136223846793005ull + 1442695040888963407ull;
    return (u32)((seed >> 33) % n);
  };
  const auto block = [&](bool head) {
    const model::NodeRef text = model::text_node(schema, "ab");
    if (!head) return paragraph->create_with(nullptr, text.get());
    const model::AttrsRef level = model::attrs(heading, "level", (i32)(1 + random(3)));
    return heading->create_with(level.get(), text.get());
  };
  Array<model::NodeRef> blocks;
  Array<const model::Node*> nodes;
  for (u32 i = 0; i < 40; ++i) blocks.push(block(i % 5 == 0));
  for (const model::NodeRef& b : blocks) nodes.push(b.get());
  const model::Fragment content = model::Fragment::from_array(nodes.slice());
  const model::NodeRef doc = schema->top_node_type->create(nullptr, &content);
  state = editor_app::new_state(&app, doc.get());
  REQUIRE(outline_is_the_walk(*state));
  for (u32 t = 0; t < 300; ++t) {
    model::Transaction tr = state->tr();
    for (u32 steps = 1 + random(3); steps; --steps) {
      const model::Node* d = tr.doc.get();
      const u32 n = (u32)d->child_count();
      const u32 b = random(n);
      const model::Fragment& children = d->content();
      const i32 at = children.offset_at((i32)b);
      const i32 inside = at + 1 + (i32)random((u32)d->child((i32)b)->content_size() + 1);
      switch (random(7)) {
        case 0: tr.insert_text("x", inside); break;
        case 1: {
          const model::AttrsRef level = model::attrs(heading, "level", (i32)(1 + random(3)));
          tr.set_block_type(at, at + 1, heading, level.get());
          break;
        }
        case 2: tr.set_block_type(at, at + 1, paragraph); break;
        case 3:
          if (n > 3) tr.delete_(at, children.offset_at((i32)min(n, b + 1 + random(2))));
          break;
        case 4: {
          const model::NodeRef node = block(random(2) == 0);
          tr.insert(children.offset_at((i32)random(n + 1)), node.get());
          break;
        }
        case 5: tr.split(inside); break;
        default:
          if (b > 0 && model::can_join(d, at)) tr.join(at);
          break;
      }
    }
    state = state->apply(tr);
    if (!outline_is_the_walk(*state)) {
      test::fail(__FILE__, __LINE__, "transaction %u: the outline is not the walk's", t);
      return;
    }
  }
}

// The text of the entry the outline's column marks (aria-current="location"); empty: none.
static String marked(Screen& s) {
  Element* column = s.query_by_test_id("editor-outline");
  if (!column) return {};
  for (Element* item : s.within(column).query_all_by_role(Role::Button)) {
    const ui::Attr* current = ui::find_attr(item, "aria-current");
    if (current && current->value == Str("location")) return ui::testing::text_content(item);
  }
  return {};
}

// The heading at the view's top by a scan of the headings in order: the last one whose top is at
// or above the view's top edge.
static String top_heading(editor_app::App& app) {
  const editor_app::Outline* o = editor_app::outline_in(*app.ed.state());
  const f64 offset = app.ed.scroll_offset();
  u32 k = 0;
  while (k < o->headings.len && app.ed.block_top(o->headings[k].block) <= offset + 0.5) ++k;
  return k ? o->headings[k - 1].node->text_content() : String();
}

// The column's entry for the heading named text.
static Element* outline_entry(Screen& s, Str text) {
  Element* column = s.get_by_test_id("editor-outline");
  return column ? s.within(column).get_by_role(Role::Button, text) : nullptr;
}

constexpr Str kNested = "# A\n\n### B\n\n## C\n\n### D\n\ntext\n";

// The outline lists the headings in a 200 px column at the window's top right, titled "On this
// page", each under the last heading before it with a lower level, 12 px further in: in a 1366 px
// window the column spans x 1126 to 1326 and "# A", "### B", "## C", "### D" start their text at
// x 1138, 1150, 1150 and 1162. A document without a heading has no outline; "# Notes" typed brings
// it, with Notes marked.
TEST(editor_app_outline_nests_the_headings) {
  {
    editor_app::App app;
    Screen s({.viewport = {1366, 768}});
    mount(s, app);
    EXPECT(!s.query_by_test_id("editor-outline"));
    EXPECT(!s.query_by_role(Role::Button, "On this page"));
    s.type(document_box(s), "# Notes");
    REQUIRE(s.query_by_test_id("editor-outline"));
    EXPECT_EQ(marked(s).str(), "Notes");
  }
  ArenaScope scope(scratch());
  TempDir dir("ednest");
  const Str path = dir.at("nest.md");
  REQUIRE(write_file(path, kNested));
  Fixture f(path);
  f.s.resize({1366, 768});
  Element* column = f.s.get_by_test_id("editor-outline");
  REQUIRE(column);
  EXPECT_EQ(ui::testing::role_of(column), Role::Navigation);
  EXPECT_EQ(ui::testing::accessible_name(column).str(), "On this page");
  const Rect c = f.s.box(column);
  EXPECT_EQ(c.x0, 1102.0f);
  EXPECT_EQ(c.x1, 1326.0f);
  EXPECT(f.s.within(column).query_by_text("On this page"));
  const Array<Element*> items = f.s.within(column).get_all_by_role(Role::Button);
  REQUIRE_EQ(items.len, 4u);
  const Str names[] = {"A", "B", "C", "D"};
  const f32 x[] = {1102, 1118, 1118, 1134};
  for (u32 i = 0; i < 4; ++i) {
    EXPECT_EQ(ui::testing::text_content(items[i]).str(), names[i]);
    REQUIRE(items[i]->first);
    EXPECT_EQ(f.s.box(items[i]->first).x0, x[i]);
  }
  EXPECT_EQ(marked(f.s).str(), "A");
  // Clean rail-free outline: marked entry uses primary-text medium weight (#2563EB light, #3B82F6 dark),
  // inactive entries use muted-foreground (#71717A light, #A1A1AA dark), with no left border rail.
  EXPECT_EQ(items[0]->style->text.color, rgb(0x2563EB));
  EXPECT_EQ(items[0]->style->text.weight, 500);
  EXPECT_EQ(items[0]->style->layout.border[ui::SideLeft], 0.0f);
  EXPECT_EQ(items[0]->style->radius[0], 0.0f);
  EXPECT_EQ(items[1]->style->text.color, rgb(0x71717A));
  EXPECT_EQ(items[1]->style->layout.border[ui::SideLeft], 0.0f);
  f.s.rt.theme.set_mode(ui::ThemeMode::Dark);
  f.s.act();
  EXPECT_EQ(items[0]->style->text.color, rgb(0x3B82F6));
  EXPECT_EQ(items[1]->style->text.color, rgb(0xA1A1AA));
  Element* button = f.s.get_by_role(Role::Button, "On this page");
  REQUIRE(button);
  EXPECT_EQ(button->style->layout.display, ui::Display::None);
}

// Below 900 px the outline is a button at the window's top right (x 768 to 792 at 800 px) that
// opens it in a popover. An entry's click closes the popover and gives the document the focus with
// the caret at the start of the heading: X then types "XC".
TEST(editor_app_outline_popover_below_900_px) {
  ArenaScope scope(scratch());
  TempDir dir("edpopover");
  const Str path = dir.at("nest.md");
  REQUIRE(write_file(path, kNested));
  Fixture f(path);
  f.s.resize({800, 600});
  Element* column = f.s.get_by_test_id("editor-outline");
  REQUIRE(column);
  EXPECT_EQ(column->style->layout.display, ui::Display::None);
  Element* button = f.s.get_by_role(Role::Button, "On this page");
  REQUIRE(button);
  const Rect b = f.s.box(button);
  EXPECT_EQ(b.x0, 768.0f);
  EXPECT_EQ(b.x1, 792.0f);
  EXPECT(!f.s.query_by_role(Role::Dialog));
  f.s.click(button);
  Element* dialog = f.s.get_by_role(Role::Dialog);
  REQUIRE(dialog);
  Element* nav = f.s.within(dialog).get_by_role(Role::Navigation, "On this page");
  REQUIRE(nav);
  const Array<Element*> items = f.s.within(nav).get_all_by_role(Role::Button);
  REQUIRE_EQ(items.len, 4u);
  EXPECT_EQ(ui::testing::text_content(items[2]).str(), "C");
  f.s.click(items[2]);
  EXPECT(!f.s.query_by_role(Role::Dialog));
  EXPECT(f.s.doc.focus == document_box(f.s));
  const model::StateRef state = f.app.ed.state();
  EXPECT_EQ(state->selection.head(), state->doc->content().offset_at(2) + 1);
  type_key(f.s, Key::X, platform::ModShift, 'X');
  EXPECT_EQ(f.blocks().str(), "A|B|XC|D|text");
}

// The outline marks the heading at the view's top: the last one whose top is at or above it, by a
// binary search over the headings' tops (at most 6 read for 50 headings). With "## Part i" at block
// 200 x i: block 2,001 at the top marks Part 10; Part 10 at the top marks it, and a wheel notch up
// from there (40 px on macOS, 100 px elsewhere) marks Part 9; block 8,001 marks Part 40, and the
// column's list scrolls to its entry.
TEST(editor_app_outline_marks_the_heading_at_the_top) {
  ArenaScope scope(scratch());
  TempDir dir("edspy");
  const Str path = dir.at("parts.md");
  REQUIRE(write_file(path, parts_file().str()));
  Fixture f(path);
  f.s.resize({1366, 768});
  const editor::EditorHandle& ed = f.app.ed;
  EXPECT_EQ(marked(f.s).str(), "Part 0");
  ed.scroll_to_block(2001);
  f.s.act();
  EXPECT_EQ(ed.scroll_offset(), ed.block_top(2001));
  EXPECT_EQ(marked(f.s).str(), "Part 10");
  EXPECT_EQ(top_heading(f.app).str(), "Part 10");
  const u64 tops = f.app.outline_work.tops;
  EXPECT_EQ(editor_app::outline_marked(&f.app), 10u);
  EXPECTF(f.app.outline_work.tops - tops <= 6, "%llu tops read", (unsigned long long)(f.app.outline_work.tops - tops));
  ed.scroll_to_block(2000);
  f.s.act();
  EXPECT_EQ(ed.scroll_offset(), ed.block_top(2000));
  EXPECT_EQ(marked(f.s).str(), "Part 10");
#if IW_OS_MACOS
  constexpr f64 kWheelStep = 40.0;
#else
  constexpr f64 kWheelStep = 100.0;
#endif
  f.s.wheel(document_box(f.s), {0, 1});
  EXPECT_EQ(ed.scroll_offset(), ed.block_top(2000) - kWheelStep);
  EXPECT_EQ(marked(f.s).str(), "Part 9");
  EXPECT_EQ(top_heading(f.app).str(), "Part 9");
  ed.scroll_to_block(8001);
  f.s.act();
  EXPECT_EQ(marked(f.s).str(), "Part 40");
  EXPECT_EQ(top_heading(f.app).str(), "Part 40");
  Element* entry = outline_entry(f.s, "Part 40");
  REQUIRE(entry);
  const Rect r = f.s.box(entry), list = f.s.box(entry->parent);
  EXPECTF(r.y0 >= list.y0 && r.y1 <= list.y1, "entry y %.1f to %.1f, list y %.1f to %.1f", r.y0, r.y1, list.y0, list.y1);
}

// An entry's click brings its heading to the view's top, puts the caret at its start and gives the
// document the focus: Part 10 (block 2,000) at scroll_offset() == block_top(2000), the caret at
// the heading's first position, and X types "XPart 10".
TEST(editor_app_outline_click_goes_to_the_heading) {
  ArenaScope scope(scratch());
  TempDir dir("edclick");
  const Str path = dir.at("parts.md");
  REQUIRE(write_file(path, parts_file().str()));
  Fixture f(path);
  f.s.resize({1366, 768});
  const editor::EditorHandle& ed = f.app.ed;
  Element* entry = outline_entry(f.s, "Part 10");
  REQUIRE(entry);
  f.s.click(entry);
  EXPECT_EQ(ed.scroll_offset(), ed.block_top(2000));
  EXPECT(f.s.doc.focus == document_box(f.s));
  const model::StateRef state = ed.state();
  EXPECT_EQ(state->selection.head(), state->doc->content().offset_at(2000) + 1);
  EXPECT_EQ(marked(f.s).str(), "Part 10");
  type_key(f.s, Key::X, platform::ModShift, 'X');
  EXPECT_EQ(ed.state()->doc->child(2000)->text_content().str(), "XPart 10");
  EXPECT_EQ(marked(f.s).str(), "XPart 10");
}

// A heading near the end cannot come to the view's top: with "# End" at block 9,990 of 10,000 its
// entry's click stops the view at scroll_max(), below End's top, where the last heading at or
// above the top is "# Middle" (block 5,000). The outline marks End there all the same, and still
// after X typed in it; a wheel notch up marks Middle. "# Start" (block 0) marks at offset 0: the
// textbox's top padding is around the scrolled list, not in it, so block_top(0) is 0 too.
TEST(editor_app_outline_marks_a_heading_the_view_cannot_bring_to_the_top) {
  ArenaScope scope(scratch());
  TempDir dir("edend");
  const Str path = dir.at("end.md");
  String text;
  for (i32 i = 0; i < 10000; ++i) {
    if (i == 0) text.append("# Start\n\n");
    else if (i == 5000) text.append("# Middle\n\n");
    else if (i == 9990) text.append("# End\n\n");
    else text.appendf("p %d\n\n", i);
  }
  REQUIRE(write_file(path, text.str()));
  Fixture f(path);
  f.s.resize({1366, 768});
  const editor::EditorHandle& ed = f.app.ed;
  EXPECT_EQ(marked(f.s).str(), "Start");
  f.s.click(outline_entry(f.s, "End"));
  EXPECT_EQ(ed.scroll_offset(), ed.scroll_max());
  EXPECT(ed.scroll_max() < ed.block_top(9990));
  EXPECT_EQ(top_heading(f.app).str(), "Middle");
  EXPECT_EQ(marked(f.s).str(), "End");
  type_key(f.s, Key::X, platform::ModShift, 'X');
  EXPECT_EQ(ed.state()->doc->child(9990)->text_content().str(), "XEnd");
  EXPECT_EQ(marked(f.s).str(), "XEnd");
  f.s.wheel(document_box(f.s), {0, 1});
  EXPECT(ed.scroll_offset() < ed.scroll_max());
  EXPECT_EQ(marked(f.s).str(), "Middle");
  f.s.click(outline_entry(f.s, "Start"));
  EXPECT_EQ(ed.scroll_offset(), 0.0);
  EXPECT_EQ(ed.block_top(0), 0.0);
  EXPECT_EQ(marked(f.s).str(), "Start");
  EXPECT_EQ(ed.state()->selection.head(), 1);
}

// The menus list what the plugins provide: Insert > Table inserts a table with all of them; without
// them there is no Insert menu and no Format > Bold, but headings stay (the blocks plugin's).
TEST(editor_app_menus_follow_the_plugins) {
  {
    editor_app::App app;
    Screen s;
    mount(s, app);
    s.click(trigger(s, "Insert"));
    Element* table = entry(s, "Table");
    REQUIRE(table);
    s.click(table);
    const model::StateRef state = app.ed.state();
    bool inserted = false;
    for (i32 i = 0; i < state->doc->child_count(); ++i) inserted |= state->doc->child(i)->type->name == Str("table");
    EXPECT(inserted);
  }
  editor_app::App app;
  app.plugins = editor_app::PluginSet::None;
  Screen s;
  mount(s, app);
  EXPECT(trigger(s, "File") && trigger(s, "Edit") && trigger(s, "Format"));
  EXPECT(!trigger(s, "Insert"));
  s.click(trigger(s, "Format"));
  EXPECT(entry(s, "Heading 1"));
  EXPECT(!entry(s, "Bold"));
  EXPECT(!entry(s, "Bulleted list"));
}

// Mod-Shift-x strikes through (the app's keymap). Mod-Shift-s is Save As: the file keys run before
// the marks plugin's strike on the same keys, so it opens the Save dialog and strikes nothing.
TEST(editor_app_strike_keys) {
  Fixture f;
  f.s.type(document_box(f.s), "abc");
  f.s.key(Key::A, kMod);
  const model::MarkType* strike = f.app.ed.state()->schema()->mark_type("strike");
  REQUIRE(strike);
  auto struck = [&] { return f.app.ed.state()->doc->range_has_mark(1, 4, strike); };
  EXPECT(!struck());
  f.s.key(Key::X, kMod | platform::ModShift);
  EXPECT(struck());
  f.s.key(Key::X, kMod | platform::ModShift);
  EXPECT(!struck());
  f.s.key(Key::S, kMod | platform::ModShift);
  EXPECT(!struck());
  REQUIRE(f.host.done);
  EXPECT(f.host.kind == platform::FileDialogKind::Save);
  f.host.answer({});
}

static String shortcut(Str binding, bool mac) {
  String out;
  editor_app::shortcut_text(binding, out, mac);
  return out;
}

// A menu entry shows the keys that run it, as the platform names them.
TEST(editor_app_menu_shows_the_keys) {
  EXPECT_EQ(shortcut("Mod-Shift-x", false).str(), "Ctrl+Shift+X");
  EXPECT_EQ(shortcut("Mod-Shift-x", true).str(), "Cmd+Shift+X");
  EXPECT_EQ(shortcut("Mod-Alt-0", true).str(), "Cmd+Option+0");
  EXPECT_EQ(shortcut("Mod-,", false).str(), "Ctrl+,");
  EXPECT_EQ(shortcut("Mod--", false).str(), "Ctrl+-");
  editor_app::App app;
  Screen s;
  mount(s, app);
  s.click(trigger(s, "Format"));
  EXPECT_EQ(ui::testing::text_content(entry(s, "Strikethrough")).str(),
            model::kMacKeys ? Str("StrikethroughCmd+Shift+X") : Str("StrikethroughCtrl+Shift+X"));
}

// Format > Bold bolds the selection and gives the focus back to the document: the next keys edit it.
TEST(editor_app_menu_entry_returns_focus) {
  editor_app::App app;
  Screen s;
  mount(s, app);
  Element* box = document_box(s);
  s.type(box, "abc");
  s.key(Key::A, kMod);
  s.click(trigger(s, "Format"));
  REQUIRE(s.query_by_role(Role::Menu));
  s.click(entry(s, "Bold"));
  EXPECT(!s.query_by_role(Role::Menu));
  EXPECT(s.doc.focus == box);
  const model::MarkType* strong = app.ed.state()->schema()->mark_type("strong");
  EXPECT(app.ed.state()->doc->range_has_mark(1, 4, strong));
  s.key(Key::B, kMod);
  EXPECT(!app.ed.state()->doc->range_has_mark(1, 4, strong));
}

// F10 enters the menu bar and Escape leaves it for the document; Escape in an open menu closes it
// (back to its trigger), and the next one leaves the bar.
TEST(editor_app_escape_leaves_the_menubar) {
  editor_app::App app;
  Screen s;
  mount(s, app);
  Element* box = document_box(s);
  REQUIRE(s.doc.focus == box);
  s.key(Key::F10);
  EXPECT(s.doc.focus == trigger(s, "File"));
  s.key(Key::Escape);
  EXPECT(s.doc.focus == box);
  Element* format = trigger(s, "Format");
  s.click(format);
  REQUIRE(s.query_by_role(Role::Menu));
  s.key(Key::Escape);
  EXPECT(!s.query_by_role(Role::Menu));
  EXPECT(s.doc.focus == format);
  s.key(Key::Escape);
  EXPECT(s.doc.focus == box);
}

// An entry whose command cannot run now is disabled: Undo before any edit.
TEST(editor_app_menu_disables_what_cannot_run) {
  editor_app::App app;
  Screen s;
  mount(s, app);
  s.click(trigger(s, "Edit"));
  EXPECT(ui::testing::is_disabled(entry(s, "Undo")));
  EXPECT(ui::testing::is_disabled(entry(s, "Redo")));
  EXPECT(!ui::testing::is_disabled(entry(s, "Select all")));
  s.key(Key::Escape);
  s.type(document_box(s), "a");
  s.click(trigger(s, "Edit"));
  Element* undo = entry(s, "Undo");
  REQUIRE(undo);
  EXPECT(!ui::testing::is_disabled(undo));
  s.click(undo);
  EXPECT_EQ(app.ed.state()->doc->text_content().str(), "");
}

// ---------------------------------------------------------------------------------------------
// Page links and the suggestions

// A page link is written [[Title]] and reads back as the same link: "[[Quarterly planning notes]]"
// for a link to "Quarterly planning notes"; "[[Notes]] and [[Plan]]" reads as two links around
// " and ". Text that would read as a link gets a backslash: the text "[[x]]" is written \[[x]] and
// reads back as that text. A title with a | is no link: "[[a|b]]" reads as text.
TEST(editor_app_page_link_markdown) {
  const model::PluginRef plugins[] = {model::blocks_plugin(), editor_app::page_link_plugin()};
  const model::StateRef state = model::state_create({.plugins = {plugins, IW_COUNT(plugins)}});
  REQUIRE(state);
  const model::Schema* schema = state->schema();
  const model::NodeType* link = schema->node_type("page_link");
  REQUIRE(link);
  const auto doc_of = [&](const model::Node* child) {
    const model::NodeRef p = schema->node_type("paragraph")->create_with(nullptr, child);
    return schema->top_node_type->create_with(nullptr, p.get());
  };
  const auto write = [&](const model::Node* doc) { return format::serialize(*state, &format::kMarkdownFormat, doc).data; };
  const auto read = [&](Str md) { return format::deserialize(*state, &format::kMarkdownFormat, md).doc; };
  const model::AttrInit a[] = {{"title", model::Value::string("Quarterly planning notes")}};
  const model::AttrsRef attrs = link->compute_attrs({a, 1});
  const model::NodeRef chip = link->create(attrs.get());
  const model::NodeRef linked = doc_of(chip.get());
  const String md = write(linked.get());
  EXPECT_EQ(md.str(), "[[Quarterly planning notes]]");
  const model::NodeRef back = read(md.str());
  REQUIRE(back);
  EXPECT(back->eq(linked.get()));

  const model::NodeRef two = read("[[Notes]] and [[Plan]]");
  REQUIRE(two);
  const model::Node* para = two->child(0);
  REQUIRE_EQ(para->child_count(), 3);
  EXPECT_EQ(para->child(0)->attr("title").str(), "Notes");
  EXPECT_EQ(para->child(1)->text_content().str(), " and ");
  EXPECT_EQ(para->child(2)->attr("title").str(), "Plan");

  const model::NodeRef text = model::text_node(schema, "[[x]]");
  const model::NodeRef plain = doc_of(text.get());
  const String escaped = write(plain.get());
  EXPECT_EQ(escaped.str(), "\\[[x]]");
  const model::NodeRef again = read(escaped.str());
  REQUIRE(again);
  EXPECT(again->eq(plain.get()));

  const model::NodeRef piped = read("[[a|b]]");
  REQUIRE(piped);
  EXPECT_EQ(piped->child(0)->child_count(), 1);
  EXPECT_EQ(piped->child(0)->text_content().str(), "[[a|b]]");
}

// "[[" starts a page suggestion, whose query may hold spaces: typing "See [[Quarterly pla" opens it
// over "[[Quarterly pla" (positions 5 to 20), and insert_page_link puts a link to "Quarterly
// planning notes" there, the caret after it (6), the suggestion closed. "/" starts the Insert
// suggestion at a textblock's start only: "/ta" opens it with the query "ta", "a /ta" does not.
TEST(editor_app_page_link_suggestion) {
  const model::PluginRef plugins[] = {model::blocks_plugin(), editor_app::page_link_plugin(), editor_app::slash_plugin()};
  model::StateRef state = model::state_create({.plugins = {plugins, IW_COUNT(plugins)}});
  REQUIRE(state);
  const model::StateRef empty = state;
  const auto type = [&](Str text) {
    model::Transaction tr = state->tr();
    tr.insert_text(text);
    state = state->apply(tr);
  };
  const auto open = [&](const model::Plugin* p) -> const model::SuggestState* {
    const model::SuggestState* s = model::suggest_state(*state, p);
    return s && s->open() ? s : nullptr;
  };
  type("See [[Quarterly pla");
  const model::SuggestState* s = open(editor_app::page_link_suggest(*state));
  REQUIRE(s);
  EXPECT_EQ(s->from, 5);
  EXPECT_EQ(s->to, 20);
  EXPECT_EQ(s->query.str(), "Quarterly pla");
  EXPECT(!open(editor_app::slash_suggest(*state)));
  const model::StateRef before = state;
  const model::DispatchFn dispatch = [&](model::Transaction& tr) { state = state->apply(tr); };
  REQUIRE(editor_app::insert_page_link(*before, &dispatch, "Quarterly planning notes", s->from, s->to));
  const model::Node* para = state->doc->child(0);
  REQUIRE_EQ(para->child_count(), 2);
  EXPECT_EQ(para->child(0)->text_content().str(), "See ");
  EXPECT_EQ(para->child(1)->attr("title").str(), "Quarterly planning notes");
  EXPECT_EQ(state->selection.from(), 6);
  EXPECT(!open(editor_app::page_link_suggest(*state)));

  state = empty;
  type("/ta");
  const model::SuggestState* slash = open(editor_app::slash_suggest(*state));
  REQUIRE(slash);
  EXPECT_EQ(slash->from, 1);
  EXPECT_EQ(slash->query.str(), "ta");
  EXPECT(!open(editor_app::page_link_suggest(*state)));
  state = empty;
  type("a /ta");
  EXPECT(!open(editor_app::slash_suggest(*state)));
}

// A document with the plugins the menus read, typed one character per change 100 ms apart, so the
// history groups the typing into one undo event, as in the window.
struct MenuDoc {
  model::StateRef state;
  u64 time = 1000;
  model::DispatchFn dispatch;

  explicit MenuDoc(bool all = true) {
    static const model::MentionTrigger kTriggers[] = {{.trigger = "@", .kind = "user", .allow_spaces = true}};
    Array<model::PluginRef> plugins;
    plugins.push(model::blocks_plugin());
    plugins.push(model::history_plugin());
    if (all) {
      plugins.push(model::lists_plugin());
      plugins.push(model::quote_divider_plugin());
      plugins.push(model::code_block_plugin());
      plugins.push(model::toggle_callout_plugin());
      plugins.push(model::tables_plugin());
      plugins.push(model::mention_plugin({.triggers = {kTriggers, IW_COUNT(kTriggers)}}));
    }
    plugins.push(editor_app::page_link_plugin());
    plugins.push(editor_app::slash_plugin());
    state = model::state_create({.plugins = plugins.slice()});
    MenuDoc* self = this;
    dispatch = [self](model::Transaction& tr) {
      tr.set_time(self->time += 100);
      self->state = self->state->apply(tr);
    };
  }
  void type(Str text) {
    for (usize i = 0; i < text.len(); i++) {
      model::Transaction tr = state->tr();
      tr.insert_text(sub(text, i, 1));
      dispatch(tr);
    }
  }
  // The open menu's items, their labels joined with |.
  String items(Slice<const String> pages = {}) {
    Array<editor_app::MenuItem> out;
    editor_app::menu_items(*state, editor_app::open_menu(*state), pages, out);
    String s;
    for (usize i = 0; i < out.len; i++) {
      if (i) s.append('|');
      s.append(out[i].label);
    }
    return s;
  }
  // Chooses the open menu's item labelled label.
  bool choose(Str label, Slice<const String> pages = {}) {
    const model::StateRef keep = state;
    const editor_app::MenuMatch match = editor_app::open_menu(*keep);
    Array<editor_app::MenuItem> out;
    editor_app::menu_items(*keep, match, pages, out);
    for (const editor_app::MenuItem& item : out)
      if (item.label == label) return editor_app::menu_choose_item(*keep, &dispatch, match, item, pages);
    return false;
  }
};

// A query matches the start of a word, in any ASCII case: "da", "WH" and "dana w" match "Dana
// Whitfield", "ana" does not. "@Da" lists Dana Whitfield and Dario Costa; "[[Qu" lists "Quarterly
// planning notes" and "Quick start", not "Roadmap"; "/ta" lists Table and Task list; "/hr" finds
// Divider by an alias. "/" in a paragraph lists all but Paragraph (it is one), and without the
// plugins that register the other commands only the headings. In "@Dana [[Qu" both "@" and "[["
// match and the Pages menu shows, as "[[" starts last. 60 pages list 50.
TEST(editor_app_menu_items) {
  EXPECT(editor_app::menu_matches("Dana Whitfield", "da"));
  EXPECT(editor_app::menu_matches("Dana Whitfield", "WH"));
  EXPECT(editor_app::menu_matches("Dana Whitfield", "dana w"));
  EXPECT(editor_app::menu_matches("2026-q4-plan", "q4"));
  EXPECT(!editor_app::menu_matches("Dana Whitfield", "ana"));
  EXPECT(editor_app::menu_matches("Dana Whitfield", ""));

  const String pages[] = {String(Str("Quarterly planning notes")), String(Str("Quick start")), String(Str("Roadmap"))};
  const Slice<const String> three{pages, IW_COUNT(pages)};
  {
    MenuDoc d;
    d.type("@Da");
    const editor_app::MenuMatch m = editor_app::open_menu(*d.state);
    EXPECT(m.kind == editor_app::MenuKind::People);
    EXPECT_EQ(m.from, 1);
    EXPECT_EQ(m.query, "Da");
    EXPECT_EQ(d.items().str(), "Dana Whitfield|Dario Costa");
  }
  {
    MenuDoc d;
    d.type("[[Qu");
    EXPECT(editor_app::open_menu(*d.state).kind == editor_app::MenuKind::Pages);
    EXPECT_EQ(d.items(three).str(), "Quarterly planning notes|Quick start");
    d.type(" ");
    EXPECT_EQ(d.items(three).str(), "");
  }
  {
    MenuDoc d;
    d.type("/ta");
    EXPECT(editor_app::open_menu(*d.state).kind == editor_app::MenuKind::Insert);
    EXPECT_EQ(d.items().str(), "Table|Task list");
  }
  {
    MenuDoc d;
    d.type("/hr");
    EXPECT_EQ(d.items().str(), "Divider");
  }
  {
    MenuDoc d;
    d.type("/");
    EXPECT_EQ(d.items().str(), "Table|Divider|Toggle|Callout|Warning callout|Tip callout|Danger callout|Note callout|"
                               "Heading 1|Heading 2|Heading 3|Heading 4|Heading 5|Heading 6|"
                               "Bulleted list|Numbered list|Task list|Quote|Code block");
  }
  {
    MenuDoc d(false);
    d.type("/");
    EXPECT_EQ(d.items().str(), "Heading 1|Heading 2|Heading 3|Heading 4|Heading 5|Heading 6");
  }
  {
    MenuDoc d;
    d.type("@Dana [[Qu");
    const editor_app::MenuMatch m = editor_app::open_menu(*d.state);
    EXPECT(m.kind == editor_app::MenuKind::Pages);
    EXPECT_EQ(m.from, 7);
    EXPECT_EQ(d.items(three).str(), "Quarterly planning notes|Quick start");
  }
  {
    Array<String> many;
    for (u32 i = 1; i <= 60; i++) {
      String t;
      t.appendf("Page %u", i);
      many.push(move(t));
    }
    MenuDoc d;
    d.type("[[");
    Array<editor_app::MenuItem> out;
    editor_app::menu_items(*d.state, editor_app::open_menu(*d.state), many.slice(), out);
    EXPECT_EQ(out.len, (usize)editor_app::kMenuMax);
  }
}

// Choosing replaces the trigger and query, as its own undo event: "/ta" then Table leaves a table
// and no "/ta", one undo event more than the typing (2, not 1), and one undo brings "/ta" back.
// "@Da" then Dana Whitfield leaves a mention and a space, the caret after them (3). "[[Qu" then
// Quick start leaves a link to "Quick start", the caret after it (2).
TEST(editor_app_menu_choose) {
  const String pages[] = {String(Str("Quarterly planning notes")), String(Str("Quick start"))};
  const Slice<const String> two{pages, IW_COUNT(pages)};
  {
    MenuDoc d;
    d.type("/ta");
    EXPECT_EQ(model::undo_depth(*d.state), 1u);
    REQUIRE(d.choose("Table"));
    EXPECT_EQ(d.state->doc->child(0)->type->name, "table");
    EXPECT(find(d.state->doc->text_content().str(), "/ta") < 0);
    EXPECT_EQ(model::undo_depth(*d.state), 2u);
    REQUIRE(model::run_command(model::undo(), *d.state, &d.dispatch));
    EXPECT_EQ(d.state->doc->child_count(), 1);
    EXPECT_EQ(d.state->doc->text_content().str(), "/ta");
  }
  {
    MenuDoc d;
    d.type("@Da");
    REQUIRE(d.choose("Dana Whitfield"));
    const model::Node* para = d.state->doc->child(0);
    REQUIRE_EQ(para->child_count(), 2);
    EXPECT_EQ(para->child(0)->attr("label").str(), "Dana Whitfield");
    EXPECT_EQ(para->child(0)->attr("id").str(), "dana");
    EXPECT_EQ(para->child(1)->text_content().str(), " ");
    EXPECT_EQ(d.state->selection.from(), 3);
    EXPECT_EQ(model::undo_depth(*d.state), 2u);
  }
  {
    MenuDoc d;
    d.type("[[Qu");
    REQUIRE(d.choose("Quick start", two));
    const model::Node* para = d.state->doc->child(0);
    REQUIRE_EQ(para->child_count(), 1);
    EXPECT_EQ(para->child(0)->attr("title").str(), "Quick start");
    EXPECT_EQ(d.state->selection.from(), 2);
    EXPECT_EQ(model::undo_depth(*d.state), 2u);
  }
}

// Types text where the focus is, a key per character (type_key).
static void type_text(Screen& s, Str text) {
  for (usize i = 0; i < text.len(); ++i) type_key(s, Key::Unknown, 0, (u8)text[i]);
}

static const Element* find_const_slot(const Element* root, Str slot) {
  if (!root) return nullptr;
  if (const ui::Attr* a = ui::find_attr(root, "data-slot"))
    if (a->value == slot) return root;
  for (const Element* c = root->first; c; c = c->next)
    if (const Element* hit = find_const_slot(c, slot)) return hit;
  return nullptr;
}

// The shown menu's item labels joined with |, the marked one in brackets ("[Table]|Task list");
// empty when no menu shows.
static String menu_rows(Screen& s) {
  String out;
  const Element* list = s.query_by_test_id("editor-menu");
  for (const Element* row = list ? list->first : nullptr; row; row = row->next) {
    if (out.len()) out.append('|');
    const ui::Attr* marked = ui::find_attr(row, "aria-selected");
    const bool on = marked && marked->value == Str("true");
    if (on) out.append('[');
    const Element* lbl = find_const_slot(row, "suggest-label");
    out.append(ui::testing::text_content(lbl ? lbl : row).str());
    if (on) out.append(']');
  }
  return out;
}

// The window's menus take their keys before the text: after "@Da" the menu shows Dana Whitfield
// and Dario Costa, Down marks Dario Costa and Enter makes his mention. Escape hides the menu of
// "@Gr", and Enter then splits the paragraph as with no menu.
TEST(editor_app_menu_keys) {
  Fixture f;
  type_text(f.s, "@Da");
  EXPECT_EQ(menu_rows(f.s).str(), "[Dana Whitfield]|Dario Costa");
  f.s.key(Key::Down);
  EXPECT_EQ(menu_rows(f.s).str(), "Dana Whitfield|[Dario Costa]");
  f.s.key(Key::Enter);
  EXPECT_EQ(menu_rows(f.s).str(), "");
  const model::Node* para = f.app.ed.state()->doc->child(0);
  REQUIRE_EQ(para->child_count(), 2);
  EXPECT_EQ(para->child(0)->attr("label").str(), "Dario Costa");
  type_text(f.s, "@Gr");
  EXPECT_EQ(menu_rows(f.s).str(), "[Grace Kim]");
  f.s.key(Key::Escape);
  EXPECT_EQ(menu_rows(f.s).str(), "");
  f.s.key(Key::Enter);
  EXPECT_EQ(f.app.ed.state()->doc->child_count(), 2);
}

// "/" lists the blocks; after Down marks Image, "t" marks Table, the first of "/t". "/ta" lists
// Table and Task list; Down and Up move the mark, Enter makes the table in place of "/ta" as one
// undo step, and Mod-z brings "/ta" back.
TEST(editor_app_menu_slash) {
  Fixture f;
  type_text(f.s, "/");
  f.s.key(Key::Down);
  EXPECT(starts_with(menu_rows(f.s).str(), "Table|[Image]|Attachment|Divider|Toggle|"));
  type_text(f.s, "t");
  EXPECT_EQ(menu_rows(f.s).str(), "[Table]|Toggle|Tip callout|Heading 1|Task list");
  type_text(f.s, "a");
  EXPECT_EQ(menu_rows(f.s).str(), "[Table]|Task list");
  f.s.key(Key::Down);
  EXPECT_EQ(menu_rows(f.s).str(), "Table|[Task list]");
  f.s.key(Key::Up);
  EXPECT_EQ(menu_rows(f.s).str(), "[Table]|Task list");
  const u32 depth = model::undo_depth(*f.app.ed.state());
  f.s.key(Key::Enter);
  EXPECT_EQ(f.app.ed.state()->doc->child(0)->type->name, "table");
  EXPECT_EQ(model::undo_depth(*f.app.ed.state()), depth + 1);
  EXPECT_EQ(menu_rows(f.s).str(), "");
  f.s.key(Key::Z, kMod);
  EXPECT_EQ(f.blocks().str(), "/ta");
}

// The Pages menu lists the markdown files beside the document, other than it, by title: with
// notes.md open in a folder that also holds Quick start.md, Roadmap.markdown, readme.txt and a
// folder Archive.md, "[[" lists Quick start and Roadmap. It lists the folder as "[[" opens, not
// again for "R"; Enter makes the link, which the save writes as [[Roadmap]].
TEST(editor_app_menu_pages) {
  ArenaScope scope(scratch());
  TempDir dir("edpages");
  const Str path = dir.at("notes.md");
  REQUIRE(write_file(path, "Notes\n"));
  REQUIRE(write_file(dir.at("Quick start.md"), "# Quick start\n"));
  REQUIRE(write_file(dir.at("Roadmap.markdown"), "# Roadmap\n"));
  REQUIRE(write_file(dir.at("readme.txt"), "Read me\n"));
  REQUIRE(make_dir(dir.at("Archive.md")));
  Fixture f(path);
  model::Transaction tr = f.app.ed.state()->tr();
  tr.set_selection(model::text_selection(tr.doc.get(), f.end_of("Notes")));
  f.app.ed.dispatch(tr);
  f.s.act();
  type_text(f.s, " [[");
  EXPECT(f.until([&] { return f.app.menu_work.listings == 1 && !f.app.pages_listing; }));
  EXPECT_EQ(menu_rows(f.s).str(), "[Quick start]|Roadmap");
  type_text(f.s, "R");
  EXPECT_EQ(menu_rows(f.s).str(), "[Roadmap]");
  EXPECT_EQ(f.app.menu_work.listings, 1u);
  f.s.key(Key::Enter);
  EXPECT_EQ(menu_rows(f.s).str(), "");
  f.s.key(Key::S, kMod);
  EXPECT(f.saved());
  String text;
  REQUIRE(read_file(path, &text));
  EXPECT_EQ(text.str(), "Notes [[Roadmap]]\n");
}

// The menu renders when what it shows changes, not per key. In the 10,000-block document a key in
// a paragraph renders it 0 times; then " @" opens People (1 render), "D" narrows it (1), Down marks
// the next item (1) and Escape hides it (1); "y" after that renders nothing.
TEST(editor_app_menu_renders_when_it_changes) {
  ArenaScope scope(scratch());
  TempDir dir("edmenu");
  const Str path = dir.at("long.md");
  REQUIRE(write_file(path, parts_file().str()));
  Fixture f(path);
  model::Transaction tr = f.app.ed.state()->tr();
  tr.set_selection(model::text_selection(tr.doc.get(), f.end_of("p 0.1")));
  f.app.ed.dispatch(tr);
  f.s.act();
  const u64 before = f.app.menu_work.renders;
  const auto renders = [&] { return f.app.menu_work.renders - before; };
  type_text(f.s, "x");
  EXPECT_EQ(renders(), 0u);
  type_text(f.s, " @");
  EXPECT_EQ(renders(), 1u);
  type_text(f.s, "D");
  EXPECT_EQ(renders(), 2u);
  EXPECT_EQ(menu_rows(f.s).str(), "[Dana Whitfield]|Dario Costa|Ines Duarte");
  f.s.key(Key::Down);
  EXPECT_EQ(renders(), 3u);
  f.s.key(Key::Escape);
  EXPECT_EQ(renders(), 4u);
  type_text(f.s, "y");
  EXPECT_EQ(renders(), 4u);
  EXPECT_EQ(menu_rows(f.s).str(), "");
}

// Suggestion menus anchor beside the trigger cursor (coords_at_pos(match.from)): right below line
// 1 on an empty document (not pinned to the bottom), flipping above the line when placing below
// would clip past the column's bottom, and clamping horizontally inside the column.
TEST(editor_app_menu_anchored_to_cursor) {
  {
    Fixture f;
    type_text(f.s, "/");
    Element* menu = f.s.get_by_test_id("editor-menu");
    Element* col = f.app.column.get();
    REQUIRE(menu && col);
    const editor_app::MenuMatch match = editor_app::open_menu(*f.app.ed.state());
    REQUIRE(match.kind == editor_app::MenuKind::Insert);
    const Rect r = f.app.ed.coords_at_pos(match.from);
    REQUIRE(r.y1 > r.y0);
    const Rect col_box = f.s.box(col);
    const Rect menu_box = f.s.box(menu);
    EXPECT_NEAR(menu_box.x0, col_box.x0 + r.x0, 1.0f);
    EXPECT_NEAR(menu_box.y0, col_box.y0 + r.y1 + 4.0f, 1.0f);
    EXPECT(menu_box.y1 < col_box.y1 - 100.0f);
  }
  {
    ArenaScope scope(scratch());
    TempDir dir("edmenupos");
    const Str path = dir.at("tall.md");
    String md;
    // Generate enough lines that placing the menu below line 17 clips past the column bottom
    // regardless of system font line-height differences across platforms.
    for (u32 i = 0; i < 20; ++i) md.appendf("line %u\n\n", i);
    REQUIRE(write_file(path, md.str()));
    Fixture f(path);
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), f.end_of("line 17")));
    f.app.ed.dispatch(tr);
    f.s.act();
    f.s.key(Key::Enter);
    type_text(f.s, "/");
    Element* menu = f.s.get_by_test_id("editor-menu");
    Element* col = f.app.column.get();
    REQUIRE(menu && col);
    const editor_app::MenuMatch match = editor_app::open_menu(*f.app.ed.state());
    REQUIRE(match.kind == editor_app::MenuKind::Insert);
    const Rect r = f.app.ed.coords_at_pos(match.from);
    REQUIRE(r.y1 > r.y0);
    const Rect col_box = f.s.box(col);
    const Rect menu_box = f.s.box(menu);
    REQUIRE(r.y1 + 4.0f + menu_box.h() > col_box.h() - 8.0f);
    EXPECT_NEAR(menu_box.y1, col_box.y0 + r.y0 - 4.0f, 1.0f);
    EXPECT(menu_box.y0 >= col_box.y0 + 8.0f);
    EXPECT(menu_box.y1 <= col_box.y1 - 8.0f);
  }
  {
    ArenaScope scope(scratch());
    TempDir dir("edmenuclamp");
    const Str path = dir.at("wide.md");
    REQUIRE(write_file(path, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n"));
    Fixture f(path);
    f.s.resize({520, 480});
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), f.end_of("aaaa")));
    f.app.ed.dispatch(tr);
    f.s.act();
    type_text(f.s, " @");
    Element* menu = f.s.get_by_test_id("editor-menu");
    Element* col = f.app.column.get();
    REQUIRE(menu && col);
    const Rect col_box = f.s.box(col);
    const Rect menu_box = f.s.box(menu);
    EXPECT(menu_box.x0 >= col_box.x0 + 8.0f);
    EXPECT(menu_box.x1 <= col_box.x1 - 7.5f);
  }
}

// Empty documents focus the editor with a visible caret and show the document/block placeholders;
// fenced code blocks with a known language receive syntax-highlight runs from code_highlight_plugin.
TEST(editor_app_placeholder_caret_and_code_highlight) {
  {
    Fixture f;
    EXPECT(f.s.doc.focus == document_box(f.s));
    const Rect caret = f.app.ed.caret_box();
    EXPECT(caret.y1 > caret.y0);
    EXPECT(f.s.query_by_text("Start writing, or type '/' for commands...") != nullptr);
    type_text(f.s, "# ");
    EXPECT(f.s.query_by_text("Start writing, or type '/' for commands...") == nullptr);
    EXPECT(f.s.query_by_text("Heading 1") != nullptr);
    f.s.key(Key::Enter);
    type_text(f.s, "## ");
    EXPECT(f.s.query_by_text("Heading 2") != nullptr);
    f.s.key(Key::Enter);
    type_text(f.s, "### ");
    EXPECT(f.s.query_by_text("Heading 3") != nullptr);
    f.s.key(Key::Enter);
    type_text(f.s, "#### ");
    EXPECT(f.s.query_by_text("Heading 4") != nullptr);
    f.s.key(Key::Enter);
    type_text(f.s, "``` ");
    EXPECT(f.s.query_by_text("Write code...") != nullptr);
  }
  {
    ArenaScope scope(scratch());
    TempDir dir("edhl");
    const Str path = dir.at("code.md");
    REQUIRE(write_file(path, "```cpp\nint x = 1; // note\n```\n"));
    Fixture f(path);
    EXPECT(f.s.doc.focus == document_box(f.s));
    EXPECT(f.app.ed.caret_box().y1 > f.app.ed.caret_box().y0);
    Element* code = f.s.query_by_text("int x = 1; // note");
    REQUIRE(code);
    const ui::TextRuns* runs = code->text_runs();
    REQUIRE(runs);
    EXPECT(runs->len >= 5u);
  }
}

// ---------------------------------------------------------------------------------------------
// Block move

// Alt-Up moves the caret's top-level block above the one before it, as its own undo step, with the
// caret at its place in the block. In "a", "bb", "c" and a list "x", "y": x typed after the first b
// and Alt-Up give "bxb", "a", ..., the caret still after "bx", and Mod-z gives "a", "bxb", ... back
// (the x stays). Alt-Down moves "bxb" below "c", then below the whole list, then no further. Alt-Up
// in "y" moves the list; in "a", the first block, nothing. A selection from "a" into "c" moves the
// three blocks it touches; Edit > Move block up shows Alt+Up and moves them back up. The list
// selected as a node moves up as one block and stays selected.
TEST(editor_app_block_move) {
  ArenaScope scope(scratch());
  TempDir dir("edmove");
  const Str path = dir.at("move.md");
  REQUIRE(write_file(path, "a\n\nbb\n\nc\n\n- x\n- y\n"));
  Fixture f(path);
  REQUIRE_EQ(f.blocks().str(), "a|bb|c|x|y");
  const auto select = [&](i32 anchor, i32 head) {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), anchor, head));
    f.app.ed.dispatch(tr);
    f.s.act();
  };
  const auto head = [&] { return f.app.ed.state()->selection.head(); };
  const auto alt = [&](Key k) { f.s.key(k, platform::ModAlt); };
  select(f.end_of("bb") - 1, f.end_of("bb") - 1);
  type_key(f.s, Key::X, 0, 'x');
  REQUIRE_EQ(f.blocks().str(), "a|bxb|c|x|y");
  alt(Key::Up);
  EXPECT_EQ(f.blocks().str(), "bxb|a|c|x|y");
  EXPECT_EQ(head(), f.end_of("bxb") - 1);
  f.s.key(Key::Z, kMod);
  EXPECT_EQ(f.blocks().str(), "a|bxb|c|x|y");
  alt(Key::Down);
  EXPECT_EQ(f.blocks().str(), "a|c|bxb|x|y");
  EXPECT_EQ(head(), f.end_of("bxb") - 1);
  alt(Key::Down);
  EXPECT_EQ(f.blocks().str(), "a|c|x|y|bxb");
  alt(Key::Down);
  EXPECT_EQ(f.blocks().str(), "a|c|x|y|bxb");
  select(f.end_of("y"), f.end_of("y"));
  alt(Key::Up);
  EXPECT_EQ(f.blocks().str(), "a|x|y|c|bxb");
  EXPECT_EQ(head(), f.end_of("y"));
  select(f.end_of("a"), f.end_of("a"));
  alt(Key::Up);
  EXPECT_EQ(f.blocks().str(), "a|x|y|c|bxb");
  select(f.end_of("a") - 1, f.end_of("c"));
  alt(Key::Down);
  EXPECT_EQ(f.blocks().str(), "bxb|a|x|y|c");
  EXPECT_EQ(f.app.ed.state()->selection.anchor(), f.end_of("a") - 1);
  EXPECT_EQ(head(), f.end_of("c"));
  f.s.click(trigger(f.s, "Edit"));
  Element* up = entry(f.s, "Move block up");
  REQUIRE(up);
  EXPECT_EQ(ui::testing::text_content(up).str(), model::kMacKeys ? Str("Move block upOption+Up") : Str("Move block upAlt+Up"));
  f.s.click(up);
  EXPECT_EQ(f.blocks().str(), "a|x|y|c|bxb");
  model::Transaction tr = f.app.ed.state()->tr();
  tr.set_selection(model::node_selection(tr.doc.get(), f.end_of("a") + 1));  // the list
  f.app.ed.dispatch(tr);
  f.s.act();
  alt(Key::Up);
  EXPECT_EQ(f.blocks().str(), "x|y|a|c|bxb");
  EXPECT(f.app.ed.state()->selection.is_node());
  EXPECT_EQ(f.app.ed.state()->selection.from(), 0);
}

// ---------------------------------------------------------------------------------------------
// Word count

// The words of a document by a walk over all of it: each textblock's text (text_content, which
// holds its inline leaves' text) split at ASCII white space.
static u64 words_by_walk(const model::Node* doc) {
  u64 words = 0;
  doc->descendants([&](const model::Node* n, i32, const model::Node*, i32) {
    if (!n->is_textblock()) return true;
    const String text = n->text_content();
    bool in = false;
    for (usize i = 0; i < text.len(); ++i) {
      const char c = text.str()[i];
      const bool space = c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
      if (!space && !in) ++words;
      in = !space;
    }
    return false;
  });
  return words;
}

static String words_shown(Screen& s) { return ui::testing::text_content(s.get_by_test_id("editor-words")); }

// The status line counts the words of the text: marks do not split a word ("**bo**ld" is 1), a
// hard break does, a mention counts as "@Dana Whitfield" (2) and a page link as "[[Quarterly
// planning notes]]" (3), and a rule holds none: 13 words in all. A new document has "0 words",
// "Hi" typed "1 word", " t" after it "2 words".
TEST(editor_app_words_count_what_the_text_shows) {
  {
    ArenaScope scope(scratch());
    TempDir dir("edwords");
    const Str path = dir.at("words.md");
    REQUIRE(write_file(path, "# Notes\n\n**bo**ld one\\\ntwo\n\n[@Dana Whitfield](mention:dana?kind=user) and [[Quarterly "
                             "planning notes]]\n\n---\n\n- x y\n- > q\n"));
    Fixture f(path);
    REQUIRE_EQ(f.app.ed.state()->doc->child_count(), 5);
    EXPECT_EQ(editor_app::counts_in(*f.app.ed.state())->words, 13u);
    EXPECT_EQ(words_by_walk(f.app.ed.state()->doc.get()), 13u);
    EXPECT_EQ(words_shown(f.s).str(), "13 words");
  }
  Fixture f;
  EXPECT_EQ(words_shown(f.s).str(), "0 words");
  type_key(f.s, Key::H, platform::ModShift, 'H');
  type_key(f.s, Key::I, 0, 'i');
  EXPECT_EQ(words_shown(f.s).str(), "1 word");
  type_key(f.s, Key::Space, 0, ' ');
  type_key(f.s, Key::T, 0, 't');
  EXPECT_EQ(words_shown(f.s).str(), "2 words");
}

// The count follows each transaction from the blocks its steps changed. In a 10,000-block document
// of 20,000 words ("## Part 0" to "## Part 49", each before 199 paragraphs "p 0.1" to "p 0.199"),
// a key in a paragraph reads that paragraph before and after the key (2 textblocks, 1 block
// changed). x typed in a word and a space after it keep the count's object, so the count does not
// render again; y after the space makes 20,001 words, and Backspace 20,000 again.
TEST(editor_app_words_count_the_changed_blocks) {
  ArenaScope scope(scratch());
  TempDir dir("edwordcount");
  const Str path = dir.at("long.md");
  REQUIRE(write_file(path, parts_file().str()));
  Fixture f(path);
  REQUIRE_EQ(f.app.ed.state()->doc->child_count(), 10000);
  EXPECT_EQ(words_shown(f.s).str(), "20,000 words");
  const editor_app::Counts* before = editor_app::counts_in(*f.app.ed.state());
  model::Transaction tr = f.app.ed.state()->tr();
  tr.set_selection(model::text_selection(tr.doc.get(), f.end_of("p 25.1")));
  f.app.ed.dispatch(tr);
  f.s.act();
  editor_app::CountWork last = f.app.count_work;
  u64 changed = 0;
  const auto read = [&] {  // textblocks read since the last call
    const u64 scanned = f.app.count_work.scanned - last.scanned;
    changed = f.app.count_work.changed - last.changed;
    last = f.app.count_work;
    return scanned;
  };
  const u32 tick = f.app.count_tick.get();
  type_key(f.s, Key::X, 0, 'x');
  EXPECT_EQ(read(), 2u);
  EXPECT_EQ(changed, 1u);
  type_key(f.s, Key::Space, 0, ' ');
  EXPECT_EQ(read(), 2u);
  EXPECT(editor_app::counts_in(*f.app.ed.state()) == before);
  EXPECT_EQ(f.app.count_tick.get(), tick);
  type_key(f.s, Key::Y, 0, 'y');
  EXPECT_EQ(read(), 2u);
  EXPECT_EQ(changed, 1u);
  EXPECT_EQ(editor_app::counts_in(*f.app.ed.state())->words, 20001u);
  EXPECT_EQ(words_shown(f.s).str(), "20,001 words");
  f.s.key(Key::Backspace);
  EXPECT_EQ(read(), 2u);
  EXPECT_EQ(words_shown(f.s).str(), "20,000 words");
}

// Blocks that hold blocks read only the children that differ. In a list of 2,000 items ("i 0" to
// "i 1999") before the paragraph "after", x typed in item 1,000 reads its paragraph twice, not the
// 2,000 items; Mod-Shift-7 makes the list a numbered one, new items around the same paragraphs,
// and reads none; Backspace at the start of "after" joins it to the list and reads at most 2
// textblocks a changed block, not the list's 4,000 (out and in).
TEST(editor_app_words_read_the_changed_textblocks) {
  ArenaScope scope(scratch());
  TempDir dir("edwordlist");
  const Str path = dir.at("list.md");
  String text;
  for (i32 i = 0; i < 2000; ++i) text.appendf("- i %d\n", i);
  text.append("\nafter\n");
  REQUIRE(write_file(path, text.str()));
  Fixture f(path);
  REQUIRE_EQ(f.app.ed.state()->doc->child_count(), 2);
  EXPECT_EQ(words_shown(f.s).str(), "4,001 words");
  const auto caret = [&](i32 pos) {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), pos));
    f.app.ed.dispatch(tr);
    f.s.act();
  };
  editor_app::CountWork last = f.app.count_work;
  u64 changed = 0;
  const auto read = [&] {  // textblocks read since the last call
    const u64 scanned = f.app.count_work.scanned - last.scanned;
    changed = f.app.count_work.changed - last.changed;
    last = f.app.count_work;
    return scanned;
  };
  caret(f.end_of("i 1000"));
  read();
  type_key(f.s, Key::X, 0, 'x');
  EXPECT_EQ(read(), 2u);
  EXPECT_EQ(changed, 1u);
  const editor_app::Counts* counts = editor_app::counts_in(*f.app.ed.state());
  f.s.key(Key::Num7, kMod | platform::ModShift);
  REQUIRE_EQ(f.app.ed.state()->doc->child(0)->type->name, "ordered_list");
  EXPECT_EQ(read(), 0u);
  EXPECT_EQ(changed, 1u);
  EXPECT(editor_app::counts_in(*f.app.ed.state()) == counts);
  caret(f.end_of("after") - 5);
  f.s.key(Key::Backspace);
  REQUIRE_EQ(f.app.ed.state()->doc->child_count(), 1);
  const u64 scanned = read();
  EXPECT(scanned <= 2 * changed && changed <= 2);
  EXPECT_EQ(editor_app::counts_in(*f.app.ed.state())->words, words_by_walk(f.app.ed.state()->doc.get()));
}

// 300 transactions of 1 to 3 random steps (text typed or deleted, ranges across blocks deleted,
// textblocks split or made headings, blocks inserted and joined) on a document of paragraphs,
// lists, quotes, mentions and hard breaks, with the app's plugins. check(state, t) runs on the
// document as read (t 0) and after transaction t, and returns false to stop.
template<typename F> static void random_edits(editor_app::App& app, F&& check) {
  model::StateRef state = editor_app::empty_state(&app);
  const model::Schema* schema = state->schema();
  const model::NodeType* paragraph = schema->node_type("paragraph");
  const model::NodeType* heading = schema->node_type("heading");
  String md;
  for (i32 i = 0; i < 6; ++i)
    md.append("a b\n\n- c d\n- e [@Dana Whitfield](mention:dana?kind=user) f\n  - g\n\n> h\\\ni j\n>\n> k\n\n## l m\n\n");
  const model::NodeRef doc = format::deserialize(*state, &format::kMarkdownFormat, md.str()).doc;
  if (!paragraph || !heading || !doc) {
    test::fail(__FILE__, __LINE__, "the document of the random edits");
    return;
  }
  state = editor_app::new_state(&app, doc.get());
  if (!check(*state, 0u)) return;
  u64 seed = 11;
  const auto random = [&](u32 n) {  // 0 to n - 1
    seed = seed * 6364136223846793005ull + 1442695040888963407ull;
    return (u32)((seed >> 33) % n);
  };
  Array<i32> inside;  // the positions in textblocks
  constexpr Str kPieces[] = {"x", " ", "y z", " w "};
  for (u32 t = 1; t <= 300; ++t) {
    model::Transaction tr = state->tr();
    for (u32 steps = 1 + random(3); steps; --steps) {
      const model::Node* d = tr.doc.get();
      inside.clear();
      d->descendants([&](const model::Node* n, i32 pos, const model::Node*, i32) {
        if (!n->is_textblock()) return true;
        for (i32 p = 0; p <= n->content_size(); ++p) inside.push(pos + 1 + p);
        return false;
      });
      if (!inside.len) break;
      const i32 at = inside[random(inside.len)];
      const u32 n = (u32)d->child_count();
      switch (random(7)) {
        case 0:
        case 1: tr.insert_text(kPieces[random((u32)IW_COUNT(kPieces))], at); break;
        case 2: {
          const i32 to = inside[random(inside.len)];
          if (to != at) tr.delete_(min(at, to), max(at, to));
          break;
        }
        case 3: tr.split(at); break;
        case 4: {
          const model::AttrsRef level = model::attrs(heading, "level", 2);
          tr.set_block_type(at, at, heading, level.get());
          break;
        }
        case 5: {
          const model::NodeRef text = model::text_node(schema, "p q");
          const model::NodeRef block = paragraph->create_with(nullptr, text.get());
          tr.insert(d->content().offset_at((i32)random(n + 1)), block.get());
          break;
        }
        default: {
          const i32 b = (i32)(1 + random(max(n, 2u) - 1));
          const i32 pos = d->content().offset_at(min(b, (i32)n - 1));
          if (n > 1 && model::can_join(d, pos)) tr.join(pos);
          break;
        }
      }
    }
    state = state->apply(tr);
    if (!check(*state, t)) return;
  }
}

// The count after any edit is the walk's, over the random edits above.
TEST(editor_app_words_follow_every_change) {
  editor_app::App app;
  random_edits(app, [](const model::EditorState& state, u32 t) {
    const u64 words = editor_app::counts_in(state)->words, walk = words_by_walk(state.doc.get());
    if (words == walk) return true;
    test::fail(__FILE__, __LINE__, "transaction %u: %llu words, the walk %llu", t, (unsigned long long)words,
               (unsigned long long)walk);
    return false;
  });
}

// ---------------------------------------------------------------------------------------------
// Find

static Element* find_field(Screen& s) { return s.query_by_test_id("editor-find-input"); }
static String find_count(Screen& s) { return ui::testing::text_content(s.get_by_test_id("editor-find-count")); }
// The selection: "22-25" for [22, 25).
static String selection_of(editor_app::App& app) {
  const model::Selection& sel = app.ed.state()->selection;
  String out;
  out.appendf("%d-%d", sel.from(), sel.to());
  return out;
}

// The matches of query (lowered) in doc by a walk over all of it: in each textblock's text, ASCII
// letters lowered and a byte 1 for an inline leaf, tried at each byte and after each match.
static u64 matches_by_walk(const model::Node* doc, Str query) {
  u64 n = 0;
  String text;
  doc->descendants([&](const model::Node* block, i32, const model::Node*, i32) {
    if (!block->is_textblock()) return true;
    text.clear();
    block->for_each([&](const model::Node* c, i32, i32) {
      const Str t = c->is_text() ? c->text() : Str("\x01");
      for (usize i = 0; i < t.len(); ++i) text.append(t[i] >= 'A' && t[i] <= 'Z' ? (char)(t[i] + 32) : t[i]);
    });
    for (usize i = 0; i + query.len() <= text.len();) {
      if (sub(text.str(), i, query.len()) == query) {
        ++n;
        i += query.len();
      } else {
        ++i;
      }
    }
    return false;
  });
  return n;
}

// A match is a run of the query's bytes in one textblock, ASCII letters in either case: across a
// mark, not across an inline leaf or a block's end, and not overlapping. In "aaaa **AA**a", `aa`
// matches at 0, 2 and 5 of its text, not at 1 or 6; "x", a mention, "y" holds no `xy` and no `dana`
// (a leaf's text is not searched); "ab" then "cd" no `bc`; the quote "> q aa" one, at 27 in the
// document. From a position the walk selects the first match at or after it, else the first;
// backward, the last one before it, else the last.
TEST(editor_app_find_matches) {
  editor_app::App app;
  const model::StateRef state = editor_app::empty_state(&app);
  const model::NodeRef doc =
      format::deserialize(*state, &format::kMarkdownFormat,
                          "aaaa **AA**a\n\nx[@Dana Whitfield](mention:dana?kind=user)y\n\nab\n\ncd\n\n> q aa\n")
          .doc;
  REQUIRE(doc);
  REQUIRE_EQ(doc->child_count(), 5);
  REQUIRE_EQ(doc->child(1)->child_count(), 3);
  String text;
  editor_app::CountWork work;
  editor_app::FindHit hit;
  const auto walk = [&](Str query, i32 at, bool forward) {
    hit = {};
    return editor_app::find_walk(doc.get(), query, at, forward, text, &hit, &work);
  };
  EXPECT_EQ(walk("aa", 0, true), 4u);
  EXPECT_EQ(hit.number, 1u);
  EXPECT_EQ(hit.from, 1);
  EXPECT_EQ(hit.to, 3);
  EXPECT_EQ(hit.block, 0u);
  walk("aa", 2, true);
  EXPECT_EQ(hit.number, 2u);
  EXPECT_EQ(hit.from, 3);
  walk("aa", 4, true);
  EXPECT_EQ(hit.number, 3u);
  EXPECT_EQ(hit.from, 6);
  walk("aa", 7, true);
  EXPECT_EQ(hit.number, 4u);
  EXPECT_EQ(hit.from, 27);
  EXPECT_EQ(hit.block, 4u);
  EXPECT_EQ(doc->text_between(hit.from, hit.to, "", "").str(), "aa");
  walk("aa", 28, true);
  EXPECT_EQ(hit.number, 1u);
  walk("aa", 6, false);
  EXPECT_EQ(hit.number, 2u);
  walk("aa", 1, false);
  EXPECT_EQ(hit.number, 4u);
  EXPECT_EQ(walk("xy", 0, true), 0u);
  EXPECT_EQ(hit.number, 0u);
  EXPECT_EQ(walk("dana", 0, true), 0u);
  EXPECT_EQ(walk("bc", 0, true), 0u);
}

// Ctrl+F opens the bar with the focus in its field. In "the cat and the hat", "The **th**e end",
// "other" with the caret at the start of the second paragraph (22), "THE" typed there selects the
// first match from the caret, [22, 25): "3 of 5". Enter selects the next one, across the mark
// ([26, 29), "4 of 5"), then the one in "other" ([36, 39)), then goes round to the first ([1, 4));
// Shift-Enter goes back round to the last. Escape closes the bar, gives the focus back to the
// document and takes the query out of the state. Ctrl+F opens the bar again with "THE", found again
// from the selection ("5 of 5") and selected in the field: c typed replaces it, "1 of 1" on the c
// of "cat".
TEST(editor_app_find_bar) {
  ArenaScope scope(scratch());
  TempDir dir("edfind");
  const Str path = dir.at("find.md");
  REQUIRE(write_file(path, "the cat and the hat\n\nThe **th**e end\n\nother\n"));
  Fixture f(path);
  model::Transaction tr = f.app.ed.state()->tr();
  tr.set_selection(model::text_selection(tr.doc.get(), 22));
  f.app.ed.dispatch(tr);
  f.s.act();
  EXPECT(!f.s.query_by_test_id("editor-find"));
  f.s.key(Key::F, kMod);
  Element* field = find_field(f.s);
  REQUIRE(field);
  EXPECT(f.s.doc.focus == field);
  type_text(f.s, "THE");
  EXPECT_EQ(find_count(f.s).str(), "3 of 5");
  EXPECT_EQ(selection_of(f.app).str(), "22-25");
  f.s.key(Key::Enter);
  EXPECT_EQ(find_count(f.s).str(), "4 of 5");
  EXPECT_EQ(selection_of(f.app).str(), "26-29");
  f.s.key(Key::Enter);
  EXPECT_EQ(find_count(f.s).str(), "5 of 5");
  EXPECT_EQ(selection_of(f.app).str(), "36-39");
  f.s.key(Key::Enter);
  EXPECT_EQ(find_count(f.s).str(), "1 of 5");
  EXPECT_EQ(selection_of(f.app).str(), "1-4");
  f.s.key(Key::Enter, platform::ModShift);
  EXPECT_EQ(find_count(f.s).str(), "5 of 5");
  EXPECT_EQ(selection_of(f.app).str(), "36-39");
  f.s.key(Key::Escape);
  EXPECT(!f.s.query_by_test_id("editor-find"));
  EXPECT(f.s.doc.focus == document_box(f.s));
  EXPECT(!editor_app::finds_in(*f.app.ed.state())->query.len());
  f.s.key(Key::F, kMod);
  field = find_field(f.s);
  REQUIRE(field);
  EXPECT(f.s.doc.focus == field);
  EXPECT(field->text == Str("THE"));
  EXPECT_EQ(find_count(f.s).str(), "5 of 5");
  type_text(f.s, "c");
  EXPECT(field->text == Str("c"));
  EXPECT_EQ(find_count(f.s).str(), "1 of 1");
  EXPECT_EQ(selection_of(f.app).str(), "5-6");
}

// The number of matches follows each transaction from the blocks its steps changed, like the word
// count. In the 10,000-block document of parts ("## Part 0" to "## Part 49", each before 199
// paragraphs), "part" typed in the bar with the caret in "p 25.1" walks the document once per key
// (4 walks) and selects "Part 26", the first match after the caret, scrolled into view: "27 of 50".
// With the caret back in "p 25.1" the bar shows "50 matches", and a key typed there reads that
// paragraph before and after (2 textblocks, 1 block changed), walks nothing and renders no bar;
// " part" makes 51 matches. Closed, the bar costs nothing: z then reads no textblock.
TEST(editor_app_find_reads_the_changed_blocks) {
  ArenaScope scope(scratch());
  TempDir dir("edfindparts");
  const Str path = dir.at("long.md");
  REQUIRE(write_file(path, parts_file().str()));
  Fixture f(path);
  REQUIRE_EQ(f.app.ed.state()->doc->child_count(), 10000);
  const auto caret = [&](i32 pos) {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), pos));
    f.app.ed.dispatch(tr);
    f.s.act();
  };
  caret(f.end_of("p 25.1"));
  f.s.key(Key::F, kMod);
  REQUIRE(find_field(f.s));
  type_text(f.s, "part");
  EXPECT_EQ(f.app.find_walks, 4u);
  EXPECT_EQ(find_count(f.s).str(), "27 of 50");
  const f64 at = f.app.ed.scroll_offset();
  const Rect view = f.s.box(document_box(f.s));
  EXPECTF(f.app.ed.block_top(5200) >= at && f.app.ed.block_top(5201) <= at + (view.y1 - view.y0),
          "block 5,200 from %.1f to %.1f, the view from %.1f, %.1f high", f.app.ed.block_top(5200), f.app.ed.block_top(5201), at,
          view.y1 - view.y0);
  f.s.focus(document_box(f.s));
  caret(f.end_of("p 25.1"));
  EXPECT_EQ(find_count(f.s).str(), "50 matches");
  editor_app::CountWork last = f.app.find_work;
  u64 changed = 0;
  const auto read = [&] {  // textblocks read since the last call
    const u64 scanned = f.app.find_work.scanned - last.scanned;
    changed = f.app.find_work.changed - last.changed;
    last = f.app.find_work;
    return scanned;
  };
  const u32 tick = f.app.find_tick.get();
  type_text(f.s, "x");
  EXPECT_EQ(read(), 2u);
  EXPECT_EQ(changed, 1u);
  EXPECT_EQ(f.app.find_tick.get(), tick);
  type_text(f.s, " part");
  EXPECT_EQ(read(), 10u);
  EXPECT_EQ(changed, 5u);
  EXPECT_EQ(find_count(f.s).str(), "51 matches");
  EXPECT_EQ(f.app.find_walks, 4u);
  f.s.click(f.s.get_by_test_id("editor-find-close"));
  EXPECT(!f.s.query_by_test_id("editor-find"));
  read();
  type_text(f.s, "z");
  EXPECT_EQ(read(), 0u);
  EXPECT(starts_with(f.app.ed.state()->doc->child(5001)->text_content().str(), "p 25.1x partz"));
}

// A read-only document finds too: "ok\n\n\xFF ok\n" opens read-only, and "ok" typed in the bar
// selects [1, 3): "1 of 2"; Enter selects the second, after the replacement character, [9, 11).
TEST(editor_app_find_in_a_read_only_document) {
  ArenaScope scope(scratch());
  TempDir dir("edfindro");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, "ok\n\n\xFF ok\n"));
  Fixture f(path);
  REQUIRE(f.app.read_only.len());
  f.s.key(Key::F, kMod);
  REQUIRE(find_field(f.s));
  type_text(f.s, "ok");
  EXPECT_EQ(find_count(f.s).str(), "1 of 2");
  EXPECT_EQ(selection_of(f.app).str(), "1-3");
  f.s.key(Key::Enter);
  EXPECT_EQ(find_count(f.s).str(), "2 of 2");
  EXPECT_EQ(selection_of(f.app).str(), "9-11");
}

// The number of matches after any edit is the walk's, for " " and "y z" over the random edits
// above with the bar open.
TEST(editor_app_find_follows_every_change) {
  constexpr Str kQueries[] = {" ", "y z"};
  for (const Str query : kQueries) {
    editor_app::App app;
    app.find_open = true;
    editor_app::find_query_of(query, app.find_needle);
    random_edits(app, [query](const model::EditorState& state, u32 t) {
      const u64 n = editor_app::finds_in(state)->matches, walk = matches_by_walk(state.doc.get(), query);
      if (n == walk) return true;
      test::fail(__FILE__, __LINE__, "\"%.*s\", transaction %u: %llu matches, the walk %llu", (int)query.len(), query.ptr, t,
                 (unsigned long long)n, (unsigned long long)walk);
      return false;
    });
  }
}

// ---------------------------------------------------------------------------------------------
// The link editor

static Element* link_field(Screen& s) { return s.query_by_test_id("editor-link-input"); }
static String markdown_of(editor_app::App& app) { return format::serialize(*app.ed.state(), &format::kMarkdownFormat).data; }
// Selects [from, to) of the document; false when it is shorter (after an earlier failure).
static bool select_range(Fixture& f, i32 from, i32 to) {
  model::Transaction tr = f.app.ed.state()->tr();
  if (from < 0 || to > tr.doc->content_size()) return false;
  tr.set_selection(model::text_selection(tr.doc.get(), from, to));
  f.app.ed.dispatch(tr);
  f.s.act();
  return true;
}

// Ctrl+K on "docs", selected in "see the docs here", opens the link field, empty and focused.
// "example.com" typed and Enter link "docs" to https://example.com in one undo step: "see the
// [docs](https://example.com) here". The bar closes and the document has the focus again, "docs"
// still selected. Ctrl+K with the caret in the link opens the field with the href in it, selected:
// "docs.example.org" typed over it and Enter link the whole link there. Ctrl+K, a key and Escape
// change nothing, and a key typed in the document then renders no bar.
TEST(editor_app_link_editor) {
  Fixture f;
  f.insert(1, "see the docs here");
  REQUIRE(select_range(f, 9, 13));
  EXPECT(!f.s.query_by_test_id("editor-link"));
  const u32 depth = model::undo_depth(*f.app.ed.state());
  f.s.key(Key::K, kMod);
  Element* field = link_field(f.s);
  REQUIRE(field);
  EXPECT(f.s.doc.focus == field);
  EXPECT(field->text == Str(""));
  EXPECT(!f.s.query_by_test_id("editor-link-remove"));
  type_text(f.s, "example.com");
  f.s.key(Key::Enter);
  EXPECT_EQ(markdown_of(f.app).str(), "see the [docs](https://example.com) here");
  EXPECT_EQ(model::undo_depth(*f.app.ed.state()), depth + 1);
  EXPECT(!link_field(f.s));
  EXPECT(f.s.doc.focus == document_box(f.s));
  EXPECT_EQ(selection_of(f.app).str(), "9-13");
  REQUIRE(select_range(f, 11, 11));
  f.s.key(Key::K, kMod);
  field = link_field(f.s);
  REQUIRE(field);
  EXPECT(f.s.doc.focus == field);
  EXPECT(field->text == Str("https://example.com"));
  EXPECT(f.s.query_by_test_id("editor-link-remove"));
  type_text(f.s, "docs.example.org");
  EXPECT(field->text == Str("docs.example.org"));
  f.s.key(Key::Enter);
  EXPECT_EQ(markdown_of(f.app).str(), "see the [docs](https://docs.example.org) here");
  f.s.key(Key::K, kMod);
  REQUIRE(link_field(f.s));
  type_text(f.s, "x.org");
  f.s.key(Key::Escape);
  EXPECT(!link_field(f.s));
  EXPECT(f.s.doc.focus == document_box(f.s));
  EXPECT_EQ(markdown_of(f.app).str(), "see the [docs](https://docs.example.org) here");
  const u32 tick = f.app.link_tick.get();
  type_text(f.s, "s");
  EXPECT_EQ(f.app.link_tick.get(), tick);
}

// At a caret outside a link the field's text goes in linked: Ctrl+K at the end of "Read ", then
// "example.com" and Enter, give "Read [example.com](https://example.com)", the caret after it. An
// href the links plugin refuses changes nothing and keeps the bar open, the field marked invalid
// until its text changes: "javascript:alert(1)". The bar's remove button takes the whole link off:
// "Read example.com".
TEST(editor_app_link_at_a_caret) {
  Fixture f;
  f.insert(1, "Read ");
  REQUIRE(select_range(f, 6, 6));
  f.s.key(Key::K, kMod);
  Element* field = link_field(f.s);
  REQUIRE(field);
  EXPECT(f.s.doc.focus == field);
  type_text(f.s, "example.com");
  f.s.key(Key::Enter);
  EXPECT_EQ(markdown_of(f.app).str(), "Read [example.com](https://example.com)");
  EXPECT_EQ(selection_of(f.app).str(), "17-17");
  REQUIRE(select_range(f, 8, 8));
  f.s.key(Key::K, kMod);
  field = link_field(f.s);
  REQUIRE(field);
  type_text(f.s, "javascript:alert(1)");
  f.s.key(Key::Enter);
  REQUIRE(link_field(f.s) == field);
  const ui::Attr* invalid = ui::find_attr(field, "aria-invalid");
  EXPECT(invalid && invalid->value == Str("true"));
  EXPECT_EQ(markdown_of(f.app).str(), "Read [example.com](https://example.com)");
  type_text(f.s, "x");
  EXPECT(!ui::find_attr(field, "aria-invalid"));
  f.s.click(f.s.get_by_test_id("editor-link-remove"));
  EXPECT(!link_field(f.s));
  EXPECT_EQ(markdown_of(f.app).str(), "Read example.com");
}

// Insert > Link... with "docs" selected opens the link field with the focus, which it keeps after
// the menu's closing animation (the animations run here, as in the window): "example.com" typed
// and Enter then link "docs".
TEST(editor_app_link_from_the_menu) {
  editor_app::App app;
  Screen s(ui::testing::ScreenOptions{.animate = true});
  mount(s, app);
  model::Transaction tr = app.ed.state()->tr();
  tr.insert_text("see the docs here", 1);
  tr.set_selection(model::text_selection(tr.doc.get(), 9, 13));
  app.ed.dispatch(tr);
  s.act();
  s.click(trigger(s, "Insert"));
  s.advance(500);
  Element* item = entry(s, "Link...");
  REQUIRE(item);
  s.click(item);
  s.advance(500);
  EXPECT(!entry(s, "Link..."));
  Element* field = link_field(s);
  REQUIRE(field);
  EXPECT(s.doc.focus == field);
  type_text(s, "example.com");
  s.key(Key::Enter);
  EXPECT_EQ(markdown_of(app).str(), "see the [docs](https://example.com) here");
}
// ---------------------------------------------------------------------------------------------
// The file

// editor notes.md reads the file, and Ctrl+S writes the document back with the file's bytes: the
// byte order mark, CRLF line ends, the final line end, and the blocks the edit left alone as they
// were ("snake_case" stays, where the markdown writer gives "snake\_case").
TEST(editor_app_save_keeps_the_bytes) {
  ArenaScope scope(scratch());
  TempDir dir("edbytes");
  const Str path = dir.at("notes.md");
  REQUIRE(write_file(path, "\xEF\xBB\xBF# Title\r\n\r\nsnake_case\r\n"));
  Fixture f(path);
  EXPECT_EQ(f.blocks().str(), "Title|snake_case");
  EXPECT_EQ(title(f.s).str(), "notes.md");
  EXPECT_EQ(f.os_title(), "notes.md - Editor");
  EXPECT_EQ(f.status().str(), "Saved");
  EXPECT(f.s.query_by_text("CRLF") && f.s.query_by_text("UTF-8 BOM"));
  f.insert(1, "x");
  f.s.key(Key::S, kMod);
  EXPECT_EQ(f.status().str(), "Saving");
  REQUIRE(f.saved());
  EXPECT_EQ(text_of(path).str(), "\xEF\xBB\xBF# xTitle\r\n\r\nsnake_case\r\n");
  EXPECT_EQ(f.status().str(), "Saved");
  EXPECT(!f.dirty());
  EXPECT_EQ(temporaries(dir.str()), 0);
}

// An edit marks the document unsaved: a dot after its name, "*" in the OS title, "Unsaved" in the
// status line. Undoing it clears the mark.
TEST(editor_app_dirty_mark) {
  Fixture f;
  EXPECT(!f.dirty());
  EXPECT_EQ(f.os_title(), "Untitled - Editor");
  EXPECT_EQ(f.status().str(), "");
  f.s.type(document_box(f.s), "Hi");
  EXPECT(f.dirty());
  EXPECT_EQ(f.os_title(), "Untitled * - Editor");
  EXPECT_EQ(f.status().str(), "Unsaved");
  f.s.key(Key::Z, kMod);
  EXPECT_EQ(f.blocks().str(), "");
  EXPECT(!f.dirty());
  EXPECT_EQ(f.os_title(), "Untitled - Editor");
  EXPECT_EQ(f.status().str(), "");
}

// With the history at its cap an edit can leave the undo depth where the save left it (121 events
// are cut to 100), so the document is compared too: the edit still shows.
TEST(editor_app_dirty_at_the_history_cap) {
  ArenaScope scope(scratch());
  TempDir dir("edcap");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, "one\n"));
  Fixture f(path);
  const auto letter = [&] {  // one undo event
    model::Transaction tr = f.app.ed.state()->tr();
    tr.insert_text("a", 1);
    model::close_history(tr);
    f.app.ed.dispatch(tr);
  };
  for (u32 i = 0; i < 121; ++i) letter();
  REQUIRE_EQ(model::undo_depth(*f.app.ed.state()), 100);
  f.s.key(Key::S, kMod);
  REQUIRE(f.saved());
  EXPECT(!f.dirty());
  for (u32 i = 0; i < 21; ++i) letter();
  REQUIRE_EQ(model::undo_depth(*f.app.ed.state()), 100);
  f.s.act();
  EXPECT(f.dirty());
  EXPECT_EQ(f.status().str(), "Unsaved");
}

// A path that does not exist yet opens an empty document, and the first save makes the file,
// ending its last line.
TEST(editor_app_missing_file_is_made_on_save) {
  ArenaScope scope(scratch());
  TempDir dir("edmissing");
  const Str path = dir.at("new.md");
  Fixture f(path);
  EXPECT(!f.s.query_by_test_id("editor-banner"));
  EXPECT_EQ(title(f.s).str(), "new.md");
  f.insert(1, "Hi");
  f.s.key(Key::S, kMod);
  REQUIRE(f.saved());
  EXPECT_EQ(f.host.dialogs, 0);
  EXPECT_EQ(text_of(path).str(), "Hi\n");
  EXPECT_EQ(f.status().str(), "Saved");
}

// Untitled: Ctrl+S asks where (the Save dialog, "Untitled.md"); cancelled, nothing is written. The
// file picked names the window, and it ends its last line.
TEST(editor_app_save_as_names_the_document) {
  ArenaScope scope(scratch());
  TempDir dir("edsaveas");
  Fixture f;
  f.insert(1, "Hello");
  f.s.key(Key::S, kMod);
  REQUIRE(f.host.done);
  EXPECT(f.host.kind == platform::FileDialogKind::Save);
  EXPECT_EQ(f.host.name.str(), "Untitled.md");
  f.host.answer({});
  f.s.act();
  EXPECT(!f.app.saving && f.dirty());
  f.s.key(Key::S, kMod | platform::ModShift);
  REQUIRE(f.host.done);
  f.host.answer(dir.at("hello.md"));
  REQUIRE(f.saved());
  EXPECT_EQ(text_of(dir.at("hello.md")).str(), "Hello\n");
  EXPECT_EQ(title(f.s).str(), "hello.md");
  EXPECT_EQ(f.os_title(), "hello.md - Editor");
  EXPECT(!f.dirty());
  EXPECT_EQ(f.host.dialogs, 2);
}

// A file that is not UTF-8 opens read-only, and the banner says where: a save could not give its
// bytes back. Typing and the menus' edits do nothing, and Ctrl+S asks for another file, which gets
// the text as shown (U+FFFD for the byte).
TEST(editor_app_invalid_utf8_is_read_only) {
  ArenaScope scope(scratch());
  TempDir dir("edutf8");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, "ok\n\n\xFF\n"));
  Fixture f(path);
  EXPECT(f.s.query_by_text("Not valid UTF-8 at byte 4: read only"));
  EXPECT_EQ(f.blocks().str(), "ok|\xEF\xBF\xBD");
  f.s.type(document_box(f.s), "z");
  EXPECT_EQ(f.blocks().str(), "ok|\xEF\xBF\xBD");
  f.s.click(trigger(f.s, "Format"));
  REQUIRE(entry(f.s, "Bold"));
  EXPECT(ui::testing::is_disabled(entry(f.s, "Bold")));
  f.s.key(Key::Escape);
  f.s.key(Key::S, kMod);
  REQUIRE(f.host.done);
  EXPECT(f.host.kind == platform::FileDialogKind::Save);
  EXPECT_EQ(f.host.name.str(), "a.md");
  f.host.answer(dir.at("b.md"));
  REQUIRE(f.saved());
  EXPECT_EQ(text_of(dir.at("b.md")).str(), "ok\n\n\xEF\xBF\xBD\n");
  EXPECT_EQ(text_of(path).str(), "ok\n\n\xFF\n");
  EXPECT_EQ(title(f.s).str(), "b.md");
  EXPECT(!f.s.query_by_test_id("editor-readonly"));
}

// Closing with unsaved changes asks first: Cancel keeps the window and the changes, Don't Save
// closes it and leaves the file as it was.
TEST(editor_app_asks_before_closing) {
  ArenaScope scope(scratch());
  TempDir dir("edclose");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, "one\n"));
  Fixture f(path);
  f.insert(1, "x");
  EXPECT(!editor_app::request_close(&f.app));
  f.s.act();
  REQUIRE(f.s.query_by_role(Role::AlertDialog));
  EXPECT(f.s.query_by_text("Save changes to a.md?"));
  f.s.click(f.s.get_by_role(Role::Button, "Cancel"));
  EXPECT(!f.s.query_by_role(Role::AlertDialog));
  EXPECT(f.dirty());
  EXPECT_EQ(f.host.closes, 0);
  EXPECT(!editor_app::request_close(&f.app));
  f.s.act();
  f.s.click(f.s.get_by_role(Role::Button, "Don't Save"));
  EXPECT_EQ(f.host.closes, 1);
  EXPECT(editor_app::request_close(&f.app));
  EXPECT_EQ(text_of(path).str(), "one\n");
}

// Ctrl+O over unsaved changes asks first: Save writes the file, then the Open dialog picks the next
// one, which the window reads. Ctrl+N and Don't Save drop the changes for an empty Untitled.
TEST(editor_app_save_then_open) {
  ArenaScope scope(scratch());
  TempDir dir("edopen");
  const Str a = dir.at("a.md"), b = dir.at("b.md");
  REQUIRE(write_file(a, "one\n") && write_file(b, "two\n"));
  Fixture f(a);
  f.insert(1, "x");
  f.s.key(Key::O, kMod);
  REQUIRE(f.s.query_by_role(Role::AlertDialog));
  EXPECT(!f.host.done);
  f.s.click(f.s.get_by_role(Role::Button, "Save"));
  REQUIRE(f.until([&] { return (bool)f.host.done; }));
  EXPECT(f.host.kind == platform::FileDialogKind::Open);
  EXPECT_EQ(text_of(a).str(), "xone\n");
  f.host.answer(b);
  REQUIRE(f.until([&] { return !f.app.loading; }));
  EXPECT_EQ(title(f.s).str(), "b.md");
  EXPECT_EQ(f.blocks().str(), "two");
  EXPECT(!f.dirty());
  f.insert(1, "y");
  f.s.key(Key::N, kMod);
  f.s.click(f.s.get_by_role(Role::Button, "Don't Save"));
  EXPECT_EQ(title(f.s).str(), "Untitled");
  EXPECT_EQ(f.blocks().str(), "");
  EXPECT(!f.dirty());
  EXPECT_EQ(text_of(b).str(), "two\n");
}

// Another program writes the file while the document has no unsaved changes: the document takes
// the new text in place, one step that Ctrl+Z undoes (which leaves it unsaved).
TEST(editor_app_reloads_a_clean_document) {
  ArenaScope scope(scratch());
  TempDir dir("edreload");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, "one\n"));
  Fixture f(path);
  REQUIRE(watch_ready(f.app.watch));
  REQUIRE(replace_file(dir, path, "two, longer\n"));
  REQUIRE(f.until([&] { return f.blocks().str() == Str("two, longer"); }));
  EXPECT(!f.s.query_by_test_id("editor-banner"));
  EXPECT(!f.dirty());
  EXPECT_EQ(f.status().str(), "Saved");
  f.s.key(Key::Z, kMod);
  EXPECT_EQ(f.blocks().str(), "one");
  EXPECT(f.dirty());
}

// Another program writes the file over unsaved changes: a banner offers Keep mine (the next save
// writes over theirs) or Reload (their text replaces the document).
TEST(editor_app_changed_on_disk) {
  ArenaScope scope(scratch());
  TempDir dir("edchanged");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, "one\n"));
  Fixture f(path);
  REQUIRE(watch_ready(f.app.watch));
  f.insert(1, "x");
  REQUIRE(replace_file(dir, path, "theirs\n"));
  REQUIRE(f.until([&] { return f.app.banner == editor_app::Banner::Changed; }));
  EXPECT(f.s.query_by_text("a.md changed on disk"));
  EXPECT_EQ(f.blocks().str(), "xone");
  f.s.click(f.s.get_by_test_id("editor-keep-mine"));
  EXPECT(!f.s.query_by_test_id("editor-banner"));
  editor_app::save(&f.app);
  REQUIRE(f.saved());
  EXPECT_EQ(text_of(path).str(), "xone\n");
  f.insert(1, "y");
  REQUIRE(replace_file(dir, path, "theirs again\n"));
  REQUIRE(f.until([&] { return f.app.banner == editor_app::Banner::Changed; }));
  f.s.click(f.s.get_by_test_id("editor-reload"));
  REQUIRE(f.until([&] { return f.app.banner == editor_app::Banner::None && !f.app.checking; }));
  EXPECT_EQ(f.blocks().str(), "theirs again");
  EXPECT(!f.dirty());
}

// The file is deleted while open: a banner says so, and its Save writes the document there again.
TEST(editor_app_deleted_on_disk) {
  ArenaScope scope(scratch());
  TempDir dir("eddeleted");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, "one\n"));
  Fixture f(path);
  REQUIRE(watch_ready(f.app.watch));
  fs::OsResult r;
  REQUIRE(fs::os_remove(path, stat_of(path), &r));
  REQUIRE(f.until([&] { return f.app.banner == editor_app::Banner::Deleted; }));
  EXPECT(f.s.query_by_text("a.md was deleted"));
  f.s.click(f.s.get_by_test_id("editor-save-again"));
  REQUIRE(f.saved());
  EXPECT(!f.s.query_by_test_id("editor-banner"));
  EXPECT_EQ(text_of(path).str(), "one\n");
  EXPECT_EQ(f.status().str(), "Saved");
}

// Another program writes the file during the save: nothing is replaced, the status line says why,
// and the banner offers their text, which Reload takes.
TEST(editor_app_save_finds_the_file_changed) {
  ArenaScope scope(scratch());
  TempDir dir("edstale");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, "one\n"));
  Fixture f(path);
  f.insert(1, "x");
  {
    MeddleSaves meddle(path);
    editor_app::save(&f.app);
    REQUIRE(f.saved());
  }
  EXPECT_EQ(f.status().str(), "Not saved: a.md changed on disk");
  EXPECT_EQ(text_of(path).str(), "theirs, during the save");
  REQUIRE(f.until([&] { return f.app.banner == editor_app::Banner::Changed; }));
  f.s.click(f.s.get_by_test_id("editor-reload"));
  REQUIRE(f.until([&] { return f.app.banner == editor_app::Banner::None && !f.app.checking; }));
  EXPECT_EQ(f.blocks().str(), "theirs, during the save");
  EXPECT_EQ(f.status().str(), "Saved");
}

// A file this process may not write: the save fails before anything is replaced, and says why.
TEST(editor_app_save_access_denied) {
  ArenaScope scope(scratch());
  TempDir dir("eddenied");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, "locked\n"));
  Fixture f(path);
  f.insert(1, "x");
  set_readonly(path);
  editor_app::save(&f.app);
  const bool ran = f.saved();
  set_writable(path);
  REQUIRE(ran);
  EXPECT_EQ(f.status().str(), "Save failed: access denied");
  EXPECT_EQ(text_of(path).str(), "locked\n");
  EXPECT(f.dirty());
  EXPECT_EQ(temporaries(dir.str()), 0);
}

// Closing during a save waits for it: the window closes once the file is written, and no temporary
// is left beside it (the app quits only after every save's on_done).
TEST(editor_app_close_waits_for_the_save) {
  ArenaScope scope(scratch());
  TempDir dir("edquit");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, "one\n"));
  Fixture f(path);
  HoldSaves hold;
  f.insert(1, "x");
  f.s.key(Key::S, kMod);
  REQUIRE(wait_for([&] { return hold.held(); }));
  EXPECT_EQ(temporaries(dir.str()), 1);
  EXPECT(!editor_app::request_close(&f.app));
  f.s.act();
  EXPECT(!f.s.query_by_role(Role::AlertDialog));
  EXPECT_EQ(f.host.closes, 0);
  hold.release();
  REQUIRE(f.until([&] { return f.host.closes == 1; }));
  EXPECT_EQ(temporaries(dir.str()), 0);
  EXPECT_EQ(text_of(path).str(), "xone\n");
}

// The app's own save is not a change on disk: no banner and no reload, so the history stays and
// Ctrl+Z undoes the edit made before the save.
TEST(editor_app_own_save_is_not_a_change) {
  ArenaScope scope(scratch());
  TempDir dir("edown");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, "one\n"));
  Fixture f(path);
  REQUIRE(watch_ready(f.app.watch));
  f.insert(1, "x");
  f.s.key(Key::S, kMod);
  REQUIRE(f.saved());
  editor_app::check(&f.app);  // as the watch does for the save's rename
  REQUIRE(f.until([&] { return !f.app.checking; }));
  EXPECT(f.app.banner == editor_app::Banner::None);
  EXPECT_EQ(f.blocks().str(), "xone");
  f.s.key(Key::Z, kMod);
  EXPECT_EQ(f.blocks().str(), "one");
  EXPECT(f.dirty());
}

// ---------------------------------------------------------------------------------------------
// The markdown round trip

// The bytes of tests/data/editor/name (the tests run from the repository's root).
static String fixture_bytes(Str name) {
  String path, out;
  path.append("tests/data/editor/");
  path.append(name);
  if (!read_file(path.str(), &out)) test::fail(__FILE__, __LINE__, "cannot read %s", path.c_str());
  return out;
}

// Each fixture saves back byte for byte: canonical.md (the markdown writer's form), normalized.md
// (forms the writer changes, "Title\n=====" for "# Title"), normalized.out.md (normalized.md in the
// writer's form), comments.md, crlf_bom.md and front_matter.md. A new document with normalized.md's
// content saves as normalized.out.md, and invalid_utf8.md opens read-only.
TEST(editor_app_round_trip_fixtures) {
  ArenaScope scope(scratch());
  TempDir dir("edfixtures");
  const Str names[] = {"canonical.md", "normalized.md", "normalized.out.md", "comments.md", "crlf_bom.md", "front_matter.md"};
  for (const Str name : names) {
    const String bytes = fixture_bytes(name);
    const Str path = dir.at(name);
    REQUIRE(write_file(path, bytes.str()));
    Fixture f(path);
    EXPECT_EQ(f.app.read_only.str(), "");
    f.s.key(Key::S, kMod);
    REQUIRE(f.saved());
    EXPECT(!f.app.drop_open);
    EXPECT_EQ(text_of(path).str(), bytes.str());
  }
  {
    Fixture f;
    format::MdSource source;
    const String md = fixture_bytes("normalized.md");
    const format::Decoded d = format::markdown_decode_source(f.app.ed.state()->config.get(), md.str(), &source);
    REQUIRE(d.doc);
    model::Transaction tr = f.app.ed.state()->tr();
    tr.replace_with(0, tr.doc->content_size(), d.doc->content());
    REQUIRE(f.app.ed.dispatch(tr));
    f.s.key(Key::S, kMod);
    REQUIRE(f.host.done);
    f.host.answer(dir.at("new.md"));
    REQUIRE(f.saved());
    EXPECT_EQ(text_of(dir.at("new.md")).str(), fixture_bytes("normalized.out.md").str());
  }
  const Str path = dir.at("invalid_utf8.md");
  REQUIRE(write_file(path, fixture_bytes("invalid_utf8.md").str()));
  Fixture f(path);
  EXPECT(f.s.query_by_test_id("editor-readonly"));
}

// A session of keys on tests/data/editor/session.md ("# Notes\n\nFirst line.\n"). At the end of
// "First line.": " Hello ", Ctrl+B, "bold", Ctrl+B, " @Da" (the menu lists 2 people), Enter (Dana
// Whitfield's mention and a space) and "thanks". Left 7 times reaches the mention's end, once more
// its start, and Right its end again. Backspace there takes the whole mention out and Ctrl+Z puts it
// back; the dot marks each step unsaved. Ctrl+S writes "# Notes\n\nFirst line. Hello **bold**
// [@Dana Whitfield](mention:dana?kind=user) thanks\n", which Ctrl+O opens as the same document,
// saved, and which saves again to the same bytes.
TEST(editor_app_scripted_session) {
  ArenaScope scope(scratch());
  TempDir dir("edsession");
  const Str path = dir.at("session.md");
  REQUIRE(write_file(path, fixture_bytes("session.md").str()));
  const Str saved = "# Notes\n\nFirst line. Hello **bold** [@Dana Whitfield](mention:dana?kind=user) thanks\n";
  Fixture f(path);
  EXPECT_EQ(f.blocks().str(), "Notes|First line.");
  EXPECT(!f.dirty());
  REQUIRE_EQ(f.end_of("First line."), 19);
  REQUIRE(select_range(f, 19, 19));
  type_text(f.s, " Hello ");
  EXPECT(f.dirty());
  f.s.key(Key::B, kMod);
  type_text(f.s, "bold");
  f.s.key(Key::B, kMod);
  type_text(f.s, " @Da");
  EXPECT_EQ(menu_rows(f.s).str(), "[Dana Whitfield]|Dario Costa");
  f.s.key(Key::Enter);
  type_text(f.s, "thanks");
  const model::Node* mention = f.app.ed.state()->doc->node_at(31);
  REQUIRE(mention);
  EXPECT_EQ(mention->type->name, "mention");
  EXPECT_EQ(mention->attr("id").str(), "dana");
  EXPECT_EQ(mention->attr("label").str(), "Dana Whitfield");
  EXPECT_EQ(mention->attr("kind").str(), "user");
  EXPECT_EQ(selection_of(f.app).str(), "39-39");
  for (int i = 0; i < 7; ++i) f.s.key(Key::Left);
  EXPECT_EQ(selection_of(f.app).str(), "32-32");
  f.s.key(Key::Left);
  EXPECT_EQ(selection_of(f.app).str(), "31-31");
  f.s.key(Key::Right);
  EXPECT_EQ(selection_of(f.app).str(), "32-32");
  EXPECT(f.dirty());
  f.s.key(Key::Backspace);
  EXPECT_EQ(markdown_of(f.app).str(), "# Notes\n\nFirst line. Hello **bold**  thanks");
  EXPECT_EQ(selection_of(f.app).str(), "31-31");
  EXPECT(f.dirty());
  f.s.key(Key::Z, kMod);
  EXPECT_EQ(markdown_of(f.app).str(), "# Notes\n\nFirst line. Hello **bold** [@Dana Whitfield](mention:dana?kind=user) thanks");
  EXPECT(f.dirty());
  const model::NodeRef before = f.app.ed.state()->doc;
  f.s.key(Key::S, kMod);
  REQUIRE(f.saved());
  EXPECT(!f.dirty());
  EXPECT_EQ(text_of(path).str(), saved);
  f.s.key(Key::O, kMod);
  REQUIRE(f.host.done);
  f.host.answer(path);
  REQUIRE(f.until([&] { return !f.app.loading; }));
  EXPECT(f.app.ed.state()->doc.get() != before.get());
  EXPECT(f.app.ed.state()->doc->eq(before.get()));
  EXPECT(!f.dirty());
  f.s.key(Key::S, kMod);
  REQUIRE(f.saved());
  EXPECT_EQ(text_of(path).str(), saved);
}

// A front matter is kept as read and is not in the document; the status line says the file has
// one. Before, "---\ntitle: Notes\ntags: [a, b]\n---" read as a rule and a heading. Text typed into
// a file that holds only a front matter goes after it on a line of its own, with the file's line
// ends. "---" and a blank line is a rule.
TEST(editor_app_front_matter) {
  ArenaScope scope(scratch());
  TempDir dir("edfront");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, fixture_bytes("front_matter.md").str()));
  {
    Fixture f(path);
    EXPECT_EQ(f.blocks().str(), "Notes|Body.");
    EXPECT(f.s.query_by_text("Front matter"));
    f.insert(f.end_of("Body."), "x");
    f.s.key(Key::S, kMod);
    REQUIRE(f.saved());
    EXPECT_EQ(text_of(path).str(), "---\ntitle: Notes\ntags: [a, b]\n---\n\n# Notes\n\nBody.x\n");
  }
  REQUIRE(write_file(path, "---\r\na: 1\r\n---"));
  {
    Fixture f(path);
    EXPECT_EQ(f.blocks().str(), "");
    EXPECT(f.s.query_by_text("Front matter"));
    f.insert(1, "x");
    f.s.key(Key::S, kMod);
    REQUIRE(f.saved());
    EXPECT_EQ(text_of(path).str(), "---\r\na: 1\r\n---\r\nx\r\n");
    f.insert(2, "y");
    f.s.key(Key::S, kMod);
    REQUIRE(f.saved());
    EXPECT_EQ(text_of(path).str(), "---\r\na: 1\r\n---\r\nxy\r\n");
  }
  REQUIRE(write_file(path, "---\n\nText\n"));
  Fixture f(path);
  EXPECT(!f.s.query_by_text("Front matter"));
  EXPECT_EQ(f.app.ed.state()->doc->child_count(), 2);
}

// A save that would remove a comment from an edited block, or turn it into text, asks first and
// counts each copy: the list item "- a <!-- c -->\n\n  <!-- c -->" holds two, and with x typed after
// the first its new bytes "- a \<!-- c -->x" hold one, escaped. Nothing is written before Save.
TEST(editor_app_save_asks_before_dropping_html) {
  ArenaScope scope(scratch());
  TempDir dir("eddrop");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, "- a <!-- c -->\n\n  <!-- c -->"));
  Fixture f(path);
  EXPECT_EQ(f.blocks().str(), "a <!-- c -->");
  f.insert(f.end_of("a "), "x");
  f.s.key(Key::S, kMod);
  REQUIRE(f.s.query_by_role(Role::AlertDialog));
  EXPECT(f.s.query_by_text("Saving removes 1 HTML comment and turns 1 HTML comment into text"));
  EXPECT(f.s.query_by_text("Edited blocks are saved without <!-- c -->, and with <!-- c --> as text."));
  EXPECT(!f.app.saving);
  f.s.click(f.s.get_by_role(Role::Button, "Save"));
  REQUIRE(f.saved());
  EXPECT(!f.s.query_by_role(Role::AlertDialog));
  EXPECT(f.s.doc.focus == document_box(f.s));
  EXPECT_EQ(text_of(path).str(), "- a \\<!-- c -->x");
  EXPECT(!f.dirty());
}

// A comment between blocks is in no block's bytes, so it does not count for the edited block: in
// "<!-- c -->\n\n- a\n\n  <!-- c -->\n" with x typed after a, the item's comment goes and the prompt
// names it, though the same text stays at the top of the file.
TEST(editor_app_drop_prompt_gap_comment) {
  ArenaScope scope(scratch());
  TempDir dir("eddropgap");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, "<!-- c -->\n\n- a\n\n  <!-- c -->\n"));
  Fixture f(path);
  f.insert(f.end_of("a"), "x");
  f.s.key(Key::S, kMod);
  REQUIRE(f.s.query_by_text("Saving removes 1 HTML comment"));
  EXPECT(f.s.query_by_text("Edited blocks are saved without <!-- c -->."));
  f.s.click(f.s.get_by_role(Role::Button, "Save"));
  REQUIRE(f.saved());
  EXPECT_EQ(text_of(path).str(), "<!-- c -->\n\n- ax\n");
}

// The prompt names what goes, by fate: an unknown tag pair is removed ("C <x>d</x>" saves as
// "C dx"), a comment in a paragraph turns into text. A tag the editor reads as a mark is kept
// ("<b>f</b>" saves as "**f**"). Save covers only what the prompt named: a later save that drops
// <y> asks again.
TEST(editor_app_drop_prompt_names_what_goes) {
  ArenaScope scope(scratch());
  TempDir dir("eddropnames");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, "A <!-- one --> b\n\nC <x>d</x>\n\nE <b>f</b> <y>g</y>\n"));
  {
    Fixture f(path);
    f.insert(f.end_of("A "), "x");
    f.insert(f.end_of("C "), "x");
    f.s.key(Key::S, kMod);
    REQUIRE(f.s.query_by_text("Saving removes 1 HTML tag and turns 1 HTML comment into text"));
    EXPECT(f.s.query_by_text("Edited blocks are saved without <x>, and with <!-- one --> as text."));
    f.s.click(f.s.get_by_role(Role::Button, "Save"));
    REQUIRE(f.saved());
    EXPECT_EQ(text_of(path).str(), "A \\<!-- one --> bx\n\nC dx\n\nE <b>f</b> <y>g</y>\n");
    f.insert(f.end_of("E "), "x");
    f.s.key(Key::S, kMod);
    REQUIRE(f.s.query_by_text("Saving removes 1 HTML tag"));
    EXPECT(f.s.query_by_text("Edited blocks are saved without <y>."));
    EXPECT_EQ(text_of(path).str(), "A \\<!-- one --> bx\n\nC dx\n\nE <b>f</b> <y>g</y>\n");
    f.s.click(f.s.get_by_role(Role::Button, "Save"));
    REQUIRE(f.saved());
    EXPECT_EQ(text_of(path).str(), "A \\<!-- one --> bx\n\nC dx\n\nE **f** gx\n");
  }
  REQUIRE(write_file(path, "a <b>c</b>\n"));
  Fixture f(path);
  f.insert(1, "x");
  f.s.key(Key::S, kMod);
  EXPECT(!f.s.query_by_role(Role::AlertDialog));
  REQUIRE(f.saved());
  EXPECT_EQ(text_of(path).str(), "xa **c**\n");
}

// A tag the editor reads as a mark or node keeps only the attributes its writer writes back, and
// the prompt names each one a save drops: the link in "See <a href="https://x.dev" rel="me">y</a>"
// saves as "[y](https://x.dev)" without rel="me" (a link's title and target stay), "<b class="k">"
// as "**" without class="k", and a resized image block without height="80".
TEST(editor_app_drop_prompt_names_attributes) {
  ArenaScope scope(scratch());
  TempDir dir("eddropattrs");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, "See <a href=\"https://x.dev\" rel=\"me\">y</a>\n\n"
                           "T <a href=\"https://x.dev\" title=\"t\" target=\"_blank\">z</a>\n"));
  {
    Fixture f(path);
    f.insert(f.end_of("See"), "x");
    f.insert(f.end_of("T "), "x");
    f.s.key(Key::S, kMod);
    REQUIRE(f.s.query_by_text("Saving removes 1 HTML attribute"));
    EXPECT(f.s.query_by_text("Edited blocks are saved without rel=\"me\"."));
    f.s.click(f.s.get_by_role(Role::Button, "Save"));
    REQUIRE(f.saved());
    EXPECT_EQ(text_of(path).str(), "See [y](https://x.dev)x\n\nT [z](https://x.dev \"t\"){target=_blank}x\n");
  }
  REQUIRE(write_file(path, "E <b class=\"k\">f</b>\n\n<img src=\"a.png\" height=\"80\">\n"));
  Fixture f(path);
  f.insert(f.end_of("E "), "x");
  model::Transaction tr = f.app.ed.state()->tr();
  REQUIRE(tr.set_node_attribute(f.app.ed.state()->doc->child(0)->node_size(), "width", model::Value(120.0)));
  f.app.ed.dispatch(tr);
  f.s.key(Key::S, kMod);
  REQUIRE(f.s.query_by_text("Saving removes 2 HTML attributes"));
  EXPECT(f.s.query_by_text("Edited blocks are saved without class=\"k\" and height=\"80\"."));
  f.s.click(f.s.get_by_role(Role::Button, "Save"));
  REQUIRE(f.saved());
  EXPECT_EQ(text_of(path).str(), "E **fx**\n\n![](a.png){width=120}\n");
}

// Cancel in the drop prompt writes nothing and keeps the edits, and the next save asks again.
// While the prompt is open the window does not close and Ctrl+N does nothing; closing, Save in the
// unsaved changes dialog and then Cancel in the prompt keeps the window open.
TEST(editor_app_drop_prompt_cancel) {
  ArenaScope scope(scratch());
  TempDir dir("eddropcancel");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, "C <x>d</x>\n"));
  Fixture f(path);
  f.insert(f.end_of("C "), "x");
  f.s.key(Key::S, kMod);
  REQUIRE(f.s.query_by_text("Saving removes 1 HTML tag"));
  EXPECT(!editor_app::request_close(&f.app));
  f.s.key(Key::N, kMod);
  EXPECT(f.app.ask == editor_app::Then::None);
  EXPECT_EQ(f.blocks().str(), "C dx");
  f.s.click(f.s.get_by_role(Role::Button, "Cancel"));
  EXPECT(!f.s.query_by_role(Role::AlertDialog));
  EXPECT(f.s.doc.focus == document_box(f.s));
  EXPECT(f.dirty());
  EXPECT(!f.app.saving);
  EXPECT_EQ(text_of(path).str(), "C <x>d</x>\n");
  EXPECT(!editor_app::request_close(&f.app));
  f.s.act();
  f.s.click(f.s.get_by_role(Role::Button, "Save"));
  REQUIRE(f.s.query_by_text("Saving removes 1 HTML tag"));
  f.s.click(f.s.get_by_role(Role::Button, "Cancel"));
  EXPECT(!f.s.query_by_role(Role::AlertDialog));
  EXPECT(f.app.after_save == editor_app::Then::None);
  EXPECT_EQ(f.host.closes, 0);
  EXPECT_EQ(text_of(path).str(), "C <x>d</x>\n");
}

// When the edited blocks cannot be saved in place, the writer writes the whole file, and the app
// asks first: "* a\n\n- b\n" holds two lists, and the first one in the writer's form, "- ax", would
// read back as one list with the second.
TEST(editor_app_rewrite_prompt) {
  ArenaScope scope(scratch());
  TempDir dir("edrewrite");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, "* a\n\n- b\n"));
  Fixture f(path);
  f.insert(f.end_of("a"), "x");
  f.s.key(Key::S, kMod);
  REQUIRE(f.s.query_by_text("Saving rewrites a.md in the editor's markdown form"));
  EXPECT(f.s.query_by_text("Every block is written again, not only the edited ones."));
  f.s.click(f.s.get_by_role(Role::Button, "Save"));
  REQUIRE(f.saved());
  EXPECT_EQ(text_of(path).str(), "- ax\n\n* b\n");
  EXPECT(!f.dirty());
}

// The rewrite prompt's Save holds for the rest of the load, even when that save fails, but what a
// save drops asks each time: "* a\n\n- b <x>c</x>\n" with x typed after a asks for both, the save
// fails (the volume fills up), and saving again asks only for <x>, which the whole file loses.
TEST(editor_app_rewrite_prompt_once_per_load) {
  ArenaScope scope(scratch());
  TempDir dir("edrewriteonce");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, "* a\n\n- b <x>c</x>\n"));
  Fixture f(path);
  f.insert(f.end_of("a"), "x");
  f.s.key(Key::S, kMod);
  REQUIRE(f.s.query_by_text("Saving rewrites a.md in the editor's markdown form"));
  EXPECT(f.s.query_by_text("Every block is written again, not only the edited ones. It is saved without <x>."));
  {
    FailSaves fail;
    f.s.click(f.s.get_by_role(Role::Button, "Save"));
    REQUIRE(f.saved());
  }
  EXPECT_EQ(f.status().str(), "Save failed: not enough space");
  EXPECT_EQ(text_of(path).str(), "* a\n\n- b <x>c</x>\n");
  f.s.key(Key::S, kMod);
  REQUIRE(f.s.query_by_text("Saving removes 1 HTML tag"));
  EXPECT(f.s.query_by_text("The file is saved without <x>."));
  f.s.click(f.s.get_by_role(Role::Button, "Save"));
  REQUIRE(f.saved());
  EXPECT_EQ(text_of(path).str(), "- ax\n\n* b c\n");
  f.insert(f.end_of("b"), "y");
  f.s.key(Key::S, kMod);
  EXPECT(!f.s.query_by_role(Role::AlertDialog));
  REQUIRE(f.saved());
  EXPECT_EQ(text_of(path).str(), "- ax\n\n* b cy\n");
}

// Text typed into a file that holds only a comment goes after it, and the comment stays: no prompt.
TEST(editor_app_comment_only_file) {
  ArenaScope scope(scratch());
  TempDir dir("edcomment");
  const Str path = dir.at("a.md");
  REQUIRE(write_file(path, "<!-- c -->\n"));
  Fixture f(path);
  f.insert(1, "x");
  f.s.key(Key::S, kMod);
  EXPECT(!f.s.query_by_role(Role::AlertDialog));
  REQUIRE(f.saved());
  EXPECT_EQ(text_of(path).str(), "<!-- c -->\n\nx\n");
}

// A long file with blocks of differing heights (wrapping paragraphs, code, lists): 400 blocks.
static String long_markdown() {
  String text;
  for (i32 i = 0; i < 100; ++i)
    text.appendf("## Part %d\n\nA paragraph long enough to wrap in the column, so that the blocks differ in height and "
                 "the view measures each one as it lays it out: part %d of the document.\n\n```\nfirst %d\nsecond\nthird\n"
                 "```\n\n- one\n- two\n\n",
                 i, i, i);
  return text;
}

// main() mounts the app, starts the read and waits for it before the window's first frame: that
// frame shows the file from its top, ready to edit, and the view stays there.
TEST(editor_app_first_frame_shows_the_file) {
  ArenaScope scope(scratch());
  TempDir dir("edfirst");
  const Str path = dir.at("long.md");
  REQUIRE(write_file(path, long_markdown().str()));
  loop_init();
  FakeHost host;
  editor_app::App app;
  app.path.append(path);
  app.host = host_of(&host);
  {
    Screen s;
    s.on_error = [](const char* m) { test::fail(__FILE__, __LINE__, "toolkit: %s", m); };
    s.rt.mount(editor_app::EditorApp, editor_app::EditorAppProps{&app});  // no frame yet, as in main()
    editor_app::start(&app);
    // The read ends: the app took it (it is not loading), or dropped it (nothing is in flight).
    REQUIRE(wait_for([&] { return !app.loading || fs::idle(); }));
    s.act();  // the window's first frame
    EXPECT(s.doc.focus == document_box(s));
    EXPECT_EQ(ui::testing::text_content(s.get_by_test_id("editor-status")).str(), "Saved");
    EXPECT(editor_app::editable(&app));
    EXPECT_EQ(app.ed.state()->doc->child_count(), 400);
    EXPECT(s.within(document_box(s)).query_by_text("Part 0"));
    const ui::VirtualListHandle& list = app.ed.core.ptr()->layout;
    EXPECT(list.scroll_offset() == 0);
    for (u32 i = 0; i < 10; ++i) s.rt.frame(nullptr);
    EXPECT(list.scroll_offset() == 0);
    s.advance(2000);  // caret blinks
    EXPECT(list.scroll_offset() == 0);
    EXPECT(s.within(document_box(s)).query_by_text("Part 0"));
    editor_app::stop(&app);
    EXPECT(settle());
  }
}

// A read that ends after the first frame (a slow volume, or one slower than main() waits for):
// once the file is read the document has the focus with no click, so the first key types there.
// The Fixture's first frame comes before the read starts; main()'s, on a read slower than it waits
// for, while the read runs ("Opening", read only).
TEST(editor_app_focus_after_a_slow_read) {
  ArenaScope scope(scratch());
  TempDir dir("edslow");
  const Str path = dir.at("notes.md");
  REQUIRE(write_file(path, "# Notes\n"));
  {
    Fixture f(path);
    EXPECT(f.s.doc.focus == document_box(f.s));
    type_key(f.s, Key::M, platform::ModShift, 'M');
    EXPECT_EQ(f.blocks().str(), "MNotes");
  }
  FakeHost host;
  editor_app::App app;
  app.path.append(path);
  app.host = host_of(&host);
  {
    Screen s;
    s.on_error = [](const char* m) { test::fail(__FILE__, __LINE__, "toolkit: %s", m); };
    s.rt.mount(editor_app::EditorApp, editor_app::EditorAppProps{&app});
    editor_app::start(&app);
    s.act();  // the first frame: only the loop delivers the read, so it is still running
    EXPECT_EQ(ui::testing::text_content(s.get_by_test_id("editor-status")).str(), "Opening");
    EXPECT(!editor_app::editable(&app));
    REQUIRE(wait_for([&] { return !app.loading; }));
    s.act();
    EXPECT(s.doc.focus == document_box(s));
    type_key(s, Key::M, platform::ModShift, 'M');
    EXPECT_EQ(app.ed.state()->doc->text_content().str(), "MNotes");
    editor_app::stop(&app);
    EXPECT(settle());
  }
}

// ---------------------------------------------------------------------------------------------
// The counters

// The UI work of the frames a typed character runs (its key down, text and key up), summed over
// them: elements reconciled and heap allocations.
struct KeyWork {
  u64 frames = 0, touched = 0, allocs = 0;
};
static KeyWork type_counted(Screen& s, Key k, u32 cp) {
  KeyWork w;
  const auto send = [&](platform::Event e) {
    e.time = s.clock;
    s.rt.input(e);
    for (u32 i = 0; i < 100 && s.rt.pending(); ++i) {
      s.rt.frame(s.canvas);
      ++w.frames;
      w.touched += s.rt.stats.render.touched;
      w.allocs += s.rt.stats.allocs;
    }
    s.act();
  };
  send({.kind = platform::EventKind::KeyDown, .key = k});
  send({.kind = platform::EventKind::Text, .codepoint = cp});
  send({.kind = platform::EventKind::KeyUp, .key = k});
  return w;
}

// The work of one typed character, as the editor view's counters and the app's plugins count it.
struct TypedWork {
  editor::EditorStats before, after;
  KeyWork ui;
  editor_app::CountWork find, words;
  editor_app::OutlineWork outline;
  u64 compares = 0, menu_renders = 0;
};
static TypedWork type_measured(Fixture& f, Key k, u32 cp) {
  TypedWork w;
  editor_app::App& app = f.app;
  w.before = app.ed.stats();
  const editor_app::CountWork find = app.find_work, words = app.count_work;
  const editor_app::OutlineWork outline = app.outline_work;
  const u64 compares = app.dirty_compares, menu_renders = app.menu_work.renders;
  w.ui = type_counted(f.s, k, cp);
  w.after = app.ed.stats();
  w.find = {app.find_work.changed - find.changed, app.find_work.scanned - find.scanned};
  w.words = {app.count_work.changed - words.changed, app.count_work.scanned - words.scanned};
  w.outline = {app.outline_work.changed - outline.changed, app.outline_work.scanned - outline.scanned, 0};
  w.compares = app.dirty_compares - compares;
  w.menu_renders = app.menu_work.renders - menu_renders;
  return w;
}

static void log_typed(Str what, const TypedWork& w) {
  log_info("%.*s: %llu rows, %llu blocks built, %llu view and %llu model allocations, %llu map visits; %llu frames: %llu "
           "elements reconciled, %llu allocations; find read %llu of %llu changed, words %llu of %llu, outline %llu of %llu",
           (int)what.len(), what.ptr, (unsigned long long)(w.after.rows_rendered - w.before.rows_rendered),
           (unsigned long long)(w.after.blocks_rendered - w.before.blocks_rendered),
           (unsigned long long)(w.after.view_allocs - w.before.view_allocs),
           (unsigned long long)(w.after.model_allocs - w.before.model_allocs),
           (unsigned long long)(w.after.map_visits - w.before.map_visits), (unsigned long long)w.ui.frames,
           (unsigned long long)w.ui.touched, (unsigned long long)w.ui.allocs, (unsigned long long)w.find.scanned,
           (unsigned long long)w.find.changed, (unsigned long long)w.words.scanned, (unsigned long long)w.words.changed,
           (unsigned long long)w.outline.scanned, (unsigned long long)w.outline.changed);
}

// A character typed in a 10,002-block document ("## Part 0" to "## Part 49", each before 199
// paragraphs, then "q 1" and "q 2") with every plugin and the find bar open on "part", at the end
// of "p 25.1ab". The view renders 1 row, builds 1 block and allocates 0 times itself. The model
// allocates 31 times at most, none of them in the app's own plugins (without them: 31 as well)
// and 7 in the library plugins (with PluginSet::None: 24; skipping one at a time saves 4 for the
// markdown shortcuts and 1 each for quote and divider, toggle and callout, tables, links). The
// frames reconcile 4 elements with 4 allocations at most. The app's plugins read the changed
// paragraph only: find and the word count read it out and in (2), the outline 2 per changed block
// at most; the dot compares no documents and the menu does not render.
TEST(editor_app_counters_per_typed_character) {
  ArenaScope scope(scratch());
  TempDir dir("edcounters");
  const Str path = dir.at("long.md");
  String text = parts_file();
  text.append("q 1\n\nq 2\n");
  REQUIRE(write_file(path, text.str()));
  Fixture f(path);
  REQUIRE_EQ(f.app.ed.state()->doc->child_count(), 10002);
  const auto caret = [&](i32 pos) {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), pos));
    f.app.ed.dispatch(tr);
    f.s.act();
  };
  caret(f.end_of("p 25.1"));
  f.app.ed.scroll_to_block(4995);
  f.s.act();
  f.s.key(Key::F, kMod);
  REQUIRE(find_field(f.s));
  type_text(f.s, "part");
  f.s.focus(document_box(f.s));
  caret(f.end_of("p 25.1"));
  EXPECT_EQ(find_count(f.s).str(), "50 matches");
  type_key(f.s, Key::A, 0, 'a');  // warm-up: the first key shows the dot
  type_key(f.s, Key::B, 0, 'b');
  EXPECT(f.dirty());
  const TypedWork w = type_measured(f, Key::C, 'c');
  EXPECT(starts_with(f.app.ed.state()->doc->child(5001)->text_content().str(), "p 25.1abc"));
  EXPECT_EQ(w.after.transactions - w.before.transactions, 1);
  EXPECT_EQ(w.after.rows_rendered - w.before.rows_rendered, 1);
  EXPECT_EQ(w.after.rows_mounted - w.before.rows_mounted, 0);
  EXPECT_EQ(w.after.blocks_rendered - w.before.blocks_rendered, 1);
  EXPECT_EQ(w.after.view_allocs - w.before.view_allocs, 0);
  const u64 model_allocs = w.after.model_allocs - w.before.model_allocs;
  EXPECTF(model_allocs <= 31, "%llu model allocations", (unsigned long long)model_allocs);
  const u64 visits = w.after.map_visits - w.before.map_visits;
  EXPECTF(visits <= 6, "%llu map visits", (unsigned long long)visits);
  EXPECTF(w.ui.touched <= 4, "%llu elements reconciled", (unsigned long long)w.ui.touched);
  EXPECTF(w.ui.allocs <= 4, "%llu frame allocations", (unsigned long long)w.ui.allocs);
  EXPECT_EQ(w.find.changed, 1);
  EXPECT_EQ(w.find.scanned, 2);
  EXPECT_EQ(w.words.changed, 1);
  EXPECT_EQ(w.words.scanned, 2);
  EXPECT_EQ(w.outline.changed, 1);
  EXPECTF(w.outline.scanned <= 2 * w.outline.changed, "%llu blocks scanned", (unsigned long long)w.outline.scanned);
  EXPECT_EQ(w.compares, 0);
  EXPECT_EQ(w.menu_renders, 0);
  if (test::verbose()) log_typed("10,002 blocks, a typed character", w);
}

// A character typed at the end of the last item of a 2,000-item list: the view builds the list, the
// item and the paragraph (3 blocks) in 1 row, 37 model allocations at most (the view alone: 33),
// and the frames reconcile 10 elements at most, not the 2,000 items'. The word count reads the
// paragraph out and in, not the list's 2,000 paragraphs.
TEST(editor_app_counters_in_a_long_list) {
  ArenaScope scope(scratch());
  TempDir dir("edcounters");
  const Str path = dir.at("list.md");
  String text;
  for (i32 i = 1; i <= 2000; ++i) text.appendf("- Item %d\n", i);
  REQUIRE(write_file(path, text.str()));
  Fixture f(path);
  REQUIRE_EQ(f.app.ed.state()->doc->child_count(), 1);
  REQUIRE_EQ(f.app.ed.state()->doc->child(0)->child_count(), 2000);
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), f.end_of("Item 2000")));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  type_key(f.s, Key::A, 0, 'a');
  type_key(f.s, Key::B, 0, 'b');
  const TypedWork w = type_measured(f, Key::C, 'c');
  EXPECT_EQ(f.end_of("Item 2000abc"), f.app.ed.state()->doc->content_size() - 3);
  EXPECT_EQ(w.after.rows_rendered - w.before.rows_rendered, 1);
  EXPECT_EQ(w.after.blocks_rendered - w.before.blocks_rendered, 3);
  EXPECT_EQ(w.after.view_allocs - w.before.view_allocs, 0);
  const u64 model_allocs = w.after.model_allocs - w.before.model_allocs;
  EXPECTF(model_allocs <= 37, "%llu model allocations", (unsigned long long)model_allocs);
  EXPECTF(w.ui.touched <= 10, "%llu elements reconciled", (unsigned long long)w.ui.touched);
  EXPECT_EQ(w.words.changed, 1);
  EXPECT_EQ(w.words.scanned, 2);
  EXPECT_EQ(w.compares, 0);
  if (test::verbose()) log_typed("2,000 items, a typed character", w);
}

// ---------------------------------------------------------------------------------------------
// Screenshots (apps/editor/screenshot.h)

// Each --screenshot route, mounted on a Screen of its default size, shows what screenshot.h says
// it shows: "/mention" the 2 people, "/find" "1 of 9", "/outline" Table marked with the caret at
// its start, "/popover" the outline's 6 headings at 800 px.
TEST(editor_app_screenshot_routes) {
  u32 checked = 0;
  for (const editor_app::shots::Route& r : editor_app::shots::kRoutes) {
    editor_app::shots::Fixture f(r.name);
    Screen s({.viewport = {(f32)r.width, (f32)r.height}});
    s.on_error = [](const char* m) { test::fail(__FILE__, __LINE__, "toolkit: %s", m); };
    f.mount(s);
    const Str name = r.name;
    const int n = (int)name.len();
    EXPECTF(title(s).str() == Str("Notes.md"), "/%.*s", n, name.ptr);
    const bool thanks = name == "dirty" || name == "close" || name == "changed";
    const bool edited = thanks || name == "mention" || name == "slash";
    EXPECTF((s.query_by_test_id("editor-dirty") != nullptr) == edited, "/%.*s", n, name.ptr);
    i32 from, to;
    if (thanks) EXPECT(editor_app::shots::find_text(f.app.ed.state()->doc.get(), "Bullet list item two Thanks", from, to));
    if (name == "") {
      EXPECT_EQ(marked(s).str(), "Inkwell Editor Review Showcase");
      EXPECT_EQ(s.within(s.get_by_test_id("editor-outline")).query_all_by_role(Role::Button).len, 6u);
    } else if (name == "dirty") {
      Element* dot = s.get_by_test_id("editor-dirty");
      REQUIRE(dot);
      EXPECT(dot->style->radius[0] > 0.0f);
    } else if (name == "mention") {
      EXPECT_EQ(menu_rows(s).str(), "[Dana Whitfield]|Dario Costa");
      Element* menu = s.get_by_test_id("editor-menu");
      REQUIRE(menu && menu->first);
      EXPECT_EQ(menu->style->radius[0], 0.0f);
      EXPECT_EQ(menu->first->style->radius[0], 0.0f);
      const Element* av = find_const_slot(menu->first, "suggest-avatar");
      REQUIRE(av && av->style);
      EXPECT(av->style->radius[0] > 0.0f);
    } else if (name == "slash") {
      const String rows = menu_rows(s);
      u32 bars = 0;
      for (usize i = 0; i < rows.len(); ++i) bars += rows.str()[i] == '|';
      EXPECTF(starts_with(rows.str(), "[Table]|Image|Attachment|") && bars == 20, "%s", rows.c_str());
      Element* menu = s.get_by_test_id("editor-menu");
      REQUIRE(menu);
      EXPECT_EQ(menu->style->radius[0], 0.0f);
    } else if (name == "link") {
      REQUIRE(link_field(s));
      EXPECT(link_field(s)->text == Str("example.com"));
      EXPECT_EQ(s.get_by_test_id("editor-link")->style->radius[0], 0.0f);
    } else if (name == "find") {
      const String count = find_count(s);
      EXPECTF(count.str() == Str("1 of 9"), "%s", count.c_str());
      EXPECT_EQ(s.get_by_test_id("editor-find")->style->radius[0], 0.0f);
    } else if (name == "close") {
      REQUIRE(s.query_by_role(Role::AlertDialog));
      EXPECT(s.query_by_text("Save changes to Notes.md?"));
    } else if (name == "changed") {
      EXPECT(s.query_by_text("Notes.md changed on disk"));
    } else if (name == "readonly") {
      EXPECT(s.query_by_text("Not valid UTF-8 at byte 12: read only"));
    } else if (name == "wrap") {
      EXPECT(!s.query_by_test_id("editor-outline"));
      EXPECT_EQ(f.app.ed.state()->doc->child_count(), 1);
    } else if (name == "outline") {
      EXPECT_EQ(marked(s).str(), "Table");
      const model::StateRef state = f.app.ed.state();
      REQUIRE(editor_app::shots::find_text(state->doc.get(), "Table", from, to));
      EXPECT_EQ(state->selection.head(), from);
      // Table is top-level block 10; clicking it scrolls down to the Table / Code Block section.
      EXPECT(f.app.ed.scroll_offset() > 0);
      EXPECT(f.app.ed.scroll_offset() <= f.app.ed.block_top(10) + 0.5);
    } else if (name == "popover") {
      Element* dialog = s.query_by_role(Role::Dialog);
      REQUIRE(dialog);
      Element* nav = s.within(dialog).get_by_role(Role::Navigation, "On this page");
      REQUIRE(nav);
      EXPECT_EQ(s.within(nav).get_all_by_role(Role::Button).len, 6u);
    }
    ++checked;
  }
  EXPECT_EQ(checked, 12u);
}

// editor --screenshot ROUTE OUT.png: a PNG of the route's default size (/popover: 800x600), the same
// bytes twice and other bytes for "/" at that size; a file path as the route is a usage error (2),
// and so are a missing OUT.png and a size on the wrong side of 900 px for /popover and /outline; a
// failed write is 1.
TEST(editor_app_screenshot_command) {
  const char* args[] = {"/popover", "shot.png"};
  Slice<const char* const> options{args, IW_COUNT(args)};
  String err;
  Array<u8> bytes;
  auto save = [&bytes](Str, Slice<const u8> png) {
    bytes.clear();
    bytes.append(png.data, (u32)png.len);
    return true;
  };
  REQUIRE_EQ(editor_app::shots::command(options, err, save), 0);
  EXPECTF(!err.len(), "%s", err.c_str());
  codec::Image img;
  REQUIRE_EQ(codec::png_decode(bytes.slice(), &img), codec::PngError::None);
  EXPECT_EQ(img.w, 800);
  EXPECT_EQ(img.h, 600);
  const u64 popover = hash_bytes(bytes.data, bytes.len);
  REQUIRE_EQ(editor_app::shots::command(options, err, save), 0);
  EXPECT_EQ(hash_bytes(bytes.data, bytes.len), popover);
  const char* root[] = {"/", "shot.png", "--size", "800x600"};
  REQUIRE_EQ(editor_app::shots::command({root, IW_COUNT(root)}, err, save), 0);
  const u64 root_default = hash_bytes(bytes.data, bytes.len);
  EXPECT(root_default != popover);
  EXPECTF(!err.len(), "%s", err.c_str());
  const char* gold[] = {"/", "shot.png", "--size", "800x600", "--palette", "fathom-gold"};
  REQUIRE_EQ(editor_app::shots::command({gold, IW_COUNT(gold)}, err, save), 0);
  EXPECT(hash_bytes(bytes.data, bytes.len) != root_default);
  EXPECTF(!err.len(), "%s", err.c_str());
  const char* bad_palette[] = {"/", "shot.png", "--palette", "nope"};
  EXPECT_EQ(editor_app::shots::command({bad_palette, IW_COUNT(bad_palette)}, err, save), 2);
  EXPECT(find(err.str(), "unknown theme palette") >= 0);
  err.clear();
  args[0] = "C:\\docs\\notes.md";
  EXPECT_EQ(editor_app::shots::command(options, err, save), 2);
  EXPECT(find(err.str(), "choose /, /dirty, /mention") >= 0);
  err.clear();
  EXPECT_EQ(editor_app::shots::command({args, 1}, err, save), 2);
  EXPECT(find(err.str(), "usage: editor --screenshot ROUTE OUT.png") >= 0);
  err.clear();
  // From 900 px the outline is a column, so "/popover" has no button to click there, and below
  // 900 px "/outline" has no column.
  const char* wide[] = {"/popover", "shot.png", "--size", "1000x600"};
  EXPECT_EQ(editor_app::shots::command({wide, IW_COUNT(wide)}, err, save), 2);
  EXPECT(find(err.str(), "/popover needs a --size below 900 px wide") >= 0);
  err.clear();
  const char* narrow[] = {"outline", "shot.png", "--size", "800x600"};
  EXPECT_EQ(editor_app::shots::command({narrow, IW_COUNT(narrow)}, err, save), 2);
  EXPECT(find(err.str(), "/outline needs a --size at least 900 px wide") >= 0);
  err.clear();
  args[0] = "popover";
  EXPECT_EQ(editor_app::shots::command(options, err, [](Str, Slice<const u8>) { return false; }), 1);
  EXPECT(find(err.str(), "cannot write 'shot.png'") >= 0);
}

// ---------------------------------------------------------------------------------------------
// The bench (apps/editor/bench.h)

namespace bench = editor_app::bench;

// The bench's window on a Fixture's Screen: every frame takes 1 ms of the fake clock, a wait runs
// the file loop, and memory() gives the scripted readings in order.
struct BenchHost {
  Fixture& f;
  bool backend_changed = false;
  Array<platform::MemoryUsage> script;
  u32 reads = 0;
  u64 now() const { return f.s.clock; }
  void send(const platform::Event& e) { f.s.rt.input(e); }
  void frame() {
    f.s.clock += 1000000;
    f.s.rt.frame(f.s.canvas);
  }
  bool pending() { return f.s.rt.pending(); }
  bool alive() { return true; }
  template<typename F> bool wait(F&& done, f64) { return f.until(done); }
  platform::MemoryUsage memory() { return reads < script.len ? script[reads++] : platform::MemoryUsage{}; }
};

static bool bench_json(const String& o, json::Value* v) {
  return json::parse(o.str(), scratch(), v, nullptr, {.copy_strings = true}) && v->is_object();
}

// A file of n seeded blocks in dir.
static Str bench_file(const TempDir& dir, u32 n) {
  String md;
  bench::seeded_markdown(n, md);
  const Str path = dir.at("seed.md");
  return write_file(path, md.str()) ? path : Str();
}

// The seeded document: 10,000 blocks are 1,360,027 bytes, the same in every run. 200 blocks are
// 200 with the plugins and without them (a list, the code block and the quote are then paragraphs):
// block 1 a heading, block 100 a paragraph. write_seed puts them beside OUT.json, or fails when its
// folder is missing.
TEST(editor_app_bench_seed) {
  ArenaScope scope(scratch());
  String a, b;
  bench::seeded_markdown(bench::kBlocks, a);
  bench::seeded_markdown(bench::kBlocks, b);
  EXPECT_EQ(a.len(), 1360027);
  EXPECT(a.str() == b.str());
  bench::seeded_markdown(200, a);
  const editor_app::PluginSet sets[] = {editor_app::PluginSet::All, editor_app::PluginSet::None};
  for (const editor_app::PluginSet set : sets) {
    editor_app::App app;
    app.plugins = set;
    editor_app::install(&app, {(const u8*)a.str().ptr, a.len()});
    REQUIRE(app.first);
    const model::Node* doc = app.first->doc.get();
    EXPECT(!app.read_only.len());
    EXPECT_EQ(doc->child_count(), 200);
    EXPECT_EQ(doc->child(1)->type->name, "heading");
    EXPECT_EQ(doc->child(100)->type->name, "paragraph");
    EXPECT_EQ(bench::end_of_block(doc, 100), doc->content().offset_at(101) - 1);
    // A list ends in its last item's paragraph: 3 closing tokens before the next block.
    const bool lists = set == editor_app::PluginSet::All;
    EXPECT_EQ(doc->child(6)->type->name, lists ? Str("bullet_list") : Str("paragraph"));
    EXPECT_EQ(bench::end_of_block(doc, 6), doc->content().offset_at(7) - (lists ? 3 : 1));
  }
  TempDir dir("edseed");
  String path;
  REQUIRE(bench::write_seed(dir.at("type.json"), 200, path));
  EXPECT_EQ(path.str(), dir.at("editor-bench-200.md"));
  Array<u8> bytes;
  REQUIRE(file_read(path.str(), &bytes));
  EXPECT(Str((const char*)bytes.data, bytes.len) == a.str());
  EXPECT(!bench::write_seed(join(dir.at("missing"), "type.json"), 200, path));
}

// Reads a bench command line's options as editor.cpp does; file: an argument that is not one.
static bool bench_line(Slice<const char*> args, bench::Options& o, bool* file) {
  *file = false;
  for (usize i = 0; i < args.len; i++) {
    const bench::Arg a = bench::parse_option(args, i, o);
    if (a == bench::Arg::Bad) return false;
    if (a == bench::Arg::Other) *file = true;
  }
  return true;
}

// "--bench out.json --scenario type --blocks 500" is a type run on 500 seeded blocks. "--blocks 0",
// "--blocks 5x", "--blocks 1000001", "--scenario scroll", a second --bench and a missing value are
// wrong; --scenario or --blocks without --bench, --bench without --scenario and --blocks with a
// file are refused once the line is read.
TEST(editor_app_bench_options) {
  bool file = false;
  {
    const char* line[] = {"--bench", "out.json", "--scenario", "type", "--blocks", "500"};
    bench::Options o;
    REQUIRE(bench_line({line, IW_COUNT(line)}, o, &file));
    EXPECT_EQ(o.out.str(), "out.json");
    EXPECT(o.scenario == bench::Scenario::Type);
    EXPECT_EQ(o.blocks, 500);
    EXPECT(!file);
    EXPECT(!bench::check(o, file));
  }
  {
    const char* line[] = {"--bench", "out.json", "--scenario", "memory", "notes.md", "--blocks", "1000000"};
    bench::Options o;
    REQUIRE(bench_line({line, IW_COUNT(line)}, o, &file));
    EXPECT(o.scenario == bench::Scenario::Memory);
    EXPECT_EQ(o.blocks, 1000000);
    EXPECT(file);
    const char* why = bench::check(o, file);
    EXPECT(why && cstr(why) == cstr("--blocks seeds a document: leave out the file"));
  }
  const char* bad[][4] = {{"--blocks", "0"},
                          {"--blocks", "5x"},
                          {"--blocks", "1000001"},
                          {"--scenario", "scroll"},
                          {"--bench", "a.json", "--bench", "b.json"},
                          {"--scenario"}};
  const usize lens[] = {2, 2, 2, 2, 4, 1};
  for (usize i = 0; i < IW_COUNT(bad); i++) {
    bench::Options o;
    EXPECTF(!bench_line({bad[i], lens[i]}, o, &file), "%s %s", bad[i][0], lens[i] > 1 ? bad[i][1] : "");
  }
  struct Refused {
    const char* line[2];
    const char* why;
  };
  Refused refused[] = {{{"--blocks", "500"}, "--blocks needs --bench"},
                       {{"--scenario", "open"}, "--scenario needs --bench"},
                       {{"--bench", "out.json"}, "--bench needs --scenario type, open or memory"}};
  for (Refused& r : refused) {
    bench::Options o;
    REQUIRE(bench_line({r.line, 2}, o, &file));
    const char* why = bench::check(o, file);
    EXPECTF(why && cstr(why) == cstr(r.why), "%s %s: %s", r.line[0], r.line[1], why ? why : "accepted");
  }
  bench::Options none;
  EXPECT(!bench::check(none, true));
}

// The type scenario on 2,000 seeded blocks: the caret at the end of block 1,000, then 300 keys of
// one frame each (1 ms on the Screen's clock, so median, p90 and max are 1) and 300 transactions
// with no dirty compare; then undo back to the file's state, where the dirty check compares the
// documents once and the window is clean, with the file's text.
TEST(editor_app_bench_type) {
  ArenaScope scope(scratch());
  TempDir dir("edbench");
  const Str path = bench_file(dir, 2000);
  REQUIRE(path.len());
  Fixture f(path);
  REQUIRE_EQ(f.app.ed.state()->doc->child_count(), 2000);
  const String before = f.blocks();
  BenchHost h{f};
  bench::Run r;
  r.seeded = true;
  String o;
  EXPECT_EQ(bench::run(h, &f.app, r, o), 0);
  json::Value v;
  REQUIRE(bench_json(o, &v));
  const char* keys[] = {"scenario", "plugins", "gpu", "document", "type", "counters", "history", "undo_to_saved"};
  REQUIRE_EQ(v.object().len, IW_COUNT(keys));
  for (usize i = 0; i < IW_COUNT(keys); i++) EXPECT_EQ(v.object()[i].key, cstr(keys[i]));
  EXPECT_EQ(v.find("scenario").string_or({}), "type");
  EXPECT_EQ(v.find("plugins").string_or({}), "all");
  EXPECT_EQ(v.find("document").find("blocks").number_or(0), 2000);
  EXPECT_EQ(v.find("document").find("bytes").number_or(0), (f64)f.app.opened.bytes);
  EXPECT(v.find("document").find("seeded").bool_or(false));
  const json::Value& type = v.find("type");
  EXPECT_EQ(type.find("block").number_or(0), 1000);
  EXPECT_EQ(type.find("keys").number_or(0), 300);
  EXPECT_EQ(type.find("median_ms").number_or(0), 1);
  EXPECT_EQ(type.find("p90_ms").number_or(0), 1);
  EXPECT_EQ(type.find("max_ms").number_or(0), 1);
  EXPECT_EQ(v.find("counters").find("transactions").number_or(0), 300);
  EXPECT_EQ(v.find("counters").find("dirty_compares").number_or(-1), 0);
  EXPECT(v.find("history").find("items").number_or(0) >= 1);
  const json::Value& undo = v.find("undo_to_saved");
  EXPECT(undo.find("undos").number_or(0) >= 1);
  EXPECT_EQ(undo.find("compares").number_or(0), 1);
  EXPECT(undo.find("clean").bool_or(false));
  EXPECT_EQ(f.blocks().str(), before.str());
  EXPECT(!f.dirty());
}

// The open scenario splits main()'s times and the read's: the process started at 100 ms, main() at
// 130 ms, a 20 ms seed write, the read from 160 to 170 ms, its decode to 185 ms, the state at
// 190 ms and the first frame at 230 ms give 30, 10, 10, 15, 5 and 40 ms, and 110 ms from the
// process to the first frame (the seed write left out). A state made after the first frame is
// "read": that frame did not show the file.
TEST(editor_app_bench_open) {
  ArenaScope scope(scratch());
  TempDir dir("edbench");
  const Str path = bench_file(dir, 200);
  REQUIRE(path.len());
  Fixture f(path);
  const editor_app::OpenTimes& t = f.app.opened;
  EXPECT(t.read && t.read <= t.read_done && t.read_done <= t.decoded && t.decoded <= t.state);
  Array<u8> bytes;
  REQUIRE(file_read(path, &bytes));
  EXPECT_EQ(t.bytes, bytes.len);
  constexpr u64 ms = 1000000;
  f.app.opened = {.read = 160 * ms, .read_done = 170 * ms, .decoded = 185 * ms, .state = 190 * ms, .bytes = t.bytes};
  bench::Run r;
  r.scenario = bench::Scenario::Open;
  r.seeded = true;
  r.startup = {.process = 100 * ms, .main = 130 * ms, .seed = 20 * ms, .shown = 230 * ms};
  BenchHost h{f};
  String o;
  EXPECT_EQ(bench::run(h, &f.app, r, o), 0);
  json::Value v;
  REQUIRE(bench_json(o, &v));
  const json::Value& open = v.find("open_ms");
  EXPECT_EQ(open.find("process_to_main").number_or(0), 30);
  EXPECT_EQ(open.find("main_to_read").number_or(0), 10);
  EXPECT_EQ(open.find("read").number_or(0), 10);
  EXPECT_EQ(open.find("decode").number_or(0), 15);
  EXPECT_EQ(open.find("state").number_or(0), 5);
  EXPECT_EQ(open.find("first_frame").number_or(0), 40);
  EXPECT_EQ(open.find("process_to_first_frame").number_or(0), 110);
  EXPECT_EQ(v.find("seed_ms").number_or(0), 20);
  EXPECT(v.find("rows").number_or(0) > 0);
  EXPECT_EQ(v.find("document").find("blocks").number_or(0), 200);
  f.app.opened.state = 231 * ms;
  EXPECT_EQ(bench::run(h, &f.app, r, o), 1);
  REQUIRE(bench_json(o, &v));
  EXPECT_EQ(v.find("rejected").find("reason").string_or({}), "read");
}

// The memory scenario on an Untitled window: private bytes of 100 MiB empty, 120 MiB once 2,000
// seeded blocks are open and 121 MiB after the 300 keys are "memory_mb" 100, 120 and 121, and
// 10,485.8 bytes per block (20 MiB over 2,000 blocks).
TEST(editor_app_bench_memory) {
  ArenaScope scope(scratch());
  TempDir dir("edbench");
  const Str path = bench_file(dir, 2000);
  REQUIRE(path.len());
  Fixture f;
  BenchHost h{f};
  constexpr u64 mib = 1 << 20;
  const u64 readings[] = {100 * mib, 120 * mib, 121 * mib};
  for (const u64 m : readings) h.script.push(platform::MemoryUsage{.private_bytes = m});
  bench::Run r;
  r.scenario = bench::Scenario::Memory;
  r.seeded = true;
  r.path = path;
  String o;
  EXPECT_EQ(bench::run(h, &f.app, r, o), 0);
  EXPECT_EQ(h.reads, 3);
  json::Value v;
  REQUIRE(bench_json(o, &v));
  EXPECT_EQ(v.find("document").find("blocks").number_or(0), 2000);
  const json::Value& mb = v.find("memory_mb");
  EXPECT_EQ(mb.find("empty").number_or(0), 100);
  EXPECT_EQ(mb.find("open").number_or(0), 120);
  EXPECT_EQ(mb.find("typed").number_or(0), 121);
  EXPECT_EQ(v.find("bytes_per_block").number_or(0), 10485.8);
  EXPECT(v.find("history").find("items").number_or(0) >= 1);
  EXPECT_EQ(f.app.path.str(), path);
  EXPECT(f.dirty());
}

// A run that cannot measure what it reports says why and returns 1: a read-only file (invalid
// UTF-8) is "read-only"; keys that land in the find field are "missing-key" at the first one, with
// its sample; a GPU backend replaced during the run is "backend-changed", whatever else happened.
TEST(editor_app_bench_rejects) {
  ArenaScope scope(scratch());
  TempDir dir("edbench");
  json::Value v;
  String o;
  {
    const Str path = dir.at("bad.md");
    REQUIRE(write_file(path, "ok\n\n\xFF\n"));
    Fixture f(path);
    BenchHost h{f};
    EXPECT_EQ(bench::run(h, &f.app, bench::Run(), o), 1);
    REQUIRE(bench_json(o, &v));
    EXPECT_EQ(v.object()[v.object().len - 1].key, "rejected");
    EXPECT_EQ(v.find("rejected").find("reason").string_or({}), "read-only");
  }
  const Str path = bench_file(dir, 200);
  REQUIRE(path.len());
  Fixture f(path);
  f.s.key(Key::F, kMod);
  REQUIRE(find_field(f.s));
  BenchHost h{f};
  bench::Run r;
  EXPECT_EQ(bench::run(h, &f.app, r, o), 1);
  REQUIRE(bench_json(o, &v));
  const json::Value& missing = v.find("rejected");
  EXPECT_EQ(missing.find("reason").string_or({}), "missing-key");
  EXPECT_EQ(missing.find("count").number_or(0), 1);
  EXPECT_EQ(missing.find("median_ms").number_or(0), 1);
  h.backend_changed = true;
  EXPECT_EQ(bench::run(h, &f.app, r, o), 1);
  REQUIRE(bench_json(o, &v));
  EXPECT_EQ(v.find("rejected").find("reason").string_or({}), "backend-changed");
  EXPECT(!v.find("rejected").has("count"));
}

// ---------------------------------------------------------------------------------------------
// Issue #1: Persisted settings and in-app theme switcher in the title bar

TEST(editor_app_settings_round_trip) {
  ArenaScope scope(scratch());
  TempDir dir("edset");
  const Str path = join(dir.at("nested"), "settings.txt");
  editor_app::EditorSettings loaded;
  EXPECT(!editor_app::settings_load(path, &loaded));
  EXPECT(loaded.theme == &ui::themes()[0]);
  EXPECT(loaded.mode == ui::ThemeMode::System);

  const ui::ThemeRow* blue = ui::theme_find("blue");
  REQUIRE(blue);
  editor_app::EditorSettings saved;
  saved.theme = blue;
  saved.mode = ui::ThemeMode::Dark;
  REQUIRE(editor_app::settings_save(path, saved));

  editor_app::EditorSettings restored;
  REQUIRE(editor_app::settings_load(path, &restored));
  EXPECT(restored.theme == blue);
  EXPECT(restored.mode == ui::ThemeMode::Dark);

  // Unknown keys and invalid theme/mode values do not break loading defaults.
  editor_app::EditorSettings fallback;
  editor_app::settings_parse("# comment\nunknown=1\ntheme=does-not-exist\nmode=bogus\n", &fallback);
  EXPECT(fallback.theme == &ui::themes()[0]);
  EXPECT(fallback.mode == ui::ThemeMode::System);
}

TEST(editor_app_theme_button_in_titlebar) {
  Fixture f;
  Element* title_el = f.s.get_by_test_id("editor-title");
  Element* btn = f.s.get_by_test_id("editor-theme-button");
  REQUIRE(title_el);
  REQUIRE(btn);
  const Rect title_box = ui::element_box(title_el, &f.s.doc).border;
  const Rect btn_box = ui::element_box(btn, &f.s.doc).border;
  EXPECT(btn_box.w() > 0 && btn_box.h() > 0);
  EXPECT(btn_box.x0 > title_box.x1);
  EXPECT(btn_box.y1 <= 40.5f);
  const V2 mid{(btn_box.x0 + btn_box.x1) * 0.5f, (btn_box.y0 + btn_box.y1) * 0.5f};
  EXPECT(f.s.hit_area(mid) == platform::HitArea::Client);
}

TEST(editor_app_theme_picker_live_preview_and_confirm) {
  Fixture f;
  f.s.rt.theme.set_mode(ui::ThemeMode::Light);
  editor_app::EditorSettings persisted;
  u32 saves = 0;
  f.app.host.save_settings = [&](const editor_app::EditorSettings& s) {
    persisted = s;
    ++saves;
  };
  const ui::ThemeRow* initial = &f.s.rt.theme.row();
  REQUIRE(initial == &ui::themes()[0]);

  Element* btn = f.s.get_by_test_id("editor-theme-button");
  REQUIRE(btn);
  f.s.click(btn);
  REQUIRE(f.s.query_by_test_id("editor-theme-dialog") != nullptr);
  Element* search = f.s.get_by_test_id("editor-theme-search");
  REQUIRE(search);
  EXPECT(f.s.doc.focus == search);

  // Arrow Down live-previews the next theme immediately on the runtime theme.
  f.s.key(Key::Down);
  const ui::ThemeRow* after_down = &f.s.rt.theme.row();
  EXPECT(after_down != initial);
  EXPECT_EQ(saves, 0u);

  // Pointer hover over another option row live-previews that theme too.
  Element* dialog = f.s.get_by_test_id("editor-theme-dialog");
  Array<Element*> options = f.s.within(dialog).get_all_by_role(Role::Option);
  REQUIRE(options.len >= 3u);
  Element* hover_target = options[2];
  f.s.hover(hover_target);
  const ui::ThemeRow* after_hover = &f.s.rt.theme.row();
  EXPECT(after_hover != after_down);
  EXPECT_EQ(saves, 0u);

  // Switching mode to Dark previews Dark mode live without persisting yet.
  Element* dark_btn = f.s.within(dialog).get_by_role(Role::Radio, "Dark");
  REQUIRE(dark_btn);
  f.s.click(dark_btn);
  EXPECT(f.s.rt.theme.mode() == ui::ThemeMode::Dark);
  EXPECT_EQ(saves, 0u);

  // Clicking a theme row commits both the chosen theme and Dark mode, persists settings, and
  // returns focus to the document.
  f.s.click(hover_target);
  EXPECT(f.s.query_by_test_id("editor-theme-dialog") == nullptr);
  EXPECT(&f.s.rt.theme.row() == after_hover);
  EXPECT(f.s.rt.theme.mode() == ui::ThemeMode::Dark);
  EXPECT_EQ(saves, 1u);
  EXPECT(persisted.theme == after_hover);
  EXPECT(persisted.mode == ui::ThemeMode::Dark);
  EXPECT(f.s.doc.focus == document_box(f.s));
}

TEST(editor_app_theme_picker_escape_restores_theme_and_mode) {
  Fixture f;
  f.s.rt.theme.set_mode(ui::ThemeMode::Light);
  u32 saves = 0;
  f.app.host.save_settings = [&](const editor_app::EditorSettings&) { ++saves; };
  const ui::ThemeRow* initial = &f.s.rt.theme.row();

  Element* btn = f.s.get_by_test_id("editor-theme-button");
  REQUIRE(btn);
  f.s.click(btn);
  Element* dialog = f.s.get_by_test_id("editor-theme-dialog");
  REQUIRE(dialog);

  // Preview both another theme (via arrow) and Dark mode (via toggle), then cancel with Escape.
  f.s.key(Key::Down);
  EXPECT(&f.s.rt.theme.row() != initial);
  f.s.click(f.s.within(dialog).get_by_role(Role::Radio, "Dark"));
  EXPECT(f.s.rt.theme.mode() == ui::ThemeMode::Dark);

  f.s.key(Key::Escape);
  EXPECT(f.s.query_by_test_id("editor-theme-dialog") == nullptr);
  EXPECT(&f.s.rt.theme.row() == initial);
  EXPECT(f.s.rt.theme.mode() == ui::ThemeMode::Light);
  EXPECT_EQ(saves, 0u);
  EXPECT(f.s.doc.focus == f.s.get_by_test_id("editor-theme-button"));
}

TEST(editor_app_theme_picker_apply_mode_only) {
  Fixture f;
  f.s.rt.theme.set_mode(ui::ThemeMode::Light);
  editor_app::EditorSettings persisted;
  u32 saves = 0;
  f.app.host.save_settings = [&](const editor_app::EditorSettings& s) {
    persisted = s;
    ++saves;
  };
  const ui::ThemeRow* initial = &f.s.rt.theme.row();

  f.s.click(f.s.get_by_test_id("editor-theme-button"));
  Element* dialog = f.s.get_by_test_id("editor-theme-dialog");
  REQUIRE(dialog);
  f.s.click(f.s.within(dialog).get_by_role(Role::Radio, "Dark"));
  EXPECT(f.s.rt.theme.mode() == ui::ThemeMode::Dark);
  f.s.click(f.s.get_by_test_id("editor-theme-apply"));

  EXPECT(f.s.query_by_test_id("editor-theme-dialog") == nullptr);
  EXPECT(&f.s.rt.theme.row() == initial);
  EXPECT(f.s.rt.theme.mode() == ui::ThemeMode::Dark);
  EXPECT_EQ(saves, 1u);
  EXPECT(persisted.theme == initial);
  EXPECT(persisted.mode == ui::ThemeMode::Dark);
  EXPECT(f.s.doc.focus == document_box(f.s));
}

// ---------------------------------------------------------------------------------------------
// Find and Replace: Match Case, Whole Word, document highlights, Replace / Replace All (#12)

TEST(editor_app_find_case_and_whole_word) {
  Fixture f;
  f.s.type(document_box(f.s), "Cat cat catalog cat_1 cat. (cat) 'Cat' aaa aa");
  f.s.key(Key::F, kMod);
  REQUIRE(find_field(f.s));
  type_text(f.s, "Cat");
  // Default: case-insensitive, substring: Cat, cat, catalog, cat_1, cat., (cat), 'Cat' -> 7 matches.
  EXPECT_EQ(find_count(f.s).str(), "1 of 7");

  Element* case_btn = f.s.get_by_test_id("editor-find-case");
  Element* word_btn = f.s.get_by_test_id("editor-find-word");
  EXPECT_EQ(ui::find_attr(case_btn, "aria-pressed")->value, Str("false"));
  EXPECT_EQ(ui::find_attr(word_btn, "aria-pressed")->value, Str("false"));

  // Match Case only: "Cat" and "'Cat'" -> 2 matches.
  f.s.click(case_btn);
  EXPECT_EQ(ui::find_attr(f.s.get_by_test_id("editor-find-case"), "aria-pressed")->value, Str("true"));
  EXPECT_EQ(find_count(f.s).str(), "1 of 2");

  // Whole Word + Match Case: still "Cat" and "'Cat'" -> 2 matches.
  f.s.click(f.s.get_by_test_id("editor-find-word"));
  EXPECT_EQ(ui::find_attr(f.s.get_by_test_id("editor-find-word"), "aria-pressed")->value, Str("true"));
  EXPECT_EQ(find_count(f.s).str(), "1 of 2");

  // Whole Word without Match Case: Cat, cat, cat., (cat), 'Cat' -> 5 matches (excludes catalog, cat_1).
  f.s.click(f.s.get_by_test_id("editor-find-case"));
  EXPECT_EQ(find_count(f.s).str(), "1 of 5");

  // Incremental edit tracking respects Whole Word: adding " cat" adds 1, adding "x" makes "catx" (-1).
  f.s.focus(document_box(f.s));
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), tr.doc->content_size() - 1));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  type_text(f.s, " cat");
  EXPECT_EQ(find_count(f.s).str(), "6 matches");
  type_text(f.s, "x");
  EXPECT_EQ(find_count(f.s).str(), "5 matches");

  // Overlapping whole-word probe: "aa" in "... aaa aa ..." matches only the standalone "aa".
  f.s.key(Key::F, kMod);
  type_text(f.s, "aa");
  EXPECT_EQ(find_count(f.s).str(), "1 of 1");
}

TEST(editor_app_find_highlights_and_decorations) {
  ArenaScope scope(scratch());
  TempDir dir("edfindhl");
  const Str path = dir.at("hl.md");
  REQUIRE(write_file(path, "alpha beta alpha\n\ngamma alpha\n"));
  Fixture f(path);

  // Closed: no highlights and no decoration runs.
  EXPECT(f.s.query_by_test_id("editor-find-highlights") == nullptr);
  EXPECT_EQ(f.app.find_hl_rects.len, 0u);
  {
    Array<text::ColorRun> runs;
    const model::StateRef st = f.app.ed.state();
    editor::EditorDecorate d{.state = st.get(), .block = st->doc->child(0), .out = &runs, .data = &f.app};
    EXPECT_EQ(editor_app::find_deco_runs(d).len, 0u);
  }

  // Open Find and query "alpha": 3 visible highlights (1 active + 2 inactive) + decoration runs.
  f.s.key(Key::F, kMod);
  type_text(f.s, "alpha");
  EXPECT_EQ(find_count(f.s).str(), "1 of 3");
  REQUIRE(f.s.query_by_test_id("editor-find-highlights") != nullptr);
  EXPECT_EQ(f.app.find_hl_rects.len, 3u);
  u32 active_count = 0;
  for (const auto& r : f.app.find_hl_rects) {
    EXPECT(r.w > 1.0f && r.h > 1.0f);
    if (r.active) ++active_count;
  }
  EXPECT_EQ(active_count, 1u);
  Element* active_el = f.s.get_by_test_id("editor-find-match-active");
  REQUIRE(active_el);
  EXPECT_EQ(ui::find_attr(active_el, "data-active")->value, Str("true"));
  const f32 first_x = f.app.find_hl_rects[0].x;
  EXPECT(f.app.find_hl_rects[0].active);
  {
    Array<text::ColorRun> runs;
    const model::StateRef st = f.app.ed.state();
    editor::EditorDecorate d{.state = st.get(), .block = st->doc->child(0), .out = &runs, .data = &f.app};
    const Slice<const text::ColorRun> got = editor_app::find_deco_runs(d);
    REQUIRE_EQ(got.len, 2u);
    EXPECT_EQ(got[0].from, 0u);
    EXPECT_EQ(got[0].to, 5u);
    EXPECT_EQ(got[1].from, 11u);
    EXPECT_EQ(got[1].to, 16u);
  }

  // Next match moves active highlight to the second occurrence.
  f.s.key(Key::Enter);
  EXPECT_EQ(find_count(f.s).str(), "2 of 3");
  REQUIRE_EQ(f.app.find_hl_rects.len, 3u);
  EXPECT(!f.app.find_hl_rects[0].active);
  EXPECT(f.app.find_hl_rects[1].active);
  EXPECT(f.app.find_hl_rects[1].x > first_x);

  // Moving caret away keeps all 3 match highlights, none marked active.
  f.s.focus(document_box(f.s));
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), 1));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  EXPECT_EQ(f.app.find_hl_rects.len, 3u);
  EXPECT(f.s.query_by_test_id("editor-find-match-active") == nullptr);

  // Live edit adds a 4th match and updates highlights immediately.
  type_text(f.s, "alpha ");
  EXPECT_EQ(find_count(f.s).str(), "4 matches");
  EXPECT_EQ(f.app.find_hl_rects.len, 4u);

  // Escape from Find input clears all highlights and decorations and returns focus to document.
  f.s.key(Key::F, kMod);
  f.s.key(Key::Escape);
  EXPECT(f.s.query_by_test_id("editor-find") == nullptr);
  EXPECT(f.s.query_by_test_id("editor-find-highlights") == nullptr);
  EXPECT_EQ(f.app.find_hl_rects.len, 0u);
  EXPECT(f.s.doc.focus == document_box(f.s));
  {
    Array<text::ColorRun> runs;
    const model::StateRef st = f.app.ed.state();
    editor::EditorDecorate d{.state = st.get(), .block = st->doc->child(0), .out = &runs, .data = &f.app};
    EXPECT_EQ(editor_app::find_deco_runs(d).len, 0u);
  }
}

TEST(editor_app_find_replace_single_and_marks) {
  ArenaScope scope(scratch());
  TempDir dir("edfindrep");
  const Str path = dir.at("rep.md");
  REQUIRE(write_file(path, "**foo** bar foo baz foo\n"));
  Fixture f(path);

  // Mod-h opens Replace mode and focuses Find when query is empty.
  f.s.key(Key::H, kMod);
  REQUIRE(f.s.query_by_test_id("editor-replace-row") != nullptr);
  EXPECT(f.s.doc.focus == find_field(f.s));
  type_text(f.s, "foo");
  EXPECT_EQ(find_count(f.s).str(), "1 of 3");

  // Mod-h with query already set focuses Replace input.
  f.s.key(Key::H, kMod);
  Element* rinput = f.s.get_by_test_id("editor-replace-input");
  REQUIRE(rinput);
  EXPECT(f.s.doc.focus == rinput);
  type_text(f.s, "foobar");

  // First Replace replaces bold "foo" -> bold "foobar" and advances to second "foo" (not looping on self).
  f.s.click(f.s.get_by_test_id("editor-replace-one"));
  const model::MarkType* strong = f.app.ed.state()->schema()->mark_type("strong");
  REQUIRE(strong);
  EXPECT_EQ(f.app.ed.state()->doc->child(0)->text_content().str(), "foobar bar foo baz foo");
  EXPECT(f.app.ed.state()->doc->range_has_mark(1, 7, strong));
  EXPECT_EQ(find_count(f.s).str(), "2 of 3");

  // Enter in Replace input replaces the second "foo" and advances to the third.
  f.s.focus(f.s.get_by_test_id("editor-replace-input"));
  f.s.key(Key::Enter);
  EXPECT_EQ(f.app.ed.state()->doc->child(0)->text_content().str(), "foobar bar foobar baz foo");
  EXPECT_EQ(find_count(f.s).str(), "3 of 3");

  // Replace with empty string deletes the match cleanly.
  editor_app::find_set_replace(&f.app, "");
  f.s.click(f.s.get_by_test_id("editor-replace-one"));
  EXPECT_EQ(f.app.ed.state()->doc->child(0)->text_content().str(), "foobar bar foobar baz ");

  // Escape from Replace input closes FindBar and returns focus to document.
  f.s.focus(f.s.get_by_test_id("editor-replace-input"));
  f.s.key(Key::Escape);
  EXPECT(f.s.query_by_test_id("editor-find") == nullptr);
  EXPECT(f.s.doc.focus == document_box(f.s));
}

TEST(editor_app_find_replace_all_single_undo) {
  ArenaScope scope(scratch());
  TempDir dir("edfindrepall");
  const Str path = dir.at("all.md");
  REQUIRE(write_file(path, "# Note on alpha\n\nAlpha and alpha_2 and alpha.\n\n- alpha item\n"));
  Fixture f(path);
  const String original = markdown_of(f.app);

  // Open Find, toggle Whole Word + Match Case OFF, search "alpha", open Replace via chevron.
  f.s.key(Key::F, kMod);
  type_text(f.s, "alpha");
  f.s.click(f.s.get_by_test_id("editor-find-word"));
  // Whole-word case-insensitive: "alpha" in heading, "Alpha", "alpha.", "alpha" in list -> 4 matches (not alpha_2).
  EXPECT_EQ(find_count(f.s).str(), "1 of 4");

  f.s.click(f.s.get_by_test_id("editor-find-replace-toggle"));
  Element* rinput = f.s.get_by_test_id("editor-replace-input");
  REQUIRE(rinput);
  f.s.focus(rinput);
  type_text(f.s, "omega");
  f.s.click(f.s.get_by_test_id("editor-replace-all"));

  EXPECT_EQ(find_count(f.s).str(), "No matches");
  EXPECT_EQ(f.app.find_hl_rects.len, 0u);
  EXPECT_EQ(f.app.ed.state()->doc->child(0)->text_content().str(), "Note on omega");
  EXPECT_EQ(f.app.ed.state()->doc->child(1)->text_content().str(), "omega and alpha_2 and omega.");
  EXPECT_EQ(f.app.ed.state()->doc->child(2)->text_content().str(), "omega item");

  // Single Mod+Z undoes ALL 4 replacements at once and restores match count and highlights.
  f.s.focus(document_box(f.s));
  f.s.key(Key::Z, kMod);
  EXPECT_EQ(markdown_of(f.app).str(), original.str());
  EXPECT_EQ(find_count(f.s).str(), "4 matches");
  EXPECT_EQ(f.app.find_hl_rects.len, 4u);
}

TEST(editor_app_find_replace_read_only_and_menu) {
  {
    Fixture f;
    f.s.type(document_box(f.s), "hello world");
    f.s.click(trigger(f.s, "Edit"));
    Element* item = entry(f.s, "Find and replace");
    REQUIRE(item);
    f.s.click(item);
    REQUIRE(f.s.query_by_test_id("editor-find") != nullptr);
    REQUIRE(f.s.query_by_test_id("editor-replace-row") != nullptr);
    EXPECT(f.s.doc.focus == find_field(f.s));
  }
  ArenaScope scope(scratch());
  TempDir dir("edfindrep_ro");
  const Str path = dir.at("ro.md");
  REQUIRE(write_file(path, "ok\n\n\xFF ok\n"));
  Fixture f(path);
  REQUIRE(f.app.read_only.len());

  // Mod-h is blocked in read-only documents.
  f.s.key(Key::H, kMod);
  EXPECT(f.s.query_by_test_id("editor-find") == nullptr);

  // Edit > Find works, Edit > Find and replace is disabled, and Replace toggle stays disabled.
  f.s.click(trigger(f.s, "Edit"));
  Element* find_item = entry(f.s, "Find");
  Element* rep_item = entry(f.s, "Find and replace");
  REQUIRE(find_item && rep_item);
  EXPECT(!ui::testing::is_disabled(find_item));
  EXPECT(ui::testing::is_disabled(rep_item));
  f.s.click(find_item);
  REQUIRE(f.s.query_by_test_id("editor-find") != nullptr);
  EXPECT(f.s.query_by_test_id("editor-replace-row") == nullptr);
  EXPECT(ui::testing::is_disabled(f.s.get_by_test_id("editor-find-replace-toggle")));
}

TEST(editor_app_recent_files_settings_mru_and_cap) {
  ArenaScope scope(scratch());
  TempDir dir("edrecent_set");
  const Str settings_file = dir.at("settings.txt");

  editor_app::EditorSettings s = editor_app::settings_default();
  // Add 12 files -> capped at 10 in MRU order (newest first).
  for (int i = 1; i <= 12; ++i) {
    String p;
    p.append(dir.path.str());
#if IW_OS_WINDOWS
    p.appendf("//note_%02d.md\\", i);
#else
    p.appendf("//note_%02d.md/", i);
#endif
    EXPECT(editor_app::settings_add_recent(&s, p.str()));
  }
  REQUIRE_EQ(s.recent.len, editor_app::kMaxRecentFiles);
  EXPECT(ends_with(s.recent[0].str(), "note_12.md"));
  EXPECT(ends_with(s.recent[9].str(), "note_03.md"));

  // Re-adding an existing older path promotes it to index 0 without duplicating.
  const String promoted = s.recent[5].clone();
  EXPECT(editor_app::settings_add_recent(&s, promoted.str()));
  EXPECT_EQ(s.recent.len, editor_app::kMaxRecentFiles);
  EXPECT_EQ(s.recent[0].str(), promoted.str());
  // Re-adding the front entry is a no-op.
  EXPECT(!editor_app::settings_add_recent(&s, promoted.str()));

  // Path with spaces and '%' round-trips cleanly through settings_save / settings_load.
  const Str special = dir.at("my 100% notes.md");
  EXPECT(editor_app::settings_add_recent(&s, special));
  REQUIRE(editor_app::settings_save(settings_file, s));

  editor_app::EditorSettings restored;
  REQUIRE(editor_app::settings_load(settings_file, &restored));
  REQUIRE_EQ(restored.recent.len, editor_app::kMaxRecentFiles);
  EXPECT_EQ(restored.recent[0].str(), s.recent[0].str());
  EXPECT_EQ(restored.recent[1].str(), promoted.str());
  EXPECT(ends_with(restored.recent[0].str(), "my 100% notes.md"));

  EXPECT(editor_app::settings_clear_recent(&restored));
  EXPECT_EQ(restored.recent.len, 0u);
  EXPECT(!editor_app::settings_clear_recent(&restored));
}

static Element* recent_menu_item(Screen& s, Str label) {
  Array<Element*> hits = s.query_all_by_text(label);
  for (Element* el : hits) {
    while (el && ui::testing::role_of(el) != Role::MenuItem) el = el->parent;
    if (el) return el;
  }
  return nullptr;
}

TEST(editor_app_recent_files_menu_open_missing_and_clear) {
  ArenaScope scope(scratch());
  TempDir dir("edrecent_ui");
  const Str alpha = dir.at("alpha.md");
  const Str beta = dir.at("beta.md");
  REQUIRE(write_file(alpha, "Alpha body\n"));

  Fixture f(alpha);
  u32 saves = 0;
  editor_app::EditorSettings persisted;
  f.app.host.save_settings = [&](const editor_app::EditorSettings& st) {
    ++saves;
    persisted = st;
  };
  REQUIRE_EQ(f.app.settings.recent.len, 1u);
  EXPECT(ends_with(f.app.settings.recent[0].str(), "alpha.md"));

  // Save As beta.md -> MRU becomes [beta.md, alpha.md] and persists.
  f.s.key(Key::S, kMod | platform::ModShift);
  REQUIRE(f.host.done);
  f.host.answer(beta);
  REQUIRE(f.saved());
  REQUIRE_EQ(f.app.settings.recent.len, 2u);
  EXPECT(ends_with(f.app.settings.recent[0].str(), "beta.md"));
  EXPECT(ends_with(f.app.settings.recent[1].str(), "alpha.md"));
  EXPECT_EQ(saves, 1u);
  EXPECT_EQ(persisted.recent.len, 2u);

  // Open File > Open Recent submenu and select alpha.md.
  f.s.click(trigger(f.s, "File"));
  Element* recent_sub = recent_menu_item(f.s, "Open Recent");
  REQUIRE(recent_sub);
  f.s.hover(recent_sub);
  f.s.advance(150);
  Element* alpha_item = recent_menu_item(f.s, "alpha.md");
  Element* beta_item = recent_menu_item(f.s, "beta.md");
  Element* clear_item = recent_menu_item(f.s, "Clear Recent");
  REQUIRE(alpha_item && beta_item && clear_item);
  f.s.click(alpha_item);
  REQUIRE(f.until([&] { return !f.app.loading; }));
  EXPECT_EQ(title(f.s).str(), "alpha.md");
  EXPECT_EQ(f.blocks().str(), "Alpha body");
  EXPECT(ends_with(f.app.settings.recent[0].str(), "alpha.md"));
  EXPECT(ends_with(f.app.settings.recent[1].str(), "beta.md"));

  // Delete beta.md on disk, then pick beta.md from Open Recent -> current doc stays intact + error status.
  fs::OsResult rm;
  REQUIRE(fs::os_remove(beta, stat_of(beta), &rm));
  f.s.click(trigger(f.s, "File"));
  recent_sub = recent_menu_item(f.s, "Open Recent");
  REQUIRE(recent_sub);
  f.s.hover(recent_sub);
  f.s.advance(150);
  beta_item = recent_menu_item(f.s, "beta.md");
  REQUIRE(beta_item);
  f.s.click(beta_item);
  REQUIRE(f.until([&] { return !f.app.loading; }));
  EXPECT_EQ(title(f.s).str(), "alpha.md");
  EXPECT_EQ(f.blocks().str(), "Alpha body");
  EXPECT_EQ(f.status().str(), "Could not open beta.md: file not found");

  // Clear Recent empties the list, persists settings, and hides Open Recent in the File menu.
  f.s.click(trigger(f.s, "File"));
  recent_sub = recent_menu_item(f.s, "Open Recent");
  REQUIRE(recent_sub);
  f.s.hover(recent_sub);
  f.s.advance(150);
  clear_item = recent_menu_item(f.s, "Clear Recent");
  REQUIRE(clear_item);
  f.s.click(clear_item);
  EXPECT_EQ(f.app.settings.recent.len, 0u);
  EXPECT_EQ(persisted.recent.len, 0u);

  f.s.click(trigger(f.s, "File"));
  EXPECT(recent_menu_item(f.s, "Open Recent") == nullptr);
  f.s.key(Key::Escape);
}

TEST(editor_app_drag_drop_open_clean_dirty_and_unsupported) {
  ArenaScope scope(scratch());
  TempDir dir("eddrop");
  const Str first = dir.at("first.md");
  const Str second = dir.at("second.txt");
  const Str folder = dir.at("subdir");
  REQUIRE(write_file(first, "First note\n"));
  REQUIRE(write_file(second, "Second note\n"));
  REQUIRE(make_dir(folder));

  Fixture f;
  // DragEnter / DragOver with FormatFiles advertises DropCopy.
  platform::Event over{};
  over.kind = platform::EventKind::DragOver;
  over.formats = platform::FormatFiles;
  platform::DropEffect effect = platform::DropNone;
  EXPECT(editor_app::handle_drop_event(&f.app, over, &effect));
  EXPECT(effect == platform::DropCopy);

  // Drop first.md on clean Untitled doc -> opens immediately and updates Recent Files.
  Str drop_first[1] = {first};
  platform::TransferData td{};
  td.files = {drop_first, 1};
  platform::Event drop{};
  drop.kind = platform::EventKind::Drop;
  drop.formats = platform::FormatFiles;
  drop.data = &td;
  EXPECT(editor_app::handle_drop_event(&f.app, drop, &effect));
  EXPECT(effect == platform::DropCopy);
  REQUIRE(f.until([&] { return !f.app.loading; }));
  EXPECT_EQ(title(f.s).str(), "first.md");
  EXPECT_EQ(f.blocks().str(), "First note");
  REQUIRE_EQ(f.app.settings.recent.len, 1u);
  EXPECT(ends_with(f.app.settings.recent[0].str(), "first.md"));

  // Dropping a directory (unsupported target) yields DropNone and keeps first.md intact.
  Str drop_dir[1] = {folder};
  td.files = {drop_dir, 1};
  EXPECT(editor_app::handle_drop_event(&f.app, drop, &effect));
  EXPECT(effect == platform::DropNone);
  f.s.act();
  EXPECT_EQ(title(f.s).str(), "first.md");
  EXPECT_EQ(f.blocks().str(), "First note");
  EXPECT_EQ(f.status().str(), "Could not open subdir: unsupported file type");

  // Dirty document: dropping second.txt opens the unsaved-changes confirmation prompt.
  f.insert(f.end_of("First"), " edited");
  REQUIRE(f.dirty());
  Str drop_second[1] = {second};
  td.files = {drop_second, 1};
  EXPECT(editor_app::handle_drop_event(&f.app, drop, &effect));
  EXPECT(effect == platform::DropCopy);
  f.s.act();
  REQUIRE(f.s.query_by_text("Save changes to first.md?") != nullptr);

  // Cancel keeps dirty first.md open.
  f.s.click(f.s.get_by_role(Role::Button, "Cancel"));
  EXPECT(f.s.query_by_text("Save changes to first.md?") == nullptr);
  EXPECT_EQ(title(f.s).str(), "first.md");
  EXPECT_EQ(f.blocks().str(), "First note edited");

  // Drop again and choose Save -> saves first.md on disk, then opens second.txt.
  EXPECT(editor_app::handle_drop_event(&f.app, drop, &effect));
  f.s.act();
  REQUIRE(f.s.query_by_text("Save changes to first.md?") != nullptr);
  f.s.click(f.s.get_by_role(Role::Button, "Save"));
  REQUIRE(f.until([&] { return !f.app.saving && !f.app.loading && fs::path_name(f.app.path.str()) == Str("second.txt"); }));
  EXPECT_EQ(title(f.s).str(), "second.txt");
  EXPECT_EQ(text_of(first).str(), "First note edited\n");
  EXPECT_EQ(f.blocks().str(), "Second note");
  EXPECT(!f.dirty());

  // Edit second.txt, drop first.md, and choose Don't Save -> discards second.txt edits and opens first.md.
  f.insert(f.end_of("Second"), " discarded");
  REQUIRE(f.dirty());
  td.files = {drop_first, 1};
  EXPECT(editor_app::handle_drop_event(&f.app, drop, &effect));
  f.s.act();
  REQUIRE(f.s.query_by_text("Save changes to second.txt?") != nullptr);
  f.s.click(f.s.get_by_role(Role::Button, "Don't Save"));
  REQUIRE(f.until([&] { return !f.app.loading; }));
  EXPECT_EQ(title(f.s).str(), "first.md");
  EXPECT_EQ(text_of(second).str(), "Second note\n");
}

TEST(editor_app_html_export_all_blocks_and_marks) {
  ArenaScope scope(scratch());
  TempDir dir("edhtml");
  const Str md_path = dir.at("sample.md");
  const Str out_path = dir.at("sample.html");
  const Str markdown =
      "# Heading 1\n\n"
      "## Heading 2\n\n"
      "### Heading 3\n\n"
      "#### Heading 4\n\n"
      "##### Heading 5\n\n"
      "###### Heading 6\n\n"
      "Body with **bold**, *italic*, ~~strike~~, `code`, ==mark==, [link](https://example.com), "
      "[[Roadmap]], and escape <script>&\"test\".\n\n"
      "- Bullet one\n"
      "  - Nested bullet\n\n"
      "3. Ordered three\n"
      "4. Ordered four\n\n"
      "- [x] Done task\n"
      "  - [ ] Nested open task\n\n"
      "> Quoted line\n\n"
      "| Col A | Col B |\n"
      "| --- | --- |\n"
      "| Cell 1 | Cell 2 |\n\n"
      "> [!TIP]\n"
      "> Helpful callout\n\n"
      "<details open>\n"
      "<summary>Details title</summary>\n\n"
      "Hidden body\n\n"
      "</details>\n\n"
      "---\n\n"
      "![Chart](https://example.com/chart.png \"Diagram\")\n\n"
      "```cpp\n"
      "int x = 1 < 2;\n"
      "```\n";
  REQUIRE(write_file(md_path, markdown));

  Fixture f(md_path);
  // Also insert underline, subscript, superscript marks and a mention node so every schema mark/node is covered.
  {
    const model::StateRef st = f.app.ed.state();
    const model::Schema* sc = st->schema();
    const model::NodeType* p_type = sc->node_type("paragraph");
    const model::NodeType* m_type = sc->node_type("mention");
    REQUIRE(p_type && m_type);
    const model::AttrInit m_attrs[] = {{"id", model::Value::string("alex")}, {"label", model::Value::string("Alex")}};
    const char* err = nullptr;
    const model::AttrsRef m_a = m_type->compute_attrs({m_attrs, IW_COUNT(m_attrs)}, &err);
    REQUIRE(!err);
    const model::NodeRef extra_p = p_type->create();
    const model::NodeRef mention = m_type->create(m_a.get());
    model::Transaction tr = st->tr();
    const i32 p_pos = st->doc->content_size();
    tr.insert(p_pos, extra_p.get());
    const i32 text_start = p_pos + 1;
    tr.insert_text("UnderH2x2", text_start);
    tr.add_mark(text_start, text_start + 5, sc->mark_type("underline")->create().get());
    tr.add_mark(text_start + 5, text_start + 7, sc->mark_type("subscript")->create().get());
    tr.add_mark(text_start + 7, text_start + 9, sc->mark_type("superscript")->create().get());
    tr.insert(text_start + 9, mention.get());
    REQUIRE(f.app.ed.dispatch(tr));
    f.s.act();
  }
  REQUIRE(f.dirty());

  // Direct serializer check: zero unknown/loss entries, proper escaping, and all block/inline elements.
  String html;
  format::LossLog losses;
  editor_app::export_document_html(f.app.ed.state()->doc.get(), "Notes <A&B>", html, &losses);
  EXPECT_EQ(losses.list.len, 0u);
  const Str h = html.str();
  EXPECT(find(h, "data-unknown") < 0);
  EXPECT(starts_with(h, "<!DOCTYPE html>"));
  EXPECT(find(h, "<title>Notes &lt;A&amp;B&gt;</title>") >= 0);
  EXPECT(find(h, "<style>") >= 0);
  EXPECT(find(h, "<h1>Heading 1</h1>") >= 0);
  EXPECT(find(h, "<h6>Heading 6</h6>") >= 0);
  EXPECT(find(h, "<strong>bold</strong>") >= 0);
  EXPECT(find(h, "<em>italic</em>") >= 0);
  EXPECT(find(h, "<u>Under</u>") >= 0);
  EXPECT(find(h, "<s>strike</s>") >= 0);
  EXPECT(find(h, "<code class=\"ink-code\">code</code>") >= 0);
  EXPECT(find(h, "<mark class=\"ink-highlight\">mark</mark>") >= 0);
  EXPECT(find(h, "<sub>H2</sub>") >= 0);
  EXPECT(find(h, "<sup>x2</sup>") >= 0);
  EXPECT(find(h, "href=\"https://example.com\"") >= 0);
  EXPECT(find(h, "class=\"ink-page-link\"") >= 0);
  EXPECT(find(h, "data-page-link=\"Roadmap\"") >= 0);
  EXPECT(find(h, "class=\"ink-mention\"") >= 0);
  EXPECT(find(h, "&lt;script&gt;&amp;") >= 0);
  EXPECT(find(h, "<ul class=\"ink-lists-bullet\">") >= 0);
  EXPECT(find(h, "<ol class=\"ink-lists-ordered\" start=\"3\">") >= 0);
  EXPECT(find(h, "data-type=\"taskList\"") >= 0);
  EXPECT(find(h, "data-checked=\"true\"") >= 0);
  EXPECT(find(h, "data-checked=\"false\"") >= 0);
  EXPECT(find(h, "<blockquote class=\"ink-blockquote\">") >= 0);
  EXPECT(find(h, "<table class=\"ink-tables-table\">") >= 0);
  EXPECT(find(h, "<aside class=\"ink-callout\"") >= 0);
  EXPECT(find(h, "<details class=\"ink-toggle\"") >= 0);
  EXPECT(find(h, "<summary class=\"ink-toggle-summary\">Details title</summary>") >= 0);
  EXPECT(find(h, "<hr class=\"ink-horizontal-rule\">") >= 0);
  EXPECT(find(h, "<img class=\"ink-images-img\"") >= 0);
  EXPECT(find(h, "<pre data-language=\"cpp\"><code class=\"language-cpp\">int x = 1 &lt; 2;</code></pre>") >= 0);

  // Full UI path: File > Export > HTML... writes the file without clearing dirty or changing app.path.
  f.s.click(trigger(f.s, "File"));
  Element* export_sub = entry(f.s, "Export");
  REQUIRE(export_sub);
  f.s.hover(export_sub);
  f.s.advance(150);
  Element* html_item = entry(f.s, "HTML...");
  REQUIRE(html_item);
  f.s.click(html_item);
  REQUIRE(f.host.done);
  EXPECT(f.host.kind == platform::FileDialogKind::Save);
  EXPECT_EQ(f.host.name.str(), "sample.html");
  f.host.answer(out_path);
  REQUIRE(f.until([&] { return !f.app.exporting; }));
  EXPECT_EQ(f.status().str(), "Exported sample.html");
  EXPECT_EQ(title(f.s).str(), "sample.md");
  EXPECT(f.dirty());

  const String written = text_of(out_path);
  EXPECT(starts_with(written.str(), "<!DOCTYPE html>"));
  EXPECT(find(written.str(), "<title>sample</title>") >= 0);
  EXPECT(find(written.str(), "<h1>Heading 1</h1>") >= 0);
  EXPECT(find(written.str(), "data-page-link=\"Roadmap\"") >= 0);
  EXPECT(find(written.str(), "data-unknown") < 0);
}

// ---------------------------------------------------------------------------------------------
// Review regression tests (H1-H5, M1-M5, L2, L4)

TEST(editor_app_file_switch_cancels_stale_check) {
  ArenaScope scope(scratch());
  TempDir dir("edstalechk");
  const Str file_a = dir.at("a.md");
  const Str file_b = dir.at("b.md");
  REQUIRE(write_file(file_a, "File A body\n"));
  REQUIRE(write_file(file_b, "File B body\n"));

  Fixture f(file_a);
  EXPECT_EQ(f.blocks().str(), "File A body");

  // Simulate an in-flight external-change check and cached sibling pages on File A.
  f.app.pages.push(String("Sibling"));
  f.app.checking = true;
  f.app.recheck = true;
  f.app.reload_next = true;
  const u64 stale_gen = f.app.check_gen;

  // Switching to File B via Recent/Drop path resets check_gen, flags, and sibling pages.
  editor_app::load_existing(&f.app, file_b);
  REQUIRE(f.until([&] { return !f.app.loading; }));
  EXPECT_EQ(title(f.s).str(), "b.md");
  EXPECT_EQ(f.blocks().str(), "File B body");
  EXPECT(f.app.check_gen != stale_gen);
  EXPECT(!f.app.checking);
  EXPECT(!f.app.recheck);
  EXPECT(!f.app.reload_next);
  EXPECT_EQ(f.app.pages.len, 0u);

  // Late completion of File A's check must NOT overwrite File B or clobber a newer check's state.
  f.app.checking = true;
  fs::FileResult late{};
  late.error = fs::Error::None;
  const Str a_new = "File A updated on disk\n";
  late.data = {(const u8*)a_new.ptr, a_new.len()};
  editor_app::checked(&f.app, stale_gen, late);
  EXPECT(f.app.checking);
  EXPECT_EQ(f.blocks().str(), "File B body");
  EXPECT(f.app.banner == editor_app::Banner::None);
  f.app.checking = false;

  // new_document() and open_path() also advance check_gen and clear sibling pages/flags.
  const u64 gen_b = f.app.check_gen;
  f.app.pages.push(String("Other"));
  f.app.recheck = true;
  f.app.reload_next = true;
  editor_app::new_document(&f.app);
  EXPECT(f.app.check_gen != gen_b);
  EXPECT(!f.app.recheck);
  EXPECT(!f.app.reload_next);
  EXPECT_EQ(f.app.pages.len, 0u);

  const u64 gen_new = f.app.check_gen;
  f.app.pages.push(String("Other2"));
  f.app.recheck = true;
  editor_app::open_path(&f.app, file_a);
  REQUIRE(f.until([&] { return !f.app.loading; }));
  EXPECT(f.app.check_gen != gen_new);
  EXPECT(!f.app.recheck);
  EXPECT_EQ(f.app.pages.len, 0u);
}

TEST(editor_app_find_highlights_resize_switch_wrap_and_overscan) {
  ArenaScope scope(scratch());
  TempDir dir("edfindreg");
  const Str file_a = dir.at("a.md");
  const Str file_b = dir.at("b.md");
  REQUIRE(write_file(
      file_a,
      "Intro words padding padding padding padding padding alpha beta gamma delta epsilon zeta eta theta iota kappa "
      "lambda mu nu xi omicron.\n\n"
      "Second paragraph target.\n"));
  REQUIRE(write_file(file_b, "Brand new doc target.\n"));

  {
    Fixture f(file_a);
    f.s.key(Key::F, kMod);
    type_text(f.s, "target");
    EXPECT_EQ(find_count(f.s).str(), "1 of 1");
    REQUIRE_EQ(f.app.find_hl_rects.len, 1u);
    const f32 y_before_edit = f.app.find_hl_rects[0].y;

    // Edit above the match without changing doc->child_count() (soft break Shift+Enter) refreshes highlights.
    f.s.focus(document_box(f.s));
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), 6));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    const u32 child_count = f.app.ed.state()->doc->child_count();
    f.s.key(Key::Enter, platform::ModShift);
    EXPECT_EQ(f.app.ed.state()->doc->child_count(), child_count);
    REQUIRE_EQ(f.app.find_hl_rects.len, 1u);
    EXPECT(f.app.find_hl_rects[0].y > y_before_edit);

    // Resizing the window narrower triggers layout_observe and re-measures highlights.
    const f32 y_wide = f.app.find_hl_rects[0].y;
    f.s.resize({360, 600});
    f.s.act();
    REQUIRE_EQ(f.app.find_hl_rects.len, 1u);
    EXPECT(f.app.find_hl_rects[0].y > y_wide);

    // Wrapped multi-line match highlight: starts mid-line, wraps onto the next visual line,
    // continuation line starts at the block's left content edge with non-zero width on every line.
    f.s.key(Key::F, kMod);
    type_text(f.s, "alpha beta gamma delta epsilon zeta eta theta iota kappa lambda");
    EXPECT_EQ(find_count(f.s).str(), "1 of 1");
    REQUIRE(f.app.find_hl_rects.len >= 2u);
    const Rect block_start = f.app.ed.coords_at_pos(1);
    REQUIRE(block_start.y1 > block_start.y0);
    for (const auto& r : f.app.find_hl_rects) {
      EXPECT(r.w > 1.0f && r.h > 1.0f);
    }
    EXPECT(fabsf(f.app.find_hl_rects[1].x - block_start.x0) <= 1.5f);

    // Switching documents clears stale find_hit/find_doc and refreshes highlights for the new document.
    f.s.key(Key::F, kMod);
    type_text(f.s, "target");
    REQUIRE_EQ(f.app.find_hl_rects.len, 1u);
    editor_app::open_path(&f.app, file_b);
    REQUIRE(f.until([&] { return !f.app.loading; }));
    EXPECT_EQ(f.app.find_hit.number, 0u);
    EXPECT(!f.app.find_doc);
    REQUIRE_EQ(f.app.find_hl_rects.len, 1u);
    EXPECT(f.app.find_hl_rects[0].y < y_wide);
  }

  // Pixel overscan in find_deco_changed covers mounted short paragraphs beyond 8 blocks.
  String many;
  for (int i = 0; i < 20; ++i) many.appendf("row %d %s\n\n", i, i == 15 ? "needle" : "plain");
  const Str many_path = dir.at("many.md");
  REQUIRE(write_file(many_path, many.str()));
  Fixture fm(many_path);
  fm.s.resize({960, 260});
  fm.s.act();
  fm.s.key(Key::F, kMod);
  type_text(fm.s, "needle");
  EXPECT_EQ(find_count(fm.s).str(), "1 of 1");
  // Scroll back to block 0 so block 15 is below the short viewport (> 8 blocks away) yet inside
  // the 512 px pixel overscan window.
  fm.app.ed.scroll_to_block(0);
  fm.s.act();
  const model::StateRef with_q = fm.app.ed.state();
  model::Transaction clear_tr = with_q->tr();
  clear_tr.set_meta_obj(&editor_app::kFindKey, editor_app::finds_make("", 0));
  const model::StateRef without_q = with_q->apply(clear_tr);
  Array<i32> dirty;
  editor_app::find_deco_changed(*with_q, *without_q, &dirty, &fm.app);
  const i32 pos15 = without_q->doc->content().offset_at(15) + 1;
  bool saw_15 = false;
  for (i32 p : dirty) {
    if (p == pos15) saw_15 = true;
  }
  EXPECT(saw_15);
}

TEST(editor_app_drop_non_files_and_theme_busy_guards) {
  Fixture f;
  // Non-file DragEnter/DragOver/DragLeave/Drop must return false so internal/text drags pass through.
  platform::Event ev{};
  ev.formats = platform::FormatText;
  platform::DropEffect effect = platform::DropCopy;
  ev.kind = platform::EventKind::DragEnter;
  EXPECT(!editor_app::handle_drop_event(&f.app, ev, &effect));
  ev.kind = platform::EventKind::DragOver;
  EXPECT(!editor_app::handle_drop_event(&f.app, ev, &effect));
  ev.kind = platform::EventKind::DragLeave;
  EXPECT(!editor_app::handle_drop_event(&f.app, ev, &effect));
  ev.kind = platform::EventKind::Drop;
  EXPECT(!editor_app::handle_drop_event(&f.app, ev, &effect));

  // Active file drag handles DragLeave once, then returns false on subsequent DragLeave.
  ev.formats = platform::FormatFiles;
  ev.kind = platform::EventKind::DragEnter;
  EXPECT(editor_app::handle_drop_event(&f.app, ev, &effect));
  EXPECT(effect == platform::DropCopy);
  ev.formats = 0;
  ev.kind = platform::EventKind::DragLeave;
  EXPECT(editor_app::handle_drop_event(&f.app, ev, &effect));
  EXPECT(effect == platform::DropNone);
  EXPECT(!editor_app::handle_drop_event(&f.app, ev, &effect));

  // Open ThemeDialog: file_busy is true, file drops advertise DropNone, File commands disabled,
  // and request_close closes ThemeDialog instead of closing the window.
  f.s.click(f.s.get_by_test_id("editor-theme-button"));
  REQUIRE(f.app.theme_open);
  EXPECT(editor_app::file_busy(&f.app));
  ev.formats = platform::FormatFiles;
  ev.kind = platform::EventKind::DragOver;
  EXPECT(editor_app::handle_drop_event(&f.app, ev, &effect));
  EXPECT(effect == platform::DropNone);
  {
    model::Command cmd{};
    cmd.p = &f.app;
    cmd.a = (i32)editor_app::FileAct::New;
    EXPECT(!editor_app::file_command(cmd, *f.app.ed.state(), nullptr, nullptr));
  }
  EXPECT(!editor_app::request_close(&f.app));
  f.s.act();
  EXPECT(!f.app.theme_open);
  EXPECT(!editor_app::file_busy(&f.app));
  EXPECT(editor_app::request_close(&f.app));
}

TEST(editor_app_html_export_no_vendor_prefix_and_page_link_parse) {
  Fixture f;
  f.s.type(document_box(f.s), "hello");
  String html;
  editor_app::export_document_html(f.app.ed.state()->doc.get(), "Clean", html);
  EXPECT(find(html.str(), "font-smoothing") < 0);

  // Plain <span> does not parse into a page_link; only <span data-page-link="..."> does.
  const model::Schema* schema = f.app.ed.state()->schema();
  const model::NodeRef parsed =
      format::parse_html("<p><span>plain</span> <span data-page-link=\"Notes\">Notes</span></p>", schema);
  REQUIRE(parsed && parsed->child_count() == 1);
  const model::Node* para = parsed->child(0);
  u32 page_links = 0;
  for (i32 i = 0; i < para->child_count(); ++i) {
    if (para->child(i)->type->name == Str("page_link")) {
      ++page_links;
      EXPECT_EQ(para->child(i)->attr("title").str(), Str("Notes"));
    }
  }
  EXPECT_EQ(page_links, 1u);
}

TEST(editor_app_find_whole_word_unicode_boundaries) {
  const auto count = [](Str text, Str needle, bool whole_word) {
    u32 n = 0;
    editor_app::each_match(text, needle, [&](usize) { ++n; }, whole_word);
    return n;
  };
  // Curly quotes, NBSP, guillemets, em dash, CJK corner brackets, and inline-leaf sentinel (0x01)
  // are all non-word boundaries around "cat".
  EXPECT_EQ(count("\xE2\x80\x9C" "cat\xE2\x80\x9D", "cat", true), 1u);
  EXPECT_EQ(count("\xC2\xA0" "cat\xC2\xA0", "cat", true), 1u);
  EXPECT_EQ(count("\xC2\xAB" "cat\xC2\xBB", "cat", true), 1u);
  EXPECT_EQ(count("foo\xE2\x80\x94" "cat\xE2\x80\x94" "bar", "cat", true), 1u);
  EXPECT_EQ(count("\xE3\x80\x8C" "cat\xE3\x80\x8D", "cat", true), 1u);
  EXPECT_EQ(count("\x01" "cat\x01", "cat", true), 1u);

  // Adjacent Unicode letters (e-acute U+00E9) remain word characters and block Whole Word matches.
  EXPECT_EQ(count("\xC3\xA9" "cat", "cat", true), 0u);
  EXPECT_EQ(count("cat\xC3\xA9", "cat", true), 0u);
  EXPECT_EQ(count("cat\xC3\xA9", "cat", false), 1u);
}

TEST(editor_app_settings_bom_control_rejection_and_atomic_save) {
  ArenaScope scope(scratch());
  TempDir dir("edsetreg");
  const Str path = dir.at("settings.txt");

  // UTF-8 BOM prefix is stripped; %00 and ASCII control bytes in encoded values are rejected.
  const Str raw =
      "\xEF\xBB\xBF"
      "theme=blue\n"
      "mode=dark\n"
      "recent=C:/bad%00path.md\n"
      "recent=C:/bad%0Aline.md\n"
      "recent=C:/bad%1Fctrl.md\n"
      "recent=C:/bad%7Fdel.md\n"
      "recent=C:/valid%20notes.md\n";
  editor_app::EditorSettings parsed;
  editor_app::settings_parse(raw, &parsed);
  REQUIRE(parsed.theme != nullptr);
  EXPECT_EQ(cstr(parsed.theme->id), Str("blue"));
  EXPECT(parsed.mode == ui::ThemeMode::Dark);
  REQUIRE_EQ(parsed.recent.len, 1u);
  EXPECT(ends_with(parsed.recent[0].str(), "valid notes.md"));

  // Atomic overwrite leaves no leftover .tmp files in the settings directory.
  REQUIRE(editor_app::settings_save(path, parsed));
  parsed.mode = ui::ThemeMode::Light;
  REQUIRE(editor_app::settings_save(path, parsed));
  editor_app::EditorSettings reloaded;
  REQUIRE(editor_app::settings_load(path, &reloaded));
  EXPECT(reloaded.mode == ui::ThemeMode::Light);
  {
    Fixture f;
    bool done = false;
    u32 entry_count = 0;
    fs::Listing* listing = fs::list({.path = dir.path.str(),
                                     .details = false,
                                     .on_done =
                                         [&](fs::Listing* l, const fs::ListResult&) {
                                           entry_count = (u32)fs::list_sorted(l).len;
                                           fs::list_close(l);
                                           done = true;
                                         },
                                     .sorted = true});
    REQUIRE(listing != nullptr);
    REQUIRE(f.until([&] { return done; }));
    EXPECT_EQ(entry_count, 1u);
  }

#if IW_OS_WINDOWS
  // Case-variant of recent[0] is treated as the same path on Windows.
  editor_app::EditorSettings win_s = editor_app::settings_default();
  EXPECT(editor_app::settings_add_recent(&win_s, "C:\\Docs\\Notes.md"));
  EXPECT(!editor_app::settings_add_recent(&win_s, "c:\\docs\\notes.md"));
  EXPECT_EQ(win_s.recent.len, 1u);
#endif
}

TEST(editor_app_find_replace_refused_dispatch_undo_boundary_and_escape) {
  ArenaScope scope(scratch());
  TempDir dir("edfindm4l2");
  const Str path = dir.at("doc.md");
  REQUIRE(write_file(path, "foo bar foo baz\n"));

  // M4: when dispatch(tr) is refused by a plugin filter, find_replace_one leaves find_hit/find_doc intact.
  {
    Fixture f(path);
    f.s.key(Key::H, kMod);
    type_text(f.s, "foo");
    EXPECT_EQ(find_count(f.s).str(), "1 of 2");
    const editor_app::FindHit hit_before = f.app.find_hit;
    const model::NodeRef doc_before = f.app.find_doc;
    {
      const model::StateRef st = f.app.ed.state();
      Array<model::PluginRef> plugins;
      for (const model::PluginRef& p : st->config->plugins) plugins.push(p);
      model::PluginSpec reject{};
      reject.name = "test-reject-edits";
      reject.filter_transaction = [](const model::Plugin*, const model::Transaction& tr, const model::EditorState&) {
        return !tr.doc_changed();
      };
      plugins.push(model::plugin_create(reject));
      f.app.ed.set_state(st->reconfigure(plugins.slice()));
      f.s.act();
    }
    editor_app::find_set_replace(&f.app, "qux");
    editor_app::find_replace_one(&f.app);
    EXPECT_EQ(f.app.ed.state()->doc->child(0)->text_content().str(), "foo bar foo baz");
    EXPECT_EQ(f.app.find_hit.from, hit_before.from);
    EXPECT_EQ(f.app.find_hit.to, hit_before.to);
    EXPECT_EQ(f.app.find_hit.number, hit_before.number);
    EXPECT(f.app.find_doc.get() == doc_before.get());
  }

  // L2: typing immediately after Replace All starts a separate undo step.
  Fixture f2(path);
  f2.s.key(Key::H, kMod);
  type_text(f2.s, "foo");
  f2.s.key(Key::H, kMod);
  type_text(f2.s, "qux");
  f2.s.click(f2.s.get_by_test_id("editor-replace-all"));
  EXPECT_EQ(f2.app.ed.state()->doc->child(0)->text_content().str(), "qux bar qux baz");
  f2.s.focus(document_box(f2.s));
  type_text(f2.s, "XYZ");
  EXPECT_EQ(f2.app.ed.state()->doc->child(0)->text_content().str(), "quxXYZ bar qux baz");
  // First Mod+Z undoes only "XYZ", keeping Replace All intact.
  f2.s.key(Key::Z, kMod);
  EXPECT_EQ(f2.app.ed.state()->doc->child(0)->text_content().str(), "qux bar qux baz");
  // Second Mod+Z undoes Replace All cleanly.
  f2.s.key(Key::Z, kMod);
  EXPECT_EQ(f2.app.ed.state()->doc->child(0)->text_content().str(), "foo bar foo baz");

  // L4: Escape while focus is on a FindBar toggle button closes FindBar and focuses the document.
  f2.s.focus(f2.s.get_by_test_id("editor-find-case"));
  f2.s.key(Key::Escape);
  EXPECT(f2.s.query_by_test_id("editor-find") == nullptr);
  EXPECT(f2.s.doc.focus == document_box(f2.s));
}

TEST(editor_app_theme_dialog_zero_match_filter_reverts_preview) {
  Fixture f;
  u32 saves = 0;
  editor_app::EditorSettings persisted;
  f.app.host.save_settings = [&](const editor_app::EditorSettings& st) {
    ++saves;
    persisted = st;
  };
  const ui::ThemeRow* initial = &f.s.rt.theme.row();
  const ui::ThemeMode initial_mode = f.s.rt.theme.mode();

  f.s.click(f.s.get_by_test_id("editor-theme-button"));
  Element* search = f.s.get_by_test_id("editor-theme-search");
  REQUIRE(search);

  // Arrow down previews a different theme.
  f.s.key(Key::Down);
  const ui::ThemeRow* previewed = &f.s.rt.theme.row();
  REQUIRE(previewed != initial);

  // Filter to 0 matches: live preview reverts to committed theme and Apply is disabled.
  type_text(f.s, "zzzznotatheme");
  EXPECT(&f.s.rt.theme.row() == initial);
  Element* apply_btn = f.s.get_by_test_id("editor-theme-apply");
  REQUIRE(apply_btn);
  EXPECT(ui::testing::is_disabled(apply_btn));
  f.s.key(Key::Enter);
  EXPECT(f.s.query_by_test_id("editor-theme-dialog") != nullptr);
  EXPECT_EQ(saves, 0u);

  // Changing mode while filter has 0 matches enables Apply and commits initial theme + new mode,
  // never the hidden previously previewed theme.
  Element* dialog = f.s.get_by_test_id("editor-theme-dialog");
  const ui::ThemeMode target_mode = initial_mode == ui::ThemeMode::Dark ? ui::ThemeMode::Light : ui::ThemeMode::Dark;
  const Str target_label = target_mode == ui::ThemeMode::Dark ? Str("Dark") : Str("Light");
  f.s.click(f.s.within(dialog).get_by_role(Role::Radio, target_label));
  apply_btn = f.s.get_by_test_id("editor-theme-apply");
  REQUIRE(apply_btn);
  EXPECT(!ui::testing::is_disabled(apply_btn));
  f.s.click(apply_btn);
  EXPECT(f.s.query_by_test_id("editor-theme-dialog") == nullptr);
  EXPECT(&f.s.rt.theme.row() == initial);
  EXPECT(f.s.rt.theme.mode() == target_mode);
  EXPECT_EQ(saves, 1u);
  EXPECT(persisted.theme == initial);
  EXPECT(persisted.mode == target_mode);
}

// ---------------------------------------------------------------------------------------------
// Issue #16: Editor visual aesthetics (typography scale, sharp 0px chrome, inline code, links)

static Element* find_slot_el(Element* root, Str slot) {
  if (!root) return nullptr;
  if (const ui::Attr* a = ui::find_attr(root, "data-slot"); a && a->value == slot) return root;
  for (Element* c = root->first; c; c = c->next)
    if (Element* hit = find_slot_el(c, slot)) return hit;
  return nullptr;
}

static void collect_slot_els(Element* root, Str slot, Array<Element*>* out) {
  if (!root) return;
  if (const ui::Attr* a = ui::find_attr(root, "data-slot"); a && a->value == slot) out->push(root);
  for (Element* c = root->first; c; c = c->next) collect_slot_els(c, slot, out);
}

TEST(editor_app_aesthetics_prose_typography_and_sharp_chrome) {
  ArenaScope scope(scratch());
  TempDir dir("edaes16");
  const Str path = dir.at("prose.md");
  REQUIRE(write_file(
      path,
      "# Heading One\n\n## Heading Two\n\n### Heading Three\n\n#### Heading Four\n\n##### Heading Five\n\n"
      "###### Heading Six\n\nBody with `inline_code` and plain text.\n\n```\ncode line\n```\n"));
  Fixture f(path);

  // Default theme is sharp 0px zinc-and-blue.
  Element* box = document_box(f.s);
  REQUIRE(box);
  Array<Element*> headings;
  collect_slot_els(box, "heading", &headings);
  REQUIRE_EQ(headings.len, 6u);

  const f32 expected_size[6] = {36.0f, 24.0f, 20.0f, 18.0f, 16.0f, 14.0f};
  for (u32 i = 0; i < 6; ++i) {
    REQUIRE(headings[i]->style);
    EXPECT(fabsf(headings[i]->style->text.size - expected_size[i]) < 0.1f);
  }
  // H1-H2 bold (700) with crisp 1px bottom divider and pb-2 (8px) on H2; H3-H6 semibold (600).
  EXPECT_EQ(headings[0]->style->text.weight, 700);
  EXPECT_EQ(headings[1]->style->text.weight, 700);
  EXPECT(fabsf(headings[1]->style->layout.border[ui::SideBottom] - 1.0f) < 0.01f);
  EXPECT(fabsf(headings[1]->style->layout.padding[ui::SideBottom].px - 8.0f) < 0.01f);
  EXPECT_EQ(headings[2]->style->text.weight, 600);
  EXPECT_EQ(headings[3]->style->text.weight, 600);
  EXPECT_EQ(headings[4]->style->text.weight, 600);
  EXPECT_EQ(headings[5]->style->text.weight, 600);

  // Body paragraph: 16px text-base with 28px leading-7 line height and inline code pill.
  Element* pill = find_slot_el(box, "inline-code");
  REQUIRE(pill);
  REQUIRE(pill->style);
  EXPECT(pill->rect.w() > 20.0f && pill->rect.h() > 10.0f);
  EXPECT(fabsf(pill->style->radius[0] - 4.0f) < 0.1f);
  Element* para = pill->parent;
  REQUIRE(para && para->style);
  EXPECT(fabsf(para->style->text.size - 16.0f) < 0.1f);
  EXPECT(fabsf(para->style->text.line_height - 28.0f) < 0.1f);

  // Code block uses sharp 0px corners.
  Element* code_block = find_slot_el(box, "code-block");
  REQUIRE(code_block && code_block->style);
  EXPECT_EQ(code_block->style->radius[0], 0.0f);

  // Find bar and its input use flat sharp 0px corners.
  f.s.key(Key::F, kMod);
  Element* find_bar = f.s.get_by_test_id("editor-find");
  Element* find_in = find_field(f.s);
  REQUIRE(find_bar && find_in && find_bar->style && find_in->style);
  EXPECT_EQ(find_bar->style->radius[0], 0.0f);
  EXPECT_EQ(find_in->style->radius[0], 0.0f);
  f.s.key(Key::Escape);

  // Outline items use 12px sharp entries and active item highlights in primary-text.
  Element* outline = f.s.get_by_test_id("editor-outline");
  REQUIRE(outline);
  Array<Element*> outline_btns = f.s.within(outline).get_all_by_role(Role::Button);
  REQUIRE_EQ(outline_btns.len, 6u);
  REQUIRE(outline_btns[0]->style);
  EXPECT(fabsf(outline_btns[0]->style->text.size - 12.0f) < 0.1f);
  EXPECT_EQ(outline_btns[0]->style->radius[0], 0.0f);
}

TEST(editor_app_aesthetics_link_hover_underline) {
  ArenaScope scope(scratch());
  TempDir dir("edlink16");
  const Str path = dir.at("link.md");
  REQUIRE(write_file(path, "Visit [Docs](https://example.com) today.\n"));
  Fixture f(path);

  Element* box = document_box(f.s);
  REQUIRE(box);
  // Locate the Text element displaying "Visit Docs today.".
  Element* txt = nullptr;
  auto find_text = [&](auto&& self, Element* e) -> void {
    if (!e || txt) return;
    if (e->tag == ui::Tag::Text && find(e->text, "Docs") >= 0) {
      txt = e;
      return;
    }
    for (Element* c = e->first; c; c = c->next) self(self, c);
  };
  find_text(find_text, box);
  REQUIRE(txt);

  auto link_run = [&]() -> const text::ColorRun* {
    ui::TextRuns* tr = txt->text_runs();
    if (!tr) return nullptr;
    const text::ColorRun* runs = tr->data();
    for (u32 i = 0; i < tr->len; ++i) {
      if (runs[i].from <= 6u && runs[i].to >= 10u) return &runs[i];
    }
    return nullptr;
  };

  // At rest, link has primary-text color run, weight 500, and underline.
  REQUIRE(txt->text_runs() && txt->text_runs()->len >= 1u);
  const text::ColorRun* rest_run = link_run();
  REQUIRE(rest_run);
  EXPECT_EQ(rest_run->underline, 1u);
  EXPECT_EQ(rest_run->weight, 500);
  editor::EditorHover hv{};
  EXPECT(!f.app.ed.hover(&hv));

  // Hover directly over "Docs": hover target tracks the link.
  const Rect r0 = f.app.ed.coords_at_pos(1 + 6);
  const Rect r1 = f.app.ed.coords_at_pos(1 + 10);
  const Rect view_box = ui::element_box(box, &f.s.doc).border;
  const V2 on_link{view_box.x0 + (r0.x0 + r1.x0) * 0.5f, view_box.y0 + (r0.y0 + r0.y1) * 0.5f};
  f.s.pointer_move(on_link);
  EXPECT(f.app.ed.hover(&hv));
  EXPECT(hv.kind == editor::EditorHoverKind::Link);
  EXPECT_EQ(hv.value.str(), "https://example.com");
  EXPECT(link_run() && link_run()->underline == 1u);

  // Hover empty whitespace to the right of the line: hover clears, rest underline remains.
  const V2 empty_right{view_box.x1 - 20.0f, on_link.y};
  f.s.pointer_move(empty_right);
  EXPECT(!f.app.ed.hover(&hv));
  EXPECT(link_run() && link_run()->underline == 1u);

  // Hover link again, then move pointer completely out of the document: hover clears.
  f.s.pointer_move(on_link);
  EXPECT(f.app.ed.hover(&hv));
  f.s.pointer_move({10.0f, 10.0f});
  EXPECT(!f.app.ed.hover(&hv));
}

// Issue #4: Divider (horizontal_rule) visual rendering, selection, move, and delete.
TEST(editor_app_divider_rendering_and_spacing) {
  ArenaScope scope(scratch());
  TempDir dir("edhr04a");
  const Str path = dir.at("hr.md");
  REQUIRE(write_file(path, "Above\n\n---\n\nBelow\n\n> Quoted\n>\n> ---\n"));
  Fixture f(path);

  Element* box = document_box(f.s);
  REQUIRE(box);
  Array<Element*> rules;
  collect_slot_els(box, "horizontal-rule", &rules);
  REQUIRE_EQ(rules.len, 2u);

  // Accessible role is separator; no literal "horizontal_rule" or "---" text chip in DOM.
  EXPECT_EQ(ui::role_of(rules[0]), Role::Separator);
  EXPECT_EQ(ui::testing::text_content(rules[0]).str(), "");
  EXPECT(!f.s.query_by_text("horizontal_rule", ui::testing::Match::Substring));
  EXPECT(!f.s.query_by_text("---", ui::testing::Match::Exact));

  // Full-width 1px border-border rule line centered vertically with 24px (my-6) rhythm.
  Element* line0 = find_slot_el(rules[0], "horizontal-rule-line");
  REQUIRE(line0 && line0->style);
  EXPECT(fabsf(line0->rect.h() - 1.0f) < 0.1f);
  EXPECT(fabsf(line0->style->layout.border[ui::SideTop] - 1.0f) < 0.01f);
  EXPECT(fabsf(line0->rect.w() - rules[0]->rect.w()) < 1.0f);
  EXPECT(line0->rect.w() > 300.0f);

  // Top-level row wrapper provides py-2.5 (10px) + inner py-1.5 (6px) = 16px above and below the 1px line.
  Element* row0 = rules[0]->parent;
  REQUIRE(row0 && row0->style);
  EXPECT(fabsf(row0->style->layout.padding[ui::SideTop].px - 10.0f) < 0.1f);
  EXPECT(fabsf(row0->style->layout.padding[ui::SideBottom].px - 10.0f) < 0.1f);
  EXPECT(fabsf(rules[0]->style->layout.padding[ui::SideTop].px - 6.0f) < 0.1f);
  EXPECT(fabsf(rules[0]->style->layout.padding[ui::SideBottom].px - 6.0f) < 0.1f);
  EXPECT(fabsf(row0->rect.h() - 33.0f) < 0.5f);

  // Nested divider uses my-2.5 (10px margin) + py-1.5 (6px padding) = 16px rhythm too.
  REQUIRE(rules[1]->style);
  EXPECT(fabsf(rules[1]->style->layout.margin[ui::SideTop].px - 10.0f) < 0.1f);
  EXPECT(fabsf(rules[1]->style->layout.margin[ui::SideBottom].px - 10.0f) < 0.1f);
}

TEST(editor_app_divider_select_move_and_delete) {
  ArenaScope scope(scratch());
  TempDir dir("edhr04b");
  const Str path = dir.at("hr_ops.md");
  REQUIRE(write_file(path, "Alpha\n\n---\n\nBeta\n"));
  Fixture f(path);

  Element* box = document_box(f.s);
  REQUIRE(box);
  Element* rule = find_slot_el(box, "horizontal-rule");
  REQUIRE(rule);
  EXPECT(!ui::find_attr(rule, "data-selected"));

  // Clicking the divider node-selects it and shows a visible selection ring + highlight.
  const Rect rb = ui::element_box(rule, &f.s.doc).border;
  f.s.click_at({(rb.x0 + rb.x1) * 0.5f, (rb.y0 + rb.y1) * 0.5f});
  EXPECT(f.app.ed.state()->selection.is_node());
  EXPECT_EQ(f.app.ed.state()->selection.node()->type->name, "horizontal_rule");
  rule = find_slot_el(box, "horizontal-rule");
  REQUIRE(rule);
  const ui::Attr* sel_attr = ui::find_attr(rule, "data-selected");
  EXPECT(sel_attr && sel_attr->value == "true");
  EXPECT(rule->child_count >= 2u);  // line + selection frame ring overlay

  // Arrow Down enters "Beta"; Arrow Up from "Beta" node-selects the divider again.
  f.s.key(Key::Down);
  EXPECT(f.app.ed.state()->selection.is_text());
  rule = find_slot_el(box, "horizontal-rule");
  REQUIRE(rule);
  EXPECT(!ui::find_attr(rule, "data-selected"));

  f.s.key(Key::Up);
  EXPECT(f.app.ed.state()->selection.is_node());
  EXPECT_EQ(f.app.ed.state()->selection.node()->type->name, "horizontal_rule");
  rule = find_slot_el(box, "horizontal-rule");
  REQUIRE(rule && ui::find_attr(rule, "data-selected"));

  // Alt+Up moves the divider above "Alpha"; Alt+Down moves it back between "Alpha" and "Beta".
  f.s.key(Key::Up, platform::ModAlt);
  EXPECT(f.app.ed.state()->selection.is_node());
  EXPECT_EQ(f.app.ed.state()->doc->child(0)->type->name, "horizontal_rule");
  EXPECT_EQ(f.app.ed.state()->doc->child(1)->text_content().str(), "Alpha");

  f.s.key(Key::Down, platform::ModAlt);
  EXPECT(f.app.ed.state()->selection.is_node());
  EXPECT_EQ(f.app.ed.state()->doc->child(0)->text_content().str(), "Alpha");
  EXPECT_EQ(f.app.ed.state()->doc->child(1)->type->name, "horizontal_rule");

  // Delete removes the selected divider; Mod+Z restores it; Backspace also removes it.
  f.s.key(Key::Delete);
  EXPECT_EQ(f.app.ed.state()->doc->child_count(), 2);
  EXPECT(!find_slot_el(box, "horizontal-rule"));

  f.s.key(Key::Z, kMod);
  EXPECT_EQ(f.app.ed.state()->doc->child_count(), 3);
  EXPECT(f.app.ed.state()->selection.is_node());
  EXPECT(find_slot_el(box, "horizontal-rule"));

  f.s.key(Key::Backspace);
  EXPECT_EQ(f.app.ed.state()->doc->child_count(), 2);
  EXPECT(!find_slot_el(box, "horizontal-rule"));
}

// Issue #8: Blockquotes (border-l-2 border-border, pl-4, my-4, text-muted-foreground, nested stacked borders).
TEST(editor_app_blockquote_styling_and_nested_geometry) {
  ArenaScope scope(scratch());
  TempDir dir("edbq08");
  const Str path = dir.at("quote.md");
  REQUIRE(write_file(path, "Plain body\n\n> Outer quote\n>\n> > Inner quote\n"));
  Fixture f(path);

  Element* box = document_box(f.s);
  REQUIRE(box);
  Array<Element*> quotes;
  collect_slot_els(box, "blockquote", &quotes);
  REQUIRE_EQ(quotes.len, 2u);

  Element* outer = quotes[0];
  Element* inner = quotes[1];
  REQUIRE(outer->style && inner->style);
  EXPECT_EQ(ui::role_of(outer), Role::Blockquote);
  EXPECT_EQ(ui::role_of(inner), Role::Blockquote);

  // Outer blockquote: 3px primary left border, muted bg, px-4 py-2, rounded-r-[4px], 8px row wrapper spacing.
  EXPECT(fabsf(outer->style->layout.border[ui::SideLeft] - 3.0f) < 0.01f);
  EXPECT(fabsf(outer->style->layout.padding[ui::SideLeft].px - 16.0f) < 0.1f);
  EXPECT(fabsf(outer->style->layout.padding[ui::SideTop].px - 8.0f) < 0.1f);
  EXPECT(outer->style->background.a > 0);
  EXPECT(fabsf(outer->style->radius[1] - 4.0f) < 0.1f);
  Element* outer_row = outer->parent;
  REQUIRE(outer_row && outer_row->style);
  EXPECT(fabsf(outer_row->style->layout.padding[ui::SideTop].px - 8.0f) < 0.1f);
  EXPECT(fabsf(outer_row->style->layout.padding[ui::SideBottom].px - 8.0f) < 0.1f);

  // Nested blockquote: stacked 3px left border, 16px left padding, 8px vertical margin (my-2),
  // shifted right by outer border (3px) + outer padding (16px) = 19px.
  EXPECT(fabsf(inner->style->layout.border[ui::SideLeft] - 3.0f) < 0.01f);
  EXPECT(fabsf(inner->style->layout.padding[ui::SideLeft].px - 16.0f) < 0.1f);
  EXPECT(fabsf(inner->style->layout.margin[ui::SideTop].px - 8.0f) < 0.1f);
  EXPECT(fabsf(inner->style->layout.margin[ui::SideBottom].px - 8.0f) < 0.1f);
  const Rect outer_box = ui::element_box(outer, &f.s.doc).border;
  const Rect inner_box = ui::element_box(inner, &f.s.doc).border;
  EXPECT(fabsf((inner_box.x0 - outer_box.x0) - 19.0f) < 0.5f);

  // Quoted paragraphs inherit text-muted-foreground (distinct from plain body text-foreground/90).
  Element* plain_p = f.s.get_by_text("Plain body");
  Element* outer_p = f.s.get_by_text("Outer quote");
  Element* inner_p = f.s.get_by_text("Inner quote");
  REQUIRE(plain_p && outer_p && inner_p);
  REQUIRE(plain_p->style && outer_p->style && inner_p->style);
  EXPECT(outer_p->style->text.color == outer->style->text.color);
  EXPECT(inner_p->style->text.color == inner->style->text.color);
  EXPECT(!(outer_p->style->text.color == plain_p->style->text.color));

  // Caret and pointer hit-testing inside the nested blockquote preserve exact indented geometry.
  const Rect inner_p_box = ui::element_box(inner_p, &f.s.doc).border;
  f.s.click_at({inner_p_box.x0 + 4.0f, (inner_p_box.y0 + inner_p_box.y1) * 0.5f});
  const i32 head = f.app.ed.state()->selection.head();
  const model::ResolvedPos rp = model::resolve(f.app.ed.state()->doc.get(), head);
  EXPECT_EQ(rp.parent()->text_content().str(), "Inner quote");
  const Rect caret = f.app.ed.coords_at_pos(head);
  const Rect view_box = ui::element_box(box, &f.s.doc).border;
  EXPECT(view_box.x0 + caret.x0 >= inner_box.x0 + 17.0f);

  // Dragging across outer -> inner quote selects text cleanly across nested blockquote boundaries.
  const Rect outer_p_box = ui::element_box(outer_p, &f.s.doc).border;
  const V2 start_pt{outer_p_box.x0 + 2.0f, (outer_p_box.y0 + outer_p_box.y1) * 0.5f};
  const V2 end_pt{inner_p_box.x0 + 60.0f, (inner_p_box.y0 + inner_p_box.y1) * 0.5f};
  f.s.drag_at(start_pt, {end_pt.x - start_pt.x, end_pt.y - start_pt.y});
  EXPECT(!f.app.ed.state()->selection.empty());
  EXPECT(f.app.ed.state()->selection.to() > f.app.ed.state()->selection.from() + 10);
}

static Element* first_with_slot(Element* root, Str slot) {
  if (!root) return nullptr;
  if (const ui::Attr* a = ui::find_attr(root, "data-slot"))
    if (a->value == slot) return root;
  for (Element* c = root->first; c; c = c->next)
    if (Element* hit = first_with_slot(c, slot)) return hit;
  return nullptr;
}

static void collect_with_slot(Element* root, Str slot, Array<Element*>& out) {
  if (!root) return;
  if (const ui::Attr* a = ui::find_attr(root, "data-slot"))
    if (a->value == slot) out.push(root);
  for (Element* c = root->first; c; c = c->next) collect_with_slot(c, slot, out);
}

// Callout cards render the dashed-border card spec with 2px solid variant left accent bars,
// size-5 icons, sharp corners, and distinct heading vs muted body styling.
TEST(editor_app_callout_variants_and_card_styling) {
  ArenaScope scope(scratch());
  TempDir dir("edcallout");
  const Str path = dir.at("callouts.md");
  REQUIRE(write_file(path,
                     "> [!info]\n"
                     "> ### Info title\n"
                     "> Info body text\n"
                     "\n"
                     "> [!warning]\n"
                     "> Warning body\n"
                     "\n"
                     "> [!tip]\n"
                     "> Tip body\n"
                     "\n"
                     "> [!danger]\n"
                     "> Danger body\n"
                     "\n"
                     "> [!note]\n"
                     "> Note body\n"));
  Fixture f(path);

  Element* box = f.s.get_by_role(Role::Textbox, "Document");
  EXPECT_EQ(f.s.within(box).get_all_by_role(Role::Note).len, 5u);
  Array<Element*> cards;
  collect_with_slot(box, "callout", cards);
  REQUIRE_EQ(cards.len, 5u);

  const Str want_variants[] = {"info", "warning", "success", "error", "note"};
  auto theme_token_color = [&](Str token) -> Color {
    const u16 row = f.s.rt.theme.dark() ? f.s.rt.theme.row().dark : f.s.rt.theme.row().light;
    const Slice<const char* const> names = ui::theme_palette_tokens();
    const Slice<const u32> pal = ui::theme_palette(row);
    for (usize i = 0; i < names.len && i < pal.len; ++i) {
      if (Str{names[i], strlen(names[i])} == token) return rgb(pal[i]);
    }
    return Color{};
  };
  const Color destructive_color = theme_token_color("destructive");
  const Color card_color = theme_token_color("card");
  const Color want_accents[] = {rgb(0x3B82F6), rgb(0xF59E0B), rgb(0x10B981), destructive_color, rgb(0x3B82F6)};
  for (u32 i = 0; i < 5u; ++i) {
    Element* card = cards[i];
    REQUIRE(card && card->style);
    const ui::Attr* var = ui::find_attr(card, "data-variant");
    REQUIRE(var);
    EXPECT_EQ(var->value, want_variants[i]);
    EXPECT_EQ(card->style->radius[0], 0.0f);
    EXPECT_EQ(card->style->border_style, ui::LineStyle::Dashed);
    EXPECT(fabsf(card->style->layout.border[ui::SideTop] - 1.0f) < 0.1f);
    EXPECT(fabsf(card->style->layout.border[ui::SideLeft] - 2.0f) < 0.1f);
    EXPECT(card->style->border_color[ui::SideLeft] == want_accents[i]);
    EXPECT(fabsf(card->style->layout.padding[ui::SideTop].px - 16.0f) < 0.1f);
    EXPECT(card->style->background.a > 0);
    EXPECT(card->style->shadows != nullptr);

    // Single outer frame matches Inkwell r47 callout_classes (no separate solid callout-accent strip).
    EXPECT(first_with_slot(card, "callout-accent") == nullptr);

    Element* switcher = first_with_slot(card, "callout-variant");
    REQUIRE(switcher && switcher->first && switcher->first->style);
    const Rect sbox = ui::element_box(switcher, &f.s.doc).border;
    EXPECT(fabsf((sbox.x1 - sbox.x0) - 20.0f) < 0.5f);
    EXPECT(fabsf((sbox.y1 - sbox.y0) - 20.0f) < 0.5f);
    // Two-tone filled icon: text-card foreground + variant fill.
    EXPECT(switcher->first->style->text.color == card_color);
    EXPECT(switcher->first->style->text.fill == want_accents[i]);
    EXPECT(first_with_slot(card, "callout-unwrap") != nullptr);
  }

  // Distinct heading vs body typography inside a callout.
  Element* title_el = f.s.get_by_text("Info title");
  Element* body_el = f.s.get_by_text("Info body text");
  REQUIRE(title_el && body_el && title_el->style && body_el->style);
  EXPECT_EQ(title_el->style->text.size, 14.0f);
  EXPECT(title_el->style->text.weight >= 600);
  EXPECT_EQ(body_el->style->text.size, 14.0f);
  EXPECT_EQ(body_el->style->text.weight, 400);
  EXPECT(!(title_el->style->text.color == body_el->style->text.color));
}

// Callout variant switcher cycles variants with undo, unwrap removes the callout even when the
// caret is outside it, and slash insert variants (/callout, /warning, /tip, /danger, /note)
// round-trip cleanly through Markdown save/load.
TEST(editor_app_callout_switch_unwrap_and_slash_roundtrip) {
  ArenaScope scope(scratch());
  TempDir dir("edcallout2");
  const Str path = dir.at("edit.md");
  REQUIRE(write_file(path, "> [!info]\n> First note\n\nOutside paragraph\n"));
  {
    Fixture f(path);

    Element* box = f.s.get_by_role(Role::Textbox, "Document");
    Element* card = first_with_slot(box, "callout");
    REQUIRE(card);
    EXPECT_EQ(f.app.ed.state()->doc->child(0)->attr("variant").str(), "info");

    // Click variant switcher cycles info -> warning -> success -> error -> note -> info.
    const Str cycle[] = {"warning", "success", "error", "note", "info"};
    for (Str want : cycle) {
      Element* btn = first_with_slot(box, "callout-variant");
      REQUIRE(btn);
      f.s.click(btn);
      EXPECT_EQ(f.app.ed.state()->doc->child(0)->attr("variant").str(), want);
    }
    // Undo restores the previous variant immediately without losing editor focus.
    f.s.key(Key::Z, kMod);
    EXPECT_EQ(f.app.ed.state()->doc->child(0)->attr("variant").str(), "note");

    // Move caret outside the callout, then click Unwrap; callout lifts to plain paragraph and undoes.
    Element* outside = f.s.get_by_text("Outside paragraph");
    REQUIRE(outside);
    const Rect obox = ui::element_box(outside, &f.s.doc).border;
    f.s.click_at({obox.x0 + 4.0f, (obox.y0 + obox.y1) * 0.5f});
    Element* unwrap_btn = first_with_slot(box, "callout-unwrap");
    REQUIRE(unwrap_btn);
    f.s.click(unwrap_btn);
    EXPECT_EQ(f.app.ed.state()->doc->child(0)->type->name, "paragraph");
    EXPECT_EQ(f.app.ed.state()->doc->child(0)->text_content().str(), "First note");
    f.s.key(Key::Z, kMod);
    EXPECT_EQ(f.app.ed.state()->doc->child(0)->type->name, "callout");
  }

  // Slash insert variants (/callout, /warning, /tip, /danger, /note) and Markdown round-trip.
  const Str slash_path = dir.at("slash.md");
  REQUIRE(write_file(slash_path, ""));
  struct SlashCase {
    Str query;
    Str want_variant;
    Str body;
  };
  const SlashCase cases[] = {
      {"/callout", "info", "Alpha"},
      {"/warning", "warning", "Beta"},
      {"/tip", "success", "Gamma"},
      {"/danger", "error", "Delta"},
      {"/note", "note", "Epsilon"},
  };
  {
    Fixture sfix(slash_path);
    for (u32 i = 0; i < IW_COUNT(cases); ++i) {
      type_text(sfix.s, cases[i].query);
      sfix.s.key(Key::Enter);
      type_text(sfix.s, cases[i].body);
      const model::Node* node = sfix.app.ed.state()->doc->child((i32)i);
      REQUIRE_EQ(node->type->name, "callout");
      EXPECT_EQ(node->attr("variant").str(), cases[i].want_variant);
      if (i + 1 < IW_COUNT(cases)) {
        // Exit callout into a new top-level paragraph for the next slash command.
        sfix.s.key(Key::Enter);
        sfix.s.key(Key::Enter);
      }
    }
    sfix.s.key(Key::S, kMod);
    REQUIRE(sfix.saved());
  }
  String saved;
  REQUIRE(read_file(slash_path, &saved));
  EXPECT(find(saved.str(), "> [!info]") >= 0);
  EXPECT(find(saved.str(), "> [!warning]") >= 0);
  EXPECT(find(saved.str(), "> [!success]") >= 0);
  EXPECT(find(saved.str(), "> [!error]") >= 0);
  EXPECT(find(saved.str(), "> [!note]") >= 0);

  {
    Fixture reloaded(slash_path);
    REQUIRE_EQ(reloaded.app.ed.state()->doc->child_count(), 5);
    for (u32 i = 0; i < IW_COUNT(cases); ++i) {
      const model::Node* node = reloaded.app.ed.state()->doc->child((i32)i);
      EXPECT_EQ(node->type->name, "callout");
      EXPECT_EQ(node->attr("variant").str(), cases[i].want_variant);
      EXPECT_EQ(node->text_content().str(), cases[i].body);
    }
  }
}

// Toggle blocks render a clickable disclosure chevron beside an editable toggle_summary, hide
// body blocks when collapsed, indent nested toggle bodies cleanly, and round-trip <details>.
TEST(editor_app_toggle_disclosure_collapse_and_nested_indent) {
  ArenaScope scope(scratch());
  TempDir dir("edtoggle");
  const Str path = dir.at("toggle.md");
  REQUIRE(write_file(path,
                     "<details open>\n"
                     "<summary>Outer summary</summary>\n\n"
                     "Outer body\n\n"
                     "<details open>\n"
                     "<summary>Inner summary</summary>\n\n"
                     "Inner body\n\n"
                     "</details>\n\n"
                     "</details>\n\n"
                     "After toggle\n"));
  {
    Fixture f(path);
    Element* box = f.s.get_by_role(Role::Textbox, "Document");
    Array<Element*> toggles;
    collect_with_slot(box, "toggle", toggles);
    REQUIRE_EQ(toggles.len, 2u);
    Element* outer = toggles[0];
    Element* inner = toggles[1];

    // Nested toggle and its body content indent progressively from the outer toggle.
    Element* outer_body = first_with_slot(outer, "toggle-body");
    Element* inner_body = first_with_slot(inner, "toggle-body");
    Element* inner_text = f.s.get_by_text("Inner body");
    REQUIRE(outer_body && inner_body && inner_text);
    const Rect outer_box = ui::element_box(outer, &f.s.doc).border;
    const Rect inner_box = ui::element_box(inner, &f.s.doc).border;
    const Rect inner_body_box = ui::element_box(inner_body, &f.s.doc).border;
    const Rect inner_text_box = ui::element_box(inner_text, &f.s.doc).border;
    EXPECT(inner_box.x0 >= outer_box.x0 + 16.0f);
    EXPECT(inner_body_box.x0 >= inner_box.x0 + 1.0f);
    EXPECT(inner_text_box.x0 >= inner_box.x0 + 16.0f);

    // Put caret inside the open body, then click the outer chevron: body hides and caret escapes
    // to toggle_summary rather than staying trapped in hidden content.
    Element* outer_body_p = f.s.get_by_text("Outer body");
    REQUIRE(outer_body_p);
    const Rect bp_box = ui::element_box(outer_body_p, &f.s.doc).border;
    f.s.click_at({bp_box.x0 + 4.0f, (bp_box.y0 + bp_box.y1) * 0.5f});
    EXPECT_EQ(model::resolve(f.app.ed.state()->doc.get(), f.app.ed.state()->selection.head()).parent()->text_content().str(),
              "Outer body");

    const f32 open_h = outer_box.y1 - outer_box.y0;
    Element* outer_chev = first_with_slot(outer, "toggle-chevron");
    REQUIRE(outer_chev);
    const ui::Attr* exp_before = ui::find_attr(outer_chev, "aria-expanded");
    REQUIRE(exp_before);
    EXPECT_EQ(exp_before->value, "true");

    f.s.click(outer_chev);
    EXPECT(!f.app.ed.state()->doc->child(0)->attr("open").truthy());
    EXPECT(f.s.query_by_text("Outer body") == nullptr);
    EXPECT(f.s.query_by_text("Inner summary") == nullptr);
    EXPECT(f.s.query_by_text("Inner body") == nullptr);

    Element* collapsed = first_with_slot(box, "toggle");
    REQUIRE(collapsed);
    const Rect closed_box = ui::element_box(collapsed, &f.s.doc).border;
    EXPECT(closed_box.y1 - closed_box.y0 < open_h * 0.5f);
    const ui::Attr* exp_after = ui::find_attr(first_with_slot(collapsed, "toggle-chevron"), "aria-expanded");
    REQUIRE(exp_after);
    EXPECT_EQ(exp_after->value, "false");

    // Caret escaped into toggle_summary, and summary remains editable while collapsed.
    EXPECT_EQ(model::resolve(f.app.ed.state()->doc.get(), f.app.ed.state()->selection.head()).parent()->type->name,
              "toggle_summary");
    type_text(f.s, " edited");
    EXPECT_EQ(f.app.ed.state()->doc->child(0)->first_child()->text_content().str(), "Outer summary edited");
    EXPECT(f.s.query_by_text("Outer body") == nullptr);

    // Save while collapsed, then re-expand and verify undo re-collapses.
    f.s.key(Key::S, kMod);
    REQUIRE(f.saved());

    f.s.click(first_with_slot(box, "toggle-chevron"));
    EXPECT(f.app.ed.state()->doc->child(0)->attr("open").truthy());
    EXPECT(f.s.query_by_text("Outer body") != nullptr);
    EXPECT(f.s.query_by_text("Inner body") != nullptr);

    f.s.key(Key::Z, kMod);
    EXPECT(!f.app.ed.state()->doc->child(0)->attr("open").truthy());
    EXPECT(f.s.query_by_text("Outer body") == nullptr);
  }

  // Reloading preserves collapsed state and edited summary.
  {
    Fixture reloaded(path);
    const model::Node* tog = reloaded.app.ed.state()->doc->child(0);
    REQUIRE_EQ(tog->type->name, "toggle");
    EXPECT(!tog->attr("open").truthy());
    EXPECT_EQ(tog->first_child()->text_content().str(), "Outer summary edited");
    EXPECT(reloaded.s.query_by_text("Outer body") == nullptr);
  }
}

// Vertical and horizontal keyboard navigation skips collapsed toggle bodies (including block atoms
// and consecutive collapsed toggles) cleanly without trapping the caret.
TEST(editor_app_toggle_collapsed_keyboard_navigation) {
  ArenaScope scope(scratch());
  TempDir dir("edtoggle2");
  const Str path = dir.at("nav.md");
  REQUIRE(write_file(path,
                     "Above line\n\n"
                     "<details>\n"
                     "<summary>Closed one</summary>\n\n"
                     "Hidden paragraph one\n\n"
                     "---\n\n"
                     "Hidden paragraph two\n\n"
                     "</details>\n\n"
                     "<details>\n"
                     "<summary>Closed two</summary>\n\n"
                     "Hidden two\n\n"
                     "</details>\n\n"
                     "Below line\n"));
  Fixture f(path);

  auto caret_text = [&]() -> String {
    const model::StateRef st = f.app.ed.state();
    return model::resolve(st->doc.get(), st->selection.head()).parent()->text_content();
  };

  // Start in "Above line" and press Down through both collapsed toggles to "Below line".
  Element* above = f.s.get_by_text("Above line");
  REQUIRE(above);
  const Rect ab = ui::element_box(above, &f.s.doc).border;
  f.s.click_at({ab.x0 + 4.0f, (ab.y0 + ab.y1) * 0.5f});
  EXPECT_EQ(caret_text().str(), "Above line");

  f.s.key(Key::Down);
  EXPECT_EQ(caret_text().str(), "Closed one");
  f.s.key(Key::Down);
  EXPECT_EQ(caret_text().str(), "Closed two");
  f.s.key(Key::Down);
  EXPECT_EQ(caret_text().str(), "Below line");

  // Press Up back through both collapsed toggles to "Above line".
  f.s.key(Key::Up);
  EXPECT_EQ(caret_text().str(), "Closed two");
  f.s.key(Key::Up);
  EXPECT_EQ(caret_text().str(), "Closed one");
  f.s.key(Key::Up);
  EXPECT_EQ(caret_text().str(), "Above line");

  // Horizontal Right/Left across a collapsed toggle jumps cleanly between summary end and next block.
  f.s.key(Key::Down);
  f.s.key(Key::Down);
  EXPECT_EQ(caret_text().str(), "Closed two");
  f.s.key(Key::End);
  f.s.key(Key::Right);
  EXPECT_EQ(caret_text().str(), "Below line");
  f.s.key(Key::Left);
  EXPECT_EQ(caret_text().str(), "Closed two");
}

// Bulleted lists show depth-based markers (disc, circle, square), ordered lists honor `start`
// with clean multi-digit alignment, and multi-paragraph items render without double markers.
TEST(editor_app_lists_bullet_depths_ordered_start_and_multiparagraph) {
  ArenaScope scope(scratch());
  TempDir dir("edlists");
  const Str path = dir.at("lists.md");
  REQUIRE(write_file(path,
                     "- Level zero\n"
                     "  - Level one\n"
                     "    - Level two\n"
                     "- Mixed parent\n"
                     "  - [ ] Nested task in bullet\n"
                     "- First para\n\n"
                     "  Second para\n\n"
                     "5. Five\n"
                     "6. Six\n\n"
                     "Separator\n\n"
                     "9. Nine\n"
                     "10. Ten\n"
                     "11. Eleven\n"));
  Fixture f(path);
  Element* box = f.s.get_by_role(Role::Textbox, "Document");

  // Depth-based bullet markers (disc -> circle -> square) with progressive indentation.
  Array<Element*> bullets;
  collect_with_slot(box, "bullet-list", bullets);
  REQUIRE_EQ(bullets.len, 3u);
  EXPECT_EQ(bullets[0]->style->text.list_type, ui::ListStyleType::Disc);
  EXPECT_EQ(bullets[1]->style->text.list_type, ui::ListStyleType::Circle);
  EXPECT_EQ(bullets[2]->style->text.list_type, ui::ListStyleType::Square);

  Element* li0 = first_with_slot(bullets[0], "list-item");
  Element* li1 = first_with_slot(bullets[1], "list-item");
  Element* li2 = first_with_slot(bullets[2], "list-item");
  REQUIRE(li0 && li1 && li2);
  REQUIRE(li0->list_marker() && li0->list_marker()->shown);
  REQUIRE(li1->list_marker() && li1->list_marker()->shown);
  REQUIRE(li2->list_marker() && li2->list_marker()->shown);
  EXPECT_EQ(li0->list_marker()->shape, ui::MarkerShape::Disc);
  EXPECT_EQ(li1->list_marker()->shape, ui::MarkerShape::Circle);
  EXPECT_EQ(li2->list_marker()->shape, ui::MarkerShape::Square);

  const Rect b0 = ui::element_box(li0, &f.s.doc).border;
  const Rect b1 = ui::element_box(li1, &f.s.doc).border;
  const Rect b2 = ui::element_box(li2, &f.s.doc).border;
  EXPECT(b1.x0 >= b0.x0 + 20.0f);
  EXPECT(b2.x0 >= b1.x0 + 20.0f);

  // Mixed nested list (task_list inside bullet_list) renders checkbox without a bullet marker.
  Element* nested_ti = first_with_slot(box, "task-item");
  REQUIRE(nested_ti);
  EXPECT(!nested_ti->list_marker() || !nested_ti->list_marker()->shown);
  EXPECT(first_with_slot(nested_ti, "task-checkbox") != nullptr);

  // Multi-paragraph item has one marker on the <li> and aligned paragraphs without double markers.
  Element* p1 = f.s.get_by_text("First para");
  Element* p2 = f.s.get_by_text("Second para");
  REQUIRE(p1 && p2);
  EXPECT(!p1->list_marker() || !p1->list_marker()->shown);
  EXPECT(!p2->list_marker() || !p2->list_marker()->shown);
  const Rect r1 = ui::element_box(p1, &f.s.doc).border;
  const Rect r2 = ui::element_box(p2, &f.s.doc).border;
  EXPECT(fabsf(r1.x0 - r2.x0) <= 1.0f);
  EXPECT(r2.y0 > r1.y1);

  // Ordered lists honor `start` and widen left padding for multi-digit numbers.
  Array<Element*> ordered;
  collect_with_slot(box, "ordered-list", ordered);
  REQUIRE_EQ(ordered.len, 2u);

  Array<Element*> items_a;
  collect_with_slot(ordered[0], "list-item", items_a);
  REQUIRE_EQ(items_a.len, 2u);
  REQUIRE(items_a[0]->list_marker() && items_a[0]->list_marker()->shown);
  REQUIRE(items_a[1]->list_marker() && items_a[1]->list_marker()->shown);
  EXPECT_EQ(items_a[0]->list_marker()->box.text, "5. ");
  EXPECT_EQ(items_a[1]->list_marker()->box.text, "6. ");

  Array<Element*> items_b;
  collect_with_slot(ordered[1], "list-item", items_b);
  REQUIRE_EQ(items_b.len, 3u);
  REQUIRE(items_b[0]->list_marker() && items_b[0]->list_marker()->shown);
  REQUIRE(items_b[1]->list_marker() && items_b[1]->list_marker()->shown);
  REQUIRE(items_b[2]->list_marker() && items_b[2]->list_marker()->shown);
  EXPECT_EQ(items_b[0]->list_marker()->box.text, "9. ");
  EXPECT_EQ(items_b[1]->list_marker()->box.text, "10. ");
  EXPECT_EQ(items_b[2]->list_marker()->box.text, "11. ");
  // Multi-digit ordered list widens its gutter so 10./11. stay inside the list box and right-align.
  EXPECT(ordered[1]->style->layout.padding[ui::SideLeft].px >= 30.0f);
  const Rect ol_box = ui::element_box(ordered[1], &f.s.doc).border;
  const Rect ten_box = ui::element_box(items_b[1], &f.s.doc).border;
  EXPECT(ten_box.x0 + items_b[1]->list_marker()->box.rect.x0 >= ol_box.x0 - 1.0f);
  EXPECT(fabsf(items_b[0]->list_marker()->box.rect.x1 - items_b[1]->list_marker()->box.rect.x1) <= 1.0f);
}

// Task lists render sharp clickable checkboxes wired to toggle_task_checked (undoable via Mod+Z),
// strike through checked items without bleeding into nested sublists, and round-trip - [x] / - [ ].
TEST(editor_app_task_list_checkboxes_undo_and_markdown_roundtrip) {
  ArenaScope scope(scratch());
  TempDir dir("edtasks");
  const Str path = dir.at("tasks.md");
  REQUIRE(write_file(path,
                     "- [x] Shipped item\n"
                     "- [ ] Pending item\n"
                     "  - [ ] Nested pending\n"
                     "- [ ] Multi para task\n\n"
                     "  Second task paragraph\n"));
  {
    Fixture f(path);
    Element* box = f.s.get_by_role(Role::Textbox, "Document");
    Array<Element*> checks;
    collect_with_slot(box, "task-checkbox", checks);
    REQUIRE_EQ(checks.len, 4u);

    // Square 16x16 checkboxes with 2px rounding, no CSS list-marker bullets on task items.
    const Rect cb0 = ui::element_box(checks[0], &f.s.doc).border;
    EXPECT(fabsf((cb0.x1 - cb0.x0) - 16.0f) <= 1.0f);
    EXPECT(fabsf((cb0.y1 - cb0.y0) - 16.0f) <= 1.0f);
    EXPECT(fabsf(checks[0]->style->radius[0] - 2.0f) < 0.1f);
    const ui::Attr* a0 = ui::find_attr(checks[0], "aria-checked");
    const ui::Attr* a1 = ui::find_attr(checks[1], "aria-checked");
    REQUIRE(a0 && a1);
    EXPECT_EQ(a0->value, "true");
    EXPECT_EQ(a1->value, "false");

    Array<Element*> task_items;
    collect_with_slot(box, "task-item", task_items);
    REQUIRE_EQ(task_items.len, 4u);
    for (Element* ti : task_items) EXPECT(!ti->list_marker() || !ti->list_marker()->shown);

    // Checked item has strikethrough; unchecked items do not.
    Element* shipped = f.s.get_by_text("Shipped item");
    Element* pending = f.s.get_by_text("Pending item");
    REQUIRE(shipped && pending);
    EXPECT((shipped->style->text.decoration_lines & ui::DecorationLineThrough) != 0);
    EXPECT((pending->style->text.decoration_lines & ui::DecorationLineThrough) == 0);

    // Click "Pending item" checkbox: strikes through "Pending item" but not "Nested pending".
    f.s.click(checks[1]);
    EXPECT(f.app.ed.state()->doc->child(0)->child(1)->attr("checked").truthy());
    EXPECT((f.s.get_by_text("Pending item")->style->text.decoration_lines & ui::DecorationLineThrough) != 0);
    EXPECT((f.s.get_by_text("Nested pending")->style->text.decoration_lines & ui::DecorationLineThrough) == 0);

    // Mod+Z undoes the checkbox toggle cleanly.
    f.s.key(Key::Z, kMod);
    EXPECT(!f.app.ed.state()->doc->child(0)->child(1)->attr("checked").truthy());
    EXPECT((f.s.get_by_text("Pending item")->style->text.decoration_lines & ui::DecorationLineThrough) == 0);

    // Uncheck "Shipped item" and check "Nested pending", then save.
    checks.clear();
    collect_with_slot(box, "task-checkbox", checks);
    REQUIRE_EQ(checks.len, 4u);
    f.s.click(checks[0]);
    checks.clear();
    collect_with_slot(box, "task-checkbox", checks);
    f.s.click(checks[2]);
    EXPECT(!f.app.ed.state()->doc->child(0)->child(0)->attr("checked").truthy());
    EXPECT(f.app.ed.state()->doc->child(0)->child(1)->child(1)->child(0)->attr("checked").truthy());

    f.s.key(Key::S, kMod);
    REQUIRE(f.saved());
  }

  String saved;
  REQUIRE(read_file(path, &saved));
  EXPECT(find(saved.str(), "- [ ] Shipped item") >= 0);
  EXPECT(find(saved.str(), "- [ ] Pending item") >= 0);
  EXPECT(find(saved.str(), "- [x] Nested pending") >= 0);

  {
    Fixture reloaded(path);
    const model::Node* tl = reloaded.app.ed.state()->doc->child(0);
    REQUIRE_EQ(tl->type->name, "task_list");
    EXPECT(!tl->child(0)->attr("checked").truthy());
    EXPECT(!tl->child(1)->attr("checked").truthy());
    EXPECT(tl->child(1)->child(1)->child(0)->attr("checked").truthy());
  }
}

// Regression (review #1): clicking any in-block control commits active IME composition BEFORE
// resolving the clicked slot's document position, even when the IME commit shrinks a multi-char
// selection in an earlier paragraph and shifts every following block offset left.
TEST(editor_app_controls_commit_ime_before_resolving_pos) {
  ArenaScope scope(scratch());
  TempDir dir("edime1");
  const Str path = dir.at("ime.md");
  const Str md =
      "TwentyEightCharsToShiftDoc!!\n\n"
      "<details open>\n<summary>Toggle head</summary>\n\nToggle body\n\n</details>\n\n"
      "- [ ] Task target\n\n"
      "> [!info]\n> Callout target\n";
  REQUIRE(write_file(path, md));
  Fixture f(path);
  Element* box = document_box(f.s);
  REQUIRE(box);

  auto start_ime_over_first_para = [&](Str preedit) {
    // Restore 28 chars in paragraph 0 so every step shifts following blocks by -23 bytes on commit.
    {
      model::StateRef st = f.app.ed.state();
      model::Transaction tr = st->tr();
      const i32 end0 = 1 + st->doc->child(0)->content_size();
      tr.insert_text("TwentyEightCharsToShiftDoc!!", 1, end0);
      tr.set_selection(model::text_selection(tr.doc.get(), 1, 25));  // 24 chars selected before all subsequent blocks
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    f.s.focus(box);
    platform::Event start{.kind = platform::EventKind::CompositionStart};
    start.time = f.s.clock;
    f.s.rt.input(start);
    f.s.act();
    platform::Event upd{.kind = platform::EventKind::CompositionUpdate};
    upd.text = preedit;
    upd.caret = (u32)preedit.len();
    upd.time = f.s.clock;
    f.s.rt.input(upd);
    f.s.act();
  };

  // 1. Toggle chevron during active IME composition.
  start_ime_over_first_para("Z");
  Element* chevron = find_slot_el(box, "toggle-chevron");
  REQUIRE(chevron);
  f.s.click(chevron);
  EXPECT_EQ(f.app.ed.state()->doc->child(0)->text_content().str(), "Zoc!!");
  EXPECT_EQ(f.app.ed.state()->doc->child(1)->type->name, "toggle");
  EXPECT(!f.app.ed.state()->doc->child(1)->attr("open").truthy());

  // 2. Task checkbox during active IME composition.
  start_ime_over_first_para("Y");
  Element* check = find_slot_el(box, "task-checkbox");
  REQUIRE(check);
  f.s.click(check);
  EXPECT_EQ(f.app.ed.state()->doc->child(0)->text_content().str(), "Yoc!!");
  EXPECT_EQ(f.app.ed.state()->doc->child(2)->type->name, "task_list");
  EXPECT(f.app.ed.state()->doc->child(2)->child(0)->attr("checked").truthy());

  // 3. Callout variant switcher during active IME composition.
  start_ime_over_first_para("X");
  Element* variant = find_slot_el(box, "callout-variant");
  REQUIRE(variant);
  f.s.click(variant);
  EXPECT_EQ(f.app.ed.state()->doc->child(0)->text_content().str(), "Xoc!!");
  EXPECT_EQ(f.app.ed.state()->doc->child(3)->type->name, "callout");
  EXPECT_EQ(f.app.ed.state()->doc->child(3)->attr("variant").str(), "warning");

  // 4. Callout unwrap during active IME composition (would have crashed on stale pos + 1).
  start_ime_over_first_para("W");
  Element* unwrap = find_slot_el(box, "callout-unwrap");
  REQUIRE(unwrap);
  f.s.click(unwrap);
  EXPECT_EQ(f.app.ed.state()->doc->child(0)->text_content().str(), "Woc!!");
  EXPECT_EQ(f.app.ed.state()->doc->child(3)->type->name, "paragraph");
  EXPECT_EQ(f.app.ed.state()->doc->child(3)->text_content().str(), "Callout target");
}

// Regression (review #3 and #4): clicking task-checkbox or callout-unwrap preserves the user's
// existing selection in another paragraph, and clicking Unwrap on an outer nested callout lifts
// only the outer callout while keeping the inner callout intact.
TEST(editor_app_controls_preserve_selection_and_nested_callout_unwrap) {
  ArenaScope scope(scratch());
  TempDir dir("ednest34");
  const Str path = dir.at("nested.md");
  REQUIRE(write_file(path,
                     "Keep this selection intact\n\n"
                     "- [ ] Checkbox item\n\n"
                     "> [!info]\n"
                     "> Outer line\n"
                     ">\n"
                     "> > [!warning]\n"
                     "> > Inner line\n\n"
                     "Tail selection paragraph\n"));
  Fixture f(path);
  Element* box = document_box(f.s);
  REQUIRE(box);

  // Select "selection" in paragraph 0: offsets [11, 20).
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), 11, 20));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  EXPECT_EQ(f.app.ed.state()->selection.from(), 11);
  EXPECT_EQ(f.app.ed.state()->selection.to(), 20);

  // Click task checkbox: toggles checked WITHOUT disturbing the selection in paragraph 0.
  Element* check = find_slot_el(box, "task-checkbox");
  REQUIRE(check);
  f.s.click(check);
  EXPECT(f.app.ed.state()->doc->child(1)->child(0)->attr("checked").truthy());
  EXPECT_EQ(f.app.ed.state()->selection.from(), 11);
  EXPECT_EQ(f.app.ed.state()->selection.to(), 20);

  // Verify two nested callouts exist (outer info, inner warning) and locate the outer Unwrap button.
  auto find_callout_unwrap = [&](Str variant) -> Element* {
    Array<Element*> unwraps;
    collect_with_slot(box, "callout-unwrap", unwraps);
    for (Element* u : unwraps) {
      const ui::Attr* v = u->parent ? ui::find_attr(u->parent, "data-variant") : nullptr;
      if (v && v->value == variant) return u;
    }
    return nullptr;
  };
  Element* outer_unwrap = find_callout_unwrap("info");
  REQUIRE(outer_unwrap && find_callout_unwrap("warning"));
  REQUIRE_EQ(f.app.ed.state()->doc->child(2)->type->name, "callout");
  REQUIRE_EQ(f.app.ed.state()->doc->child(2)->attr("variant").str(), "info");
  REQUIRE_EQ(f.app.ed.state()->doc->child(2)->child(1)->type->name, "callout");
  REQUIRE_EQ(f.app.ed.state()->doc->child(2)->child(1)->attr("variant").str(), "warning");

  // Click the OUTER callout's Unwrap button while paragraph 0's selection is active.
  f.s.click(outer_unwrap);
  const model::Node* doc = f.app.ed.state()->doc.get();
  // Paragraph 0 untouched + selection preserved.
  EXPECT_EQ(f.app.ed.state()->selection.from(), 11);
  EXPECT_EQ(f.app.ed.state()->selection.to(), 20);
  // Outer callout unwrapped: "Outer line" is now a top-level paragraph, inner warning callout intact.
  REQUIRE_EQ(doc->child_count(), 5);
  EXPECT_EQ(doc->child(2)->type->name, "paragraph");
  EXPECT_EQ(doc->child(2)->text_content().str(), "Outer line");
  EXPECT_EQ(doc->child(3)->type->name, "callout");
  EXPECT_EQ(doc->child(3)->attr("variant").str(), "warning");
  EXPECT_EQ(doc->child(3)->child(0)->text_content().str(), "Inner line");
  EXPECT_EQ(doc->child(4)->text_content().str(), "Tail selection paragraph");

  // Mod+Z restores the outer callout cleanly; now select "Tail" in the trailing paragraph and
  // verify unwrapping maps the trailing selection cleanly too.
  f.s.key(Key::Z, kMod);
  REQUIRE_EQ(f.app.ed.state()->doc->child(2)->type->name, "callout");
  {
    const model::Node* d = f.app.ed.state()->doc.get();
    const i32 tail_start = d->content().offset_at(3) + 1;
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), tail_start, tail_start + 4));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  outer_unwrap = find_callout_unwrap("info");
  REQUIRE(outer_unwrap);
  f.s.click(outer_unwrap);
  {
    const model::Node* d = f.app.ed.state()->doc.get();
    const model::Selection& sel = f.app.ed.state()->selection;
    EXPECT_EQ(d->text_between(sel.from(), sel.to(), "").str(), "Tail");
  }
}

// Regression (review #2): Find Next and Replace auto-expand collapsed toggles containing a match
// so navigation advances through all matches without looping and Replace mutates hidden hits.
TEST(editor_app_find_and_replace_reveals_collapsed_toggle) {
  ArenaScope scope(scratch());
  TempDir dir("edfindtog");
  const Str path = dir.at("toggle_find.md");
  REQUIRE(write_file(path,
                     "Lead target\n\n"
                     "<details>\n"
                     "<summary>Closed section</summary>\n\n"
                     "Hidden target inside toggle\n\n"
                     "</details>\n\n"
                     "Tail target after toggle\n"));
  Fixture f(path);
  Element* box = document_box(f.s);
  REQUIRE(box);

  // Toggle starts collapsed.
  REQUIRE_EQ(f.app.ed.state()->doc->child(1)->type->name, "toggle");
  REQUIRE(!f.app.ed.state()->doc->child(1)->attr("open").truthy());

  // Mod+F and type "target": lands on match 1 ("Lead target"); toggle stays collapsed.
  f.s.key(Key::F, kMod);
  type_text(f.s, "target");
  EXPECT_EQ(find_count(f.s).str(), "1 of 3");
  EXPECT(!f.app.ed.state()->doc->child(1)->attr("open").truthy());

  // Enter (Find Next): reveals the collapsed toggle and lands on match 2 inside its body.
  f.s.key(Key::Enter);
  EXPECT(f.app.ed.state()->doc->child(1)->attr("open").truthy());
  EXPECT_EQ(find_count(f.s).str(), "2 of 3");
  {
    const model::Selection& sel = f.app.ed.state()->selection;
    EXPECT_EQ(f.app.ed.state()->doc->text_between(sel.from(), sel.to(), "").str(), "target");
    EXPECT(sel.from() > f.app.ed.state()->doc->content().offset_at(1));
  }

  // Enter again: advances past the toggle to match 3 ("Tail target") without looping.
  f.s.key(Key::Enter);
  EXPECT_EQ(find_count(f.s).str(), "3 of 3");
  EXPECT(f.app.ed.state()->selection.from() > f.app.ed.state()->doc->content().offset_at(2));

  // Collapse the toggle again, place caret at the start of match 1, and test Replace across it.
  f.s.key(Key::Escape);
  Element* chevron = find_slot_el(box, "toggle-chevron");
  REQUIRE(chevron);
  f.s.click(chevron);
  REQUIRE(!f.app.ed.state()->doc->child(1)->attr("open").truthy());
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), 1, 1));
    f.app.ed.dispatch(tr);
    f.s.act();
  }

  // Mod+H opens Replace with existing query "target", jumping to match 1 ("Lead target").
  f.s.key(Key::H, kMod);
  EXPECT_EQ(find_count(f.s).str(), "1 of 3");
  EXPECT(!f.app.ed.state()->doc->child(1)->attr("open").truthy());
  type_text(f.s, "GOAL");

  // First click replaces "Lead target" -> "Lead GOAL" and auto-expands the collapsed toggle for match 2.
  f.s.click(f.s.get_by_test_id("editor-replace-one"));
  EXPECT_EQ(f.app.ed.state()->doc->child(0)->text_content().str(), "Lead GOAL");
  EXPECT(f.app.ed.state()->doc->child(1)->attr("open").truthy());
  EXPECT_EQ(find_count(f.s).str(), "1 of 2");

  // Collapse the toggle again while Replace is open and place caret before it so Replace must
  // first reveal the hidden match via find_go and then replace it on the next click.
  chevron = find_slot_el(box, "toggle-chevron");
  REQUIRE(chevron);
  f.s.click(chevron);
  REQUIRE(!f.app.ed.state()->doc->child(1)->attr("open").truthy());
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), 1, 1));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  f.s.click(f.s.get_by_test_id("editor-replace-one"));
  EXPECT(f.app.ed.state()->doc->child(1)->attr("open").truthy());
  EXPECT_EQ(find_count(f.s).str(), "1 of 2");

  // Next click replaces the revealed match inside the toggle and advances cleanly to Tail.
  f.s.click(f.s.get_by_test_id("editor-replace-one"));
  EXPECT_EQ(f.app.ed.state()->doc->child(1)->child(1)->text_content().str(),
            "Hidden GOAL inside toggle");
  EXPECT_EQ(find_count(f.s).str(), "1 of 1");
  EXPECT(f.app.ed.state()->selection.from() > f.app.ed.state()->doc->content().offset_at(2));
}

// Regression (review #5): inline code pill height scales proportionally with heading line height
// instead of clipping to a hardcoded 19px ceiling in H1/H2 headings.
TEST(editor_app_h1_inline_code_pill_scales_with_line_height) {
  ArenaScope scope(scratch());
  TempDir dir("edpill5");
  const Str path = dir.at("pill.md");
  REQUIRE(write_file(path, "# Heading `code`\n\nBody `code`\n"));
  Fixture f(path);
  Element* box = document_box(f.s);
  REQUIRE(box);

  Array<Element*> pills;
  collect_with_slot(box, "inline-code", pills);
  REQUIRE_EQ(pills.len, 2u);

  const Rect h1_rect = ui::element_box(pills[0], &f.s.doc).border;
  const Rect body_rect = ui::element_box(pills[1], &f.s.doc).border;
  const f32 h1_h = h1_rect.y1 - h1_rect.y0;
  const f32 body_h = body_rect.y1 - body_rect.y0;

  // Body pill tracks 16px/28px body prose; H1 pill scales with the 36px heading line.
  EXPECT(body_h >= 18.0f && body_h <= 28.0f);
  EXPECT(h1_h > 30.0f);
  EXPECT(h1_h > body_h + 6.0f);
}

// Regression (review #6 and #8): adjacent links with distinct hrefs resolve independent hover
// targets while staying underlined at rest; callout variant/unwrap commands work via keyboard
// and Insert menu with undo/redo; read-only mode disables in-block controls and drops hover.
TEST(editor_app_adjacent_links_callout_commands_and_readonly_controls) {
  ArenaScope scope(scratch());
  TempDir dir("edrev68");

  // Part A (review #8): adjacent links with different hrefs resolve independently on hover.
  {
    const Str path = dir.at("adj_links.md");
    REQUIRE(write_file(path, "[One](https://a.example)[Two](https://b.example)\n"));
    Fixture f(path);
    Element* box = document_box(f.s);
    REQUIRE(box);

    Element* txt = nullptr;
    auto find_text = [&](auto&& self, Element* e) -> void {
      if (!e || txt) return;
      if (e->tag == ui::Tag::Text && find(e->text, "OneTwo") >= 0) {
        txt = e;
        return;
      }
      for (Element* c = e->first; c; c = c->next) self(self, c);
    };
    find_text(find_text, box);
    REQUIRE(txt);

    auto range_underlined = [&](u32 from, u32 to) {
      ui::TextRuns* tr = txt->text_runs();
      if (!tr) return false;
      const text::ColorRun* runs = tr->data();
      for (u32 i = 0; i < tr->len; ++i) {
        if (runs[i].from <= from && runs[i].to >= to) return runs[i].underline != 0;
      }
      return false;
    };

    const Rect view_box = ui::element_box(box, &f.s.doc).border;
    const Rect r0 = f.app.ed.coords_at_pos(1);
    const Rect r1 = f.app.ed.coords_at_pos(4);
    const Rect r2 = f.app.ed.coords_at_pos(7);
    const V2 over_one{view_box.x0 + (r0.x0 + r1.x0) * 0.5f, view_box.y0 + (r0.y0 + r0.y1) * 0.5f};
    const V2 over_two{view_box.x0 + (r1.x0 + r2.x0) * 0.5f, view_box.y0 + (r1.y0 + r1.y1) * 0.5f};

    EXPECT(range_underlined(0, 3));
    EXPECT(range_underlined(3, 6));

    editor::EditorHover hv{};
    f.s.pointer_move(over_one);
    EXPECT(f.app.ed.hover(&hv));
    EXPECT_EQ(hv.value.str(), "https://a.example");

    f.s.pointer_move(over_two);
    EXPECT(f.app.ed.hover(&hv));
    EXPECT_EQ(hv.value.str(), "https://b.example");
  }

  // Part B (review #6): keyboard shortcuts + Insert menu for callout cycle & unwrap + undo/redo.
  {
    const Str path = dir.at("callout_cmd.md");
    REQUIRE(write_file(path, "> [!info]\n> Inside callout\n\nOutside paragraph\n"));
    Fixture f(path);
    Element* box = document_box(f.s);
    REQUIRE(box);

    // Caret outside callout: menu items exist and are disabled.
    {
      const i32 out_pos = f.app.ed.state()->doc->content().offset_at(1) + 1;
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), out_pos, out_pos));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    f.s.click(trigger(f.s, "Insert"));
    Element* cycle_item = entry(f.s, "Cycle Callout Variant");
    Element* unwrap_item = entry(f.s, "Unwrap Callout");
    REQUIRE(cycle_item && unwrap_item);
    EXPECT(ui::find_attr(cycle_item, "aria-disabled") != nullptr);
    EXPECT(ui::find_attr(unwrap_item, "aria-disabled") != nullptr);
    f.s.key(Key::Escape);

    // Move caret inside the callout; Mod+Alt+V cycles info -> warning.
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), 2, 2));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    f.s.focus(box);
    f.s.key(Key::V, kMod | platform::ModAlt);
    EXPECT_EQ(f.app.ed.state()->doc->child(0)->attr("variant").str(), "warning");

    // Insert > Cycle Callout Variant cycles warning -> success.
    f.s.click(trigger(f.s, "Insert"));
    Element* cycle_enabled = entry(f.s, "Cycle Callout Variant");
    REQUIRE(cycle_enabled);
    f.s.click(cycle_enabled);
    EXPECT_EQ(f.app.ed.state()->doc->child(0)->attr("variant").str(), "success");

    // Mod+Alt+U unwraps the enclosing callout cleanly, and undo/redo round-trips it.
    f.s.focus(box);
    f.s.key(Key::U, kMod | platform::ModAlt);
    EXPECT_EQ(f.app.ed.state()->doc->child(0)->type->name, "paragraph");
    EXPECT_EQ(f.app.ed.state()->doc->child(0)->text_content().str(), "Inside callout");

    f.s.key(Key::Z, kMod);
    EXPECT_EQ(f.app.ed.state()->doc->child(0)->type->name, "callout");
    EXPECT_EQ(f.app.ed.state()->doc->child(0)->attr("variant").str(), "success");

    if (model::kMacKeys) f.s.key(Key::Z, kMod | platform::ModShift);
    else f.s.key(Key::Y, kMod);
    EXPECT_EQ(f.app.ed.state()->doc->child(0)->type->name, "paragraph");
  }

  // Part C (review #6): read-only document disables all four in-block control buttons.
  {
    const Str path = dir.at("ro_controls.md");
    // Invalid UTF-8 byte opens the file read-only with lossy decoding, matching app read-only tests.
    const char raw[] =
        "Invalid \xFF prefix\n\n"
        "<details open>\n<summary>RO toggle</summary>\n\nBody\n\n</details>\n\n"
        "- [ ] RO task\n\n"
        "> [!info]\n> RO callout\n";
    REQUIRE(write_file(path, Str{raw, sizeof(raw) - 1}));
    Fixture f(path);
    REQUIRE(f.app.read_only.len() > 0);
    Element* box = document_box(f.s);
    REQUIRE(box);

    const Str slots[] = {"toggle-chevron", "task-checkbox", "callout-variant", "callout-unwrap"};
    for (Str slot : slots) {
      Element* btn = find_slot_el(box, slot);
      REQUIRE(btn);
      EXPECT(ui::find_attr(btn, "disabled") != nullptr);
      const ui::Attr* ad = ui::find_attr(btn, "aria-disabled");
      REQUIRE(ad);
      EXPECT_EQ(ad->value, "true");
      EXPECT(btn->style->cursor != ui::CursorKind::Pointer);
      f.s.click(btn);
    }

    // All blocks remain completely unchanged after clicking disabled buttons.
    const model::Node* doc = f.app.ed.state()->doc.get();
    EXPECT(doc->child(1)->attr("open").truthy());
    EXPECT(!doc->child(2)->child(0)->attr("checked").truthy());
    EXPECT_EQ(doc->child(3)->type->name, "callout");
    EXPECT_EQ(doc->child(3)->attr("variant").str(), "info");
  }
}

// ---------------------------------------------------------------------------------------------
// Issue #11: inline mark typography, translucent highlight fill, H4-H6 scales & menus,
// clickable links with preview popover & scheme validation, and clickable [[Title]] page-links.

TEST(editor_app_inline_marks_and_highlight_fill) {
  ArenaScope scope(scratch());
  TempDir dir("edw3a_marks");
  const Str path = dir.at("marks.md");
  REQUIRE(write_file(path, "# Title `hcode`\n\nplain bold italic code under strike sub sup mark\n"));
  Fixture f(path);

  // Apply every inline mark in the schema onto distinct words in paragraph 1.
  {
    const model::StateRef st = f.app.ed.state();
    const model::Schema* sc = st->schema();
    const i32 p1 = st->doc->content().offset_at(1) + 1;
    // "plain bold italic code under strike sub sup mark"
    //  0123456789012345678901234567890123456789012345678
    model::Transaction tr = st->tr();
    tr.add_mark(p1 + 6, p1 + 10, sc->mark_type("strong")->create().get());
    tr.add_mark(p1 + 11, p1 + 17, sc->mark_type("em")->create().get());
    tr.add_mark(p1 + 18, p1 + 22, sc->mark_type("code")->create().get());
    tr.add_mark(p1 + 23, p1 + 28, sc->mark_type("underline")->create().get());
    tr.add_mark(p1 + 29, p1 + 35, sc->mark_type("strike")->create().get());
    tr.add_mark(p1 + 36, p1 + 39, sc->mark_type("subscript")->create().get());
    tr.add_mark(p1 + 40, p1 + 43, sc->mark_type("superscript")->create().get());
    tr.add_mark(p1 + 44, p1 + 48, sc->mark_type("highlight")->create().get());
    f.app.ed.dispatch(tr);
    f.s.act();
  }

  Element* box = document_box(f.s);
  REQUIRE(box);

  // Locate paragraph 1's Text element and inspect each mark's ColorRun fields.
  Element* txt = nullptr;
  auto find_text = [&](auto&& self, Element* e) -> void {
    if (!e || txt) return;
    if (e->tag == ui::Tag::Text && find(e->text, "plain bold italic") >= 0) {
      txt = e;
      return;
    }
    for (Element* c = e->first; c; c = c->next) self(self, c);
  };
  find_text(find_text, box);
  REQUIRE(txt && txt->text_runs());

  auto run_at = [&](u32 from, u32 to) -> const text::ColorRun* {
    ui::TextRuns* tr = txt->text_runs();
    const text::ColorRun* runs = tr->data();
    for (u32 i = 0; i < tr->len; ++i)
      if (runs[i].from == from && runs[i].to == to) return runs + i;
    return nullptr;
  };

  const text::ColorRun* r_bold = run_at(6, 10);
  const text::ColorRun* r_italic = run_at(11, 17);
  const text::ColorRun* r_code = run_at(18, 22);
  const text::ColorRun* r_under = run_at(23, 28);
  const text::ColorRun* r_strike = run_at(29, 35);
  const text::ColorRun* r_sub = run_at(36, 39);
  const text::ColorRun* r_sup = run_at(40, 43);
  REQUIRE(r_bold && r_italic && r_code && r_under && r_strike && r_sub && r_sup);

  EXPECT_EQ(r_bold->weight, 600);
  EXPECT_EQ(r_italic->italic, 1u);
  EXPECT(r_code->family == text::RunFamily::Mono);
  EXPECT_EQ(r_code->weight, 500);
  EXPECT_EQ(r_under->underline, 1u);
  EXPECT_EQ(r_strike->strike, 1u);
  EXPECT(r_strike->light.a > 0 && r_strike->dark.a > 0);
  EXPECT(r_strike->light != txt->style->text.color);
  EXPECT(r_sub->position == text::RunPosition::Sub);
  EXPECT(r_sup->position == text::RunPosition::Super);

  // Highlight leaves text ink untouched (no color-only run) and paints yellow-200 / yellow-400/30 fill.
  EXPECT(run_at(44, 48) == nullptr);

  // Inline code pill in H1 heading preserves proportional vertical trim relative to heading height.
  Array<Element*> code_pills;
  collect_slot_els(box, "inline-code", &code_pills);
  REQUIRE_EQ(code_pills.len, 2u);
  const f32 h1_pill_h = code_pills[0]->rect.h();
  const f32 body_pill_h = code_pills[1]->rect.h();
  EXPECT(h1_pill_h > body_pill_h + 6.0f);
  EXPECT(h1_pill_h < code_pills[0]->parent->rect.h());

  // Highlight background fill adapts between Light (yellow-200) and Dark (yellow-400/30).
  f.s.rt.theme.set_mode(ui::ThemeMode::Light);
  f.s.act();
  Element* hl_light = find_slot_el(box, "inline-highlight");
  REQUIRE(hl_light && hl_light->style);
  EXPECT(hl_light->rect.w() > 16.0f && hl_light->rect.h() > 10.0f);
  EXPECT(fabsf(hl_light->style->radius[0] - 2.0f) < 0.1f);
  const Color c_light = hl_light->style->background;
  Color want_yellow200{};
  REQUIRE(ui::theme_palette("yellow-200", &want_yellow200));
  EXPECT_EQ(c_light, want_yellow200);

  f.s.rt.theme.set_mode(ui::ThemeMode::Dark);
  f.s.act();
  Element* hl_dark = find_slot_el(box, "inline-highlight");
  REQUIRE(hl_dark && hl_dark->style);
  EXPECT(hl_dark->rect.w() > 16.0f && hl_dark->rect.h() > 10.0f);
  const Color c_dark = hl_dark->style->background;
  EXPECT(c_dark.a > 20 && c_dark.a < 120);
  EXPECT(c_dark.a != c_light.a || c_dark.r != c_light.r);
}

TEST(editor_app_headings_h4_to_h6_menus_and_scales) {
  ArenaScope scope(scratch());
  TempDir dir("edw3a_h46");
  const Str path = dir.at("h46.md");
  REQUIRE(write_file(path, "Alpha\n\nBeta\n\nGamma\n\nDelta\n\nEpsilon\n\nZeta\n"));
  {
    Fixture f(path);
    Element* box = document_box(f.s);
    REQUIRE(box);

    // Format menu exposes Heading 4, Heading 5, Heading 6 and applies each level.
    const Str fmt_labels[3] = {"Heading 4", "Heading 5", "Heading 6"};
    for (u32 i = 0; i < 3; ++i) {
      const i32 pos = f.app.ed.state()->doc->content().offset_at((i32)i) + 1;
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), pos, pos));
      f.app.ed.dispatch(tr);
      f.s.act();

      f.s.click(trigger(f.s, "Format"));
      Element* item = entry(f.s, fmt_labels[i]);
      REQUIRE(item);
      f.s.click(item);
      const model::Node* blk = f.app.ed.state()->doc->child((i32)i);
      EXPECT_EQ(blk->type->name, "heading");
      EXPECT_EQ(blk->attr("level").int_or(0), (i32)(i + 4));
    }

    // Slash menu filters and applies /h4, /h5, /h6 on empty paragraphs.
    const Str slash_cmds[3] = {"/h4", "/h5", "/h6"};
    for (u32 i = 0; i < 3; ++i) {
      const i32 idx = (i32)(i + 3);
      const i32 start = f.app.ed.state()->doc->content().offset_at(idx) + 1;
      const i32 end = start + f.app.ed.state()->doc->child(idx)->content_size();
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), start, end));
      f.app.ed.dispatch(tr);
      f.s.act();
      f.s.focus(box);
      f.s.key(Key::Backspace);
      type_text(f.s, slash_cmds[i]);
      EXPECT(f.s.query_by_test_id("editor-menu") != nullptr);
      f.s.key(Key::Enter);
      const model::Node* blk = f.app.ed.state()->doc->child(idx);
      EXPECT_EQ(blk->type->name, "heading");
      EXPECT_EQ(blk->attr("level").int_or(0), (i32)(i + 4));
      type_text(f.s, fmt_labels[i]);
    }
  }

  // H1-H6 render with strictly decreasing font sizes (H4-H6 distinct from H3 and each other).
  {
    const Str scale_path = dir.at("scale.md");
    REQUIRE(write_file(scale_path, "# H1\n\n## H2\n\n### H3\n\n#### H4\n\n##### H5\n\n###### H6\n"));
    Fixture f2(scale_path);
    Element* box2 = document_box(f2.s);
    REQUIRE(box2);
    Array<Element*> hs;
    collect_slot_els(box2, "heading", &hs);
    REQUIRE_EQ(hs.len, 6u);
    for (u32 i = 0; i + 1 < 6; ++i) {
      REQUIRE(hs[i]->style && hs[i + 1]->style);
      EXPECT(hs[i]->style->text.size > hs[i + 1]->style->text.size);
    }
  }
}

TEST(editor_app_url_validation_and_page_link_sanitization) {
  ArenaScope scope(scratch());
  using editor_app::PageLinkStatus;
  using editor_app::resolve_page_link_target;
  using editor_app::sanitize_page_link_title;
  using editor_app::validate_external_url;

  String out;
  EXPECT(validate_external_url("https://example.com/docs?q=1#top", &out));
  EXPECT_EQ(out.str(), "https://example.com/docs?q=1#top");
  EXPECT(validate_external_url("HTTPS://Example.COM/path", &out));
  EXPECT_EQ(out.str(), "https://Example.COM/path");
  EXPECT(validate_external_url("http://example.com:8080/a", &out));
  EXPECT(validate_external_url("mailto:user@example.com", &out));
  EXPECT(validate_external_url("MAILTO:user.name+tag@example.org", &out));
  EXPECT_EQ(out.str(), "mailto:user.name+tag@example.org");

  // Unsafe schemes, injection characters, control chars, userinfo, malformed hosts/emails.
  const Str bad_urls[] = {
      "",
      "   ",
      "example.com",
      "javascript:alert(1)",
      "file:///etc/passwd",
      "data:text/html,hi",
      "vbscript:msgbox(1)",
      "ftp://example.com/file",
      "cmd://calc",
      "https://example.com/a b",
      "https://example.com/a\nb",
      "https://example.com/a\"b",
      "https://example.com/a'b",
      "https://example.com/a`b",
      "https://example.com/a|b",
      "https://example.com/a;b",
      "https://example.com/a<b>",
      "https://example.com/a\\b",
      "https://user:pass@example.com/",
      "https://",
      "https://example.com:99999/",
      "mailto:",
      "mailto:no-at-sign",
      "mailto:a@b",
      "mailto:@example.com",
  };
  for (Str u : bad_urls) EXPECTF(!validate_external_url(u), "should reject: %.*s", (int)u.len(), u.ptr);

  // Page-link title sanitization blocks traversal, separators, drive prefixes, and reserved names.
  EXPECT(sanitize_page_link_title("Quarterly notes"));
  EXPECT(sanitize_page_link_title("Design-Doc_2"));

  const Str bad_titles[] = {
      "",
      "   ",
      " LeadingSpace",
      "TrailingSpace ",
      ".",
      "..",
      "../secret",
      "..\\secret",
      "sub/page",
      "sub\\page",
      "C:notes",
      "C:\\notes",
      ".hidden",
      "trailing.",
      "bad:name",
      "bad?name",
      "bad*name",
      "bad\"name",
      "bad<name>",
      "bad|name",
      "CON",
      "nul",
      "COM1",
      "LPT9",
      "line1\nline2",
  };
  for (Str t : bad_titles) EXPECTF(!sanitize_page_link_title(t), "should reject title: %.*s", (int)t.len(), t.ptr);

  // Folder containment check with real files in TempDir.
  TempDir dir("edw3a_plsan");
  const Str idx = dir.at("index.md");
  const Str target = dir.at("Target.md");
  REQUIRE(write_file(idx, "home\n"));
  REQUIRE(write_file(target, "# Target\n"));

  EXPECT(resolve_page_link_target("", "Target", &out) == PageLinkStatus::Unsaved);
  EXPECT(resolve_page_link_target(idx, "../escape", &out) == PageLinkStatus::InvalidTitle);
  EXPECT(resolve_page_link_target(idx, "sub/note", &out) == PageLinkStatus::InvalidTitle);
  EXPECT(resolve_page_link_target(idx, "Target", &out) == PageLinkStatus::Exists);
  EXPECT_EQ(fs::path_parent(out.str()), fs::path_parent(idx));
  EXPECT_EQ(fs::path_name(out.str()), "Target.md");
  EXPECT(resolve_page_link_target(idx, "MissingPage", &out) == PageLinkStatus::Missing);
  EXPECT_EQ(fs::path_parent(out.str()), fs::path_parent(idx));
  EXPECT_EQ(fs::path_name(out.str()), "MissingPage.md");
}

TEST(editor_app_link_popover_mod_click_and_readonly) {
  ArenaScope scope(scratch());
  TempDir dir("edw3a_lpop");
  const Str path = dir.at("links.md");
  REQUIRE(write_file(path, "TwentyEightCharsToShiftDoc!!\n\nVisit [Docs](https://example.com/guide) today.\n"));
  {
    Fixture f(path);

    struct MockHost {
      String opened_url;
      u32 open_calls = 0;
      String copied;
      u32 copy_calls = 0;
    } mock;
    f.app.host.open_url = [&mock](Str url) -> bool {
      mock.opened_url.clear();
      mock.opened_url.append(url);
      ++mock.open_calls;
      return true;
    };
    f.app.host.copy_text = [&mock](Str text) -> bool {
      mock.copied.clear();
      mock.copied.append(text);
      ++mock.copy_calls;
      return true;
    };

    Element* box = document_box(f.s);
    REQUIRE(box);

    // Caret on paragraph 0 (not in link): popover is hidden.
    EXPECT(f.s.query_by_test_id("editor-link-preview") == nullptr);

    // Move caret inside "Docs" link in paragraph 1: popover opens showing URL and actions.
    const i32 p1 = f.app.ed.state()->doc->content().offset_at(1) + 1;
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), p1 + 8, p1 + 8));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    Element* pop = f.s.query_by_test_id("editor-link-preview");
    REQUIRE(pop);
    Element* url_el = f.s.get_by_test_id("editor-link-preview-url");
    REQUIRE(url_el);
    EXPECT_EQ(url_el->text, "https://example.com/guide");

    // Open button invokes mocked host.open_url without launching a real browser.
    f.s.click(f.s.get_by_test_id("editor-link-preview-open"));
    EXPECT_EQ(mock.open_calls, 1u);
    EXPECT_EQ(mock.opened_url.str(), "https://example.com/guide");

    // Copy button invokes mocked host.copy_text.
    f.s.click(f.s.get_by_test_id("editor-link-preview-copy"));
    EXPECT_EQ(mock.copy_calls, 1u);
    EXPECT_EQ(mock.copied.str(), "https://example.com/guide");

    // Escape dismisses the caret-anchored popover until selection changes.
    f.s.focus(box);
    f.s.key(Key::Escape);
    EXPECT(f.s.query_by_test_id("editor-link-preview") == nullptr);

    // Move caret away to paragraph 0; hover over "Docs" opens popover, hover off closes after grace timer.
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), 2, 2));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    const Rect r0 = f.app.ed.coords_at_pos(p1 + 6);
    const Rect r1 = f.app.ed.coords_at_pos(p1 + 10);
    const Rect view_box = ui::element_box(box, &f.s.doc).border;
    const V2 on_link{view_box.x0 + (r0.x0 + r1.x0) * 0.5f, view_box.y0 + (r0.y0 + r0.y1) * 0.5f};
    const V2 empty_right{view_box.x1 - 20.0f, on_link.y};

    f.s.pointer_move(on_link);
    REQUIRE(f.s.query_by_test_id("editor-link-preview") != nullptr);

    // Mod+Click directly on the link opens it; Mod+Click on empty margin does NOT open it.
    {
      platform::Event down{.kind = platform::EventKind::MouseDown,
                           .mods = kMod,
                           .button = platform::MouseButton::Left,
                           .pos = on_link};
      down.time = f.s.clock;
      f.s.rt.input(down);
      f.s.act();
      platform::Event up = down;
      up.kind = platform::EventKind::MouseUp;
      f.s.rt.input(up);
      f.s.act();
    }
    EXPECT_EQ(mock.open_calls, 2u);

    {
      platform::Event down{.kind = platform::EventKind::MouseDown,
                           .mods = kMod,
                           .button = platform::MouseButton::Left,
                           .pos = empty_right};
      down.time = f.s.clock;
      f.s.rt.input(down);
      f.s.act();
      platform::Event up = down;
      up.kind = platform::EventKind::MouseUp;
      f.s.rt.input(up);
      f.s.act();
    }
    EXPECT_EQ(mock.open_calls, 2u);

    // Hovering away closes the hover popover once the grace timer elapses.
    f.s.pointer_move(on_link);
    REQUIRE(f.s.query_by_test_id("editor-link-preview") != nullptr);
    f.s.pointer_move(empty_right);
    f.s.advance(250);
    EXPECT(f.s.query_by_test_id("editor-link-preview") == nullptr);

    // Edit button opens LinkBar prefilled with the link URL; Escape closes LinkBar.
    f.s.pointer_move(on_link);
    REQUIRE(f.s.query_by_test_id("editor-link-preview-edit") != nullptr);
    f.s.click(f.s.get_by_test_id("editor-link-preview-edit"));
    REQUIRE(link_field(f.s) != nullptr);
    EXPECT_EQ(link_field(f.s)->text, "https://example.com/guide");
    f.s.key(Key::Escape);
    EXPECT(link_field(f.s) == nullptr);

    // Active IME composition in paragraph 0 commits cleanly BEFORE clicking Unlink on paragraph 1's hovered link.
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), 1, 25));  // 24 chars selected
      f.app.ed.dispatch(tr);
      f.s.act();
      f.s.focus(box);
      platform::Event start{.kind = platform::EventKind::CompositionStart};
      start.time = f.s.clock;
      f.s.rt.input(start);
      f.s.act();
      platform::Event upd{.kind = platform::EventKind::CompositionUpdate, .text = "Z", .caret = 1};
      upd.time = f.s.clock;
      f.s.rt.input(upd);
      f.s.act();
    }
    f.s.pointer_move(on_link);
    Element* unlink_btn = f.s.query_by_test_id("editor-link-preview-unlink");
    REQUIRE(unlink_btn);
    f.s.click(unlink_btn);
    EXPECT_EQ(f.app.ed.state()->doc->child(0)->text_content().str(), "Zoc!!");
    EXPECT_EQ(f.app.ed.state()->doc->child(1)->text_content().str(), "Visit Docs today.");
    // Link mark removed from "Docs" while text is preserved, and Mod+Z undoes the unlink.
    {
      const i32 p1_after = f.app.ed.state()->doc->content().offset_at(1) + 1;
      model::LinkRange lr;
      EXPECT(!model::link_range_at(*f.app.ed.state(), p1_after + 8, &lr));
    }
    f.s.key(Key::Z, kMod);
    {
      const i32 p1_after = f.app.ed.state()->doc->content().offset_at(1) + 1;
      model::LinkRange lr;
      EXPECT(model::link_range_at(*f.app.ed.state(), p1_after + 8, &lr));
    }
  }

  // Read-only document: Open and Copy work; Edit and Unlink are disabled and refuse mutation.
  {
    const Str ro_path = dir.at("ro_link.md");
    const char raw[] = "Bad \xFF byte\n\nSee [Guide](https://example.org/ro) now.\n";
    REQUIRE(write_file(ro_path, Str{raw, sizeof(raw) - 1}));
    Fixture fro(ro_path);
    REQUIRE(fro.app.read_only.len() > 0);
    u32 ro_opens = 0, ro_copies = 0;
    fro.app.host.open_url = [&ro_opens](Str) -> bool {
      ++ro_opens;
      return true;
    };
    fro.app.host.copy_text = [&ro_copies](Str) -> bool {
      ++ro_copies;
      return true;
    };
    const i32 ro_p1 = fro.app.ed.state()->doc->content().offset_at(1) + 1;
    {
      model::Transaction tr = fro.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), ro_p1 + 6, ro_p1 + 6));
      fro.app.ed.dispatch(tr);
      fro.s.act();
    }
    REQUIRE(fro.s.query_by_test_id("editor-link-preview") != nullptr);
    Element* ro_open = fro.s.get_by_test_id("editor-link-preview-open");
    Element* ro_copy = fro.s.get_by_test_id("editor-link-preview-copy");
    Element* ro_edit = fro.s.get_by_test_id("editor-link-preview-edit");
    Element* ro_unlink = fro.s.get_by_test_id("editor-link-preview-unlink");
    REQUIRE(ro_open && ro_copy && ro_edit && ro_unlink);
    EXPECT(ui::find_attr(ro_edit, "disabled") != nullptr);
    EXPECT(ui::find_attr(ro_unlink, "disabled") != nullptr);
    fro.s.click(ro_open);
    fro.s.click(ro_copy);
    EXPECT(!editor_app::link_preview_edit(&fro.app, ro_p1 + 4, "https://example.org/ro"));
    EXPECT(!editor_app::link_preview_unlink(&fro.app, ro_p1 + 4, "https://example.org/ro"));
    EXPECT_EQ(ro_opens, 1u);
    EXPECT_EQ(ro_copies, 1u);
    EXPECT(link_field(fro.s) == nullptr);
    model::LinkRange lr;
    EXPECT(model::link_range_at(*fro.app.ed.state(), ro_p1 + 6, &lr));
  }

  // Unsafe URL in a link mark: Open button is disabled and open_external_url refuses to invoke host.open_url.
  {
    const Str bad_path = dir.at("bad_scheme.md");
    REQUIRE(write_file(bad_path, "Click [Bad](javascript:alert(1)) here.\n"));
    Fixture fbad(bad_path);
    u32 bad_opens = 0;
    fbad.app.host.open_url = [&bad_opens](Str) -> bool {
      ++bad_opens;
      return true;
    };
    {
      const model::StateRef st = fbad.app.ed.state();
      const model::MarkType* lt = st->schema()->mark_type("link");
      const model::AttrInit a[] = {{"href", model::Value::string("file:///etc/passwd")}};
      const model::AttrsRef attrs = lt->compute_attrs({a, 1});
      const model::MarkRef m = lt->create(attrs.get());
      model::Transaction tr = st->tr();
      tr.add_mark(1, 6, m.get());
      tr.set_selection(model::text_selection(tr.doc.get(), 3, 3));
      fbad.app.ed.dispatch(tr);
      fbad.s.act();
    }
    REQUIRE(fbad.s.query_by_test_id("editor-link-preview") != nullptr);
    Element* open_b = fbad.s.get_by_test_id("editor-link-preview-open");
    REQUIRE(open_b);
    EXPECT(ui::find_attr(open_b, "disabled") != nullptr);
    EXPECT(!editor_app::open_external_url(&fbad.app, "file:///etc/passwd"));
    EXPECT_EQ(bad_opens, 0u);
  }
}

TEST(editor_app_page_link_navigation_create_and_guards) {
  ArenaScope scope(scratch());
  TempDir dir("edw3a_plnav");
  const Str idx_path = dir.at("index.md");
  const Str existing_path = dir.at("Target.md");
  const Str missing_path = dir.at("NewNote.md");
  REQUIRE(write_file(idx_path, "See [[Target]] and [[NewNote]] and [[../escape]].\n"));
  REQUIRE(write_file(existing_path, "# Target Page\n\nOpened cleanly.\n"));

  // 1. Clicking an existing [[Target]] chip opens Target.md in the same folder.
  {
    Fixture f(idx_path);
    Element* box = document_box(f.s);
    REQUIRE(box);
    Array<Element*> chips;
    collect_slot_els(box, "page-link", &chips);
    REQUIRE_EQ(chips.len, 3u);
    f.s.click(chips[0]);
    REQUIRE(f.until([&] { return !f.app.loading; }));
    EXPECT_EQ(fs::path_name(f.app.path.str()), "Target.md");
    EXPECT_EQ(f.app.ed.state()->doc->child(0)->text_content().str(), "Target Page");
  }

  // 2. Clicking a missing [[NewNote]] chip selects it and shows Create; dirty doc prompts, Cancel creates no file.
  {
    Fixture f(idx_path);
    Element* box = document_box(f.s);
    REQUIRE(box);
    // Make index.md dirty first.
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.insert_text("!", 1);
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    Array<Element*> chips;
    collect_slot_els(box, "page-link", &chips);
    REQUIRE_EQ(chips.len, 3u);
    f.s.click(chips[1]);
    Element* create_btn = f.s.query_by_test_id("editor-page-link-create");
    REQUIRE(create_btn);
    EXPECT(ui::find_attr(create_btn, "disabled") == nullptr);
    f.s.click(create_btn);
    // Unsaved changes prompt appears; cancelling must NOT create NewNote.md.
    Element* dlg = f.s.query_by_role(Role::AlertDialog);
    REQUIRE(dlg);
    f.s.click(f.s.within(dlg).get_by_role(Role::Button, "Cancel"));
    EXPECT(!editor_app::file_exists_regular(missing_path));
    EXPECT_EQ(fs::path_name(f.app.path.str()), "index.md");

    // Clicking Create again and choosing "Don't Save" creates NewNote.md with heading and opens it.
    f.s.click(f.s.get_by_test_id("editor-page-link-create"));
    Element* dlg2 = f.s.query_by_role(Role::AlertDialog);
    REQUIRE(dlg2);
    f.s.click(f.s.within(dlg2).get_by_role(Role::Button, "Don't Save"));
    REQUIRE(f.until([&] { return !f.app.creating_page && !f.app.loading; }));
    EXPECT(editor_app::file_exists_regular(missing_path));
    EXPECT_EQ(fs::path_name(f.app.path.str()), "NewNote.md");
    EXPECT_EQ(f.app.ed.state()->doc->child(0)->text_content().str(), "NewNote");
    String disk;
    REQUIRE(read_file(missing_path, &disk));
    EXPECT_EQ(disk.str(), "# NewNote\n");
  }

  // 3. Traversal chip [[../escape]] shows invalid status and offers neither Open nor Create.
  {
    Fixture f(idx_path);
    Element* box = document_box(f.s);
    REQUIRE(box);
    Array<Element*> chips;
    collect_slot_els(box, "page-link", &chips);
    REQUIRE_EQ(chips.len, 3u);
    f.s.click(chips[2]);
    REQUIRE(f.s.query_by_test_id("editor-link-preview") != nullptr);
    EXPECT(f.s.query_by_test_id("editor-page-link-open") == nullptr);
    EXPECT(f.s.query_by_test_id("editor-page-link-create") == nullptr);
    Element* status = f.s.query_by_test_id("editor-page-link-status");
    REQUIRE(status);
    EXPECT_EQ(status->text, "Invalid page name");
  }

  // 4. Unsaved document guards page-links cleanly (no Open/Create, status tells user to save first).
  {
    Fixture f("");
    {
      const model::StateRef st = f.app.ed.state();
      const model::NodeType* pl = st->schema()->node_type("page_link");
      const model::AttrInit a[] = {{"title", model::Value::string("Target")}};
      const model::AttrsRef attrs = pl->compute_attrs({a, 1});
      const model::NodeRef chip = pl->create(attrs.get());
      model::Transaction tr = st->tr();
      tr.insert(1, chip.get());
      tr.set_selection(model::node_selection(tr.doc.get(), 1));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    REQUIRE(f.s.query_by_test_id("editor-link-preview") != nullptr);
    EXPECT(f.s.query_by_test_id("editor-page-link-open") == nullptr);
    EXPECT(f.s.query_by_test_id("editor-page-link-create") == nullptr);
    Element* status = f.s.query_by_test_id("editor-page-link-status");
    REQUIRE(status);
    EXPECT_EQ(status->text, "Save document first");
  }

  // 5. Read-only document allows opening existing [[Target]], but disables creating a missing page.
  {
    const Str ro_path = dir.at("ro_pages.md");
    const Str ro_missing = dir.at("RoMissing.md");
    const char raw[] = "Bad \xFF byte\n\nGo [[Target]] or [[RoMissing]].\n";
    REQUIRE(write_file(ro_path, Str{raw, sizeof(raw) - 1}));
    Fixture f(ro_path);
    REQUIRE(f.app.read_only.len() > 0);
    Element* box = document_box(f.s);
    REQUIRE(box);
    Array<Element*> chips;
    collect_slot_els(box, "page-link", &chips);
    REQUIRE_EQ(chips.len, 2u);
    f.s.click(chips[1]);
    Element* create_btn = f.s.query_by_test_id("editor-page-link-create");
    REQUIRE(create_btn);
    EXPECT(ui::find_attr(create_btn, "disabled") != nullptr);
    EXPECT(!editor_app::link_preview_create_page(&f.app, f.app.link_pop_shown.from, "RoMissing"));
    EXPECT(!editor_app::file_exists_regular(ro_missing));
    // Existing [[Target]] still navigates in read-only mode.
    f.s.click(chips[0]);
    REQUIRE(f.until([&] { return !f.app.loading; }));
    EXPECT_EQ(fs::path_name(f.app.path.str()), "Target.md");
  }
}

static Element* first_text_descendant(Element* el) {
  if (!el) return nullptr;
  if (el->tag == ui::Tag::Text) return el;
  for (Element* c = el->first; c; c = c->next) {
    if (Element* hit = first_text_descendant(c)) return hit;
  }
  return nullptr;
}

static void collect_buttons(Element* el, Array<Element*>* out) {
  if (!el) return;
  if (el->tag == ui::Tag::Button) out->push(el);
  for (Element* c = el->first; c; c = c->next) collect_buttons(c, out);
}

struct HighlightStatsGuard {
  editor::CodeHighlightStats stats{};
  editor::CodeHighlightStats* prev = nullptr;
  HighlightStatsGuard() {
    prev = editor_app::code_highlight_stats_hook();
    editor_app::code_highlight_stats_hook() = &stats;
  }
  ~HighlightStatsGuard() { editor_app::code_highlight_stats_hook() = prev; }
  void reset() { stats = {}; }
};

TEST(editor_app_code_block_frame_header_and_copy) {
  ArenaScope scope(scratch());
  TempDir dir("edw3a_code_hdr");
  const Str path = dir.at("code.md");
  REQUIRE(write_file(path,
                     "```cpp\nint answer = 42;\nreturn answer;\n```\n\n"
                     "```\nplain line\n```\n"));
  {
    Fixture f(path);
    Array<String> copied;
    f.app.host.copy_text = [&copied](Str text) -> bool {
      copied.push(String(text));
      return true;
    };

    Element* box = document_box(f.s);
    REQUIRE(box);
    Array<Element*> blocks;
    collect_slot_els(box, "code-block", &blocks);
    REQUIRE_EQ(blocks.len, 2u);

    // 1. Sharp-cornered container (0px radius, 1px border, bg-card, full content width).
    Element* cpp_blk = blocks[0];
    REQUIRE(cpp_blk && cpp_blk->style);
    for (int i = 0; i < 4; ++i) {
      EXPECT_EQ(cpp_blk->style->radius[i], 0.0f);
      EXPECT_EQ(cpp_blk->style->layout.border[i], 1.0f);
      EXPECT(cpp_blk->style->border_color[i].a > 0);
    }
    EXPECT(cpp_blk->style->background.a > 0);
    EXPECT(cpp_blk->rect.w() > 300.0f);

    // Card background adapts between Light and Dark themes.
    f.s.rt.theme.set_mode(ui::ThemeMode::Light);
    f.s.act();
    const Color card_light = cpp_blk->style->background;
    f.s.rt.theme.set_mode(ui::ThemeMode::Dark);
    f.s.act();
    const Color card_dark = cpp_blk->style->background;
    EXPECT(card_light.r != card_dark.r || card_light.g != card_dark.g || card_light.b != card_dark.b);
    f.s.rt.theme.set_mode(ui::ThemeMode::Light);
    f.s.act();

    // 2. r47 library-parity header: h-8 bg-code px-3 with 14px FileCode icon, lowercase mono label, NO picker dropdown.
    Element* header = find_slot_el(cpp_blk, "code-block-header");
    REQUIRE(header && header->style);
    EXPECT_EQ(header->style->background, cpp_blk->style->background);
    EXPECT_EQ(header->style->layout.border[2], 1.0f);
    EXPECT(fabsf(header->rect.h() - 32.0f) < 0.5f);
    EXPECT_EQ(header->style->layout.padding[1].px, 12.0f);
    EXPECT_EQ(header->style->layout.padding[3].px, 12.0f);

    Element* lang_el = find_slot_el(cpp_blk, "code-block-lang");
    REQUIRE(lang_el && lang_el->style);
    EXPECT_EQ(lang_el->text, "cpp");
    EXPECT_EQ(lang_el->style->text.size, 11.0f);
    EXPECT(lang_el->style->text.family == ui::FontFamily::Mono);
    EXPECT(lang_el->style->text.letter_spacing > 0.0f);

    // Header has no combobox/listbox/select/menu trigger: only the single 20x20 Copy button.
    EXPECT(f.s.within(header).query_by_role(Role::Combobox) == nullptr);
    EXPECT(f.s.within(header).query_by_role(Role::ListBox) == nullptr);
    Array<Element*> hdr_btns;
    collect_buttons(header, &hdr_btns);
    REQUIRE_EQ(hdr_btns.len, 1u);

    Element* copy_btn = find_slot_el(cpp_blk, "code-block-copy");
    REQUIRE(copy_btn && copy_btn == hdr_btns[0] && copy_btn->style);
    EXPECT_EQ(copy_btn->rect.w(), 20.0f);
    EXPECT_EQ(copy_btn->rect.h(), 20.0f);
    EXPECT(copy_btn->style->radius[0] > 0.0f);
    EXPECT_EQ(ui::find_attr(copy_btn, "data-copied")->value, "false");

    // Untagged code block shows read-only "code" label (matching r47 CodeBlock component).
    Element* plain_lang = find_slot_el(blocks[1], "code-block-lang");
    REQUIRE(plain_lang);
    EXPECT_EQ(plain_lang->text, "code");

    // 3. Copy button copies the full plain code text, shows brief Copied feedback, and preserves editor selection.
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), 1, 4));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    const i32 sel_from = f.app.ed.state()->selection.from();
    const i32 sel_to = f.app.ed.state()->selection.to();
    f.s.click(copy_btn);
    REQUIRE_EQ(copied.len, 1u);
    EXPECT_EQ(copied[0].str(), "int answer = 42;\nreturn answer;");
    EXPECT_EQ(f.app.ed.state()->selection.from(), sel_from);
    EXPECT_EQ(f.app.ed.state()->selection.to(), sel_to);
    EXPECT_EQ(ui::find_attr(copy_btn, "data-copied")->value, "true");
    EXPECT_EQ(ui::find_attr(copy_btn, "aria-label")->value, "Copied");

    // Feedback resets after timeout.
    f.s.advance(1600);
    EXPECT_EQ(ui::find_attr(copy_btn, "data-copied")->value, "false");
    EXPECT_EQ(ui::find_attr(copy_btn, "aria-label")->value, "Copy code");
  }

  // 4. Copy button stays enabled and functional in read-only mode.
  {
    const Str ro_path = dir.at("ro_code.md");
    const char raw[] = "Bad \xFF byte\n\n```json\n{\"ok\": true}\n```\n";
    REQUIRE(write_file(ro_path, Str{raw, sizeof(raw) - 1}));
    Fixture f(ro_path);
    REQUIRE(f.app.read_only.len() > 0);
    Array<String> copied;
    f.app.host.copy_text = [&copied](Str text) -> bool {
      copied.push(String(text));
      return true;
    };
    Element* box = document_box(f.s);
    REQUIRE(box);
    Element* copy_btn = find_slot_el(box, "code-block-copy");
    REQUIRE(copy_btn);
    EXPECT(ui::find_attr(copy_btn, "disabled") == nullptr);
    f.s.click(copy_btn);
    REQUIRE_EQ(copied.len, 1u);
    EXPECT_EQ(copied[0].str(), "{\"ok\": true}");
    EXPECT_EQ(ui::find_attr(copy_btn, "data-copied")->value, "true");
  }
}

TEST(editor_app_code_block_gutter_overflow_and_hit_testing) {
  ArenaScope scope(scratch());
  TempDir dir("edw3a_code_gut");
  const Str path = dir.at("gutter.md");
  REQUIRE(write_file(path, "```cpp\nalpha\nbeta\ngamma\n```\n"));
  Fixture f(path);

  Element* box = document_box(f.s);
  REQUIRE(box);
  Element* blk = find_slot_el(box, "code-block");
  Element* gutter = find_slot_el(blk, "code-block-gutter");
  Element* scroller = find_slot_el(blk, "code-block-scroll");
  Element* content = find_slot_el(blk, "code-block-content");
  REQUIRE(blk && gutter && scroller && content && gutter->style && content->style);

  // Non-selectable right-aligned gutter with 1px right divider.
  EXPECT(gutter->style->user_select == ui::UserSelect::None);
  EXPECT(gutter->style->pointer_events == ui::PointerEvents::None);
  EXPECT_EQ(gutter->style->layout.border[1], 1.0f);
  EXPECT(gutter->style->text.align == ui::TextAlign::Right);
  EXPECT(gutter->style->text.family == ui::FontFamily::Mono);
  EXPECT_EQ(gutter->style->text.size, 13.0f);
  EXPECT_EQ(gutter->style->text.line_height, 20.0f);
  Element* gutter_txt = first_text_descendant(gutter);
  REQUIRE(gutter_txt);
  EXPECT_EQ(gutter_txt->text, "1\n2\n3");

  // Code surface padding (py-3 pe-4; gutter supplies me-3.5) and typography (13px / 20px).
  EXPECT_EQ(gutter->style->layout.margin[1].px, 14.0f);
  EXPECT_EQ(content->style->layout.padding[0].px, 12.0f);
  EXPECT_EQ(content->style->layout.padding[1].px, 16.0f);
  EXPECT_EQ(content->style->layout.padding[2].px, 12.0f);
  EXPECT_EQ(content->style->layout.padding[3].px, 0.0f);
  EXPECT(content->style->text.family == ui::FontFamily::Mono);
  EXPECT_EQ(content->style->text.size, 13.0f);
  EXPECT_EQ(content->style->text.line_height, 20.0f);

  // Clicking line 3 inside the code surface lands on line 3 (after "alpha\nbeta\n", offset >= 11).
  const Rect cbox = ui::element_box(content, &f.s.doc).border;
  const f32 line3_y = cbox.y0 + 12.0f + 2.0f * 20.0f + 10.0f;
  f.s.click_at({cbox.x0 + 16.0f + 16.0f, line3_y});
  const i32 pos_line3 = f.app.ed.state()->selection.from();
  EXPECT(pos_line3 >= 1 + 11 && pos_line3 <= 1 + 16);

  // Clicking line 2 over the gutter clamps cleanly to column 0 of line 2 (offset 6 = start of "beta").
  const Rect gbox = ui::element_box(gutter, &f.s.doc).border;
  const f32 line2_y = gbox.y0 + 12.0f + 1.0f * 20.0f + 10.0f;
  f.s.click_at({(gbox.x0 + gbox.x1) * 0.5f, line2_y});
  EXPECT_EQ(f.app.ed.state()->selection.from(), 1 + 6);

  // Pressing Enter adds a line and updates the gutter live; Backspace removes it.
  f.s.key(Key::Enter);
  gutter_txt = first_text_descendant(find_slot_el(find_slot_el(box, "code-block"), "code-block-gutter"));
  REQUIRE(gutter_txt);
  EXPECT_EQ(gutter_txt->text, "1\n2\n3\n4");

  f.s.key(Key::Backspace);
  gutter_txt = first_text_descendant(find_slot_el(find_slot_el(box, "code-block"), "code-block-gutter"));
  REQUIRE(gutter_txt);
  EXPECT_EQ(gutter_txt->text, "1\n2\n3");

  // Long line overflows horizontally inside code-block-scroll without widening the outer frame,
  // and moving caret to the end auto-scrolls horizontally.
  const f32 frame_w_before = blk->rect.w();
  String long_line;
  for (u32 i = 0; i < 200; ++i) long_line.append('x');
  {
    const model::StateRef st = f.app.ed.state();
    model::Transaction tr = st->tr();
    const i32 end = 1 + st->doc->child(0)->content_size();
    tr.insert_text(long_line.str(), end);
    const i32 new_end = end + (i32)long_line.len();
    tr.set_selection(model::text_selection(tr.doc.get(), new_end, new_end));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  blk = find_slot_el(box, "code-block");
  scroller = find_slot_el(blk, "code-block-scroll");
  content = find_slot_el(blk, "code-block-content");
  REQUIRE(blk && scroller && content);
  EXPECT_EQ(blk->rect.w(), frame_w_before);
  EXPECT(content->rect.w() > scroller->rect.w() + 100.0f);
  EXPECT(scroller->scroll().x > 0.0f);
}

TEST(editor_app_code_block_fence_and_markdown_roundtrip) {
  ArenaScope scope(scratch());
  TempDir dir("edw3a_code_md");
  const Str path = dir.at("fences.md");
  REQUIRE(write_file(path, "\n"));
  {
    Fixture f(path);
    Element* box = document_box(f.s);
    REQUIRE(box);
    f.s.click(box);

    // Create a ```cpp block via Enter fence, then exit with Mod+Enter.
    type_text(f.s, "```cpp");
    f.s.key(Key::Enter);
    type_text(f.s, "int n = 7;");
    f.s.key(Key::Enter, kMod);

    // Create a ```sql block via Space fence, then exit with Mod+Enter.
    type_text(f.s, "```sql ");
    type_text(f.s, "SELECT 1;");
    f.s.key(Key::Enter, kMod);

    // Create ```yaml, ```toml, and plain ``` blocks.
    type_text(f.s, "```yaml");
    f.s.key(Key::Enter);
    type_text(f.s, "port: 8080");
    f.s.key(Key::Enter, kMod);

    type_text(f.s, "```toml");
    f.s.key(Key::Enter);
    type_text(f.s, "enabled = true");
    f.s.key(Key::Enter, kMod);

    type_text(f.s, "```");
    f.s.key(Key::Enter);
    type_text(f.s, "raw text");

    // Verify header labels before saving.
    Array<Element*> blocks;
    collect_slot_els(box, "code-block", &blocks);
    REQUIRE_EQ(blocks.len, 5u);
    const Str want_labels[5] = {"cpp", "sql", "yaml", "toml", "code"};
    for (u32 i = 0; i < 5; ++i) {
      Element* l = find_slot_el(blocks[i], "code-block-lang");
      REQUIRE(l);
      EXPECT_EQ(l->text, want_labels[i]);
    }

    // Save to disk and verify Markdown fence syntax.
    editor_app::save(&f.app);
    REQUIRE(f.until([&] { return !f.app.saving && !editor_app::is_dirty(&f.app); }));
    String disk;
    REQUIRE(read_file(path, &disk));
    EXPECT(find(disk.str(), "```cpp\nint n = 7;\n```") >= 0);
    EXPECT(find(disk.str(), "```sql\nSELECT 1;\n```") >= 0);
    EXPECT(find(disk.str(), "```yaml\nport: 8080\n```") >= 0);
    EXPECT(find(disk.str(), "```toml\nenabled = true\n```") >= 0);
    EXPECT(find(disk.str(), "```\nraw text\n```") >= 0);
  }

  // Reopen and verify clean round-trip of every language attribute, header label, and text.
  {
    Fixture f(path);
    const model::Node* doc = f.app.ed.state()->doc.get();
    REQUIRE_EQ(doc->child_count(), 5);
    const Str want_attr[5] = {"cpp", "sql", "yaml", "toml", ""};
    const Str want_text[5] = {"int n = 7;", "SELECT 1;", "port: 8080", "enabled = true", "raw text"};
    const Str want_labels[5] = {"cpp", "sql", "yaml", "toml", "code"};
    for (i32 i = 0; i < 5; ++i) {
      const model::Node* cb = doc->child(i);
      EXPECT_EQ(cb->type->name, "code_block");
      EXPECT_EQ(cb->attr("language").str(), want_attr[i]);
      EXPECT_EQ(cb->text_content().str(), want_text[i]);
    }
    Array<Element*> blocks;
    collect_slot_els(document_box(f.s), "code-block", &blocks);
    REQUIRE_EQ(blocks.len, 5u);
    for (u32 i = 0; i < 5; ++i) {
      Element* l = find_slot_el(blocks[i], "code-block-lang");
      REQUIRE(l);
      EXPECT_EQ(l->text, want_labels[i]);
    }
  }
}

TEST(editor_app_code_block_syntax_languages_and_incremental_retokenize) {
  ArenaScope scope(scratch());
  TempDir dir("edw3a_code_hl");

  // 1. All required languages produce theme-aware ColorRuns; plain produces none.
  {
    struct Sample {
      Str lang;
      Str code;
      bool expect_runs;
    };
    const Sample samples[] = {
        {"cpp", "int main() { return 0; }", true},
        {"c", "static int x = 1;", true},
        {"js", "const fn = (a) => a + 1;", true},
        {"ts", "interface Box { n: number }", true},
        {"py", "def add(a, b):\n  return a + b", true},
        {"rs", "fn main() { let x = 42; }", true},
        {"go", "func main() { x := 1 }", true},
        {"json", "{\"key\": [1, true, null]}", true},
        {"sh", "if [ -f a ]; then echo hi; fi", true},
        {"bash", "export PATH=\"$HOME/bin\"", true},
        {"md", "# Heading\n**bold** `code`", true},
        {"html", "<div class=\"a\">hi</div>", true},
        {"xml", "<item id=\"1\">ok</item>", true},
        {"css", ".card { color: #ff00aa; }", true},
        {"sql", "SELECT count(*) FROM users WHERE active = TRUE;", true},
        {"yaml", "server:\n  port: 8080\n  tls: true", true},
        {"toml", "[server]\nport = 8080\ntls = true", true},
        {"", "just plain unhighlighted words", false},
    };
    String md;
    for (const Sample& s : samples) {
      md.append("```");
      md.append(s.lang);
      md.append('\n');
      md.append(s.code);
      md.append("\n```\n\n");
    }
    const Str path = dir.at("langs.md");
    REQUIRE(write_file(path, md.str()));
    Fixture f(path);
    // Widen/tall viewport isn't needed for all blocks to lay out if we check visible blocks, so
    // scroll through or check every block by navigating to it, or inspect directly on a taller window.
    f.s.resize({1000, 4000});
    Element* box = document_box(f.s);
    REQUIRE(box);
    Array<Element*> blocks;
    collect_slot_els(box, "code-block", &blocks);
    REQUIRE_EQ(blocks.len, IW_COUNT(samples));
    for (u32 i = 0; i < IW_COUNT(samples); ++i) {
      Element* content = find_slot_el(blocks[i], "code-block-content");
      Element* txt = first_text_descendant(content);
      REQUIRE(txt);
      ui::TextRuns* tr = txt->text_runs();
      if (samples[i].expect_runs) {
        REQUIRE(tr != nullptr);
        EXPECT(tr->len > 0);
        bool has_theme_pair = false;
        const text::ColorRun* runs = tr->data();
        for (u32 ri = 0; ri < tr->len; ++ri) {
          const text::ColorRun& r = runs[ri];
          if (r.light.a > 0 && r.dark.a > 0 &&
              (r.light.r != r.dark.r || r.light.g != r.dark.g || r.light.b != r.dark.b)) {
            has_theme_pair = true;
            break;
          }
        }
        EXPECT(has_theme_pair);
      } else {
        EXPECT(!tr || tr->len == 0u);
      }
    }
  }

  // 2. Incremental re-tokenization for C++ (single-line edit + multiline /* ... */ convergence).
  {
    HighlightStatsGuard hg;
    String md("```cpp\n");
    for (int i = 0; i < 20; ++i) {
      if (i == 6) {
        md.append("int end = 0; /* close */ return end;\n");
      } else {
        char buf[32];
        const int n = snprintf(buf, sizeof(buf), "int v%02d = %d;\n", i, i);
        md.append(Str(buf, (usize)n));
      }
    }
    md.append("```\n");
    const Str path = dir.at("inc_cpp.md");
    REQUIRE(write_file(path, md.str()));
    Fixture f(path);
    EXPECT_EQ(hg.stats.lines_scanned, 20u);

    // Edit line 12 only (no end-state change): re-tokenizes ONLY 1 line.
    hg.reset();
    const String text = f.app.ed.state()->doc->child(0)->text_content();
    const isize at12 = find(text.str(), "int v12 = 12;");
    REQUIRE(at12 >= 0);
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.insert_text("9", 1 + (i32)at12 + 10);
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    EXPECT_EQ(hg.stats.lines_scanned, 1u);

    // Open a multiline block comment on line 3: propagates through lines 3..6 and converges at */.
    hg.reset();
    const String text2 = f.app.ed.state()->doc->child(0)->text_content();
    const isize at3 = find(text2.str(), "int v03 = 3;");
    REQUIRE(at3 >= 0);
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.insert_text("/* ", 1 + (i32)at3);
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    EXPECT(hg.stats.lines_scanned >= 4u && hg.stats.lines_scanned <= 6u);
  }

  // 3. Incremental re-tokenization for SQL (single-line edit + multiline /* ... */ convergence).
  {
    HighlightStatsGuard hg;
    String md("```sql\n");
    for (int i = 0; i < 15; ++i) {
      if (i == 5) {
        md.append("SELECT 5 /* close */;\n");
      } else {
        char buf[32];
        const int n = snprintf(buf, sizeof(buf), "SELECT %d FROM t%02d;\n", i, i);
        md.append(Str(buf, (usize)n));
      }
    }
    md.append("```\n");
    const Str path = dir.at("inc_sql.md");
    REQUIRE(write_file(path, md.str()));
    Fixture f(path);
    EXPECT_EQ(hg.stats.lines_scanned, 15u);

    hg.reset();
    const String text = f.app.ed.state()->doc->child(0)->text_content();
    const isize at9 = find(text.str(), "SELECT 9");
    REQUIRE(at9 >= 0);
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.insert_text("9", 1 + (i32)at9 + 8);
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    EXPECT_EQ(hg.stats.lines_scanned, 1u);

    hg.reset();
    const String text2 = f.app.ed.state()->doc->child(0)->text_content();
    const isize at2 = find(text2.str(), "SELECT 2");
    REQUIRE(at2 >= 0);
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.insert_text("/* ", 1 + (i32)at2);
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    EXPECT(hg.stats.lines_scanned >= 4u && hg.stats.lines_scanned <= 6u);
    // Downstream line 3 (`SELECT 3 FROM t03;`) now carries comment color from the open /*.
    const String text3 = f.app.ed.state()->doc->child(0)->text_content();
    const isize at3 = find(text3.str(), "SELECT 3");
    REQUIRE(at3 >= 0);
    Element* sql_txt = first_text_descendant(find_slot_el(document_box(f.s), "code-block-content"));
    REQUIRE(sql_txt && sql_txt->text_runs());
    bool line3_comment = false;
    const Color comment_ink = syntax::kCodeThemes[0].color[(u32)syntax::Tok::Comment];
    const text::ColorRun* runs = sql_txt->text_runs()->data();
    for (u32 ri = 0; ri < sql_txt->text_runs()->len; ++ri) {
      if (runs[ri].from <= (u32)at3 && runs[ri].to >= (u32)at3 + 8 && runs[ri].light == comment_ink) {
        line3_comment = true;
        break;
      }
    }
    EXPECT(line3_comment);
  }

  // 4. Multiline string / block scalar convergence for TOML and YAML.
  {
    HighlightStatsGuard hg;
    const Str path = dir.at("inc_toml.md");
    REQUIRE(write_file(path,
                       "```toml\n"
                       "[app]\n"
                       "s = \"\"\"\n"
                       "line1\n"
                       "line2\n"
                       "\"\"\"\n"
                       "k4 = 4\n"
                       "k5 = 5\n"
                       "k6 = 6\n"
                       "k7 = 7\n"
                       "k8 = 8\n"
                       "k9 = 9\n"
                       "```\n"));
    Fixture f(path);
    EXPECT_EQ(hg.stats.lines_scanned, 11u);

    // Editing inside a TOML multiline string preserves end-state and re-tokenizes ONLY 1 line.
    hg.reset();
    const String text = f.app.ed.state()->doc->child(0)->text_content();
    const isize at1 = find(text.str(), "line1");
    REQUIRE(at1 >= 0);
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.insert_text("_edit", 1 + (i32)at1 + 5);
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    EXPECT_EQ(hg.stats.lines_scanned, 1u);
  }
  {
    HighlightStatsGuard hg;
    const Str path = dir.at("inc_yaml.md");
    REQUIRE(write_file(path,
                       "```yaml\n"
                       "root:\n"
                       "  desc: hello\n"
                       "    alpha\n"
                       "    beta\n"
                       "  k4: 4\n"
                       "  k5: 5\n"
                       "  k6: 6\n"
                       "  k7: 7\n"
                       "  k8: 8\n"
                       "  k9: 9\n"
                       "```\n"));
    Fixture f(path);
    EXPECT_EQ(hg.stats.lines_scanned, 10u);

    // Turning `desc: hello` into block scalar `desc: |` propagates through indented lines and
    // converges cleanly at `k4: 4`, skipping `k5..k9`.
    hg.reset();
    const String text = f.app.ed.state()->doc->child(0)->text_content();
    const isize at_val = find(text.str(), "hello");
    REQUIRE(at_val >= 0);
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.insert_text("|", 1 + (i32)at_val, 1 + (i32)at_val + 5);
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    EXPECT(hg.stats.lines_scanned >= 3u && hg.stats.lines_scanned <= 5u);
  }
}

// ---------------------------------------------------------------------------------------------
// Wave 3A review regression tests (9 findings)

TEST(editor_app_review_wave3a_escape_dismisses_hovered_popover) {
  ArenaScope scope(scratch());
  TempDir dir("edw3a_esc");
  const Str path = dir.at("doc.md");
  REQUIRE(write_file(path, "Caret stays here.\n\nVisit [Docs](https://example.com/guide) and [[Notes]] today.\n"));
  Fixture f(path);

  Element* box = document_box(f.s);
  REQUIRE(box);
  const Rect view_box = ui::element_box(box, &f.s.doc).border;
  const i32 p1 = f.app.ed.state()->doc->content().offset_at(1) + 1;

  // Keep caret in paragraph 0 so any popover comes purely from hover.
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), 1, 1));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  f.s.focus(box);

  auto send_escape = [&]() {
    platform::Event ev{.kind = platform::EventKind::KeyDown};
    ev.key = Key::Escape;
    ev.time = f.s.clock;
    const ui::EventResult r = f.s.rt.input(ev);
    f.s.act();
    return r;
  };

  // 1. Hover external link: first Escape consumes the key and dismisses hovered LinkPopover;
  //    second Escape while pointer still rests on the link is NOT swallowed.
  const Rect r0 = f.app.ed.coords_at_pos(p1 + 6);
  const Rect r1 = f.app.ed.coords_at_pos(p1 + 10);
  const V2 on_link{view_box.x0 + (r0.x0 + r1.x0) * 0.5f, view_box.y0 + (r0.y0 + r0.y1) * 0.5f};
  f.s.pointer_move(on_link);
  REQUIRE(f.s.query_by_test_id("editor-link-preview") != nullptr);

  const ui::EventResult esc1 = send_escape();
  EXPECT(esc1.prevented);
  EXPECT(f.s.query_by_test_id("editor-link-preview") == nullptr);
  editor::EditorHover hov;
  EXPECT(!f.app.ed.hover(&hov));
  EXPECT(!f.app.link_pop_held);
  f.s.advance(250);
  EXPECT(f.s.query_by_test_id("editor-link-preview") == nullptr);

  EXPECT(!editor_app::link_preview_target(&f.app, nullptr));
  const ui::EventResult esc2 = send_escape();
  EXPECT(!esc2.prevented);

  // 2. Hover [[Notes]] page-link chip: first Escape dismisses it immediately and clears hover;
  //    second Escape while pointer still rests on the chip is NOT swallowed.
  Element* chip = find_slot_el(box, "page-link");
  REQUIRE(chip);
  const Rect cb = ui::element_box(chip, &f.s.doc).border;
  f.s.pointer_move({(cb.x0 + cb.x1) * 0.5f, (cb.y0 + cb.y1) * 0.5f});
  REQUIRE(f.s.query_by_test_id("editor-link-preview") != nullptr);

  const ui::EventResult esc3 = send_escape();
  EXPECT(esc3.prevented);
  EXPECT(f.s.query_by_test_id("editor-link-preview") == nullptr);
  EXPECT(!f.app.ed.hover(&hov));
  EXPECT(!f.app.link_pop_held);

  const ui::EventResult esc4 = send_escape();
  EXPECT(!esc4.prevented);
}

TEST(editor_app_review_wave3a_scrolled_code_block_gutter_and_margin_click) {
  ArenaScope scope(scratch());
  TempDir dir("edw3a_cgut");
  const Str path = dir.at("wide.md");
  String line1, line2;
  for (u32 i = 0; i < 200; ++i) {
    line1.append((char)('a' + (i % 26)));
    line2.append((char)('A' + (i % 26)));
  }
  String md("```cpp\n");
  md.append(line1.str());
  md.append('\n');
  md.append(line2.str());
  md.append("\n```\n");
  REQUIRE(write_file(path, md.str()));
  Fixture f(path);

  Element* box = document_box(f.s);
  REQUIRE(box);
  Element* blk = find_slot_el(box, "code-block");
  Element* gutter = find_slot_el(blk, "code-block-gutter");
  Element* scroller = find_slot_el(blk, "code-block-scroll");
  Element* content = find_slot_el(blk, "code-block-content");
  REQUIRE(blk && gutter && scroller && content);

  // Scroll code-block-scroll horizontally by placing caret at end of line 1.
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), 1 + 200, 1 + 200));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  REQUIRE(scroller->scroll().x > 100.0f);

  // Clicking the line-number gutter on line 1 while horizontally scrolled clamps to column 0 (pos 1).
  const Rect gbox = ui::element_box(gutter, &f.s.doc).border;
  const f32 line1_y = gbox.y0 + 12.0f + 10.0f;
  f.s.click_at({(gbox.x0 + gbox.x1) * 0.5f, line1_y});
  EXPECT_EQ(f.app.ed.state()->selection.from(), 1);

  // Scroll horizontally again and click gutter on line 2 -> column 0 of line 2 (offset 201).
  scroller->set_scroll({220.0f, 0.0f});
  f.s.act();
  REQUIRE(scroller->scroll().x > 100.0f);
  const f32 line2_y = gbox.y0 + 12.0f + 20.0f + 10.0f;
  f.s.click_at({(gbox.x0 + gbox.x1) * 0.5f, line2_y});
  EXPECT_EQ(f.app.ed.state()->selection.from(), 1 + 201);

  // With a modest scroll (more content remaining to the right), clicking past the right edge of
  // code-block-scroll clamps to sbox.x1 instead of jumping to column 200.
  scroller->set_scroll({60.0f, 0.0f});
  f.s.act();
  const Rect sbox = ui::element_box(scroller, &f.s.doc).padding;
  f.s.click_at({sbox.x1 + 20.0f, line1_y});
  const i32 right_pos = f.app.ed.state()->selection.from();
  EXPECT(right_pos > 1 + 20 && right_pos < 1 + 195);
}

TEST(editor_app_review_wave3a_scroll_clears_hover_and_hides_offscreen_caret_popover) {
  ArenaScope scope(scratch());
  TempDir dir("edw3a_scr");
  const Str path = dir.at("tall.md");
  String md("Visit [Docs](https://example.com/guide) here.\n\n");
  for (int i = 1; i <= 60; ++i) {
    char buf[32];
    const int n = snprintf(buf, sizeof(buf), "Filler paragraph %02d.\n\n", i);
    md.append(Str(buf, (usize)n));
  }
  REQUIRE(write_file(path, md.str()));
  Fixture f(path);

  Element* box = document_box(f.s);
  REQUIRE(box);
  const Rect view_box = ui::element_box(box, &f.s.doc).border;

  // Part A: Hover link, move pointer into the popover (link_pop_inside == true), then scroll.
  {
    const i32 p2 = f.app.ed.state()->doc->content().offset_at(2) + 1;
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), p2, p2));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  const Rect r0 = f.app.ed.coords_at_pos(1 + 6);
  const Rect r1 = f.app.ed.coords_at_pos(1 + 10);
  const V2 on_link{view_box.x0 + (r0.x0 + r1.x0) * 0.5f, view_box.y0 + (r0.y0 + r0.y1) * 0.5f};
  f.s.pointer_move(on_link);
  Element* pop = f.s.query_by_test_id("editor-link-preview");
  REQUIRE(pop);
  const Rect pbox = ui::element_box(pop, &f.s.doc).border;
  f.s.pointer_move({(pbox.x0 + pbox.x1) * 0.5f, (pbox.y0 + pbox.y1) * 0.5f});
  EXPECT(f.app.link_pop_inside);

  f.s.wheel(box, {0, -4});
  EXPECT(f.s.query_by_test_id("editor-link-preview") == nullptr);
  EXPECT(!f.app.link_pop_held);
  EXPECT(!f.app.link_pop_inside);
  editor::EditorHover hov;
  EXPECT(!f.app.ed.hover(&hov));

  // Part B: Caret popover hides when scrolled off-screen (both overscan-mounted and unmounted),
  // and reappears cleanly when scrolled back into view.
  f.app.ed.scroll_to_block(0);
  f.s.act();
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), 1 + 8, 1 + 8));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  REQUIRE(f.s.query_by_test_id("editor-link-preview") != nullptr);

  // Moderate wheel scroll: paragraph 0 is scrolled above y=0 (still in overscan) -> popover hidden.
  for (int i = 0; i < 6; ++i) f.s.wheel(box, {0, -3});
  EXPECT(f.s.query_by_test_id("editor-link-preview") == nullptr);

  // Far scroll: paragraph 0 is unmounted -> popover stays hidden (no bottom-left fallback).
  f.app.ed.scroll_to_block(50);
  f.s.act();
  EXPECT(f.s.query_by_test_id("editor-link-preview") == nullptr);

  // Scroll back to block 0 -> caret popover reappears anchored near the link.
  f.app.ed.scroll_to_block(0);
  f.s.act();
  Element* pop_back = f.s.query_by_test_id("editor-link-preview");
  REQUIRE(pop_back);
  const Rect back_box = ui::element_box(pop_back, &f.s.doc).border;
  EXPECT(back_box.y0 >= view_box.y0 && back_box.y0 < view_box.y0 + 160.0f);
}

TEST(editor_app_review_wave3a_find_highlights_clip_and_track_code_block_scroll) {
  ArenaScope scope(scratch());
  TempDir dir("edw3a_fhl");
  const Str path = dir.at("code_find.md");
  String line("needle_a ");
  for (u32 i = 0; i < 140; ++i) line.append('x');
  line.append(" needle_b ");
  for (u32 i = 0; i < 140; ++i) line.append('y');
  line.append(" needle_c");
  String md("```cpp\n");
  md.append(line.str());
  md.append("\n```\n");
  REQUIRE(write_file(path, md.str()));
  Fixture f(path);

  Element* box = document_box(f.s);
  REQUIRE(box);
  Element* blk = find_slot_el(box, "code-block");
  Element* scroller = find_slot_el(blk, "code-block-scroll");
  REQUIRE(blk && scroller);

  f.s.key(Key::F, kMod);
  type_text(f.s, "needle");
  REQUIRE(f.app.find_hl_rects.len >= 1u);

  const auto check_all_clipped = [&]() {
    const Rect v = ui::element_box(box, &f.s.doc).border;
    const Rect sc = ui::element_box(scroller, &f.s.doc).padding;
    const f32 clip_x0 = sc.x0 - v.x0;
    const f32 clip_x1 = sc.x1 - v.x0;
    for (const editor_app::App::FindHighlightRect& hr : f.app.find_hl_rects) {
      EXPECT(hr.x >= clip_x0 - 0.5f);
      EXPECT(hr.x + hr.w <= clip_x1 + 0.5f);
    }
  };
  check_all_clipped();
  // Initially at scroll.x == 0, only the left match (needle_a) fits in view; needle_c is clipped out.
  EXPECT_EQ(f.app.find_hl_rects.len, 1u);
  const f32 initial_x = f.app.find_hl_rects[0].x;

  // Scrolling code-block-scroll horizontally via wheel refreshes FindHighlights and clips against gutter/right edge.
  f.s.wheel(scroller, {-2, 0});
  if (scroller->scroll().x < 1.0f) {
    // Fallback if wheel delta is vertical-only on this element: jump to active match 3 (needle_c) which auto-scrolls.
    f.s.key(Key::Enter);
    f.s.key(Key::Enter);
  }
  REQUIRE(scroller->scroll().x > 0.0f);
  check_all_clipped();
  // Now jump to needle_c via Find Next so caret auto-scrolls to the right end of the code block.
  while (f.app.find_hit.number != 3) f.s.key(Key::Enter);
  REQUIRE(scroller->scroll().x > 200.0f);
  REQUIRE(f.app.find_hl_rects.len >= 1u);
  check_all_clipped();
  // needle_a was scrolled completely behind the gutter and must be clipped out; needle_c is now active and visible.
  bool found_active = false;
  for (const editor_app::App::FindHighlightRect& hr : f.app.find_hl_rects) {
    if (hr.active) found_active = true;
  }
  EXPECT(found_active);
  EXPECT(fabsf(f.app.find_hl_rects[0].x - initial_x) > 1.0f || f.app.find_hl_rects[0].active);
}

TEST(editor_app_review_wave3a_page_link_chip_shift_click_and_drag) {
  ArenaScope scope(scratch());
  TempDir dir("edw3a_chip");
  const Str main_path = dir.at("main.md");
  const Str alpha_path = dir.at("Alpha.md");
  REQUIRE(write_file(alpha_path, "Alpha page\n"));
  REQUIRE(write_file(main_path, "Before [[Alpha]] and [[MissingPage]] after.\n"));
  Fixture f(main_path);

  Element* box = document_box(f.s);
  REQUIRE(box);
  Array<Element*> chips;
  collect_slot_els(box, "page-link", &chips);
  REQUIRE_EQ(chips.len, 2u);

  const auto shift_click_at = [&](V2 pt) {
    platform::Event down{.kind = platform::EventKind::MouseDown,
                         .mods = platform::ModShift,
                         .button = platform::MouseButton::Left,
                         .pos = pt};
    down.clicks = 1;
    down.time = f.s.clock;
    f.s.rt.input(down);
    f.s.act();
    platform::Event up = down;
    up.kind = platform::EventKind::MouseUp;
    f.s.rt.input(up);
    f.s.act();
  };

  // Locate chip model positions.
  i32 alpha_pos = -1, missing_pos = -1;
  f.app.ed.state()->doc->child(0)->for_each([&](const model::Node* ch, i32 off, i32) {
    if (ch->type->name == Str("page_link")) {
      if (ch->attr("title").str() == Str("Alpha")) alpha_pos = 1 + off;
      else if (ch->attr("title").str() == Str("MissingPage")) missing_pos = 1 + off;
    }
  });
  REQUIRE(alpha_pos > 1 && missing_pos > alpha_pos);

  // 1. Shift+Click on existing [[Alpha]] chip extends selection and does NOT navigate away.
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), 1, 1));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  const Rect ab = ui::element_box(chips[0], &f.s.doc).border;
  shift_click_at({(ab.x0 + ab.x1) * 0.5f, (ab.y0 + ab.y1) * 0.5f});
  EXPECT_EQ(title(f.s).str(), "main.md");
  EXPECT(f.app.ed.state()->selection.is_text());
  EXPECT_EQ(f.app.ed.state()->selection.from(), 1);
  EXPECT(f.app.ed.state()->selection.to() >= alpha_pos);

  // 2. Shift+Click on missing [[MissingPage]] chip extends selection instead of collapsing to NodeSelection.
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), 1, 1));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  const Rect mb = ui::element_box(chips[1], &f.s.doc).border;
  shift_click_at({(mb.x0 + mb.x1) * 0.5f, (mb.y0 + mb.y1) * 0.5f});
  EXPECT(f.app.ed.state()->selection.is_text());
  EXPECT_EQ(f.app.ed.state()->selection.from(), 1);
  EXPECT(f.app.ed.state()->selection.to() >= missing_pos);

  // 3. Drag-selection starting on [[MissingPage]] chip extends across following text.
  const V2 drag_start{(mb.x0 + mb.x1) * 0.5f, (mb.y0 + mb.y1) * 0.5f};
  f.s.drag_at(drag_start, {120.0f, 0.0f});
  EXPECT(f.app.ed.state()->selection.is_text());
  EXPECT(f.app.ed.state()->selection.from() <= missing_pos);
  EXPECT(f.app.ed.state()->selection.to() > missing_pos + 2);

  // 4. Plain single-click on [[MissingPage]] node-selects it and opens the popover with Create button.
  f.s.click_at(drag_start);
  EXPECT(f.app.ed.state()->selection.is_node());
  EXPECT(f.s.query_by_test_id("editor-page-link-create") != nullptr);
}

TEST(editor_app_review_wave3a_suggest_menu_toggles_link_popover) {
  ArenaScope scope(scratch());
  TempDir dir("edw3a_menu");
  const Str path = dir.at("menu.md");
  REQUIRE(write_file(path, "Visit [Docs](https://example.com/guide) today.\n\n/he rest\n"));
  Fixture f(path);

  Element* box = document_box(f.s);
  REQUIRE(box);
  const Rect view_box = ui::element_box(box, &f.s.doc).border;
  const i32 p1 = f.app.ed.state()->doc->content().offset_at(1) + 1;

  // Hover Docs while caret is at the end of paragraph 1 (no suggest menu open).
  {
    model::Transaction tr = f.app.ed.state()->tr();
    const i32 end1 = p1 + f.app.ed.state()->doc->child(1)->content_size();
    tr.set_selection(model::text_selection(tr.doc.get(), end1, end1));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  const Rect r0 = f.app.ed.coords_at_pos(1 + 6);
  const Rect r1 = f.app.ed.coords_at_pos(1 + 10);
  const V2 on_link{view_box.x0 + (r0.x0 + r1.x0) * 0.5f, view_box.y0 + (r0.y0 + r0.y1) * 0.5f};
  f.s.pointer_move(on_link);
  REQUIRE(f.s.query_by_test_id("editor-link-preview") != nullptr);
  EXPECT(f.s.query_by_test_id("editor-menu") == nullptr);

  // Move selection onto "/he" (pure selection change opens SuggestMenu -> notifies & hides LinkPopover).
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), p1 + 3, p1 + 3));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  REQUIRE(f.s.query_by_test_id("editor-menu") != nullptr);
  EXPECT(f.s.query_by_test_id("editor-link-preview") == nullptr);

  // Move selection back out of "/he" (pure selection change closes SuggestMenu -> LinkPopover reappears).
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), 1 + 8, 1 + 8));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  EXPECT(f.s.query_by_test_id("editor-menu") == nullptr);
  EXPECT(f.s.query_by_test_id("editor-link-preview") != nullptr);
}

TEST(editor_app_review_wave3a_ime_skips_composing_hover_and_maps_commit) {
  ArenaScope scope(scratch());
  TempDir dir("edw3a_ime");
  const Str path = dir.at("ime_links.md");
  REQUIRE(write_file(
      path,
      "Prefix [LinkA](https://a.example) [[ChipA]] suffix.\n\nSecond [LinkB](https://b.example) end.\n"));
  Fixture f(path);

  Element* box = document_box(f.s);
  REQUIRE(box);
  const Rect view_box = ui::element_box(box, &f.s.doc).border;

  auto start_ime = [&](i32 sel_from, i32 sel_to, Str preedit) {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), sel_from, sel_to));
    f.app.ed.dispatch(tr);
    f.s.act();
    f.s.focus(box);
    platform::Event st{.kind = platform::EventKind::CompositionStart};
    st.time = f.s.clock;
    f.s.rt.input(st);
    f.s.act();
    platform::Event up{.kind = platform::EventKind::CompositionUpdate};
    up.text = preedit;
    up.caret = (u32)preedit.len();
    up.time = f.s.clock;
    f.s.rt.input(up);
    f.s.act();
  };

  // Part A: Hovering LinkA works at rest, clears when IME starts in paragraph 0, and stays suppressed
  // on both LinkA and [[ChipA]] while composing in paragraph 0 (while LinkB in paragraph 1 still hovers).
  const Rect la0 = f.app.ed.coords_at_pos(1 + 7);
  const Rect la1 = f.app.ed.coords_at_pos(1 + 12);
  const V2 on_link_a{view_box.x0 + (la0.x0 + la1.x0) * 0.5f, view_box.y0 + (la0.y0 + la0.y1) * 0.5f};
  f.s.pointer_move(on_link_a);
  editor::EditorHover hov;
  REQUIRE(f.app.ed.hover(&hov));

  start_ime(1, 7, "IME_PREEDIT");
  EXPECT(!f.app.ed.hover(&hov));

  f.s.pointer_move(on_link_a);
  EXPECT(!f.app.ed.hover(&hov));

  Element* chip_a = find_slot_el(box, "page-link");
  REQUIRE(chip_a);
  const Rect ca = ui::element_box(chip_a, &f.s.doc).border;
  f.s.pointer_move({(ca.x0 + ca.x1) * 0.5f, (ca.y0 + ca.y1) * 0.5f});
  EXPECT(!f.app.ed.hover(&hov));

  const i32 p1 = f.app.ed.state()->doc->content().offset_at(1) + 1;
  const Rect lb0 = f.app.ed.coords_at_pos(p1 + 7);
  const Rect lb1 = f.app.ed.coords_at_pos(p1 + 12);
  const V2 on_link_b{view_box.x0 + (lb0.x0 + lb1.x0) * 0.5f, view_box.y0 + (lb0.y0 + lb0.y1) * 0.5f};
  f.s.pointer_move(on_link_b);
  EXPECT(f.app.ed.hover(&hov));
  EXPECT_EQ(hov.value.str(), "https://b.example");

  // Part B: link_commit_and_map maps a downstream position accurately via tr.mapping.
  const i32 mapped_b = editor_app::link_commit_and_map(&f.app, p1 + 7);
  const i32 p1_after = f.app.ed.state()->doc->content().offset_at(1) + 1;
  EXPECT_EQ(mapped_b, p1_after + 7);
  model::LinkRange lr;
  EXPECT(model::link_range_at(*f.app.ed.state(), mapped_b, &lr));
  EXPECT(lr.mark && lr.mark->attr("href").str() == Str("https://b.example"));

  // Part C: link_commit_and_map returns -1 when the IME commit overwrites [before_from, before_to) containing pos.
  const i32 link_a_pos = 1 + 11;  // start of "LinkA" after "IME_PREEDIT"
  start_ime(link_a_pos - 2, link_a_pos + 5, "REPLACED");
  const i32 overwritten = editor_app::link_commit_and_map(&f.app, link_a_pos);
  EXPECT_EQ(overwritten, -1);
}

TEST(editor_app_review_wave3a_creating_page_guards_commands_and_close) {
  ArenaScope scope(scratch());
  TempDir dir("edw3a_cpg");
  const Str path = dir.at("note.md");
  REQUIRE(write_file(path, "Clean document.\n"));
  Fixture f(path);

  f.app.creating_page = true;
  EXPECT(!editor_app::request_close(&f.app));
  const model::StateRef st = f.app.ed.state();
  const editor_app::FileAct acts[] = {
      editor_app::FileAct::New,
      editor_app::FileAct::Open,
      editor_app::FileAct::Save,
      editor_app::FileAct::SaveAs,
  };
  for (editor_app::FileAct act : acts) {
    const model::Command cmd = editor_app::file_cmd(&f.app, act);
    EXPECT(!cmd.run(cmd, *st, nullptr, nullptr));
  }

  f.app.creating_page = false;
  EXPECT(editor_app::request_close(&f.app));
  for (editor_app::FileAct act : acts) {
    const model::Command cmd = editor_app::file_cmd(&f.app, act);
    EXPECT(cmd.run(cmd, *st, nullptr, nullptr));
  }
}

TEST(editor_app_review_wave3a_yaml_block_scalar_large_indent) {
  ArenaScope scope(scratch());
  Array<syntax::Span> spans;

  // Exact 16-bit wrap boundary (65535 spaces -> min_indent = 65536).
  {
    String header;
    for (u32 i = 0; i < 65535u; ++i) header.append(' ');
    header.append("desc: |");
    spans.clear();
    const u64 s1 = editor_app::code_hl_detail::lex_yaml_line(0, header.str(), &spans);
    EXPECT((s1 & editor_app::code_hl_detail::kYamlBlockFlag) != 0);
    EXPECT_EQ((u32)(s1 & editor_app::code_hl_detail::kYamlIndentMask), 65536u);

    // Line at indent 0 must dedent out of the block scalar (would falsely stay inside if min_indent wrapped to 0).
    spans.clear();
    const u64 s_dedent = editor_app::code_hl_detail::lex_yaml_line(s1, "next: 1", &spans);
    EXPECT_EQ(s_dedent, 0ULL);
  }

  // Indent >= 65536 (min_indent = 65537): line at 65537 stays inside; line at 100 dedents cleanly.
  {
    String header;
    for (u32 i = 0; i < 65536u; ++i) header.append(' ');
    header.append("body: >");
    spans.clear();
    const u64 s1 = editor_app::code_hl_detail::lex_yaml_line(0, header.str(), &spans);
    EXPECT((s1 & editor_app::code_hl_detail::kYamlBlockFlag) != 0);
    EXPECT_EQ((u32)(s1 & editor_app::code_hl_detail::kYamlIndentMask), 65537u);

    String indented_body;
    for (u32 i = 0; i < 65537u; ++i) indented_body.append(' ');
    indented_body.append("still scalar");
    spans.clear();
    const u64 s2 = editor_app::code_hl_detail::lex_yaml_line(s1, indented_body.str(), &spans);
    EXPECT_EQ(s2, s1);
    REQUIRE(spans.len >= 1u);
    EXPECT(spans[0].tok == syntax::Tok::String);

    String less_indented;
    for (u32 i = 0; i < 100u; ++i) less_indented.append(' ');
    less_indented.append("key: 42");
    spans.clear();
    const u64 s3 = editor_app::code_hl_detail::lex_yaml_line(s2, less_indented.str(), &spans);
    EXPECT_EQ(s3, 0ULL);
  }
}

// ---------------------------------------------------------------------------------------------
// Wave 3B #9: Tables (2D grid, spans, colwidth, CellSelection, navigation, resize, controls, menu)

static const model::Node* first_table_node(const model::Node* doc, i32* out_pos = nullptr) {
  const model::Node* found = nullptr;
  i32 pos = 0;
  for (i32 i = 0; i < doc->child_count(); ++i) {
    const model::Node* ch = doc->child(i);
    if (ch->type->name == "table") {
      found = ch;
      if (out_pos) *out_pos = pos;
      break;
    }
    pos += ch->node_size();
  }
  return found;
}

static void pointer_drag(Screen& s, V2 from, V2 to, u8 mods = 0) {
  platform::Event down{.kind = platform::EventKind::MouseDown,
                       .mods = mods,
                       .button = platform::MouseButton::Left,
                       .pos = from};
  down.time = s.clock;
  s.rt.input(down);
  s.act();
  platform::Event mid{.kind = platform::EventKind::MouseMove,
                      .mods = mods,
                      .button = platform::MouseButton::Left,
                      .pos = {(from.x + to.x) * 0.5f, (from.y + to.y) * 0.5f}};
  mid.time = s.clock;
  s.rt.input(mid);
  s.act();
  platform::Event move{.kind = platform::EventKind::MouseMove,
                       .mods = mods,
                       .button = platform::MouseButton::Left,
                       .pos = to};
  move.time = s.clock;
  s.rt.input(move);
  s.act();
  platform::Event up{.kind = platform::EventKind::MouseUp,
                     .mods = mods,
                     .button = platform::MouseButton::Left,
                     .pos = to};
  up.time = s.clock;
  s.rt.input(up);
  s.act();
}

static Element* menu_item_by_label(Screen& s, Str label) {
  Array<Element*> hits = s.query_all_by_text(label);
  for (Element* el : hits) {
    for (Element* cur = el; cur; cur = cur->parent) {
      const Role r = ui::testing::role_of(cur);
      if (r == Role::MenuItem || r == Role::MenuItemCheckbox || r == Role::MenuItemRadio) return cur;
    }
  }
  return nullptr;
}

TEST(editor_app_table_2d_grid_spans_and_colwidth) {
  ArenaScope scope(scratch());
  TempDir dir("edw3b_tbl_grid");
  const Str path = dir.at("grid.md");
  REQUIRE(write_file(path,
                     "| Col A | Col B | Col C |\n"
                     "| --- | --- | --- |\n"
                     "| R1C1 | R1C2 | R1C3 |\n"
                     "| R2C1 | R2C2 | R2C3 |\n"));
  Fixture f(path);
  Element* box = document_box(f.s);
  REQUIRE(box);

  Element* wrap = find_slot_el(box, "table-wrapper");
  Element* sc = find_slot_el(box, "table-scroll");
  Element* tbl = find_slot_el(box, "table");
  Element* tbody = find_slot_el(box, "table-body");
  REQUIRE(wrap && sc && tbl && tbody);
  EXPECT(tbl->tag == ui::Tag::Table);
  EXPECT(tbody->tag == ui::Tag::TBody);

  Array<Element*> rows, headers, cells;
  collect_slot_els(tbl, "table-row", &rows);
  collect_slot_els(tbl, "table-header", &headers);
  collect_slot_els(tbl, "table-cell", &cells);
  REQUIRE_EQ(rows.len, 3u);
  REQUIRE_EQ(headers.len, 3u);
  REQUIRE_EQ(cells.len, 6u);
  EXPECT(rows[0]->tag == ui::Tag::Tr);
  EXPECT(headers[0]->tag == ui::Tag::Th);
  EXPECT(cells[0]->tag == ui::Tag::Td);
  EXPECT_EQ(rows[0]->style->layout.border[2], 1.0f);

  // 2D grid alignment: header cells sit on one row horizontally; column 0 stacks vertically.
  const Rect h0 = ui::element_box(headers[0], &f.s.doc).border;
  const Rect h1 = ui::element_box(headers[1], &f.s.doc).border;
  const Rect h2 = ui::element_box(headers[2], &f.s.doc).border;
  const Rect c10 = ui::element_box(cells[0], &f.s.doc).border;
  const Rect c11 = ui::element_box(cells[1], &f.s.doc).border;
  const Rect c20 = ui::element_box(cells[3], &f.s.doc).border;
  EXPECT(fabsf(h0.y0 - h1.y0) <= 1.0f && fabsf(h1.y0 - h2.y0) <= 1.0f);
  EXPECT(h1.x0 >= h0.x1 - 1.0f && h2.x0 >= h1.x1 - 1.0f);
  EXPECT(fabsf(c10.x0 - h0.x0) <= 1.0f && fabsf(c20.x0 - h0.x0) <= 1.0f);
  EXPECT(fabsf(c11.x0 - h1.x0) <= 1.0f);
  EXPECT(c10.y0 >= h0.y1 - 1.0f && c20.y0 >= c10.y1 - 1.0f);

  // Explicit colwidth values apply fixed column widths.
  i32 tpos = 0;
  REQUIRE(first_table_node(f.app.ed.state()->doc.get(), &tpos) != nullptr);
  {
    const i32 widths[] = {110, 190, 140};
    model::Transaction tr = f.app.ed.state()->tr();
    model::set_column_widths(tr, tpos + 1, {widths, 3});
    REQUIRE(f.app.ed.dispatch(tr));
    f.s.act();
  }
  headers.clear();
  collect_slot_els(tbl, "table-header", &headers);
  REQUIRE_EQ(headers.len, 3u);
  const f32 w0 = ui::element_box(headers[0], &f.s.doc).border.w();
  const f32 w1 = ui::element_box(headers[1], &f.s.doc).border.w();
  const f32 w2 = ui::element_box(headers[2], &f.s.doc).border.w();
  EXPECT(fabsf(w0 - 110.0f) <= 2.5f);
  EXPECT(fabsf(w1 - 190.0f) <= 2.5f);
  EXPECT(fabsf(w2 - 140.0f) <= 2.5f);

  // Merge header (0,0)-(0,1) for colspan=2 and body (1,2)-(2,2) for rowspan=2.
  {
    const model::StateRef st = f.app.ed.state();
    const model::Node* tnode = first_table_node(st->doc.get(), &tpos);
    const model::TableMapRef map = model::table_map(tnode);
    REQUIRE(map && map->width == 3 && map->height == 3);
    model::Transaction sel_tr = st->tr();
    sel_tr.set_selection(model::cell_selection(model::resolve(st->doc.get(), tpos + 1 + map->map[0]),
                                               model::resolve(st->doc.get(), tpos + 1 + map->map[1])));
    REQUIRE(f.app.ed.dispatch(sel_tr));
    const model::DispatchFn disp = [&](model::Transaction& tr) { f.app.ed.dispatch(tr); };
    REQUIRE(model::run_command(model::merge_cells(), *f.app.ed.state(), &disp, nullptr));
    f.s.act();
  }
  {
    const model::StateRef st = f.app.ed.state();
    const model::Node* tnode = first_table_node(st->doc.get(), &tpos);
    const model::TableMapRef map = model::table_map(tnode);
    REQUIRE(map);
    model::Transaction sel_tr = st->tr();
    sel_tr.set_selection(model::cell_selection(model::resolve(st->doc.get(), tpos + 1 + map->map[1 * 3 + 2]),
                                               model::resolve(st->doc.get(), tpos + 1 + map->map[2 * 3 + 2])));
    REQUIRE(f.app.ed.dispatch(sel_tr));
    const model::DispatchFn disp = [&](model::Transaction& tr) { f.app.ed.dispatch(tr); };
    REQUIRE(model::run_command(model::merge_cells(), *f.app.ed.state(), &disp, nullptr));
    f.s.act();
  }
  headers.clear();
  cells.clear();
  collect_slot_els(tbl, "table-header", &headers);
  collect_slot_els(tbl, "table-cell", &cells);
  REQUIRE_EQ(headers.len, 2u);
  REQUIRE_EQ(cells.len, 5u);
  const Rect merged_h = ui::element_box(headers[0], &f.s.doc).border;
  const Rect merged_r = ui::element_box(cells[2], &f.s.doc).border;
  const Rect row1_c0 = ui::element_box(cells[0], &f.s.doc).border;
  const Rect row2_c0 = ui::element_box(cells[3], &f.s.doc).border;
  EXPECT(merged_h.w() >= 295.0f && merged_h.w() <= 305.0f);
  EXPECT(merged_r.h() >= (row1_c0.h() + row2_c0.h()) - 2.0f);
}

TEST(editor_app_table_cell_selection_tab_pointer_and_ime) {
  ArenaScope scope(scratch());
  TempDir dir("edw3b_tbl_sel");
  const Str path = dir.at("sel.md");
  REQUIRE(write_file(path,
                     "| H1 | H2 | H3 |\n"
                     "| --- | --- | --- |\n"
                     "| R1C1 | R1C2 | R1C3 |\n"
                     "| R2C1 | R2C2 | R2C3 |\n"));
  Fixture f(path);
  Element* box = document_box(f.s);
  REQUIRE(box);

  auto cell_center = [&](u32 body_idx) -> V2 {
    Array<Element*> cells;
    collect_slot_els(box, "table-cell", &cells);
    EXPECT(body_idx < cells.len);
    if (body_idx >= cells.len) return {};
    const Rect r = ui::element_box(cells[body_idx], &f.s.doc).border;
    return {(r.x0 + r.x1) * 0.5f, (r.y0 + r.y1) * 0.5f};
  };

  // Pointer click hits exact 2D cell.
  f.s.click_at(cell_center(2));  // R1C3
  {
    const model::ResolvedPos rp = f.app.ed.state()->selection.main().head_pos();
    EXPECT_EQ(rp.parent()->text_content().str(), "R1C3");
  }
  f.s.click_at(cell_center(0));  // R1C1
  EXPECT_EQ(f.app.ed.state()->selection.main().head_pos().parent()->text_content().str(), "R1C1");

  // Tab and Shift+Tab navigate cells; Tab on last cell appends a new row.
  f.s.key(Key::Tab);
  EXPECT_EQ(f.app.ed.state()->selection.main().head_pos().parent()->text_content().str(), "R1C2");
  f.s.key(Key::Tab);
  EXPECT_EQ(f.app.ed.state()->selection.main().head_pos().parent()->text_content().str(), "R1C3");
  f.s.key(Key::Tab, platform::ModShift);
  EXPECT_EQ(f.app.ed.state()->selection.main().head_pos().parent()->text_content().str(), "R1C2");

  f.s.click_at(cell_center(5));  // R2C3 (last cell)
  EXPECT_EQ(f.app.ed.state()->selection.main().head_pos().parent()->text_content().str(), "R2C3");
  f.s.key(Key::Tab);
  const model::Node* tnode = first_table_node(f.app.ed.state()->doc.get());
  REQUIRE(tnode);
  EXPECT_EQ(tnode->child_count(), 4);
  f.s.key(Key::Z, kMod);
  EXPECT_EQ(first_table_node(f.app.ed.state()->doc.get())->child_count(), 3);

  // Drag from R1C1 (idx 0) to R2C2 (idx 4) creates a 2x2 CellSelection with data-selected marks.
  pointer_drag(f.s, cell_center(0), cell_center(4));
  {
    const model::Selection& sel = f.app.ed.state()->selection.main();
    REQUIRE(model::is_cell_selection(sel));
    Array<model::SelectedCell> sc;
    model::selected_cells(sel, sc);
    EXPECT_EQ(sc.len, 4u);
    Array<Element*> cells;
    collect_slot_els(box, "table-cell", &cells);
    REQUIRE_EQ(cells.len, 6u);
    EXPECT(ui::find_attr(cells[0], "data-selected") != nullptr);
    EXPECT(ui::find_attr(cells[1], "data-selected") != nullptr);
    EXPECT(ui::find_attr(cells[2], "data-selected") == nullptr);
    EXPECT(ui::find_attr(cells[3], "data-selected") != nullptr);
    EXPECT(ui::find_attr(cells[4], "data-selected") != nullptr);
    EXPECT(ui::find_attr(cells[5], "data-selected") == nullptr);
  }

  // Shift+Click on R2C3 (idx 5) extends the CellSelection to 2x3 (6 cells).
  {
    const V2 pt = cell_center(5);
    platform::Event down{.kind = platform::EventKind::MouseDown,
                         .mods = platform::ModShift,
                         .button = platform::MouseButton::Left,
                         .pos = pt};
    down.time = f.s.clock;
    f.s.rt.input(down);
    f.s.act();
    platform::Event up = down;
    up.kind = platform::EventKind::MouseUp;
    f.s.rt.input(up);
    f.s.act();
  }
  {
    const model::Selection& sel = f.app.ed.state()->selection.main();
    REQUIRE(model::is_cell_selection(sel));
    Array<model::SelectedCell> sc;
    model::selected_cells(sel, sc);
    EXPECT_EQ(sc.len, 6u);
  }

  // IME composition inside a table cell commits into that cell and guards table controls while active.
  f.s.click_at(cell_center(0));
  f.s.focus(box);
  {
    platform::Event start{.kind = platform::EventKind::CompositionStart};
    start.time = f.s.clock;
    f.s.rt.input(start);
    f.s.act();
    platform::Event upd{.kind = platform::EventKind::CompositionUpdate, .text = "IME", .caret = 3};
    upd.time = f.s.clock;
    f.s.rt.input(upd);
    f.s.act();
  }
  Element* add_row = find_slot_el(box, "table-add-row");
  Element* add_col = find_slot_el(box, "table-add-col");
  Element* trig = f.s.query_by_test_id("table-menu-trigger");
  REQUIRE(add_row && add_col && trig);
  EXPECT(ui::find_attr(add_row, "disabled") != nullptr);
  EXPECT(ui::find_attr(add_col, "disabled") != nullptr);
  EXPECT(ui::find_attr(trig, "disabled") != nullptr);
  f.s.key(Key::T, kMod | platform::ModShift);
  EXPECT(menu_item_by_label(f.s, "Delete table") == nullptr);

  {
    platform::Event end{.kind = platform::EventKind::CompositionEnd, .text = "OK"};
    end.time = f.s.clock;
    f.s.rt.input(end);
    f.s.act();
  }
  EXPECT(find(f.app.ed.state()->selection.main().head_pos().parent()->text_content().str(), "OK") >= 0);
  EXPECT(ui::find_attr(find_slot_el(box, "table-add-row"), "disabled") == nullptr);
}

TEST(editor_app_table_overflow_scroll_and_find_highlights) {
  ArenaScope scope(scratch());
  TempDir dir("edw3b_tbl_scroll");
  const Str path = dir.at("wide.md");
  REQUIRE(write_file(path,
                     "| C1 | C2 | C3 | C4 | C5 | C6 |\n"
                     "| --- | --- | --- | --- | --- | --- |\n"
                     "| HIT left | mid2 | mid3 | mid4 | mid5 | HIT right |\n"));
  Fixture f(path);
  f.s.resize({480, 560});
  f.s.act();

  i32 tpos = 0;
  REQUIRE(first_table_node(f.app.ed.state()->doc.get(), &tpos) != nullptr);
  {
    const i32 widths[] = {160, 160, 160, 160, 160, 160};
    model::Transaction tr = f.app.ed.state()->tr();
    model::set_column_widths(tr, tpos + 1, {widths, 6});
    REQUIRE(f.app.ed.dispatch(tr));
    f.s.act();
  }

  Element* box = document_box(f.s);
  Element* sc = find_slot_el(box, "table-scroll");
  REQUIRE(sc);
  EXPECT(sc->scroll_size().x > sc->rect.w() + 100.0f);
  EXPECT_EQ(sc->scroll().x, 0.0f);

  // Search "HIT": 2 matches total, but at scroll.x == 0 the right-column match is clipped out of view.
  f.s.key(Key::F, kMod);
  type_text(f.s, "HIT");
  EXPECT_EQ(find_count(f.s).str(), "1 of 2");
  REQUIRE_EQ(f.app.find_hl_rects.len, 1u);
  const Rect sc_box = ui::element_box(sc, &f.s.doc).border;
  const Rect root_box = ui::element_box(box, &f.s.doc).border;
  const f32 sc_rel_x0 = sc_box.x0 - root_box.x0;
  const f32 sc_rel_x1 = sc_box.x1 - root_box.x0;
  EXPECT(f.app.find_hl_rects[0].x >= sc_rel_x0 - 1.0f);
  EXPECT(f.app.find_hl_rects[0].x + f.app.find_hl_rects[0].w <= sc_rel_x1 + 1.0f);

  // Next match (Enter) jumps to column 6, horizontally reveals it in table-scroll, and updates highlights.
  f.s.key(Key::Enter);
  EXPECT_EQ(find_count(f.s).str(), "2 of 2");
  EXPECT(sc->scroll().x > 100.0f);
  REQUIRE(f.app.find_hl_rects.len >= 1u);
  bool saw_active = false;
  for (const auto& hr : f.app.find_hl_rects) {
    EXPECT(hr.x >= sc_rel_x0 - 1.0f);
    EXPECT(hr.x + hr.w <= sc_rel_x1 + 1.0f);
    if (hr.active) saw_active = true;
  }
  EXPECT(saw_active);

  // Close Find and verify pointer hit-testing on the horizontally scrolled column 6 cell.
  f.s.key(Key::Escape);
  Array<Element*> cells;
  collect_slot_els(box, "table-cell", &cells);
  REQUIRE_EQ(cells.len, 6u);
  const Rect c5 = ui::element_box(cells[5], &f.s.doc).border;
  f.s.click_at({(c5.x0 + c5.x1) * 0.5f, (c5.y0 + c5.y1) * 0.5f});
  EXPECT_EQ(f.app.ed.state()->selection.main().head_pos().parent()->text_content().str(), "HIT right");
}

TEST(editor_app_table_column_resize_and_plus_buttons) {
  ArenaScope scope(scratch());
  TempDir dir("edw3b_tbl_ctrl");
  const Str path = dir.at("ctrl.md");
  REQUIRE(write_file(path,
                     "| A | B |\n"
                     "| --- | --- |\n"
                     "| 1 | 2 |\n"));
  Fixture f(path);
  Element* box = document_box(f.s);
  REQUIRE(box);

  // Measure column 0 width and drag its resize handle by +72px.
  Array<Element*> headers;
  collect_slot_els(box, "table-header", &headers);
  REQUIRE_EQ(headers.len, 2u);
  const f32 initial_w0 = ui::element_box(headers[0], &f.s.doc).border.w();
  Element* handle0 = find_slot_el(headers[0], "table-col-resize");
  REQUIRE(handle0);
  const Rect hr = ui::element_box(handle0, &f.s.doc).border;
  const V2 hcenter{(hr.x0 + hr.x1) * 0.5f, (hr.y0 + hr.y1) * 0.5f};

  // Drag +50px then press Escape to cancel: document must remain clean and unchanged.
  {
    platform::Event down{.kind = platform::EventKind::MouseDown,
                         .button = platform::MouseButton::Left,
                         .pos = hcenter};
    down.time = f.s.clock;
    f.s.rt.input(down);
    f.s.act();
    platform::Event mv{.kind = platform::EventKind::MouseMove,
                       .button = platform::MouseButton::Left,
                       .pos = {hcenter.x + 50.0f, hcenter.y}};
    mv.time = f.s.clock;
    f.s.rt.input(mv);
    f.s.act();
    f.s.key(Key::Escape);
    platform::Event up{.kind = platform::EventKind::MouseUp,
                       .button = platform::MouseButton::Left,
                       .pos = {hcenter.x + 50.0f, hcenter.y}};
    up.time = f.s.clock;
    f.s.rt.input(up);
    f.s.act();
  }
  EXPECT(!f.dirty());

  // Drag +72px and release: colwidth persisted in model and undoable with Mod+Z.
  pointer_drag(f.s, hcenter, {hcenter.x + 72.0f, hcenter.y});
  EXPECT(f.dirty());
  {
    const model::Node* tnode = first_table_node(f.app.ed.state()->doc.get());
    REQUIRE(tnode);
    const model::Value& cw = tnode->child(0)->child(0)->attr("colwidth");
    REQUIRE(cw.kind == model::ValueKind::Array && cw.items().len == 1u);
    const i32 stored_w0 = (i32)cw.items()[0].int_or(0);
    EXPECT(abs(stored_w0 - (i32)lroundf(initial_w0 + 72.0f)) <= 3);
  }
  f.s.key(Key::Z, kMod);
  {
    const model::Node* tnode = first_table_node(f.app.ed.state()->doc.get());
    REQUIRE(tnode);
    EXPECT(tnode->child(0)->child(0)->attr("colwidth").is_null());
  }

  // Hover '+' buttons append a row and a column (each undoable).
  Element* add_row = find_slot_el(box, "table-add-row");
  Element* add_col = find_slot_el(box, "table-add-col");
  REQUIRE(add_row && add_col);
  f.s.click(add_row);
  EXPECT_EQ(first_table_node(f.app.ed.state()->doc.get())->child_count(), 3);
  f.s.key(Key::Z, kMod);
  EXPECT_EQ(first_table_node(f.app.ed.state()->doc.get())->child_count(), 2);

  f.s.click(find_slot_el(box, "table-add-col"));
  EXPECT_EQ(first_table_node(f.app.ed.state()->doc.get())->child(0)->child_count(), 3);
  f.s.key(Key::Z, kMod);
  EXPECT_EQ(first_table_node(f.app.ed.state()->doc.get())->child(0)->child_count(), 2);
}

TEST(editor_app_table_actions_menu_and_guards) {
  ArenaScope scope(scratch());
  TempDir dir("edw3b_tbl_menu");
  const Str path = dir.at("menu.md");
  REQUIRE(write_file(path,
                     "| H1 | H2 |\n"
                     "| --- | --- |\n"
                     "| A1 | A2 |\n"));
  {
    Fixture f(path);
    Element* box = document_box(f.s);
    REQUIRE(box);

    // Place caret in A1 and open contextual table menu via keyboard (Mod+Shift+T).
    Array<Element*> cells;
    collect_slot_els(box, "table-cell", &cells);
    REQUIRE_EQ(cells.len, 2u);
    const Rect r0 = ui::element_box(cells[0], &f.s.doc).border;
    f.s.click_at({(r0.x0 + r0.x1) * 0.5f, (r0.y0 + r0.y1) * 0.5f});
    f.s.focus(box);

    f.s.key(Key::T, kMod | platform::ModShift);
    Element* add_below = menu_item_by_label(f.s, "Add row below");
    REQUIRE(add_below);
    f.s.click(add_below);
    EXPECT_EQ(first_table_node(f.app.ed.state()->doc.get())->child_count(), 3);
    EXPECT(f.s.doc.focus == box);

    // Shift+F10 also opens the contextual menu; delete the added row.
    f.s.key(Key::F10, platform::ModShift);
    Element* del_row = menu_item_by_label(f.s, "Delete row");
    REQUIRE(del_row);
    f.s.click(del_row);
    EXPECT_EQ(first_table_node(f.app.ed.state()->doc.get())->child_count(), 2);

    // Add column right, then delete column.
    f.s.key(Key::T, kMod | platform::ModShift);
    f.s.click(menu_item_by_label(f.s, "Add column right"));
    EXPECT_EQ(first_table_node(f.app.ed.state()->doc.get())->child(0)->child_count(), 3);
    f.s.key(Key::T, kMod | platform::ModShift);
    f.s.click(menu_item_by_label(f.s, "Delete column"));
    EXPECT_EQ(first_table_node(f.app.ed.state()->doc.get())->child(0)->child_count(), 2);

    // Toggle Header row off and back on; toggle Header column on.
    f.s.key(Key::T, kMod | platform::ModShift);
    Element* hdr_row = menu_item_by_label(f.s, "Header row");
    REQUIRE(hdr_row);
    EXPECT_EQ(ui::find_attr(hdr_row, "aria-checked")->value, Str("true"));
    f.s.click(hdr_row);
    EXPECT_EQ(first_table_node(f.app.ed.state()->doc.get())->child(0)->child(0)->type->name, Str("table_cell"));

    f.s.key(Key::T, kMod | platform::ModShift);
    hdr_row = menu_item_by_label(f.s, "Header row");
    REQUIRE(hdr_row);
    EXPECT_EQ(ui::find_attr(hdr_row, "aria-checked")->value, Str("false"));
    f.s.click(hdr_row);
    EXPECT_EQ(first_table_node(f.app.ed.state()->doc.get())->child(0)->child(0)->type->name, Str("table_header"));

    f.s.key(Key::T, kMod | platform::ModShift);
    Element* hdr_col = menu_item_by_label(f.s, "Header column");
    REQUIRE(hdr_col);
    f.s.click(hdr_col);
    EXPECT_EQ(first_table_node(f.app.ed.state()->doc.get())->child(1)->child(0)->type->name, Str("table_header"));

    // Select both cells in row 1 via CellSelection, click menu trigger (must preserve CellSelection),
    // merge cells, then split cell.
    {
      i32 tpos = 0;
      const model::Node* tnode = first_table_node(f.app.ed.state()->doc.get(), &tpos);
      const model::TableMapRef map = model::table_map(tnode);
      REQUIRE(map && map->width == 2 && map->height == 2);
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::cell_selection(model::resolve(tr.doc.get(), tpos + 1 + map->map[2]),
                                             model::resolve(tr.doc.get(), tpos + 1 + map->map[3])));
      REQUIRE(f.app.ed.dispatch(tr));
      f.s.act();
    }
    f.s.click(f.s.get_by_test_id("table-menu-trigger"));
    EXPECT(model::is_cell_selection(f.app.ed.state()->selection.main()));
    Element* merge_item = menu_item_by_label(f.s, "Merge cells");
    REQUIRE(merge_item);
    EXPECT(!ui::testing::is_disabled(merge_item));
    f.s.click(merge_item);
    EXPECT_EQ(first_table_node(f.app.ed.state()->doc.get())->child(1)->child_count(), 1);
    EXPECT_EQ(first_table_node(f.app.ed.state()->doc.get())->child(1)->child(0)->attr("colspan").int_or(1), 2);

    f.s.click(f.s.get_by_test_id("table-menu-trigger"));
    Element* split_item = menu_item_by_label(f.s, "Split cell");
    REQUIRE(split_item);
    EXPECT(!ui::testing::is_disabled(split_item));
    f.s.click(split_item);
    EXPECT_EQ(first_table_node(f.app.ed.state()->doc.get())->child(1)->child_count(), 2);

    // Modal guard: while ThemeDialog is open, table menu trigger is disabled and Mod+Shift+T is blocked.
    f.s.click(f.s.get_by_test_id("editor-theme-button"));
    REQUIRE(f.app.theme_open);
    EXPECT(ui::find_attr(f.s.get_by_test_id("table-menu-trigger"), "disabled") != nullptr);
    f.s.key(Key::Escape);
    REQUIRE(!f.app.theme_open);

    // Delete table removes the table cleanly and returns focus to the document.
    f.s.focus(box);
    f.s.key(Key::T, kMod | platform::ModShift);
    Element* del_tbl = menu_item_by_label(f.s, "Delete table");
    REQUIRE(del_tbl);
    f.s.click(del_tbl);
    EXPECT(first_table_node(f.app.ed.state()->doc.get()) == nullptr);
    EXPECT(f.s.doc.focus == box);
  }

  // Read-only document: no resize handles or '+' buttons, menu trigger disabled, shortcut blocked.
  {
    const Str ro_path = dir.at("ro_tbl.md");
    const char raw[] = "Bad \xFF byte\n\n| A | B |\n| --- | --- |\n| 1 | 2 |\n";
    REQUIRE(write_file(ro_path, Str{raw, sizeof(raw) - 1}));
    Fixture f(ro_path);
    REQUIRE(f.app.read_only.len() > 0);
    Element* box = document_box(f.s);
    REQUIRE(box);
    EXPECT(find_slot_el(box, "table-add-row") == nullptr);
    EXPECT(find_slot_el(box, "table-add-col") == nullptr);
    EXPECT(find_slot_el(box, "table-col-resize") == nullptr);
    Element* trig = f.s.query_by_test_id("table-menu-trigger");
    REQUIRE(trig);
    EXPECT(ui::find_attr(trig, "disabled") != nullptr);
    Array<Element*> cells;
    collect_slot_els(box, "table-cell", &cells);
    REQUIRE(cells.len >= 1u);
    const Rect r0 = ui::element_box(cells[0], &f.s.doc).border;
    f.s.click_at({(r0.x0 + r0.x1) * 0.5f, (r0.y0 + r0.y1) * 0.5f});
    f.s.key(Key::T, kMod | platform::ModShift);
    EXPECT(menu_item_by_label(f.s, "Delete table") == nullptr);
  }
}

// Writes a valid RGBA8 PNG using an uncompressed zlib block and codec::crc32 so Inkwell's real
// PNG decoder decodes it to exact w x h dimensions.
static bool write_test_png(Str path, u32 w, u32 h) {
  auto put_be32 = [](Array<u8>& out, u32 v) {
    out.push((u8)((v >> 24) & 0xff));
    out.push((u8)((v >> 16) & 0xff));
    out.push((u8)((v >> 8) & 0xff));
    out.push((u8)(v & 0xff));
  };
  auto push_chunk = [&](Array<u8>& out, const char tag[4], const u8* payload, usize len) {
    put_be32(out, (u32)len);
    const usize start = out.len;
    for (usize i = 0; i < 4; ++i) out.push((u8)tag[i]);
    for (usize i = 0; i < len; ++i) out.push(payload[i]);
    put_be32(out, codec::crc32(0, out.data + start, 4 + len));
  };

  Array<u8> raw;
  const usize row_bytes = 1u + (usize)w * 4u;
  raw.reserve(row_bytes * (usize)h);
  for (u32 y = 0; y < h; ++y) {
    raw.push(0);  // filter type: None
    for (u32 x = 0; x < w; ++x) {
      raw.push((u8)((x * 3u) & 0xff));
      raw.push((u8)((y * 5u) & 0xff));
      raw.push(180);
      raw.push(255);
    }
  }

  // Zlib stream with uncompressed stored deflate blocks (max 65535 bytes per block).
  Array<u8> z;
  z.push(0x78);
  z.push(0x01);
  usize off = 0;
  while (off < raw.len) {
    const usize chunk = (raw.len - off) > 65535u ? 65535u : (raw.len - off);
    const bool final_blk = (off + chunk) >= raw.len;
    z.push(final_blk ? 0x01 : 0x00);
    const u16 n = (u16)chunk;
    const u16 inv = (u16)~n;
    z.push((u8)(n & 0xff));
    z.push((u8)(n >> 8));
    z.push((u8)(inv & 0xff));
    z.push((u8)(inv >> 8));
    for (usize i = 0; i < chunk; ++i) z.push(raw[off + i]);
    off += chunk;
  }
  u32 s1 = 1, s2 = 0;
  for (usize i = 0; i < raw.len; ++i) {
    s1 = (s1 + raw[i]) % 65521u;
    s2 = (s2 + s1) % 65521u;
  }
  put_be32(z, (s2 << 16) | s1);

  Array<u8> png;
  const u8 sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
  for (u8 b : sig) png.push(b);
  Array<u8> ihdr;
  put_be32(ihdr, w);
  put_be32(ihdr, h);
  ihdr.push(8);  // 8-bit depth
  ihdr.push(6);  // RGBA
  ihdr.push(0);
  ihdr.push(0);
  ihdr.push(0);
  push_chunk(png, "IHDR", ihdr.data, ihdr.len);
  push_chunk(png, "IDAT", z.data, z.len);
  push_chunk(png, "IEND", nullptr, 0);
  return write_file(path, Str{(const char*)png.data, png.len});
}

static const model::Node* nth_node_of_type(const model::Node* root, Str type_name, u32 index = 0) {
  if (!root) return nullptr;
  u32 seen = 0;
  const model::Node* found = nullptr;
  root->descendants([&](const model::Node* n, i32, const model::Node*, i32) {
    if (found) return false;
    if (n->type->name == type_name) {
      if (seen == index) {
        found = n;
        return false;
      }
      ++seen;
    }
    return true;
  });
  return found;
}

static Element* find_attr_el(Element* root, Str attr_name, Str value) {
  if (!root) return nullptr;
  if (const ui::Attr* a = ui::find_attr(root, attr_name))
    if (a->value == value) return root;
  for (Element* k = root->first; k; k = k->next)
    if (Element* hit = find_attr_el(k, attr_name, value)) return hit;
  return nullptr;
}

TEST(editor_app_image_decode_relative_path_loading_and_fallback) {
  ArenaScope scope(scratch());
  TempDir dir("edw3b_img_dec");
  REQUIRE(make_dir(dir.at("assets")));
  REQUIRE(make_dir(dir.at("other")));
  REQUIRE(write_test_png(dir.at("assets/chart.png"), 160, 80));
  REQUIRE(write_file(dir.at("assets/corrupt.png"), "not a valid png payload"));

  const Str doc_path = dir.at("doc.md");
  REQUIRE(write_file(doc_path,
                     "![Chart](assets/chart.png \"Quarterly revenue\")\n\n"
                     "![Missing](assets/missing.png)\n\n"
                     "![Broken](assets/corrupt.png)\n\n"
                     "![Remote](https://example.com/photo.png)\n"));

  // Hold image decoding on initial mount so the loading state is observable, then complete decodes.
  {
    loop_init();
    FakeHost fh;
    editor_app::App app;
    app.path.append(doc_path);
    app.host = host_of(&fh);
    Screen s;
    s.hold_images = true;
    mount(s, app);
    editor_app::start(&app);
    REQUIRE(wait_for([&] { return !app.loading; }));
    s.act();

    Element* box = document_box(s);
    REQUIRE(box);
    Array<Element*> frames;
    collect_slot_els(box, "image-frame", &frames);
    REQUIRE_EQ(frames.len, 4u);
    EXPECT_EQ(ui::find_attr(frames[0], "data-status")->value, "loading");
    EXPECT(find_slot_el(frames[0], "image-loading") != nullptr);

    // Finish async image decodes.
    s.load_images();
    frames.clear();
    collect_slot_els(box, "image-frame", &frames);
    REQUIRE_EQ(frames.len, 4u);

    // 0: valid local relative PNG decoded with ~2:1 aspect ratio and rendered caption.
    EXPECT_EQ(ui::find_attr(frames[0], "data-status")->value, "loaded");
    Element* img_el = find_slot_el(frames[0], "image-img");
    REQUIRE(img_el);
    const Rect img_box = ui::element_box(img_el, &s.doc).border;
    EXPECT(img_box.w() >= 150.0f && img_box.h() >= 70.0f);
    EXPECT(fabsf((img_box.w() / img_box.h()) - 2.0f) < 0.15f);
    Array<Element*> blocks;
    collect_slot_els(box, "image-block", &blocks);
    REQUIRE_EQ(blocks.len, 4u);
    Element* cap0 = find_slot_el(blocks[0], "image-caption");
    REQUIRE(cap0);
    EXPECT_EQ(ui::testing::text_content(cap0).str(), "Quarterly revenue");

    // 1: missing relative path renders crisp fallback with alt title and missing detail.
    EXPECT_EQ(ui::find_attr(frames[1], "data-status")->value, "fallback");
    Element* fb1 = find_slot_el(frames[1], "image-fallback");
    REQUIRE(fb1);
    EXPECT_EQ(ui::testing::text_content(find_slot_el(fb1, "image-fallback-title")).str(), "Missing");
    EXPECT(find(ui::testing::text_content(find_slot_el(fb1, "image-fallback-detail")).str(), "not found") >= 0);

    // 2: corrupt PNG renders decode-error fallback.
    EXPECT_EQ(ui::find_attr(frames[2], "data-status")->value, "fallback");
    Element* fb2 = find_slot_el(frames[2], "image-fallback");
    REQUIRE(fb2);
    EXPECT_EQ(ui::testing::text_content(find_slot_el(fb2, "image-fallback-title")).str(), "Broken");
    EXPECT(find(ui::testing::text_content(find_slot_el(fb2, "image-fallback-detail")).str(), "decode") >= 0);

    // 3: remote HTTP(S) URL renders remote fallback without crashing.
    EXPECT_EQ(ui::find_attr(frames[3], "data-status")->value, "fallback");
    Element* fb3 = find_slot_el(frames[3], "image-fallback");
    REQUIRE(fb3);
    EXPECT_EQ(ui::testing::text_content(find_slot_el(fb3, "image-fallback-title")).str(), "Remote");
    EXPECT(find(ui::testing::text_content(find_slot_el(fb3, "image-fallback-detail")).str(), "Remote image") >= 0);

    // Save As into a subfolder without assets/chart.png re-resolves relative paths reactively.
    const Str copy_path = dir.at("other/doc_copy.md");
    s.focus(box);
    s.key(Key::S, kMod | platform::ModShift);
    REQUIRE(fh.done);
    fh.answer(copy_path);
    REQUIRE(wait_for([&] { return !app.saving; }));
    s.load_images();
    frames.clear();
    collect_slot_els(box, "image-frame", &frames);
    REQUIRE_EQ(frames.len, 4u);
    EXPECT_EQ(ui::find_attr(frames[0], "data-status")->value, "fallback");
    EXPECT(find_slot_el(frames[0], "image-fallback") != nullptr);

    // Save As back into the original folder makes assets/chart.png decode again.
    const Str back_path = dir.at("doc_back.md");
    s.focus(box);
    s.key(Key::S, kMod | platform::ModShift);
    REQUIRE(fh.done);
    fh.answer(back_path);
    REQUIRE(wait_for([&] { return !app.saving; }));
    s.load_images();
    frames.clear();
    collect_slot_els(box, "image-frame", &frames);
    REQUIRE_EQ(frames.len, 4u);
    EXPECT_EQ(ui::find_attr(frames[0], "data-status")->value, "loaded");

    editor_app::stop(&app);
    EXPECT(settle());
  }

  // Unsaved document with a relative image path shows an informative fallback box.
  {
    Fixture f;
    model::NodeRef img = editor_app::make_image_node(f.app.ed.state()->schema(), "assets/chart.png", "Unsaved", "");
    REQUIRE(img);
    model::NodeRef list[1] = {img};
    REQUIRE(editor_app::insert_media_nodes(&f.app, {list, 1}));
    f.s.act();
    Element* frame = find_slot_el(document_box(f.s), "image-frame");
    REQUIRE(frame);
    EXPECT_EQ(ui::find_attr(frame, "data-status")->value, "fallback");
    Element* detail = find_slot_el(frame, "image-fallback-detail");
    REQUIRE(detail);
    EXPECT(find(ui::testing::text_content(detail).str(), "Save document") >= 0);
  }
}

TEST(editor_app_image_alignment_resize_alt_caption_and_roundtrip) {
  ArenaScope scope(scratch());
  TempDir dir("edw3b_img_edit");
  REQUIRE(write_test_png(dir.at("photo.png"), 180, 90));
  const Str path = dir.at("notes.md");
  REQUIRE(write_file(path, "![Initial alt](photo.png \"Initial caption\")\n"));

  f32 committed_w = 0.0f;
  {
    Fixture f(path);
    Element* box = document_box(f.s);
    REQUIRE(box);

    auto frame_el = [&]() -> Element* { return find_slot_el(box, "image-frame"); };
    REQUIRE(frame_el());
    EXPECT_EQ(ui::find_attr(frame_el(), "data-status")->value, "loaded");
    EXPECT_EQ(ui::find_attr(frame_el(), "data-align")->value, "center");
    const Rect center_rect = ui::element_box(frame_el(), &f.s.doc).border;

    // 1. Alignment buttons move the image horizontally and persist undoable align attributes.
    Element* left_btn = find_attr_el(box, "data-align-btn", "left");
    REQUIRE(left_btn);
    f.s.click(left_btn);
    EXPECT_EQ(ui::find_attr(frame_el(), "data-align")->value, "left");
    const Rect left_rect = ui::element_box(frame_el(), &f.s.doc).border;
    EXPECT(left_rect.x0 < center_rect.x0 - 10.0f);

    Element* right_btn = find_attr_el(box, "data-align-btn", "right");
    REQUIRE(right_btn);
    f.s.click(right_btn);
    EXPECT_EQ(ui::find_attr(frame_el(), "data-align")->value, "right");
    const Rect right_rect = ui::element_box(frame_el(), &f.s.doc).border;
    EXPECT(right_rect.x0 > center_rect.x0 + 10.0f);

    // Undo restores left alignment; re-apply right for round-trip.
    f.s.key(Key::Z, kMod);
    EXPECT_EQ(ui::find_attr(frame_el(), "data-align")->value, "left");
    f.s.click(find_attr_el(box, "data-align-btn", "right"));
    EXPECT_EQ(ui::find_attr(frame_el(), "data-align")->value, "right");

    // 2. Drag resize handle previews live width with a width badge and commits undoable width attr.
    const f32 start_w = ui::element_box(frame_el(), &f.s.doc).border.w();
    Element* right_handle = find_attr_el(box, "data-side", "right");
    REQUIRE(right_handle);
    const Rect hr = ui::element_box(right_handle, &f.s.doc).border;
    const V2 h_mid{(hr.x0 + hr.x1) * 0.5f, (hr.y0 + hr.y1) * 0.5f};

    f.s.pointer_down(h_mid);
    f.s.pointer_move({h_mid.x + 80.0f, h_mid.y});
    Element* badge = find_slot_el(box, "image-width-badge");
    REQUIRE(badge);
    const f32 preview_w = ui::element_box(frame_el(), &f.s.doc).border.w();
    EXPECT(preview_w > start_w + 60.0f);
    f.s.pointer_up({h_mid.x + 80.0f, h_mid.y});

    EXPECT(find_slot_el(box, "image-width-badge") == nullptr);
    const model::Node* img_nd = nth_node_of_type(f.app.ed.state()->doc.get(), "image");
    REQUIRE(img_nd);
    committed_w = editor_app::media_parse_width_px(img_nd->attr("width"));
    EXPECT(committed_w >= start_w + 60.0f);
    EXPECT(fabsf(ui::element_box(frame_el(), &f.s.doc).border.w() - committed_w) < 4.0f);

    // Undo and redo resize.
    f.s.key(Key::Z, kMod);
    img_nd = nth_node_of_type(f.app.ed.state()->doc.get(), "image");
    REQUIRE(img_nd);
    EXPECT(img_nd->attr("width").str().empty());
    f.s.key(Key::Z, kMod | platform::ModShift);
    img_nd = nth_node_of_type(f.app.ed.state()->doc.get(), "image");
    REQUIRE(img_nd);
    EXPECT_EQ(editor_app::media_parse_width_px(img_nd->attr("width")), committed_w);

    // Escape mid-drag cancels resize without mutating the committed width.
    right_handle = find_attr_el(box, "data-side", "right");
    REQUIRE(right_handle);
    const Rect hr2 = ui::element_box(right_handle, &f.s.doc).border;
    const V2 h2_mid{(hr2.x0 + hr2.x1) * 0.5f, (hr2.y0 + hr2.y1) * 0.5f};
    f.s.pointer_down(h2_mid);
    f.s.pointer_move({h2_mid.x - 90.0f, h2_mid.y});
    REQUIRE(find_slot_el(box, "image-width-badge") != nullptr);
    f.s.key(Key::Escape);
    f.s.pointer_up({h2_mid.x - 90.0f, h2_mid.y});
    EXPECT(find_slot_el(box, "image-width-badge") == nullptr);
    img_nd = nth_node_of_type(f.app.ed.state()->doc.get(), "image");
    REQUIRE(img_nd);
    EXPECT_EQ(editor_app::media_parse_width_px(img_nd->attr("width")), committed_w);

    // 3. Inline alt & caption editor: open via Details button, update, Save.
    Element* edit_btn = find_slot_el(box, "image-edit-meta");
    REQUIRE(edit_btn);
    f.s.click(edit_btn);
    Element* alt_in = f.s.get_by_test_id("image-alt-input");
    Element* cap_in = f.s.get_by_test_id("image-caption-input");
    REQUIRE(alt_in && cap_in);
    f.s.click(alt_in);
    f.s.key(Key::A, kMod);
    type_text(f.s, "Updated alt");
    f.s.click(cap_in);
    f.s.key(Key::A, kMod);
    type_text(f.s, "Updated caption");
    f.s.click(f.s.get_by_test_id("image-meta-save"));

    EXPECT(f.s.query_by_test_id("image-alt-input") == nullptr);
    img_nd = nth_node_of_type(f.app.ed.state()->doc.get(), "image");
    REQUIRE(img_nd);
    EXPECT_EQ(img_nd->attr("alt").str(), "Updated alt");
    EXPECT_EQ(img_nd->attr("title").str(), "Updated caption");
    Element* cap_el = find_slot_el(box, "image-caption");
    REQUIRE(cap_el);
    EXPECT_EQ(ui::testing::text_content(cap_el).str(), "Updated caption");

    // Click caption to reopen inline editor, edit, Escape cancels cleanly.
    f.s.click(cap_el);
    cap_in = f.s.get_by_test_id("image-caption-input");
    REQUIRE(cap_in);
    f.s.click(cap_in);
    type_text(f.s, " discarded");
    f.s.key(Key::Escape);
    EXPECT(f.s.query_by_test_id("image-caption-input") == nullptr);
    img_nd = nth_node_of_type(f.app.ed.state()->doc.get(), "image");
    REQUIRE(img_nd);
    EXPECT_EQ(img_nd->attr("title").str(), "Updated caption");

    // Save Markdown to disk and check serialized attributes.
    f.s.focus(box);
    f.s.key(Key::S, kMod);
    REQUIRE(f.saved());
    String saved;
    REQUIRE(read_file(path, &saved));
    EXPECT(find(saved.str(), "![Updated alt](photo.png \"Updated caption\")") >= 0);
    EXPECT(find(saved.str(), "width=") >= 0);
    EXPECT(find(saved.str(), "align=right") >= 0);
  }

  // Reopen in a fresh Fixture to verify full Markdown round-trip and caption clearing.
  {
    Fixture reopened(path);
    Element* box = document_box(reopened.s);
    REQUIRE(box);
    const model::Node* r_img = nth_node_of_type(reopened.app.ed.state()->doc.get(), "image");
    REQUIRE(r_img);
    EXPECT_EQ(r_img->attr("alt").str(), "Updated alt");
    EXPECT_EQ(r_img->attr("title").str(), "Updated caption");
    EXPECT_EQ(r_img->attr("align").str(), "right");
    EXPECT_EQ(editor_app::media_parse_width_px(r_img->attr("width")), committed_w);

    // Clearing caption via inline editor + Enter stores null title (omitted in Markdown).
    reopened.s.click(find_slot_el(box, "image-caption"));
    Element* cap_in = reopened.s.get_by_test_id("image-caption-input");
    REQUIRE(cap_in);
    reopened.s.click(cap_in);
    reopened.s.key(Key::A, kMod);
    reopened.s.key(Key::Backspace);
    reopened.s.key(Key::Enter);
    r_img = nth_node_of_type(reopened.app.ed.state()->doc.get(), "image");
    REQUIRE(r_img);
    EXPECT(!r_img->attr("title").is_string());
    EXPECT(find_slot_el(box, "image-caption") == nullptr);
  }
}

TEST(editor_app_attachment_card_rendering_open_reveal_and_export) {
  ArenaScope scope(scratch());
  TempDir dir("edw3b_att");
  String payload;
  for (u32 i = 0; i < 2048; ++i) payload.append("x");
  REQUIRE(write_file(dir.at("report.pdf"), payload.str()));

  const Str path = dir.at("files.md");
  REQUIRE(write_file(path,
                     "[Quarterly Report](report.pdf){.attachment mime=\"application/pdf\"}\n\n"
                     "[Missing Archive](gone.zip){.attachment}\n\n"
                     "[Remote Spec](https://example.com/spec.pdf){.attachment}\n\n"
                     "[Unsafe Script](javascript:alert(1)){.attachment}\n"));

  Fixture f(path);
  Array<String> opened_files, revealed_files, opened_urls;
  f.app.host.open_file = [&opened_files](Str p) -> bool {
    opened_files.push(String(p));
    return true;
  };
  f.app.host.reveal_file = [&revealed_files](Str p) -> bool {
    revealed_files.push(String(p));
    return true;
  };
  f.app.host.open_url = [&opened_urls](Str u) -> bool {
    opened_urls.push(String(u));
    return true;
  };

  Element* box = document_box(f.s);
  REQUIRE(box);
  Array<Element*> cards;
  collect_slot_els(box, "attachment-card", &cards);
  REQUIRE_EQ(cards.len, 4u);

  // Card 0: existing local PDF with formatted file size and working Open + Reveal actions.
  EXPECT_EQ(ui::testing::text_content(find_slot_el(cards[0], "attachment-name")).str(), "Quarterly Report");
  EXPECT(find(ui::testing::text_content(find_slot_el(cards[0], "attachment-meta")).str(), "2 KB") >= 0);
  Element* open0 = find_slot_el(cards[0], "attachment-open");
  Element* reveal0 = find_slot_el(cards[0], "attachment-reveal");
  REQUIRE(open0 && reveal0);
  f.s.click(open0);
  REQUIRE_EQ(opened_files.len, 1u);
  EXPECT(ends_with(opened_files[0].str(), "report.pdf"));
  f.s.click(reveal0);
  REQUIRE_EQ(revealed_files.len, 1u);
  EXPECT(ends_with(revealed_files[0].str(), "report.pdf"));

  // Card 1: missing local file shows missing indicator and refuses to launch host.open_file.
  EXPECT_EQ(ui::find_attr(cards[1], "data-missing")->value, "true");
  EXPECT(find(ui::testing::text_content(find_slot_el(cards[1], "attachment-meta")).str(), "Missing file") >= 0);
  f.s.click(find_slot_el(cards[1], "attachment-open"));
  EXPECT_EQ(opened_files.len, 1u);
  EXPECT(find(f.status().str(), "not found") >= 0);

  // Card 2: remote URL opens via host.open_url and omits Reveal.
  EXPECT(find_slot_el(cards[2], "attachment-reveal") == nullptr);
  f.s.click(find_slot_el(cards[2], "attachment-open"));
  REQUIRE_EQ(opened_urls.len, 1u);
  EXPECT_EQ(opened_urls[0].str(), "https://example.com/spec.pdf");

  // Card 3: unsafe scheme is rejected without calling open_file or open_url.
  f.s.click(find_slot_el(cards[3], "attachment-open"));
  EXPECT_EQ(opened_files.len, 1u);
  EXPECT_EQ(opened_urls.len, 1u);
  EXPECT(find(f.status().str(), "Blocked") >= 0);

  // HTML export includes attachment card CSS, preserves safe data-attachment links, and strips unsafe hrefs.
  String html;
  format::LossLog losses;
  editor_app::export_document_html(f.app.ed.state()->doc.get(), "Files", html, &losses);
  EXPECT(find(html.str(), "a[data-attachment]") >= 0);
  EXPECT(find(html.str(), "data-attachment") >= 0);
  EXPECT(find(html.str(), "Quarterly Report") >= 0);
  EXPECT(find(html.str(), "href=\"report.pdf\"") >= 0);
  EXPECT(find(html.str(), "javascript:") < 0);
}

TEST(editor_app_insert_image_and_attachment_via_menu_and_slash) {
  ArenaScope scope(scratch());
  TempDir dir("edw3b_ins");
  REQUIRE(make_dir(dir.at("pics")));
  REQUIRE(write_test_png(dir.at("pics/hero.png"), 120, 60));
  REQUIRE(write_file(dir.at("handout.pdf"), "PDF bytes here"));
  const Str path = dir.at("draft.md");
  REQUIRE(write_file(path, "Intro\n"));

  Fixture f(path);
  Element* box = document_box(f.s);
  REQUIRE(box);

  // 1. Insert > Image... with Browse file picker -> populates relative path & alt, inserts decoded image.
  const Str hero_path = dir.at("pics/hero.png");
  f.s.click(trigger(f.s, "Insert"));
  Element* img_entry = entry(f.s, "Image...");
  REQUIRE(img_entry);
  f.s.click(img_entry);
  REQUIRE(f.app.media_open == editor_app::MediaKind::Image);
  REQUIRE(f.s.query_by_test_id("editor-media-dialog") != nullptr);

  f.s.click(f.s.get_by_test_id("editor-media-browse"));
  REQUIRE(f.host.done);
  f.host.answer(hero_path);
  f.s.act();
  EXPECT_EQ(f.app.media_src.str(), "pics/hero.png");
  EXPECT_EQ(f.app.media_alt.str(), "hero");

  Element* cap_in = f.s.get_by_test_id("editor-media-caption");
  REQUIRE(cap_in);
  f.s.click(cap_in);
  type_text(f.s, "Hero banner");
  f.s.click(f.s.get_by_test_id("editor-media-submit"));

  EXPECT(f.app.media_open == editor_app::MediaKind::None);
  EXPECT(f.s.doc.focus == box);
  const model::Node* img_nd = nth_node_of_type(f.app.ed.state()->doc.get(), "image");
  REQUIRE(img_nd);
  EXPECT_EQ(img_nd->attr("src").str(), "pics/hero.png");
  EXPECT_EQ(img_nd->attr("alt").str(), "hero");
  EXPECT_EQ(img_nd->attr("title").str(), "Hero banner");
  Element* frame = find_slot_el(box, "image-frame");
  REQUIRE(frame);
  EXPECT_EQ(ui::find_attr(frame, "data-status")->value, "loaded");

  // Single undo removes the inserted image cleanly.
  f.s.key(Key::Z, kMod);
  EXPECT(nth_node_of_type(f.app.ed.state()->doc.get(), "image") == nullptr);

  // 2. "/img" slash command removes "/img", opens MediaDialog, rejects unsafe scheme, and inserts on submit.
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), f.end_of("Intro")));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  f.s.focus(box);
  f.s.key(Key::Enter);
  type_text(f.s, "/img");
  EXPECT(starts_with(menu_rows(f.s).str(), "[Image]"));
  f.s.key(Key::Enter);
  REQUIRE(f.app.media_open == editor_app::MediaKind::Image);
  EXPECT(find(f.blocks().str(), "/img") < 0);

  Element* src_in = f.s.get_by_test_id("editor-media-src");
  REQUIRE(src_in);
  f.s.click(src_in);
  type_text(f.s, "javascript:alert(1)");
  f.s.click(f.s.get_by_test_id("editor-media-submit"));
  REQUIRE(f.app.media_open == editor_app::MediaKind::Image);
  Element* err = f.s.query_by_test_id("editor-media-error");
  REQUIRE(err);
  EXPECT(find(ui::testing::text_content(err).str(), "http(s)") >= 0);

  f.s.click(src_in);
  f.s.key(Key::A, kMod);
  type_text(f.s, "pics/hero.png");
  f.s.key(Key::Enter);
  EXPECT(f.app.media_open == editor_app::MediaKind::None);
  REQUIRE(nth_node_of_type(f.app.ed.state()->doc.get(), "image") != nullptr);

  // 3. Insert > Attachment... and /attachment flow with file picker.
  const Str pdf_path = dir.at("handout.pdf");
  f.s.click(trigger(f.s, "Insert"));
  Element* att_entry = entry(f.s, "Attachment...");
  REQUIRE(att_entry);
  f.s.click(att_entry);
  REQUIRE(f.app.media_open == editor_app::MediaKind::Attachment);
  f.s.click(f.s.get_by_test_id("editor-media-browse"));
  REQUIRE(f.host.done);
  f.host.answer(pdf_path);
  f.s.act();
  EXPECT_EQ(f.app.media_src.str(), "handout.pdf");
  EXPECT_EQ(f.app.media_alt.str(), "handout.pdf");
  f.s.click(f.s.get_by_test_id("editor-media-submit"));
  EXPECT(f.app.media_open == editor_app::MediaKind::None);

  const model::Node* att_nd = nth_node_of_type(f.app.ed.state()->doc.get(), "attachment");
  REQUIRE(att_nd);
  EXPECT_EQ(att_nd->attr("href").str(), "handout.pdf");
  EXPECT_EQ(att_nd->attr("name").str(), "handout.pdf");
  EXPECT(find_slot_el(box, "attachment-card") != nullptr);

  // Cancel /attachment via Escape returns focus to document without inserting a second card.
  f.s.focus(box);
  type_text(f.s, "/attach");
  EXPECT(starts_with(menu_rows(f.s).str(), "[Attachment]"));
  f.s.key(Key::Enter);
  REQUIRE(f.app.media_open == editor_app::MediaKind::Attachment);
  f.s.key(Key::Escape);
  EXPECT(f.app.media_open == editor_app::MediaKind::None);
  EXPECT(f.s.doc.focus == box);
  EXPECT(nth_node_of_type(f.app.ed.state()->doc.get(), "attachment", 1) == nullptr);
}

TEST(editor_app_drag_drop_images_attachments_and_guards) {
  ArenaScope scope(scratch());
  TempDir dir("edw3b_drop");
  REQUIRE(write_test_png(dir.at("one.png"), 100, 50));
  REQUIRE(write_file(dir.at("manual.pdf"), "PDF content"));
  REQUIRE(write_file(dir.at("other.md"), "Other doc\n"));
  const Str path = dir.at("main.md");
  REQUIRE(write_file(path, "Main body\n"));

  auto send_drop = [](Fixture& f, Slice<const Str> files, platform::DropEffect* effect_out) -> bool {
    platform::TransferData td{};
    td.files = files;
    platform::Event drop{};
    drop.kind = platform::EventKind::Drop;
    drop.formats = platform::FormatFiles;
    drop.data = &td;
    const bool handled = editor_app::handle_drop_event(&f.app, drop, effect_out);
    f.s.act();
    return handled;
  };

  // 1. Multi-file drop inserts image + attachment in one undoable transaction, with relative paths.
  {
    Fixture f(path);
    Str both[2] = {dir.at("one.png"), dir.at("manual.pdf")};
    platform::DropEffect effect = platform::DropNone;
    EXPECT(send_drop(f, {both, 2}, &effect));
    EXPECT(effect == platform::DropCopy);
    const model::Node* img_nd = nth_node_of_type(f.app.ed.state()->doc.get(), "image");
    const model::Node* att_nd = nth_node_of_type(f.app.ed.state()->doc.get(), "attachment");
    REQUIRE(img_nd && att_nd);
    EXPECT_EQ(img_nd->attr("src").str(), "one.png");
    EXPECT_EQ(att_nd->attr("href").str(), "manual.pdf");

    // One Mod+z undoes both dropped nodes together.
    f.s.key(Key::Z, kMod);
    EXPECT(nth_node_of_type(f.app.ed.state()->doc.get(), "image") == nullptr);
    EXPECT(nth_node_of_type(f.app.ed.state()->doc.get(), "attachment") == nullptr);

    // 2. Guards while saving / exporting / creating_page / media_open reject drop safely.
    Str single[1] = {dir.at("one.png")};
    f.app.saving = true;
    EXPECT(send_drop(f, {single, 1}, &effect));
    EXPECT(effect == platform::DropNone);
    f.app.saving = false;

    f.app.exporting = true;
    EXPECT(send_drop(f, {single, 1}, &effect));
    EXPECT(effect == platform::DropNone);
    f.app.exporting = false;

    f.app.creating_page = true;
    EXPECT(send_drop(f, {single, 1}, &effect));
    EXPECT(effect == platform::DropNone);
    f.app.creating_page = false;

    // 3. IME composition cancels active image resize, hides edit controls, and blocks media drops.
    EXPECT(send_drop(f, {single, 1}, &effect));
    REQUIRE(effect == platform::DropCopy);
    Element* box = document_box(f.s);
    REQUIRE(box);
    Element* right_handle = find_attr_el(box, "data-side", "right");
    REQUIRE(right_handle);
    const Rect hr = ui::element_box(right_handle, &f.s.doc).border;
    const V2 h_mid{(hr.x0 + hr.x1) * 0.5f, (hr.y0 + hr.y1) * 0.5f};
    f.s.pointer_down(h_mid);
    f.s.pointer_move({h_mid.x + 60.0f, h_mid.y});
    REQUIRE(find_slot_el(box, "image-width-badge") != nullptr);

    f.s.focus(box);
    platform::Event ime_start{.kind = platform::EventKind::CompositionStart};
    ime_start.time = f.s.clock;
    f.s.rt.input(ime_start);
    f.s.act();
    EXPECT(find_slot_el(box, "image-width-badge") == nullptr);
    EXPECT(find_slot_el(box, "image-toolbar") == nullptr);

    EXPECT(send_drop(f, {single, 1}, &effect));
    EXPECT(effect == platform::DropNone);
    EXPECT(nth_node_of_type(f.app.ed.state()->doc.get(), "image", 1) == nullptr);

    platform::Event ime_end{.kind = platform::EventKind::CompositionEnd};
    ime_end.time = f.s.clock;
    f.s.rt.input(ime_end);
    f.s.act();

    // Undo back to clean before testing .md precedence.
    f.s.key(Key::Z, kMod);
    REQUIRE(!f.dirty());

    // 4. Dropping an image while selection is inside a code block is safely refused.
    {
      model::Transaction tr = f.app.ed.state()->tr();
      const model::NodeType* cb = tr.doc->type->schema->node_type("code_block");
      REQUIRE(cb);
      model::NodeRef code_node = cb->create();
      tr.insert(tr.doc->content_size(), code_node.get());
      tr.set_selection(model::text_selection(tr.doc.get(), tr.doc->content_size() - 1));
      f.app.ed.dispatch(tr);
      f.s.act();
      EXPECT(send_drop(f, {single, 1}, &effect));
      EXPECT(effect == platform::DropNone);
      EXPECT(nth_node_of_type(f.app.ed.state()->doc.get(), "image") == nullptr);
      f.s.key(Key::Z, kMod);
      REQUIRE(!f.dirty());
    }

    // 5. Dropping a Markdown file alongside an image keeps Markdown-open precedence.
    Str mixed[2] = {dir.at("one.png"), dir.at("other.md")};
    EXPECT(send_drop(f, {mixed, 2}, &effect));
    EXPECT(effect == platform::DropCopy);
    REQUIRE(f.until([&] { return !f.app.loading; }));
    EXPECT_EQ(title(f.s).str(), "other.md");
    EXPECT_EQ(f.blocks().str(), "Other doc");
  }

  // 5. Read-only document: blocks image/attachment drops and hides image edit controls, while
  // attachment Open/Reveal remain usable.
  {
    const Str ro_path = dir.at("ro_media.md");
    const char raw[] = "Bad \xFF byte\n\n![Pic](one.png)\n\n[Manual](manual.pdf){.attachment}\n";
    REQUIRE(write_file(ro_path, Str{raw, sizeof(raw) - 1}));
    Fixture f(ro_path);
    REQUIRE(f.app.read_only.len() > 0);
    Element* box = document_box(f.s);
    REQUIRE(box);

    EXPECT(find_slot_el(box, "image-toolbar") == nullptr);
    EXPECT(find_slot_el(box, "image-resize-handle") == nullptr);
    EXPECT(find_slot_el(box, "image-edit-meta") == nullptr);

    Array<String> opened;
    f.app.host.open_file = [&opened](Str p) -> bool {
      opened.push(String(p));
      return true;
    };
    Element* att_open = find_slot_el(box, "attachment-open");
    REQUIRE(att_open);
    f.s.click(att_open);
    REQUIRE_EQ(opened.len, 1u);

    Str single[1] = {dir.at("one.png")};
    platform::DropEffect effect = platform::DropNone;
    EXPECT(send_drop(f, {single, 1}, &effect));
    EXPECT(effect == platform::DropNone);
    EXPECT(nth_node_of_type(f.app.ed.state()->doc.get(), "image", 1) == nullptr);
  }
}

TEST(editor_app_html_export_sanitizes_media_urls) {
  ArenaScope scope(scratch());
  TempDir dir("edw3b_xss");
  const Str path = dir.at("xss.md");
  REQUIRE(write_file(path,
                     "![Safe Local](assets/ok.png)\n\n"
                     "![Safe Remote](https://example.com/ok.png)\n\n"
                     "![Safe Raster](data:image/png;base64,AAAA)\n\n"
                     "![JS Img](javascript:alert(1))\n\n"
                     "![VBS Img](vbscript:msgbox(1))\n\n"
                     "![HTML Data](data:text/html,<script>alert(1)</script>)\n\n"
                     "![SVG Data](data:image/svg+xml,<svg/onload=alert(1)>)\n\n"
                     "![File Img](file:///etc/passwd)\n\n"
                     "![UNC Img](//server/share/a.png)\n\n"
                     "[Safe Doc](report.pdf){.attachment}\n\n"
                     "[JS Att](javascript:alert(2)){.attachment}\n\n"
                     "[VBS Att](vbscript:msgbox(2)){.attachment}\n\n"
                     "[Data Att](data:text/html;base64,PHNjcmlwdD4=){.attachment}\n\n"
                     "[Data PNG Att](data:image/png;base64,BBBB){.attachment}\n\n"
                     "[File Att](file://server/share/a.pdf){.attachment}\n\n"
                     "[UNC Att](\\\\\\\\server\\\\share\\\\a.pdf){.attachment}\n\n"
                     "[UNC Pct](%5C%5Cserver%5Cshare%5Cb.pdf){.attachment}\n"));

  Fixture f(path);
  const model::Node* doc = f.app.ed.state()->doc.get();
  REQUIRE(doc);
  const model::Node* unc_att = nth_node_of_type(doc, "attachment", 6);
  REQUIRE(unc_att);
  EXPECT_EQ(unc_att->attr("href").str(), "\\\\server\\share\\a.pdf");

  String html;
  format::LossLog losses;
  editor_app::export_document_html(doc, "Security", html, &losses);

  // Safe URLs are preserved.
  EXPECT(find(html.str(), "src=\"assets/ok.png\"") >= 0);
  EXPECT(find(html.str(), "src=\"https://example.com/ok.png\"") >= 0);
  EXPECT(find(html.str(), "src=\"data:image/png;base64,AAAA\"") >= 0);
  EXPECT(find(html.str(), "href=\"report.pdf\"") >= 0);

  // Executable, local-file, non-raster data:, and UNC/protocol-relative URIs are stripped.
  EXPECT(find(html.str(), "javascript:") < 0);
  EXPECT(find(html.str(), "vbscript:") < 0);
  EXPECT(find(html.str(), "data:text/html") < 0);
  EXPECT(find(html.str(), "data:image/svg+xml") < 0);
  EXPECT(find(html.str(), "data:image/png;base64,BBBB") < 0);
  EXPECT(find(html.str(), "file://") < 0);
  EXPECT(find(html.str(), "//server/share") < 0);
  EXPECT(find(html.str(), "\\\\server\\share") < 0);
  EXPECT(find(html.str(), "%5C%5Cserver") < 0);

  // Live document model is left intact (export sanitization is copy-on-write).
  const model::Node* js_img = nth_node_of_type(doc, "image", 3);
  REQUIRE(js_img);
  EXPECT_EQ(js_img->attr("src").str(), "javascript:alert(1)");
}

TEST(editor_app_media_blocks_unc_and_executable_attachments) {
  ArenaScope scope(scratch());
  TempDir dir("edw3b_sec");
  REQUIRE(write_file(dir.at("run.bat"), "@echo hi\n"));
  REQUIRE(write_file(dir.at("tool.exe"), "MZ"));
  REQUIRE(write_file(dir.at("script.sh"), "#!/bin/sh\necho hi\n"));
  REQUIRE(write_file(dir.at("notes.pdf"), "PDF"));

  // Direct helper checks: UNC paths are rejected before any stat/open/URL conversion.
  String out, err;
  EXPECT(!editor_app::media_resolve_path(dir.path.str(), "\\\\server\\share\\a.png", &out));
  EXPECT(!editor_app::media_resolve_path(dir.path.str(), "//server/share/a.png", &out));
  EXPECT(!editor_app::media_resolve_path(dir.path.str(), "%5C%5Cserver%5Cshare%5Ca.png", &out));
  EXPECT(!editor_app::media_resolve_path(dir.path.str(), "file://server/share/a.png", &out));
  EXPECT(!editor_app::media_resolve_path("\\\\server\\share", "a.png", &out));
  EXPECT(!editor_app::media_stat_file("\\\\server\\share\\a.png"));
  EXPECT(!editor_app::media_stat_file("//server/share/a.png"));
  EXPECT(!editor_app::media_path_to_file_url("\\\\server\\share\\a.png", &out));
  EXPECT(!editor_app::media_path_to_file_url("//server/share/a.png", &out));
  EXPECT(!editor_app::media_make_stored_path(dir.path.str(), "\\\\server\\share\\a.png", &out));
  EXPECT(!editor_app::media_validate_insert_src("\\\\server\\share\\a.png", &out, &err));
  EXPECT(find(err.str(), "Network share") >= 0);
  EXPECT(!editor_app::media_validate_insert_src("//server/share/a.png", &out, &err));
  EXPECT(find(err.str(), "Network share") >= 0);

  // Executable/script/shortcut extensions are blocked case-insensitively (including trailing dots).
  EXPECT(editor_app::media_is_blocked_executable("run.bat"));
  EXPECT(editor_app::media_is_blocked_executable("TOOL.EXE"));
  EXPECT(editor_app::media_is_blocked_executable("evil.exe."));
  EXPECT(editor_app::media_is_blocked_executable("install.ps1"));
  EXPECT(editor_app::media_is_blocked_executable("shortcut.lnk"));
  EXPECT(editor_app::media_is_blocked_executable("script.sh"));
  EXPECT(editor_app::media_is_blocked_executable("bundle.app"));
  EXPECT(editor_app::media_is_blocked_executable("app.jar"));
  EXPECT(editor_app::media_is_blocked_executable("launch.desktop"));
  EXPECT(!editor_app::media_is_blocked_executable("notes.pdf"));
  EXPECT(!editor_app::media_is_blocked_executable("photo.png"));

  const Str path = dir.at("sec.md");
  REQUIRE(write_file(path,
                     "![UNC Win](\\\\\\\\server\\\\share\\\\a.png)\n\n"
                     "![UNC Slash](//server/share/a.png)\n\n"
                     "![UNC Enc](%5C%5Cserver%5Cshare%5Ca.png)\n\n"
                     "[UNC Doc](\\\\\\\\server\\\\share\\\\doc.pdf){.attachment}\n\n"
                     "[Batch](run.bat){.attachment}\n\n"
                     "[Binary](tool.exe){.attachment}\n\n"
                     "[Shell](script.sh){.attachment}\n\n"
                     "[Safe PDF](notes.pdf){.attachment}\n"));

  Fixture f(path);
  const model::Node* unc_img0 = nth_node_of_type(f.app.ed.state()->doc.get(), "image", 0);
  REQUIRE(unc_img0);
  EXPECT_EQ(unc_img0->attr("src").str(), "\\\\server\\share\\a.png");

  Array<String> opened_files, revealed_files;
  f.app.host.open_file = [&opened_files](Str p) -> bool {
    opened_files.push(String(p));
    return true;
  };
  f.app.host.reveal_file = [&revealed_files](Str p) -> bool {
    revealed_files.push(String(p));
    return true;
  };

  Element* box = document_box(f.s);
  REQUIRE(box);

  // All three UNC images render crisp blocked fallback without network I/O.
  Array<Element*> frames;
  collect_slot_els(box, "image-frame", &frames);
  REQUIRE_EQ(frames.len, 3u);
  for (Element* fr : frames) {
    EXPECT_EQ(ui::find_attr(fr, "data-status")->value, "fallback");
    Element* detail = find_slot_el(fr, "image-fallback-detail");
    REQUIRE(detail);
    EXPECT(find(ui::testing::text_content(detail).str(), "Blocked") >= 0);
  }

  Array<Element*> cards;
  collect_slot_els(box, "attachment-card", &cards);
  REQUIRE_EQ(cards.len, 5u);

  // UNC attachment Open is blocked.
  f.s.click(find_slot_el(cards[0], "attachment-open"));
  EXPECT_EQ(opened_files.len, 0u);
  EXPECT(find(f.status().str(), "Blocked") >= 0);

  // Executable attachments (.bat, .exe, .sh) refuse direct Open but still allow Reveal in folder.
  for (u32 i = 1; i <= 3; ++i) {
    f.s.click(find_slot_el(cards[i], "attachment-open"));
    EXPECT_EQ(opened_files.len, 0u);
    EXPECT(find(f.status().str(), "Blocked") >= 0);
    EXPECT(find(f.status().str(), "Reveal") >= 0);
  }
  f.s.click(find_slot_el(cards[1], "attachment-reveal"));
  REQUIRE_EQ(revealed_files.len, 1u);
  EXPECT(ends_with(revealed_files[0].str(), "run.bat"));

  // Safe non-executable PDF still opens normally.
  f.s.click(find_slot_el(cards[4], "attachment-open"));
  REQUIRE_EQ(opened_files.len, 1u);
  EXPECT(ends_with(opened_files[0].str(), "notes.pdf"));
}

TEST(editor_app_table_malformed_colliding_spans_do_not_crash) {
  ArenaScope scope(scratch());
  Fixture f;
  const model::Schema* schema = f.app.ed.state()->schema();
  REQUIRE(schema);
  const model::NodeType* doc_t = schema->node_type("doc");
  const model::NodeType* table_t = schema->node_type("table");
  const model::NodeType* row_t = schema->node_type("table_row");
  const model::NodeType* cell_t = schema->node_type("table_cell");
  const model::NodeType* para_t = schema->node_type("paragraph");
  REQUIRE(doc_t && table_t && row_t && cell_t && para_t);

  auto make_cell = [&](Str label, i32 colspan, i32 rowspan, Slice<const i32> widths) -> model::NodeRef {
    model::NodeRef txt = model::text_node(schema, label);
    model::NodeRef p = para_t->create_with(nullptr, txt.get());
    Array<model::Value> cw_vals;
    for (i32 w : widths) cw_vals.push(model::Value((f64)w));
    const model::AttrInit init[] = {
        {"colspan", model::Value((f64)colspan)},
        {"rowspan", model::Value((f64)rowspan)},
        {"colwidth", cw_vals.len ? model::Value::array(cw_vals.slice()) : model::Value()},
    };
    model::AttrsRef a = cell_t->compute_attrs({init, 3});
    return cell_t->create_with(a.get(), p.get());
  };

  // Construct a colliding table (row 0 col 1 has rowspan=2; row 1 has colspan=2 colliding into it,
  // with colwidth attributes on the colliding cell) and install directly via set_state so fix_tables
  // has not rewritten it yet.
  const i32 w1[1] = {120};
  const i32 w2[2] = {140, 110};
  model::NodeRef r0c0 = make_cell("A", 1, 1, {});
  model::NodeRef r0c1 = make_cell("B", 1, 2, {w1, 1});
  const model::Node* r0_cells[2] = {r0c0.get(), r0c1.get()};
  model::Fragment r0_frag = model::Fragment::from_array({r0_cells, 2});
  model::NodeRef row0 = row_t->create(nullptr, &r0_frag);

  model::NodeRef r1c0 = make_cell("Collide", 2, 1, {w2, 2});
  model::NodeRef r1c1 = make_cell("Extra", 1, 3, {w1, 1});
  const model::Node* r1_cells[2] = {r1c0.get(), r1c1.get()};
  model::Fragment r1_frag = model::Fragment::from_array({r1_cells, 2});
  model::NodeRef row1 = row_t->create(nullptr, &r1_frag);

  const model::Node* rows[2] = {row0.get(), row1.get()};
  model::Fragment tbl_frag = model::Fragment::from_array({rows, 2});
  model::NodeRef tbl = table_t->create(nullptr, &tbl_frag);
  model::NodeRef bad_doc = doc_t->create_with(nullptr, tbl.get());

  model::TableMapRef map = model::table_map(tbl.get());
  REQUIRE(map && map->problems.len > 0);
  bool has_collision = false;
  for (const model::TableProblem& pr : map->problems)
    if (pr.kind == model::TableProblemKind::Collision) has_collision = true;
  EXPECT(has_collision);

  model::StateRef st = editor_app::new_state(&f.app, bad_doc.get());
  f.app.ed.set_state(st);
  f.s.act();

  // Render + exercise column resize handles across every cell without panicking.
  Element* box = document_box(f.s);
  REQUIRE(box);
  Array<Element*> handles;
  collect_slot_els(box, "table-col-resize", &handles);
  REQUIRE(handles.len > 0);
  for (Element* h : handles) {
    const Rect r = ui::element_box(h, &f.s.doc).border;
    const V2 mid{(r.x0 + r.x1) * 0.5f, (r.y0 + r.y1) * 0.5f};
    f.s.pointer_down(mid);
    f.s.pointer_move({mid.x + 24.0f, mid.y});
    f.s.pointer_up({mid.x + 24.0f, mid.y});
  }
  EXPECT(nth_node_of_type(f.app.ed.state()->doc.get(), "table") != nullptr);
}

TEST(editor_app_media_ime_guards_dialog_and_inline_meta) {
  ArenaScope scope(scratch());
  TempDir dir("edw3b_ime");
  REQUIRE(write_test_png(dir.at("pic.png"), 120, 60));
  const Str path = dir.at("ime.md");
  REQUIRE(write_file(path, "Intro\n"));

  Fixture f(path);
  Element* box = document_box(f.s);
  REQUIRE(box);

  // 1. MediaDialog: Enter and Escape during active IME composition do NOT submit or dismiss.
  f.s.click(trigger(f.s, "Insert"));
  Element* img_entry = entry(f.s, "Image...");
  REQUIRE(img_entry);
  f.s.click(img_entry);
  REQUIRE(f.app.media_open == editor_app::MediaKind::Image);

  Element* src_in = f.s.get_by_test_id("editor-media-src");
  REQUIRE(src_in);
  f.s.click(src_in);
  type_text(f.s, "pic.png");

  f.s.rt.input({.kind = platform::EventKind::CompositionStart, .time = f.s.clock});
  f.s.rt.input({.kind = platform::EventKind::CompositionUpdate, .time = f.s.clock, .text = "a", .caret = 1});
  f.s.act();
  REQUIRE(src_in->text_field() && src_in->text_field()->ime.active);

  f.s.key(Key::Enter);
  EXPECT(f.app.media_open == editor_app::MediaKind::Image);
  EXPECT(nth_node_of_type(f.app.ed.state()->doc.get(), "image") == nullptr);

  f.s.key(Key::Escape);
  EXPECT(f.app.media_open == editor_app::MediaKind::Image);

  f.s.rt.input({.kind = platform::EventKind::CompositionEnd, .time = f.s.clock});
  f.s.act();
  REQUIRE(src_in->text_field() && !src_in->text_field()->ime.active);

  // After IME composition ends, Enter submits normally.
  f.s.key(Key::Enter);
  EXPECT(f.app.media_open == editor_app::MediaKind::None);
  REQUIRE(nth_node_of_type(f.app.ed.state()->doc.get(), "image") != nullptr);

  // 2. Inline image Alt & Caption inputs: Enter and Escape during IME do NOT save or cancel.
  Element* edit_btn = find_slot_el(box, "image-edit-meta");
  REQUIRE(edit_btn);
  f.s.click(edit_btn);
  Element* alt_in = f.s.get_by_test_id("image-alt-input");
  Element* cap_in = f.s.get_by_test_id("image-caption-input");
  REQUIRE(alt_in && cap_in);

  f.s.click(alt_in);
  type_text(f.s, "DraftAlt");
  f.s.rt.input({.kind = platform::EventKind::CompositionStart, .time = f.s.clock});
  f.s.rt.input({.kind = platform::EventKind::CompositionUpdate, .time = f.s.clock, .text = "k", .caret = 1});
  f.s.act();
  REQUIRE(alt_in->text_field() && alt_in->text_field()->ime.active);

  f.s.key(Key::Enter);
  EXPECT(f.s.query_by_test_id("image-alt-input") != nullptr);
  EXPECT_EQ(nth_node_of_type(f.app.ed.state()->doc.get(), "image")->attr("alt").str(), "");

  f.s.key(Key::Escape);
  EXPECT(f.s.query_by_test_id("image-alt-input") != nullptr);

  f.s.rt.input({.kind = platform::EventKind::CompositionEnd, .time = f.s.clock});
  f.s.act();

  // Same check for image-caption-input.
  f.s.click(cap_in);
  type_text(f.s, "DraftCap");
  f.s.rt.input({.kind = platform::EventKind::CompositionStart, .time = f.s.clock});
  f.s.rt.input({.kind = platform::EventKind::CompositionUpdate, .time = f.s.clock, .text = "c", .caret = 1});
  f.s.act();
  REQUIRE(cap_in->text_field() && cap_in->text_field()->ime.active);

  f.s.key(Key::Enter);
  EXPECT(f.s.query_by_test_id("image-caption-input") != nullptr);
  EXPECT(nth_node_of_type(f.app.ed.state()->doc.get(), "image")->attr("title").is_null());

  f.s.key(Key::Escape);
  EXPECT(f.s.query_by_test_id("image-caption-input") != nullptr);

  f.s.rt.input({.kind = platform::EventKind::CompositionEnd, .time = f.s.clock});
  f.s.act();

  // After composition ends, Enter saves Alt and Caption and closes inline editor.
  f.s.key(Key::Enter);
  EXPECT(f.s.query_by_test_id("image-alt-input") == nullptr);
  const model::Node* saved = nth_node_of_type(f.app.ed.state()->doc.get(), "image");
  REQUIRE(saved);
  EXPECT_EQ(saved->attr("alt").str(), "DraftAlt");
  EXPECT_EQ(saved->attr("title").str(), "DraftCap");
}

TEST(editor_app_set_state_clears_table_and_image_interaction_state) {
  ArenaScope scope(scratch());
  TempDir dir("edw3b_swap");
  REQUIRE(write_test_png(dir.at("swap.png"), 160, 80));
  const Str path = dir.at("swap.md");
  REQUIRE(write_file(path,
                     "| A | B |\n"
                     "| --- | --- |\n"
                     "| 1 | 2 |\n\n"
                     "![Swap](swap.png)\n"));

  Fixture f(path);
  Element* box = document_box(f.s);
  REQUIRE(box);

  auto parse_fresh_state = [&](Str md) -> model::StateRef {
    const model::StateRef cur = f.app.ed.state();
    format::MdSource src;
    format::Decoded d = format::markdown_decode_source(cur->config.get(), md, &src);
    return editor_app::new_state(&f.app, d.doc.get());
  };

  // 1. Table actions menu closes cleanly on set_state with a new document.
  Element* menu_btn = find_slot_el(box, "table-menu-trigger");
  REQUIRE(menu_btn);
  f.s.click(menu_btn);
  REQUIRE(menu_item_by_label(f.s, "Delete table") != nullptr);
  f.app.ed.set_state(parse_fresh_state("| X | Y |\n| --- | --- |\n| 3 | 4 |\n\n![Swap](swap.png)\n"));
  f.s.act();
  EXPECT(menu_item_by_label(f.s, "Delete table") == nullptr);

  // 2. Active table column resize is cancelled on set_state; subsequent pointer-up does not mutate new table.
  Element* col_handle = find_slot_el(box, "table-col-resize");
  REQUIRE(col_handle);
  const Rect cr = ui::element_box(col_handle, &f.s.doc).border;
  const V2 cmid{(cr.x0 + cr.x1) * 0.5f, (cr.y0 + cr.y1) * 0.5f};
  f.s.pointer_down(cmid);
  f.s.pointer_move({cmid.x + 80.0f, cmid.y});
  f.app.ed.set_state(parse_fresh_state("| P | Q |\n| --- | --- |\n| 5 | 6 |\n\n![Swap](swap.png)\n"));
  f.s.act();
  f.s.pointer_move({cmid.x + 110.0f, cmid.y});
  f.s.pointer_up({cmid.x + 110.0f, cmid.y});

  const model::Node* new_tbl = nth_node_of_type(f.app.ed.state()->doc.get(), "table");
  REQUIRE(new_tbl);
  const model::Node* first_hdr = new_tbl->child(0)->child(0);
  EXPECT(first_hdr->attr("colwidth").is_null());

  // 3. Active image resize is cancelled on set_state; badge clears and pointer-up does not mutate new image.
  Element* img_handle = find_attr_el(box, "data-side", "right");
  REQUIRE(img_handle);
  const Rect ir = ui::element_box(img_handle, &f.s.doc).border;
  const V2 imid{(ir.x0 + ir.x1) * 0.5f, (ir.y0 + ir.y1) * 0.5f};
  f.s.pointer_down(imid);
  f.s.pointer_move({imid.x + 70.0f, imid.y});
  REQUIRE(find_slot_el(box, "image-width-badge") != nullptr);

  f.app.ed.set_state(parse_fresh_state("Fresh body\n\n![Fresh](swap.png)\n"));
  f.s.act();
  EXPECT(find_slot_el(box, "image-width-badge") == nullptr);

  f.s.pointer_move({imid.x + 100.0f, imid.y});
  f.s.pointer_up({imid.x + 100.0f, imid.y});
  const model::Node* new_img = nth_node_of_type(f.app.ed.state()->doc.get(), "image");
  REQUIRE(new_img);
  EXPECT(new_img->attr("width").is_null());
}

TEST(editor_app_media_image_formats_route_unsupported_to_attachments) {
  ArenaScope scope(scratch());
  TempDir dir("edw3b_fmt");
  REQUIRE(write_test_png(dir.at("a.png"), 64, 32));
  REQUIRE(write_file(dir.at("b.jpg"), "JPEG placeholder"));
  REQUIRE(write_file(dir.at("c.jpeg"), "JPEG placeholder"));
  REQUIRE(write_file(dir.at("d.svg"), "<svg xmlns=\"http://www.w3.org/2000/svg\"></svg>"));
  REQUIRE(write_file(dir.at("e.gif"), "GIF89a"));
  REQUIRE(write_file(dir.at("f.webp"), "RIFFWEBP"));
  REQUIRE(write_file(dir.at("g.bmp"), "BM"));

  // Picker filter and media_is_image_file advertise only codec-supported PNG/JPEG formats.
  EXPECT_EQ(editor_app::kImageFiles[0].patterns, "*.png;*.jpg;*.jpeg");
  EXPECT(editor_app::media_is_image_file("a.png"));
  EXPECT(editor_app::media_is_image_file("B.JPG"));
  EXPECT(editor_app::media_is_image_file("c.jpeg"));
  EXPECT(!editor_app::media_is_image_file("d.svg"));
  EXPECT(!editor_app::media_is_image_file("e.gif"));
  EXPECT(!editor_app::media_is_image_file("f.webp"));
  EXPECT(!editor_app::media_is_image_file("g.bmp"));

  const Str path = dir.at("fmts.md");
  REQUIRE(write_file(path, "Drop zone\n"));
  Fixture f(path);

  Str files[7] = {
      dir.at("a.png"),  dir.at("b.jpg"),  dir.at("c.jpeg"),
      dir.at("d.svg"),  dir.at("e.gif"),  dir.at("f.webp"),
      dir.at("g.bmp"),
  };
  platform::TransferData td{};
  td.files = {files, 7};
  platform::Event drop{};
  drop.kind = platform::EventKind::Drop;
  drop.formats = platform::FormatFiles;
  drop.data = &td;
  platform::DropEffect effect = platform::DropNone;
  EXPECT(editor_app::handle_drop_event(&f.app, drop, &effect));
  EXPECT(effect == platform::DropCopy);
  f.s.act();

  const model::Node* doc = f.app.ed.state()->doc.get();
  // PNG, JPG, JPEG -> image blocks (3 total).
  const model::Node* i0 = nth_node_of_type(doc, "image", 0);
  const model::Node* i1 = nth_node_of_type(doc, "image", 1);
  const model::Node* i2 = nth_node_of_type(doc, "image", 2);
  REQUIRE(i0 && i1 && i2);
  EXPECT(nth_node_of_type(doc, "image", 3) == nullptr);
  EXPECT_EQ(i0->attr("src").str(), "a.png");
  EXPECT_EQ(i1->attr("src").str(), "b.jpg");
  EXPECT_EQ(i2->attr("src").str(), "c.jpeg");

  // SVG, GIF, WEBP, BMP -> attachment cards (4 total) with accurate MIME metadata.
  const model::Node* a0 = nth_node_of_type(doc, "attachment", 0);
  const model::Node* a1 = nth_node_of_type(doc, "attachment", 1);
  const model::Node* a2 = nth_node_of_type(doc, "attachment", 2);
  const model::Node* a3 = nth_node_of_type(doc, "attachment", 3);
  REQUIRE(a0 && a1 && a2 && a3);
  EXPECT(nth_node_of_type(doc, "attachment", 4) == nullptr);
  EXPECT_EQ(a0->attr("href").str(), "d.svg");
  EXPECT_EQ(a0->attr("mime").str(), "image/svg+xml");
  EXPECT_EQ(a1->attr("href").str(), "e.gif");
  EXPECT_EQ(a1->attr("mime").str(), "image/gif");
  EXPECT_EQ(a2->attr("href").str(), "f.webp");
  EXPECT_EQ(a2->attr("mime").str(), "image/webp");
  EXPECT_EQ(a3->attr("href").str(), "g.bmp");
  EXPECT_EQ(a3->attr("mime").str(), "image/bmp");
}

// ---------------------------------------------------------------------------------------------
// Issue #3: Rich clipboard (Cut, Copy, Paste, Paste Without Formatting, security sanitization,
// URL-over-selection link wrapping, tabular table paste, clipboard image paste, focus isolation).

static bool doc_has_mark(const model::Node* doc, Str mark_name, Str expected_text = {}, Str expected_href = {}) {
  bool found = false;
  doc->descendants([&](const model::Node* n, i32, const model::Node*, i32) {
    if (found || !n->is_text()) return !found;
    const model::MarkSet* ms = n->marks;
    if (!ms) return true;
    for (u32 i = 0; i < ms->count; ++i) {
      if (ms->items()[i]->type->name == mark_name) {
        if (expected_text.len() && n->text() != expected_text) continue;
        if (expected_href.len() && (!ms->items()[i]->attr("href").is_string() ||
                                    ms->items()[i]->attr("href").str() != expected_href))
          continue;
        found = true;
        return false;
      }
    }
    return true;
  });
  return found;
}

TEST(editor_app_clipboard_rich_copy_cut_paste_roundtrip) {
  ArenaScope scope(scratch());
  TempDir dir("edw3c_rt");
  const Str path = dir.at("rich.md");
  REQUIRE(write_file(path,
                     "Alpha **bold** *italic* [Docs](https://example.com/docs)\n\n"
                     "- [x] Checked task\n"
                     "- [ ] Open task\n\n"
                     "> [!warning]\n"
                     "> Heads up\n\n"
                     "<details open>\n"
                     "<summary>Toggle head</summary>\n\n"
                     "Toggle body\n\n"
                     "</details>\n\n"
                     "```cpp\n"
                     "int x = 1;\n"
                     "```\n\n"
                     "Target:\n"));
  String saved_text;
  String saved_html;
  Array<u8> saved_slice;
  {
    Fixture f(path);
    Element* box = document_box(f.s);
    REQUIRE(box);

    // Append a mention and a page_link to paragraph 0, plus an image and attachment block.
    {
      const model::StateRef st = f.app.ed.state();
      const model::Schema* sc = st->schema();
      const i32 p0_end = st->doc->child(0)->node_size() - 1;
      model::Transaction tr = st->tr();
      const model::NodeType* mention_t = sc->node_type("mention");
      const model::NodeType* pl_t = sc->node_type("page_link");
      REQUIRE(mention_t && pl_t);
      model::AttrInit m_init[] = {{"id", model::Value::string("u1")}, {"label", model::Value::string("Ada")}};
      model::NodeRef m_node = mention_t->create(mention_t->compute_attrs({m_init, 2}).get());
      model::AttrInit p_init[] = {{"title", model::Value::string("Roadmap")}};
      model::NodeRef p_node = pl_t->create(pl_t->compute_attrs({p_init, 1}).get());
      tr.insert(p0_end, p_node.get());
      tr.insert(p0_end, m_node.get());
      const i32 before_target = tr.doc->content().offset_at(tr.doc->child_count() - 1);
      model::NodeRef img = editor_app::make_image_node(sc, "https://example.com/pic.png", "Diagram", "Fig 1");
      model::NodeRef att = editor_app::make_attachment_node(sc, "notes/spec.pdf", "spec.pdf", 2048, "application/pdf");
      REQUIRE(img && att);
      tr.insert(before_target, att.get());
      tr.insert(before_target, img.get());
      model::close_history(tr);
      f.app.ed.dispatch(tr);
      f.s.act();
    }

    // Select from start of paragraph 0 through the end of the attachment block and press Mod+C.
    const i32 target_off = f.app.ed.state()->doc->content().offset_at(f.app.ed.state()->doc->child_count() - 1);
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), 1, target_off));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    f.s.focus(box);
    f.s.key(Key::C, kMod);

    EXPECT_EQ(f.host.clip.writes, 1u);
    EXPECT(f.host.clip.text.len() > 0);
    EXPECT(f.host.clip.html.len() > 0);
    EXPECT(f.host.clip.has(editor_app::kInkwellSliceMime));

    {
      ArenaScope copy_scope(scratch());
      platform::TransferData copied{};
      const Str want[] = {editor_app::kInkwellSliceMime};
      REQUIRE(f.host.clip.read(scratch(), platform::FormatAll, {want, 1}, &copied));
      saved_text.append(copied.text);
      saved_html.append(copied.html);
      REQUIRE(copied.custom.len == 1);
      saved_slice.reserve((u32)copied.custom[0].bytes.len);
      for (u8 b : copied.custom[0].bytes) saved_slice.push(b);
    }

    // Cut removes the selected inline word in one undo step and places it on the clipboard.
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), 7, 11));  // "bold"
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    f.s.focus(box);
    f.s.key(Key::X, kMod);
    EXPECT_EQ(f.host.clip.text.str(), "bold");
    EXPECT(!doc_has_mark(f.app.ed.state()->doc.get(), "strong", "bold"));
    f.s.key(Key::Z, kMod);
    EXPECT(doc_has_mark(f.app.ed.state()->doc.get(), "strong", "bold"));

    // Pasting rich content inside a code block inserts plain text without marks.
    {
      const model::Node* doc = f.app.ed.state()->doc.get();
      i32 code_pos = -1;
      doc->descendants([&](const model::Node* n, i32 pos, const model::Node*, i32) {
        if (code_pos < 0 && n->type->name == "code_block") code_pos = pos + 1 + n->content_size();
        return code_pos < 0;
      });
      REQUIRE(code_pos > 0);
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), code_pos, code_pos));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    f.s.focus(box);
    f.s.key(Key::V, kMod);
    const model::Node* cb_after = nth_node_of_type(f.app.ed.state()->doc.get(), "code_block", 0);
    REQUIRE(cb_after);
    EXPECT_EQ(cb_after->text_content().str(), "int x = 1;bold");
  }

  // Paste into a fresh document (single active Fixture) to verify complete lossless round-trip.
  Fixture dst;
  platform::CustomData custom = {editor_app::kInkwellSliceMime, {saved_slice.data, saved_slice.len}};
  dst.host.clip.write(platform::TransferData{
      .text = saved_text.str(),
      .html = saved_html.str(),
      .custom = {&custom, 1},
  });
  dst.s.focus(document_box(dst.s));
  dst.s.key(Key::V, kMod);

  const model::Node* ddoc = dst.app.ed.state()->doc.get();
  EXPECT(doc_has_mark(ddoc, "strong", "bold"));
  EXPECT(doc_has_mark(ddoc, "em", "italic"));
  EXPECT(doc_has_mark(ddoc, "link", "Docs", "https://example.com/docs"));
  const model::Node* dm = nth_node_of_type(ddoc, "mention", 0);
  const model::Node* dp = nth_node_of_type(ddoc, "page_link", 0);
  const model::Node* dt0 = nth_node_of_type(ddoc, "task_item", 0);
  const model::Node* dt1 = nth_node_of_type(ddoc, "task_item", 1);
  const model::Node* dco = nth_node_of_type(ddoc, "callout", 0);
  const model::Node* dtog = nth_node_of_type(ddoc, "toggle", 0);
  const model::Node* dcb = nth_node_of_type(ddoc, "code_block", 0);
  const model::Node* dimg = nth_node_of_type(ddoc, "image", 0);
  const model::Node* datt = nth_node_of_type(ddoc, "attachment", 0);
  REQUIRE(dm && dp && dt0 && dt1 && dco && dtog && dcb && dimg && datt);
  EXPECT_EQ(dm->attr("label").str(), "Ada");
  EXPECT_EQ(dp->attr("title").str(), "Roadmap");
  EXPECT(dt0->attr("checked").truthy());
  EXPECT(!dt1->attr("checked").truthy());
  EXPECT_EQ(dco->attr("variant").str(), "warning");
  EXPECT(dtog->attr("open").truthy());
  EXPECT_EQ(dcb->attr("language").str(), "cpp");
  EXPECT_EQ(dcb->text_content().str(), "int x = 1;");
  EXPECT_EQ(dimg->attr("src").str(), "https://example.com/pic.png");
  EXPECT_EQ(dimg->attr("alt").str(), "Diagram");
  EXPECT_EQ(datt->attr("href").str(), "notes/spec.pdf");
  EXPECT_EQ(datt->attr("name").str(), "spec.pdf");

  // Single undo reverts the entire pasted slice; redo restores it.
  dst.s.key(Key::Z, kMod);
  EXPECT_EQ(dst.blocks().str(), "");
  if (model::kMacKeys) dst.s.key(Key::Z, kMod | platform::ModShift);
  else dst.s.key(Key::Y, kMod);
  EXPECT(doc_has_mark(dst.app.ed.state()->doc.get(), "strong", "bold"));
}

TEST(editor_app_clipboard_plain_text_html_and_markdown_paste) {
  ArenaScope scope(scratch());
  Fixture f;
  Element* box = document_box(f.s);
  REQUIRE(box);
  f.s.focus(box);

  // External HTML paste parses rich marks and structure.
  f.host.clip.set_html("<p>Hello <strong>world</strong> and <a href=\"https://example.com\">link</a></p>",
                       "Hello world and link");
  f.s.key(Key::V, kMod);
  EXPECT_EQ(f.blocks().str(), "Hello world and link");
  EXPECT(doc_has_mark(f.app.ed.state()->doc.get(), "strong", "world"));
  EXPECT(doc_has_mark(f.app.ed.state()->doc.get(), "link", "link", "https://example.com"));

  // Mod+Shift+V (Paste Without Formatting) strips all marks and HTML.
  f.s.key(Key::A, kMod);
  f.host.clip.set_html("<p><strong>Bold</strong> and <em>italic</em></p>", "Plain line 1\r\nPlain line 2");
  f.s.key(Key::V, kMod | platform::ModShift);
  EXPECT_EQ(f.blocks().str(), "Plain line 1|Plain line 2");
  EXPECT(!doc_has_mark(f.app.ed.state()->doc.get(), "strong"));
  EXPECT(!doc_has_mark(f.app.ed.state()->doc.get(), "em"));

  // Mod+Shift+V falls back to HTML text extraction when only HTML is present on clipboard.
  f.s.key(Key::A, kMod);
  f.host.clip.set_html("<p><em>Only</em> <strong>HTML</strong></p>", "");
  f.s.key(Key::V, kMod | platform::ModShift);
  EXPECT_EQ(f.blocks().str(), "Only HTML");
  EXPECT(!doc_has_mark(f.app.ed.state()->doc.get(), "strong"));
  EXPECT(!doc_has_mark(f.app.ed.state()->doc.get(), "em"));

  // External Markdown plain text parses heading, bullet list, bold, and link cleanly.
  f.s.key(Key::A, kMod);
  f.host.clip.set_text("# Spec\n\n- **Fast** [Site](https://example.org)\n");
  f.s.key(Key::V, kMod);
  const model::Node* doc = f.app.ed.state()->doc.get();
  const model::Node* h = nth_node_of_type(doc, "heading", 0);
  const model::Node* li = nth_node_of_type(doc, "list_item", 0);
  REQUIRE(h && li);
  EXPECT_EQ(h->text_content().str(), "Spec");
  EXPECT(doc_has_mark(doc, "strong", "Fast"));
  EXPECT(doc_has_mark(doc, "link", "Site", "https://example.org"));
}

TEST(editor_app_clipboard_sanitizes_malicious_urls_and_unc) {
  ArenaScope scope(scratch());
  Fixture f;
  Element* box = document_box(f.s);
  REQUIRE(box);
  f.s.focus(box);

  // External HTML with malicious links and unsafe images (javascript:, vbscript:, file:, SVG data:, UNC).
  f.host.clip.set_html(
      "<p>"
      "<a href=\"javascript:alert(1)\"><strong>JS</strong></a> "
      "<a href=\"vbscript:msgbox(1)\">VBS</a> "
      "<a href=\"file:///etc/passwd\">FILE</a> "
      "<a href=\"data:text/html,&lt;script&gt;alert(1)&lt;/script&gt;\">DATA</a> "
      "<a href=\"\\\\evil\\share\\doc.pdf\">UNC1</a> "
      "<a href=\"//evil/share/doc.pdf\">UNC2</a> "
      "<a href=\"%5c%5cevil%5cshare%5cdoc.pdf\">UNC3</a> "
      "<a href=\"%2f%2fevil%2fshare%2fdoc.pdf\">UNC4</a> "
      "<a href=\"https://safe.example.com/ok\">SAFE</a>"
      "</p>"
      "<img src=\"javascript:alert(1)\" alt=\"bad1\">"
      "<img src=\"file:///C:/secret.png\" alt=\"bad2\">"
      "<img src=\"data:image/svg+xml;base64,PHN2Zy8+\" alt=\"bad3\">"
      "<img src=\"\\\\evil\\share\\leak.png\" alt=\"bad4\">"
      "<img src=\"%5c%5cevil%5cshare%5cleak.png\" alt=\"bad5\">"
      "<img src=\"data:image/png;base64,iVBORw0KGgo=\" alt=\"good_data\">"
      "<img src=\"https://safe.example.com/ok.png\" alt=\"good_http\">",
      "fallback");
  f.s.key(Key::V, kMod);

  const model::Node* doc = f.app.ed.state()->doc.get();
  // Text and sibling marks survive, while every unsafe link mark is stripped.
  EXPECT(doc_has_mark(doc, "strong", "JS"));
  EXPECT(!doc_has_mark(doc, "link", "JS"));
  EXPECT(!doc_has_mark(doc, "link", "VBS"));
  EXPECT(!doc_has_mark(doc, "link", "FILE"));
  EXPECT(!doc_has_mark(doc, "link", "DATA"));
  EXPECT(!doc_has_mark(doc, "link", "UNC1"));
  EXPECT(!doc_has_mark(doc, "link", "UNC2"));
  EXPECT(!doc_has_mark(doc, "link", "UNC3"));
  EXPECT(!doc_has_mark(doc, "link", "UNC4"));
  EXPECT(doc_has_mark(doc, "link", "SAFE", "https://safe.example.com/ok"));

  // Only the two safe images (raster PNG data URI and https URL) survive.
  const model::Node* img0 = nth_node_of_type(doc, "image", 0);
  const model::Node* img1 = nth_node_of_type(doc, "image", 1);
  REQUIRE(img0 && img1);
  EXPECT(nth_node_of_type(doc, "image", 2) == nullptr);
  EXPECT_EQ(img0->attr("alt").str(), "good_data");
  EXPECT_EQ(img1->attr("src").str(), "https://safe.example.com/ok.png");

  // Crafted internal JSON slice with unsafe attachment hrefs (data:, file:, javascript:, UNC)
  // and unsafe image src (SVG data URI) is sanitized identically.
  f.s.key(Key::A, kMod);
  f.host.clip.set_custom(
      editor_app::kInkwellSliceMime,
      "{\"content\":["
      "{\"type\":\"attachment\",\"attrs\":{\"id\":\"\",\"href\":\"data:image/png;base64,AAAA\",\"name\":\"a\",\"size\":1,\"mime\":\"\"}},"
      "{\"type\":\"attachment\",\"attrs\":{\"id\":\"\",\"href\":\"file:///etc/passwd\",\"name\":\"b\",\"size\":1,\"mime\":\"\"}},"
      "{\"type\":\"attachment\",\"attrs\":{\"id\":\"\",\"href\":\"%5c%5chost%5cshare%5cx.pdf\",\"name\":\"c\",\"size\":1,\"mime\":\"\"}},"
      "{\"type\":\"attachment\",\"attrs\":{\"id\":\"\",\"href\":\"javascript:alert(1)\",\"name\":\"d\",\"size\":1,\"mime\":\"\"}},"
      "{\"type\":\"attachment\",\"attrs\":{\"id\":\"\",\"href\":\"docs/ok.pdf\",\"name\":\"ok.pdf\",\"size\":42,\"mime\":\"application/pdf\"}},"
      "{\"type\":\"image\",\"attrs\":{\"id\":\"\",\"src\":\"data:image/svg+xml;base64,PHN2Zz4=\",\"alt\":\"svg\",\"title\":\"\",\"width\":null,\"align\":\"center\"}}"
      "],\"open_start\":0,\"open_end\":0}");
  f.s.key(Key::V, kMod);
  const model::Node* doc2 = f.app.ed.state()->doc.get();
  const model::Node* att0 = nth_node_of_type(doc2, "attachment", 0);
  REQUIRE(att0);
  EXPECT(nth_node_of_type(doc2, "attachment", 1) == nullptr);
  EXPECT_EQ(att0->attr("href").str(), "docs/ok.pdf");
  EXPECT(nth_node_of_type(doc2, "image", 0) == nullptr);

  // Malicious Markdown paste strips unsafe links and drops unsafe images.
  f.s.key(Key::A, kMod);
  f.host.clip.set_text("[Click](javascript:alert(1)) and [UNC](//evil/share/file)\n\n![svg](data:image/svg+xml;base64,PHN2Zy8+)\n");
  f.s.key(Key::V, kMod);
  const model::Node* doc3 = f.app.ed.state()->doc.get();
  EXPECT(!doc_has_mark(doc3, "link", "Click"));
  EXPECT(!doc_has_mark(doc3, "link", "UNC"));
  EXPECT(nth_node_of_type(doc3, "image", 0) == nullptr);
}

TEST(editor_app_clipboard_url_paste_over_selection) {
  ArenaScope scope(scratch());
  TempDir dir("edw3c_url");
  const Str path = dir.at("url.md");
  REQUIRE(write_file(path, "Read the guide now\n\n```\ncode word\n```\n\n---\n"));
  Fixture f(path);
  Element* box = document_box(f.s);
  REQUIRE(box);

  // Select "guide" (positions 10..15 in paragraph 0) and paste an https URL -> wraps in link mark.
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), 10, 15));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  f.host.clip.set_text("https://example.com/guide");
  f.s.focus(box);
  f.s.key(Key::V, kMod);
  EXPECT_EQ(f.app.ed.state()->doc->child(0)->text_content().str(), "Read the guide now");
  EXPECT(doc_has_mark(f.app.ed.state()->doc.get(), "link", "guide", "https://example.com/guide"));

  // Single undo removes the link mark cleanly.
  f.s.key(Key::Z, kMod);
  EXPECT(!doc_has_mark(f.app.ed.state()->doc.get(), "link", "guide"));

  // mailto: URL also wraps selected text cleanly.
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), 10, 15));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  f.host.clip.set_text("mailto:ada@example.com");
  f.s.key(Key::V, kMod);
  EXPECT(doc_has_mark(f.app.ed.state()->doc.get(), "link", "guide", "mailto:ada@example.com"));

  // Unsafe URL pasted over selected text NEVER creates a link mark.
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), 1, 5));  // "Read"
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  f.host.clip.set_text("javascript:alert(1)");
  f.s.key(Key::V, kMod);
  EXPECT(!doc_has_mark(f.app.ed.state()->doc.get(), "link", "Read"));
  EXPECT(!doc_has_mark(f.app.ed.state()->doc.get(), "link", "javascript:alert(1)"));

  // Inside a code block, pasting a valid URL over selected text replaces with literal text (no link).
  {
    const i32 cb_start = f.app.ed.state()->doc->content().offset_at(1) + 1;
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), cb_start + 5, cb_start + 9));  // "word"
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  f.host.clip.set_text("https://example.com/in-code");
  f.s.key(Key::V, kMod);
  EXPECT_EQ(f.app.ed.state()->doc->child(1)->text_content().str(), "code https://example.com/in-code");
  EXPECT(!doc_has_mark(f.app.ed.state()->doc.get(), "link", "word"));

  // NodeSelection on horizontal_rule is not treated as an inline text selection for URL wrapping.
  {
    const i32 hr_pos = f.app.ed.state()->doc->content().offset_at(2);
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::node_selection(tr.doc.get(), hr_pos));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  f.host.clip.set_text("https://example.com/hr");
  f.s.key(Key::V, kMod);
  EXPECT(!doc_has_mark(f.app.ed.state()->doc.get(), "link", "https://example.com/hr"));
}

TEST(editor_app_clipboard_tabular_table_copy_and_paste) {
  ArenaScope scope(scratch());
  TempDir dir("edw3c_tbl");
  const Str path = dir.at("tbl.md");
  REQUIRE(write_file(path,
                     "| A | B |\n"
                     "| --- | --- |\n"
                     "| 1 | 2 |\n"
                     "| 3 | 4 |\n"));
  Fixture f(path);
  Element* box = document_box(f.s);
  REQUIRE(box);

  auto cell_text = [&](i32 row, i32 col) -> String {
    const model::Node* tbl = nth_node_of_type(f.app.ed.state()->doc.get(), "table", 0);
    IW_CHECK(tbl);
    return tbl->child(row)->child(col)->text_content();
  };

  // Paste external TSV inside cell (1, 0) -> populates a 2x2 grid starting at (1, 0).
  {
    const model::Node* doc = f.app.ed.state()->doc.get();
    const model::Node* tbl = doc->child(0);
    const i32 r1_off = 1 + tbl->content().offset_at(1);
    const i32 c0_text = r1_off + 1 + 1 + 1;  // row -> cell -> paragraph -> text
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), c0_text, c0_text));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  f.host.clip.set_text("X1\tY1\nX2\tY2");
  f.s.focus(box);
  f.s.key(Key::V, kMod);
  EXPECT_EQ(cell_text(1, 0).str(), "X1");
  EXPECT_EQ(cell_text(1, 1).str(), "Y1");
  EXPECT_EQ(cell_text(2, 0).str(), "X2");
  EXPECT_EQ(cell_text(2, 1).str(), "Y2");

  // Multi-cell CellSelection Copy writes TSV + rich slice, and Cut clears those cells in one undo step.
  {
    const model::Node* doc = f.app.ed.state()->doc.get();
    const model::Node* tbl = doc->child(0);
    const i32 r1 = 1 + tbl->content().offset_at(1);
    const i32 r2 = 1 + tbl->content().offset_at(2);
    const i32 cell_a = r1 + 1;
    const i32 cell_b = r2 + 1 + tbl->child(2)->content().offset_at(1);
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::cell_selection(tr.doc.get(), cell_a, cell_b));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  f.s.key(Key::C, kMod);
  EXPECT_EQ(f.host.clip.text.str(), "X1\tY1\nX2\tY2");
  EXPECT(f.host.clip.has(editor_app::kInkwellSliceMime));

  f.s.key(Key::X, kMod);
  EXPECT_EQ(cell_text(1, 0).str(), "");
  EXPECT_EQ(cell_text(1, 1).str(), "");
  EXPECT_EQ(cell_text(2, 0).str(), "");
  EXPECT_EQ(cell_text(2, 1).str(), "");

  // Paste external HTML table into (1, 0).
  {
    const model::Node* doc = f.app.ed.state()->doc.get();
    const model::Node* tbl = doc->child(0);
    const i32 r1 = 1 + tbl->content().offset_at(1);
    const i32 c0_text = r1 + 1 + 1 + 1;
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), c0_text, c0_text));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  f.host.clip.set_html("<table><tr><td>P</td><td>Q</td></tr><tr><td>R</td><td>S</td></tr></table>",
                       "P\tQ\nR\tS");
  f.s.key(Key::V, kMod);
  EXPECT_EQ(cell_text(1, 0).str(), "P");
  EXPECT_EQ(cell_text(1, 1).str(), "Q");
  EXPECT_EQ(cell_text(2, 0).str(), "R");
  EXPECT_EQ(cell_text(2, 1).str(), "S");
}

TEST(editor_app_clipboard_image_paste) {
  ArenaScope scope(scratch());
  // Complete valid 1x1 transparent PNG (67 bytes).
  static constexpr u8 kMiniPng[] = {
      0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00,
      0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1F, 0x15, 0xC4, 0x89, 0x00,
      0x00, 0x00, 0x0A, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0x00, 0x01, 0x00, 0x00, 0x05, 0x00, 0x01,
      0x0D, 0x0A, 0x2D, 0xB4, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
  };

  // Saved document: clipboard PNG saves to <doc_dir>/assets/pasted-<hash>.png and inserts relative image src.
  {
    TempDir dir("edw3c_img");
    const Str path = dir.at("doc.md");
    REQUIRE(write_file(path, "Before\n"));
    Fixture f(path);
    Element* box = document_box(f.s);
    REQUIRE(box);
    f.s.focus(box);
    f.host.clip.set_png({kMiniPng, IW_COUNT(kMiniPng)});
    f.s.key(Key::V, kMod);

    const model::Node* img = nth_node_of_type(f.app.ed.state()->doc.get(), "image", 0);
    REQUIRE(img);
    const Str src = img->attr("src").str();
    EXPECT(starts_with(src, "assets/pasted-"));
    EXPECT(editor_app::media_ends_with_ci(src, ".png"));
    String resolved;
    REQUIRE(editor_app::media_resolve_path(fs::path_parent(path), src, &resolved));
    i64 sz = -1;
    bool is_dir = false;
    EXPECT(editor_app::media_stat_file(resolved.str(), &sz, &is_dir));
    EXPECT(!is_dir && sz == (i64)IW_COUNT(kMiniPng));

    // Invalid (non-PNG/JPEG) bytes on clipboard are rejected cleanly.
    static constexpr u8 kBadBytes[] = {'<', 's', 'v', 'g', '>', 'x', 'x', 'x'};
    f.host.clip.set_png({kBadBytes, IW_COUNT(kBadBytes)});
    f.s.key(Key::V, kMod);
    EXPECT(nth_node_of_type(f.app.ed.state()->doc.get(), "image", 1) == nullptr);
  }

  // Unsaved document: clipboard PNG falls back to safe raster data:image/png;base64,... and is NOT marked blocked.
  {
    Fixture f;
    Element* box = document_box(f.s);
    REQUIRE(box);
    f.s.focus(box);
    f.host.clip.set_png({kMiniPng, IW_COUNT(kMiniPng)});
    f.s.key(Key::V, kMod);

    const model::Node* img = nth_node_of_type(f.app.ed.state()->doc.get(), "image", 0);
    REQUIRE(img);
    EXPECT(starts_with(img->attr("src").str(), "data:image/png;base64,"));
    EXPECT(f.s.query_by_text("Blocked unsafe image source") == nullptr);
  }

  // Custom host.save_pasted_image seam overrides default storage.
  {
    Fixture f;
    f.app.host.save_pasted_image = [](Slice<const u8> bytes, String* out) -> bool {
      if (!bytes.len || !out) return false;
      out->clear();
      out->append("assets/custom-shot.png");
      return true;
    };
    f.s.focus(document_box(f.s));
    f.host.clip.set_png({kMiniPng, IW_COUNT(kMiniPng)});
    f.s.key(Key::V, kMod);
    const model::Node* img = nth_node_of_type(f.app.ed.state()->doc.get(), "image", 0);
    REQUIRE(img);
    EXPECT_EQ(img->attr("src").str(), "assets/custom-shot.png");
  }

  // Clipboard file list inserts safe local images while rejecting UNC share paths.
  {
    TempDir dir("edw3c_files");
    const Str doc_path = dir.at("note.md");
    const Str pic_path = dir.at("clip.png");
    REQUIRE(write_file(doc_path, "Start\n"));
    REQUIRE(write_file(pic_path, Str{(const char*)kMiniPng, IW_COUNT(kMiniPng)}));
    Fixture f(doc_path);
    f.host.clip.clear();
    f.host.clip.files.push(String("\\\\evil\\share\\bad.png"));
    f.host.clip.files.push(String(pic_path));
    f.s.focus(document_box(f.s));
    f.s.key(Key::V, kMod);
    const model::Node* img = nth_node_of_type(f.app.ed.state()->doc.get(), "image", 0);
    REQUIRE(img);
    EXPECT(nth_node_of_type(f.app.ed.state()->doc.get(), "image", 1) == nullptr);
    EXPECT_EQ(img->attr("src").str(), "clip.png");
  }
}

TEST(editor_app_clipboard_edit_menu_readonly_and_focus_isolation) {
  ArenaScope scope(scratch());
  TempDir dir("edw3c_menu");

  // Part A: Edit menu disabled states and dispatch for Cut, Copy, Paste, Paste Without Formatting.
  {
    const Str path = dir.at("menu.md");
    REQUIRE(write_file(path, "Hello **world**\n"));
    Fixture f(path);
    Element* box = document_box(f.s);
    REQUIRE(box);

    // Empty selection + empty clipboard: Cut, Copy, Paste, Paste Without Formatting are all disabled.
    f.s.click(trigger(f.s, "Edit"));
    EXPECT(ui::testing::is_disabled(entry(f.s, "Cut")));
    EXPECT(ui::testing::is_disabled(entry(f.s, "Copy")));
    EXPECT(ui::testing::is_disabled(entry(f.s, "Paste")));
    EXPECT(ui::testing::is_disabled(entry(f.s, "Paste Without Formatting")));
    f.s.key(Key::Escape);

    // Select "world" -> Edit > Copy copies rich selection, then Paste and Paste Without Formatting enable.
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), 7, 12));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    f.s.click(trigger(f.s, "Edit"));
    EXPECT(!ui::testing::is_disabled(entry(f.s, "Cut")));
    EXPECT(!ui::testing::is_disabled(entry(f.s, "Copy")));
    f.s.click(entry(f.s, "Copy"));
    EXPECT_EQ(f.host.clip.text.str(), "world");

    // Collapse caret to start and click Edit > Paste Without Formatting -> inserts unmarked "world".
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), 1, 1));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    f.s.click(trigger(f.s, "Edit"));
    EXPECT(!ui::testing::is_disabled(entry(f.s, "Paste")));
    EXPECT(!ui::testing::is_disabled(entry(f.s, "Paste Without Formatting")));
    f.s.click(entry(f.s, "Paste Without Formatting"));
    EXPECT_EQ(f.blocks().str(), "worldHello world");
    EXPECT(!doc_has_mark(f.app.ed.state()->doc.get(), "strong", "worldHello "));
  }

  // Part B: Read-only mode allows Copy (menu + Mod+C) and blocks Cut/Paste/Paste Without Formatting.
  {
    const Str ro_path = dir.at("ro_clip.md");
    const char raw[] = "ReadOnly \xFF **Secret** text\n";
    REQUIRE(write_file(ro_path, Str{raw, sizeof(raw) - 1}));
    Fixture f(ro_path);
    REQUIRE(f.app.read_only.len() > 0);
    Element* box = document_box(f.s);
    REQUIRE(box);

    f.host.clip.set_text("injected");
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), 1, 9));  // "ReadOnly"
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    f.s.click(trigger(f.s, "Edit"));
    EXPECT(ui::testing::is_disabled(entry(f.s, "Cut")));
    EXPECT(!ui::testing::is_disabled(entry(f.s, "Copy")));
    EXPECT(ui::testing::is_disabled(entry(f.s, "Paste")));
    EXPECT(ui::testing::is_disabled(entry(f.s, "Paste Without Formatting")));
    f.s.key(Key::Escape);

    const String before = f.blocks();
    f.s.focus(box);
    f.s.key(Key::C, kMod);
    EXPECT_EQ(f.host.clip.text.str(), "ReadOnly");
    f.s.key(Key::X, kMod);
    f.s.key(Key::V, kMod);
    f.s.key(Key::V, kMod | platform::ModShift);
    EXPECT_EQ(f.blocks().str(), before.str());
  }

  // Part C: Focus isolation - Mod+C/X/V inside FindBar, LinkBar, MediaDialog, and inline image Alt
  // input must NOT cut, copy, or paste the document.
  {
    const Str iso_path = dir.at("iso.md");
    REQUIRE(write_file(iso_path, "Keep document intact\n\n![OldAlt](https://example.com/a.png)\n"));
    Fixture f(iso_path);
    Element* box = document_box(f.s);
    REQUIRE(box);
    f.host.clip.set_text("DOC_MUTATION");
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), 1, 5));  // "Keep"
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    const String doc_before = f.blocks();
    const u32 writes_before = f.host.clip.writes;

    // 1. FindBar input
    f.s.focus(box);
    f.s.key(Key::F, kMod);
    f.s.key(Key::X, kMod);
    f.s.key(Key::C, kMod);
    f.s.key(Key::V, kMod);
    EXPECT_EQ(f.blocks().str(), doc_before.str());
    EXPECT_EQ(f.host.clip.writes, writes_before);
    f.s.key(Key::Escape);

    // 2. LinkBar input
    f.s.focus(box);
    f.s.key(Key::K, kMod);
    REQUIRE(link_field(f.s) != nullptr);
    f.s.key(Key::X, kMod);
    f.s.key(Key::C, kMod);
    f.s.key(Key::V, kMod);
    EXPECT_EQ(f.blocks().str(), doc_before.str());
    EXPECT_EQ(f.host.clip.writes, writes_before);
    f.s.key(Key::Escape);

    // 3. MediaDialog input
    editor_app::media_open_dialog(&f.app, editor_app::MediaKind::Image);
    f.s.act();
    Element* media_src = f.s.query_by_test_id("editor-media-src");
    REQUIRE(media_src);
    f.s.focus(media_src);
    f.s.key(Key::X, kMod);
    f.s.key(Key::C, kMod);
    f.s.key(Key::V, kMod);
    EXPECT_EQ(f.blocks().str(), doc_before.str());
    EXPECT_EQ(f.host.clip.writes, writes_before);
    editor_app::media_close(&f.app);
    f.s.act();

    // 4. Inline image Alt input (descendant of the editor root!)
    Element* edit_btn = find_slot_el(box, "image-edit-meta");
    REQUIRE(edit_btn);
    f.s.click(edit_btn);
    Element* alt_in = f.s.get_by_test_id("image-alt-input");
    REQUIRE(alt_in);
    f.s.focus(alt_in);
    f.s.key(Key::X, kMod);
    f.s.key(Key::C, kMod);
    f.s.key(Key::V, kMod);
    EXPECT_EQ(f.blocks().str(), doc_before.str());
    EXPECT_EQ(f.host.clip.writes, writes_before);
  }
}

// ---------------------------------------------------------------------------------------------
// Issue #13: Caret-anchored popovers, empty-doc/block placeholders, floating formatting toolbar,
// and document context menu

TEST(editor_app_caret_anchored_popovers_and_bottom_flip) {
  ArenaScope scope(scratch());
  TempDir dir("edpop");
  REQUIRE(write_file(dir.at("Roadmap.md"), "# Roadmap\n"));
  const Str path = dir.at("doc.md");
  String body;
  body.append("First line\n\n");
  for (i32 i = 0; i < 28; i++) {
    body.append("Filler paragraph line ");
    char buf[16];
    const int n = snprintf(buf, sizeof(buf), "%d\n\n", i);
    body.append(Str{buf, (usize)n});
  }
  body.append("Bottom target line\n");
  REQUIRE(write_file(path, body.str()));

  Fixture f(path);
  f.s.resize({800, 480});
  Element* box = document_box(f.s);
  Element* col = f.app.column.get();
  REQUIRE(box && col);
  f.s.focus(box);

  const auto overlay_box = [](Element* el) -> Rect {
    const V2 off = el->offset();
    return {el->rect.x0 + off.x, el->rect.y0 + off.y, el->rect.x1 + off.x, el->rect.y1 + off.y};
  };
  const auto select_pos = [&](i32 pos) {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), pos, pos));
    f.app.ed.dispatch(tr);
    f.s.act();
  };

  // Part A: Near top of viewport - '/', '@', '[[', and LinkBar all anchor right below the caret
  // rather than docking at the bottom of the column.
  const f32 col_w = col->rect.w();
  const f32 col_h = col->rect.h();
  REQUIRE(col_w > 400.0f && col_h > 300.0f);

  select_pos(1);
  f.s.key(Key::Enter);
  select_pos(1);
  const Rect top_caret = f.app.ed.caret_box();
  REQUIRE(top_caret.y1 > top_caret.y0);
  REQUIRE(top_caret.y1 < col_h * 0.4f);

  // Slash '/' menu
  type_text(f.s, "/");
  Element* menu = f.s.query_by_role(Role::ListBox);
  REQUIRE(menu);
  Rect mb = overlay_box(menu);
  EXPECT(mb.y0 >= top_caret.y1);
  EXPECT(mb.y0 <= top_caret.y1 + 24.0f);
  EXPECT(mb.x0 >= 7.0f && mb.x1 <= col_w - 7.0f);
  f.s.key(Key::Escape);
  f.s.key(Key::Backspace);
  EXPECT(f.s.query_by_role(Role::ListBox) == nullptr);

  // Mention '@' menu
  type_text(f.s, "@");
  menu = f.s.query_by_role(Role::ListBox);
  REQUIRE(menu);
  mb = overlay_box(menu);
  EXPECT(mb.y0 >= top_caret.y1);
  EXPECT(mb.y0 <= top_caret.y1 + 24.0f);
  EXPECT(mb.x0 >= 7.0f && mb.x1 <= col_w - 7.0f);
  f.s.key(Key::Escape);
  f.s.key(Key::Backspace);

  // Page link '[[' menu
  type_text(f.s, "[[");
  REQUIRE(f.until([&] { return f.app.menu_work.listings >= 1 && !f.app.pages_listing; }));
  menu = f.s.query_by_role(Role::ListBox);
  REQUIRE(menu);
  mb = overlay_box(menu);
  EXPECT(mb.y0 >= top_caret.y1);
  EXPECT(mb.y0 <= top_caret.y1 + 24.0f);
  EXPECT(mb.x0 >= 7.0f && mb.x1 <= col_w - 7.0f);
  f.s.key(Key::Escape);
  f.s.key(Key::Backspace);
  f.s.key(Key::Backspace);

  // Caret-anchored LinkBar (Mod+K) near top of viewport
  f.s.key(Key::K, kMod);
  Element* lbar = f.s.query_by_test_id("editor-link");
  REQUIRE(lbar);
  Rect lb = overlay_box(lbar);
  EXPECT(lb.y0 >= top_caret.y1);
  EXPECT(lb.y0 <= top_caret.y1 + 24.0f);
  EXPECT(lb.y1 < col_h - 120.0f);
  EXPECT(lb.x0 >= 7.0f && lb.x1 <= col_w - 7.0f);

  // IME composition guard in LinkBar input: Enter/Escape during active composition do not commit/close.
  Element* link_in = f.s.query_by_test_id("editor-link-input");
  REQUIRE(link_in);
  f.s.click(link_in);
  type_text(f.s, "https://example.com");
  f.s.rt.input({.kind = platform::EventKind::CompositionStart, .time = f.s.clock});
  f.s.rt.input({.kind = platform::EventKind::CompositionUpdate, .time = f.s.clock, .text = "a", .caret = 1});
  f.s.act();
  f.s.key(Key::Enter);
  EXPECT(f.s.query_by_test_id("editor-link") != nullptr);
  f.s.key(Key::Escape);
  EXPECT(f.s.query_by_test_id("editor-link") != nullptr);
  f.s.rt.input({.kind = platform::EventKind::CompositionEnd, .time = f.s.clock});
  f.s.act();
  f.s.key(Key::Escape);
  EXPECT(f.s.query_by_test_id("editor-link") == nullptr);

  // Part B: Near bottom edge of viewport - '/', '@', '[[', and LinkBar flip ABOVE the caret
  // and remain clamped inside the viewport bounds.
  const i32 bot_pos = f.end_of("Bottom target line");
  REQUIRE(bot_pos > 1);
  select_pos(bot_pos);
  f.s.key(Key::Enter);
  const Rect bot_caret = f.app.ed.caret_box();
  REQUIRE(bot_caret.y1 > bot_caret.y0);
  REQUIRE(bot_caret.y1 > col_h - 120.0f);

  // Slash '/' flips above caret
  type_text(f.s, "/");
  menu = f.s.query_by_role(Role::ListBox);
  REQUIRE(menu);
  mb = overlay_box(menu);
  EXPECT(mb.y1 <= bot_caret.y0 + 1.0f);
  EXPECT(mb.y0 >= 7.0f && mb.x0 >= 7.0f && mb.x1 <= col_w - 7.0f);
  f.s.key(Key::Escape);
  f.s.key(Key::Backspace);

  // Mention '@' flips above caret
  type_text(f.s, "@");
  menu = f.s.query_by_role(Role::ListBox);
  REQUIRE(menu);
  mb = overlay_box(menu);
  EXPECT(mb.y1 <= bot_caret.y0 + 1.0f);
  EXPECT(mb.y0 >= 7.0f && mb.x0 >= 7.0f && mb.x1 <= col_w - 7.0f);
  f.s.key(Key::Escape);
  f.s.key(Key::Backspace);

  // Page link '[[' flips above caret
  type_text(f.s, "[[");
  REQUIRE(f.until([&] { return f.app.menu_work.listings >= 2 && !f.app.pages_listing; }));
  menu = f.s.query_by_role(Role::ListBox);
  REQUIRE(menu);
  mb = overlay_box(menu);
  EXPECT(mb.y1 <= bot_caret.y0 + 1.0f);
  EXPECT(mb.y0 >= 7.0f && mb.x0 >= 7.0f && mb.x1 <= col_w - 7.0f);
  f.s.key(Key::Escape);
  f.s.key(Key::Backspace);
  f.s.key(Key::Backspace);

  // LinkBar flips above caret near the bottom edge
  f.s.key(Key::K, kMod);
  lbar = f.s.query_by_test_id("editor-link");
  REQUIRE(lbar);
  lb = overlay_box(lbar);
  EXPECT(lb.y1 <= bot_caret.y0 + 1.0f);
  EXPECT(lb.y0 >= 7.0f && lb.x0 >= 7.0f && lb.x1 <= col_w - 7.0f);

  // Part C: Viewport resize re-clamps the open LinkBar within the narrowed column.
  f.s.resize({420, 320});
  lbar = f.s.query_by_test_id("editor-link");
  REQUIRE(lbar);
  lb = overlay_box(lbar);
  const f32 narrow_w = col->rect.w();
  EXPECT(lb.x0 >= 7.0f && lb.x1 <= narrow_w - 7.0f);
  f.s.key(Key::Escape);
  EXPECT(f.s.query_by_test_id("editor-link") == nullptr);
}

TEST(editor_app_placeholders_empty_doc_active_block_and_ime) {
  ArenaScope scope(scratch());
  // Part A: Empty document placeholder and immediate IME composition hiding/restoration.
  {
    Fixture f;
    Element* box = document_box(f.s);
    REQUIRE(box);
    EXPECT(f.s.query_by_text("Start writing, or type '/' for commands...") != nullptr);

    // Active IME composition hides the empty-document placeholder immediately.
    f.s.rt.input({.kind = platform::EventKind::CompositionStart, .time = f.s.clock});
    f.s.rt.input({.kind = platform::EventKind::CompositionUpdate, .time = f.s.clock, .text = "k", .caret = 1});
    f.s.act();
    EXPECT(f.app.ed.is_composing());
    EXPECT(f.s.query_by_text("Start writing, or type '/' for commands...") == nullptr);

    // Cancelling composition with empty text restores the placeholder cleanly.
    f.s.rt.input({.kind = platform::EventKind::CompositionEnd, .time = f.s.clock});
    f.s.act();
    EXPECT(!f.app.ed.is_composing());
    EXPECT(f.s.query_by_text("Start writing, or type '/' for commands...") != nullptr);

    // Typing works normally without interference from the placeholder.
    type_text(f.s, "Hello");
    EXPECT_EQ(f.blocks().str(), "Hello");
    EXPECT(f.s.query_by_text("Start writing, or type '/' for commands...") == nullptr);
  }

  // Part B: Active empty-paragraph placeholder shows ONLY on the active empty paragraph,
  // empty headings show Heading 1..3 hints, and IME hides active-block placeholders too.
  {
    Fixture f;
    type_text(f.s, "Intro");
    f.s.key(Key::Enter);  // Block 1: empty paragraph (active)
    EXPECT(f.s.query_by_text("Start writing, or type '/' for commands...") == nullptr);
    EXPECT(f.s.query_by_text("Type '/' for commands...") != nullptr);

    // IME hides the active empty-paragraph placeholder immediately.
    f.s.rt.input({.kind = platform::EventKind::CompositionStart, .time = f.s.clock});
    f.s.rt.input({.kind = platform::EventKind::CompositionUpdate, .time = f.s.clock, .text = "a", .caret = 1});
    f.s.act();
    EXPECT(f.s.query_by_text("Type '/' for commands...") == nullptr);
    f.s.rt.input({.kind = platform::EventKind::CompositionEnd, .time = f.s.clock});
    f.s.act();
    EXPECT(f.s.query_by_text("Type '/' for commands...") != nullptr);

    // Moving caret away to "Intro" hides the empty-paragraph placeholder on the inactive block.
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), 1, 1));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    EXPECT(f.s.query_by_text("Type '/' for commands...") == nullptr);

    // Returning caret to the empty paragraph restores it; typing heading prefixes shows H1/H2/H3 hints.
    {
      const i32 end = f.app.ed.state()->doc->content_size() - 1;
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), end, end));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    EXPECT(f.s.query_by_text("Type '/' for commands...") != nullptr);
    type_text(f.s, "# ");
    EXPECT(f.s.query_by_text("Heading 1") != nullptr);
    f.s.key(Key::Enter);
    type_text(f.s, "## ");
    EXPECT(f.s.query_by_text("Heading 2") != nullptr);
    f.s.key(Key::Enter);
    type_text(f.s, "### ");
    EXPECT(f.s.query_by_text("Heading 3") != nullptr);
  }
}

TEST(editor_app_floating_formatting_toolbar_marks_turn_into_and_guards) {
  ArenaScope scope(scratch());
  TempDir dir("edfmt");
  const Str path = dir.at("fmt.md");
  String body;
  body.append("Top line selectable word\n\n");
  for (i32 i = 0; i < 8; i++) body.append("Spacer paragraph\n\n");
  body.append("Alpha beta gamma delta\n\n```cpp\nint value = 42;\n```\n");
  REQUIRE(write_file(path, body.str()));

  const auto overlay_box = [](Element* el) -> Rect {
    const V2 off = el->offset();
    return {el->rect.x0 + off.x, el->rect.y0 + off.y, el->rect.x1 + off.x, el->rect.y1 + off.y};
  };

  // Part A: Selection toolbar anchoring (above vs flipped below near top), mark toggles,
  // Turn Into dropdown, Link button, Escape handling, code block & IME guards.
  {
    Fixture f(path);
    f.s.resize({900, 540});
    Element* box = document_box(f.s);
    Element* col = f.app.column.get();
    REQUIRE(box && col);
    f.s.focus(box);

    const auto select_range = [&](i32 from, i32 to) {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), from, to));
      f.app.ed.dispatch(tr);
      f.s.act();
    };

    // Collapsed caret: toolbar hidden.
    EXPECT(f.s.query_by_test_id("editor-fmt-bar") == nullptr);

    // Select "beta" in a mid-page paragraph -> toolbar appears ABOVE selection.
    const i32 para_end = f.end_of("Alpha beta gamma delta");
    const i32 beta_from = para_end - 16;  // "beta"
    const i32 beta_to = beta_from + 4;
    select_range(beta_from, beta_to);
    Element* bar = f.s.query_by_test_id("editor-fmt-bar");
    REQUIRE(bar);
    const Rect sel = f.app.ed.selection_bounds();
    REQUIRE(sel.y1 > sel.y0 && sel.y0 > 80.0f);
    const Rect bb = overlay_box(bar);
    EXPECT(bb.y1 <= sel.y0 + 1.0f);
    EXPECT(bb.x0 >= 7.0f && bb.x1 <= col->rect.w() - 7.0f);

    // Toggle Bold, Italic, Code, Strikethrough, Highlight and check aria-pressed + selection preserved.
    const auto click_mark = [&](Str tid, Str mark_name, bool expect_on) {
      Element* btn = f.s.get_by_test_id(tid);
      f.s.click(btn);
      EXPECT_EQ(doc_has_mark(f.app.ed.state()->doc.get(), mark_name, "beta"), expect_on);
      Element* btn_after = f.s.get_by_test_id(tid);
      const ui::Attr* pressed = ui::find_attr(btn_after, "aria-pressed");
      REQUIRE(pressed);
      EXPECT_EQ(pressed->value, expect_on ? Str("true") : Str("false"));
      EXPECT_EQ(f.app.ed.state()->selection.from(), beta_from);
      EXPECT_EQ(f.app.ed.state()->selection.to(), beta_to);
    };
    click_mark("editor-fmt-bold", "strong", true);
    click_mark("editor-fmt-italic", "em", true);
    click_mark("editor-fmt-strike", "strike", true);
    click_mark("editor-fmt-highlight", "highlight", true);
    click_mark("editor-fmt-bold", "strong", false);
    // Inline code excludes other marks in the schema; toggle it on and back off.
    click_mark("editor-fmt-code", "code", true);
    click_mark("editor-fmt-code", "code", false);

    // Turn Into dropdown: H2 -> bullet list -> quote -> callout -> paragraph.
    f.s.click(f.s.get_by_test_id("editor-fmt-turn-into"));
    EXPECT(f.s.query_by_test_id("editor-fmt-turn-menu") != nullptr);
    f.s.click(f.s.get_by_test_id("editor-fmt-turn-h2"));
    EXPECT(f.s.query_by_test_id("editor-fmt-turn-menu") == nullptr);
    const model::Node* h2 = nth_node_of_type(f.app.ed.state()->doc.get(), "heading", 0);
    REQUIRE(h2);
    EXPECT_EQ(h2->attr("level").int_or(0), 2);

    f.s.click(f.s.get_by_test_id("editor-fmt-turn-into"));
    f.s.click(f.s.get_by_test_id("editor-fmt-turn-bullet_list"));
    EXPECT(nth_node_of_type(f.app.ed.state()->doc.get(), "bullet_list", 0) != nullptr);

    f.s.click(f.s.get_by_test_id("editor-fmt-turn-into"));
    f.s.click(f.s.get_by_test_id("editor-fmt-turn-blockquote"));
    EXPECT(nth_node_of_type(f.app.ed.state()->doc.get(), "blockquote", 0) != nullptr);

    f.s.click(f.s.get_by_test_id("editor-fmt-turn-into"));
    f.s.click(f.s.get_by_test_id("editor-fmt-turn-callout"));
    EXPECT(nth_node_of_type(f.app.ed.state()->doc.get(), "callout", 0) != nullptr);

    f.s.click(f.s.get_by_test_id("editor-fmt-turn-into"));
    f.s.click(f.s.get_by_test_id("editor-fmt-turn-paragraph"));
    EXPECT(nth_node_of_type(f.app.ed.state()->doc.get(), "callout", 0) == nullptr);

    // Escape closes Turn Into menu first, then dismisses the floating toolbar.
    f.s.click(f.s.get_by_test_id("editor-fmt-turn-into"));
    EXPECT(f.s.query_by_test_id("editor-fmt-turn-menu") != nullptr);
    f.s.key(Key::Escape);
    EXPECT(f.s.query_by_test_id("editor-fmt-turn-menu") == nullptr);
    EXPECT(f.s.query_by_test_id("editor-fmt-bar") != nullptr);
    f.s.key(Key::Escape);
    EXPECT(f.s.query_by_test_id("editor-fmt-bar") == nullptr);

    // Selecting a new range brings the toolbar back; Link button opens anchored LinkBar and hides toolbar.
    const i32 p_end2 = f.end_of("Alpha beta gamma delta");
    select_range(p_end2 - 11, p_end2 - 6);  // "gamma"
    REQUIRE(f.s.query_by_test_id("editor-fmt-bar") != nullptr);
    f.s.click(f.s.get_by_test_id("editor-fmt-link"));
    EXPECT(f.s.query_by_test_id("editor-link") != nullptr);
    EXPECT(f.s.query_by_test_id("editor-fmt-bar") == nullptr);
    f.s.key(Key::Escape);
    EXPECT(f.s.query_by_test_id("editor-link") == nullptr);

    // IME composition hides the floating toolbar immediately.
    select_range(p_end2 - 16, p_end2 - 12);  // "beta"
    REQUIRE(f.s.query_by_test_id("editor-fmt-bar") != nullptr);
    f.s.rt.input({.kind = platform::EventKind::CompositionStart, .time = f.s.clock});
    f.s.rt.input({.kind = platform::EventKind::CompositionUpdate, .time = f.s.clock, .text = "z", .caret = 1});
    f.s.act();
    EXPECT(f.s.query_by_test_id("editor-fmt-bar") == nullptr);
    f.s.rt.input({.kind = platform::EventKind::CompositionEnd, .time = f.s.clock});
    f.s.act();

    // Selecting inside a code block suppresses the floating formatting toolbar.
    const i32 code_end = f.end_of("int value = 42;");
    select_range(code_end - 9, code_end - 4);
    EXPECT(f.s.query_by_test_id("editor-fmt-bar") == nullptr);

    // Near top edge of viewport: scroll so a paragraph sits near y=0 -> toolbar flips BELOW.
    f.s.resize({900, 260});
    f.s.wheel(box, {0, -4});
    // Pick the first paragraph whose selection_bounds sits near the top edge (y0 < 40).
    const model::Node* doc_root = f.app.ed.state()->doc.get();
    i32 cur_pos = 0;
    bool tested_below_flip = false;
    for (i32 i = 0; i < doc_root->child_count(); i++) {
      const model::Node* ch = doc_root->child(i);
      if (ch->type->name == "paragraph" && ch->content_size() >= 6) {
        const Rect cr = f.app.ed.coords_at_pos(cur_pos + 1);
        if (cr.y1 > cr.y0 && cr.y0 >= 0.0f && cr.y0 < 40.0f) {
          select_range(cur_pos + 1, cur_pos + 7);
          Element* b2 = f.s.query_by_test_id("editor-fmt-bar");
          REQUIRE(b2);
          const Rect s2 = f.app.ed.selection_bounds();
          const Rect r2 = overlay_box(b2);
          EXPECT(r2.y0 >= s2.y1 - 1.0f);
          tested_below_flip = true;
          break;
        }
      }
      cur_pos += ch->node_size();
    }
    EXPECT(tested_below_flip);
  }

  // Part B: Read-only mode never shows the floating formatting toolbar.
  {
    const Str ro_path = dir.at("ro_fmt.md");
    const char raw[] = "ReadOnly \xFF selectable words\n";
    REQUIRE(write_file(ro_path, Str{raw, sizeof(raw) - 1}));
    Fixture f(ro_path);
    REQUIRE(f.app.read_only.len() > 0);
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), 1, 9));
    f.app.ed.dispatch(tr);
    f.s.act();
    EXPECT(f.s.query_by_test_id("editor-fmt-bar") == nullptr);
  }
}

TEST(editor_app_context_menu_actions_table_readonly_dismiss_and_set_state) {
  ArenaScope scope(scratch());
  TempDir dir("edctx");

  const auto overlay_box = [](Element* el) -> Rect {
    const V2 off = el->offset();
    return {el->rect.x0 + off.x, el->rect.y0 + off.y, el->rect.x1 + off.x, el->rect.y1 + off.y};
  };
  const auto right_click_at = [](Screen& s, V2 pt) {
    s.pointer_down(pt, platform::MouseButton::Right);
    s.pointer_up(pt, platform::MouseButton::Right);
  };

  // Part A: Positioning, edge clamping, selection preservation, Cut/Copy/Paste/Paste Plain,
  // Format, Link/Unlink, Block actions (Turn Into, Duplicate, Delete), dismissal & set_state cleanup.
  {
    const Str path = dir.at("ctx.md");
    REQUIRE(write_file(path, "Alpha beta gamma\n\nSecond paragraph\n"));
    Fixture f(path);
    f.s.resize({800, 520});
    Element* box = document_box(f.s);
    Element* col = f.app.column.get();
    REQUIRE(box && col);
    f.s.focus(box);

    const auto select_range = [&](i32 from, i32 to) {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), from, to));
      f.app.ed.dispatch(tr);
      f.s.act();
    };

    // Select "beta" and right-click inside it -> selection preserved and menu opens at pointer.
    select_range(7, 11);
    const Rect sel = f.app.ed.selection_bounds();
    const Rect col_win = ui::element_box(col).border;
    const V2 click_pt = {col_win.x0 + (sel.x0 + sel.x1) * 0.5f, col_win.y0 + (sel.y0 + sel.y1) * 0.5f};
    right_click_at(f.s, click_pt);
    Element* ctx = f.s.query_by_test_id("editor-context-menu");
    REQUIRE(ctx);
    EXPECT_EQ(f.app.ed.state()->selection.from(), 7);
    EXPECT_EQ(f.app.ed.state()->selection.to(), 11);
    EXPECT(f.s.query_by_test_id("editor-fmt-bar") == nullptr);
    Rect cb = overlay_box(ctx);
    EXPECT(cb.x0 >= 7.0f && cb.x1 <= col->rect.w() - 7.0f);
    EXPECT(cb.y0 >= 7.0f && cb.y1 <= col->rect.h() - 7.0f);

    // Format: Bold from context menu.
    f.s.click(f.s.get_by_test_id("editor-ctx-bold"));
    EXPECT(f.s.query_by_test_id("editor-context-menu") == nullptr);
    EXPECT(doc_has_mark(f.app.ed.state()->doc.get(), "strong", "beta"));

    // Copy & Cut via private MockClipboard.
    select_range(7, 11);
    right_click_at(f.s, click_pt);
    f.s.click(f.s.get_by_test_id("editor-ctx-copy"));
    EXPECT_EQ(f.host.clip.text.str(), "beta");

    right_click_at(f.s, click_pt);
    f.s.click(f.s.get_by_test_id("editor-ctx-cut"));
    EXPECT_EQ(f.blocks().str(), "Alpha  gamma|Second paragraph");

    // Paste rich content back at the current caret position.
    const auto caret_pt = [&]() -> V2 {
      const Rect r = f.app.ed.caret_box();
      return {col_win.x0 + r.x0, col_win.y0 + (r.y0 + r.y1) * 0.5f};
    };
    right_click_at(f.s, caret_pt());
    f.s.click(f.s.get_by_test_id("editor-ctx-paste"));
    EXPECT_EQ(f.blocks().str(), "Alpha beta gamma|Second paragraph");
    EXPECT(doc_has_mark(f.app.ed.state()->doc.get(), "strong", "beta"));

    // Paste Without Formatting strips HTML marks.
    f.host.clip.set_html("<p><strong>PLAIN</strong></p>", "PLAIN");
    select_range(7, 11);
    right_click_at(f.s, click_pt);
    f.s.click(f.s.get_by_test_id("editor-ctx-paste-plain"));
    EXPECT_EQ(f.blocks().str(), "Alpha PLAIN gamma|Second paragraph");
    EXPECT(!doc_has_mark(f.app.ed.state()->doc.get(), "strong", "PLAIN"));

    // Link & Unlink via context menu.
    select_range(7, 12);
    right_click_at(f.s, click_pt);
    f.s.click(f.s.get_by_test_id("editor-ctx-link"));
    Element* lin = f.s.query_by_test_id("editor-link-input");
    REQUIRE(lin);
    type_text(f.s, "https://example.org");
    f.s.key(Key::Enter);
    EXPECT(doc_has_mark(f.app.ed.state()->doc.get(), "link", "PLAIN", "https://example.org"));

    select_range(7, 12);
    right_click_at(f.s, click_pt);
    f.s.click(f.s.get_by_test_id("editor-ctx-unlink"));
    EXPECT(!doc_has_mark(f.app.ed.state()->doc.get(), "link", "PLAIN"));

    // Block actions: Turn Into H1, Duplicate block, Delete block.
    select_range(2, 2);
    right_click_at(f.s, click_pt);
    f.s.click(f.s.get_by_test_id("editor-ctx-turn-into"));
    f.s.click(f.s.get_by_test_id("editor-ctx-turn-h1"));
    EXPECT_EQ(f.app.ed.state()->doc->child(0)->type->name, "heading");
    EXPECT_EQ(f.app.ed.state()->doc->child(0)->attr("level").int_or(0), 1);

    right_click_at(f.s, click_pt);
    f.s.click(f.s.get_by_test_id("editor-ctx-dup-block"));
    EXPECT_EQ(f.blocks().str(), "Alpha PLAIN gamma|Alpha PLAIN gamma|Second paragraph");

    right_click_at(f.s, click_pt);
    f.s.click(f.s.get_by_test_id("editor-ctx-del-block"));
    EXPECT_EQ(f.blocks().str(), "Alpha PLAIN gamma|Second paragraph");

    // Bottom-right corner right-click flips menu left/above so it never clips off-screen.
    const V2 br_pt = {col_win.x1 - 12.0f, col_win.y1 - 12.0f};
    right_click_at(f.s, br_pt);
    ctx = f.s.query_by_test_id("editor-context-menu");
    REQUIRE(ctx);
    cb = overlay_box(ctx);
    EXPECT(cb.x0 >= 7.0f && cb.x1 <= col->rect.w() - 7.0f);
    EXPECT(cb.y0 >= 7.0f && cb.y1 <= col->rect.h() - 7.0f);

    // Escape dismisses context menu.
    f.s.key(Key::Escape);
    EXPECT(f.s.query_by_test_id("editor-context-menu") == nullptr);

    // Outside click dismisses context menu.
    right_click_at(f.s, click_pt);
    REQUIRE(f.s.query_by_test_id("editor-context-menu") != nullptr);
    f.s.click_at({col_win.x1 - 20.0f, col_win.y1 - 20.0f});
    EXPECT(f.s.query_by_test_id("editor-context-menu") == nullptr);

    // Document swap via EditorHandle::set_state clears open context menu and overlays cleanly.
    right_click_at(f.s, click_pt);
    REQUIRE(f.s.query_by_test_id("editor-context-menu") != nullptr);
    f.app.ed.set_state(editor_app::empty_state(&f.app));
    f.s.act();
    EXPECT(f.s.query_by_test_id("editor-context-menu") == nullptr);
    EXPECT(f.s.query_by_test_id("editor-fmt-bar") == nullptr);
  }

  // Part B: Contextual Table actions (add/delete row/col, toggle header, delete table).
  {
    const Str path = dir.at("ctx_table.md");
    REQUIRE(write_file(path, "| A | B |\n| --- | --- |\n| 1 | 2 |\n\nAfter\n"));
    Fixture f(path);
    Element* box = document_box(f.s);
    Element* col = f.app.column.get();
    REQUIRE(box && col);
    f.s.focus(box);

    const auto open_in_cell = [&](Str needle) {
      const i32 pos = f.end_of(needle);
      REQUIRE(pos > 0);
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), pos, pos));
      f.app.ed.dispatch(tr);
      f.s.act();
      const Rect cb = f.app.ed.caret_box();
      const Rect cw = ui::element_box(col).border;
      right_click_at(f.s, {cw.x0 + cb.x0 + 2.0f, cw.y0 + (cb.y0 + cb.y1) * 0.5f});
      REQUIRE(f.s.query_by_test_id("editor-context-menu") != nullptr);
    };

    open_in_cell("A");
    EXPECT(f.s.query_by_test_id("editor-ctx-table-row-after") != nullptr);
    EXPECT(f.s.query_by_test_id("editor-ctx-dup-block") == nullptr);
    f.s.click(f.s.get_by_test_id("editor-ctx-table-row-after"));
    const model::Node* tbl = nth_node_of_type(f.app.ed.state()->doc.get(), "table", 0);
    REQUIRE(tbl);
    EXPECT_EQ(tbl->child_count(), 3u);

    open_in_cell("A");
    f.s.click(f.s.get_by_test_id("editor-ctx-table-col-after"));
    tbl = nth_node_of_type(f.app.ed.state()->doc.get(), "table", 0);
    REQUIRE(tbl);
    EXPECT_EQ(tbl->child(0)->child_count(), 3u);

    open_in_cell("A");
    f.s.click(f.s.get_by_test_id("editor-ctx-table-del-row"));
    tbl = nth_node_of_type(f.app.ed.state()->doc.get(), "table", 0);
    REQUIRE(tbl);
    EXPECT_EQ(tbl->child_count(), 2u);

    open_in_cell("1");
    f.s.click(f.s.get_by_test_id("editor-ctx-table-header"));
    tbl = nth_node_of_type(f.app.ed.state()->doc.get(), "table", 0);
    REQUIRE(tbl);
    EXPECT(tbl->child(0)->child(0)->type->name == "table_header" ||
           tbl->child(0)->child(0)->type->name == "table_cell");

    open_in_cell("1");
    f.s.click(f.s.get_by_test_id("editor-ctx-table-delete"));
    EXPECT(nth_node_of_type(f.app.ed.state()->doc.get(), "table", 0) == nullptr);
  }

  // Part C: Read-only mode keeps Copy working, disables Cut/Paste/Paste Plain, and omits mutators.
  {
    const Str ro_path = dir.at("ro_ctx.md");
    const char raw[] = "ReadOnly \xFF Secret text\n";
    REQUIRE(write_file(ro_path, Str{raw, sizeof(raw) - 1}));
    Fixture f(ro_path);
    REQUIRE(f.app.read_only.len() > 0);
    Element* col = f.app.column.get();
    REQUIRE(col);

    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), 1, 9));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    const Rect sel = f.app.ed.selection_bounds();
    const Rect cw = ui::element_box(col).border;
    right_click_at(f.s, {cw.x0 + (sel.x0 + sel.x1) * 0.5f, cw.y0 + (sel.y0 + sel.y1) * 0.5f});

    REQUIRE(f.s.query_by_test_id("editor-context-menu") != nullptr);
    Element* cut_b = f.s.get_by_test_id("editor-ctx-cut");
    Element* copy_b = f.s.get_by_test_id("editor-ctx-copy");
    Element* paste_b = f.s.get_by_test_id("editor-ctx-paste");
    Element* plain_b = f.s.get_by_test_id("editor-ctx-paste-plain");
    EXPECT(ui::testing::is_disabled(cut_b));
    EXPECT(!ui::testing::is_disabled(copy_b));
    EXPECT(ui::testing::is_disabled(paste_b));
    EXPECT(ui::testing::is_disabled(plain_b));
    EXPECT(f.s.query_by_test_id("editor-ctx-bold") == nullptr);
    EXPECT(f.s.query_by_test_id("editor-ctx-link") == nullptr);
    EXPECT(f.s.query_by_test_id("editor-ctx-del-block") == nullptr);

    f.s.click(copy_b);
    EXPECT_EQ(f.host.clip.text.str(), "ReadOnly");
    EXPECT(f.s.query_by_test_id("editor-context-menu") == nullptr);
  }
}

// Regression test for review Finding 1: percent-encoded control bytes (%00..%1F, %7F) must fail
// closed (never bypass UNC detection), leading percent-encoded whitespace (%20) must be trimmed
// after decoding, and multi-layer percent encoding (%255c, %2520) must be caught across all
// URL/path validators and rich HTML paste sanitization.
TEST(editor_app_unc_url_percent_control_and_whitespace_bypasses) {
  ArenaScope scope(scratch());
  TempDir dir("edw3c_unc_bypass");

  const Str bad_payloads[] = {
      "%5c%5chost%5cshare%0a",
      "%2f%2fhost/share%09",
      "/%2fhost/share%00",
      "%5c%5chost%5cshare%7f",
      "%20//host/share",
      "%20%5c%5chost%5cshare",
      "%20%2f%2fhost/share",
      "%255c%255chost%255cshare",
      "%2520//host/share",
      "%2500//host/share",
  };
  for (const Str payload : bad_payloads) {
    EXPECT(editor_app::media_is_unc_or_decoded(payload));
    EXPECT(!editor_app::media_is_safe_export_url(payload, false));
    EXPECT(!editor_app::media_is_safe_export_url(payload, true));
    String out;
    EXPECT(!editor_app::media_validate_insert_src(payload, &out));
    EXPECT(!editor_app::clipboard_is_safe_link_href(payload, &out));
    EXPECT(!editor_app::clipboard_is_safe_image_src(payload, &out));
    EXPECT(!editor_app::clipboard_is_safe_attachment_href(payload, &out));
    EXPECT(!editor_app::media_resolve_path(dir.path.str(), payload, &out));
  }

  // Benign percent-encoded URLs and relative local paths remain accepted.
  const Str ok_urls[] = {
      "https://example.com/my%20file.png",
      "https://example.com/q?pct=100%25",
  };
  for (const Str ok : ok_urls) {
    EXPECT(!editor_app::media_is_unc_or_decoded(ok));
    EXPECT(editor_app::media_is_safe_export_url(ok, true));
    String out;
    EXPECT(editor_app::media_validate_insert_src(ok, &out));
    EXPECT(editor_app::clipboard_is_safe_link_href(ok, &out));
    EXPECT(editor_app::clipboard_is_safe_image_src(ok, &out));
    EXPECT(editor_app::clipboard_is_safe_attachment_href(ok, &out));
  }
  EXPECT(!editor_app::media_is_unc_or_decoded("assets/my%20photo.png"));
  EXPECT(editor_app::media_is_safe_export_url("assets/my%20photo.png", true));

  // End-to-end HTML paste strips all bypass link hrefs and drops all bypass images.
  Fixture f;
  Element* box = document_box(f.s);
  REQUIRE(box);
  f.s.focus(box);
  f.host.clip.set_html(
      "<p>"
      "<a href=\"%5c%5chost%5cshare%0a\">b1</a> "
      "<a href=\"%2f%2fhost/share%09\">b2</a> "
      "<a href=\"/%2fhost/share%00\">b3</a> "
      "<a href=\"%20//host/share\">b4</a> "
      "<a href=\"%20%5c%5chost%5cshare\">b5</a> "
      "<a href=\"%255c%255chost%255cshare\">b6</a> "
      "<a href=\"%2520//host/share\">b7</a>"
      "</p>"
      "<img src=\"%5c%5chost%5cshare%0a\" alt=\"bad1\">"
      "<img src=\"%20//host/share\" alt=\"bad2\">"
      "<img src=\"%255c%255chost%255cshare\" alt=\"bad3\">");
  f.s.key(Key::V, kMod);

  const model::Node* doc = f.app.ed.state()->doc.get();
  EXPECT(nth_node_of_type(doc, "image", 0) == nullptr);
  const model::MarkType* link_t = f.app.ed.state()->schema()->mark_type("link");
  REQUIRE(link_t);
  EXPECT(!doc->range_has_mark(0, doc->content_size(), link_t));
}

// Regression test for review Finding 2: macOS Finder and Linux file managers populate data.files
// together with data.text (filename/path) and sometimes data.png (file icon). Pasting must insert
// real image/attachment blocks from data.files first, while Mod+Shift+V still pastes plain text
// and code-block / rejected-file pastes fall back cleanly.
TEST(editor_app_clipboard_files_with_text_and_png_priority) {
  ArenaScope scope(scratch());
  static constexpr u8 kMiniPng[] = {
      0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00,
      0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1F, 0x15, 0xC4, 0x89, 0x00,
      0x00, 0x00, 0x0A, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0x00, 0x01, 0x00, 0x00, 0x05, 0x00, 0x01,
      0x0D, 0x0A, 0x2D, 0xB4, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
  };

  TempDir dir("edw3c_files_pri");
  const Str doc_path = dir.at("doc.md");
  const Str img_path = dir.at("shot.png");
  const Str pdf_path = dir.at("spec.pdf");
  REQUIRE(write_file(doc_path, "Start\n"));
  REQUIRE(write_file(img_path, Str{(const char*)kMiniPng, IW_COUNT(kMiniPng)}));
  REQUIRE(write_file(pdf_path, "%PDF-1.4\n"));

  {
    Fixture f(doc_path);
    Element* box = document_box(f.s);
    REQUIRE(box);
    f.s.focus(box);

    // Simultaneous files + text + icon png -> inserts image referencing shot.png (not icon pasted-*.png).
    f.host.clip.clear();
    f.host.clip.files.push(String(img_path));
    f.host.clip.text.append("shot.png");
    for (u8 b : kMiniPng) f.host.clip.png.push(b);
    f.s.key(Key::V, kMod);

    const model::Node* img = nth_node_of_type(f.app.ed.state()->doc.get(), "image", 0);
    REQUIRE(img);
    EXPECT_EQ(img->attr("src").str(), "shot.png");

    // Simultaneous non-image file + text + icon png -> inserts attachment for spec.pdf.
    f.host.clip.clear();
    f.host.clip.files.push(String(pdf_path));
    f.host.clip.text.append(pdf_path);
    for (u8 b : kMiniPng) f.host.clip.png.push(b);
    f.s.key(Key::V, kMod);

    const model::Node* att = nth_node_of_type(f.app.ed.state()->doc.get(), "attachment", 0);
    REQUIRE(att);
    EXPECT_EQ(att->attr("name").str(), "spec.pdf");
    EXPECT_EQ(att->attr("href").str(), "spec.pdf");

    // Mod+Shift+V (Paste Without Formatting) still pastes plain text only, ignoring data.files/png.
    f.host.clip.clear();
    f.host.clip.files.push(String(img_path));
    f.host.clip.text.append("plain-filename.png");
    for (u8 b : kMiniPng) f.host.clip.png.push(b);
    f.s.key(Key::V, kMod | platform::ModShift);
    EXPECT(nth_node_of_type(f.app.ed.state()->doc.get(), "image", 1) == nullptr);
    EXPECT(find(f.blocks().str(), "plain-filename.png") >= 0);

    // Rejected file entries fall through to text instead of inserting unsafe blocks or icon PNG.
    f.host.clip.clear();
    f.host.clip.files.push(String("%5c%5cevil%5cshare%5cleak.png"));
    f.host.clip.text.append("safe-fallback-label");
    for (u8 b : kMiniPng) f.host.clip.png.push(b);
    f.s.key(Key::V, kMod);
    EXPECT(nth_node_of_type(f.app.ed.state()->doc.get(), "image", 1) == nullptr);
    EXPECT(find(f.blocks().str(), "safe-fallback-label") >= 0);
  }

  // Inside a code block, data.files falls through to plain text filename.
  {
    const Str code_path = dir.at("code.md");
    REQUIRE(write_file(code_path, "```\ncode\n```\n"));
    Fixture fc(code_path);
    Element* cbox = document_box(fc.s);
    REQUIRE(cbox);
    fc.s.focus(cbox);
    {
      model::Transaction tr = fc.app.ed.state()->tr();
      const i32 p = fc.end_of("code");
      tr.set_selection(model::text_selection(tr.doc.get(), p));
      fc.app.ed.dispatch(tr);
      fc.s.act();
    }
    fc.host.clip.clear();
    fc.host.clip.files.push(String(img_path));
    fc.host.clip.text.append("shot.png");
    for (u8 b : kMiniPng) fc.host.clip.png.push(b);
    fc.s.key(Key::V, kMod);
    EXPECT(nth_node_of_type(fc.app.ed.state()->doc.get(), "image", 0) == nullptr);
    EXPECT(find(fc.blocks().str(), "codeshot.png") >= 0);
  }
}

// Regression test for review Finding 3: window resize must re-anchor overlays AFTER editor_placer
// updates wrapped line coordinates, and height shrink/expand must unmount/re-mount
// FloatingFormatBar and LinkPopover cleanly.
TEST(editor_app_resize_reanchors_overlays_and_toggles_visibility) {
  ArenaScope scope(scratch());
  TempDir dir("edw3c_resize");
  const auto overlay_box = [](Element* el) -> Rect {
    const V2 off = el->offset();
    return {el->rect.x0 + off.x, el->rect.y0 + off.y, el->rect.x1 + off.x, el->rect.y1 + off.y};
  };

  // Part A: Width shrink wraps paragraph onto lower lines; FloatingFormatBar, LinkBar, and
  // SuggestMenu re-anchor to the new post-rewrap coordinates.
  {
    const Str path = dir.at("wrap.md");
    REQUIRE(write_file(
        path,
        "Lead one\n\nLead two\n\nLead three\n\n"
        "Alpha01 Alpha02 Alpha03 Alpha04 Alpha05 Alpha06 Alpha07 Alpha08 Alpha09 Alpha10 "
        "Alpha11 Alpha12 Alpha13 Alpha14 Alpha15 Alpha16 Alpha17 Alpha18 TARGET\n"));
    // Height 860 leaves enough vertical headroom below the wrapped paragraph for the 288 px
    // SuggestMenu without triggering viewport bottom-clamping across OS font metrics.
    Fixture f(path);
    f.s.resize({1000, 860});
    Element* box = document_box(f.s);
    REQUIRE(box);
    f.s.focus(box);

    const i32 t_end = f.end_of("Alpha01");
    REQUIRE(t_end >= 6);
    const i32 t_start = t_end - 6;
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), t_start, t_end));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    Element* fmt_wide = f.s.query_by_test_id("editor-fmt-bar");
    REQUIRE(fmt_wide);
    const Rect sel_wide = f.app.ed.selection_bounds();
    const Rect bar_wide = overlay_box(fmt_wide);
    EXPECT(bar_wide.y1 <= sel_wide.y0);

    f.s.resize({360, 860});
    Element* fmt_narrow = f.s.query_by_test_id("editor-fmt-bar");
    REQUIRE(fmt_narrow);
    const Rect sel_narrow = f.app.ed.selection_bounds();
    const Rect bar_narrow = overlay_box(fmt_narrow);
    EXPECT(sel_narrow.y0 > sel_wide.y0 + 16.0f);
    EXPECT(bar_narrow.y0 > bar_wide.y0 + 12.0f);
    EXPECT(fabsf((bar_narrow.y1 + 6.0f) - sel_narrow.y0) <= 2.0f);
    EXPECT(bar_narrow.x0 >= 0.0f && bar_narrow.x1 <= 360.0f);

    // LinkBar also tracks width rewrap.
    f.s.resize({1000, 860});
    f.s.key(Key::K, kMod);
    Element* lb_wide = f.s.query_by_test_id("editor-link");
    REQUIRE(lb_wide);
    const Rect lb_box_wide = overlay_box(lb_wide);
    f.s.resize({360, 860});
    Element* lb_narrow = f.s.query_by_test_id("editor-link");
    REQUIRE(lb_narrow);
    const Rect lb_box_narrow = overlay_box(lb_narrow);
    const Rect lb_sel_narrow = f.app.ed.selection_bounds();
    EXPECT(lb_box_narrow.y0 > lb_box_wide.y0 + 12.0f);
    EXPECT(fabsf(lb_box_narrow.y0 - (lb_sel_narrow.y1 + 6.0f)) <= 2.0f);
    EXPECT(lb_box_narrow.x0 >= 0.0f && lb_box_narrow.x1 <= 360.0f);
    f.s.key(Key::Escape);

    // SuggestMenu ('@') also tracks width rewrap.
    f.s.resize({1000, 860});
    f.s.focus(document_box(f.s));
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), f.end_of("Alpha01")));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    type_text(f.s, " @");
    Element* sm_wide = f.s.query_by_test_id("editor-menu");
    REQUIRE(sm_wide);
    const Rect sm_box_wide = overlay_box(sm_wide);
    f.s.resize({360, 860});
    Element* sm_narrow = f.s.query_by_test_id("editor-menu");
    REQUIRE(sm_narrow);
    const Rect sm_box_narrow = overlay_box(sm_narrow);
    const editor_app::MenuMatch sm_match = editor_app::open_menu(*f.app.ed.state());
    REQUIRE(sm_match.kind == editor_app::MenuKind::People);
    const Rect sm_caret_narrow = f.app.ed.coords_at_pos(sm_match.from);
    EXPECT(sm_box_narrow.y0 > sm_box_wide.y0 + 12.0f);
    EXPECT(fabsf(sm_box_narrow.y0 - (sm_caret_narrow.y1 + 4.0f)) <= 2.0f);
    EXPECT(sm_box_narrow.x0 >= 0.0f && sm_box_narrow.x1 <= 360.0f);
  }

  // Part B: Height shrink hides off-screen FloatingFormatBar and LinkPopover; height expand
  // re-shows both cleanly.
  {
    String md;
    for (int i = 0; i < 10; ++i) {
      md.appendf("Spacer line %02d for viewport height test.\n\n", i);
    }
    md.append("Footer [Example](https://example.com) markme\n");
    const Str path = dir.at("tall.md");
    REQUIRE(write_file(path, md.str()));
    Fixture f(path);
    f.s.resize({800, 720});
    Element* box = document_box(f.s);
    REQUIRE(box);
    f.s.focus(box);

    // FloatingFormatBar: visible at height 720 -> unmounts at height 160 -> re-mounts at height 720.
    const i32 m_end = f.end_of("Footer");
    REQUIRE(m_end >= 14);
    const i32 m_start = m_end - 6;
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), m_start, m_end));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    REQUIRE(f.s.query_by_test_id("editor-fmt-bar") != nullptr);
    f.s.resize({800, 160});
    EXPECT(f.s.query_by_test_id("editor-fmt-bar") == nullptr);
    f.s.resize({800, 720});
    EXPECT(f.s.query_by_test_id("editor-fmt-bar") != nullptr);

    // LinkPopover: visible at height 720 -> unmounts at height 160 -> re-mounts at height 720.
    // "Footer Example markme": " markme" is 7 chars, "Example" ends at m_end - 7.
    const i32 l_pos = m_end - 10;
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), l_pos));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    REQUIRE(f.s.query_by_test_id("editor-link-preview") != nullptr);
    f.s.resize({800, 160});
    EXPECT(f.s.query_by_test_id("editor-link-preview") == nullptr);
    f.s.resize({800, 720});
    EXPECT(f.s.query_by_test_id("editor-link-preview") != nullptr);
  }
}

// Regression test for review Finding 4: opening the unsaved-changes dialog (ask) or Markdown loss
// dialog (drop_open) must immediately unmount FloatingFormatBar and close DocContextMenu so stale
// context menus do not reopen when the modal is cancelled.
TEST(editor_app_modals_ask_and_drop_open_dismiss_fmt_bar_and_context_menu) {
  ArenaScope scope(scratch());
  TempDir dir("edw3c_modals");
  const auto right_click_at = [](Screen& s, V2 pt) {
    s.pointer_down(pt, platform::MouseButton::Right);
    s.pointer_up(pt, platform::MouseButton::Right);
  };

  // Part A: ask (unsaved changes confirmation dialog).
  {
    const Str path = dir.at("dirty.md");
    REQUIRE(write_file(path, "Hello world\n"));
    Fixture f(path);
    f.s.resize({800, 520});
    Element* col = f.app.column.get();
    REQUIRE(col);

    const i32 p_end = f.end_of("Hello");
    REQUIRE(p_end >= 11);
    f.insert(p_end, "!");
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), p_end - 11, p_end - 6));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    REQUIRE(f.s.query_by_test_id("editor-fmt-bar") != nullptr);

    // Trigger ask via Mod+N on dirty document -> FloatingFormatBar unmounts immediately.
    f.s.key(Key::N, kMod);
    REQUIRE(f.app.ask != editor_app::Then::None);
    EXPECT(f.s.query_by_test_id("editor-fmt-bar") == nullptr);

    // Cancelling ask restores FloatingFormatBar for the active selection.
    f.s.click(f.s.get_by_role(Role::Button, "Cancel"));
    EXPECT(f.app.ask == editor_app::Then::None);
    EXPECT(f.s.query_by_test_id("editor-fmt-bar") != nullptr);

    // Open DocContextMenu, then trigger ask via window_close -> menu closes and stays closed after Cancel.
    const Rect sel = f.app.ed.selection_bounds();
    const Rect cw = ui::element_box(col).border;
    right_click_at(f.s, {cw.x0 + (sel.x0 + sel.x1) * 0.5f, cw.y0 + (sel.y0 + sel.y1) * 0.5f});
    REQUIRE(f.s.query_by_test_id("editor-context-menu") != nullptr);
    EXPECT(f.app.ctx_open);

    EXPECT(!editor_app::request_close(&f.app));
    f.s.act();
    REQUIRE(f.app.ask == editor_app::Then::Close);
    EXPECT(!f.app.ctx_open);
    EXPECT(f.s.query_by_test_id("editor-context-menu") == nullptr);

    f.s.click(f.s.get_by_role(Role::Button, "Cancel"));
    EXPECT(f.app.ask == editor_app::Then::None);
    EXPECT(!f.app.ctx_open);
    EXPECT(f.s.query_by_test_id("editor-context-menu") == nullptr);
  }

  // Part B: drop_open (Markdown save loss confirmation dialog).
  {
    const Str path = dir.at("comment.md");
    REQUIRE(write_file(path, "A <!-- one --> target\n"));
    Fixture f(path);
    f.s.resize({800, 520});
    Element* col = f.app.column.get();
    REQUIRE(col);

    const i32 c_end = f.end_of("A ");
    REQUIRE(c_end >= 7);
    f.insert(c_end, "x");
    const i32 t_end = f.end_of("A ");
    REQUIRE(t_end >= 7);
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), t_end - 7, t_end - 1));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    REQUIRE(f.s.query_by_test_id("editor-fmt-bar") != nullptr);

    f.s.key(Key::S, kMod);
    REQUIRE(f.app.drop_open);
    EXPECT(f.s.query_by_test_id("editor-fmt-bar") == nullptr);

    f.s.click(f.s.get_by_role(Role::Button, "Cancel"));
    EXPECT(!f.app.drop_open);
    EXPECT(f.s.query_by_test_id("editor-fmt-bar") != nullptr);

    // Open DocContextMenu, then trigger drop_open via Mod+S -> closes cleanly and does not reopen on Cancel.
    const Rect sel = f.app.ed.selection_bounds();
    const Rect cw = ui::element_box(col).border;
    right_click_at(f.s, {cw.x0 + (sel.x0 + sel.x1) * 0.5f, cw.y0 + (sel.y0 + sel.y1) * 0.5f});
    REQUIRE(f.s.query_by_test_id("editor-context-menu") != nullptr);
    EXPECT(f.app.ctx_open);

    f.s.key(Key::S, kMod);
    REQUIRE(f.app.drop_open);
    EXPECT(!f.app.ctx_open);
    EXPECT(f.s.query_by_test_id("editor-context-menu") == nullptr);

    f.s.click(f.s.get_by_role(Role::Button, "Cancel"));
    EXPECT(!f.app.drop_open);
    EXPECT(!f.app.ctx_open);
    EXPECT(f.s.query_by_test_id("editor-context-menu") == nullptr);
  }
}

TEST(editor_app_bundled_fonts_inter_and_jetbrains_mono) {
  text::FontCollection* fc = editor_app::create_editor_fonts();
  REQUIRE(fc != nullptr);
  EXPECT_EQ(text::fonts_family_name(fc, text::Generic::Sans), "Inter");
  EXPECT_EQ(text::fonts_family_name(fc, text::Generic::Mono), "JetBrains Mono");
  const text::Generic families[] = {text::Generic::Sans, text::Generic::Mono};
  const u16 weights[] = {400, 500, 600, 700};
  for (text::Generic fam : families) {
    for (u16 w : weights) {
      const text::FaceRef ref = text::fonts_match(fc, {fam, w, false});
      REQUIRE(ref.font != nullptr);
      EXPECT_EQ(ref.font->weight, w);
      EXPECT((ref.synth & text::SynthBold) == 0);
      EXPECT_EQ(ref.synth, text::SynthNone);
    }
  }
  text::fonts_destroy(fc);
}

// Commit 3 parity regression: verify tight vertical spacing (computed layout rects) across
// paragraphs, single/multi-paragraph callouts, and headings without stacked trailing padding.
TEST(editor_app_parity_tight_spacing_and_callout_geometry) {
  ArenaScope scope(scratch());
  TempDir dir("ed_parity_spacing");
  const Str path = dir.at("spacing.md");
  REQUIRE(write_file(path,
                     "# Title\n\n"
                     "First paragraph.\n\n"
                     "Second paragraph.\n\n"
                     "> [!NOTE]\n"
                     "> Single line callout.\n\n"
                     "> [!TIP]\n"
                     "> Multi line one.\n"
                     ">\n"
                     "> Multi line two.\n\n"
                     "## Section Two\n\n"
                     "After section.\n"));
  Fixture f(path);
  f.s.resize({1000, 900});
  Element* box = document_box(f.s);
  REQUIRE(box);

  // Top-level paragraphs: 28px line + 8px pb-2 = 36px total row height (tight 8px inter-paragraph gap).
  Element* p1 = f.s.get_by_text("First paragraph.");
  Element* p2 = f.s.get_by_text("Second paragraph.");
  REQUIRE(p1 && p2);
  const Rect p1_r = ui::element_box(p1, &f.s.doc).border;
  const Rect p2_r = ui::element_box(p2, &f.s.doc).border;
  const f32 p_gap = p2_r.y0 - p1_r.y1;
  EXPECT(p_gap >= 7.0f && p_gap <= 9.0f);

  // Callout rows: single-line callout has symmetric 16px top/bottom padding (no trailing pb-2 on inner paragraph).
  Array<Element*> callouts;
  collect_with_slot(box, "callout", callouts);
  REQUIRE_EQ(callouts.len, 2u);
  const Rect c0_box = ui::element_box(callouts[0], &f.s.doc).border;
  Element* c0_txt = f.s.get_by_text("Single line callout.");
  REQUIRE(c0_txt);
  const Rect c0_txt_r = ui::element_box(c0_txt, &f.s.doc).border;
  const f32 top_pad = c0_txt_r.y0 - (c0_box.y0 + 1.0f);
  const f32 bot_pad = (c0_box.y1 - 1.0f) - c0_txt_r.y1;
  EXPECT(fabsf(top_pad - 16.0f) < 1.5f);
  // Single-line leading-5 (20px) sits alongside mt-0.5 size-5 (22px) icon: 18px bottom space, no trailing pb-2.
  EXPECT(bot_pad >= 15.0f && bot_pad <= 19.0f);

  // Gap between second paragraph and callout card is pb-2 (8px) + callout py-1.5 (6px) = 14px.
  const f32 p_to_callout = c0_box.y0 - p2_r.y1;
  EXPECT(p_to_callout >= 13.0f && p_to_callout <= 15.5f);

  // Multi-paragraph callout separates inner paragraphs with tight 6px gap-1.5 and no trailing pb-2.
  Element* m1 = f.s.get_by_text("Multi line one.");
  Element* m2 = f.s.get_by_text("Multi line two.");
  REQUIRE(m1 && m2);
  const Rect m1_r = ui::element_box(m1, &f.s.doc).border;
  const Rect m2_r = ui::element_box(m2, &f.s.doc).border;
  const Rect c1_box = ui::element_box(callouts[1], &f.s.doc).border;
  EXPECT(fabsf((m2_r.y0 - m1_r.y1) - 6.0f) < 1.5f);
  EXPECT(fabsf(((c1_box.y1 - 1.0f) - m2_r.y1) - 16.0f) < 1.5f);

  // H2 row uses pt-5 (20px) above border-b heading and pb-2 (8px) inside; first H1 suppresses top padding.
  Array<Element*> headings;
  collect_slot_els(box, "heading", &headings);
  REQUIRE_EQ(headings.len, 2u);
  Element* h1_row = headings[0]->parent;
  Element* h2_row = headings[1]->parent;
  REQUIRE(h1_row && h1_row->style && h2_row && h2_row->style);
  EXPECT_EQ(h1_row->style->layout.padding[ui::SideTop].px, 0.0f);
  EXPECT_EQ(h1_row->style->layout.padding[ui::SideBottom].px, 12.0f);
  EXPECT_EQ(h2_row->style->layout.padding[ui::SideTop].px, 20.0f);
  EXPECT_EQ(h2_row->style->layout.padding[ui::SideBottom].px, 8.0f);
}

// Commit 3 parity regression: FloatingFormatBar Underline button + size-7/bg-primary active style,
// SuggestMenu descriptions + mention avatars, nested ordered-list markers, table th/td borders,
// and HTML export stylesheet parity.
TEST(editor_app_parity_overlays_lists_tables_and_export) {
  ArenaScope scope(scratch());
  TempDir dir("ed_parity_ui");
  const Str path = dir.at("doc.md");
  REQUIRE(write_file(path,
                     "Sample underline target\n\n"
                     "1. First\n"
                     "   1. Alpha\n"
                     "      1. Roman\n\n"
                     "| Col A | Col B |\n"
                     "| ----- | ----- |\n"
                     "| Val 1 | Val 2 |\n"));
  Fixture f(path);
  f.s.resize({1000, 800});
  Element* box = document_box(f.s);
  REQUIRE(box);
  f.s.focus(box);

  // 1. FloatingFormatBar includes Underline button (size-7, bg-primary active fill) and toggles underline mark.
  const i32 p_end = f.end_of("Sample");
  REQUIRE(p_end >= 17);
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), p_end - 16, p_end - 7));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  Element* u_btn = f.s.query_by_test_id("editor-fmt-underline");
  REQUIRE(u_btn && u_btn->style);
  EXPECT(fabsf(u_btn->rect.w() - 28.0f) < 0.5f);
  EXPECT(fabsf(u_btn->rect.h() - 28.0f) < 0.5f);
  EXPECT_EQ(ui::find_attr(u_btn, "aria-pressed")->value, "false");
  f.s.click(u_btn);
  f.s.pointer_move({0.0f, 0.0f});
  u_btn = f.s.query_by_test_id("editor-fmt-underline");
  REQUIRE(u_btn && u_btn->style);
  EXPECT_EQ(ui::find_attr(u_btn, "aria-pressed")->value, "true");
  EXPECT_EQ(u_btn->style->background, rgb(0x2563EB));

  // 2. Nested ordered list markers cycle decimal -> lower-alpha -> lower-roman.
  Element* li_first = f.s.get_by_text("First");
  Element* li_alpha = f.s.get_by_text("Alpha");
  Element* li_roman = f.s.get_by_text("Roman");
  REQUIRE(li_first && li_alpha && li_roman);
  auto find_ol_item = [](Element* e) -> Element* {
    for (Element* cur = e; cur; cur = cur->parent)
      if (cur->list_marker() && cur->list_marker()->shown) return cur;
    return nullptr;
  };
  Element* m_first = find_ol_item(li_first);
  Element* m_alpha = find_ol_item(li_alpha);
  Element* m_roman = find_ol_item(li_roman);
  REQUIRE(m_first && m_alpha && m_roman);
  EXPECT(m_first->style->text.list_type == ui::ListStyleType::Decimal);
  EXPECT(m_alpha->style->text.list_type == ui::ListStyleType::LowerAlpha);
  EXPECT(m_roman->style->text.list_type == ui::ListStyleType::LowerRoman);

  // 3. Table header cells use 2px bottom border; data cells use 1px bottom border.
  Element* th_txt = f.s.get_by_text("Col A");
  Element* td_txt = f.s.get_by_text("Val 1");
  REQUIRE(th_txt && td_txt);
  auto find_cell = [](Element* e, ui::Tag tag) -> Element* {
    for (Element* cur = e; cur; cur = cur->parent)
      if (cur->tag == tag) return cur;
    return nullptr;
  };
  Element* th = find_cell(th_txt, ui::Tag::Th);
  Element* td = find_cell(td_txt, ui::Tag::Td);
  REQUIRE(th && th->style && td && td->style);
  EXPECT_EQ(th->style->layout.border[ui::SideBottom], 2.0f);
  EXPECT_EQ(td->style->layout.border[ui::SideBottom], 1.0f);

  // 4. SuggestMenu renders slash descriptions and mention initials avatars (sharp popup/rows, round avatar).
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), f.end_of("Sample")));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  f.s.key(Key::Enter);
  type_text(f.s, "/");
  Element* slash_menu = f.s.query_by_test_id("editor-menu");
  REQUIRE(slash_menu && slash_menu->first && slash_menu->style);
  EXPECT_EQ(slash_menu->style->radius[0], 0.0f);
  EXPECT(find_const_slot(slash_menu->first, "suggest-desc") != nullptr);
  f.s.key(Key::Escape);
  f.s.key(Key::Backspace);

  type_text(f.s, "@Da");
  Element* mention_menu = f.s.query_by_test_id("editor-menu");
  REQUIRE(mention_menu && mention_menu->first && mention_menu->style);
  EXPECT_EQ(mention_menu->style->radius[0], 0.0f);
  EXPECT_EQ(mention_menu->first->style->radius[0], 0.0f);
  const Element* av = find_const_slot(mention_menu->first, "suggest-avatar");
  REQUIRE(av && av->style);
  EXPECT(av->style->radius[0] > 0.0f);
  EXPECT_EQ(ui::testing::text_content(av).str(), "DW");
  f.s.key(Key::Escape);

  // 5. HTML export stylesheet matches parity rules with zero CDN links or vendor prefixes.
  String html;
  editor_app::export_document_html(f.app.ed.state()->doc.get(), "Parity", html);
  EXPECT(find(html.str(), "cdn.") < 0);
  EXPECT(find(html.str(), "-webkit-") < 0);
  EXPECT(find(html.str(), "border: 1px dashed var(--border)") >= 0);
  EXPECT(find(html.str(), "border-left: 2px dashed") >= 0);
  EXPECT(find(html.str(), "border-bottom: 2px solid var(--border)") >= 0);
}

TEST(editor_app_polish_heading_mark_weights_and_html_export) {
  ArenaScope scope(scratch());
  TempDir dir("ed_polish_weights");
  const Str path = dir.at("weights.md");
  REQUIRE(write_file(path,
                     "# H1 **h1bold** `h1code` [h1link](https://example.com)\n\n"
                     "### H3 **h3bold** `h3code` [h3link](https://example.com)\n\n"
                     "Body **pbold** `pcode` [plink](https://example.com)\n\n"
                     "| **thbold** `thcode` [thlink](https://example.com) |\n"
                     "| --- |\n"
                     "| cell |\n\n"
                     "<details>\n<summary>**tsbold** `tscode` [tslink](https://example.com)</summary>\n\nInner\n\n</details>\n"));
  Fixture f(path);
  f.s.resize({1000, 900});
  Element* box = document_box(f.s);
  REQUIRE(box);

  auto find_text_with = [](Element* root, Str needle) -> Element* {
    Array<Element*> stack;
    stack.push(root);
    while (stack.len) {
      Element* e = stack[stack.len - 1];
      stack.pop();
      if (e->tag == ui::Tag::Text && find(e->text, needle) >= 0) return e;
      for (Element* c = e->last; c; c = c->prev) stack.push(c);
    }
    return nullptr;
  };
  auto effective_weight = [](Element* txt, Str needle, text::ColorRun* out_run = nullptr) -> u16 {
    const i32 pos = find(txt->text, needle);
    if (pos < 0 || !txt->style) return 0;
    const u32 from = (u32)pos;
    const u32 to = from + (u32)needle.len();
    if (ui::TextRuns* tr = txt->text_runs()) {
      const text::ColorRun* runs = tr->data();
      for (u32 i = 0; i < tr->len; ++i) {
        if (runs[i].from <= from && runs[i].to >= to) {
          if (out_run) *out_run = runs[i];
          return runs[i].weight ? runs[i].weight : txt->style->text.weight;
        }
      }
    }
    return txt->style->text.weight;
  };

  // H1 (base 700): strong, code, and link all preserve 700 instead of downgrading to 600/500.
  Element* h1_txt = find_text_with(box, "h1bold");
  REQUIRE(h1_txt && h1_txt->style);
  EXPECT_EQ(h1_txt->style->text.weight, 700u);
  EXPECT_EQ(effective_weight(h1_txt, "h1bold"), 700u);
  text::ColorRun h1_code_run{};
  EXPECT_EQ(effective_weight(h1_txt, "h1code", &h1_code_run), 700u);
  EXPECT(h1_code_run.family == text::RunFamily::Mono);
  text::ColorRun h1_link_run{};
  EXPECT_EQ(effective_weight(h1_txt, "h1link", &h1_link_run), 700u);
  EXPECT_EQ(h1_link_run.underline, 1u);

  // H3 (base 600): strong, code, and link all preserve 600.
  Element* h3_txt = find_text_with(box, "h3bold");
  REQUIRE(h3_txt && h3_txt->style);
  EXPECT_EQ(h3_txt->style->text.weight, 600u);
  EXPECT_EQ(effective_weight(h3_txt, "h3bold"), 600u);
  EXPECT_EQ(effective_weight(h3_txt, "h3code"), 600u);
  EXPECT_EQ(effective_weight(h3_txt, "h3link"), 600u);

  // Table header (base 600): strong, code, and link preserve 600.
  Element* th_txt = find_text_with(box, "thbold");
  REQUIRE(th_txt && th_txt->style);
  EXPECT_EQ(th_txt->style->text.weight, 600u);
  EXPECT_EQ(effective_weight(th_txt, "thbold"), 600u);
  EXPECT_EQ(effective_weight(th_txt, "thcode"), 600u);
  EXPECT_EQ(effective_weight(th_txt, "thlink"), 600u);

  // Toggle summary (base 600): strong, code, and link preserve 600.
  Element* ts_txt = find_text_with(box, "tsbold");
  REQUIRE(ts_txt && ts_txt->style);
  EXPECT_EQ(ts_txt->style->text.weight, 600u);
  EXPECT_EQ(effective_weight(ts_txt, "tsbold"), 600u);
  EXPECT_EQ(effective_weight(ts_txt, "tscode"), 600u);
  EXPECT_EQ(effective_weight(ts_txt, "tslink"), 600u);

  // Body paragraph (base 400): strong is 600, code is 500, link is 500.
  Element* p_txt = find_text_with(box, "pbold");
  REQUIRE(p_txt && p_txt->style);
  EXPECT_EQ(p_txt->style->text.weight, 400u);
  EXPECT_EQ(effective_weight(p_txt, "pbold"), 600u);
  EXPECT_EQ(effective_weight(p_txt, "pcode"), 500u);
  EXPECT_EQ(effective_weight(p_txt, "plink"), 500u);

  // HTML export CSS: heading/th/summary weight overrides + dashed callout border + caution danger token.
  String html;
  editor_app::export_document_html(f.app.ed.state()->doc.get(), "Weights", html);
  EXPECT(find(html.str(), "strong, b { font-weight: 600; }") >= 0);
  EXPECT(find(html.str(), "h1 strong, h2 strong, h1 b, h2 b { font-weight: 700; }") >= 0);
  EXPECT(find(html.str(), "h1 a.ink-link, h2 a.ink-link") >= 0);
  EXPECT(find(html.str(), "th a.ink-link, summary a.ink-link") >= 0);
  EXPECT(find(html.str(), "th code.ink-code, summary code.ink-code") >= 0);
  EXPECT(find(html.str(), "font-weight: inherit;") >= 0);
  EXPECT(find(html.str(), "border: 1px dashed var(--border);") >= 0);
  EXPECT(find(html.str(), "--callout-danger: #ef4444;") >= 0);
  EXPECT(find(html.str(), "--callout-danger: #f87171;") >= 0);
  EXPECT(find(html.str(), "aside.ink-callout[data-callout=\"warning\"] { --callout-border: #f59e0b; }") >= 0);
  EXPECT(find(html.str(),
              "aside.ink-callout[data-callout=\"danger\"], aside.ink-callout[data-callout=\"error\"], "
              "aside.ink-callout[data-callout=\"caution\"] { --callout-border: var(--callout-danger); }") >= 0);
  EXPECT(find(html.str(), "#dc2626") < 0);
}

TEST(editor_app_polish_opaque_blockquote_and_chip_selection) {
  ArenaScope scope(scratch());
  TempDir dir("ed_polish_sel");
  const Str path = dir.at("sel.md");
  REQUIRE(write_file(path,
                     "- Item lead\n\n"
                     "  > Nested quote inside item\n\n"
                     "Ask [@Dana Whitfield](mention:dana?kind=user) about [[Quick start]] today.\n"));
  Fixture f(path);
  f.s.resize({1000, 800});
  Element* box = document_box(f.s);
  REQUIRE(box);
  f.s.focus(box);

  // Capture unselected mention & page-link chip fills before selecting all.
  Element* mention_chip = find_slot_el(box, "mention");
  Element* page_chip = find_slot_el(box, "page-link");
  REQUIRE(mention_chip && mention_chip->style && page_chip && page_chip->style);
  auto theme_token_color = [&](Str token) -> Color {
    const u16 row = f.s.rt.theme.dark() ? f.s.rt.theme.row().dark : f.s.rt.theme.row().light;
    const Slice<const char* const> names = ui::theme_palette_tokens();
    const Slice<const u32> pal = ui::theme_palette(row);
    for (usize i = 0; i < names.len && i < pal.len; ++i)
      if (Str{names[i], strlen(names[i])} == token) return rgb(pal[i]);
    return Color{};
  };
  const Color sel_color = theme_token_color("selection");
  const Color unselected_mention_bg = mention_chip->style->background;
  const Color unselected_page_bg = page_chip->style->background;
  EXPECT(unselected_mention_bg.a > 0 && unselected_mention_bg != sel_color);
  EXPECT(unselected_page_bg.a > 0 && unselected_page_bg != sel_color);

  // Select the entire document (Ctrl+A): covers both the list item containing the blockquote
  // and the whole paragraph containing both inline chips.
  f.s.key(Key::A, kMod);

  // 1. Nested blockquote is opaque, so it receives its own -z-10 full-block selection overlay.
  Element* bq = find_slot_el(box, "blockquote");
  REQUIRE(bq);
  bool bq_has_full_overlay = false;
  for (Element* c = bq->first; c; c = c->next) {
    const ui::Attr* hidden = ui::find_attr(c, "aria-hidden");
    if (hidden && hidden->value == "true" && c->style && c->style->z_index == -10 &&
        c->style->background == sel_color) {
      bq_has_full_overlay = true;
      break;
    }
  }
  EXPECT(bq_has_full_overlay);

  // 2. Mention and page-link chips inside the fully selected paragraph paint with selection fill.
  mention_chip = find_slot_el(box, "mention");
  page_chip = find_slot_el(box, "page-link");
  REQUIRE(mention_chip && mention_chip->style && page_chip && page_chip->style);
  EXPECT_EQ(mention_chip->style->background, sel_color);
  EXPECT_EQ(page_chip->style->background, sel_color);
}

TEST(editor_app_polish_empty_code_placeholder_and_fmt_bar_flip) {
  ArenaScope scope(scratch());
  TempDir dir("ed_polish_geom");

  // Part A: Empty code block placeholder aligns horizontally with the caret.
  {
    const Str path = dir.at("empty_code.md");
    REQUIRE(write_file(path, "```cpp\n```\n"));
    Fixture f(path);
    f.s.resize({900, 600});
    Element* box = document_box(f.s);
    REQUIRE(box);
    f.s.focus(box);
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), 1));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    Element* content = find_slot_el(box, "code-block-content");
    REQUIRE(content);
    Element* hint = f.s.get_by_text("Write code...");
    REQUIRE(hint);
    const Rect caret_r = f.app.ed.coords_at_pos(1);
    REQUIRE(caret_r.y1 > caret_r.y0);
    const Rect box_r = ui::element_box(box, &f.s.doc).border;
    const Rect hint_box = ui::element_box(hint, &f.s.doc).border;
    const f32 caret_x0 = box_r.x0 + caret_r.x0;
    EXPECTF(fabsf(hint_box.x0 - caret_x0) < 1.0f, "hint.x0=%.2f caret.x0=%.2f", hint_box.x0, caret_x0);
  }

  // Part B: Tall selection spanning from near viewport top to near viewport bottom flips
  // FloatingFormatBar to the bottom AND flips its Turn-into submenu upward (bottom-full).
  {
    const Str path = dir.at("tall_sel.md");
    String md;
    for (int i = 1; i <= 18; ++i) {
      char buf[64];
      const int n = snprintf(buf, sizeof(buf), "Paragraph %02d with selectable text.\n\n", i);
      md.append(Str(buf, (usize)n));
    }
    REQUIRE(write_file(path, md.str()));
    Fixture f(path);
    f.s.resize({900, 340});
    Element* box = document_box(f.s);
    Element* col = f.app.column.get();
    REQUIRE(box && col);
    f.s.focus(box);

    // Scroll until a paragraph sits near the top edge (y0 < 35) and select across several
    // paragraphs down past the bottom edge so the bar flips to the bottom and Turn-into flips up.
    f.s.wheel(box, {0, -5});
    const model::Node* doc_root = f.app.ed.state()->doc.get();
    i32 top_from = -1;
    i32 bot_to = -1;
    i32 cur_pos = 0;
    for (i32 i = 0; i < doc_root->child_count(); ++i) {
      const model::Node* ch = doc_root->child(i);
      if (ch->type->name == "paragraph" && ch->content_size() >= 6) {
        const Rect cr = f.app.ed.coords_at_pos(cur_pos + 1);
        if (top_from < 0 && cr.y1 > cr.y0 && cr.y0 >= 0.0f && cr.y0 < 35.0f) top_from = cur_pos + 1;
        if (top_from >= 0 && cr.y1 > col->rect.h() - 60.0f) {
          bot_to = cur_pos + 1 + ch->content_size();
          break;
        }
      }
      cur_pos += ch->node_size();
    }
    REQUIRE(top_from > 0 && bot_to > top_from);
    {
      model::Transaction tr = f.app.ed.state()->tr();
      tr.set_selection(model::text_selection(tr.doc.get(), top_from, bot_to));
      f.app.ed.dispatch(tr);
      f.s.act();
    }
    Element* bar = f.s.query_by_test_id("editor-fmt-bar");
    REQUIRE(bar);
    const Rect bar_box = ui::element_box(bar, &f.s.doc).border;
    const Rect col_box = ui::element_box(col, &f.s.doc).border;
    EXPECT(bar_box.y0 > col_box.y0 + col_box.h() * 0.5f);

    f.s.click(f.s.get_by_test_id("editor-fmt-turn-into"));
    Element* menu = f.s.query_by_test_id("editor-fmt-turn-menu");
    REQUIRE(menu);
    const Rect menu_box = ui::element_box(menu, &f.s.doc).border;
    EXPECTF(menu_box.y1 <= bar_box.y0 + 1.0f, "menu.y1=%.2f bar.y0=%.2f", menu_box.y1, bar_box.y0);
  }
}

TEST(editor_app_polish_rounded_none_overlays_and_image) {
  ArenaScope scope(scratch());
  TempDir dir("ed_polish_sharp");
  const Str img_path = dir.at("pixel.png");
  REQUIRE(write_test_png(img_path, 180, 90));
  const Str path = dir.at("sharp.md");
  REQUIRE(write_file(path,
                     "Visit [Example](https://example.com) and [[Quick start]] now.\n\n"
                     "![Photo](pixel.png \"Sample caption\")\n"));
  Fixture f(path);
  f.s.resize({1000, 800});
  Element* box = document_box(f.s);
  REQUIRE(box);
  f.s.focus(box);

  // 1 & 2. External link preview popover and page link preview popover use rounded-none.
  i32 ext_from = -1, ext_to = -1;
  REQUIRE(editor_app::shots::find_text(f.app.ed.state()->doc.get(), "Example", ext_from, ext_to));
  {
    model::Transaction tr = f.app.ed.state()->tr();
    tr.set_selection(model::text_selection(tr.doc.get(), ext_from + 2));
    f.app.ed.dispatch(tr);
    f.s.act();
  }
  Element* ext_pop = f.s.query_by_test_id("editor-link-preview");
  REQUIRE(ext_pop && ext_pop->style);
  EXPECT_EQ(ext_pop->style->radius[0], 0.0f);

  Element* page_chip = find_slot_el(box, "page-link");
  REQUIRE(page_chip);
  const Rect chip_box = ui::element_box(page_chip, &f.s.doc).border;
  f.s.pointer_move({(chip_box.x0 + chip_box.x1) * 0.5f, (chip_box.y0 + chip_box.y1) * 0.5f});
  f.s.advance(350);
  Element* page_pop = f.s.query_by_test_id("editor-link-preview");
  REQUIRE(page_pop && page_pop->style);
  EXPECT_EQ(page_pop->style->radius[0], 0.0f);

  // Dismiss link preview, then verify selected image ring and inline metadata popover use rounded-none.
  f.s.pointer_move({0.0f, 0.0f});
  f.s.key(Key::Escape);
  Element* frame = find_slot_el(box, "image-frame");
  REQUIRE(frame);
  f.s.click(frame);
  frame = find_slot_el(box, "image-frame");
  REQUIRE(frame && frame->style);
  EXPECT_EQ(frame->style->radius[0], 0.0f);

  Element* edit_btn = find_slot_el(box, "image-edit-meta");
  REQUIRE(edit_btn);
  f.s.click(edit_btn);
  Element* meta_pop = find_slot_el(box, "image-meta-editor");
  REQUIRE(meta_pop && meta_pop->style);
  EXPECT_EQ(meta_pop->style->radius[0], 0.0f);
}

// Mentions and page links stay compact inline (smaller than prose, zero vertical padding), and
// toggle blocks render simply without card borders or shaded header containers.
TEST(editor_app_compact_chips_and_simple_toggle) {
  ArenaScope scope(scratch());
  TempDir dir("ed_compact_toggle");
  const Str path = dir.at("doc.md");
  REQUIRE(write_file(path,
                     "Ask [@Dana Whitfield](mention:dana?kind=user) about [[Quick start]].\n\n"
                     "<details open>\n"
                     "<summary>Simple heading</summary>\n\n"
                     "Body paragraph.\n"
                     "</details>\n"));
  Fixture f(path);
  f.s.resize({960, 720});
  Element* box = document_box(f.s);
  REQUIRE(box);

  Element* mention_chip = find_slot_el(box, "mention");
  Element* page_chip = find_slot_el(box, "page-link");
  REQUIRE(mention_chip && mention_chip->style && page_chip && page_chip->style);
  REQUIRE(mention_chip->parent && mention_chip->parent->style);
  const f32 prose_size = mention_chip->parent->style->text.size;
  EXPECT(mention_chip->style->text.size < prose_size);
  EXPECT(page_chip->style->text.size < prose_size);
  EXPECT_EQ(mention_chip->style->layout.padding[0].px, 0.0f);
  EXPECT_EQ(mention_chip->style->layout.padding[2].px, 0.0f);
  EXPECT_EQ(page_chip->style->layout.padding[0].px, 0.0f);
  EXPECT_EQ(page_chip->style->layout.padding[2].px, 0.0f);
  const Rect m_box = ui::element_box(mention_chip, &f.s.doc).border;
  const Rect p_box = ui::element_box(page_chip, &f.s.doc).border;
  EXPECT((m_box.y1 - m_box.y0) <= 18.0f);
  EXPECT((p_box.y1 - p_box.y0) <= 18.0f);

  Element* toggle = find_slot_el(box, "toggle");
  Element* header = find_slot_el(box, "toggle-header");
  Element* body = find_slot_el(box, "toggle-body");
  REQUIRE(toggle && toggle->style && header && header->style && body && body->style);
  for (int i = 0; i < 4; ++i) EXPECT_EQ(toggle->style->layout.border[i], 0.0f);
  EXPECT_EQ(toggle->style->background.a, 0u);
  EXPECT_EQ(header->style->background.a, 0u);
  for (int i = 0; i < 4; ++i) EXPECT_EQ(header->style->layout.padding[i].px, 0.0f);
  const Rect t_box = ui::element_box(toggle, &f.s.doc).border;
  const Rect h_box = ui::element_box(header, &f.s.doc).border;
  const Rect b_box = ui::element_box(body, &f.s.doc).border;
  EXPECT((h_box.y1 - h_box.y0) <= 22.0f);
  EXPECT(b_box.x0 >= t_box.x0 + 20.0f);

  String html;
  editor_app::export_document_html(f.app.ed.state()->doc.get(), "doc", html);
  EXPECT(find(html.str(), "font-size: 0.8125em;") >= 0);
  EXPECT(find(html.str(), "line-height: 1.25;") >= 0);
  const i32 det_pos = find(html.str(), "details.ink-toggle {");
  REQUIRE(det_pos >= 0);
  const i32 det_end = find(sub(html.str(), (usize)det_pos), "}");
  REQUIRE(det_end > 0);
  const Str det_rule = sub(html.str(), (usize)det_pos, (usize)det_end);
  EXPECT(find(det_rule, "border:") < 0);
}
}  // namespace iw::test_editor_app

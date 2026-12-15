#pragma once
// The editor app's document and its file: reading it, saving it, the dirty mark, and the file
// changing on disk while it is open. The window (editor_app.h) shows what this keeps.
//
//   editor notes.md      reads notes.md; a missing notes.md opens empty and the first save creates it
//   Ctrl+S               saves: fs::save_file writes beside the file and renames, so a failed save
//                        keeps the old bytes. The status line shows "Saving", then "Saved"
//   Ctrl+Shift+S         Save As: a dialog picks the file, and the window follows it
//   Ctrl+N, Ctrl+O       a new document, another file; with unsaved changes the app asks first
//
// The bytes: a save keeps the bytes of every top-level block the edits left alone (the markdown
// source ranges), the line ends ("a\r\nb" stays CRLF), the UTF-8 byte order mark and the final line
// end. A front matter ("---\ntitle: Notes\n---\n" first in the file) is not in the document and is
// saved as read. A new document's file is in the markdown writer's form and ends with "\n". A save
// that would remove HTML comments, tags or tag attributes from the edited blocks, or turn comments
// or tags into text, asks first and names them ("Saving removes 1 HTML tag": Save, Cancel;
// drops.h). Save covers what the prompt named: a later save that drops more asks again. A save that
// writes the whole file in the writer's form asks once per load. A file that is not UTF-8 opens
// read-only: saving it could not give its bytes back, so Save asks for another file.
//
// Dirty: the undo depth differs from the saved one, or the document does (pointer, then eq). Typing
// "Hi" then Ctrl+Z is clean again; typing "a" then Backspace is one more undo event, so it is
// dirty. With the history at its cap (100 events) a dropped event can leave an equal document
// dirty, never a changed one clean.
//
// The file on disk: the app watches the file's folder. Another program's write reloads a clean
// document in place (one undo step), and shows "notes.md changed on disk [Reload] [Keep mine]" over
// a dirty one; a deleted file shows "notes.md was deleted [Save]". A save whose file changed since
// it was read writes nothing ("Not saved: notes.md changed on disk").
#include "base/hash.h"
#include "counts.h"
#include "drops.h"
#include "rich_editor_view.h"
#include "find.h"
#include "format/markdown_format.h"
#include "html_export.h"
#include "links_nav.h"
#include "media.h"
#include "outline.h"
#include "platform/fs.h"
#include "platform/platform.h"
#include "plugins.h"
#include "settings.h"
#include "suggest_menu.h"

namespace editor_app {

namespace pf = iw::platform;

// What the app asks of its window; a test records the calls instead.
struct Host {
  Fn<void(Str title)> set_title;  // the OS title
  Fn<void()> close;               // closes the window (its close event comes back: request_close)
  Fn<void(const pf::FileDialogDesc&, Fn<void(const pf::FileDialogResult&)>)> file_dialog;
  Fn<void(const EditorSettings&)> save_settings;
  Fn<bool(Str url)> open_url;       // opens a validated external URL in the default browser
  Fn<bool(Str path)> open_file;     // opens a resolved local attachment with the OS default handler
  Fn<bool(Str path)> reveal_file;   // reveals a resolved local attachment in the OS file manager
  Fn<bool(Str text)> copy_text;     // copies plain text to the clipboard
  Fn<bool(const pf::TransferData&)> clipboard_write;
  Fn<bool(Arena&, u32 formats, Slice<const Str> custom, pf::TransferData*)> clipboard_read;
  Fn<u32()> clipboard_formats;
  Fn<bool(Str mime)> clipboard_has;
  Fn<bool(Slice<const u8> bytes, String* stored_src_out)> save_pasted_image;
};

// What runs once the document is saved or dropped.
enum class Then : u8 { None, Close, New, Open, OpenPath, CreatePage };

// Insert-media modal kind.
enum class MediaKind : u8 { None, Image, Attachment };

// Active link or [[Title]] page-link preview target (from pointer hover or caret/selection).
struct LinkPreview {
  editor::EditorHoverKind kind = editor::EditorHoverKind::None;
  i32 from = -1;
  i32 to = -1;
  String href;    // external link URL or page_link title
  Rect anchor{};  // view-local anchor rect when hovered
  bool from_hover = false;
};
enum class Banner : u8 { None, Changed, Deleted };
enum class FileAct : u8 { New, Open, Save, SaveAs };

// The suggestion menu's work, for the tests: a key that leaves the open suggestion as it was (none,
// in a paragraph) renders the menu 0 times, and the Pages menu lists the folder once when it opens,
// not once per key of its query.
struct MenuWork {
  u64 renders = 0;
  u64 listings = 0;
};

// The last read's times (time_ns()), which the bench splits (bench.h open): read to read_done is
// the read of the file, read_done to decoded its markdown decode, decoded to state the new state.
struct OpenTimes {
  u64 read = 0;       // load() asked for the file
  u64 read_done = 0;  // loaded() got its bytes
  u64 decoded = 0;    // install() decoded them
  u64 state = 0;      // install() made the state
  u64 bytes = 0;      // the bytes read
};

// The app's state, owned by the app (editor.cpp) or a test; the root component fills in the editor.
struct App {
  String path;  // the document's file, absolute; empty: a new document ("Untitled")
  PluginSet plugins = PluginSet::All;
  Host host;
  // Set by EditorApp while it is mounted.
  editor::EditorHandle ed;
  ui::Ref<ui::Element*> column;
  ui::StateHandle<u32> tick;  // set: the window shows what changed here
  bool picked = false;        // a menu entry ran: the closing menu gives the focus to the document
  bool picked_keep_focus = false;  // the menu entry moved focus itself (e.g. Find / Replace)

  Array<model::PluginRef>
      plugin_list;  // every state's: the set's, the file, outline, count, find, link and menu plugins, the file keys
  model::Keymap file_keys;              // the file keys, for keys the document does not get
  model::RcObject field{model::kImmortal, nullptr};  // the file plugin's state value
  // The editor's schema, held until the documents below go (members go in reverse order): the
  // window, and with it the editor's states, may go first.
  model::SchemaRef schema;
  // The outline plugin's (outline.h): its work, scratch for its updates, and whether the window
  // makes room for the outline (the document had a heading when it rendered).
  OutlineWork outline_work;
  Array<BlockRun> outline_runs;
  Array<Heading> outline_found;
  bool shown_outline = false;
  // The outline beside the text (editor_app.h). outline_active indexes the list: the heading the
  // outline marks. outline_pin is the block of the heading an entry's click scrolled to, marked
  // while the view stays there (a heading near the end stops below the view's top).
  ui::StateHandle<u32> outline_tick;  // set: the outline renders again
  u32 outline_active = kNoHeading;
  u32 outline_pin = kNoHeading;
  bool outline_picked = false;  // an entry of the outline's popover ran: its closing focuses the document
  String outline_label;         // scratch for an entry's text
  // The count plugin's (counts.h): its work and scratch for its updates; the status line's count.
  CountWork count_work;
  Array<BlockRun> count_runs;
  String count_text;                // an inline leaf's text
  ui::StateHandle<u32> count_tick;  // set: the count renders again
  String count_label;               // "1,204 words"
  // Find and Replace (find.h; the bar and highlight overlay are in editor_app.h): the query as
  // typed and prepared for find_opts, the active match in find_doc, and Replace state.
  bool find_open = false;
  bool find_replace_open = false;
  bool find_focus_replace = false;
  FindOptions find_opts;
  String find_query;    // "The"
  String find_needle;   // "the" (or "The" when find_opts.match_case)
  String find_replace;  // replacement text
  FindHit find_hit;
  model::NodeRef find_doc;
  u32 find_focus = 0;
  bool find_shown_on = false;        // the bar shows "3 of 12": the selection is on find_hit
  ui::StateHandle<u32> find_tick;    // set: the bar renders again
  ui::StateHandle<u32> find_hl_tick; // set: the document highlight overlay renders again
  CountWork find_work;               // the find plugin's
  u64 find_walks = 0;                // walks over the whole document (find_walk)
  Array<BlockRun> find_runs;
  String find_text;
  String find_deco_text;
  String find_hl_text;
  String find_label;  // "3 of 12"
  struct FindHighlightRect {
    f32 x = 0, y = 0, w = 0, h = 0;
    bool active = false;
    bool operator==(const FindHighlightRect&) const = default;
  };
  Array<FindHighlightRect> find_hl_rects;
  editor::EditorDecorations find_deco;
  // The link editor (the links plugin's state; the bar is in editor_app.h): the field's text, the
  // openings (each one starts the field again from the link's href), and whether Enter refused the
  // text ("javascript:x").
  ui::StateHandle<u32> link_tick;                         // set: the bar renders again
  ui::Ref<ui::Element*> link_el;                          // the open link editor bar, anchored to caret/selection
  model::RcObject link_field{model::kImmortal, nullptr};  // the link plugin's state value
  u32 link_opens = 0;
  String link_text;  // "example.com"
  bool link_refused = false;
  // Floating selection formatting toolbar and right-click context menu (editor_app.h).
  ui::StateHandle<u32> fmt_bar_tick;
  ui::Ref<ui::Element*> fmt_bar_el;
  bool fmt_turn_open = false;
  const model::Node* fmt_dismissed_doc = nullptr;
  i32 fmt_dismissed_from = -1;
  i32 fmt_dismissed_to = -1;
  ui::StateHandle<u32> ctx_tick;
  ui::Ref<ui::Element*> ctx_el;
  bool ctx_open = false;
  bool ctx_turn_open = false;
  V2 ctx_pos{};
  f32 col_obs_w = 0.0f;
  f32 col_obs_h = 0.0f;
  model::RcObject overlay_field{model::kImmortal, nullptr};
  // Hover/caret link & [[Title]] page-link preview popover (editor_app.h).
  ui::StateHandle<u32> link_pop_tick;
  ui::Ref<ui::Element*> link_pop_el;
  ui::Ui* link_pop_ui = nullptr;
  ui::TimerId link_pop_close_timer;
  ui::TimerId link_pop_copied_timer;
  bool link_pop_held = false;
  bool link_pop_inside = false;
  bool link_pop_copied = false;
  LinkPreview link_pop_hold;
  LinkPreview link_pop_shown;  // snapshot of the rendered LinkPopover target for button handlers
  const model::Node* link_pop_dismissed_doc = nullptr;
  i32 link_pop_dismissed_from = -1;
  i32 link_pop_dismissed_to = -1;
  bool link_commit_tracking = false;
  i32 link_commit_pos = -1;
  // The suggestion menu (editor_app.h): the open suggestion it shows (suggest_menu.h), the item
  // Enter chooses, and the markdown files beside the document that the Pages menu lists.
  ui::StateHandle<u32> menu_tick;  // set: the menu renders again
  ui::Ref<ui::Element*> menu_el;   // the open menu's listbox, positioned beside its trigger
  MenuKind menu_kind = MenuKind::None;
  i32 menu_from = 0;
  String menu_query;
  u32 menu_index = 0;
  MenuWork menu_work;
  model::RcObject menu_field{model::kImmortal, nullptr};  // the menu plugin's state value
  Array<MenuItem> menu_list;                              // scratch for the items
  Array<String> pages;  // "Quick start" for Quick start.md
  fs::Listing* pages_listing = nullptr;
  // Persisted settings and in-app theme switcher dialog (theme_dialog.h).
  EditorSettings settings = settings_default();
  String settings_file;
  bool theme_open = false;
  bool theme_cancel_keyboard = false;
  ui::StateHandle<u32> theme_tick;
  ui::Ref<ui::Element*> theme_button;

  // Insert Image / Insert Attachment modal state.
  MediaKind media_open = MediaKind::None;
  u32 media_opens = 0;      // bumped when MediaDialog opens (MenuList preserves dialog focus)
  u32 media_field_rev = 0;  // bumped when Browse populates fields so Inputs reset to new defaults
  String media_src;
  String media_alt;         // alt text (Image) or display name (Attachment)
  String media_caption;     // optional caption/title (Image)
  String media_mime;        // inferred MIME type (Attachment)
  i64 media_size = -1;      // file size in bytes (Attachment), or -1 if unknown
  String media_error;
  ui::StateHandle<u32> media_tick;
  ui::Ref<ui::Element*> media_src_el;

  // The file read before EditorApp's first render, which takes it: main() reads the file before
  // the window shows its first frame.
  model::StateRef first;

  // The file as read or last saved.
  bool on_disk = false;     // it exists: disk is the next save's expect
  fs::Entry disk;
  u64 disk_hash = 0;        // of its bytes
  String front;             // its front matter ("---\ntitle: Notes\n---\n"), saved as read
  format::MdSource source;  // the markdown after it: its blocks, whose bytes the next save keeps
  bool bom = false;
  bool crlf = false;
  String read_only;         // why the document cannot be edited; empty: it can
  fs::Watch* watch = nullptr;

  // Dirty: the saved document and undo depth, and the last answer (keyed on a document and depth).
  model::NodeRef saved_doc;
  u32 saved_depth = 0;
  model::NodeRef seen_doc;
  u32 seen_depth = 0;
  bool seen_dirty = false;
  u64 dirty_compares = 0;    // documents compared with the saved one (differs, Node::eq)
  bool shown_dirty = false;  // what the window shows
  u32 name_rev = 0;          // bumped when path changes
  String os_title;

  // Reads, saves and checks in flight.
  bool loading = false;
  u64 gen = 0;  // the read in flight; a newer one drops older results
  String load_target;
  OpenTimes opened;
  u32 saving = 0;
  u32 exporting = 0;
  String export_name;
  bool queued = false;  // Save during a save: another one after it
  String pending_path;
  String pending_sep;  // the line end the save puts after a front matter that has none
  format::MdSource pending_source;
  model::NodeRef pending_doc;
  u32 pending_depth = 0;
  u64 pending_hash = 0;
  bool checking = false;
  bool recheck = false;      // a change arrived during a read or save: check after it
  bool reload_next = false;  // [Reload]: the next check takes the file whatever the document holds
  u64 check_gen = 0;
  Banner banner = Banner::None;
  fs::Entry changed_entry;  // Banner::Changed: the file as the check read it ([Keep mine] saves over it)
  u64 changed_hash = 0;
  String status;  // a failed save's message

  // A save that drops HTML comments, tags or attributes asks first, each time, and one that writes
  // the whole file again asks once per load (drops.h).
  bool rewrite_ok = false;    // a rewrite prompt's Save: the document as read may be written whole
  bool drop_open = false;     // the prompt is open, for a save to drop_path
  bool drop_rewrite = false;  // it asks about writing the whole file
  model::NodeRef drop_doc;    // the document it names, which its Save saves without asking again
  String drop_path;
  String drop_title;  // "Saving removes 1 HTML comment"
  String drop_text;   // "Edited blocks are saved without <!-- c -->."

  // Leaving the document.
  Then ask = Then::None;         // the unsaved changes dialog is open, for this
  Then after_save = Then::None;  // the dialog's Save: then this
  String pending_open_path;      // Then::OpenPath target (recent file or dropped file)
  String pending_page_title;     // Then::CreatePage target title
  u32 creating_page = 0;
  bool file_drag = false;        // an OS file drag is currently over the window
  bool dialog = false;           // a file dialog is open
  bool leaving = false;          // the window closes
  bool stopped = false;

  App() = default;
  App(const App&) = delete;
  App& operator=(const App&) = delete;
  ~App();
};

inline Str name_of(const App* app) { return app->path.len() ? fs::path_name(app->path.str()) : Str("Untitled"); }

// The window shows what changed (a re-render of EditorApp).
inline void bump(App* app) {
  if (app->tick.alive()) app->tick.set(app->tick.get() + 1);
}

// The outline shows what changed: its headings, the one it marks.
inline void outline_bump(App* app) {
  if (app->outline_tick.alive()) app->outline_tick.set(app->outline_tick.get() + 1);
}

// The suggestion menu shows what changed: another suggestion or query, item or list of pages.
inline void menu_bump(App* app) {
  if (app->menu_tick.alive()) app->menu_tick.set(app->menu_tick.get() + 1);
}

// The status line's word count shows what changed.
inline void count_bump(App* app) {
  if (app->count_tick.alive()) app->count_tick.set(app->count_tick.get() + 1);
}

// The find bar shows what changed: opened or closed, the number of matches, the match it selects.
inline void find_bump(App* app) {
  if (app->find_tick.alive()) app->find_tick.set(app->find_tick.get() + 1);
}

// The document highlight overlay shows what changed: query, options, active hit, scroll, or a
// matching block's geometry.
inline void find_hl_bump(App* app) {
  if (app->find_hl_tick.alive()) app->find_hl_tick.set(app->find_hl_tick.get() + 1);
}

// The link editor's bar shows what changed: opened, closed, the text refused.
inline void link_bump(App* app) {
  if (app->link_tick.alive()) app->link_tick.set(app->link_tick.get() + 1);
}

// The link/page-link preview popover shows what changed: hover, caret target, or copy feedback.
inline void link_pop_bump(App* app) {
  if (app->link_pop_tick.alive()) app->link_pop_tick.set(app->link_pop_tick.get() + 1);
}

// The floating selection formatting toolbar shows what changed.
inline void fmt_bar_bump(App* app) {
  if (app->fmt_bar_tick.alive()) app->fmt_bar_tick.set(app->fmt_bar_tick.get() + 1);
}

// The document right-click context menu shows what changed.
inline void ctx_bump(App* app) {
  if (app->ctx_tick.alive()) app->ctx_tick.set(app->ctx_tick.get() + 1);
}

inline void ctx_menu_close(App* app) {
  if (!app->ctx_open && !app->ctx_turn_open) return;
  app->ctx_open = false;
  app->ctx_turn_open = false;
  ctx_bump(app);
  fmt_bar_bump(app);
  link_pop_bump(app);
}

inline void link_pop_clear_close_timer(App* app) {
  if (app->link_pop_ui && app->link_pop_close_timer.index) app->link_pop_ui->clear_timer(app->link_pop_close_timer);
  app->link_pop_close_timer = {};
}

inline void link_pop_clear_copied_timer(App* app) {
  if (app->link_pop_ui && app->link_pop_copied_timer.index) app->link_pop_ui->clear_timer(app->link_pop_copied_timer);
  app->link_pop_copied_timer = {};
}

inline void link_pop_clear_timers(App* app) {
  link_pop_clear_close_timer(app);
  link_pop_clear_copied_timer(app);
}

inline void link_pop_clear_hold(App* app) {
  link_pop_clear_close_timer(app);
  app->link_pop_held = false;
  app->link_pop_inside = false;
  app->link_pop_hold = {};
}

inline void link_pop_schedule_close(App* app) {
  if (!app->link_pop_held || app->link_pop_inside) return;
  link_pop_clear_close_timer(app);
  if (!app->link_pop_ui) {
    link_pop_clear_hold(app);
    link_pop_bump(app);
    return;
  }
  app->link_pop_close_timer = app->link_pop_ui->set_timeout(
      [app] {
        app->link_pop_close_timer = {};
        if (app->stopped || app->link_pop_inside) return;
        app->link_pop_held = false;
        app->link_pop_hold = {};
        link_pop_bump(app);
      },
      180.0);
}

// The theme picker dialog shows what changed: opened or closed.
inline void theme_bump(App* app) {
  if (app->theme_tick.alive()) app->theme_tick.set(app->theme_tick.get() + 1);
}

inline void theme_open(App* app) {
  if (app->theme_open) return;
  app->theme_cancel_keyboard = false;
  app->theme_open = true;
  ctx_menu_close(app);
  fmt_bar_bump(app);
  theme_bump(app);
  bump(app);
}

inline void theme_close(App* app, bool keyboard_cancel = false) {
  if (!app->theme_open) return;
  app->theme_cancel_keyboard = keyboard_cancel;
  app->theme_open = false;
  fmt_bar_bump(app);
  theme_bump(app);
  bump(app);
}

inline void theme_commit(App* app, const ui::ThemeRow& row, ui::ThemeMode mode) {
  app->settings.theme = &row;
  app->settings.mode = mode;
  if (app->host.save_settings) app->host.save_settings(app->settings);
  theme_close(app, false);
}

// ---------------------------------------------------------------------------------------------
// Dirty

// Whether state differs from the saved document: the undo depth, then the document. Only the same
// depth compares the documents (Ctrl+Z back to the save, or the history trimming its 120 events to
// 100 and coming back up to the saved depth): saved at depth 3, the keys typed next are at depth 4
// and compare nothing.
inline bool differs(App* app, const model::EditorState& state) {
  const u32 depth = model::undo_depth(state);
  const model::Node* doc = state.doc.get();
  if (app->seen_doc.get() == doc && app->seen_depth == depth) return app->seen_dirty;
  const model::Node* saved = app->saved_doc.get();
  bool dirty = depth != app->saved_depth || (doc != saved && !saved);
  if (!dirty && doc != saved) {
    ++app->dirty_compares;
    dirty = !doc->eq(saved);
  }
  app->seen_doc = state.doc;
  app->seen_depth = depth;
  app->seen_dirty = dirty;
  return dirty;
}

inline bool is_dirty(App* app) {
  if (!app->ed.alive()) return false;
  const model::StateRef state = app->ed.state();
  return state && differs(app, *state);
}

inline void mark_saved(App* app, const model::EditorState& state) {
  app->saved_doc = state.doc;
  app->saved_depth = model::undo_depth(state);
  app->seen_doc = {};
}

// "notes.md * - Editor" while dirty, "notes.md - Editor" when not.
inline void update_title(App* app) {
  String title;
  title.append(name_of(app));
  if (is_dirty(app)) title.append(" *");
  title.append(" - Editor");
  if (title.str() == app->os_title.str()) return;
  app->os_title.clear();
  app->os_title.append(title.str());
  if (app->host.set_title) app->host.set_title(title.str());
}

// ---------------------------------------------------------------------------------------------
// The bytes

struct Scan {
  bool bom = false;
  bool crlf = false;   // the first line ends with "\r\n"
  i64 invalid = -1;    // the file offset of the first byte that is not UTF-8
};

inline Scan scan_bytes(Slice<const u8> data) {
  Scan s;
  const char* p = (const char*)data.data;
  const usize n = data.len;
  usize i = 0;
  if (n >= 3 && (u8)p[0] == 0xEF && (u8)p[1] == 0xBB && (u8)p[2] == 0xBF) {
    s.bom = true;
    i = 3;
  }
  bool line = false;
  while (i < n) {
    const u8 c = (u8)p[i];
    if (c < 0x80) {
      if (c == '\n' && !line) {
        line = true;
        s.crlf = i > 0 && p[i - 1] == '\r';
      }
      ++i;
      continue;
    }
    u32 cp = 0;
    const u32 used = utf8_decode(p + i, n - i, &cp);
    if (!used || (cp == 0xFFFD && used == 1)) {  // a real U+FFFD takes 3 bytes
      s.invalid = (i64)i;
      break;
    }
    i += used;
  }
  return s;
}

// The text after the byte order mark.
inline Str body(Slice<const u8> data, const Scan& s) {
  const usize skip = s.bom ? 3 : 0;
  return Str((const char*)data.data + skip, data.len - skip);
}

// The line at text[at] without its line end and the spaces or tabs at its end; at moves past it.
inline Str next_line(Str text, usize& at) {
  const usize start = at;
  while (at < text.len() && text[at] != '\n') ++at;
  usize end = at;
  if (at < text.len()) ++at;
  while (end > start && (text[end - 1] == '\r' || text[end - 1] == ' ' || text[end - 1] == '\t')) --end;
  return sub(text, start, end - start);
}

// The bytes of the front matter text starts with, through the line end of its closing line: a
// "---" line, a line that is not blank, and lines up to a "---" or "..." line. 34 for
// "---\ntitle: Notes\ntags: [a, b]\n---\n\n# Notes"; 0 for "---\n\nText" (a thematic break).
inline usize front_matter(Str text) {
  usize at = 0;
  if (!(next_line(text, at) == Str("---")) || at == text.len()) return 0;
  for (bool first = true; at < text.len(); first = false) {
    const Str line = next_line(text, at);
    if (first && !line.len()) return 0;
    if (line == Str("---") || line == Str("...")) return at;
  }
  return 0;
}

inline u64 hash_of(Slice<const u8> data) { return hash_bytes(data.data, data.len); }

inline bool same_file(const fs::Entry& a, const fs::Entry& b) {
  return a.id == b.id && a.size == b.size && a.modified == b.modified;
}

// File names as the file system compares them: ASCII case-insensitive on Windows and macOS.
inline bool same_name(Str a, Str b) {
  if (a.len() != b.len()) return false;
  for (usize i = 0; i < a.len(); ++i) {
    char x = a[i], y = b[i];
#if !IW_OS_LINUX
    if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
    if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
#endif
    if (x != y) return false;
  }
  return true;
}

inline const pf::FileFilter kMarkdownFiles[] = {{"Markdown", "*.md;*.markdown"}, {"All files", "*.*"}};
inline const pf::FileFilter kHtmlFiles[] = {{"HTML", "*.html;*.htm"}, {"All files", "*.*"}};
inline const pf::FileFilter kImageFiles[] = {
    {"Images", "*.png;*.jpg;*.jpeg"},
    {"All files", "*.*"},
};
inline const pf::FileFilter kAllFiles[] = {{"All files", "*.*"}};

inline Str doc_dir(const App* app) {
  return (app && app->path.len()) ? fs::path_parent(app->path.str()) : Str();
}

inline void media_bump(App* app) {
  if (app && app->media_tick.alive()) app->media_tick.set(app->media_tick.get() + 1);
}

inline void persist_settings(App* app) {
  if (app->host.save_settings) app->host.save_settings(app->settings);
}

inline void remember_recent(App* app, Str path) {
  if (settings_add_recent(&app->settings, path)) persist_settings(app);
}

inline void clear_recent_files(App* app) {
  if (!settings_clear_recent(&app->settings)) return;
  persist_settings(app);
  bump(app);
}

inline void clear_pending_open(App* app) {
  app->pending_open_path.clear();
  app->pending_page_title.clear();
}

// ---------------------------------------------------------------------------------------------
// The file plugin: the file commands (fileNew, fileOpen, fileSave, fileSaveAs, for the menus and
// keys) and a state field that tells the window when the dirty mark changes.

inline const model::PluginKey kFileKey{"editor-app-file"};

bool file_command(const model::Command& self, const model::EditorState& state, const model::DispatchFn* dispatch,
                  model::ViewLike* view);
bool media_command(const model::Command& self, const model::EditorState& state, const model::DispatchFn* dispatch,
                   model::ViewLike* view);

inline model::Command file_cmd(App* app, FileAct act) {
  return model::Command{.run = file_command, .a = (i32)act, .p = app, .multi = true};
}

inline model::Command media_cmd(App* app, MediaKind kind) {
  return model::Command{.run = media_command, .a = (i32)kind, .p = app, .multi = true};
}

inline model::RcRef file_field_init(const model::Plugin* plugin, const model::StateInit&, const model::EditorState&) {
  return model::RcRef(&((App*)plugin->spec.data)->field);
}

// Every state the editor makes passes here, including ones it drops (a read-only refusal): the
// window re-renders when the answer differs from what it shows, and reads the installed state.
inline model::RcRef file_field_apply(const model::Plugin* plugin, const model::Transaction&, const model::RcObject* value,
                                     const model::EditorState&, const model::EditorState& next) {
  App* app = (App*)plugin->spec.data;
  if (differs(app, next) != app->shown_dirty) bump(app);
  return model::RcRef(value);
}

inline model::PluginRef file_plugin(App* app) {
  const model::NamedCommand commands[] = {
      {"fileNew", file_cmd(app, FileAct::New)},
      {"fileOpen", file_cmd(app, FileAct::Open)},
      {"fileSave", file_cmd(app, FileAct::Save)},
      {"fileSaveAs", file_cmd(app, FileAct::SaveAs)},
  };
  model::PluginSpec spec;
  spec.name = "editor-app-file";
  spec.key = &kFileKey;
  spec.priority = 0;  // after the history (100): undo_depth of the new state is known in apply
  spec.state.init = file_field_init;
  spec.state.apply = file_field_apply;
  spec.commands = {commands, IW_COUNT(commands)};
  spec.data = app;
  return model::plugin_create(spec);
}

inline model::PluginRef media_plugin(App* app) {
  const model::NamedCommand commands[] = {
      {"openImageInsert", media_cmd(app, MediaKind::Image)},
      {"openAttachmentInsert", media_cmd(app, MediaKind::Attachment)},
  };
  model::PluginSpec spec;
  spec.name = "editor-app-media";
  spec.priority = 0;
  spec.commands = {commands, IW_COUNT(commands)};
  spec.data = app;
  return model::plugin_create(spec);
}

// ---------------------------------------------------------------------------------------------
// The outline plugin: a state field with the document's headings (outline.h). The window
// re-renders when the document gets its first heading or loses its last one, which moves the
// text's right edge (editor_app.h), and the outline when its list changes. A clicked heading's
// block follows the edits (block_after): typing in it keeps it marked.

inline model::RcRef outline_field_init(const model::Plugin* plugin, const model::StateInit& config, const model::EditorState&) {
  return outline_of(config.doc, &((App*)plugin->spec.data)->outline_work);
}

inline model::RcRef outline_field_apply(const model::Plugin* plugin, const model::Transaction& tr, const model::RcObject* value,
                                        const model::EditorState&, const model::EditorState&) {
  App* app = (App*)plugin->spec.data;
  model::RcRef next = outline_next(value, tr, app->outline_runs, app->outline_found, &app->outline_work);
  if (app->outline_pin != kNoHeading && tr.doc_changed()) app->outline_pin = block_after(app->outline_runs, app->outline_pin);
  if (next.get() != value) outline_bump(app);
  if ((((const Outline*)next.get())->headings.len != 0) != app->shown_outline) bump(app);
  return next;
}

inline model::PluginRef outline_plugin(App* app) {
  model::PluginSpec spec;
  spec.name = "editor-app-outline";
  spec.key = &kOutlineKey;
  spec.state.init = outline_field_init;
  spec.state.apply = outline_field_apply;
  spec.data = app;
  return model::plugin_create(spec);
}

// Whether the document has a heading, which the window makes room for.
inline bool has_outline(const model::EditorState& state) {
  const Outline* o = outline_in(state);
  return o && o->headings.len;
}

// ---------------------------------------------------------------------------------------------
// The count plugin: a state field with the document's word count (counts.h), which the status line
// shows. A key inside a word keeps the field's object, so the count does not render again.

inline model::RcRef count_field_init(const model::Plugin* plugin, const model::StateInit& config, const model::EditorState&) {
  App* app = (App*)plugin->spec.data;
  return counts_of(config.doc, app->count_text, &app->count_work);
}

inline model::RcRef count_field_apply(const model::Plugin* plugin, const model::Transaction& tr, const model::RcObject* value,
                                      const model::EditorState&, const model::EditorState&) {
  App* app = (App*)plugin->spec.data;
  model::RcRef next = counts_next(value, tr, app->count_runs, app->count_text, &app->count_work);
  if (next.get() != value) count_bump(app);
  return next;
}

inline model::PluginRef count_plugin(App* app) {
  model::PluginSpec spec;
  spec.name = "editor-app-counts";
  spec.key = &kCountsKey;
  spec.state.init = count_field_init;
  spec.state.apply = count_field_apply;
  spec.data = app;
  return model::plugin_create(spec);
}

// ---------------------------------------------------------------------------------------------
// Find and Replace (find.h): a state field with the number of matches of the bar's query and
// options, inline match text decorations (kEditorDecorationsKey), the commands that open the bar
// (Mod-f "find", Mod-h "findReplace"), and Replace / Replace All. The bar and highlight overlay
// (editor_app.h) render again only when their inputs change, not on unrelated edits.

inline bool find_can_replace(const App* app) { return !app->read_only.len() && !app->loading; }

// Whether state's selection is on the match the bar selected, in the document it was found in:
// the bar then shows "3 of 12", else "12 matches".
inline bool find_on_hit(const App* app, const model::EditorState& state) {
  const model::Selection& sel = state.selection;
  return app->find_hit.number && state.doc.get() == app->find_doc.get() && sel.from() == app->find_hit.from &&
         sel.to() == app->find_hit.to;
}

// Top-level block range [first, last) intersecting the document viewport padded by overscan_px
// pixels above and below. Binary searches block_top in O(log N).
inline void find_visible_blocks(const App* app, const model::Node* doc, f32 overscan_px, u32* first, u32* last) {
  const u32 total = doc ? (u32)doc->child_count() : 0;
  *first = 0;
  *last = 0;
  if (!total || !app->ed.alive()) return;
  const f32 scroll_y = app->ed.scroll_offset();
  ui::Element* col = app->column.get();
  const f32 view_h = col && col->rect.h() > 0.0f ? col->rect.h() : 900.0f;
  const f32 top_y = max(0.0f, scroll_y - overscan_px);
  const f32 bottom_y = scroll_y + view_h + overscan_px;
  // First block whose top is > top_y (then step back 1 so the block straddling top_y is included).
  u32 lo = 0, hi = total;
  while (lo < hi) {
    const u32 mid = lo + (hi - lo) / 2;
    if (app->ed.block_top(mid) <= top_y) lo = mid + 1;
    else hi = mid;
  }
  const u32 start = lo ? lo - 1 : 0;
  // First block whose top is >= bottom_y.
  lo = start;
  hi = total;
  while (lo < hi) {
    const u32 mid = lo + (hi - lo) / 2;
    if (app->ed.block_top(mid) < bottom_y) lo = mid + 1;
    else hi = mid;
  }
  *first = start;
  *last = lo;
}

inline model::RcRef find_field_init(const model::Plugin* plugin, const model::StateInit& config, const model::EditorState&) {
  App* app = (App*)plugin->spec.data;
  return finds_of(config.doc, app->find_open ? app->find_needle.str() : Str(), app->find_text, &app->find_work,
                  app->find_opts);
}

inline model::RcRef find_field_apply(const model::Plugin* plugin, const model::Transaction& tr, const model::RcObject* value,
                                     const model::EditorState&, const model::EditorState& next) {
  App* app = (App*)plugin->spec.data;
  bool touched_match = false;
  model::RcRef out = finds_next(value, tr, app->find_runs, app->find_text, &app->find_work, &touched_match);
  const bool hit_changed = app->find_open && find_on_hit(app, next) != app->find_shown_on;
  if (out.get() != value || hit_changed) find_bump(app);
  if (out.get() != value || hit_changed || touched_match || (app->find_open && app->find_needle.len() && tr.doc_changed()))
    find_hl_bump(app);
  return out;
}

// Inline text decoration hook: paints high-contrast text color over every match in a textblock.
// Paired with the FindHighlights background overlay in editor_app.h so matches stand out cleanly
// in both light and dark modes without disturbing shaping or line layout.
inline Slice<const text::ColorRun> find_deco_runs(const editor::EditorDecorate& d) {
  d.out->clear();
  if (!d.state || !d.block) return {};
  const Finds* f = finds_in(*d.state);
  if (!f || !f->query.len()) return {};
  App* app = (App*)d.data;
  find_text(d.block, app->find_deco_text, f->opts.match_case);
  const u32 qlen = (u32)f->query.len();
  each_match(
      app->find_deco_text.str(), f->query.str(),
      [&](usize i) {
        d.out->push({.from = (u32)i, .to = (u32)i + qlen, .light = rgb(0x78350F), .dark = rgb(0xFEF08A)});
      },
      f->opts.whole_word);
  return d.out->slice();
}

// Re-renders only visible/overscan textblocks whose match runs changed when query or options changed.
inline void find_deco_changed(const model::EditorState& before, const model::EditorState& after, Array<i32>* positions,
                              void* data) {
  const Finds* a = finds_in(before);
  const Finds* b = finds_in(after);
  if (a == b) return;
  const Str qa = a ? a->query.str() : Str();
  const Str qb = b ? b->query.str() : Str();
  const FindOptions oa = a ? a->opts : FindOptions{};
  const FindOptions ob = b ? b->opts : FindOptions{};
  if (qa == qb && oa == ob) return;
  App* app = (App*)data;
  u32 first = 0, last = 0;
  find_visible_blocks(app, after.doc.get(), 512.0f, &first, &last);
  each_textblock_in(after.doc.get(), first, last, [&](const model::Node* block, i32 pos, u32) {
    bool hit = false;
    if (qa.len()) hit = textblock_matches(block, qa, app->find_deco_text, oa) > 0;
    if (!hit && qb.len()) hit = textblock_matches(block, qb, app->find_deco_text, ob) > 0;
    if (hit) positions->push(pos + 1);
  });
}

enum class FindStep : u8 { Query, Next, Previous };

inline bool find_in_closed_toggle(const model::Node* doc, i32 pos) {
  if (!doc || pos < 0 || pos > doc->content_size()) return false;
  const model::ResolvedPos r = model::resolve(doc, pos);
  for (i32 d = 1; d <= r.depth; ++d) {
    const model::Node* anc = r.node(d);
    if (anc->type->name == Str("toggle") && !anc->attr("open").truthy() && r.index(d) >= 1) return true;
  }
  return false;
}

// Expands any closed ancestor toggle whose body contains pos so jumping to or replacing a hidden
// match reveals it atomically in the same transaction instead of snapping selection back out.
inline void find_reveal_toggles(model::Transaction& tr, i32 pos) {
  const model::Node* doc = tr.doc.get();
  if (!doc || pos < 0 || pos > doc->content_size()) return;
  const model::ResolvedPos r = model::resolve(doc, pos);
  for (i32 d = 1; d <= r.depth; ++d) {
    const model::Node* anc = r.node(d);
    if (anc->type->name == Str("toggle") && !anc->attr("open").truthy() && r.index(d) >= 1)
      tr.set_node_attribute(r.before(d), "open", true);
  }
}

// Selects the match step goes to (find_walk: the first one at or after the selection for a new
// query, the next one, the previous one) and scrolls its block into view. The transaction carries
// the number of matches for the field.
inline void find_go(App* app, FindStep step) {
  if (!app->ed.alive()) return;
  const model::StateRef state = app->ed.state();
  if (!state) return;
  const bool can_edit = find_can_replace(app);
  FindHit hit;
  u64 n = 0;
  if (app->find_needle.len()) {
    const model::Selection& sel = state->selection;
    i32 from = step == FindStep::Next ? sel.to() : sel.from();
    // In read-only mode we must not mutate doc to open a collapsed toggle; step past the snapped
    // hidden hit so Find Next/Prev still advances through the rest of the document without looping.
    if (!can_edit && step != FindStep::Query && app->find_hit.number && app->find_doc.get() == state->doc.get() &&
        find_in_closed_toggle(state->doc.get(), app->find_hit.from)) {
      from = step == FindStep::Next ? app->find_hit.to : app->find_hit.from;
    }
    ++app->find_walks;
    n = find_walk(state->doc.get(), app->find_needle.str(), from, step != FindStep::Previous, app->find_text, &hit,
                  &app->find_work, app->find_opts);
  }
  const Finds* had = finds_in(*state);
  model::Transaction tr = state->tr();
  if (had && had->matches == n && had->query.str() == app->find_needle.str() && had->opts == app->find_opts)
    tr.set_meta_obj(&kFindKey, model::RcRef(had));
  else
    tr.set_meta_obj(&kFindKey, finds_make(app->find_needle.str(), n, app->find_opts));
  if (hit.number) {
    if (can_edit) find_reveal_toggles(tr, hit.from);
    tr.set_selection(model::text_selection(tr.doc.get(), hit.from, hit.to));
  }
  app->find_hit = hit;
  app->find_doc = tr.doc;
  app->ed.dispatch(tr);
  if (const model::StateRef after = app->ed.state()) app->find_doc = after->doc;
  if (hit.number) app->ed.scroll_to_block(hit.block, ui::ScrollAlign::Nearest);
  find_bump(app);
  find_hl_bump(app);
}

// The bar's field changed: text is its query ("The").
inline void find_set_query(App* app, Str text) {
  app->find_query.clear();
  app->find_query.append(text);
  find_query_of(text, app->find_needle, app->find_opts.match_case);
  find_go(app, FindStep::Query);
}

inline void find_set_replace(App* app, Str text) {
  app->find_replace.clear();
  app->find_replace.append(text);
}

inline void find_set_options(App* app, FindOptions opts) {
  if (app->find_opts == opts) return;
  app->find_opts = opts;
  find_query_of(app->find_query.str(), app->find_needle, app->find_opts.match_case);
  if (app->find_open) find_go(app, FindStep::Query);
  else find_bump(app);
}

inline void find_toggle_replace(App* app) {
  app->find_replace_open = !app->find_replace_open;
  find_bump(app);
}

// Replaces the active match with find_replace and advances to the next match. If the selection is
// not currently on the active match, jumps to the next match first so the user sees it before
// replacing.
inline void find_replace_one(App* app) {
  if (!app->ed.alive() || !find_can_replace(app) || !app->find_needle.len()) return;
  const model::StateRef state = app->ed.state();
  if (!state) return;
  if (!find_on_hit(app, *state)) {
    find_go(app, FindStep::Query);
    return;
  }
  const i32 from = app->find_hit.from;
  const i32 to = app->find_hit.to;
  const Str repl = app->find_replace.str();
  model::Transaction tr = state->tr();
  tr.clear_stored_marks();
  tr.insert_text(repl, from, to);
  model::close_history(tr);
  FindHit next_hit;
  ++app->find_walks;
  const i32 after_pos = clamp(from + (i32)repl.len(), 0, tr.doc->content_size());
  const u64 n = find_walk(tr.doc.get(), app->find_needle.str(), after_pos, true, app->find_text, &next_hit,
                          &app->find_work, app->find_opts);
  tr.set_meta_obj(&kFindKey, finds_make(app->find_needle.str(), n, app->find_opts));
  if (next_hit.number) {
    find_reveal_toggles(tr, next_hit.from);
    tr.set_selection(model::text_selection(tr.doc.get(), next_hit.from, next_hit.to));
  } else {
    tr.set_selection(model::text_selection(tr.doc.get(), after_pos));
  }
  const FindHit prev_hit = app->find_hit;
  const model::NodeRef prev_doc = app->find_doc;
  app->find_hit = next_hit;
  app->find_doc = tr.doc;
  if (!app->ed.dispatch(tr)) {
    app->find_hit = prev_hit;
    app->find_doc = prev_doc;
    return;
  }
  if (const model::StateRef after = app->ed.state()) app->find_doc = after->doc;
  else app->find_doc = {};
  if (next_hit.number) app->ed.scroll_to_block(next_hit.block, ui::ScrollAlign::Nearest);
  find_bump(app);
  find_hl_bump(app);
}

// Replaces every match in the document in a single transaction so one Mod+Z undoes all of them.
inline void find_replace_all(App* app) {
  if (!app->ed.alive() || !find_can_replace(app) || !app->find_needle.len()) return;
  const model::StateRef state = app->ed.state();
  if (!state) return;
  Array<FindRange> ranges;
  ++app->find_walks;
  find_collect(state->doc.get(), app->find_needle.str(), app->find_opts, app->find_text, &ranges, &app->find_work);
  if (!ranges.len) return;
  const Str repl = app->find_replace.str();
  model::Transaction tr = state->tr();
  tr.clear_stored_marks();
  for (usize i = ranges.len; i > 0; --i) {
    const FindRange r = ranges[i - 1];
    tr.insert_text(repl, r.from, r.to);
  }
  model::close_history(tr);
  FindHit next_hit;
  ++app->find_walks;
  const i32 after_first = clamp(ranges[0].from + (i32)repl.len(), 0, tr.doc->content_size());
  const u64 n = find_walk(tr.doc.get(), app->find_needle.str(), after_first, true, app->find_text, &next_hit,
                          &app->find_work, app->find_opts);
  tr.set_meta_obj(&kFindKey, finds_make(app->find_needle.str(), n, app->find_opts));
  tr.set_selection(model::text_selection(tr.doc.get(), after_first));
  if (!app->ed.dispatch(tr)) return;
  app->find_hit = FindHit();
  app->find_doc = {};
  if (const model::StateRef after = app->ed.state()) {
    model::Transaction close_after = after->tr();
    model::close_history(close_after);
    app->ed.dispatch(close_after);
  }
  find_bump(app);
  find_hl_bump(app);
}

// Closes the bar. The field drops the query, so a later transaction reads no text for find; the
// bar keeps it for the next Mod-f.
inline void find_close(App* app) {
  if (!app->find_open) return;
  app->find_open = false;
  app->find_hit = FindHit();
  app->find_doc = {};
  const model::StateRef state = app->ed.alive() ? app->ed.state() : model::StateRef();
  const Finds* f = state ? finds_in(*state) : nullptr;
  if (f && f->query.len()) {
    model::Transaction tr = state->tr();
    tr.set_meta_obj(&kFindKey, finds_make(Str(), 0, app->find_opts));
    app->ed.dispatch(tr);
  }
  find_bump(app);
  find_hl_bump(app);
  fmt_bar_bump(app);
}

// Mod-f: opens the bar and focuses its field with its text selected. Opening it with a query from
// before finds that query again from the selection.
inline bool find_command(const model::Command& self, const model::EditorState&, const model::DispatchFn* dispatch,
                         model::ViewLike*) {
  App* app = (App*)self.p;
  if (app->leaving || app->stopped) return false;
  if (!dispatch) return true;
  const bool was_open = app->find_open;
  app->find_open = true;
  if (!was_open) app->find_replace_open = false;
  app->find_focus_replace = false;
  ++app->find_focus;
  if (!was_open && app->find_needle.len()) find_go(app, FindStep::Query);
  ctx_menu_close(app);
  find_bump(app);
  find_hl_bump(app);
  fmt_bar_bump(app);
  return true;
}

// Mod-h: opens the bar in Replace mode and focuses the Replace field when a query is already set,
// otherwise the Find field.
inline bool find_replace_command(const model::Command& self, const model::EditorState&, const model::DispatchFn* dispatch,
                                 model::ViewLike*) {
  App* app = (App*)self.p;
  if (app->leaving || app->stopped || !find_can_replace(app)) return false;
  if (!dispatch) return true;
  const bool was_open = app->find_open;
  app->find_open = true;
  app->find_replace_open = true;
  app->find_focus_replace = app->find_query.len() > 0;
  ++app->find_focus;
  if (!was_open && app->find_needle.len()) find_go(app, FindStep::Query);
  ctx_menu_close(app);
  find_bump(app);
  find_hl_bump(app);
  fmt_bar_bump(app);
  return true;
}

inline model::Command find_cmd(App* app) { return model::Command{.run = find_command, .p = app}; }
inline model::Command find_replace_cmd(App* app) { return model::Command{.run = find_replace_command, .p = app}; }

inline model::PluginRef find_plugin(App* app) {
  app->find_deco = {.runs = find_deco_runs, .changed = find_deco_changed, .data = app};
  const model::NamedCommand commands[] = {
      {"find", find_cmd(app)},
      {"findReplace", find_replace_cmd(app)},
  };
  const model::PluginExtension extensions[] = {{&editor::kEditorDecorationsKey, &app->find_deco}};
  model::PluginSpec spec;
  spec.name = "editor-app-find";
  spec.key = &kFindKey;
  spec.priority = 100;
  spec.state.init = find_field_init;
  spec.state.apply = find_field_apply;
  spec.commands = {commands, IW_COUNT(commands)};
  spec.extensions = {extensions, IW_COUNT(extensions)};
  spec.data = app;
  return model::plugin_create(spec);
}

// ---------------------------------------------------------------------------------------------
// The link editor: the links plugin's state (model/plugins/links.h) holds the range it edits, from
// Ctrl+K (open_link_editor) to close_link_editor. Ctrl+K on a selected "docs" opens it over "docs"
// with an empty field; with the caret in a link, over the whole link with its href in the field.
// The bar (editor_app.h) renders when the editor opens or closes, not for a key in the document.

inline const model::PluginKey kLinkAppKey{"editor-app-link"};

inline bool file_busy(const App* app);
inline void request_open_path(App* app, Str path);
inline void request_create_page(App* app, Str title);

inline bool open_external_url(App* app, Str raw_url) {
  String safe;
  if (!validate_external_url(raw_url, &safe)) {
    app->status.clear();
    app->status.append("Blocked unsafe link URL");
    bump(app);
    return false;
  }
  if (!app->host.open_url) return false;
  return app->host.open_url(safe.str());
}

inline bool copy_plain_text(App* app, ui::Document* doc, Str text) {
  if (app->host.copy_text) return app->host.copy_text(text);
  if (doc && doc->text_input && doc->text_input->host.clipboard_write)
    return doc->text_input->host.clipboard_write(text, pf::Selection::Clipboard);
  return false;
}

inline bool link_target_from_selection(const model::EditorState& state, LinkPreview* out) {
  const model::Selection& sel = state.selection;
  const model::Node* doc = state.doc.get();
  if (!doc) return false;
  if (sel.is_node()) {
    const i32 pos = sel.from();
    if (pos >= 0 && pos < doc->content_size()) {
      const model::Node* n = doc->node_at(pos);
      if (n && n->type->name == Str("page_link")) {
        if (out) {
          out->kind = editor::EditorHoverKind::PageLink;
          out->from = pos;
          out->to = pos + n->node_size();
          out->href.clear();
          out->href.append(n->attr("title").str());
          out->anchor = {};
          out->from_hover = false;
        }
        return true;
      }
    }
    return false;
  }
  if (!sel.is_text()) return false;
  model::LinkRange lr;
  bool ok = false;
  if (sel.empty()) {
    ok = model::link_at_caret(state, &lr);
  } else if (model::link_range_at(state, sel.from(), &lr) && lr.from <= sel.from() && sel.to() <= lr.to) {
    ok = true;
  }
  if (!ok || !lr.mark || lr.from >= lr.to) return false;
  const Str href = lr.mark->attr("href").str();
  if (!href.len()) return false;
  if (out) {
    out->kind = editor::EditorHoverKind::Link;
    out->from = lr.from;
    out->to = lr.to;
    out->href.clear();
    out->href.append(href);
    out->anchor = {};
    out->from_hover = false;
  }
  return true;
}

inline bool link_preview_validate(const model::EditorState& state, const LinkPreview& cand) {
  const model::Node* doc = state.doc.get();
  if (!doc || cand.kind == editor::EditorHoverKind::None || cand.from < 0 || cand.to > doc->content_size() ||
      cand.from >= cand.to)
    return false;
  if (cand.kind == editor::EditorHoverKind::PageLink) {
    const model::Node* n = doc->node_at(cand.from);
    return n && n->type->name == Str("page_link") && n->attr("title").str() == cand.href.str();
  }
  model::LinkRange lr;
  return model::link_range_at(state, cand.from, &lr) && lr.mark && lr.mark->attr("href").str() == cand.href.str();
}

// True when a SuggestMenu popup is actually visible (open match with at least one matching item).
inline bool menu_is_visible(App* app, const model::EditorState& state) {
  const MenuMatch match = open_menu(state);
  if (match.kind == MenuKind::None) return false;
  menu_items(state, match, app->pages.slice(), app->menu_list);
  return app->menu_list.len > 0;
}

// Active link or [[Title]] page-link preview target (hover takes precedence over caret).
inline bool link_preview_target(App* app, LinkPreview* out) {
  if (!app->ed.alive() || app->ask != Then::None || app->drop_open || app->theme_open ||
      app->media_open != MediaKind::None || app->ctx_open)
    return false;
  const model::StateRef state = app->ed.state();
  if (!state) return false;
  if (menu_is_visible(app, *state)) return false;
  const model::LinkState* ls = model::link_state(*state);
  if (ls && ls->editing) return false;

  editor::EditorHover hov;
  if (app->ed.hover(&hov) && hov.kind != editor::EditorHoverKind::None) {
    LinkPreview cand;
    cand.kind = hov.kind;
    cand.from = hov.from;
    cand.to = hov.to;
    cand.href.append(hov.value.str());
    cand.anchor = hov.rect;
    cand.from_hover = true;
    if (link_preview_validate(*state, cand)) {
      if (out) *out = move(cand);
      return true;
    }
  }
  if (app->link_pop_held && !app->ed.composing_at(app->link_pop_hold.from) &&
      link_preview_validate(*state, app->link_pop_hold)) {
    if (out) {
      out->kind = app->link_pop_hold.kind;
      out->from = app->link_pop_hold.from;
      out->to = app->link_pop_hold.to;
      out->href.clear();
      out->href.append(app->link_pop_hold.href.str());
      out->anchor = app->link_pop_hold.anchor;
      out->from_hover = true;
    }
    return true;
  }
  const model::Selection& sel = state->selection;
  if (app->link_pop_dismissed_doc == state->doc.get() && app->link_pop_dismissed_from == sel.from() &&
      app->link_pop_dismissed_to == sel.to())
    return false;
  return link_target_from_selection(*state, out);
}

inline void link_hover_changed(App* app) {
  if (app->stopped || !app->ed.alive()) return;
  editor::EditorHover hov;
  if (app->ed.hover(&hov) && hov.kind != editor::EditorHoverKind::None) {
    link_pop_clear_close_timer(app);
    app->link_pop_held = true;
    app->link_pop_hold.kind = hov.kind;
    app->link_pop_hold.from = hov.from;
    app->link_pop_hold.to = hov.to;
    app->link_pop_hold.href.clear();
    app->link_pop_hold.href.append(hov.value.str());
    app->link_pop_hold.anchor = hov.rect;
    app->link_pop_hold.from_hover = true;
    app->link_pop_copied = false;
    link_pop_clear_copied_timer(app);
    link_pop_bump(app);
  } else if (app->link_pop_held) {
    if (app->ed.composing_at(app->link_pop_hold.from)) {
      link_pop_clear_hold(app);
      link_pop_bump(app);
    } else {
      link_pop_schedule_close(app);
    }
  } else {
    link_pop_bump(app);
  }
}

inline void link_preview_dismiss(App* app) {
  link_pop_clear_hold(app);
  if (app->ed.alive()) app->ed.clear_hover();
  link_pop_clear_hold(app);
  if (const model::StateRef state = app->ed.alive() ? app->ed.state() : model::StateRef()) {
    app->link_pop_dismissed_doc = state->doc.get();
    app->link_pop_dismissed_from = state->selection.from();
    app->link_pop_dismissed_to = state->selection.to();
  }
  link_pop_bump(app);
}

// Commits active IME and maps a document offset through the commit transaction's mapping.
// Returns -1 if the commit overwrote/deleted the target position.
inline i32 link_commit_and_map(App* app, i32 pos) {
  const model::StateRef before = app->ed.state();
  if (!before) return -1;
  app->link_commit_tracking = true;
  app->link_commit_pos = pos;
  app->ed.commit_ime();
  const i32 mapped = app->link_commit_pos;
  app->link_commit_tracking = false;
  app->link_commit_pos = -1;
  return mapped;
}

// Opens LinkBar on the target link after committing active IME and re-validating post-commit bounds.
inline bool link_preview_edit(App* app, i32 from, Str expected_href) {
  if (!app->ed.alive() || app->read_only.len() || app->loading) return false;
  String href_copy;
  href_copy.append(expected_href);
  from = link_commit_and_map(app, from);
  const model::StateRef state = app->ed.state();
  if (!state) return false;
  const i32 doc_size = state->doc->content_size();
  if (from < 0 || from >= doc_size) return false;
  model::LinkRange lr;
  if (!model::link_range_at(*state, from, &lr) || !lr.mark || lr.from >= lr.to || lr.to > doc_size) return false;
  if (href_copy.len() && lr.mark->attr("href").str() != href_copy.str()) return false;
  link_pop_clear_hold(app);
  model::Transaction tr = state->tr();
  tr.set_selection(model::text_selection(tr.doc.get(), lr.from, lr.to));
  app->ed.dispatch(tr);
  app->ed.run(model::open_link_editor());
  link_pop_bump(app);
  return true;
}

// Removes only the target link mark after committing active IME and re-validating post-commit bounds.
inline bool link_preview_unlink(App* app, i32 from, Str expected_href) {
  if (!app->ed.alive() || app->read_only.len() || app->loading) return false;
  String href_copy;
  href_copy.append(expected_href);
  from = link_commit_and_map(app, from);
  const model::StateRef state = app->ed.state();
  if (!state) return false;
  const model::MarkType* link_type = state->schema()->mark_type("link");
  const i32 doc_size = state->doc->content_size();
  if (!link_type || from < 0 || from >= doc_size) return false;
  model::LinkRange lr;
  if (!model::link_range_at(*state, from, &lr) || !lr.mark || lr.from >= lr.to || lr.to > doc_size) return false;
  if (href_copy.len() && lr.mark->attr("href").str() != href_copy.str()) return false;
  model::Transaction tr = state->tr();
  tr.remove_mark(lr.from, lr.to, link_type);
  tr.remove_stored_mark(link_type);
  model::close_history(tr);
  app->ed.dispatch(tr);
  link_pop_clear_hold(app);
  link_pop_bump(app);
  return true;
}

// Offers to create a missing [[Title]] page after committing IME and re-validating node bounds/type.
inline bool link_preview_create_page(App* app, i32 chip_pos, Str expected_title) {
  if (!app->ed.alive() || app->read_only.len() || app->loading || file_busy(app)) return false;
  String title_copy;
  title_copy.append(expected_title);
  chip_pos = link_commit_and_map(app, chip_pos);
  const model::StateRef state = app->ed.state();
  if (!state) return false;
  const i32 doc_size = state->doc->content_size();
  if (chip_pos < 0 || chip_pos >= doc_size) return false;
  const model::Node* n = state->doc->node_at(chip_pos);
  if (!n || n->type->name != Str("page_link")) return false;
  const Str title = n->attr("title").str();
  if (!title.len() || (title_copy.len() && title != title_copy.str())) return false;
  link_pop_clear_hold(app);
  request_create_page(app, title);
  link_pop_bump(app);
  return true;
}

inline bool link_pointer_down(model::ViewLike* view, const editor::EditorPress& press) {
  if (!view || !view->state || press.button != pf::MouseButton::Left) return false;
  const model::Plugin* p = view->state->config->plugin_by_key(&kLinkAppKey);
  App* app = p ? (App*)p->spec.data : nullptr;
  if (!app || app->stopped) return false;
  if (app->link_pop_held) {
    link_pop_clear_hold(app);
    link_pop_bump(app);
  }
  const model::Node* doc = view->state->doc.get();
  if (doc && press.node_pos >= 0 && press.node_pos < doc->content_size()) {
    const model::Node* n = doc->node_at(press.node_pos);
    if (n && n->type->name == Str("page_link")) {
      const Str title = n->attr("title").str();
      String target;
      const PageLinkStatus st = resolve_page_link_target(app->path.str(), title, &target);
      if (st == PageLinkStatus::Exists && press.clicks == 1 && !(press.mods & pf::ModShift)) {
        request_open_path(app, target.str());
        return true;
      }
      app->link_pop_dismissed_doc = nullptr;
      link_pop_bump(app);
      return false;
    }
  }
  constexpr u8 kMod = model::kMacKeys ? pf::ModSuper : pf::ModCtrl;
  if ((press.mods & kMod) != 0 && press.node_pos < 0) {
    i32 lfrom = -1, lto = -1;
    String href;
    if (app->ed.link_at_local(press.pos, press.local, &lfrom, &lto, &href)) {
      open_external_url(app, href.str());
      return true;
    }
  }
  return false;
}

inline bool selection_in_code_only(const model::EditorState& state) {
  const model::Selection& sel = state.selection;
  if (sel.empty()) return true;
  const model::Node* fp = sel.from_pos().parent();
  const model::Node* tp = sel.to_pos().parent();
  if (fp == tp) return fp && fp->type->code;
  bool any_non_code = false;
  state.doc->nodes_between(sel.from(), sel.to(), [&](const model::Node* n, i32, const model::Node*, i32) {
    if (n->is_textblock() && !n->type->code) {
      any_non_code = true;
      return false;
    }
    return !any_non_code;
  });
  return !any_non_code;
}

inline bool fmt_bar_should_show(App* app) {
  if (!app || app->stopped || !app->ed.alive()) return false;
  if (app->read_only.len() || app->loading) return false;
  if (app->ask != Then::None || app->drop_open || app->theme_open || app->media_open != MediaKind::None) return false;
  if (app->find_open || app->ctx_open) return false;
  if (app->ed.is_dragging() || app->ed.is_resizing() || app->ed.is_composing()) return false;
  const model::StateRef state = app->ed.state();
  if (!state) return false;
  const model::Selection& sel = state->selection;
  if (sel.empty() || sel.is_node() || sel.is_gap() || model::is_cell_selection(sel)) return false;
  if (selection_in_code_only(*state)) return false;
  const model::LinkState* ls = model::link_state(*state);
  if (ls && ls->editing) return false;
  if (menu_is_visible(app, *state)) return false;
  if (app->fmt_dismissed_doc == state->doc.get() && app->fmt_dismissed_from == sel.from() &&
      app->fmt_dismissed_to == sel.to())
    return false;
  return true;
}

inline Str active_block_kind(const model::EditorState& state) {
  const model::ResolvedPos from = state.selection.from_pos();
  const model::Node* parent = from.parent();
  if (parent) {
    if (parent->type->name == "heading") {
      const i32 lvl = parent->attr("level").int_or(1);
      if (lvl == 1) return "h1";
      if (lvl == 2) return "h2";
      if (lvl == 3) return "h3";
      return "heading";
    }
    if (parent->type->name == "code_block") return "code_block";
  }
  for (i32 d = from.depth; d >= 1; --d) {
    const Str nm = from.node(d)->type->name;
    if (nm == "task_list" || nm == "bullet_list" || nm == "ordered_list" || nm == "callout" || nm == "blockquote")
      return nm;
  }
  return "paragraph";
}

inline Str active_block_label(const model::EditorState& state) {
  const Str k = active_block_kind(state);
  if (k == "h1") return "H1";
  if (k == "h2") return "H2";
  if (k == "h3") return "H3";
  if (k == "heading") return "Heading";
  if (k == "bullet_list") return "Bulleted";
  if (k == "ordered_list") return "Numbered";
  if (k == "task_list") return "Task list";
  if (k == "blockquote") return "Quote";
  if (k == "callout") return "Callout";
  if (k == "code_block") return "Code";
  return "Text";
}

inline bool run_turn_into(App* app, Str kind) {
  if (!app || !app->ed.alive() || app->read_only.len() || app->loading) return false;
  app->ed.commit_ime();
  const model::StateRef initial = app->ed.state();
  if (!initial) return false;
  const Str cur0 = active_block_kind(*initial);
  if (cur0 == kind) return true;

  auto is_list_kind = [](Str k) { return k == "bullet_list" || k == "ordered_list" || k == "task_list"; };
  auto is_container_kind = [&](Str k) { return is_list_kind(k) || k == "blockquote" || k == "callout"; };

  // Unwrap enclosing containers when leaving them (unless switching directly between list kinds,
  // where toggle_*_list converts the list in place).
  bool changed = false;
  if (!(is_list_kind(cur0) && is_list_kind(kind))) {
    for (int guard = 0; guard < 4; ++guard) {
      const model::StateRef st = app->ed.state();
      if (!st) break;
      const Str cur = active_block_kind(*st);
      if (!is_container_kind(cur)) break;
      if (cur == kind) return true;
      bool lifted = false;
      if (cur == "bullet_list") {
        if (const model::Command* c = st->config->command("toggleBulletList")) lifted = app->ed.run(*c);
      } else if (cur == "ordered_list") {
        if (const model::Command* c = st->config->command("toggleOrderedList")) lifted = app->ed.run(*c);
      } else if (cur == "task_list") {
        if (const model::Command* c = st->config->command("toggleTaskList")) lifted = app->ed.run(*c);
      } else if (cur == "blockquote") {
        if (const model::Command* c = st->config->command("toggleBlockquote")) lifted = app->ed.run(*c);
      } else if (cur == "callout") {
        if (const model::Command* c = st->config->command("unsetCallout")) lifted = app->ed.run(*c);
      }
      if (!lifted) break;
      changed = true;
    }
  }

  const model::StateRef state = app->ed.state();
  if (!state) return changed;
  if (kind == "paragraph") {
    const model::Node* parent = state->selection.from_pos().parent();
    if (parent && parent->type->name == "paragraph") return changed;
    return app->ed.run(model::set_paragraph()) || changed;
  }
  if (kind == "h1") return app->ed.run(model::set_heading(1)) || changed;
  if (kind == "h2") return app->ed.run(model::set_heading(2)) || changed;
  if (kind == "h3") return app->ed.run(model::set_heading(3)) || changed;
  if (is_list_kind(kind)) {
    const model::Node* parent = state->selection.from_pos().parent();
    if (parent && parent->type->name != "paragraph") {
      if (app->ed.run(model::set_paragraph())) changed = true;
    }
    const model::StateRef st2 = app->ed.state();
    if (!st2) return changed;
    const Str cmd_name = kind == "bullet_list"   ? Str("toggleBulletList")
                         : kind == "ordered_list" ? Str("toggleOrderedList")
                                                  : Str("toggleTaskList");
    if (const model::Command* c = st2->config->command(cmd_name)) return app->ed.run(*c) || changed;
    return changed;
  }
  if (kind == "blockquote") {
    if (const model::Command* c = state->config->command("toggleBlockquote")) return app->ed.run(*c) || changed;
    return changed;
  }
  if (kind == "callout") {
    if (const model::Command* c = state->config->command("setCallout")) return app->ed.run(*c) || changed;
    return changed;
  }
  if (kind == "code_block") {
    if (const model::Command* c = state->config->command("setCodeBlock")) return app->ed.run(*c) || changed;
    return changed;
  }
  return changed;
}

inline bool duplicate_current_block(App* app) {
  if (!app || !app->ed.alive() || app->read_only.len() || app->loading) return false;
  app->ed.commit_ime();
  const model::StateRef state = app->ed.state();
  if (!state || !state->doc || state->doc->child_count() == 0) return false;
  const model::Selection& sel = state->selection;
  i32 end = -1;
  const model::Node* block = nullptr;
  if (sel.is_node() && sel.from() >= 0 && sel.from() < state->doc->content_size()) {
    const model::ResolvedPos rp = sel.from_pos();
    if (rp.depth == 0) {
      block = state->doc->node_at(sel.from());
      end = sel.to();
    } else {
      block = rp.node(1);
      end = rp.after(1);
    }
  } else {
    const model::ResolvedPos rp = sel.from_pos();
    if (rp.depth >= 1) {
      block = rp.node(1);
      end = rp.after(1);
    }
  }
  if (!block || end < 0 || end > state->doc->content_size()) return false;
  model::Transaction tr = state->tr();
  if (!tr.insert(end, block)) return false;
  const i32 target = min(end + 1, tr.doc->content_size());
  tr.set_selection(model::selection_near(model::resolve(tr.doc.get(), target), 1));
  model::close_history(tr);
  return app->ed.dispatch(tr);
}

inline bool delete_current_block(App* app) {
  if (!app || !app->ed.alive() || app->read_only.len() || app->loading) return false;
  app->ed.commit_ime();
  const model::StateRef state = app->ed.state();
  if (!state || !state->doc || state->doc->child_count() == 0) return false;
  const model::Selection& sel = state->selection;
  i32 pos = -1, end = -1;
  if (sel.is_node() && sel.from() >= 0 && sel.from() < state->doc->content_size()) {
    const model::ResolvedPos rp = sel.from_pos();
    if (rp.depth == 0) {
      pos = sel.from();
      end = sel.to();
    } else {
      pos = rp.before(1);
      end = rp.after(1);
    }
  } else {
    const model::ResolvedPos rp = sel.from_pos();
    if (rp.depth >= 1) {
      pos = rp.before(1);
      end = rp.after(1);
    }
  }
  if (pos < 0 || end <= pos || end > state->doc->content_size()) return false;
  model::Transaction tr = state->tr();
  if (state->doc->child_count() == 1) {
    const model::NodeType* para = state->schema()->node_type("paragraph");
    if (!para) return false;
    model::NodeRef empty = para->create();
    if (!empty || !tr.replace_with(0, state->doc->content_size(), empty.get())) return false;
    tr.set_selection(model::selection_near(model::resolve(tr.doc.get(), 1), 1));
  } else {
    if (!tr.delete_(pos, end)) return false;
    const i32 target = min(pos, tr.doc->content_size());
    tr.set_selection(model::selection_near(model::resolve(tr.doc.get(), target), 1));
  }
  model::close_history(tr);
  return app->ed.dispatch(tr);
}

inline void overlays_on_doc_change(App* app, bool replaced) {
  if (!app || app->stopped) return;
  const bool had_ctx = app->ctx_open || app->ctx_turn_open;
  const bool had_fmt_turn = app->fmt_turn_open;
  app->ctx_open = false;
  app->ctx_turn_open = false;
  app->fmt_turn_open = false;
  if (replaced) {
    app->fmt_dismissed_doc = nullptr;
    app->fmt_dismissed_from = -1;
    app->fmt_dismissed_to = -1;
    link_pop_clear_hold(app);
    link_pop_clear_copied_timer(app);
    app->link_pop_copied = false;
    app->link_pop_dismissed_doc = nullptr;
    app->link_pop_dismissed_from = -1;
    app->link_pop_dismissed_to = -1;
    const bool had_link_ui = app->link_el.get() != nullptr;
    app->link_refused = false;
    app->link_text.clear();
    const bool had_menu_ui = app->menu_el.get() != nullptr || app->menu_kind != MenuKind::None;
    app->menu_kind = MenuKind::None;
    app->menu_from = 0;
    app->menu_query.clear();
    app->menu_index = 0;
    app->menu_list.clear();
    if (had_ctx || app->ctx_el.get() != nullptr) ctx_bump(app);
    if (had_fmt_turn || app->fmt_bar_el.get() != nullptr) fmt_bar_bump(app);
    if (had_link_ui) link_bump(app);
    if (had_menu_ui) menu_bump(app);
    link_pop_bump(app);
  } else {
    if (had_ctx) ctx_bump(app);
    if (had_fmt_turn || app->fmt_bar_el.get() != nullptr) fmt_bar_bump(app);
    if (had_ctx) link_pop_bump(app);
  }
}

inline void overlays_on_interaction_change(App* app) {
  if (!app || app->stopped || !app->ed.alive()) return;
  if (app->ed.is_dragging() || app->ed.is_resizing() || app->ed.is_composing()) {
    ctx_menu_close(app);
    app->fmt_turn_open = false;
  }
  const model::StateRef state = app->ed.state();
  if (app->fmt_bar_el.get() != nullptr || (state && !state->selection.empty())) fmt_bar_bump(app);
}

inline bool link_key_down(const model::Plugin* plugin, model::ViewLike& view, const model::KeyEvent& event) {
  if (event.mods || event.composing || event.key != pf::Key::Escape || !view.state) return false;
  App* app = (App*)plugin->spec.data;
  if (!app || app->stopped || app->ed.is_composing()) return false;
  LinkPreview pv;
  if (link_preview_target(app, &pv)) {
    link_preview_dismiss(app);
    return true;
  }
  if (fmt_bar_should_show(app)) {
    app->fmt_turn_open = false;
    app->fmt_dismissed_doc = view.state->doc.get();
    app->fmt_dismissed_from = view.state->selection.from();
    app->fmt_dismissed_to = view.state->selection.to();
    fmt_bar_bump(app);
    return true;
  }
  return false;
}

inline model::RcRef overlay_field_init(const model::Plugin* plugin, const model::StateInit&, const model::EditorState&) {
  return model::RcRef(&((App*)plugin->spec.data)->overlay_field);
}

inline model::RcRef overlay_field_apply(const model::Plugin* plugin, const model::Transaction&, const model::RcObject* value,
                                        const model::EditorState& old, const model::EditorState& next) {
  App* app = (App*)plugin->spec.data;
  const bool doc_changed = old.doc.get() != next.doc.get();
  const bool sel_changed = !old.selection.eq(next.selection);
  if (doc_changed || sel_changed) {
    if (app->fmt_dismissed_doc &&
        (app->fmt_dismissed_doc != next.doc.get() || app->fmt_dismissed_from != next.selection.from() ||
         app->fmt_dismissed_to != next.selection.to())) {
      app->fmt_dismissed_doc = nullptr;
      app->fmt_dismissed_from = -1;
      app->fmt_dismissed_to = -1;
    }
    const bool had_turn = app->fmt_turn_open;
    app->fmt_turn_open = false;
    if (app->ctx_open) ctx_menu_close(app);
    if (had_turn || app->fmt_bar_el.get() != nullptr || !old.selection.empty() || !next.selection.empty())
      fmt_bar_bump(app);
    const model::LinkState* ls = model::link_state(next);
    if (doc_changed && ls && ls->editing) link_bump(app);
  }
  return model::RcRef(value);
}

inline bool overlay_key_down(const model::Plugin* plugin, model::ViewLike& view, const model::KeyEvent& event) {
  if (event.mods || event.composing || event.key != pf::Key::Escape || !view.state) return false;
  App* app = (App*)plugin->spec.data;
  if (!app || app->stopped || app->ed.is_composing()) return false;
  if (app->ctx_open) {
    ctx_menu_close(app);
    return true;
  }
  if (app->fmt_turn_open) {
    app->fmt_turn_open = false;
    fmt_bar_bump(app);
    return true;
  }
  return false;
}

inline model::PluginRef overlay_plugin(App* app) {
  model::PluginSpec spec;
  spec.name = "editor-app-overlays";
  spec.priority = 50;
  spec.state.init = overlay_field_init;
  spec.state.apply = overlay_field_apply;
  spec.props.handle_key_down = overlay_key_down;
  spec.data = app;
  return model::plugin_create(spec);
}

inline model::RcRef link_field_init(const model::Plugin* plugin, const model::StateInit&, const model::EditorState&) {
  return model::RcRef(&((App*)plugin->spec.data)->link_field);
}

// Runs after the links plugin's field (priority 0), so next holds the new range.
inline model::RcRef link_field_apply(const model::Plugin* plugin, const model::Transaction& tr, const model::RcObject* value,
                                     const model::EditorState& old, const model::EditorState& next) {
  App* app = (App*)plugin->spec.data;
  const model::LinkState* was = model::link_state(old);
  const model::LinkState* now = model::link_state(next);
  if (now != was) {
    const bool open = now && now->editing;
    if (open && tr.get_meta(&model::kLinksKey)) {
      // Opened, or opened again over another range: the field starts from the link's href.
      ++app->link_opens;
      app->link_text.clear();
      app->link_refused = false;
      if (const model::Mark* link = model::active_link(next)) app->link_text.append(link->attr("href").str());
      link_pop_clear_hold(app);
      ctx_menu_close(app);
      link_bump(app);
      link_pop_bump(app);
      fmt_bar_bump(app);
    } else if (!open && was && was->editing) {
      link_bump(app);
      link_pop_bump(app);
      fmt_bar_bump(app);
    }
  }
  const bool doc_changed = old.doc.get() != next.doc.get();
  const bool sel_changed = !old.selection.eq(next.selection);
  if (doc_changed && app->link_commit_tracking && app->link_commit_pos >= 0) {
    const model::MapResult mr = tr.mapping.map_result(app->link_commit_pos, 1);
    app->link_commit_pos = mr.deleted() ? -1 : mr.pos;
  }
  if (doc_changed || sel_changed) {
    const bool was_held = app->link_pop_held;
    if (doc_changed && was_held) {
      bool mapped_ok = false;
      if (app->link_pop_inside) {
        const model::MapResult mfr = tr.mapping.map_result(app->link_pop_hold.from, 1);
        const model::MapResult mtr = tr.mapping.map_result(app->link_pop_hold.to, -1);
        const i32 mf = mfr.pos;
        const i32 mt = mtr.pos;
        const i32 dsz = next.doc->content_size();
        if (!mfr.deleted() && !mtr.deleted() && mf >= 0 && mf < dsz && mt > mf && mt <= dsz) {
          if (app->link_pop_hold.kind == editor::EditorHoverKind::Link) {
            model::LinkRange lr;
            if (model::link_range_at(next, mf, &lr) && lr.mark &&
                lr.mark->attr("href").str() == app->link_pop_hold.href.str()) {
              app->link_pop_hold.from = lr.from;
              app->link_pop_hold.to = lr.to;
              mapped_ok = true;
            }
          } else if (app->link_pop_hold.kind == editor::EditorHoverKind::PageLink) {
            const model::Node* n = next.doc->node_at(mf);
            if (n && n->type->name == Str("page_link") &&
                n->attr("title").str() == app->link_pop_hold.href.str()) {
              app->link_pop_hold.from = mf;
              app->link_pop_hold.to = mf + n->node_size();
              mapped_ok = true;
            }
          }
        }
      }
      if (!mapped_ok) link_pop_clear_hold(app);
    }
    if (app->link_pop_dismissed_doc &&
        (app->link_pop_dismissed_doc != next.doc.get() || app->link_pop_dismissed_from != next.selection.from() ||
         app->link_pop_dismissed_to != next.selection.to())) {
      app->link_pop_dismissed_doc = nullptr;
    }
    LinkPreview prev_t, next_t;
    const bool had = link_target_from_selection(old, &prev_t);
    const bool has = link_target_from_selection(next, &next_t);
    if (had != has || (has && (prev_t.kind != next_t.kind || prev_t.from != next_t.from || prev_t.to != next_t.to ||
                               !(prev_t.href.str() == next_t.href.str()))) ||
        (doc_changed && was_held)) {
      app->link_pop_copied = false;
      link_pop_clear_copied_timer(app);
      link_pop_bump(app);
    }
  }
  return model::RcRef(value);
}

inline model::PluginRef link_plugin(App* app) {
  static const editor::EditorPointer kLinkPointer = {.pointer_down = link_pointer_down};
  static const model::PluginExtension kLinkExtensions[] = {{&editor::kEditorPointerKey, &kLinkPointer}};
  model::PluginSpec spec;
  spec.name = "editor-app-link";
  spec.key = &kLinkAppKey;
  spec.priority = 0;
  spec.state.init = link_field_init;
  spec.state.apply = link_field_apply;
  spec.props.handle_key_down = link_key_down;
  spec.extensions = {kLinkExtensions, IW_COUNT(kLinkExtensions)};
  spec.data = app;
  return model::plugin_create(spec);
}

// The field's text without the spaces around it: " example.com " is "example.com".
inline Str link_trim(Str s) {
  usize a = 0, b = s.len();
  while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
  return sub(s, a, b - a);
}

// Enter in the link field, with its text. "example.com" links the editor's range to
// https://example.com (normalize_href), or at a caret goes in as text linked there, the caret after
// it; an empty text removes the link from the range. One undo step, then the editor closes. False,
// with the editor open, for an href the links plugin refuses: "javascript:alert(1)".
inline bool link_apply(App* app, Str input) {
  const model::StateRef state = app->ed.alive() ? app->ed.state() : model::StateRef();
  const model::LinkState* ls = state ? model::link_state(*state) : nullptr;
  const model::MarkType* type = state ? state->schema()->mark_type("link") : nullptr;
  if (!ls || !ls->editing || !type || app->read_only.len() || app->loading) return false;
  const Str text = link_trim(input);
  const i32 from = ls->from;
  i32 to = ls->to;
  model::Transaction tr = state->tr();
  if (text.len()) {
    String href;
    // The app installs the links plugin without schemes beyond its own (plugins.h).
    if (!model::sanitize_href(model::normalize_href(text).str(), {}, &href)) return false;
    const model::AttrInit init[] = {{"href", model::Value::string(href.str())}};
    const model::AttrsRef attrs = type->compute_attrs({init, 1});
    if (!attrs) return false;
    const model::MarkRef mark = type->create(attrs.get());
    if (from == to) {
      tr.insert_text(text, from);
      to = from + (i32)text.len();
    }
    // The link mark excludes itself, so a new href replaces the old one over the range:
    // [docs](https://example.com) becomes [docs](https://docs.example.org).
    tr.add_mark(from, to, mark.get());
  } else if (from < to) {
    tr.remove_mark(from, to, type);
  }
  if (tr.doc_changed()) app->ed.dispatch(tr);
  app->ed.run(model::close_link_editor());
  return true;
}

// Escape in the link field: the editor closes, the document unchanged.
inline void link_close(App* app) {
  if (app->ed.alive()) app->ed.run(model::close_link_editor());
}

// ---------------------------------------------------------------------------------------------
// The menu plugins: a state field that tells the suggestion menu (editor_app.h) when the open
// suggestion changes, and the menu's keys. Each transaction reads the three suggestions (open_menu),
// so a key typed in a paragraph with no menu open costs three reads and renders nothing.

// Whether the menu shows match: the same kind and, when one is open, the same trigger and query.
inline bool menu_shows(const App* app, const MenuMatch& match) {
  if (match.kind != app->menu_kind) return false;
  return match.kind == MenuKind::None || (match.from == app->menu_from && match.query == app->menu_query.str());
}

// The menu shows match from now on. True when it showed another, which marks the first item again:
// after Down in "/" marks Divider, typing "t" marks Table, the first item of "/t", not Toggle, the
// second.
inline bool menu_show(App* app, const MenuMatch& match) {
  if (menu_shows(app, match)) return false;
  app->menu_kind = match.kind;
  app->menu_from = match.from;
  app->menu_query.clear();
  app->menu_query.append(match.query);
  app->menu_index = 0;
  return true;
}

// The open suggestion of state and its items, which go to app->menu_list.
inline MenuMatch menu_list(App* app, const model::EditorState& state) {
  const MenuMatch match = open_menu(state);
  menu_items(state, match, app->pages.slice(), app->menu_list);
  return match;
}

inline model::RcRef menu_field_init(const model::Plugin* plugin, const model::StateInit&, const model::EditorState&) {
  return model::RcRef(&((App*)plugin->spec.data)->menu_field);
}

// Every state passes here, as with the file plugin: the menu renders again when the open suggestion
// differs from what it shows ("@D" then "@Da"), and reads the installed state.
inline model::RcRef menu_field_apply(const model::Plugin* plugin, const model::Transaction&, const model::RcObject* value,
                                     const model::EditorState& old, const model::EditorState& next) {
  App* app = (App*)plugin->spec.data;
  const MenuMatch now = open_menu(next);
  if (!menu_shows(app, now)) menu_bump(app);
  if (menu_is_visible(app, old) != menu_is_visible(app, next)) link_pop_bump(app);
  return model::RcRef(value);
}

inline model::PluginRef menu_plugin(App* app) {
  model::PluginSpec spec;
  spec.name = "editor-app-menu";
  spec.priority = 0;  // after the suggest plugins (200): the new state's suggestions are known in apply
  spec.state.init = menu_field_init;
  spec.state.apply = menu_field_apply;
  spec.data = app;
  return model::plugin_create(spec);
}

// The keys of a shown menu: Up and Down move the marked item, Enter and Tab choose it, Escape closes
// the menu until the caret leaves the query. A menu with no item is not shown, and the keys do what
// they do in the text: Enter after "/zz" splits the paragraph.
inline bool menu_key_down(const model::Plugin* plugin, model::ViewLike& view, const model::KeyEvent& event) {
  using pf::Key;
  const Key k = event.key;
  if (event.mods || event.composing || !view.editable || !view.state) return false;
  if (k != Key::Up && k != Key::Down && k != Key::Enter && k != Key::KpEnter && k != Key::Tab && k != Key::Escape) return false;
  App* app = (App*)plugin->spec.data;
  const model::StateRef state = view.state;  // a dispatch replaces view.state
  const MenuMatch match = menu_list(app, *state);
  const u32 n = (u32)app->menu_list.len;
  if (!n) return false;
  if (menu_show(app, match)) menu_bump(app);
  model::ViewLike* v = &view;
  const model::DispatchFn dispatch = [v](model::Transaction& tr) { v->dispatch(v, tr); };
  if (k == Key::Escape) return model::run_command(model::dismiss_suggestion(match.plugin), *state, &dispatch, v);
  const u32 at = min(app->menu_index, n - 1);
  if (k == Key::Up || k == Key::Down) {
    app->menu_index = (at + (k == Key::Down ? 1 : n - 1)) % n;
    menu_bump(app);
    return true;
  }
  const MenuItem item = app->menu_list[at];
  return menu_choose_item(*state, &dispatch, match, item, app->pages.slice());
}

// Runs before the plugins' keymaps (100 to 150), so Enter in "/ta" chooses Table rather than
// splitting the paragraph and Tab chooses rather than indenting a list item.
inline model::PluginRef menu_keys_plugin(App* app) {
  model::PluginSpec spec;
  spec.name = "editor-app-menu-keys";
  spec.priority = 300;
  spec.props.handle_key_down = menu_key_down;
  spec.edit_only = true;
  spec.data = app;
  return model::plugin_create(spec);
}

// The Pages menu's titles: the markdown files beside the document, other than the document, listed
// each time the menu opens, so a page saved since is there. With notes.md open in a folder that
// also holds Quick start.md, Roadmap.markdown, readme.txt and a folder Archive.md: "Quick start" and
// "Roadmap". An Untitled document has no folder, so no pages.
inline void pages_stop(App* app) {
  if (!app->pages_listing) return;
  fs::list_close(app->pages_listing);
  app->pages_listing = nullptr;
}

// The title a markdown file's name gives ("Quick start" for Quick start.md), or empty: the name of
// another file, or a title page_title_ok refuses ("a]b.md").
inline Str page_title_of(Str name) {
  usize ext = 0;
  if (name.len() > 3 && same_name(sub(name, name.len() - 3), ".md")) ext = 3;
  else if (name.len() > 9 && same_name(sub(name, name.len() - 9), ".markdown")) ext = 9;
  const Str title = sub(name, 0, name.len() - ext);
  return ext && page_title_ok(title) ? title : Str();
}

inline void pages_found(App* app, fs::Listing* l) {
  app->pages_listing = nullptr;
  app->pages.clear();
  const Str self = app->path.len() ? fs::path_name(app->path.str()) : Str();
  for (const fs::Entry* e : fs::list_sorted(l)) {
    const Str title = e->is_dir() || same_name(e->name(), self) ? Str() : page_title_of(e->name());
    if (title.len()) app->pages.push(String(title));
  }
  fs::list_close(l);
  menu_bump(app);
}

inline void pages_start(App* app) {
  pages_stop(app);
  app->pages.clear();
  if (!app->path.len() || app->stopped) return;
  ++app->menu_work.listings;
  app->pages_listing = fs::list({.path = fs::path_parent(app->path.str()),
                                 .details = false,
                                 .on_done = [app](fs::Listing* l, const fs::ListResult&) { pages_found(app, l); },
                                 .sorted = true,
                                 .order = {.by = fs::SortBy::Name}});
}

inline model::PluginRef clipboard_plugin(App* app);

// A state with an empty document and the editor's plugins: the set's, the file, outline, count, find,
// link and menu plugins, and the file keys.
inline model::StateRef empty_state(App* app) {
  app->plugin_list.clear();
  make_plugins(app->plugins, app->plugin_list);
  const model::KeyBinding keys[] = {
      {"Mod-n", file_cmd(app, FileAct::New)},
      {"Mod-o", file_cmd(app, FileAct::Open)},
      {"Mod-s", file_cmd(app, FileAct::Save)},
      {"Mod-Shift-s", file_cmd(app, FileAct::SaveAs)},
      {"Mod-f", find_cmd(app)},
      {"Mod-h", find_replace_cmd(app)},
  };
  const Slice<const model::KeyBinding> bindings = {keys, IW_COUNT(keys)};
  app->plugin_list.push(file_plugin(app));
  app->plugin_list.push(clipboard_plugin(app));
  if (app->plugins == PluginSet::All) app->plugin_list.push(media_plugin(app));
  app->plugin_list.push(outline_plugin(app));
  app->plugin_list.push(count_plugin(app));
  app->plugin_list.push(find_plugin(app));
  app->plugin_list.push(overlay_plugin(app));
  app->plugin_list.push(link_plugin(app));
  app->plugin_list.push(menu_plugin(app));
  app->plugin_list.push(menu_keys_plugin(app));
  // Not edit-only: a read-only document saves elsewhere and closes too.
  app->plugin_list.push(model::keymap_plugin(bindings, {.name = "editor-app-file-keys", .priority = 1000}));
  app->file_keys = model::Keymap();
  app->file_keys.build(bindings);
  String err;
  // A remounted window keeps the schema, which the documents this app holds were made with.
  model::StateRef state =
      model::state_create({.schema = app->schema.get(), .plugins = app->plugin_list.slice()}, &err);
  if (!state) IW_PANIC("editor plugins: %s", err.c_str());
  app->schema = model::SchemaRef(state->schema());
  mark_saved(app, *state);
  return state;
}

// The editor's first state: the file, when it was read before this first render (install), else an
// empty document.
inline model::StateRef first_state(App* app) {
  if (app->first) return move(app->first);
  return empty_state(app);
}

// A state for doc (null: an empty document) with the editor's plugins (empty_state made them).
inline model::StateRef new_state(App* app, const model::Node* doc) {
  String err;
  model::StateRef state =
      model::state_create({.schema = app->schema.get(), .doc = doc, .plugins = app->plugin_list.slice()}, &err);
  if (!state) IW_PANIC("editor state: %s", err.c_str());
  return state;
}

// ---------------------------------------------------------------------------------------------
// Reading

inline void check(App* app);
inline void save(App* app);
inline void request(App* app, Then then);

inline void stop_watch(App* app) {
  if (!app->watch) return;
  fs::unwatch(app->watch);
  app->watch = nullptr;
}

inline App::~App() {
  stop_watch(this);
  pages_stop(this);
  link_pop_clear_timers(this);
}

// A change of the watched folder that may concern the file: check it.
inline void changes(App* app, Slice<const fs::Change> list) {
  if (app->stopped || !app->path.len()) return;
  const Str name = fs::path_name(app->path.str());
  bool look = false;
  for (const fs::Change& c : list) {
    switch (c.kind) {
      case fs::ChangeKind::Rescan:
      case fs::ChangeKind::Gone:
      case fs::ChangeKind::Moved: look = true; break;
      case fs::ChangeKind::Limited: break;
      case fs::ChangeKind::Renamed:
        if (same_name(c.old_name, name)) look = true;
        [[fallthrough]];
      case fs::ChangeKind::Added:
      case fs::ChangeKind::Removed:
      case fs::ChangeKind::Modified:
        // The file as read or saved (a save's own rename, an access time): nothing to read.
        if (same_name(c.entry.name(), name) &&
            !(c.kind != fs::ChangeKind::Removed && app->on_disk && same_file(c.entry, app->disk)))
          look = true;
        break;
    }
  }
  if (look) check(app);
}

inline void start_watch(App* app) {
  stop_watch(app);
  if (!app->path.len() || app->stopped) return;
  app->watch = fs::watch({.path = fs::path_parent(app->path.str()),
                          .on_change = [app](fs::Watch*, Slice<const fs::Change> list) { changes(app, list); }});
}

// Everything known about the file, forgotten (a new document, another file).
inline void reset_file(App* app) {
  app->on_disk = false;
  app->disk = {};
  app->disk_hash = 0;
  app->front.clear();
  app->source = format::MdSource();
  app->bom = false;
  app->crlf = false;
  app->read_only.clear();
  app->banner = Banner::None;
  app->status.clear();
  app->rewrite_ok = false;
}

// Discards in-flight external-change checks and sibling page listings when switching files.
inline void reset_file_switch(App* app) {
  ++app->check_gen;
  app->checking = false;
  app->recheck = false;
  app->reload_next = false;
  pages_stop(app);
  app->pages.clear();
}

// The document of data: the front matter goes to front, and the markdown after it is read into
// source. "---\ntitle: Notes\n---\n\n# Notes" gives the one heading.
inline format::Decoded decode_file(const model::EditorState& state, Slice<const u8> data, const Scan& scan, String& front,
                                   format::MdSource& source) {
  const Str text = body(data, scan);
  const usize n = front_matter(text);
  front.clear();
  front.append(sub(text, 0, n));
  return format::markdown_decode_source(state.config.get(), sub(text, n), &source);
}

// A new state with the document of data (empty: an empty document), clean, with a fresh history.
// Before EditorApp's first render it waits in app->first, which that render takes.
inline void install(App* app, Slice<const u8> data) {
  const bool mounted = app->ed.alive();
  const model::StateRef current = mounted ? app->ed.state() : app->first ? app->first : empty_state(app);
  if (!current) return;
  const Scan scan = scan_bytes(data);
  app->bom = scan.bom;
  app->crlf = scan.crlf;
  app->front.clear();
  app->source = format::MdSource();
  app->rewrite_ok = false;
  model::NodeRef doc;
  if (data.len) {
    const format::Decoded d = decode_file(*current, data, scan, app->front, app->source);
    doc = d.doc;
    if (!doc) {
      app->read_only.clear();
      app->read_only.appendf("%.*s could not be read: %s", (int)name_of(app).len(), name_of(app).ptr,
                             d.error ? d.error : "not markdown");
    }
  }
  if (scan.invalid >= 0) {
    app->read_only.clear();
    app->read_only.appendf("Not valid UTF-8 at byte %lld: read only", (long long)scan.invalid);
  }
  app->opened.decoded = time_ns();
  const model::StateRef state = new_state(app, doc.get());
  app->opened.state = time_ns();
  app->find_hit = FindHit();
  app->find_doc = {};
  if (!mounted) {
    app->first = state;
    mark_saved(app, *state);
    return;
  }
  app->ed.set_state(state);
  mark_saved(app, *app->ed.state());
  app->outline_pin = kNoHeading;
  outline_bump(app);
  count_bump(app);
  find_bump(app);
  find_hl_bump(app);
  link_pop_clear_hold(app);
  app->link_pop_dismissed_doc = nullptr;
  link_bump(app);
  link_pop_bump(app);
}

inline void loaded(App* app, u64 gen, const fs::FileResult& r) {
  if (gen != app->gen || app->stopped) return;
  app->opened.read_done = time_ns();
  app->opened.bytes = r.data.len;
  app->loading = false;
  reset_file(app);
  if (r.error == fs::Error::None) {
    install(app, r.data);
    app->on_disk = true;
    app->disk = r.entry;
    app->disk_hash = hash_of(r.data);
    remember_recent(app, app->path.str());
  } else {
    install(app, {});
    if (r.error != fs::Error::NotFound) {
      const Str why = fs::error_text(r.error);
      app->read_only.appendf("%.*s could not be read: %.*s", (int)name_of(app).len(), name_of(app).ptr, (int)why.len(), why.ptr);
    }
  }
  start_watch(app);
  bump(app);
  if (app->recheck) {
    app->recheck = false;
    check(app);
  }
}

// Finishes a read for an existing target path (recent file or dropped file): on failure, leaves
// the current document intact and reports the error on the status line.
inline void loaded_existing(App* app, u64 gen, const fs::FileResult& r) {
  if (gen != app->gen || app->stopped) return;
  app->loading = false;
  app->opened.read_done = time_ns();
  app->opened.bytes = r.data.len;
  const String target = move(app->load_target);
  if (r.error == fs::Error::None) {
    stop_watch(app);
    reset_file_switch(app);
    app->path.clear();
    app->path.append(target.str());
    ++app->name_rev;
    reset_file(app);
    install(app, r.data);
    app->on_disk = true;
    app->disk = r.entry;
    app->disk_hash = hash_of(r.data);
    remember_recent(app, app->path.str());
    start_watch(app);
  } else {
    const Str name = target.len() ? fs::path_name(target.str()) : Str("file");
    app->status.clear();
    if (r.error == fs::Error::NotFound) {
      app->status.appendf("Could not open %.*s: file not found", (int)name.len(), name.ptr);
    } else {
      const Str why = fs::error_text(r.error);
      app->status.appendf("Could not open %.*s: %.*s", (int)name.len(), name.ptr, (int)why.len(), why.ptr);
    }
  }
  bump(app);
  if (app->recheck) {
    app->recheck = false;
    check(app);
  }
}

// Reads an existing file into the document without disturbing the current document on failure.
inline void load_existing(App* app, Str path) {
  if (!path.len() || app->stopped) return;
  app->loading = true;
  app->load_target.clear();
  app->load_target.append(path);
  app->opened = {.read = time_ns()};
  const u64 gen = ++app->gen;
  fs::read_file(app->load_target.str(), [app, gen](const fs::FileResult& r) { loaded_existing(app, gen, r); });
  bump(app);
}

// Reads path into the document (the window keeps the old one, read-only, until it arrives).
inline void load(App* app) {
  if (!app->path.len() || app->stopped) return;
  app->loading = true;
  app->opened = {.read = time_ns()};
  const u64 gen = ++app->gen;
  fs::read_file(app->path.str(), [app, gen](const fs::FileResult& r) { loaded(app, gen, r); });
  bump(app);
}

// The app's start, once EditorApp is mounted: reads the file it was given. A read that ends before
// EditorApp's first render (main() waits for it a little) is what that render shows.
inline void start(App* app) {
  if (app->path.len()) load(app);
}

// Stops reading, watching and listing the pages (saves in flight still finish: wait for fs::idle()
// before freeing app).
inline void stop(App* app) {
  app->stopped = true;
  ++app->gen;
  ++app->check_gen;
  stop_watch(app);
  pages_stop(app);
  link_pop_clear_timers(app);
}

inline bool same_children(const model::Node* a, const model::Node* b) {
  if (a->child_count() != b->child_count()) return false;
  for (i32 i = 0; i < a->child_count(); ++i)
    if (a->child(i) != b->child(i)) return false;
  return true;
}

// The drop prompt closes without saving, and nothing runs after the save it was for.
inline void cancel_drop(App* app) {
  if (!app->drop_open) return;
  app->drop_open = false;
  app->drop_path.clear();
  app->drop_doc = {};
  app->after_save = Then::None;
  clear_pending_open(app);
  app->queued = false;
}

// The file as another program wrote it replaces the document: one undo step, the caret near where
// it was. A document that cannot take it that way (read-only, not UTF-8, a schema fix-up of the
// blocks) is installed instead, with a fresh history.
inline void reload(App* app, const fs::FileResult& r) {
  app->reload_next = false;
  cancel_drop(app);
  const model::StateRef state = app->ed.alive() ? app->ed.state() : model::StateRef();
  const Scan scan = scan_bytes(r.data);
  bool done = false;
  if (state && scan.invalid < 0 && !app->read_only.len()) {
    format::MdSource source;
    String front;
    const format::Decoded d = decode_file(*state, r.data, scan, front, source);
    if (d.doc) {
      model::Transaction close_before = state->tr();
      model::close_history(close_before);
      app->ed.dispatch(close_before);
      const model::StateRef now = app->ed.state();
      model::Transaction tr = now->tr();
      tr.replace_with(0, now->doc->content_size(), d.doc->content());
      const i32 head = min(now->selection.head(), tr.doc->content_size());
      tr.set_selection(model::selection_near(model::resolve(tr.doc.get(), head)));
      tr.set_meta(&model::kMetaForce, 1);
      model::close_history(tr);
      if (app->ed.dispatch(tr) && same_children(app->ed.state()->doc.get(), d.doc.get())) {
        model::Transaction close_after = app->ed.state()->tr();
        model::close_history(close_after);
        app->ed.dispatch(close_after);
        app->front = move(front);
        app->source = move(source);
        app->bom = scan.bom;
        app->crlf = scan.crlf;
        app->read_only.clear();
        app->rewrite_ok = false;
        mark_saved(app, *app->ed.state());
        done = true;
      }
    }
  }
  if (!done) {
    reset_file(app);
    install(app, r.data);
  }
  app->on_disk = true;
  app->disk = r.entry;
  app->disk_hash = hash_of(r.data);
  app->banner = Banner::None;
  app->status.clear();
}

inline void checked(App* app, u64 gen, const fs::FileResult& r) {
  if (gen != app->check_gen) {
    if (!app->stopped && app->recheck && !app->checking && !app->loading && !app->saving) {
      app->recheck = false;
      check(app);
    }
    return;
  }
  app->checking = false;
  if (app->stopped) return;
  if (app->loading || app->saving) {
    app->recheck = true;
    return;
  }
  if (r.error == fs::Error::None) {
    const u64 hash = hash_of(r.data);
    if (hash == app->disk_hash && (app->on_disk || app->banner == Banner::Deleted)) {
      // The bytes the document has: our own save, or a program writing them again.
      app->on_disk = true;
      app->disk = r.entry;
      app->banner = Banner::None;
    } else if (app->reload_next || app->read_only.len() || !is_dirty(app)) {
      reload(app, r);
    } else {
      app->banner = Banner::Changed;
      app->changed_entry = r.entry;
      app->changed_hash = hash;
    }
  } else if (app->on_disk && (r.error == fs::Error::NotFound || r.error == fs::Error::Invalid || r.error == fs::Error::Unsupported)) {
    app->on_disk = false;
    app->banner = Banner::Deleted;
  }
  bump(app);
  if (app->recheck) {
    app->recheck = false;
    check(app);
  }
}

// Reads the file again to see what changed (after the read or save in flight, if any).
inline void check(App* app) {
  if (!app->path.len() || app->stopped) return;
  if (app->loading || app->saving || app->checking) {
    app->recheck = true;
    return;
  }
  app->checking = true;
  const u64 gen = ++app->check_gen;
  fs::read_file(app->path.str(), [app, gen](const fs::FileResult& r) { checked(app, gen, r); });
}

// [Reload] on the changed file banner: the file replaces the document.
inline void reload_file(App* app) {
  app->reload_next = true;
  check(app);
}

// [Keep mine]: the next save writes over the changed file.
inline void keep_mine(App* app) {
  app->on_disk = true;
  app->disk = app->changed_entry;
  app->disk_hash = app->changed_hash;
  app->banner = Banner::None;
  bump(app);
}

// ---------------------------------------------------------------------------------------------
// Saving

inline void save_done(App* app, const fs::FileResult& r);

// Whether the save of saved (next: the source it gives) asks first, with the drop prompt's text
// filled in: it drops HTML comments, tags or attributes (drops.h), or it writes the whole file in
// the writer's form and no rewrite prompt's Save allowed that since the file was read.
inline bool drop_prompt(App* app, const model::Configuration* config, const format::MdSourceSave& saved,
                        const format::MdSource& next) {
  const Drops drops = save_drops(config, app->source, saved, next);
  const Str old = app->source.text.str();
  const bool rewrite = !app->rewrite_ok && saved.plain && !blank_text(old) && !(saved.encoded.data.str() == old);
  if (!rewrite && !drops.any()) return false;
  const Str name = name_of(app);
  app->drop_rewrite = rewrite;
  app->drop_title.clear();
  app->drop_text.clear();
  if (rewrite) {
    app->drop_title.appendf("Saving rewrites %.*s in the editor's markdown form", (int)name.len(), name.ptr);
    app->drop_text.append("Every block is written again, not only the edited ones.");
    if (drops.any()) {
      app->drop_text.append(" It is saved ");
      drops_text(app->drop_text, drops);
    }
  } else {
    drops_title(app->drop_title, drops);
    app->drop_text.append(saved.plain ? Str("The file is saved ") : Str("Edited blocks are saved "));
    drops_text(app->drop_text, drops);
  }
  return true;
}

// Saves the document to path (absolute; copied). Each save starts a new undo event, so undoing
// edits made after it comes back to the saved state. A save that drops what the file holds opens
// the drop prompt instead, unless that prompt's Save asked for this document (asked).
inline void start_save(App* app, Str path, const model::Node* asked = nullptr) {
  if (!app->ed.alive() || !app->ed.state()) return;
  {
    model::Transaction tr = app->ed.state()->tr();
    model::close_history(tr);
    app->ed.dispatch(tr);
  }
  const model::StateRef state = app->ed.state();
  const model::Configuration* config = state->config.get();
  // A new file (or one with only front matter) is the writer's, with the line end of the front
  // matter and a final one: "x\n".
  const bool fresh = !app->source.text.len();
  format::MdSource hint;
  if (fresh) hint.text.append(app->crlf ? Str("\r\n") : Str("\n"));
  format::MdSource next;
  const format::MdSourceSave saved =
      format::markdown_encode_source(config, state->doc.get(), fresh ? hint : app->source, &next);
  if (!fresh && state->doc.get() != asked && drop_prompt(app, config, saved, next)) {
    app->drop_path.clear();
    app->drop_path.append(path);
    app->drop_doc = state->doc;
    app->drop_open = true;
    ctx_menu_close(app);
    bump(app);
    return;
  }
  const Str text = saved.encoded.data.str();
  String bytes;
  if (app->bom) bytes.append(Str("\xEF\xBB\xBF"));
  bytes.append(app->front.str());
  app->pending_sep.clear();
  if (text.len() && app->front.len() && !ends_with(app->front.str(), "\n")) {
    app->pending_sep.append(app->crlf ? Str("\r\n") : Str("\n"));
    bytes.append(app->pending_sep.str());
  }
  bytes.append(text);
  app->pending_path.clear();
  app->pending_path.append(path);
  app->pending_source = move(next);
  app->pending_doc = state->doc;
  app->pending_depth = model::undo_depth(*state);
  app->pending_hash = hash_bytes(bytes.str().ptr, bytes.len());
  const bool same = app->on_disk && app->pending_path.str() == app->path.str();
  ++app->saving;
  app->status.clear();
  fs::save_file({.path = app->pending_path.str(),
                 .data = {(const u8*)bytes.str().ptr, bytes.len()},
                 .expect = same ? &app->disk : nullptr,
                 .on_done = [app](const fs::FileResult& r) { save_done(app, r); }});
  bump(app);
}

// Save As: the dialog picks the file. Cancelled, nothing runs after it.
inline void save_as(App* app) {
  if (!app->host.file_dialog) {
    app->after_save = Then::None;
    clear_pending_open(app);
    return;
  }
  app->dialog = true;
  const pf::FileDialogDesc desc = {.kind = pf::FileDialogKind::Save,
                                   .folder = app->path.len() ? fs::path_parent(app->path.str()) : Str(),
                                   .name = app->path.len() ? fs::path_name(app->path.str()) : Str("Untitled.md"),
                                   .filters = {kMarkdownFiles, IW_COUNT(kMarkdownFiles)}};
  app->host.file_dialog(desc, [app](const pf::FileDialogResult& r) {
    app->dialog = false;
    if (app->stopped) return;
    if (r.paths.len) start_save(app, r.paths[0]);
    else {
      app->after_save = Then::None;
      clear_pending_open(app);
    }
    bump(app);
  });
  bump(app);
}

inline void save(App* app) {
  if (!app->path.len() || app->read_only.len()) return save_as(app);
  if (app->saving) {
    app->queued = true;
    return;
  }
  start_save(app, app->path.str());
}

inline void save_done(App* app, const fs::FileResult& r) {
  --app->saving;
  if (app->stopped || !app->ed.alive()) return;
  const Then then = app->after_save;
  app->after_save = Then::None;
  app->status.clear();
  if (r.error == fs::Error::None) {
    if (!(app->pending_path.str() == app->path.str())) {  // Save As: the window follows the file
      reset_file_switch(app);
      app->path.clear();
      app->path.append(app->pending_path.str());
      ++app->name_rev;
      start_watch(app);
    }
    app->on_disk = true;
    app->disk = r.entry;
    app->disk_hash = app->pending_hash;
    app->front.append(app->pending_sep.str());
    app->source = move(app->pending_source);
    app->saved_doc = move(app->pending_doc);
    app->saved_depth = app->pending_depth;
    app->seen_doc = {};
    app->read_only.clear();
    app->banner = Banner::None;
    remember_recent(app, app->path.str());
    if (app->queued) {
      app->queued = false;
      app->after_save = then;
      save(app);
    } else if (then != Then::None) {
      request(app, then);  // asks again when edits came in during the save
    }
  } else {
    app->queued = false;
    clear_pending_open(app);
    if (r.changed) {
      app->status.appendf("Not saved: %.*s changed on disk", (int)name_of(app).len(), name_of(app).ptr);
      app->recheck = true;
    } else {
      const Str why = fs::error_text(r.error);
      app->status.appendf("Save failed: %.*s", (int)why.len(), why.ptr);
    }
  }
  bump(app);
  if (app->recheck && !app->saving) {
    app->recheck = false;
    check(app);
  }
}

// The drop prompt's Save: the document it named is saved. A later save that drops more asks again;
// only a rewrite prompt's Save holds for the rest of the load.
inline void drop_save(App* app) {
  if (!app->drop_open) return;
  const String path = move(app->drop_path);
  const model::NodeRef doc = move(app->drop_doc);
  app->drop_open = false;
  if (app->drop_rewrite) app->rewrite_ok = true;
  start_save(app, path.str(), doc.get());
  bump(app);
}

// Its Cancel (or Escape): nothing is saved, and nothing runs after the save.
inline void drop_cancel(App* app) {
  cancel_drop(app);
  bump(app);
}

// ---------------------------------------------------------------------------------------------
// Leaving the document

inline void open_path(App* app, Str path) {
  stop_watch(app);
  reset_file_switch(app);
  app->path.clear();
  app->path.append(path);
  ++app->name_rev;
  load(app);
}

inline void open_dialog(App* app) {
  if (!app->host.file_dialog) return;
  app->dialog = true;
  const pf::FileDialogDesc desc = {.kind = pf::FileDialogKind::Open,
                                   .folder = app->path.len() ? fs::path_parent(app->path.str()) : Str(),
                                   .filters = {kMarkdownFiles, IW_COUNT(kMarkdownFiles)}};
  app->host.file_dialog(desc, [app](const pf::FileDialogResult& r) {
    app->dialog = false;
    if (app->stopped) return;
    if (r.paths.len) open_path(app, r.paths[0]);
    bump(app);
  });
  bump(app);
}

inline void new_document(App* app) {
  ++app->gen;  // a read in flight is dropped
  app->loading = false;
  stop_watch(app);
  reset_file_switch(app);
  app->path.clear();
  ++app->name_rev;
  reset_file(app);
  install(app, {});
  bump(app);
}

// Creates <title>.md beside the current document (without overwriting existing files) and opens it.
inline void create_page_now(App* app, String title) {
  if (!title.len() || app->stopped || app->read_only.len()) return;
  String target;
  const PageLinkStatus st = resolve_page_link_target(app->path.str(), title.str(), &target);
  if (st == PageLinkStatus::Exists) {
    load_existing(app, target.str());
    return;
  }
  if (st != PageLinkStatus::Missing) {
    app->status.clear();
    app->status.append(st == PageLinkStatus::Unsaved ? Str("Save document first to create linked pages")
                                                     : Str("Invalid page link title"));
    bump(app);
    return;
  }
  String body;
  body.append("# ");
  body.append(title.str());
  body.append("\n");
  ++app->creating_page;
  app->status.clear();
  String* dest = new String(move(target));
  fs::save_file({.path = dest->str(),
                 .data = {(const u8*)body.str().ptr, body.len()},
                 .expect = nullptr,
                 .on_done = [app, dest](const fs::FileResult& r) {
                   const String path = move(*dest);
                   delete dest;
                   --app->creating_page;
                   if (app->stopped) return;
                   if (r.error == fs::Error::None) {
                     load_existing(app, path.str());
                   } else {
                     const Str name = path.len() ? fs::path_name(path.str()) : Str("page");
                     const Str why = fs::error_text(r.error);
                     app->status.clear();
                     app->status.appendf("Could not create %.*s: %.*s", (int)name.len(), name.ptr, (int)why.len(),
                                         why.ptr);
                     bump(app);
                   }
                 }});
  bump(app);
}

inline void proceed(App* app, Then then) {
  switch (then) {
    case Then::None: break;
    case Then::Close:
      app->leaving = true;
      if (app->host.close) app->host.close();
      break;
    case Then::New: new_document(app); break;
    case Then::Open: open_dialog(app); break;
    case Then::OpenPath: {
      const String target = move(app->pending_open_path);
      if (target.len()) load_existing(app, target.str());
      break;
    }
    case Then::CreatePage: {
      String title = move(app->pending_page_title);
      if (title.len()) create_page_now(app, move(title));
      break;
    }
  }
}

// Runs then, asking first when the document has unsaved changes.
inline void request(App* app, Then then) {
  if (!is_dirty(app)) return proceed(app, then);
  app->ask = then;
  ctx_menu_close(app);
  bump(app);
}

inline bool file_busy(const App* app) {
  return app->loading || app->saving || app->creating_page || app->leaving || app->stopped || app->dialog ||
         app->ask != Then::None || app->drop_open || app->theme_open || app->media_open != MediaKind::None;
}

// ---------------------------------------------------------------------------------------------
// Images and attachments: insertion (dialog and drag-and-drop) and attachment open/reveal.

inline bool open_attachment(App* app, Str raw_href) {
  if (!app || app->stopped) return false;
  const Str trimmed = media_trim_ascii(raw_href);
  if (!trimmed.len()) {
    app->status.clear();
    app->status.append("Attachment has no file path");
    bump(app);
    return false;
  }
  if (media_is_remote_http_url(trimmed)) return open_external_url(app, trimmed);
  String resolved;
  if (!media_resolve_path(doc_dir(app), trimmed, &resolved)) {
    app->status.clear();
    if (media_has_scheme_prefix(trimmed) || media_is_unc_or_decoded(trimmed))
      app->status.append("Blocked unsafe attachment target");
    else if (!doc_dir(app).len())
      app->status.append("Save document first to open relative attachments");
    else
      app->status.append("Attachment file not found");
    bump(app);
    return false;
  }
  if (media_is_blocked_executable(resolved.str())) {
    app->status.clear();
    app->status.append("Blocked opening executable attachment; use Reveal to view in folder");
    bump(app);
    return false;
  }
  bool is_dir = false;
  if (!media_stat_file(resolved.str(), nullptr, &is_dir) || is_dir) {
    app->status.clear();
    app->status.append("Attachment file not found");
    bump(app);
    return false;
  }
  if (!app->host.open_file) return false;
  const bool ok = app->host.open_file(resolved.str());
  if (!ok) {
    app->status.clear();
    app->status.append("Could not open attachment");
    bump(app);
  }
  return ok;
}

inline bool reveal_attachment(App* app, Str raw_href) {
  if (!app || app->stopped) return false;
  const Str trimmed = media_trim_ascii(raw_href);
  if (!trimmed.len()) {
    app->status.clear();
    app->status.append("Attachment has no file path");
    bump(app);
    return false;
  }
  if (media_is_remote_http_url(trimmed)) {
    app->status.clear();
    app->status.append("Remote URL cannot be revealed in folder");
    bump(app);
    return false;
  }
  String resolved;
  if (!media_resolve_path(doc_dir(app), trimmed, &resolved)) {
    app->status.clear();
    if (media_has_scheme_prefix(trimmed) || media_is_unc_or_decoded(trimmed))
      app->status.append("Blocked unsafe attachment target");
    else if (!doc_dir(app).len())
      app->status.append("Save document first to reveal relative attachments");
    else
      app->status.append("Attachment file not found");
    bump(app);
    return false;
  }
  if (!media_stat_file(resolved.str(), nullptr, nullptr)) {
    app->status.clear();
    app->status.append("Attachment file not found");
    bump(app);
    return false;
  }
  if (!app->host.reveal_file) return false;
  const bool ok = app->host.reveal_file(resolved.str());
  if (!ok) {
    app->status.clear();
    app->status.append("Could not reveal attachment");
    bump(app);
  }
  return ok;
}

inline model::NodeRef make_image_node(const model::Schema* schema, Str src, Str alt, Str caption) {
  if (!schema) return {};
  const model::NodeType* type = schema->node_type("image");
  if (!type) return {};
  String clean_alt, clean_cap;
  media_sanitize_inline(alt, clean_alt);
  media_sanitize_inline(caption, clean_cap);
  const model::AttrInit init[] = {
      {"src", model::Value::string(src)},
      {"alt", model::Value::string(clean_alt.str())},
      {"title", clean_cap.len() ? model::Value::string(clean_cap.str()) : model::Value()},
      {"align", model::Value::string("center")},
  };
  const char* err = nullptr;
  model::AttrsRef attrs = type->compute_attrs({init, IW_COUNT(init)}, &err);
  if (err || !attrs) return {};
  return type->create(attrs.get());
}

inline model::NodeRef make_attachment_node(const model::Schema* schema, Str href, Str name, i64 size, Str mime) {
  if (!schema) return {};
  const model::NodeType* type = schema->node_type("attachment");
  if (!type) return {};
  String clean_name;
  media_sanitize_inline(name, clean_name);
  if (!clean_name.len()) {
    const Str fallback = fs::path_name(href);
    media_sanitize_inline(fallback.len() ? fallback : href, clean_name);
  }
  const model::AttrInit init[] = {
      {"href", model::Value::string(href)},
      {"name", model::Value::string(clean_name.str())},
      {"size", size >= 0 ? model::Value(size) : model::Value()},
      {"mime", model::Value::string(mime)},
  };
  const char* err = nullptr;
  model::AttrsRef attrs = type->compute_attrs({init, IW_COUNT(init)}, &err);
  if (err || !attrs) return {};
  return type->create(attrs.get());
}

inline bool can_insert_media(const model::EditorState& state, MediaKind kind) {
  if (kind == MediaKind::None) return false;
  if (state.selection.from_pos().parent()->type->code) return false;
  const Str type_name = kind == MediaKind::Image ? Str("image") : Str("attachment");
  const model::NodeType* type = state.schema()->node_type(type_name);
  if (!type) return false;
  model::NodeRef probe =
      kind == MediaKind::Image ? make_image_node(state.schema(), "x", "", "")
                               : make_attachment_node(state.schema(), "x", "x", -1, "");
  if (!probe) return false;
  const model::Node* raw[] = {probe.get()};
  const model::DocSlice slice{model::Fragment::from_array({raw, 1}), 0, 0};
  model::Transaction tr = state.tr();
  tr.replace_selection(slice);
  return tr.doc_changed();
}

inline bool insert_media_nodes(App* app, Slice<const model::NodeRef> nodes) {
  if (!app || !app->ed.alive() || app->read_only.len() || app->loading || !nodes.len) return false;
  const model::StateRef state = app->ed.state();
  if (!state || state->selection.from_pos().parent()->type->code) return false;
  Array<const model::Node*> raw;
  raw.reserve(nodes.len);
  for (const model::NodeRef& n : nodes)
    if (n) raw.push(n.get());
  if (!raw.len) return false;
  const model::DocSlice slice{model::Fragment::from_array(raw.slice()), 0, 0};
  model::Transaction tr = state->tr();
  tr.replace_selection(slice);
  if (!tr.doc_changed()) return false;
  const model::Selection sel = tr.selection();
  if (sel.is_node() && sel.node() &&
      (sel.node()->type->name == "image" || sel.node()->type->name == "attachment")) {
    const i32 to = sel.to();
    const model::ResolvedPos after = model::resolve(tr.doc.get(), to);
    const model::NodeType* def = model::default_block_at(after.parent()->content_match_at(after.index()));
    if (def && def->is_textblock && after.index() == after.parent()->child_count()) {
      model::NodeRef block = def->create();
      if (block) {
        tr.insert(to, block.get());
        tr.set_selection(model::text_selection(tr.doc.get(), to + 1));
      }
    }
  }
  tr.scroll_into_view();
  model::close_history(tr);
  app->ed.dispatch(tr);
  return true;
}

inline void media_open_dialog(App* app, MediaKind kind) {
  if (!app || kind == MediaKind::None || app->read_only.len() || file_busy(app) || app->exporting) return;
  if (app->ed.view() && app->ed.view()->composing) return;
  app->media_open = kind;
  ++app->media_opens;
  ++app->media_field_rev;
  app->media_src.clear();
  app->media_alt.clear();
  app->media_caption.clear();
  app->media_mime.clear();
  app->media_size = -1;
  app->media_error.clear();
  ctx_menu_close(app);
  fmt_bar_bump(app);
  media_bump(app);
  bump(app);
}

inline void media_close(App* app) {
  if (!app || app->media_open == MediaKind::None || app->dialog) return;
  app->media_open = MediaKind::None;
  app->media_error.clear();
  fmt_bar_bump(app);
  media_bump(app);
  bump(app);
}

inline void media_browse(App* app) {
  if (!app || app->media_open == MediaKind::None || !app->host.file_dialog || app->dialog || app->stopped) return;
  const MediaKind kind = app->media_open;
  app->dialog = true;
  const pf::FileDialogDesc desc = {
      .kind = pf::FileDialogKind::Open,
      .folder = doc_dir(app),
      .filters = kind == MediaKind::Image ? Slice<const pf::FileFilter>{kImageFiles, IW_COUNT(kImageFiles)}
                                          : Slice<const pf::FileFilter>{kAllFiles, IW_COUNT(kAllFiles)},
  };
  app->host.file_dialog(desc, [app, kind](const pf::FileDialogResult& r) {
    app->dialog = false;
    if (app->stopped || app->media_open != kind) {
      bump(app);
      return;
    }
    if (r.paths.len) {
      const Str picked = r.paths[0];
      String stored;
      if (media_make_stored_path(doc_dir(app), picked, &stored)) {
        app->media_src = move(stored);
      } else {
        app->media_src.clear();
        app->media_src.append(picked);
      }
      if (kind == MediaKind::Image) {
        if (!app->media_alt.len()) {
          String stem;
          media_sanitize_inline(media_file_stem(fs::path_name(picked)), stem);
          app->media_alt = move(stem);
        }
      } else {
        if (!app->media_alt.len()) {
          String nm;
          media_sanitize_inline(fs::path_name(picked), nm);
          app->media_alt = move(nm);
        }
        i64 sz = -1;
        bool is_dir = false;
        app->media_size = (media_stat_file(picked, &sz, &is_dir) && !is_dir) ? sz : -1;
        app->media_mime.clear();
        app->media_mime.append(media_mime_for_path(picked));
      }
      app->media_error.clear();
      ++app->media_field_rev;
      media_bump(app);
    }
    bump(app);
  });
  bump(app);
}

inline bool media_submit(App* app) {
  if (!app || app->media_open == MediaKind::None || app->dialog || !app->ed.alive() || app->read_only.len() ||
      app->loading)
    return false;
  const model::StateRef state = app->ed.state();
  if (!state) return false;
  String clean_src, err;
  if (!media_validate_insert_src(app->media_src.str(), &clean_src, &err)) {
    app->media_error = move(err);
    media_bump(app);
    return false;
  }
  String stored;
  if (!media_is_remote_http_url(clean_src.str()) && media_make_stored_path(doc_dir(app), clean_src.str(), &stored)) {
    clean_src = move(stored);
  }
  model::NodeRef node;
  if (app->media_open == MediaKind::Image) {
    node = make_image_node(state->schema(), clean_src.str(), app->media_alt.str(), app->media_caption.str());
  } else {
    i64 size = app->media_size;
    String mime;
    if (app->media_mime.len()) {
      mime.append(app->media_mime.str());
    } else {
      mime.append(media_mime_for_path(clean_src.str()));
    }
    if (size < 0 && !media_is_remote_http_url(clean_src.str())) {
      String resolved;
      if (media_resolve_path(doc_dir(app), clean_src.str(), &resolved)) {
        i64 sz = -1;
        bool is_dir = false;
        if (media_stat_file(resolved.str(), &sz, &is_dir) && !is_dir) size = sz;
      }
    }
    node = make_attachment_node(state->schema(), clean_src.str(), app->media_alt.str(), size, mime.str());
  }
  if (!node) {
    app->media_error.clear();
    app->media_error.append("Cannot insert at the current position");
    media_bump(app);
    return false;
  }
  const model::NodeRef arr[] = {move(node)};
  if (!insert_media_nodes(app, {arr, 1})) {
    app->media_error.clear();
    app->media_error.append("Cannot insert at the current position");
    media_bump(app);
    return false;
  }
  media_close(app);
  return true;
}

inline bool media_command(const model::Command& self, const model::EditorState& state, const model::DispatchFn* dispatch,
                          model::ViewLike* view) {
  App* app = (App*)self.p;
  const MediaKind kind = (MediaKind)self.a;
  if (!app || app->read_only.len() || file_busy(app) || app->exporting) return false;
  if ((view && view->composing) || (app->ed.view() && app->ed.view()->composing)) return false;
  if (!can_insert_media(state, kind)) return false;
  if (!dispatch) return true;
  // Emit a 0-step transaction so suggest_menu's run_in_place commits the deleted "/image" trigger.
  model::Transaction tr = state.tr();
  (*dispatch)(tr);
  media_open_dialog(app, kind);
  return true;
}

// Opens an existing path (from Recent Files, drag-and-drop, or [[Title]] page links), asking first when dirty.
inline void request_open_path(App* app, Str path) {
  if (!path.len() || file_busy(app)) return;
  app->pending_open_path.clear();
  app->pending_open_path.append(path);
  request(app, Then::OpenPath);
}

// Creates and opens a missing [[Title]] page beside the current document, asking first when dirty.
inline void request_create_page(App* app, Str title) {
  if (!title.len() || app->read_only.len() || file_busy(app)) return;
  String target;
  const PageLinkStatus st = resolve_page_link_target(app->path.str(), title, &target);
  if (st == PageLinkStatus::Exists) {
    request_open_path(app, target.str());
    return;
  }
  if (st != PageLinkStatus::Missing) {
    app->status.clear();
    app->status.append(st == PageLinkStatus::Unsaved ? Str("Save document first to create linked pages")
                                                     : Str("Invalid page link title"));
    bump(app);
    return;
  }
  app->pending_page_title.clear();
  app->pending_page_title.append(title);
  request(app, Then::CreatePage);
}

inline void open_recent(App* app, usize index) {
  if (index >= app->settings.recent.len) return;
  const String target = app->settings.recent[index].clone();
  request_open_path(app, target.str());
}

// Opens the first supported Markdown/text file from a drop payload, or inserts dropped images and
// attachments into the active document in a single undoable transaction.
inline bool handle_file_drop(App* app, Slice<const Str> files) {
  if (file_busy(app) || app->exporting || !files.len) return false;
  for (const Str& path : files) {
    if (is_supported_drop_file(path)) {
      request_open_path(app, path);
      return true;
    }
  }
  if (!app->ed.alive()) return false;
  if (app->ed.view() && app->ed.view()->composing) return false;
  if (app->read_only.len()) {
    app->status.clear();
    app->status.append("Cannot insert files: document is read-only");
    bump(app);
    return false;
  }
  const model::StateRef state = app->ed.state();
  const model::Schema* schema = state ? state->schema() : nullptr;
  if (schema && !state->selection.from_pos().parent()->type->code &&
      (schema->node_type("image") || schema->node_type("attachment"))) {
    Array<model::NodeRef> nodes;
    for (const Str& path : files) {
      i64 sz = -1;
      bool is_dir = false;
      if (!media_stat_file(path, &sz, &is_dir) || is_dir) continue;
      String stored;
      if (!media_make_stored_path(doc_dir(app), path, &stored)) continue;
      const Str name = fs::path_name(path);
      if (media_is_image_file(path) && schema->node_type("image")) {
        model::NodeRef n = make_image_node(schema, stored.str(), media_file_stem(name), "");
        if (n) nodes.push(move(n));
      } else if (schema->node_type("attachment")) {
        model::NodeRef n = make_attachment_node(schema, stored.str(), name, sz, media_mime_for_path(path));
        if (n) nodes.push(move(n));
      }
    }
    if (nodes.len && insert_media_nodes(app, nodes.slice())) {
      app->status.clear();
      bump(app);
      return true;
    }
  }
  const Str name = fs::path_name(files[0]);
  app->status.clear();
  if (name.len()) app->status.appendf("Could not open %.*s: unsupported file type", (int)name.len(), name.ptr);
  else app->status.append("Could not open file: unsupported file type");
  bump(app);
  return false;
}

// Routes native window file drag-and-drop events. Returns false for non-file drags so text or
// internal drags continue through the UI runtime untouched.
inline bool handle_drop_event(App* app, const pf::Event& e, pf::DropEffect* out_effect = nullptr) {
  if (e.kind == pf::EventKind::DragEnter || e.kind == pf::EventKind::DragOver) {
    if ((e.formats & pf::FormatFiles) == 0) return false;
    app->file_drag = true;
    const bool ok = !file_busy(app) && !app->exporting;
    if (out_effect) *out_effect = ok ? pf::DropCopy : pf::DropNone;
    return true;
  }
  if (e.kind == pf::EventKind::DragLeave) {
    if (!app->file_drag) return false;
    app->file_drag = false;
    if (out_effect) *out_effect = pf::DropNone;
    return true;
  }
  if (e.kind == pf::EventKind::Drop) {
    const bool has_files = (e.formats & pf::FormatFiles) != 0;
    const bool was_file_drag = app->file_drag;
    app->file_drag = false;
    if (!has_files) {
      if (!was_file_drag) return false;
      if (out_effect) *out_effect = pf::DropNone;
      return true;
    }
    const bool ok = e.data && handle_file_drop(app, e.data->files);
    if (out_effect) *out_effect = ok ? pf::DropCopy : pf::DropNone;
    return true;
  }
  return false;
}

// Exports the current document as a standalone HTML5 file without changing path or dirty state.
inline void export_html_to(App* app, Str dest_path) {
  if (!dest_path.len() || app->stopped || !app->ed.alive()) return;
  const model::StateRef state = app->ed.state();
  if (!state) return;
  String title;
  export_title_from_path(app->path.str(), title);
  String html;
  export_document_html(state->doc.get(), title.str(), html);
  app->export_name.clear();
  app->export_name.append(fs::path_name(dest_path));
  ++app->exporting;
  app->status.clear();
  fs::save_file({.path = dest_path,
                 .data = {(const u8*)html.str().ptr, html.len()},
                 .expect = nullptr,
                 .on_done =
                     [app](const fs::FileResult& r) {
                       --app->exporting;
                       if (app->stopped) return;
                       app->status.clear();
                       if (r.error == fs::Error::None) {
                         const Str name = app->export_name.len() ? app->export_name.str() : Str("HTML");
                         app->status.appendf("Exported %.*s", (int)name.len(), name.ptr);
                       } else {
                         const Str why = fs::error_text(r.error);
                         app->status.appendf("Export failed: %.*s", (int)why.len(), why.ptr);
                       }
                       bump(app);
                     }});
  bump(app);
}

inline void export_html_dialog(App* app) {
  if (!app->host.file_dialog || file_busy(app) || app->exporting) return;
  String default_name;
  export_default_filename(app->path.str(), default_name);
  app->dialog = true;
  const pf::FileDialogDesc desc = {.kind = pf::FileDialogKind::Save,
                                   .folder = app->path.len() ? fs::path_parent(app->path.str()) : Str(),
                                   .name = default_name.str(),
                                   .filters = {kHtmlFiles, IW_COUNT(kHtmlFiles)}};
  app->host.file_dialog(desc, [app](const pf::FileDialogResult& r) {
    app->dialog = false;
    if (app->stopped) return;
    if (r.paths.len) export_html_to(app, r.paths[0]);
    bump(app);
  });
  bump(app);
}

// The window's close button (or the system closing it): true when it may close now. A save in
// flight finishes first (its temporary is renamed or removed), then the app asks or closes.
inline bool request_close(App* app) {
  if (app->leaving || app->stopped) return true;
  if (app->dialog || app->ask != Then::None || app->drop_open || app->exporting || app->creating_page) return false;
  if (app->theme_open) {
    theme_close(app, false);
    return false;
  }
  if (app->media_open != MediaKind::None) {
    media_close(app);
    return false;
  }
  if (app->saving) {
    app->after_save = Then::Close;
    return false;
  }
  if (!is_dirty(app)) return true;
  app->ask = Then::Close;
  ctx_menu_close(app);
  bump(app);
  return false;
}

// The unsaved changes dialog's buttons.
inline void ask_save(App* app) {
  app->after_save = app->ask;
  app->ask = Then::None;
  save(app);
  bump(app);
}

inline void ask_discard(App* app) {
  const Then then = app->ask;
  app->ask = Then::None;
  proceed(app, then);
  bump(app);
}

inline void ask_cancel(App* app) {
  if (app->ask == Then::None) return;
  app->ask = Then::None;
  clear_pending_open(app);
  bump(app);
}

inline bool file_command(const model::Command& self, const model::EditorState&, const model::DispatchFn* dispatch,
                         model::ViewLike*) {
  App* app = (App*)self.p;
  const FileAct act = (FileAct)self.a;
  if (app->loading || app->leaving || app->stopped || app->dialog || app->ask != Then::None || app->drop_open ||
      app->theme_open || app->media_open != MediaKind::None || app->creating_page)
    return false;
  if (app->saving && act != FileAct::Save) return false;
  if (!dispatch) return true;
  switch (act) {
    case FileAct::New: request(app, Then::New); break;
    case FileAct::Open: request(app, Then::Open); break;
    case FileAct::Save: save(app); break;
    case FileAct::SaveAs: save_as(app); break;
  }
  return true;
}

}  // namespace editor_app

#include "clipboard.h"

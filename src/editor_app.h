#pragma once
// The editor app (apps/editor): one document in a window, edited through the model's plugins
// (plugins.h). This is the root component: the app (editor.cpp) mounts it in a window, the tests
// mount it headlessly on a Screen.
//
//   +----------------------------------------------------------------------+
//   | File  Edit  Format  Insert         notes.md (*)              _ [] X  |
//   |  [ notes.md changed on disk                  Reload   Keep mine ]   |
//   |                                                   = ON THIS PAGE     |
//   |  the document: its text across the window, 40     | Notes            |
//   |  px in from each side, beside the outline when     |   Plans          |
//   |  the document has a heading                        |   Dates          |
//   | Saved                     1,204 words  Front matter  CRLF  UTF-8 BOM |
//   +----------------------------------------------------------------------+
//
// The menus list what the installed plugins provide: without tables_plugin there is no Insert >
// Table, and a menu left without entries is not shown. An entry whose command does not apply at
// the selection is disabled (the command's dry run, when the menu opens) and shows the keys of the
// keymap that runs it. Picking an entry runs its command and gives the focus back to the document;
// so does Escape on the bar (F10 or Alt enters it). A read-only document disables every entry that
// edits it.
//
// The outline ("On this page", top right): the document's headings, nested by level, the one at
// the view's top in the accent color with a 2 px bar. A click scrolls its heading to the top and
// puts the caret at its start. Below 900 px a list button there opens it as a popover.
//
// The suggestion menus (suggest_menu.h), anchored to the trigger cursor: "@Da" lists people, "[[Qu"
// the markdown files beside the document, "/ta" at a textblock's start the blocks a plugin can put
// there. Up and Down move the marked item, Enter, Tab or a click chooses it, Escape hides the menu;
// the focus stays in the document.
//
// Find (Ctrl+F; find.h): a bar at the top right over the text. Typing "the" selects the first match
// at or after the caret and shows "1 of 12"; Enter and Shift-Enter step through the matches, going
// round at the ends, and Escape closes the bar. Ctrl+F again selects the field's text.
//
// The link editor (Ctrl+K, Insert > Link...; document.h): a field docked above the status line, as
// the menus are. Ctrl+K on a selected "docs", then "example.com" and Enter link "docs" to
// https://example.com. With the caret in a link the field holds its href, and Enter links the whole
// link to what it holds then; at a caret elsewhere the text typed goes in linked. Escape closes it.
//
// The file (document.h): a dot after the name marks unsaved changes; a banner shows the file
// changed or deleted on disk, or why the document is read-only; the status line shows the save
// ("Saving", "Saved", "Unsaved", "Save failed: access denied"), the word count ("1,204 words";
// counts.h), then whether the file has front matter, its line ends and its byte order mark.
// Closing, a new document or another file with unsaved changes asks first: Save, Don't Save,
// Cancel. A save that would drop HTML comments or tags from the file asks first too ("Saving
// removes 1 HTML comment": Save, Cancel; drops.h).
//
// Colors come from the theme's tokens only (bg-background, text-foreground), so the theme and the
// dark mode restyle the whole window.
#include "ui/components/alert.h"
#include "ui/components/button.h"
#include "ui/components/dialog.h"
#include "ui/components/input.h"
#include "ui/components/menubar.h"
#include "ui/components/popover.h"
#include "ui/components/titlebar.h"
#include "ui/components/tooltip.h"
#include "ui/layout.h"
#include "ui/text_input.h"
#include "document.h"
#include "theme_dialog.h"

namespace editor_app {

using namespace iw::ui;
using namespace iw::ui::components;

// ---------------------------------------------------------------------------------------------
// The menus

// What a menu entry runs.
enum class Act : u8 {
  Named,      // a command a plugin registers under the name (EditorState::config->command)
  Mark,       // toggle_mark of the mark type named, when the schema has it
  Paragraph,  // set_paragraph
  Heading,    // toggle_heading(level), when the schema has headings
  SelectAll,
};

struct MenuEntry {
  const char* label;
  const char* keys;  // the binding that runs it (model/keymap.h names), or null
  const char* name;  // the command, mark or node type
  Act act;
  u8 group;  // a separator goes between entries of different groups
  u8 level;  // a heading's
};

inline constexpr MenuEntry kFileMenu[] = {
    {"New", "Mod-n", "fileNew", Act::Named, 0, 0},
    {"Open...", "Mod-o", "fileOpen", Act::Named, 0, 0},
    {"Save", "Mod-s", "fileSave", Act::Named, 1, 0},
    {"Save As...", "Mod-Shift-s", "fileSaveAs", Act::Named, 1, 0},
};
inline constexpr MenuEntry kEditMenu[] = {
    {"Undo", "Mod-z", "undo", Act::Named, 0, 0},
    {"Redo", model::kMacKeys ? "Mod-Shift-z" : "Mod-y", "redo", Act::Named, 0, 0},
    {"Cut", "Mod-x", "cut", Act::Named, 1, 0},
    {"Copy", "Mod-c", "copy", Act::Named, 1, 0},
    {"Paste", "Mod-v", "paste", Act::Named, 1, 0},
    {"Paste Without Formatting", "Mod-Shift-v", "pastePlainText", Act::Named, 1, 0},
    {"Select all", "Mod-a", "", Act::SelectAll, 2, 0},
    {"Move block up", "Alt-Up", "moveBlockUp", Act::Named, 3, 0},
    {"Move block down", "Alt-Down", "moveBlockDown", Act::Named, 3, 0},
    {"Find", "Mod-f", "find", Act::Named, 4, 0},
    {"Find and replace", "Mod-h", "findReplace", Act::Named, 4, 0},
};
inline constexpr MenuEntry kFormatMenu[] = {
    {"Bold", "Mod-b", "strong", Act::Mark, 0, 0},
    {"Italic", "Mod-i", "em", Act::Mark, 0, 0},
    {"Underline", "Mod-u", "underline", Act::Mark, 0, 0},
    {"Strikethrough", "Mod-Shift-x", "strike", Act::Mark, 0, 0},
    {"Code", "Mod-e", "code", Act::Mark, 0, 0},
    {"Highlight", "Mod-Shift-h", "highlight", Act::Mark, 0, 0},
    {"Subscript", "Mod-,", "subscript", Act::Mark, 0, 0},
    {"Superscript", "Mod-.", "superscript", Act::Mark, 0, 0},
    {"Paragraph", "Mod-Alt-0", "paragraph", Act::Paragraph, 1, 0},
    {"Heading 1", "Mod-Alt-1", "heading", Act::Heading, 1, 1},
    {"Heading 2", "Mod-Alt-2", "heading", Act::Heading, 1, 2},
    {"Heading 3", "Mod-Alt-3", "heading", Act::Heading, 1, 3},
    {"Heading 4", "Mod-Alt-4", "heading", Act::Heading, 1, 4},
    {"Heading 5", "Mod-Alt-5", "heading", Act::Heading, 1, 5},
    {"Heading 6", "Mod-Alt-6", "heading", Act::Heading, 1, 6},
    {"Bulleted list", "Mod-Shift-8", "toggleBulletList", Act::Named, 2, 0},
    {"Numbered list", "Mod-Shift-7", "toggleOrderedList", Act::Named, 2, 0},
    {"Task list", "Mod-Shift-9", "toggleTaskList", Act::Named, 2, 0},
    {"Quote", "Mod-Shift-b", "toggleBlockquote", Act::Named, 2, 0},
    {"Code block", "Mod-Alt-c", "toggleCodeBlock", Act::Named, 2, 0},
};
inline constexpr MenuEntry kInsertMenu[] = {
    {"Table", nullptr, "insertTable", Act::Named, 0, 0},
    {"Divider", nullptr, "insertHorizontalRule", Act::Named, 0, 0},
    {"Toggle", nullptr, "insertToggle", Act::Named, 0, 0},
    {"Callout", nullptr, "setCallout", Act::Named, 0, 0},
    {"Cycle Callout Variant", "Mod-Alt-v", "cycleCallout", Act::Named, 1, 0},
    {"Unwrap Callout", "Mod-Alt-u", "unsetCallout", Act::Named, 1, 0},
    {"Link...", "Mod-k", "openLinkEditor", Act::Named, 2, 0},
    {"Image...", nullptr, "openImageInsert", Act::Named, 2, 0},
    {"Attachment...", nullptr, "openAttachmentInsert", Act::Named, 2, 0},
};

inline constexpr const char* kMenuNames[] = {"File", "Edit", "Format", "Insert"};
constexpr u32 kMenuCount = IW_COUNT(kMenuNames);
constexpr u32 kFileMenuIndex = 0;

inline Slice<const MenuEntry> menu_entries(u32 menu) {
  switch (menu) {
    case 0: return {kFileMenu, IW_COUNT(kFileMenu)};
    case 1: return {kEditMenu, IW_COUNT(kEditMenu)};
    case 2: return {kFormatMenu, IW_COUNT(kFormatMenu)};
    case 3: return {kInsertMenu, IW_COUNT(kInsertMenu)};
    default: return {};
  }
}

// The command of an entry with the plugins of state; false when they do not provide it (Format >
// Bold without marks_plugin).
inline bool entry_command(const MenuEntry& e, const model::EditorState& state, model::Command* out) {
  switch (e.act) {
    case Act::Named:
      if (const model::Command* c = state.config->command(cstr(e.name))) {
        *out = *c;
        return true;
      }
      return false;
    case Act::Mark:
      if (!state.schema()->mark_type(cstr(e.name))) return false;
      *out = model::toggle_mark(e.name);
      return true;
    case Act::Paragraph:
      *out = model::set_paragraph();
      return true;
    case Act::Heading:
      if (!state.schema()->node_type(cstr(e.name))) return false;
      *out = model::toggle_heading(e.level);
      return true;
    case Act::SelectAll:
      *out = model::select_all();
      return true;
  }
  return false;
}

// Whether the plugins of state provide any entry of a menu.
inline bool menu_available(u32 menu, const model::EditorState& state) {
  model::Command c;
  for (const MenuEntry& e : menu_entries(menu))
    if (entry_command(e, state, &c)) return true;
  return false;
}

// The text a menu shows for a binding: "Mod-Shift-x" is "Ctrl+Shift+X" ("Cmd+Shift+X" on macOS),
// "Mod-," is "Ctrl+,".
inline void shortcut_text(Str binding, String& out, bool mac = model::kMacKeys) {
  const usize n = binding.len();
  for (usize i = 0; i < n;) {
    usize j = i + 1;  // a part has at least one byte, so "Mod--" ends with the "-" key
    while (j < n && binding[j] != '-') ++j;
    const Str part = sub(binding, i, j - i);
    if (out.len()) out.append('+');
    if (part == Str("Mod")) out.append(mac ? Str("Cmd") : Str("Ctrl"));
    else if (part == Str("Alt")) out.append(mac ? Str("Option") : Str("Alt"));
    else if (part.len() == 1 && part[0] >= 'a' && part[0] <= 'z') out.append((char)(part[0] - 'a' + 'A'));
    else out.append(part);
    i = j + 1;
  }
}

// ---------------------------------------------------------------------------------------------
// The app (its state, App, is in document.h)

// Whether the document takes edits now: not read-only, not being read.
inline bool editable(const App* app) { return !app->read_only.len() && !app->loading; }

// The document's textbox (the editor view's root, the column's first child), or null.
inline Element* document_box(const App* app) {
  Element* const* column = app->column.ptr();
  Element* el = column && *column ? (*column)->first : nullptr;
  const Attr* role = el ? find_attr(el, "role") : nullptr;
  return role && role->value == Str("textbox") ? el : nullptr;
}

inline void focus_document(App* app, Document* doc, bool visible) {
  if (Element* box = document_box(app)) focus(doc, box, visible);
}

// Runs a menu entry's command against the current state.
inline bool run_entry(App* app, const MenuEntry& e) {
  const model::StateRef state = app->ed.state();
  model::Command c;
  return state && entry_command(e, *state, &c) && app->ed.run(c);
}

struct MenuListProps {
  App* app = nullptr;
  u32 menu = 0;  // index in kMenuNames
  u32 reserved = 0;  // no implicit padding (ui/tree.h, Memo)
  bool operator==(const MenuListProps&) const = default;
};

// Formats a recent file label: bare file name when unique, "name (parent)" when duplicated.
inline void recent_menu_label(const Array<String>& recent, usize index, String& out) {
  out.clear();
  const Str path = recent[index].str();
  const Str name = fs::path_name(path);
  out.append(name.len() ? name : path);
  bool dup = false;
  for (usize j = 0; j < recent.len; ++j) {
    if (j != index && settings_same_path(fs::path_name(recent[j].str()), name)) {
      dup = true;
      break;
    }
  }
  if (dup) {
    const Str parent = fs::path_parent(path);
    const Str folder = fs::path_name(parent);
    const Str hint = folder.len() ? folder : parent;
    if (hint.len()) {
      out.append(" (");
      out.append(hint);
      out.append(')');
    }
  }
}

// A menu's entries. Rendered while the menu is open only, so each opening checks the commands
// against the state of that moment.
inline Node* MenuList(const MenuListProps& p) {
  App* app = p.app;
  const model::StateRef state = app->ed.state();
  const Slice<const MenuEntry> entries = menu_entries(p.menu);
  if (!state || !entries.len) return nullptr;
  // A read-only document (or one being read) runs the file commands and Select all only.
  const bool edits = editable(app);
  Node** kids = ui::alloc<Node*>(entries.len * 2 + 4);
  usize count = 0;
  u8 group = entries[0].group;
  for (const MenuEntry& e : entries) {
    model::Command c;
    if (!entry_command(e, *state, &c)) continue;
    if (count && e.group != group) {
      if (p.menu == kFileMenuIndex && group == 0 && app->settings.recent.len) {
        const bool busy = file_busy(app);
        const usize rcount = app->settings.recent.len;
        Node** rkids = ui::alloc<Node*>(rcount + 2);
        usize rk = 0;
        String label;
        for (usize i = 0; i < rcount; ++i) {
          recent_menu_label(app->settings.recent, i, label);
          rkids[rk++] = MenubarItem(MenuItemProps{.disabled = busy,
                                                  .on_select =
                                                      [app, i](Event&) {
                                                        app->picked = true;
                                                        open_recent(app, i);
                                                      }},
                                    ui::str(label.str()));
        }
        rkids[rk++] = MenubarSeparator({});
        rkids[rk++] = MenubarItem(MenuItemProps{.on_select =
                                                    [app](Event&) {
                                                      app->picked = true;
                                                      clear_recent_files(app);
                                                    }},
                                  "Clear Recent");
        kids[count++] = MenubarSub(MenuSubProps{}, MenubarSubTrigger(MenuSubTriggerProps{.disabled = busy}, "Open Recent"),
                                   MenubarSubContent(MenuSubContentProps{}, Slice<Node*>{rkids, rk}));
      }
      kids[count++] = MenubarSeparator({});
    }
    group = e.group;
    const bool read_only_ok = p.menu == kFileMenuIndex || e.act == Act::SelectAll ||
                              (e.act == Act::Named && (cstr(e.name) == Str("find") || cstr(e.name) == Str("copy")));
    const bool can = (edits || read_only_ok) && model::run_command(c, *state, nullptr, app->ed.view());
    Node* keys = nullptr;
    if (e.keys) {
      String text;
      shortcut_text(cstr(e.keys), text);
      keys = MenubarShortcut({}, ui::str(text.str()));
    }
    const MenuEntry* entry = &e;
    kids[count++] = MenubarItem(MenuItemProps{.disabled = !can,
                                              .on_select =
                                                  [app, entry](Event&) {
                                                    const u32 before_find = app->find_focus;
                                                    const u32 before_media = app->media_opens;
                                                    app->picked = true;
                                                    run_entry(app, *entry);
                                                    app->picked_keep_focus =
                                                        app->find_focus != before_find || app->media_opens != before_media;
                                                  }},
                                cstr(e.label), keys);
  }
  if (p.menu == kFileMenuIndex) {
    const bool export_disabled = file_busy(app) || app->exporting > 0;
    kids[count++] = MenubarSeparator({});
    kids[count++] = MenubarSub(MenuSubProps{}, MenubarSubTrigger(MenuSubTriggerProps{.disabled = export_disabled}, "Export"),
                               MenubarSubContent(MenuSubContentProps{},
                                                 MenubarItem(MenuItemProps{.disabled = export_disabled,
                                                                           .on_select =
                                                                               [app](Event&) {
                                                                                 app->picked = true;
                                                                                 export_html_dialog(app);
                                                                               }},
                                                             "HTML...")));
  }
  return ui::fragment(Slice<Node*>{kids, count});
}

struct EditorAppProps {
  App* app = nullptr;
  bool operator==(const EditorAppProps&) const = default;
};

// The banner over the document: the file changed or was deleted on disk, or why it is read-only.
inline Node* file_banner(App* app) {
  const Str name = name_of(app);
  Node* alert = nullptr;
  if (app->banner == Banner::Changed) {
    alert = Alert({}, AlertTitle({}, ui::fmt("%.*s changed on disk", (int)name.len(), name.ptr)),
                  AlertDescription({}, ui::div("flex gap-2",
                                               Button({.variant = ButtonVariant::Outline, .size = ButtonSize::Xs,
                                                       .on_click = [app] { reload_file(app); }},
                                                      "Reload")
                                                   ->test_id("editor-reload"),
                                               Button({.variant = ButtonVariant::Outline, .size = ButtonSize::Xs,
                                                       .on_click = [app] { keep_mine(app); }},
                                                      "Keep mine")
                                                   ->test_id("editor-keep-mine"))));
  } else if (app->banner == Banner::Deleted) {
    alert = Alert({}, AlertTitle({}, ui::fmt("%.*s was deleted", (int)name.len(), name.ptr)),
                  AlertDescription({}, Button({.variant = ButtonVariant::Outline, .size = ButtonSize::Xs,
                                               .on_click = [app] { save(app); }},
                                              "Save")
                                           ->test_id("editor-save-again")));
  } else if (app->read_only.len()) {
    alert = Alert({.variant = AlertVariant::Destructive}, AlertTitle({}, "Read only"),
                  AlertDescription({}, ui::str(app->read_only.str())))
                ->test_id("editor-readonly");
  }
  return alert ? ui::div("shrink-0 px-4 pt-2", alert)->test_id("editor-banner") : nullptr;
}

struct WordCountProps {
  App* app = nullptr;
  bool operator==(const WordCountProps&) const = default;
};

// The document's word count ("1,204 words"), which renders when the count changes (count_bump),
// not with the window: a key inside a word renders nothing.
inline Node* WordCount(const WordCountProps& p) {
  App* app = p.app;
  app->count_tick = ui::use_state<u32>(0);
  const model::StateRef state = app->ed.state();
  const Counts* counts = state ? counts_in(*state) : nullptr;
  if (!counts) return nullptr;
  app->count_label.clear();
  append_words(app->count_label, counts->words);
  return ui::txt("shrink-0 tabular-nums", ui::str(app->count_label.str()))->test_id("editor-words");
}

// The status line: the save ("Saving", "Saved", a failure), the word count, then the file's front
// matter (kept as read, not shown in the document), line ends and byte order mark.
inline Node* status_line(App* app, bool dirty) {
  Str text;
  if (app->loading) text = "Opening";
  else if (app->saving) text = "Saving";
  else if (app->exporting) text = "Exporting";
  else if (app->status.len()) text = ui::str(app->status.str());
  else if (dirty) text = "Unsaved";
  else if (app->on_disk) text = "Saved";
  return ui::div("flex h-6 shrink-0 items-center gap-3 border-t border-border/60 bg-background px-3 text-xs text-muted-foreground",
                 ui::txt("min-w-0 flex-1 truncate", text)->role("status")->test_id("editor-status"),
                 ui::component(WordCount, WordCountProps{.app = app}),
                 app->front.len() ? ui::txt("shrink-0", "Front matter") : nullptr,
                 app->crlf ? ui::txt("shrink-0", "CRLF") : nullptr, app->bom ? ui::txt("shrink-0", "UTF-8 BOM") : nullptr)
      ->test_id("editor-status-line");
}

// Unsaved changes: Save, Don't Save or Cancel, before the window closes, a new document or another file.
inline Node* ask_dialog(App* app, Document* doc) {
  const Str name = name_of(app);
  return AlertDialog(AlertDialogProps{.open = app->ask != Then::None,
                                      .on_open_change =
                                          [app](bool open) {
                                            if (!open) ask_cancel(app);
                                          }},
                     AlertDialogContent(
                         AlertDialogContentProps{.on_close_auto_focus =
                                                     [app, doc](Event& e) {
                                                       e.prevent_default();
                                                       // Save may have opened the drop prompt, which has it.
                                                       if (!app->drop_open) focus_document(app, doc, last_input_keyboard(doc));
                                                     }},
                         AlertDialogHeader({},
                                           AlertDialogTitle(DialogTextProps{},
                                                            ui::fmt("Save changes to %.*s?", (int)name.len(), name.ptr)),
                                           AlertDialogDescription(DialogTextProps{},
                                                                  "Your changes are lost if you don't save them.")),
                         AlertDialogFooter(
                             {}, AlertDialogCancel(AlertDialogCancelProps{}, "Cancel"),
                             AlertDialogAction(AlertDialogActionProps{.variant = ButtonVariant::Outline,
                                                                      .on_click = [app](Event&) { ask_discard(app); }},
                                               "Don't Save"),
                             AlertDialogAction(AlertDialogActionProps{.on_click = [app](Event&) { ask_save(app); }},
                                               "Save"))));
}

// A save that drops HTML comments or tags from the file, or writes all of it again: Save or Cancel.
inline Node* drop_dialog(App* app, Document* doc) {
  return AlertDialog(
      AlertDialogProps{.open = app->drop_open,
                       .on_open_change =
                           [app](bool open) {
                             if (!open) drop_cancel(app);
                           }},
      AlertDialogContent(AlertDialogContentProps{.on_close_auto_focus =
                                                     [app, doc](Event& e) {
                                                       e.prevent_default();
                                                       focus_document(app, doc, last_input_keyboard(doc));
                                                     }},
                         AlertDialogHeader({}, AlertDialogTitle(DialogTextProps{}, ui::str(app->drop_title.str())),
                                           AlertDialogDescription(DialogTextProps{}, ui::str(app->drop_text.str()))),
                         AlertDialogFooter({}, AlertDialogCancel(AlertDialogCancelProps{}, "Cancel"),
                                           AlertDialogAction(AlertDialogActionProps{.on_click = [app](Event&) { drop_save(app); }},
                                                             "Save"))));
}

// ---------------------------------------------------------------------------------------------
// The outline: the outline plugin's headings (outline.h) beside the text. A key in a paragraph
// leaves the plugin's list as it was, so the outline does not render again; the view's scrolls mark
// another heading through EditorViewProps::on_scroll.

// The heading the outline marks (an index in the list, kNoHeading: none): the clicked one while the
// view stays where the click scrolled it, else the last heading whose top is at or above the view's
// top edge (active_heading). The clicked one covers the end of the document: block 9,990 of 10,000
// cannot reach the top (the view stops at scroll_max()), and the last heading at or above the top is
// then an earlier one. Block 0 needs no such help: the textbox's 24 px top padding is around the
// scrolled list, not in it, so block_top(0) is 0, the offset at the top.
inline u32 outline_marked(App* app) {
  const editor::EditorHandle& ed = app->ed;
  const model::StateRef state = ed.alive() ? ed.state() : model::StateRef();
  const Outline* o = state ? outline_in(*state) : nullptr;
  if (!o || !o->headings.len) {
    app->outline_pin = kNoHeading;
    return kNoHeading;
  }
  const f64 offset = ed.scroll_offset();
  const auto top = [app, &ed](u32 b) -> f64 {
    ++app->outline_work.tops;
    return ed.block_top(b);
  };
  if (app->outline_pin != kNoHeading) {
    const u32 b = app->outline_pin;
    const u32 i = first_heading_at(o->headings, b);
    if (i < o->headings.len && o->headings[i].block == b && abs(offset - min(top(b), ed.scroll_max())) <= 0.5) return i;
    app->outline_pin = kNoHeading;
  }
  return active_heading(o->headings, offset, top);
}

// The view scrolled or the list changed: the outline marks the heading at the top.
inline void outline_spy(App* app) {
  const u32 marked = outline_marked(app);
  if (marked == app->outline_active) return;
  app->outline_active = marked;
  outline_bump(app);
}

// An entry's click: its heading at the view's top, the caret at its start, the focus in the document.
inline void outline_go(App* app, Document* doc, u32 index) {
  const model::StateRef state = app->ed.state();
  const Outline* o = state ? outline_in(*state) : nullptr;
  if (!o || index >= o->headings.len) return;
  const u32 b = o->headings[index].block;
  model::Transaction tr = state->tr();
  tr.set_selection(model::text_selection(tr.doc.get(), state->doc->content().offset_at((i32)b) + 1));
  app->ed.dispatch(tr);
  app->ed.scroll_to_block(b);
  app->outline_pin = b;
  app->outline_active = index;
  outline_bump(app);
  focus_document(app, doc, last_input_keyboard(doc));
}

struct OutlineItemProps {
  App* app = nullptr;
  Str text;
  u32 index = 0;
  u32 depth = 0;  // under the headings before it (HeadingNest)
  u8 active = 0;
  u8 popover = 0;       // in the popover: the click closes it
  u8 reserved[6] = {};  // no implicit padding (ui/tree.h, Memo)
  bool operator==(const OutlineItemProps& o) const {
    return app == o.app && text == o.text && index == o.index && depth == o.depth && active == o.active && popover == o.popover;
  }
};

// 16 px per nesting level (pl-0 / pl-4 / pl-8 ...).
inline constexpr Str kOutlineIndent[] = {"pl-0", "pl-4", "pl-8", "pl-12", "pl-16", "pl-20"};

inline Node* OutlineItem(const OutlineItemProps& p) {
  App* app = p.app;
  Document* doc = ui::document();
  const Str state = p.active ? Str("font-medium text-primary-text")
                             : Str("text-muted-foreground hover:text-foreground");
  const Str indent = kOutlineIndent[min(p.depth, (u32)IW_COUNT(kOutlineIndent) - 1)];
  Node* entry = ui::el(Tag::Button,
                       ui::fmt("flex w-full shrink-0 cursor-pointer rounded-none py-1 pr-2 text-xs leading-snug "
                               "transition-colors outline-none focus-visible:text-primary-text %.*s %.*s",
                               (int)state.len(), state.ptr, (int)indent.len(), indent.ptr),
                       ui::txt("min-w-0 truncate", p.text))
                    ->on_click([app, doc, index = p.index, popover = (u32)p.popover] {
                      if (popover) app->outline_picked = true;
                      outline_go(app, doc, index);
                    });
  if (p.active) entry->aria("current", "location");
  return p.popover ? PopoverClose(PopoverPartProps{}, entry) : entry;
}

// The entries, in the column or in the popover.
inline Node* outline_entries(App* app, const Outline* o, u32 active, bool popover) {
  Node** kids = ui::alloc<Node*>(o->headings.len);
  HeadingNest nest;
  String& text = app->outline_label;
  for (u32 i = 0; i < o->headings.len; ++i) {
    const model::Node* n = o->headings[i].node.get();
    text.clear();
    n->append_text_content(text);
    kids[i] = ui::component(OutlineItem, OutlineItemProps{.app = app,
                                                          .text = text.len() ? ui::str(text.str()) : Str("Untitled"),
                                                          .index = i,
                                                          .depth = nest.next(heading_level(n)),
                                                          .active = (u8)(i == active),
                                                          .popover = (u8)popover})
                  ->key(i);
  }
  return ui::div("pointer-events-auto flex min-h-0 flex-col gap-0.5 overflow-y-auto scrollbar-thin "
                 "scrollbar-thumb-foreground/12 scrollbar-hover:scrollbar-thumb-foreground/25 "
                 "scrollbar-thumb-rounded-full",
                 Slice<Node*>(kids, o->headings.len));
}

inline Node* outline_title() {
  return ui::div("mb-3 flex shrink-0 items-center gap-1.5 text-[10px] font-semibold tracking-wider "
                 "text-muted-foreground uppercase",
                 ui::icon("size-3.5", icons::AlignLeft), "On this page");
}

// The marked entry of a list stays in view: with 50 headings in a 400 px column, marking Part 40
// scrolls the outline's list to it, and Down past the menu's last row in view scrolls to the next.
// Nothing while the list is hidden (the outline's column below 900 px).
inline void reveal_entry(Element* list, u32 active) {
  if (!list || active == kNoHeading) return;
  Element* el = list->first;
  for (u32 i = 0; el && i < active; ++i) el = el->next;
  if (!el) return;
  const Rect port = element_box(list).padding, b = element_box(el).border;
  if (port.h() <= 0) return;
  f32 d = 0;
  if (b.y0 < port.y0) d = b.y0 - port.y0;
  else if (b.y1 > port.y1) d = b.y1 - port.y1;
  if (d != 0) scroll_to(list, list->scroll() + V2{0, d});
}

struct OutlineAreaProps {
  App* app = nullptr;
  bool operator==(const OutlineAreaProps&) const = default;
};

// The outline over the textbox's right padding (the column is 224 px, 40 px in from the window's
// right edge), or below 900 px its button there. Nothing without a heading. Its empty space lets
// presses through to the document.
inline Node* OutlineArea(const OutlineAreaProps& p) {
  App* app = p.app;
  app->outline_tick = ui::use_state<u32>(0);
  ui::use_layout_effect([app] { outline_spy(app); }, app->outline_tick.get());
  const Ref<Element*> list = ui::use_ref<Element*>(nullptr);
  const model::StateRef state = app->ed.state();
  const Outline* o = state ? outline_in(*state) : nullptr;
  const u32 active = o && app->outline_active < o->headings.len ? app->outline_active : kNoHeading;
  ui::use_layout_effect(
      [list, active] {
        Element* const* l = list.ptr();
        reveal_entry(l ? *l : nullptr, active);
      },
      active);
  if (!o || !o->headings.len) return nullptr;
  Document* doc = ui::document();
  Node* column =
      ui::el(Tag::Nav, "pointer-events-none absolute top-6 right-10 bottom-6 hidden w-56 flex-col min-[900px]:flex",
             outline_title(), outline_entries(app, o, active, false)->ref(list))
          ->aria("label", "On this page")
          ->test_id("editor-outline");
  const ButtonProps open{
      .variant = ButtonVariant::Ghost, .size = ButtonSize::IconXs, .classes = "absolute top-6 right-2 min-[900px]:hidden"};
  Node* button = Button(open, ui::icon("", icons::AlignLeft))->aria("label", "On this page")->test_id("editor-outline-button");
  Node* popover =
      Popover(PopoverProps{}, PopoverTrigger(PopoverPartProps{}, button),
              PopoverContent(PopoverContentProps{.classes = "flex max-h-(--ui-popover-content-available-height) w-60 flex-col p-3",
                                                 .align = overlay::AnchoredAlign::End,
                                                 .on_close_auto_focus =
                                                     [app, doc](Event& e) {
                                                       if (!app->outline_picked) return;
                                                       app->outline_picked = false;
                                                       e.prevent_default();
                                                       focus_document(app, doc, last_input_keyboard(doc));
                                                     }},
                             ui::el(Tag::Nav, "flex min-h-0 flex-col", outline_title(), outline_entries(app, o, active, true))
                                 ->aria("label", "On this page")));
  return ui::fragment(column, popover);
}

// ---------------------------------------------------------------------------------------------
// The suggestion menu: the items of the open suggestion (suggest_menu.h), anchored beside the
// trigger's cursor position (flipping above the line when placing below would clip past the bottom
// of the column, and clamped horizontally inside the column). "@Da" lists Dana Whitfield and Dario
// Costa with the first marked; Down marks the next, Enter or a click chooses (the menu keys,
// document.h). The menu renders when the suggestion, its query or the marked item changes, not for
// a key in a paragraph.

struct SuggestMenuProps {
  App* app = nullptr;
  bool operator==(const SuggestMenuProps&) const = default;
};

inline constexpr Str kMenuLabels[] = {"", "People", "Pages", "Insert"};

// A click on item i of the shown menu.
inline void menu_click(App* app, u32 i) {
  const model::StateRef state = app->ed.state();
  if (!state) return;
  const MenuMatch match = menu_list(app, *state);
  if (i >= app->menu_list.len) return;
  const MenuItem item = app->menu_list[i];
  const model::DispatchFn dispatch = [app](model::Transaction& tr) { app->ed.dispatch(tr); };
  menu_choose_item(*state, &dispatch, match, item, app->pages.slice());
}

// Positions the open suggestion menu next to its trigger (coords_at_pos(match.from), falling back
// to caret_box(), then to the bottom-left fallback before the first layout). Returns true when a
// live cursor rect anchored the menu.
inline bool place_suggest_menu(App* app) {
  Element* el = app->menu_el.get();
  if (!el || !app->ed.alive()) return false;
  const model::StateRef state = app->ed.state();
  if (!state) return false;
  const MenuMatch match = open_menu(*state);
  if (match.kind == MenuKind::None) return false;
  Rect r;
  if (match.from >= 0 && match.from <= state->doc->content_size()) r = app->ed.coords_at_pos(match.from);
  if (r.y1 <= r.y0) r = app->ed.caret_box();
  Element* col = app->column.get();
  const f32 col_w = col ? col->rect.w() : 0.0f;
  const f32 col_h = col ? col->rect.h() : 0.0f;
  const f32 menu_w = el->rect.w() > 0.0f ? el->rect.w() : 288.0f;
  const f32 menu_h = el->rect.h() > 0.0f ? el->rect.h() : 288.0f;
  constexpr f32 kPad = 8.0f;
  constexpr f32 kGap = 4.0f;
  f32 x = 40.0f;
  f32 y = col_h > 0.0f ? max(kPad, col_h - menu_h - kPad) : 0.0f;
  const bool anchored = r.y1 > r.y0;
  if (anchored) {
    const f32 max_x = col_w > 0.0f ? max(kPad, col_w - menu_w - kPad) : r.x0;
    x = clamp(r.x0, kPad, max_x);
    y = r.y1 + kGap;
    if (col_h > 0.0f && y + menu_h > col_h - kPad) {
      const f32 above = r.y0 - menu_h - kGap;
      y = above >= kPad ? above : max(kPad, col_h - menu_h - kPad);
    }
    y = max(kPad, y);
  }
  el->set_offset({x, y});
  return anchored;
}

inline Node* SuggestMenu(const SuggestMenuProps& p) {
  App* app = p.app;
  app->menu_tick = ui::use_state<u32>(0);
  ++app->menu_work.renders;
  const model::StateRef state = app->ed.state();
  const MenuMatch match = state ? menu_list(app, *state) : MenuMatch();
  menu_show(app, match);
  const MenuKind kind = match.kind;
  // The Pages menu lists the folder as it opens ("[["), not again for its query.
  ui::use_effect(
      [app, pages = (usize)(kind == MenuKind::Pages)] {
        if (pages) pages_start(app);
      },
      (u32)kind);
  const u32 n = (u32)app->menu_list.len;
  const u32 marked = n ? min(app->menu_index, n - 1) : 0;
  app->menu_el = ui::use_ref<Element*>(nullptr);
  const Ref<i32> retried_from = ui::use_ref<i32>(-1);
  if (kind == MenuKind::None) retried_from.set(-1);
  ui::use_layout_effect(
      [app, retried_from, at = (usize)marked, from = match.from] {
        Element* el = app->menu_el.get();
        reveal_entry(el, (u32)at);
        if (!el) return;
        if (place_suggest_menu(app)) {
          retried_from.set(-1);
        } else if (retried_from.get() != from) {
          // A brand-new row may finish mounting in the next layout pass of this frame; retry once.
          retried_from.set(from);
          menu_bump(app);
        }
      },
      (u32)kind, match.from, match.to, n, marked, app->menu_tick.get());
  if (kind == MenuKind::None || !n) return nullptr;
  Node** rows = ui::alloc<Node*>(n);
  for (u32 i = 0; i < n; ++i) {
    const MenuItem& item = app->menu_list[i];
    const bool selected = i == marked;
    Node* row = nullptr;
    if (kind == MenuKind::People) {
      char init[2] = {};
      const usize init_n = person_initials(item.label, init);
      Node* avatar = ui::div("flex size-6 shrink-0 items-center justify-center rounded-full bg-primary/15 "
                             "text-[11px] font-semibold text-primary-text",
                             ui::str(Str(init, init_n)))
                         ->attr("data-slot", "suggest-avatar");
      Node* handle = item.detail.len()
                         ? ui::txt("min-w-0 truncate text-xs leading-tight text-muted-foreground",
                                   ui::fmt("@%.*s", (int)item.detail.len(), item.detail.ptr))
                               ->attr("data-slot", "suggest-desc")
                         : nullptr;
      row = ui::div("flex shrink-0 cursor-default items-center gap-2.5 rounded-none px-3 py-2 text-sm select-none "
                    "hover:bg-primary/10 hover:text-primary-text "
                    "aria-selected:bg-primary/10 aria-selected:text-primary-text",
                    avatar,
                    ui::div("flex min-w-0 flex-1 flex-col gap-0.5",
                            ui::txt("min-w-0 truncate text-sm leading-tight font-medium", ui::str(item.label))
                                ->attr("data-slot", "suggest-label"),
                            handle));
    } else if (kind == MenuKind::Insert) {
      Node* desc = item.detail.len()
                       ? ui::txt("min-w-0 truncate text-xs leading-tight text-muted-foreground", ui::str(item.detail))
                             ->attr("data-slot", "suggest-desc")
                       : nullptr;
      row = ui::div("flex shrink-0 cursor-default items-center gap-2.5 rounded-none px-3 py-2 text-sm select-none "
                    "hover:bg-primary/10 hover:text-primary-text "
                    "aria-selected:bg-primary/10 aria-selected:text-primary-text",
                    ui::icon(selected ? Str("size-4 shrink-0 text-primary-text") : Str("size-4 shrink-0 text-muted-foreground"),
                             item.icon),
                    ui::div("flex min-w-0 flex-1 flex-col gap-0.5",
                            ui::txt("min-w-0 truncate font-mono text-sm leading-tight", ui::str(item.label))
                                ->attr("data-slot", "suggest-label"),
                            desc));
    } else {
      row = ui::div("flex shrink-0 cursor-default items-center gap-2.5 rounded-none px-3 py-2 text-sm select-none "
                    "hover:bg-primary/10 hover:text-primary-text "
                    "aria-selected:bg-primary/10 aria-selected:text-primary-text",
                    ui::icon(selected ? Str("size-4 shrink-0 text-primary-text") : Str("size-4 shrink-0 text-muted-foreground"),
                             item.icon),
                    ui::txt("min-w-0 truncate", ui::str(item.label))->attr("data-slot", "suggest-label"));
    }
    rows[i] = row->role("option")
                  ->attr("aria-selected", selected ? Str("true") : Str("false"))
                  // The focus stays in the document.
                  ->on_pointer_down([](Event& e) { e.prevent_default(); })
                  ->on_click([app, index = (usize)i] { menu_click(app, (u32)index); })
                  ->key(i);
  }
  const Str box_cls =
      kind == MenuKind::People
          ? Str("absolute top-0 left-0 z-10 flex max-h-60 min-w-60 w-64 flex-col overflow-y-auto rounded-none border "
                "border-border bg-popover p-1 text-popover-foreground shadow-lg scrollbar-thin "
                "scrollbar-thumb-foreground/12 scrollbar-hover:scrollbar-thumb-foreground/25 "
                "scrollbar-thumb-rounded-full")
          : Str("absolute top-0 left-0 z-10 flex max-h-72 min-w-64 w-72 flex-col overflow-y-auto rounded-none border "
                "border-border bg-popover p-1 text-popover-foreground shadow-lg scrollbar-thin "
                "scrollbar-thumb-foreground/12 scrollbar-hover:scrollbar-thumb-foreground/25 "
                "scrollbar-thumb-rounded-full");
  return ui::div(box_cls, Slice<Node*>(rows, n))
      ->role("listbox")
      ->aria("label", kMenuLabels[(u32)kind])
      ->ref(app->menu_el)
      ->test_id("editor-menu");
}

// ---------------------------------------------------------------------------------------------
// Document match highlights (find.h, document.h): translucent background rects over every visible
// match in the viewport, with a stronger ring/fill on the active match. Pairs with find_deco_runs
// (EditorDecorations) for high-contrast match text ink. Renders only on find_hl_bump, never on
// unrelated edits.

inline void compute_find_highlights(App* app, Array<App::FindHighlightRect>* out, bool* active_missing) {
  out->clear();
  *active_missing = false;
  if (!app->find_open || !app->find_needle.len() || !app->ed.alive()) return;
  const model::StateRef state = app->ed.state();
  if (!state) return;
  const Finds* f = finds_in(*state);
  if (!f || !f->query.len()) return;
  Element* col = app->column.get();
  const f32 col_h = col ? col->rect.h() : 0.0f;
  u32 first = 0, last = 0;
  find_visible_blocks(app, state->doc.get(), 64.0f, &first, &last);
  const bool has_active = find_on_hit(app, *state);
  const usize qlen = f->query.len();
  const auto push_if_visible = [&](const Rect& clip, f32 x0, f32 y0, f32 x1, f32 y1, bool active) {
    if (clip.x1 <= clip.x0 || clip.y1 <= clip.y0) return;
    x0 = max(x0, clip.x0);
    y0 = max(y0, clip.y0);
    x1 = min(x1, clip.x1);
    y1 = min(y1, clip.y1);
    const f32 w = x1 - x0;
    const f32 h = y1 - y0;
    if (w <= 0.5f || h <= 0.5f) return;
    if (y1 <= 0.0f || (col_h > 0.0f && y0 >= col_h)) return;
    out->push({x0, y0, w, h, active});
  };
  each_textblock_in(state->doc.get(), first, last, [&](const model::Node* block, i32 pos, u32) {
    find_text(block, app->find_hl_text, f->opts.match_case);
    const Str text = app->find_hl_text.str();
    const Rect clip = app->ed.clip_at_pos(pos + 1);
    Rect r_block{};
    bool has_block_left = false;
    each_match(
        text, f->query.str(),
        [&](usize i) {
          const i32 from = pos + 1 + (i32)i;
          const i32 to = from + (i32)qlen;
          const bool active = has_active && from == app->find_hit.from && to == app->find_hit.to;
          const Rect r0 = app->ed.coords_at_pos(from);
          const Rect r1 = app->ed.coords_at_pos(to);
          if (r0.y1 <= r0.y0 || r1.y1 <= r1.y0) {
            if (active) *active_missing = true;
            return;
          }
          if (fabsf(r0.y0 - r1.y0) <= 1.0f && r1.x0 > r0.x0) {
            push_if_visible(clip, r0.x0, r0.y0, r1.x0, max(r0.y1, r1.y1), active);
            return;
          }
          // Wrapped match spanning multiple visual lines: step by UTF-8 codepoint boundaries.
          if (!has_block_left) {
            r_block = app->ed.coords_at_pos(pos + 1);
            has_block_left = true;
          }
          f32 lx0 = r0.x0, lx1 = r0.x0, ly0 = r0.y0, ly1 = r0.y1;
          for (usize off = i; off < i + qlen;) {
            usize next_off = off + 1;
            while (next_off < i + qlen && (((u8)text[next_off]) & 0xC0) == 0x80) ++next_off;
            const Rect rn = app->ed.coords_at_pos(pos + 1 + (i32)next_off);
            if (rn.y1 > rn.y0) {
              if (fabsf(rn.y0 - ly0) <= 1.0f && rn.x0 >= lx1) {
                lx1 = rn.x0;
                ly1 = max(ly1, rn.y1);
              } else {
                push_if_visible(clip, lx0, ly0, lx1, ly1, active);
                const Rect rs = app->ed.coords_at_pos(pos + 1 + (i32)off);
                if (rs.y1 > rs.y0 && fabsf(rs.y0 - rn.y0) <= 1.0f && rn.x0 >= rs.x0) {
                  lx0 = rs.x0;
                } else if (r_block.y1 > r_block.y0 && r_block.x0 <= rn.x0) {
                  lx0 = r_block.x0;
                } else {
                  lx0 = min(r0.x0, rn.x0);
                }
                lx1 = rn.x0;
                ly0 = rn.y0;
                ly1 = rn.y1;
              }
            }
            off = next_off;
          }
          push_if_visible(clip, lx0, ly0, lx1, ly1, active);
        },
        f->opts.whole_word);
  });
}

struct FindHighlightsProps {
  App* app = nullptr;
  u32 outline = 0;
  u32 reserved = 0;
  bool operator==(const FindHighlightsProps&) const = default;
};

inline Node* FindHighlights(const FindHighlightsProps& p) {
  App* app = p.app;
  app->find_hl_tick = ui::use_state<u32>(0);
  const StateHandle<u32> drawn_rev = ui::use_state<u32>(0);
  const Ref<u32> retried_tick = ui::use_ref<u32>(0);
  const u32 tick = app->find_hl_tick.get();
  ui::use_layout_effect(
      [app, drawn_rev, retried_tick, tick] {
        Array<App::FindHighlightRect> next;
        bool active_missing = false;
        compute_find_highlights(app, &next, &active_missing);
        bool diff = next.len != app->find_hl_rects.len;
        if (!diff) {
          for (usize i = 0; i < next.len; ++i) {
            if (!(next[i] == app->find_hl_rects[i])) {
              diff = true;
              break;
            }
          }
        }
        if (diff) {
          app->find_hl_rects = move(next);
          drawn_rev.set(drawn_rev.get() + 1);
        }
        if (active_missing && retried_tick.get() != tick) {
          retried_tick.set(tick);
          find_hl_bump(app);
        }
      },
      tick, p.outline);
  if (!app->find_open || !app->find_hl_rects.len) return nullptr;
  const usize n = app->find_hl_rects.len;
  Node** rects = ui::alloc<Node*>(n);
  for (usize i = 0; i < n; ++i) {
    const App::FindHighlightRect& r = app->find_hl_rects[i];
    const Str cls =
        r.active ? Str("absolute left-[var(--hl-x)] top-[var(--hl-y)] w-[var(--hl-w)] h-[var(--hl-h)] rounded-none "
                       "bg-amber-500/40 ring-1 ring-amber-600/80 dark:bg-amber-400/35 dark:ring-amber-300/90")
                 : Str("absolute left-[var(--hl-x)] top-[var(--hl-y)] w-[var(--hl-w)] h-[var(--hl-h)] rounded-none "
                       "bg-amber-400/25 dark:bg-amber-300/20");
    rects[i] = ui::div(cls)
                   ->var("--hl-x", ui::fmt("%.1fpx", (f64)r.x))
                   ->var("--hl-y", ui::fmt("%.1fpx", (f64)r.y))
                   ->var("--hl-w", ui::fmt("%.1fpx", (f64)r.w))
                   ->var("--hl-h", ui::fmt("%.1fpx", (f64)r.h))
                   ->attr("data-active", r.active ? Str("true") : Str("false"))
                   ->test_id(r.active ? Str("editor-find-match-active") : Str("editor-find-match"))
                   ->key(i);
  }
  return ui::div("pointer-events-none absolute inset-0 z-[5] overflow-hidden", Slice<Node*>(rects, n))
      ->aria("hidden", "true")
      ->test_id("editor-find-highlights");
}

// ---------------------------------------------------------------------------------------------
// The find and replace bar (Mod-f / Mod-h; find.h, document.h): a field at the top right over the
// text, Match Case and Whole Word toggles, the count, previous/next/close buttons, and an
// expandable Replace row (Replace / Replace all). Typing in the field selects the first match at
// or after the selection; Enter selects the next one, Shift-Enter the previous one, Escape closes
// the bar and gives the focus back to the document. The bar renders when its count, options, or
// match changes (find_bump), not for a key in the document away from the matches.

struct FindBarProps {
  App* app = nullptr;
  u32 outline = 0;   // the window makes room for the outline: the bar moves left of it
  u32 reserved = 0;  // no implicit padding (ui/tree.h, Memo)
  bool operator==(const FindBarProps&) const = default;
};

inline Node* FindBar(const FindBarProps& p) {
  App* app = p.app;
  app->find_tick = ui::use_state<u32>(0);
  const Ref<Element*> input = ui::use_ref<Element*>(nullptr);
  const Ref<Element*> replace_input = ui::use_ref<Element*>(nullptr);
  Document* doc = ui::document();
  // Each Mod-f focuses the Find field; Mod-h focuses the Replace field when a query is set.
  ui::use_layout_effect(
      [app, input, replace_input, doc] {
        Element* el = (app->find_focus_replace && app->find_replace_open && replace_input.get()) ? replace_input.get()
                                                                                                 : input.get();
        if (!el) return;
        focus(doc, el, true);
        if (doc->text_input) text_field_select(doc->text_input, el, 0, (u32)el->text.len());
      },
      app->find_focus);
  if (!app->find_open) return nullptr;
  const model::StateRef state = app->ed.state();
  const Finds* f = state ? finds_in(*state) : nullptr;
  const bool on = state && find_on_hit(app, *state);
  const bool can_replace = find_can_replace(app);
  const bool has_matches = f && f->query.len() && f->matches > 0;
  const bool show_replace = app->find_replace_open && can_replace;
  app->find_shown_on = on;
  app->find_label.clear();
  if (f && f->query.len()) append_find_label(app->find_label, on ? app->find_hit.number : 0, f->matches);
  const auto button = [](Str label, Str id, IconId icon, Fn<void()> run, bool disabled = false) {
    return Button(ButtonProps{.variant = ButtonVariant::Ghost,
                              .size = ButtonSize::IconXs,
                              .disabled = disabled,
                              .on_click = move(run)},
                  ui::icon("", icon))
        ->aria("label", label)
        ->test_id(id)
        // The focus stays in the field.
        ->on_pointer_down([](Event& e) { e.prevent_default(); });
  };
  const auto toggle_btn = [](Str label, Str id, bool active, Node* content, Fn<void()> run) {
    const Str cls = active ? Str("bg-primary-text/15 text-primary-text hover:bg-primary-text/20 hover:text-primary-text")
                           : Str("text-muted-foreground");
    return Button(ButtonProps{.variant = ButtonVariant::Ghost,
                              .size = ButtonSize::IconXs,
                              .classes = cls,
                              .on_click = move(run)},
                  content)
        ->aria("label", label)
        ->attr("aria-pressed", active ? Str("true") : Str("false"))
        ->test_id(id)
        ->on_pointer_down([](Event& e) { e.prevent_default(); });
  };
  Node* expand_btn = button("Toggle replace", "editor-find-replace-toggle",
                            show_replace ? icons::ChevronDown : icons::ChevronRight,
                            [app] { find_toggle_replace(app); }, !can_replace)
                         ->attr("aria-expanded", show_replace ? Str("true") : Str("false"));
  Node* field = Input(InputProps{.classes = "h-7 w-48 border-border",
                                 .placeholder = "Find",
                                 .default_value = ui::str(app->find_query.str()),
                                 .on_input = [app](Event& e) { find_set_query(app, e.text); }})
                    ->ref(input)
                    ->aria("label", "Find")
                    ->test_id("editor-find-input")
                    ->on_key_down([app, doc](Event& e) {
                      if (e.prevented) return;
                      if (e.key == platform::Key::Enter && !(e.mods & ~platform::ModShift)) {
                        e.prevent_default();
                        find_go(app, e.mods ? FindStep::Previous : FindStep::Next);
                      } else if (e.key == platform::Key::Escape && !e.mods) {
                        e.prevent_default();
                        find_close(app);
                        focus_document(app, doc, true);
                      }
                    });
  Node* case_btn = toggle_btn("Match case", "editor-find-case", app->find_opts.match_case,
                              ui::icon("", icons::CaseSensitive), [app] {
                                FindOptions o = app->find_opts;
                                o.match_case = !o.match_case;
                                find_set_options(app, o);
                              });
  Node* word_btn = toggle_btn("Whole word", "editor-find-word", app->find_opts.whole_word,
                              ui::txt("text-[11px] font-medium leading-none underline underline-offset-2", "ab"),
                              [app] {
                                FindOptions o = app->find_opts;
                                o.whole_word = !o.whole_word;
                                find_set_options(app, o);
                              });
  Node* find_row = ui::div(
      "flex items-center gap-1", expand_btn, field, case_btn, word_btn,
      ui::txt("min-w-20 px-1 text-xs text-muted-foreground tabular-nums", ui::str(app->find_label.str()))
          ->role("status")
          ->test_id("editor-find-count"),
      button("Previous match", "editor-find-previous", icons::ChevronUp, [app] { find_go(app, FindStep::Previous); }),
      button("Next match", "editor-find-next", icons::ChevronDown, [app] { find_go(app, FindStep::Next); }),
      button("Close find", "editor-find-close", icons::X, [app, doc] {
        find_close(app);
        focus_document(app, doc, last_input_keyboard(doc));
      }));
  Node* replace_row = nullptr;
  if (show_replace) {
    Node* rfield = Input(InputProps{.classes = "h-7 w-48 border-border",
                                    .placeholder = "Replace",
                                    .default_value = ui::str(app->find_replace.str()),
                                    .on_input = [app](Event& e) { find_set_replace(app, e.text); }})
                       ->ref(replace_input)
                       ->aria("label", "Replace")
                       ->test_id("editor-replace-input")
                       ->on_key_down([app, doc](Event& e) {
                         if (e.prevented) return;
                         if (e.key == platform::Key::Enter && !e.mods) {
                           e.prevent_default();
                           find_replace_one(app);
                         } else if (e.key == platform::Key::Escape && !e.mods) {
                           e.prevent_default();
                           find_close(app);
                           focus_document(app, doc, true);
                         }
                       });
    Node* replace_one = Button(ButtonProps{.variant = ButtonVariant::Outline,
                                           .size = ButtonSize::Xs,
                                           .classes = "h-7 px-2 text-xs",
                                           .disabled = !has_matches,
                                           .on_click = [app] { find_replace_one(app); }},
                               "Replace")
                            ->test_id("editor-replace-one")
                            ->on_pointer_down([](Event& e) { e.prevent_default(); });
    Node* replace_all = Button(ButtonProps{.variant = ButtonVariant::Outline,
                                           .size = ButtonSize::Xs,
                                           .classes = "h-7 px-2 text-xs",
                                           .disabled = !has_matches,
                                           .on_click = [app] { find_replace_all(app); }},
                               "Replace all")
                            ->test_id("editor-replace-all")
                            ->on_pointer_down([](Event& e) { e.prevent_default(); });
    replace_row = ui::div("flex items-center gap-1", ui::div("size-6 shrink-0"), rfield, replace_one, replace_all)
                      ->test_id("editor-replace-row");
  }
  return ui::div(p.outline ? Str("absolute top-2 right-10 z-20 flex flex-col gap-1 rounded-none border border-border "
                                 "bg-popover p-1 text-popover-foreground shadow-lg min-[900px]:right-[288px]")
                           : Str("absolute top-2 right-10 z-20 flex flex-col gap-1 rounded-none border border-border "
                                 "bg-popover p-1 text-popover-foreground shadow-lg"),
                 find_row, replace_row)
      ->role("search")
      ->test_id("editor-find")
      ->on(EventType::KeyDown, [app, doc](Event& e) {
        if (e.prevented || e.mods || e.key != platform::Key::Escape) return;
        if (e.target && e.target->text_field() && e.target->text_field()->ime.active) return;
        e.prevent_default();
        find_close(app);
        focus_document(app, doc, true);
      });
}

// ---------------------------------------------------------------------------------------------
// The link editor's bar (Ctrl+K; document.h): a field docked above the status line, as the menus
// are until the editor places them at the caret, and when the range has a link a button that
// removes it. Each opening focuses the field with its text selected. Enter links and Escape closes
// the bar, and both give the focus back to the document; an href the links plugin refuses
// ("javascript:alert(1)") keeps the bar open with the field marked invalid until its text changes.

struct LinkBarProps {
  App* app = nullptr;
  bool operator==(const LinkBarProps&) const = default;
};

// Whether the link editor is open over a document that takes edits.
inline bool link_editing(const App* app) {
  const model::StateRef state = app->ed.alive() ? app->ed.state() : model::StateRef();
  const model::LinkState* ls = state ? model::link_state(*state) : nullptr;
  return ls && ls->editing && editable(app);
}

// Enter in the field (text: its text) or the remove button (empty text).
inline void link_enter(App* app, Document* doc, Str text, bool visible) {
  if (link_apply(app, text)) {
    focus_document(app, doc, visible);
  } else if (!app->link_refused) {
    app->link_refused = true;
    link_bump(app);
  }
}

// Positions the open link editor bar next to the edited range / caret, clamping within the column
// and flipping above the line when near the bottom edge.
inline bool place_link_bar(App* app) {
  Element* el = app->link_el.get();
  if (!el || !app->ed.alive()) return false;
  const model::StateRef state = app->ed.state();
  if (!state) return false;
  const model::LinkState* ls = model::link_state(*state);
  if (!ls || !ls->editing) return false;
  Rect r{};
  if (ls->from < ls->to && state->selection.from() == ls->from && state->selection.to() == ls->to)
    r = app->ed.selection_bounds();
  if (r.y1 <= r.y0 && ls->from >= 0 && ls->from <= state->doc->content_size()) {
    r = app->ed.coords_at_pos(ls->from);
    if (r.y1 > r.y0 && ls->to > ls->from && ls->to <= state->doc->content_size()) {
      const Rect r2 = app->ed.coords_at_pos(ls->to);
      if (r2.y1 > r2.y0 && fabsf(r2.y0 - r.y0) < 4.0f) r.x1 = max(r.x1, r2.x1);
    }
  }
  if (r.y1 <= r.y0) r = app->ed.caret_box();
  Element* col = app->column.get();
  const f32 col_w = col ? col->rect.w() : 0.0f;
  const f32 col_h = col ? col->rect.h() : 0.0f;
  const f32 bar_w = el->rect.w() > 0.0f ? el->rect.w() : 328.0f;
  const f32 bar_h = el->rect.h() > 0.0f ? el->rect.h() : 38.0f;
  constexpr f32 kPad = 8.0f;
  constexpr f32 kGap = 6.0f;
  f32 x = 40.0f;
  f32 y = col_h > 0.0f ? max(kPad, col_h - bar_h - kPad) : kPad;
  const bool anchored = r.y1 > r.y0;
  if (anchored) {
    const f32 max_x = col_w > 0.0f ? max(kPad, col_w - bar_w - kPad) : r.x0;
    x = clamp(r.x0, kPad, max_x);
    y = r.y1 + kGap;
    if (col_h > 0.0f && y + bar_h > col_h - kPad) {
      const f32 above = r.y0 - bar_h - kGap;
      y = above >= kPad ? above : max(kPad, col_h - bar_h - kPad);
    }
    y = max(kPad, y);
  }
  el->set_offset({x, y});
  return anchored;
}

inline Node* LinkBar(const LinkBarProps& p) {
  App* app = p.app;
  app->link_tick = ui::use_state<u32>(0);
  app->link_el = ui::use_ref<Element*>(nullptr);
  const Ref<Element*> input = ui::use_ref<Element*>(nullptr);
  const Ref<u32> retried_open = ui::use_ref<u32>(0);
  Document* doc = ui::document();
  const bool editing = link_editing(app);
  if (!editing) retried_open.set(0);
  ui::use_layout_effect(
      [input, doc] {
        Element* el = input.get();
        if (!el) return;
        focus(doc, el, true);
        if (doc->text_input) text_field_select(doc->text_input, el, 0, (u32)el->text.len());
      },
      app->link_opens);
  ui::use_layout_effect(
      [app, retried_open, editing, opens = app->link_opens] {
        if (!editing) return;
        Element* el = app->link_el.get();
        if (!el) return;
        if (place_link_bar(app)) {
          retried_open.set(0);
        } else if (retried_open.get() != opens) {
          retried_open.set(opens);
          link_bump(app);
        }
      },
      editing, app->link_opens, app->link_tick.get());
  if (!editing) return nullptr;
  const model::StateRef state = app->ed.state();
  const model::LinkState* ls = model::link_state(*state);
  const model::MarkType* type = state->schema()->mark_type("link");
  const bool linked = type && ls->from < ls->to && state->doc->range_has_mark(ls->from, ls->to, type);
  Node* field = Input(InputProps{.classes = "h-7 w-72 border-border",
                                 .placeholder = "Paste or type a link",
                                 .default_value = ui::str(app->link_text.str()),
                                 .invalid = app->link_refused,
                                 .on_input =
                                     [app](Event& e) {
                                       app->link_text.clear();
                                       app->link_text.append(e.text);
                                       if (!app->link_refused) return;
                                       app->link_refused = false;
                                       link_bump(app);
                                     }})
                    // A new field for each opening, which starts from the link's href.
                    ->key(app->link_opens)
                    ->ref(input)
                    ->aria("label", "Link")
                    ->test_id("editor-link-input")
                    ->on_key_down([app, doc](Event& e) {
                      if (e.prevented || e.mods) return;
                      if (e.target && e.target->text_field() && e.target->text_field()->ime.active) return;
                      if (e.key == platform::Key::Enter) {
                        e.prevent_default();
                        link_enter(app, doc, app->link_text.str(), true);
                      } else if (e.key == platform::Key::Escape) {
                        e.prevent_default();
                        link_close(app);
                        focus_document(app, doc, true);
                      }
                    });
  Node* remove = linked ? Button(ButtonProps{.variant = ButtonVariant::Ghost,
                                             .size = ButtonSize::IconXs,
                                             .on_click = [app, doc] { link_enter(app, doc, Str(), last_input_keyboard(doc)); }},
                                 ui::icon("", icons::Unlink))
                              ->aria("label", "Remove link")
                              ->test_id("editor-link-remove")
                        : nullptr;
  return ui::div("absolute top-0 left-0 z-20 flex items-center gap-1 rounded-none border border-border bg-popover p-1 "
                 "text-popover-foreground shadow-lg",
                 ui::icon("mx-1 size-4 shrink-0 text-muted-foreground", icons::Link), field, remove)
      ->ref(app->link_el)
      ->role("group")
      ->aria("label", "Edit link")
      ->test_id("editor-link");
}

inline Str block_placeholder(const model::Node* block) {
  if (is_heading(block)) {
    switch (heading_level(block)) {
      case 1: return "Heading 1";
      case 2: return "Heading 2";
      case 3: return "Heading 3";
      case 4: return "Heading 4";
      case 5: return "Heading 5";
      case 6: return "Heading 6";
      default: return "Heading";
    }
  }
  if (block->type->name == Str("code_block")) return "Write code...";
  return {};
}

inline Str current_block_placeholder(const model::Node* block) {
  if (block && block->type->name == Str("paragraph")) return "Type '/' for commands...";
  return {};
}

// ---------------------------------------------------------------------------------------------
// Hover / caret link and [[Title]] page-link preview popover.

struct LinkPopoverProps {
  App* app = nullptr;
  bool suppressed = false;
  bool operator==(const LinkPopoverProps&) const = default;
};

inline bool link_popover_rect_visible(const Rect& r, f32 col_h) {
  if (r.y1 <= r.y0) return false;
  if (col_h > 0.0f && (r.y1 <= 0.0f || r.y0 >= col_h)) return false;
  return true;
}

inline bool link_popover_anchor(App* app, const LinkPreview& pv, Rect* out_rect, f32* out_col_w, f32* out_col_h) {
  if (!app->ed.alive()) return false;
  Element* col = app->column.get();
  const f32 col_w = col ? col->rect.w() : 0.0f;
  const f32 col_h = col ? col->rect.h() : 0.0f;
  Rect r = pv.anchor;
  const model::StateRef state = app->ed.state();
  if (!link_popover_rect_visible(r, col_h) && state && pv.from >= 0 && pv.from <= state->doc->content_size())
    r = app->ed.coords_at_pos(pv.from);
  if (!pv.from_hover && !link_popover_rect_visible(r, col_h)) r = app->ed.caret_box();
  if (!link_popover_rect_visible(r, col_h)) return false;
  if (out_rect) *out_rect = r;
  if (out_col_w) *out_col_w = col_w;
  if (out_col_h) *out_col_h = col_h;
  return true;
}

inline bool place_link_popover(App* app) {
  Element* el = app->link_pop_el.get();
  if (!el || !app->ed.alive()) return false;
  LinkPreview pv;
  if (!link_preview_target(app, &pv)) return false;
  Rect r{};
  f32 col_w = 0.0f;
  f32 col_h = 0.0f;
  if (!link_popover_anchor(app, pv, &r, &col_w, &col_h)) return false;
  const f32 pop_w = el->rect.w() > 0.0f ? el->rect.w() : 280.0f;
  const f32 pop_h = el->rect.h() > 0.0f ? el->rect.h() : 34.0f;
  constexpr f32 kPad = 8.0f;
  constexpr f32 kGap = 4.0f;
  const f32 max_x = col_w > 0.0f ? max(kPad, col_w - pop_w - kPad) : r.x0;
  const f32 x = clamp(r.x0, kPad, max_x);
  f32 y = r.y1 + kGap;
  if (col_h > 0.0f && y + pop_h > col_h - kPad) {
    const f32 above = r.y0 - pop_h - kGap;
    y = above >= kPad ? above : max(kPad, col_h - pop_h - kPad);
  }
  y = max(kPad, y);
  el->set_offset({x, y});
  return true;
}

inline void link_popover_copy(App* app, Document* doc) {
  if (!app->link_pop_shown.href.len()) return;
  if (!copy_plain_text(app, doc, app->link_pop_shown.href.str())) return;
  app->link_pop_copied = true;
  link_pop_clear_copied_timer(app);
  if (app->link_pop_ui) {
    app->link_pop_copied_timer = app->link_pop_ui->set_timeout(
        [app] {
          app->link_pop_copied_timer = {};
          if (app->stopped) return;
          app->link_pop_copied = false;
          link_pop_bump(app);
        },
        1500.0);
  }
  link_pop_bump(app);
}

inline Node* LinkPopover(const LinkPopoverProps& p) {
  App* app = p.app;
  app->link_pop_tick = ui::use_state<u32>(0);
  app->link_pop_el = ui::use_ref<Element*>(nullptr);
  app->link_pop_ui = &ui::current_ui();
  Document* doc = ui::document();
  ui::use_effect([app] {
    return [app] {
      link_pop_clear_timers(app);
      app->link_pop_ui = nullptr;
    };
  });
  LinkPreview pv;
  const bool active = link_preview_target(app, &pv);
  const bool visible = active && link_popover_anchor(app, pv, nullptr, nullptr, nullptr);
  if (visible) {
    app->link_pop_shown.kind = pv.kind;
    app->link_pop_shown.from = pv.from;
    app->link_pop_shown.to = pv.to;
    app->link_pop_shown.href.clear();
    app->link_pop_shown.href.append(pv.href.str());
    app->link_pop_shown.anchor = pv.anchor;
    app->link_pop_shown.from_hover = pv.from_hover;
  } else {
    app->link_pop_shown = {};
    app->link_pop_inside = false;
  }
  const Ref<i32> retried_from = ui::use_ref<i32>(-1);
  if (!active) retried_from.set(-1);
  ui::use_layout_effect(
      [app, retried_from, active, visible, from = pv.from] {
        if (!active) return;
        if (!visible) {
          retried_from.set(-1);
          if (LinkPreview cur;
              link_preview_target(app, &cur) && link_popover_anchor(app, cur, nullptr, nullptr, nullptr)) {
            link_pop_bump(app);
          }
          return;
        }
        Element* el = app->link_pop_el.get();
        if (!el) return;
        if (place_link_popover(app)) {
          retried_from.set(-1);
        } else if (retried_from.get() != from) {
          retried_from.set(from);
          link_pop_bump(app);
        }
      },
      active, visible, (u32)pv.kind, pv.from, pv.to, app->link_pop_tick.get());
  if (!visible) return nullptr;

  const bool can_edit = editable(app);
  const IconId copy_icon = app->link_pop_copied ? icons::Check : icons::Copy;

  if (pv.kind == editor::EditorHoverKind::PageLink) {
    String target_path;
    const PageLinkStatus st = resolve_page_link_target(app->path.str(), pv.href.str(), &target_path);
    const Str label = st == PageLinkStatus::Exists && target_path.len() ? fs::path_name(target_path.str()) : pv.href.str();
    Str status_note;
    if (st == PageLinkStatus::Missing) status_note = "Missing";
    else if (st == PageLinkStatus::Unsaved) status_note = "Save document first";
    else if (st == PageLinkStatus::InvalidTitle) status_note = "Invalid page name";

    Node* primary_btn = nullptr;
    if (st == PageLinkStatus::Exists) {
      primary_btn = Button(ButtonProps{.variant = ButtonVariant::Ghost,
                                       .size = ButtonSize::IconXs,
                                       .classes = "rounded-none",
                                       .on_click =
                                           [app] {
                                             String path;
                                             if (resolve_page_link_target(app->path.str(), app->link_pop_shown.href.str(),
                                                                          &path) == PageLinkStatus::Exists) {
                                               link_pop_clear_hold(app);
                                               request_open_path(app, path.str());
                                             }
                                           }},
                           ui::icon("", icons::ExternalLink))
                        ->aria("label", "Open page")
                        ->test_id("editor-page-link-open")
                        ->on_pointer_down([](Event& e) { e.prevent_default(); });
    } else if (st == PageLinkStatus::Missing) {
      primary_btn = Button(ButtonProps{.variant = ButtonVariant::Ghost,
                                       .size = ButtonSize::Xs,
                                       .classes = "h-6 rounded-none px-1.5 text-xs",
                                       .disabled = !can_edit,
                                       .on_click =
                                           [app] {
                                             link_preview_create_page(app, app->link_pop_shown.from,
                                                                      app->link_pop_shown.href.str());
                                           }},
                           ui::icon("size-3.5", icons::FilePlus), "Create")
                        ->aria("label", "Create page")
                        ->test_id("editor-page-link-create")
                        ->on_pointer_down([](Event& e) { e.prevent_default(); });
    }
    Node* copy_btn = Button(ButtonProps{.variant = ButtonVariant::Ghost,
                                        .size = ButtonSize::IconXs,
                                        .classes = "rounded-none",
                                        .on_click = [app, doc] { link_popover_copy(app, doc); }},
                            ui::icon("", copy_icon))
                         ->aria("label", "Copy page link")
                         ->test_id("editor-link-preview-copy")
                         ->on_pointer_down([](Event& e) { e.prevent_default(); });
    Node* note = status_note.len()
                     ? ui::txt(st == PageLinkStatus::InvalidTitle
                                   ? Str("shrink-0 text-[11px] text-destructive")
                                   : Str("shrink-0 text-[11px] text-muted-foreground"),
                               status_note)
                           ->test_id("editor-page-link-status")
                     : nullptr;
    return ui::div("absolute top-0 left-0 z-20 flex items-center gap-1 rounded-none border border-border bg-popover px-1.5 "
                   "py-1 text-popover-foreground shadow-lg",
                   ui::icon("size-3.5 shrink-0 text-muted-foreground",
                            st == PageLinkStatus::Missing ? icons::FilePlus : icons::FileText),
                   ui::txt("max-w-[220px] truncate text-xs text-foreground", ui::str(label))
                       ->test_id("editor-link-preview-url"),
                   note, ui::div("mx-0.5 h-4 w-px shrink-0 bg-border"), primary_btn, copy_btn)
        ->ref(app->link_pop_el)
        ->role("group")
        ->aria("label", "Page link preview")
        ->test_id("editor-link-preview")
        ->on(EventType::PointerEnter,
             [app](Event&) {
               app->link_pop_inside = true;
               link_pop_clear_close_timer(app);
             })
        ->on(EventType::PointerLeave,
             [app](Event&) {
               app->link_pop_inside = false;
               link_pop_schedule_close(app);
             })
        ->on(EventType::KeyDown, [app, doc](Event& e) {
          if (e.prevented || e.mods || e.key != platform::Key::Escape) return;
          e.prevent_default();
          link_preview_dismiss(app);
          focus_document(app, doc, true);
        });
  }

  const bool url_ok = validate_external_url(pv.href.str());
  Node* open_btn = Button(ButtonProps{.variant = ButtonVariant::Ghost,
                                      .size = ButtonSize::IconXs,
                                      .classes = "rounded-none",
                                      .disabled = !url_ok,
                                      .on_click = [app] { open_external_url(app, app->link_pop_shown.href.str()); }},
                          ui::icon("", icons::ExternalLink))
                       ->aria("label", "Open link")
                       ->test_id("editor-link-preview-open")
                       ->on_pointer_down([](Event& e) { e.prevent_default(); });
  Node* copy_btn = Button(ButtonProps{.variant = ButtonVariant::Ghost,
                                      .size = ButtonSize::IconXs,
                                      .classes = "rounded-none",
                                      .on_click = [app, doc] { link_popover_copy(app, doc); }},
                          ui::icon("", copy_icon))
                       ->aria("label", "Copy link")
                       ->test_id("editor-link-preview-copy")
                       ->on_pointer_down([](Event& e) { e.prevent_default(); });
  Node* edit_btn = Button(ButtonProps{.variant = ButtonVariant::Ghost,
                                      .size = ButtonSize::IconXs,
                                      .classes = "rounded-none",
                                      .disabled = !can_edit,
                                      .on_click =
                                          [app] {
                                            link_preview_edit(app, app->link_pop_shown.from,
                                                              app->link_pop_shown.href.str());
                                          }},
                          ui::icon("", icons::Pencil))
                       ->aria("label", "Edit link")
                       ->test_id("editor-link-preview-edit")
                       ->on_pointer_down([](Event& e) { e.prevent_default(); });
  Node* unlink_btn = Button(ButtonProps{.variant = ButtonVariant::Ghost,
                                        .size = ButtonSize::IconXs,
                                        .classes = "rounded-none",
                                        .disabled = !can_edit,
                                        .on_click =
                                            [app, doc] {
                                              if (link_preview_unlink(app, app->link_pop_shown.from,
                                                                      app->link_pop_shown.href.str()))
                                                focus_document(app, doc, last_input_keyboard(doc));
                                            }},
                            ui::icon("", icons::Unlink))
                         ->aria("label", "Unlink")
                         ->test_id("editor-link-preview-unlink")
                         ->on_pointer_down([](Event& e) { e.prevent_default(); });
  return ui::div("absolute top-0 left-0 z-20 flex items-center gap-1 rounded-none border border-border bg-popover px-1.5 "
                 "py-1 text-popover-foreground shadow-lg",
                 ui::icon("size-3.5 shrink-0 text-muted-foreground", icons::Link),
                 ui::txt(url_ok ? Str("max-w-[260px] truncate text-xs text-foreground")
                                : Str("max-w-[260px] truncate text-xs text-destructive"),
                         ui::str(pv.href.str()))
                     ->test_id("editor-link-preview-url"),
                 ui::div("mx-0.5 h-4 w-px shrink-0 bg-border"), open_btn, copy_btn, edit_btn, unlink_btn)
      ->ref(app->link_pop_el)
      ->role("group")
      ->aria("label", "Link preview")
      ->test_id("editor-link-preview")
      ->on(EventType::PointerEnter,
           [app](Event&) {
             app->link_pop_inside = true;
             link_pop_clear_close_timer(app);
           })
      ->on(EventType::PointerLeave,
           [app](Event&) {
             app->link_pop_inside = false;
             link_pop_schedule_close(app);
           })
      ->on(EventType::KeyDown, [app, doc](Event& e) {
        if (e.prevented || e.mods || e.key != platform::Key::Escape) return;
        e.prevent_default();
        link_preview_dismiss(app);
        focus_document(app, doc, true);
      });
}

// ---------------------------------------------------------------------------------------------
// Floating selection formatting toolbar and right-click document context menu.

inline bool el_contains(const Element* ancestor, const Element* el) {
  for (const Element* cur = el; cur; cur = cur->parent)
    if (cur == ancestor) return true;
  return false;
}

inline bool editor_mark_active(const model::EditorState& state, Str name) {
  const model::MarkType* type = state.schema()->mark_type(name);
  if (!type) return false;
  if (state.selection.empty()) {
    if (state.has_stored_marks) return type->is_in_set(state.stored_marks.get()) != nullptr;
    const model::MarkSetRef at = state.selection.from_pos().marks();
    return type->is_in_set(at.get()) != nullptr;
  }
  return state.doc->range_has_mark(state.selection.from(), state.selection.to(), type);
}

struct TurnIntoItem {
  const char* kind;
  const char* label;
  IconId icon;
};

inline constexpr TurnIntoItem kTurnIntoItems[] = {
    {"paragraph", "Text", icons::Pilcrow},
    {"h1", "Heading 1", icons::Heading1},
    {"h2", "Heading 2", icons::Heading2},
    {"h3", "Heading 3", icons::Heading3},
    {"bullet_list", "Bulleted list", icons::List},
    {"ordered_list", "Numbered list", icons::ListOrdered},
    {"task_list", "Task list", icons::ListTodo},
    {"blockquote", "Quote", icons::Quote},
    {"callout", "Callout", icons::Info},
    {"code_block", "Code block", icons::CodeXml},
};

inline bool turn_into_available(const model::EditorState& state, Str kind) {
  if (kind == "paragraph") return true;
  if (kind == "h1" || kind == "h2" || kind == "h3") return state.schema()->node_type("heading") != nullptr;
  if (kind == "bullet_list") return state.config->command("toggleBulletList") != nullptr;
  if (kind == "ordered_list") return state.config->command("toggleOrderedList") != nullptr;
  if (kind == "task_list") return state.config->command("toggleTaskList") != nullptr;
  if (kind == "blockquote") return state.config->command("toggleBlockquote") != nullptr;
  if (kind == "callout") return state.config->command("setCallout") != nullptr;
  if (kind == "code_block") return state.config->command("setCodeBlock") != nullptr;
  return false;
}

inline bool run_named_editor_cmd(App* app, Str name) {
  if (!app || !app->ed.alive()) return false;
  app->ed.commit_ime();
  const model::StateRef state = app->ed.state();
  if (!state) return false;
  const model::Command* c = state->config->command(name);
  return c && app->ed.run(*c);
}

inline bool run_mark_editor_cmd(App* app, const char* mark_name) {
  if (!app || !app->ed.alive() || !editable(app)) return false;
  app->ed.commit_ime();
  const model::StateRef state = app->ed.state();
  if (!state || !state->schema()->mark_type(cstr(mark_name))) return false;
  return app->ed.run(model::toggle_mark(mark_name));
}

struct FloatingFormatBarProps {
  App* app = nullptr;
  bool suppressed = false;
  bool operator==(const FloatingFormatBarProps&) const = default;
};

inline f32 fmt_bar_place_y(Rect sel_r, f32 col_h, f32 bar_h) {
  constexpr f32 kPad = 8.0f;
  constexpr f32 kGap = 6.0f;
  f32 y = sel_r.y0 - bar_h - kGap;
  if (y < kPad) {
    const f32 below = sel_r.y1 + kGap;
    y = (col_h > 0.0f && below + bar_h > col_h - kPad) ? max(kPad, col_h - bar_h - kPad) : below;
  }
  return max(kPad, y);
}

inline bool place_fmt_bar(App* app) {
  Element* el = app->fmt_bar_el.get();
  if (!el || !fmt_bar_should_show(app)) return false;
  Element* col = app->column.get();
  const f32 col_w = col ? col->rect.w() : 0.0f;
  const f32 col_h = col ? col->rect.h() : 0.0f;
  const Rect r = app->ed.selection_bounds();
  if (!link_popover_rect_visible(r, col_h)) return false;
  const f32 bar_w = el->rect.w() > 0.0f ? el->rect.w() : 280.0f;
  const f32 bar_h = el->rect.h() > 0.0f ? el->rect.h() : 38.0f;
  constexpr f32 kPad = 8.0f;
  const f32 max_x = col_w > 0.0f ? max(kPad, col_w - bar_w - kPad) : r.x0;
  const f32 x = clamp(r.x0, kPad, max_x);
  const f32 y = fmt_bar_place_y(r, col_h, bar_h);
  el->set_offset({x, y});
  return true;
}

inline Node* FloatingFormatBar(const FloatingFormatBarProps& p) {
  App* app = p.app;
  app->fmt_bar_tick = ui::use_state<u32>(0);
  app->fmt_bar_el = ui::use_ref<Element*>(nullptr);
  Document* doc = ui::document();
  const bool want = !p.suppressed && fmt_bar_should_show(app);
  Element* col = app->column.get();
  const f32 col_h = col ? col->rect.h() : 0.0f;
  const Rect sel_r = want ? app->ed.selection_bounds() : Rect{};
  const bool visible = want && link_popover_rect_visible(sel_r, col_h);
  const model::StateRef state = visible ? app->ed.state() : model::StateRef{};
  const i32 sel_from = state ? state->selection.from() : -1;
  const i32 sel_to = state ? state->selection.to() : -1;
  const Ref<i32> retried_from = ui::use_ref<i32>(-1);
  if (!want) retried_from.set(-1);
  ui::use_layout_effect(
      [app, retried_from, want, visible, sel_from] {
        if (!want) return;
        if (!visible) {
          Element* c = app->column.get();
          const f32 ch = c ? c->rect.h() : 0.0f;
          retried_from.set(-1);
          if (link_popover_rect_visible(app->ed.selection_bounds(), ch)) fmt_bar_bump(app);
          return;
        }
        if (place_fmt_bar(app)) {
          retried_from.set(-1);
        } else if (retried_from.get() != sel_from) {
          retried_from.set(sel_from);
          fmt_bar_bump(app);
        }
      },
      want, visible, sel_from, sel_to, app->fmt_turn_open, app->fmt_bar_tick.get());
  if (!visible || !state) return nullptr;

  auto fmt_btn = [&](const char* mark_name, const char* label, const char* tid, IconId icon) -> Node* {
    if (!state->schema()->mark_type(cstr(mark_name))) return nullptr;
    const bool active = editor_mark_active(*state, cstr(mark_name));
    const Str cls = active ? Str("rounded-none")
                           : Str("rounded-none text-foreground hover:bg-primary/10 hover:text-primary-text");
    return Button(ButtonProps{.variant = active ? ButtonVariant::Default : ButtonVariant::Ghost,
                              .size = ButtonSize::IconSm,
                              .classes = cls,
                              .on_click =
                                  [app, doc, mark_name] {
                                    app->fmt_turn_open = false;
                                    if (run_mark_editor_cmd(app, mark_name)) {
                                      fmt_bar_bump(app);
                                      focus_document(app, doc, false);
                                    }
                                  }},
                  ui::icon("size-3.5", icon))
        ->aria("label", cstr(label))
        ->attr("aria-pressed", active ? Str("true") : Str("false"))
        ->test_id(cstr(tid))
        ->on_pointer_down([](Event& e) { e.prevent_default(); });
  };

  Node* turn_menu = nullptr;
  if (app->fmt_turn_open) {
    const Str cur_kind = active_block_kind(*state);
    Node** items = ui::alloc<Node*>(IW_COUNT(kTurnIntoItems));
    usize n_items = 0;
    for (usize i = 0; i < IW_COUNT(kTurnIntoItems); ++i) {
      const TurnIntoItem& it = kTurnIntoItems[i];
      if (!turn_into_available(*state, cstr(it.kind))) continue;
      const bool active = cur_kind == cstr(it.kind);
      const Str row_cls =
          active ? Str("flex w-full shrink-0 cursor-default items-center gap-2 rounded-none bg-primary/15 px-2 "
                       "py-1.5 text-left text-sm text-primary-text outline-none hover:bg-primary/20")
                 : Str("flex w-full shrink-0 cursor-default items-center gap-2 rounded-none px-2 py-1.5 text-left "
                       "text-sm text-popover-foreground outline-none hover:bg-primary/10 hover:text-primary-text");
      String tid;
      tid.append("editor-fmt-turn-");
      tid.append(cstr(it.kind));
      items[n_items++] =
          ui::el(Tag::Button, row_cls,
                 ui::icon(active ? Str("size-4 shrink-0 text-primary-text") : Str("size-4 shrink-0 text-muted-foreground"),
                          it.icon),
                 ui::txt("min-w-0 truncate", cstr(it.label)))
              ->role("menuitem")
              ->test_id(ui::str(tid.str()))
              ->on_pointer_down([](Event& e) { e.prevent_default(); })
              ->on_click([app, doc, kind = it.kind] {
                app->fmt_turn_open = false;
                run_turn_into(app, cstr(kind));
                fmt_bar_bump(app);
                focus_document(app, doc, false);
              })
              ->key((u32)i);
    }
    if (n_items) {
      const Element* bar_el = app->fmt_bar_el.get();
      const f32 bar_h = bar_el && bar_el->rect.h() > 0.0f ? bar_el->rect.h() : 38.0f;
      const f32 bar_y = fmt_bar_place_y(sel_r, col_h, bar_h);
      const f32 est_menu_h = (f32)n_items * 32.0f + 10.0f;
      const f32 avail_below = col_h > 0.0f ? col_h - (bar_y + bar_h) - 8.0f : est_menu_h;
      const f32 avail_above = bar_y - 8.0f;
      const bool flip_up = col_h > 0.0f && avail_below < est_menu_h && avail_above > avail_below;
      turn_menu = ui::div(flip_up
                              ? Str("absolute bottom-full left-0 z-30 mb-1 flex max-h-[70vh] w-48 flex-col overflow-y-auto "
                                    "rounded-none border border-border bg-popover p-1 text-popover-foreground shadow-lg "
                                    "scrollbar-thin scrollbar-thumb-foreground/12 scrollbar-hover:scrollbar-thumb-foreground/25 "
                                    "scrollbar-thumb-rounded-full")
                              : Str("absolute top-full left-0 z-30 mt-1 flex max-h-[70vh] w-48 flex-col overflow-y-auto "
                                    "rounded-none border border-border bg-popover p-1 text-popover-foreground shadow-lg "
                                    "scrollbar-thin scrollbar-thumb-foreground/12 scrollbar-hover:scrollbar-thumb-foreground/25 "
                                    "scrollbar-thumb-rounded-full"),
                          Slice<Node*>(items, n_items))
                      ->role("menu")
                      ->aria("label", "Turn into")
                      ->test_id("editor-fmt-turn-menu");
    }
  }

  Node* turn_trigger =
      ui::div("relative flex shrink-0 items-center",
              Button(ButtonProps{.variant = app->fmt_turn_open ? ButtonVariant::Default : ButtonVariant::Ghost,
                                 .size = ButtonSize::Xs,
                                 .classes = app->fmt_turn_open
                                                ? Str("h-7 gap-1 rounded-none px-2 text-xs")
                                                : Str("h-7 gap-1 rounded-none px-2 text-xs text-foreground "
                                                      "hover:bg-primary/10 hover:text-primary-text"),
                                 .on_click =
                                     [app] {
                                       app->fmt_turn_open = !app->fmt_turn_open;
                                       fmt_bar_bump(app);
                                     }},
                     ui::txt("whitespace-nowrap", ui::str(active_block_label(*state))),
                     ui::icon(app->fmt_turn_open ? Str("size-3.5 text-primary-foreground")
                                                 : Str("size-3.5 text-muted-foreground"),
                              icons::ChevronDown))
                  ->aria("label", "Turn into")
                  ->attr("aria-expanded", app->fmt_turn_open ? Str("true") : Str("false"))
                  ->test_id("editor-fmt-turn-into")
                  ->on_pointer_down([](Event& e) { e.prevent_default(); }),
              turn_menu);

  Node* link_btn = nullptr;
  if (state->config->command("openLinkEditor")) {
    const bool linked = editor_mark_active(*state, "link");
    const Str cls = linked ? Str("rounded-none")
                           : Str("rounded-none text-foreground hover:bg-primary/10 hover:text-primary-text");
    link_btn = Button(ButtonProps{.variant = linked ? ButtonVariant::Default : ButtonVariant::Ghost,
                                  .size = ButtonSize::IconSm,
                                  .classes = cls,
                                  .on_click =
                                      [app] {
                                        app->fmt_turn_open = false;
                                        run_named_editor_cmd(app, "openLinkEditor");
                                      }},
                      ui::icon("size-3.5", icons::Link))
                   ->aria("label", "Link")
                   ->attr("aria-pressed", linked ? Str("true") : Str("false"))
                   ->test_id("editor-fmt-link")
                   ->on_pointer_down([](Event& e) { e.prevent_default(); });
  }

  return ui::div("absolute top-0 left-0 z-20 flex items-center gap-0.5 rounded-none border border-border bg-popover p-1 "
                 "text-popover-foreground shadow-lg",
                 turn_trigger, ui::div("mx-0.5 h-4 w-px shrink-0 bg-border"),
                 fmt_btn("strong", "Bold", "editor-fmt-bold", icons::Bold),
                 fmt_btn("em", "Italic", "editor-fmt-italic", icons::Italic),
                 fmt_btn("underline", "Underline", "editor-fmt-underline", icons::Underline),
                 fmt_btn("code", "Inline code", "editor-fmt-code", icons::Code),
                 fmt_btn("strike", "Strikethrough", "editor-fmt-strike", icons::Strikethrough),
                 fmt_btn("highlight", "Highlight", "editor-fmt-highlight", icons::Highlighter), link_btn)
      ->ref(app->fmt_bar_el)
      ->role("toolbar")
      ->aria("label", "Formatting toolbar")
      ->test_id("editor-fmt-bar");
}

struct DocContextMenuProps {
  App* app = nullptr;
  bool suppressed = false;
  bool read_only = false;
  bool operator==(const DocContextMenuProps&) const = default;
};

inline bool place_ctx_menu(App* app) {
  Element* el = app->ctx_el.get();
  if (!el || !app->ctx_open) return false;
  Element* col = app->column.get();
  const f32 col_w = col ? col->rect.w() : 0.0f;
  const f32 col_h = col ? col->rect.h() : 0.0f;
  const f32 menu_w = el->rect.w() > 0.0f ? el->rect.w() : 224.0f;
  const f32 menu_h = el->rect.h() > 0.0f ? el->rect.h() : 240.0f;
  constexpr f32 kPad = 8.0f;
  f32 x = app->ctx_pos.x;
  f32 y = app->ctx_pos.y;
  if (col_w > 0.0f) {
    if (x + menu_w > col_w - kPad) x = app->ctx_pos.x - menu_w;
    x = clamp(x, kPad, max(kPad, col_w - menu_w - kPad));
  } else {
    x = max(kPad, x);
  }
  if (col_h > 0.0f) {
    if (y + menu_h > col_h - kPad) y = app->ctx_pos.y - menu_h;
    y = clamp(y, kPad, max(kPad, col_h - menu_h - kPad));
  } else {
    y = max(kPad, y);
  }
  el->set_offset({x, y});
  return true;
}

inline void open_doc_context_menu(App* app, Event& e) {
  if (!app || app->stopped || !app->ed.alive()) return;
  if (app->ask != Then::None || app->drop_open || app->theme_open || app->media_open != MediaKind::None) return;
  if (app->ed.is_composing()) return;
  app->ed.commit_ime();
  V2 local{};
  Element* col = app->column.get();
  if ((e.pos.x != 0.0f || e.pos.y != 0.0f) && col) {
    const Rect cb = ui::element_box(col).border;
    local = {e.pos.x - cb.x0, e.pos.y - cb.y0};
  } else {
    const Rect cb = app->ed.caret_box();
    local = {cb.x0 > 0.0f ? cb.x0 : 40.0f, cb.y1 > cb.y0 ? cb.y1 : 40.0f};
  }
  app->ctx_pos = local;
  app->ctx_open = true;
  app->ctx_turn_open = false;
  app->fmt_turn_open = false;
  link_pop_clear_hold(app);
  e.prevent_default();
  ctx_bump(app);
  fmt_bar_bump(app);
  link_pop_bump(app);
}

inline Node* DocContextMenu(const DocContextMenuProps& p) {
  App* app = p.app;
  app->ctx_tick = ui::use_state<u32>(0);
  app->ctx_el = ui::use_ref<Element*>(nullptr);
  Document* doc = ui::document();
  const bool open = !p.suppressed && app->ctx_open && app->ed.alive();
  ui::use_layout_effect(
      [app, open] {
        if (open) place_ctx_menu(app);
      },
      open, app->ctx_turn_open, app->ctx_tick.get());
  if (!open) return nullptr;
  const model::StateRef state = app->ed.state();
  if (!state) return nullptr;

  const bool can_edit = !p.read_only && editable(app);
  const bool has_sel = !state->selection.empty();
  const bool in_code = state->selection.from_pos().parent() && state->selection.from_pos().parent()->type->code &&
                       state->selection.to_pos().parent() && state->selection.to_pos().parent()->type->code;
  const bool in_table = model::is_in_table(*state);
  const bool has_link = model::active_link(*state) != nullptr || editor_mark_active(*state, "link");

  auto item_row = [&](const char* label, IconId icon, bool disabled, const char* tid, Fn<void()> fn) -> Node* {
    const Str cls =
        disabled ? Str("flex w-full shrink-0 cursor-default items-center gap-2 rounded-none px-2 py-1.5 text-left "
                       "text-sm text-muted-foreground opacity-50 outline-none")
                 : Str("flex w-full shrink-0 cursor-default items-center gap-2 rounded-none px-2 py-1.5 text-left "
                       "text-sm text-popover-foreground outline-none hover:bg-primary/10 hover:text-primary-text");
    Node* n = ui::el(Tag::Button, cls, ui::icon("size-4 shrink-0 text-muted-foreground", icon),
                     ui::txt("min-w-0 flex-1 truncate", cstr(label)))
                  ->role("menuitem")
                  ->test_id(cstr(tid))
                  ->on_pointer_down([](Event& e) { e.prevent_default(); });
    if (disabled) {
      n->attr("disabled", "true");
      n->attr("aria-disabled", "true");
    } else {
      n->on_click(move(fn));
    }
    return n;
  };

  auto sep = [&]() -> Node* { return ui::div("-mx-1 my-1 h-px shrink-0 bg-border"); };

  Node** rows = ui::alloc<Node*>(32);
  usize nr = 0;

  rows[nr++] = item_row("Cut", icons::Scissors, !can_edit || !has_sel, "editor-ctx-cut", [app, doc] {
    ctx_menu_close(app);
    run_named_editor_cmd(app, "cut");
    focus_document(app, doc, false);
  });
  rows[nr++] = item_row("Copy", icons::Copy, !has_sel, "editor-ctx-copy", [app, doc] {
    ctx_menu_close(app);
    run_named_editor_cmd(app, "copy");
    focus_document(app, doc, false);
  });
  rows[nr++] = item_row("Paste", icons::ClipboardPaste, !can_edit, "editor-ctx-paste", [app, doc] {
    ctx_menu_close(app);
    run_named_editor_cmd(app, "paste");
    focus_document(app, doc, false);
  });
  rows[nr++] = item_row("Paste Without Formatting", icons::Clipboard, !can_edit, "editor-ctx-paste-plain", [app, doc] {
    ctx_menu_close(app);
    run_named_editor_cmd(app, "pastePlainText");
    focus_document(app, doc, false);
  });

  if (can_edit) {
    if (!in_code) {
      auto mark_btn = [&](const char* mark_name, const char* label, const char* tid, IconId icon) -> Node* {
        if (!state->schema()->mark_type(cstr(mark_name))) return nullptr;
        const bool active = editor_mark_active(*state, cstr(mark_name));
        const Str cls = active ? Str("rounded-none")
                               : Str("rounded-none text-popover-foreground hover:bg-primary/10 hover:text-primary-text");
        return Button(ButtonProps{.variant = active ? ButtonVariant::Default : ButtonVariant::Ghost,
                                  .size = ButtonSize::IconSm,
                                  .classes = cls,
                                  .on_click =
                                      [app, doc, mark_name] {
                                        ctx_menu_close(app);
                                        run_mark_editor_cmd(app, mark_name);
                                        focus_document(app, doc, false);
                                      }},
                      ui::icon("size-3.5", icon))
            ->aria("label", cstr(label))
            ->attr("aria-pressed", active ? Str("true") : Str("false"))
            ->test_id(cstr(tid))
            ->on_pointer_down([](Event& e) { e.prevent_default(); });
      };
      Node** fmt_btns = ui::alloc<Node*>(6);
      usize nf = 0;
      auto push_fmt = [&](Node* b) {
        if (b) fmt_btns[nf++] = b;
      };
      push_fmt(mark_btn("strong", "Bold", "editor-ctx-bold", icons::Bold));
      push_fmt(mark_btn("em", "Italic", "editor-ctx-italic", icons::Italic));
      push_fmt(mark_btn("underline", "Underline", "editor-ctx-underline", icons::Underline));
      push_fmt(mark_btn("code", "Inline code", "editor-ctx-code", icons::Code));
      push_fmt(mark_btn("strike", "Strikethrough", "editor-ctx-strike", icons::Strikethrough));
      push_fmt(mark_btn("highlight", "Highlight", "editor-ctx-highlight", icons::Highlighter));
      if (nf) {
        rows[nr++] = sep();
        rows[nr++] = ui::div("flex items-center justify-between gap-0.5 px-1 py-0.5", Slice<Node*>(fmt_btns, nf));
      }
      if (state->config->command("openLinkEditor")) {
        rows[nr++] = sep();
        rows[nr++] = item_row(has_link ? "Edit link" : "Add link", icons::Link, false, "editor-ctx-link", [app] {
          ctx_menu_close(app);
          run_named_editor_cmd(app, "openLinkEditor");
        });
        if (has_link) {
          rows[nr++] = item_row("Remove link", icons::Unlink, false, "editor-ctx-unlink", [app, doc] {
            ctx_menu_close(app);
            app->ed.commit_ime();
            app->ed.run(model::unset_link());
            focus_document(app, doc, false);
          });
        }
      }
    }

    if (in_table) {
      rows[nr++] = sep();
      auto tbl_row = [&](const char* label, const char* cmd, const char* tid, IconId icon) {
        if (!state->config->command(cstr(cmd))) return;
        rows[nr++] = item_row(label, icon, false, tid, [app, doc, cmd] {
          ctx_menu_close(app);
          run_named_editor_cmd(app, cstr(cmd));
          focus_document(app, doc, false);
        });
      };
      tbl_row("Add row above", "addRowBefore", "editor-ctx-table-row-before", icons::Table);
      tbl_row("Add row below", "addRowAfter", "editor-ctx-table-row-after", icons::Table);
      tbl_row("Add column left", "addColumnBefore", "editor-ctx-table-col-before", icons::Table);
      tbl_row("Add column right", "addColumnAfter", "editor-ctx-table-col-after", icons::Table);
      tbl_row("Delete row", "deleteRow", "editor-ctx-table-del-row", icons::Trash);
      tbl_row("Delete column", "deleteColumn", "editor-ctx-table-del-col", icons::Trash);
      tbl_row("Toggle header row", "toggleHeaderRow", "editor-ctx-table-header", icons::Table);
      tbl_row("Delete table", "deleteTable", "editor-ctx-table-delete", icons::Trash);
    } else {
      rows[nr++] = sep();
      rows[nr++] =
          ui::el(Tag::Button,
                 "flex w-full shrink-0 cursor-default items-center gap-2 rounded-none px-2 py-1.5 text-left text-sm "
                 "text-popover-foreground outline-none hover:bg-primary/10 hover:text-primary-text",
                 ui::icon("size-4 shrink-0 text-muted-foreground", icons::Pilcrow),
                 ui::txt("min-w-0 flex-1 truncate", "Turn into"),
                 ui::icon("size-3.5 shrink-0 text-muted-foreground",
                          app->ctx_turn_open ? icons::ChevronDown : icons::ChevronRight))
              ->role("menuitem")
              ->attr("aria-expanded", app->ctx_turn_open ? Str("true") : Str("false"))
              ->test_id("editor-ctx-turn-into")
              ->on_pointer_down([](Event& e) { e.prevent_default(); })
              ->on_click([app] {
                app->ctx_turn_open = !app->ctx_turn_open;
                ctx_bump(app);
              });
      if (app->ctx_turn_open) {
        const Str cur_kind = active_block_kind(*state);
        Node** t_items = ui::alloc<Node*>(IW_COUNT(kTurnIntoItems));
        usize nt = 0;
        for (usize i = 0; i < IW_COUNT(kTurnIntoItems); ++i) {
          const TurnIntoItem& it = kTurnIntoItems[i];
          if (!turn_into_available(*state, cstr(it.kind))) continue;
          const bool active = cur_kind == cstr(it.kind);
          String tid;
          tid.append("editor-ctx-turn-");
          tid.append(cstr(it.kind));
          t_items[nt++] =
              ui::el(Tag::Button,
                     active ? Str("flex w-full shrink-0 cursor-default items-center gap-2 rounded-none "
                                  "bg-primary/15 py-1.5 pr-2 pl-6 text-left text-sm text-primary-text outline-none "
                                  "hover:bg-primary/20")
                            : Str("flex w-full shrink-0 cursor-default items-center gap-2 rounded-none py-1.5 pr-2 pl-6 "
                                  "text-left text-sm text-popover-foreground outline-none hover:bg-primary/10 "
                                  "hover:text-primary-text"),
                     ui::icon("size-4 shrink-0 text-muted-foreground", it.icon),
                     ui::txt("min-w-0 truncate", cstr(it.label)))
                  ->role("menuitem")
                  ->test_id(ui::str(tid.str()))
                  ->on_pointer_down([](Event& e) { e.prevent_default(); })
                  ->on_click([app, doc, kind = it.kind] {
                    ctx_menu_close(app);
                    run_turn_into(app, cstr(kind));
                    focus_document(app, doc, false);
                  })
                  ->key((u32)i);
        }
        if (nt) rows[nr++] = ui::div("flex flex-col", Slice<Node*>(t_items, nt));
      }
      rows[nr++] = item_row("Duplicate block", icons::Copy, false, "editor-ctx-dup-block", [app, doc] {
        ctx_menu_close(app);
        duplicate_current_block(app);
        focus_document(app, doc, false);
      });
      rows[nr++] = item_row("Delete block", icons::Trash, false, "editor-ctx-del-block", [app, doc] {
        ctx_menu_close(app);
        delete_current_block(app);
        focus_document(app, doc, false);
      });
    }
  }

  return ui::div("absolute top-0 left-0 z-30 flex max-h-[80vh] w-60 flex-col overflow-y-auto rounded-none border "
                 "border-border bg-popover p-1 text-popover-foreground shadow-lg scrollbar-thin "
                 "scrollbar-thumb-foreground/12 scrollbar-hover:scrollbar-thumb-foreground/25 "
                 "scrollbar-thumb-rounded-full",
                 Slice<Node*>(rows, nr))
      ->ref(app->ctx_el)
      ->role("menu")
      ->aria("label", "Document context menu")
      ->test_id("editor-context-menu");
}

inline void overlays_on_placed(App* app) {
  if (!app || app->stopped || !app->ed.alive()) return;
  if (app->menu_el.get()) place_suggest_menu(app);
  if (app->link_el.get()) place_link_bar(app);
  if (app->ctx_el.get()) place_ctx_menu(app);
  const bool had_pop = app->link_pop_el.get() != nullptr;
  if (had_pop) {
    if (!place_link_popover(app)) link_pop_bump(app);
  } else if (LinkPreview cur;
             link_preview_target(app, &cur) && link_popover_anchor(app, cur, nullptr, nullptr, nullptr)) {
    link_pop_bump(app);
  }
  const bool had_fmt = app->fmt_bar_el.get() != nullptr;
  if (had_fmt) {
    if (!place_fmt_bar(app)) fmt_bar_bump(app);
  } else if (fmt_bar_should_show(app)) {
    Element* col = app->column.get();
    const f32 col_h = col ? col->rect.h() : 0.0f;
    if (link_popover_rect_visible(app->ed.selection_bounds(), col_h)) fmt_bar_bump(app);
  }
}

inline void bump_overlays_on_resize(App* app) {
  if (!app || app->stopped || !app->ed.alive()) return;
  const model::StateRef state = app->ed.state();
  if (app->menu_el.get() || (state && menu_is_visible(app, *state))) menu_bump(app);
  if (app->link_el.get() || link_editing(app)) link_bump(app);
  if (app->link_pop_el.get() || link_preview_target(app, nullptr)) link_pop_bump(app);
  if (app->fmt_bar_el.get() || fmt_bar_should_show(app)) fmt_bar_bump(app);
  if (app->ctx_open || app->ctx_el.get()) ctx_bump(app);
}

// Insert Image / Insert Attachment modal dialog: native file picker plus direct path/URL entry.
struct MediaDialogProps {
  App* app = nullptr;
  bool operator==(const MediaDialogProps&) const = default;
};

inline Node* MediaDialog(const MediaDialogProps& p) {
  App* app = p.app;
  app->media_tick = ui::use_state<u32>(0);
  (void)app->media_tick.get();
  app->media_src_el = ui::use_ref<Element*>(nullptr);
  Document* doc = ui::document();
  const bool open = app->media_open != MediaKind::None;
  const bool is_image = app->media_open != MediaKind::Attachment;
  const u32 rev = app->media_field_rev;
  auto submit_on_enter = [app](Event& e) {
    if (e.prevented || e.mods || (e.target && e.target->text_field() && e.target->text_field()->ime.active)) return;
    if (e.key == platform::Key::Enter) {
      e.prevent_default();
      media_submit(app);
    }
  };
  Node* browse_btn =
      app->host.file_dialog
          ? Button(ButtonProps{.variant = ButtonVariant::Outline,
                               .size = ButtonSize::Sm,
                               .disabled = app->dialog,
                               .on_click = [app] { media_browse(app); }},
                   "Browse...")
                ->test_id("editor-media-browse")
          : nullptr;
  Node* src_row = ui::div(
      "flex items-center gap-2",
      Input(InputProps{.classes = "h-8 flex-1 text-sm",
                       .placeholder = is_image ? Str("Path or image URL (e.g. assets/photo.png)")
                                               : Str("File path or URL (e.g. docs/report.pdf)"),
                       .default_value = ui::str(app->media_src.str()),
                       .invalid = app->media_error.len() > 0,
                       .on_input =
                           [app](Event& e) {
                             app->media_src.clear();
                             app->media_src.append(e.text);
                             app->media_size = -1;
                             app->media_mime.clear();
                             if (app->media_error.len()) {
                               app->media_error.clear();
                               media_bump(app);
                             }
                           }})
          ->ref(app->media_src_el)
          ->key(rev)
          ->aria("label", is_image ? Str("Image path or URL") : Str("Attachment path or URL"))
          ->test_id("editor-media-src")
          ->on(EventType::KeyDown, submit_on_enter),
      browse_btn);
  Node* alt_row = ui::div(
      "flex flex-col gap-1",
      ui::txt("text-xs font-medium text-foreground", is_image ? Str("Alt text") : Str("Display name")),
      Input(InputProps{.classes = "h-8 text-sm",
                       .placeholder = is_image ? Str("Describe the image for accessibility")
                                               : Str("Shown on the attachment card"),
                       .default_value = ui::str(app->media_alt.str()),
                       .on_input =
                           [app](Event& e) {
                             app->media_alt.clear();
                             app->media_alt.append(e.text);
                           }})
          ->key(rev)
          ->aria("label", is_image ? Str("Alt text") : Str("Display name"))
          ->test_id("editor-media-alt")
          ->on(EventType::KeyDown, submit_on_enter));
  Node* cap_row =
      is_image
          ? ui::div("flex flex-col gap-1",
                    ui::txt("text-xs font-medium text-foreground", "Caption (optional)"),
                    Input(InputProps{.classes = "h-8 text-sm",
                                     .placeholder = "Optional caption shown below the image",
                                     .default_value = ui::str(app->media_caption.str()),
                                     .on_input =
                                         [app](Event& e) {
                                           app->media_caption.clear();
                                           app->media_caption.append(e.text);
                                         }})
                        ->key(rev)
                        ->aria("label", "Caption")
                        ->test_id("editor-media-caption")
                        ->on(EventType::KeyDown, submit_on_enter))
          : nullptr;
  Node* err_row = app->media_error.len()
                      ? ui::txt("text-xs text-destructive", ui::str(app->media_error.str()))
                            ->test_id("editor-media-error")
                      : nullptr;
  return Dialog(
      DialogProps{.open = open,
                  .on_open_change =
                      [app](bool next) {
                        if (!next) media_close(app);
                      }},
      DialogContent(
          DialogContentProps{.classes = "sm:max-w-md",
                             .on_open_auto_focus =
                                 [app, doc](Event& e) {
                                   if (Element* inp = app->media_src_el.get()) {
                                     e.prevent_default();
                                     ui::focus(doc, inp, last_input_keyboard(doc));
                                   }
                                 },
                             .on_close_auto_focus =
                                 [app, doc](Event& e) {
                                   e.prevent_default();
                                   if (app->ask == Then::None && !app->drop_open && !app->theme_open)
                                     focus_document(app, doc, last_input_keyboard(doc));
                                 },
                             .on_escape_key_down =
                                 [](Event& e) {
                                   if (e.target && e.target->text_field() && e.target->text_field()->ime.active)
                                     e.prevent_default();
                                 }},
          DialogHeader({}, DialogTitle(DialogTextProps{}, is_image ? Str("Insert Image") : Str("Insert Attachment")),
                       DialogDescription(DialogTextProps{},
                                         is_image ? Str("Choose a local image file or enter a relative path or URL.")
                                                  : Str("Choose a file to attach or enter a relative path or URL."))),
          ui::div("flex flex-col gap-3",
                  ui::div("flex flex-col gap-1", ui::txt("text-xs font-medium text-foreground", "Path or URL"), src_row),
                  alt_row, cap_row, err_row)
              ->test_id("editor-media-dialog"),
          DialogFooter({},
                       Button(ButtonProps{.variant = ButtonVariant::Outline, .on_click = [app] { media_close(app); }},
                              "Cancel")
                           ->test_id("editor-media-cancel"),
                       Button(ButtonProps{.on_click = [app] { media_submit(app); }}, "Insert")
                           ->test_id("editor-media-submit"))));
}

inline Node* EditorApp(const EditorAppProps& p) {
  App* app = p.app;
  app->tick = ui::use_state<u32>(0);
  app->ed = editor::use_editor([app] { return first_state(app); });
  app->column = ui::use_ref<Element*>(nullptr);
  Document* doc = ui::document();
  ui::use_layout_effect([app, doc] { focus_document(app, doc, false); });
  const bool dirty = is_dirty(app);
  app->shown_dirty = dirty;
  ui::use_effect([app] { update_title(app); }, dirty, app->name_rev);

  // A menu closing after its entry ran gives the focus back to the document, not to its trigger
  // (the unsaved changes dialog, when the entry opened it, takes it instead).
  MenuContentCallbacks on;
  on.on_close_auto_focus = [app, doc](Event& e) {
    if (!app->picked) return;
    app->picked = false;
    e.prevent_default();
    const bool keep = app->picked_keep_focus;
    app->picked_keep_focus = false;
    if (!keep && app->ask == Then::None && !app->drop_open && !app->theme_open && app->media_open == MediaKind::None)
      focus_document(app, doc, last_input_keyboard(doc));
  };
  const model::StateRef state = app->ed.state();
  Node** menus = ui::alloc<Node*>(kMenuCount);
  usize count = 0;
  for (u32 m = 0; m < kMenuCount; ++m) {
    if (!state || !menu_available(m, *state)) continue;
    const Str name = cstr(kMenuNames[m]);
    menus[count++] =
        MenubarMenu(MenubarMenuProps{.value = name},
                    MenubarTrigger(MenuTriggerProps{.classes = "text-muted-foreground hover:text-foreground hover:bg-primary/10"}, name),
                    MenubarContent(MenubarContentProps{.on = on}, ui::component(MenuList, MenuListProps{.app = app, .menu = m})))
            ->key(name);
  }
  Node* bar = ui::div("flex shrink-0 items-center",
                      Menubar(MenubarProps{.classes = "h-8 border-0 bg-transparent p-0 shadow-none"},
                              Slice<Node*>{menus, count}))
                  // Escape on a closed menu's trigger: back to the document.
                  ->on(EventType::KeyDown, [app, doc](Event& e) {
                    if (e.prevented || e.mods || e.key != platform::Key::Escape || !e.target) return;
                    const Attr* slot = find_attr(e.target, "data-slot");
                    if (!slot || slot->value != Str("menubar-trigger") || !document_box(app)) return;
                    e.prevent_default();
                    focus_document(app, doc, true);
                  });
  Node* dot = dirty ? ui::div("size-2 shrink-0 rounded-full bg-primary-text group-data-[active=false]/titlebar:bg-muted-foreground")
                          ->role("img")
                          ->aria("label", "Unsaved changes")
                          ->test_id("editor-dirty")
                    : nullptr;
  Node* title = ui::div("flex min-w-0 items-center gap-1.5 px-3",
                        ui::txt("min-w-0 shrink truncate text-sm group-data-[active=false]/titlebar:text-muted-foreground",
                                ui::str(name_of(app)))
                            ->test_id("editor-title"),
                        dot);
  // The textbox spans the window, so a press beside the text lands in the document. Its padding
  // leaves 40 px on each side, and on the right the outline's column too (224 px and a 24 px gap)
  // when the window is at least 900 px wide and the document has a heading: in a 1366 px window
  // the text runs from x 40 to 1326, or to 1078 beside the outline; at 800 px from 40 to 760. The
  // first heading typed moves the right edge once (the outline plugin re-renders the window).
  const bool outline = state && has_outline(*state);
  app->shown_outline = outline;
  const Str box = outline ? Str("min-h-0 w-full flex-1 pl-10 pr-10 py-6 outline-none min-[900px]:pr-[288px]")
                          : Str("min-h-0 w-full flex-1 pl-10 pr-10 py-6 outline-none");
  const Ref<Element*> observed_col = ui::use_ref<Element*>(nullptr);
  ui::use_layout_effect(
      [app, observed_col]() -> Fn<void()> {
        Element* col = app->column.get();
        if (observed_col.get() != col) {
          if (Element* prev = observed_col.get()) layout_observe(prev, nullptr);
          observed_col.set(col);
          if (col) {
            app->col_obs_w = col->rect.w();
            app->col_obs_h = col->rect.h();
            layout_observe(col, [app](Element* el) {
              if (app->stopped) return;
              if (app->find_open && app->find_needle.len()) find_hl_bump(app);
              const f32 w = el->rect.w();
              const f32 h = el->rect.h();
              if (fabsf(w - app->col_obs_w) < 0.5f && fabsf(h - app->col_obs_h) < 0.5f) return;
              app->col_obs_w = w;
              app->col_obs_h = h;
              bump_overlays_on_resize(app);
            });
          }
        }
        return [observed_col] {
          if (Element* prev = observed_col.get()) {
            layout_observe(prev, nullptr);
            observed_col.set(nullptr);
          }
        };
      },
      app);
  const editor::EditorViewProps view{
      .classes = box,
      .label = "Document",
      .on_scroll =
          [app] {
            outline_spy(app);
            ctx_menu_close(app);
            place_suggest_menu(app);
            if (app->link_el.get()) place_link_bar(app);
            const bool had_pop =
                app->link_pop_held || app->link_pop_inside || app->link_pop_el.get() != nullptr;
            link_pop_clear_hold(app);
            app->ed.clear_hover();
            link_pop_clear_hold(app);
            if (app->link_pop_el.get()) place_link_popover(app);
            if (had_pop || link_preview_target(app, nullptr)) link_pop_bump(app);
            const bool had_fmt = app->fmt_bar_el.get() != nullptr;
            if (had_fmt && !place_fmt_bar(app)) fmt_bar_bump(app);
            else if (!had_fmt && fmt_bar_should_show(app)) fmt_bar_bump(app);
            if (app->find_open && app->find_needle.len()) find_hl_bump(app);
          },
      .on_hover_change = [app] { link_hover_changed(app); },
      .on_doc_change = [app](bool replaced) { overlays_on_doc_change(app, replaced); },
      .on_interaction_change = [app] { overlays_on_interaction_change(app); },
      .on_placed = [app] { overlays_on_placed(app); },
      .on_context_menu = [app](Event& e) { open_doc_context_menu(app, e); },
      .on_copy_code = [app, doc](Str text) { return copy_plain_text(app, doc, text); },
      .doc_dir = doc_dir(app),
      .on_open_attachment = [app](Str href) { (void)open_attachment(app, href); },
      .on_reveal_attachment = [app](Str href) { (void)reveal_attachment(app, href); },
      .editable = editable(app),
      .modal_open = app->ask != Then::None || app->drop_open || app->theme_open || app->media_open != MediaKind::None,
      .placeholder = {.text = "Start writing, or type '/' for commands...",
                      .block_text = block_placeholder,
                      .current_block_text = current_block_placeholder,
                      .only_current = false}};
  app->theme_button = ui::use_ref<Element*>(nullptr);
  Node* theme_btn = ui::div(
      "flex shrink-0 items-center",
      Tooltip(TooltipProps{},
              TooltipTrigger(TooltipTriggerProps{},
                             ui::el(Tag::Button,
                                    "me-1 inline-flex size-8 shrink-0 items-center justify-center rounded-none text-muted-foreground "
                                    "transition-colors outline-none hover:bg-primary/10 hover:text-primary-text "
                                    "active:bg-primary/15 focus-visible:ring-1 focus-visible:ring-ring [&_svg]:size-4",
                                    ui::icon("", icons::Palette))
                                 ->aria("label", "Theme")
                                 ->test_id("editor-theme-button")
                                 ->on_click([app] { theme_open(app); })),
              TooltipContent(TooltipContentProps{.side = SideBottom}, ui::el(Tag::P, "", "Theme"))))
                        ->ref(app->theme_button);
  const bool modal_open =
      app->ask != Then::None || app->drop_open || app->theme_open || app->media_open != MediaKind::None;
  const bool menu_open = state && menu_is_visible(app, *state);
  const bool can_edit_doc = editable(app);
  return ui::div("flex h-screen flex-col overflow-hidden bg-background text-sm text-foreground",
                 TitleBar(TitleBarProps{.classes = "h-10 gap-1 ps-2 border-border/60"}, bar, ui::div("flex-1"), title,
                          ui::div("flex-1"), theme_btn),
                 file_banner(app),
                 ui::div("relative flex min-h-0 flex-1 flex-col", editor::editor_view(app->ed, view),
                         ui::component(FindHighlights, FindHighlightsProps{.app = app, .outline = outline}),
                         ui::component(OutlineArea, OutlineAreaProps{.app = app}),
                         ui::component(SuggestMenu, SuggestMenuProps{.app = app}),
                         ui::component(FindBar, FindBarProps{.app = app, .outline = outline}),
                         ui::component(LinkPopover,
                                       LinkPopoverProps{.app = app, .suppressed = modal_open || app->ctx_open || menu_open}),
                         ui::component(LinkBar, LinkBarProps{.app = app}),
                         ui::component(FloatingFormatBar,
                                       FloatingFormatBarProps{.app = app,
                                                              .suppressed = modal_open || !can_edit_doc || app->find_open ||
                                                                            app->ctx_open || menu_open}),
                         ui::component(DocContextMenu,
                                       DocContextMenuProps{.app = app, .suppressed = modal_open, .read_only = !can_edit_doc}))
                     ->ref(app->column)
                     ->on(EventType::FocusOut,
                          [app](Event& e) {
                            if (el_contains(app->column.get(), e.related)) return;
                            if (app->ctx_open) ctx_menu_close(app);
                            if (app->fmt_turn_open) {
                              app->fmt_turn_open = false;
                              fmt_bar_bump(app);
                            }
                          })
                     ->on(EventType::KeyDown,
                          [app, doc](Event& e) {
                            if (e.prevented || e.mods || e.key != platform::Key::Escape) return;
                            if (app->ed.is_composing()) return;
                            if (e.target && e.target->text_field() && e.target->text_field()->ime.active) return;
                            if (app->ctx_open) {
                              e.prevent_default();
                              ctx_menu_close(app);
                              focus_document(app, doc, true);
                            } else if (app->fmt_turn_open) {
                              e.prevent_default();
                              app->fmt_turn_open = false;
                              fmt_bar_bump(app);
                              focus_document(app, doc, true);
                            } else if (fmt_bar_should_show(app)) {
                              const model::StateRef st = app->ed.state();
                              if (st) {
                                e.prevent_default();
                                app->fmt_dismissed_doc = st->doc.get();
                                app->fmt_dismissed_from = st->selection.from();
                                app->fmt_dismissed_to = st->selection.to();
                                fmt_bar_bump(app);
                                focus_document(app, doc, true);
                              }
                            }
                          }),
                 status_line(app, dirty), ask_dialog(app, doc), drop_dialog(app, doc),
                 ui::component(ThemeDialog, ThemeDialogProps{.app = app}),
                 ui::component(MediaDialog, MediaDialogProps{.app = app}))
      // Outside-click dismissal for context menu and formatting toolbar's Turn Into dropdown.
      ->on(
          EventType::PointerDown,
          [app](Event& e) {
            if (app->ctx_open && !el_contains(app->ctx_el.get(), e.target)) ctx_menu_close(app);
            if (app->fmt_turn_open && !el_contains(app->fmt_bar_el.get(), e.target)) {
              app->fmt_turn_open = false;
              fmt_bar_bump(app);
            }
          },
          true)
      // The file keys where the document does not have the focus (the menu bar, a banner's button).
      ->on(EventType::KeyDown,
           [app](Event& e) {
             if (e.prevented) return;
             const model::Command* c = app->file_keys.find(e.key, e.mods);
             if (c && app->ed.run(*c)) e.prevent_default();
           })
      ->test_id("editor-app");
}

}  // namespace editor_app

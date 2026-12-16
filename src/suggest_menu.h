#pragma once
// The suggestion menus' items and choices, the part of the menus that is no view code: what each
// menu lists for the query typed after its trigger, and what choosing an item does. The menus
// themselves are editor_app.h's SuggestMenu.
//
//   "@Da"   People   the people whose name has a word starting with "da": Dana Whitfield and Dario
//                    Costa; choosing one replaces "@Da" with a mention and a space
//   "[[Qu"  Pages    the markdown files of the document's folder (document.h lists them): "Quarterly
//                    planning notes" and "Quick start"; choosing one replaces "[[Qu" with a page link
//   "/ta"   Insert   the blocks a plugin can make where "/ta" is, once "/ta" is gone: Table and Task
//                    list; choosing one deletes "/ta" and runs the command in the same change
//
// The open menu is the open suggestion that starts last: in "@Dana [[Qu" both "@" and "[[" match
// and Pages shows. A choice is its own undo step (close_history), so Mod-z after "/ta" and Table
// brings back "/ta", not the text before it.
#include "model/history.h"
#include "model/plugins/toggle.h"
#include "page_link.h"
#include "ui/icons.h"

namespace editor_app {

using namespace iw;

// The people the "@" menu offers (the app has no directory of its own).
struct Person {
  Str id;
  Str name;
};
inline const Person kPeople[] = {
    {"dana", "Dana Whitfield"}, {"arjun", "Arjun Mehta"},    {"priya", "Priya Raman"},  {"marco", "Marco Bellini"},
    {"sofia", "Sofia Alvarez"}, {"kenji", "Kenji Watanabe"}, {"amara", "Amara Okafor"}, {"lena", "Lena Fischer"},
    {"omar", "Omar Haddad"},    {"grace", "Grace Kim"},      {"dario", "Dario Costa"},  {"ines", "Ines Duarte"},
};

// An entry of the "/" menu: the blocks first that markdown shortcuts cannot make, then the ones a
// textblock can turn into.
struct SlashEntry {
  Str label;
  Str aliases;  // more words the query can start: "/hr" finds Divider, "/h2" Heading 2
  Str desc;
  ui::IconId icon = 0;
  Str command;           // the command a plugin registers under this name ("insertTable"), or
  model::Command run{};  // this one when the name is empty (the blocks plugin names none)
};
inline const SlashEntry kSlashEntries[] = {
    {"Table", "grid", "Insert a table", ui::icons::Table, "insertTable"},
    {"Image", "img photo picture media", "Embed an image", ui::icons::Image, "openImageInsert"},
    {"Attachment", "file attach download", "Attach a file", ui::icons::Paperclip, "openAttachmentInsert"},
    {"Divider", "hr rule line", "Horizontal rule", ui::icons::SeparatorHorizontal, "insertHorizontalRule"},
    {"Toggle", "details collapse", "Collapsible section", ui::icons::ChevronRight, "insertToggle"},
    {"Callout", "info", "Info callout box", ui::icons::Info, "setCallout"},
    {"Warning callout", "warning warn alert caution", "Warning callout box", ui::icons::TriangleAlert, "",
     model::set_callout("warning")},
    {"Tip callout", "tip success hint", "Tip callout box", ui::icons::Lightbulb, "", model::set_callout("success")},
    {"Danger callout", "danger error bug", "Danger callout box", ui::icons::CircleX, "", model::set_callout("error")},
    {"Note callout", "note", "Note callout box", ui::icons::Info, "", model::set_callout("note")},
    {"Paragraph", "text plain", "Plain body text", ui::icons::Pilcrow, "", model::set_paragraph()},
    {"Heading 1", "h1 title", "Large section heading", ui::icons::Heading1, "", model::set_heading(1)},
    {"Heading 2", "h2", "Medium section heading", ui::icons::Heading2, "", model::set_heading(2)},
    {"Heading 3", "h3", "Small section heading", ui::icons::Heading3, "", model::set_heading(3)},
    {"Heading 4", "h4", "Subsection heading", ui::icons::Heading4, "", model::set_heading(4)},
    {"Heading 5", "h5", "Minor heading", ui::icons::Hash, "", model::set_heading(5)},
    {"Heading 6", "h6", "Caption heading", ui::icons::Hash, "", model::set_heading(6)},
    {"Bulleted list", "ul unordered", "Unordered bullet list", ui::icons::List, "toggleBulletList"},
    {"Numbered list", "ol ordered", "Ordered numbered list", ui::icons::ListOrdered, "toggleOrderedList"},
    {"Task list", "todo checkbox", "Checklist with tasks", ui::icons::ListTodo, "toggleTaskList"},
    {"Quote", "blockquote", "Indented blockquote", ui::icons::Quote, "toggleBlockquote"},
    {"Code block", "pre", "Syntax-highlighted code", ui::icons::CodeXml, "setCodeBlock"},
};

inline char ascii_upper(char c) { return c >= 'a' && c <= 'z' ? char(c - 'a' + 'A') : c; }

// Up to 2 ASCII uppercase initials from a person's display name ("Dana Whitfield" -> "DW").
inline usize person_initials(Str name, char out[2]) {
  usize n = 0;
  for (usize i = 0; i < name.len() && n < 2; ++i) {
    if (name[i] == ' ' || name[i] == '-' || name[i] == '_') continue;
    if (i == 0 || name[i - 1] == ' ' || name[i - 1] == '-' || name[i - 1] == '_') out[n++] = ascii_upper(name[i]);
  }
  return n;
}

// The entry's command in state, or null when no plugin there registers it (Table without the
// tables plugin).
inline const model::Command* slash_command(const model::EditorState& state, const SlashEntry& entry) {
  return entry.command.len() ? state.config->command(entry.command) : &entry.run;
}

inline char ascii_lower(char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; }

// Whether query starts a word of text, ignoring ASCII case: "da", "WH" and "dana w" match "Dana
// Whitfield", "ana" does not. Words start after a space, - or _ ("q4" matches "2026-q4-plan"). An
// empty query matches every text.
inline bool menu_matches(Str text, Str query) {
  if (query.empty()) return true;
  for (usize i = 0; i + query.len() <= text.len(); ++i) {
    if (i > 0 && text[i - 1] != ' ' && text[i - 1] != '-' && text[i - 1] != '_') continue;
    usize k = 0;
    while (k < query.len() && ascii_lower(text[i + k]) == ascii_lower(query[k])) ++k;
    if (k == query.len()) return true;
  }
  return false;
}

enum class MenuKind : u8 { None, People, Pages, Insert };

// The open suggestion a menu shows.
struct MenuMatch {
  MenuKind kind = MenuKind::None;
  const model::Plugin* plugin = nullptr;  // its suggest plugin (dismiss_suggestion takes it)
  i32 from = 0, to = 0;                   // the trigger and the query
  Str query;                              // held by the state
};

// The open suggestion that starts last, or kind None: three plugin state reads.
inline MenuMatch open_menu(const model::EditorState& state) {
  MenuMatch best;
  const auto consider = [&](MenuKind kind, const model::Plugin* plugin) {
    const model::SuggestState* s = plugin ? model::suggest_state(state, plugin) : nullptr;
    if (!s || !s->open() || (best.kind != MenuKind::None && s->from <= best.from)) return;
    best = {kind, plugin, s->from, s->to, s->query.str()};
  };
  consider(MenuKind::People, model::mention_suggest_plugin(state, "@"));
  consider(MenuKind::Pages, page_link_suggest(state));
  consider(MenuKind::Insert, slash_suggest(state));
  return best;
}

// A menu lists at most this many items: a folder of 10,000 pages lists the first 50 that match.
inline constexpr u32 kMenuMax = 50;

struct MenuItem {
  Str label;   // held by kPeople, kSlashEntries or the pages
  Str detail;  // @handle for People, description for Insert, empty for Pages
  ui::IconId icon = 0;
  u32 index = 0;  // into kPeople, the pages or kSlashEntries
};

// The state without [from, to), the caret there, as the scoped state of tr (which deletes it): what
// an Insert entry runs on. No plugin sees tr.
inline model::StateRef query_deleted(const model::EditorState& state, i32 from, i32 to, model::Transaction& tr) {
  if (!tr.delete_(from, to)) return {};
  tr.set_selection(model::text_selection(tr.doc.get(), from));
  return state.scoped(tr.doc.get(), tr.selection(), nullptr, false);
}

// The items of match that match its query, in order, at most kMenuMax: "@Da" lists Dana Whitfield,
// "[[Qu" the pages with a word starting "qu", "/ta" Table and Task list. An Insert entry is listed
// when its command can run once the query is gone, so a table cell does not offer Table.
inline void menu_items(const model::EditorState& state, const MenuMatch& match, Slice<const String> pages, Array<MenuItem>& out) {
  out.clear();
  if (match.kind == MenuKind::People) {
    for (u32 i = 0; i < IW_COUNT(kPeople) && out.len < kMenuMax; i++)
      if (menu_matches(kPeople[i].name, match.query))
        out.push(MenuItem{kPeople[i].name, kPeople[i].id, ui::icons::User, i});
  } else if (match.kind == MenuKind::Pages) {
    for (u32 i = 0; i < pages.len && out.len < kMenuMax; i++)
      if (menu_matches(pages[i].str(), match.query)) out.push(MenuItem{pages[i].str(), {}, ui::icons::FileText, i});
  } else if (match.kind == MenuKind::Insert) {
    model::Transaction tr = state.tr();
    const model::StateRef in_place = query_deleted(state, match.from, match.to, tr);
    if (!in_place) return;
    for (u32 i = 0; i < IW_COUNT(kSlashEntries) && out.len < kMenuMax; i++) {
      const SlashEntry& e = kSlashEntries[i];
      if (!menu_matches(e.label, match.query) && !menu_matches(e.aliases, match.query)) continue;
      const model::Command* cmd = slash_command(*in_place, e);
      if (cmd && model::run_command(*cmd, *in_place)) out.push(MenuItem{e.label, e.desc, e.icon, i});
    }
  }
}

// Runs entry where [from, to) (its "/" and query) was, as one transaction: "/ta" then Table
// deletes "/ta" and inserts the table together, so one undo brings "/ta" back. The command runs on
// the state without the query; its steps, selection, stored marks and metadata follow the deletion.
inline bool run_in_place(const model::EditorState& state, const model::DispatchFn* dispatch, i32 from, i32 to,
                         const SlashEntry& entry) {
  model::Transaction tr = state.tr();
  const model::StateRef in_place = query_deleted(state, from, to, tr);
  const model::Command* cmd = in_place ? slash_command(*in_place, entry) : nullptr;
  if (!cmd) return false;
  if (!dispatch) return model::run_command(*cmd, *in_place);
  u32 runs = 0;
  u32* count = &runs;
  model::Transaction* into = &tr;
  const model::DispatchFn capture = [into, count](model::Transaction& inner) {
    if ((*count)++) return;
    for (usize i = 0; i < inner.steps.len; i++)
      into->add_step(inner.steps[i], i + 1 < inner.docs.len ? inner.docs[i + 1] : inner.doc);
    into->set_selection(inner.selection());
    if (inner.has_stored_marks()) into->set_stored_marks(inner.stored_marks());
    into->adopt_meta(inner);
  };
  if (!model::run_command(*cmd, *in_place, &capture) || runs != 1) return false;
  return model::commit_built(state, dispatch, tr);
}

// Chooses item of match's menu: a mention, a page link or an Insert entry in place of the trigger
// and query, as its own undo step. pages: the Pages menu's titles.
inline bool menu_choose_item(const model::EditorState& state, const model::DispatchFn* dispatch, const MenuMatch& match,
                             const MenuItem& item, Slice<const String> pages) {
  const model::DispatchFn closing = [dispatch](model::Transaction& tr) {
    model::close_history(tr);
    (*dispatch)(tr);
  };
  const model::DispatchFn* d = dispatch ? &closing : nullptr;
  if (match.kind == MenuKind::People && item.index < IW_COUNT(kPeople))
    return model::choose_mention(state, d, "@", kPeople[item.index].id, kPeople[item.index].name);
  if (match.kind == MenuKind::Pages && item.index < pages.len)
    return insert_page_link(state, d, pages[item.index].str(), match.from, match.to);
  if (match.kind == MenuKind::Insert && item.index < IW_COUNT(kSlashEntries))
    return run_in_place(state, d, match.from, match.to, kSlashEntries[item.index]);
  return false;
}

}  // namespace editor_app

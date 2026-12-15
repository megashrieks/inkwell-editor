#pragma once
// Page links and the "/" trigger, the model side of the app's suggestion menus (suggest_menu.h).
//
// A page link names another markdown file in the document's folder: an atomic inline chip whose
// text is "[[Title]]". Markdown writes it as [[Title]] and reads [[Title]] back as one, so "See
// [[Quarterly planning notes]] first." keeps its link through a save and a reload. Typing "[[" opens
// a suggestion (model/plugins/suggest.h) that the Pages menu lists the folder's files in; choosing
// "Quarterly planning notes" replaces "[[Qua" with the chip.
//
// A title is what a file name here can hold: not empty, without [ ] | or a line break. Text that
// would read as a page link is escaped: the text "[[x]]" is written \[[x]] and reads back as text.
//
// The "/" trigger (slash_plugin) is a suggestion with no syntax of its own, which the Insert menu
// lists the block commands for: "/ta" at the start of a paragraph offers Table and Task list.
#include "format/dom.h"
#include "format/markdown_format.h"
#include "model/plugins/basics.h"
#include "model/plugins/suggest.h"

namespace editor_app {

using namespace iw;

inline const model::PluginKey kPageLinkKey{"editor-app-page-link"};
inline const model::PluginKey kSlashKey{"editor-app-slash"};

// Whether title can name a page: "Quarterly planning notes" can, "", "a]b" and "a|b" cannot.
inline bool page_title_ok(Str title) {
  if (!title.len()) return false;
  for (usize i = 0; i < title.len(); ++i) {
    const char c = title[i];
    if (c == '[' || c == ']' || c == '|' || c == '\n' || c == '\r') return false;
  }
  return true;
}

inline void page_link_text(const model::Node* n, String& out) {
  out.append("[[");
  const model::Value& title = n->attr("title");
  if (title.is_string()) out.append(title.str());
  out.append("]]");
}

inline void page_link_dom(const model::Node* n, format::DomWriter& w) {
  const model::Value& title = n->attr("title");
  const Str t = title.is_string() ? title.str() : Str();
  w.open("span");
  w.attr("class", "ink-page-link");
  w.attr("data-page-link", t);
  w.text(t);
  w.close();
}

inline bool page_link_attrs_from_dom(const format::DomNode* el, Str, Array<model::AttrInit>& out) {
  const Str* attr = el->attr("data-page-link");
  if (!attr) return false;
  String text;
  Str title = *attr;
  if (!title.len()) {
    el->text_content(text);
    title = text.str();
  }
  if (!page_title_ok(title)) return false;
  out.push({"title", model::Value::string(title)});
  return true;
}

inline const model::ParseRule kPageLinkParse[] = {{.tag = "span[data-page-link]", .get_attrs = page_link_attrs_from_dom}};

// The title as is: the parser takes everything between [[ and ]], so nothing is escaped.
inline bool page_link_md_write(const model::Node* node, format::MdWriter&, const model::Node*, i32, String& out) {
  const model::Value& title = node->attr("title");
  if (!title.is_string() || !page_title_ok(title.str())) return false;
  out.append("[[");
  out.append(title.str());
  out.append("]]");
  return true;
}

// [[Title]] up to the first ]]: "[[Notes]] and [[Plan]]" is two links. Runs before the link and
// mention rules (priority 20 over 10 and 0) so [[Notes]] never reads as a bracketed link label.
inline isize page_link_md_parse(format::MdInlineParser& p, Str src, usize pos, const model::MarkSet* marks) {
  if (pos + 1 >= src.len() || src[pos + 1] != '[') return -1;
  const isize close = find(src, "]]", pos + 2);
  if (close < 0) return -1;
  const Str title = sub(src, pos + 2, (usize)close - pos - 2);
  if (!page_title_ok(title)) return -1;
  const model::NodeType* type = p.schema->node_type("page_link");
  if (!type) return -1;
  const model::AttrInit a[] = {{"title", model::Value::string(title)}};
  const char* err = nullptr;
  const model::AttrsRef attrs = type->compute_attrs({a, 1}, &err);
  if (err) return -1;
  const model::NodeRef node = type->create(attrs.get());
  p.push(node.get(), marks);
  return close + 2;
}

// A [ followed by another, or ending the text (the next node may start with one): "[[x]]" is
// written \[[x]].
inline usize page_link_md_escape(Str text, usize i, const void*) {
  return text[i] == '[' && (i + 1 == text.len() || text[i + 1] == '[') ? 1 : 0;
}

inline const format::MdNodeSyntax kPageLinkMdNodes[] = {{"page_link", page_link_md_write}};
inline const format::MdInlineRule kPageLinkMdInlines[] = {
    {.name = "page_link", .triggers = "[", .priority = 20, .parse = page_link_md_parse}};
inline const format::MarkdownContribution kPageLinkMarkdown = {
    .nodes = {kPageLinkMdNodes, 1}, .inlines = {kPageLinkMdInlines, 1}, .escape = page_link_md_escape};
inline const model::PluginExtension kPageLinkExtensions[] = {{&format::kMarkdownKey, &kPageLinkMarkdown}};

// Where a page link can go: text that holds inline nodes, not code (a code block or a code mark).
inline bool page_link_can_start(const model::EditorState& state, i32 from, i32, const void*) {
  const model::NodeType* type = state.schema()->node_type("page_link");
  if (!type) return false;
  const model::ResolvedPos at = model::resolve(state.doc.get(), from);
  const model::Node* parent = at.parent();
  if (!parent->inline_content() || parent->type->code || !parent->type->content_match->match_type(type)) return false;
  const model::MarkSetRef marks = at.marks();
  for (u32 i = 0; i < model::set_count(marks.get()); i++)
    if ((*marks)[i]->type->code) return false;
  return true;
}

// The page_link node, its markdown, and the "[[" suggestion (spec.data), whose query may hold
// spaces: "[[Quarterly pla".
inline model::PluginRef page_link_plugin() {
  static const model::AttrSpec attrs[] = {{.name = "title", .default_value = model::Value::string("")}};
  static const model::NodeSpec nodes[] = {{.name = "page_link",
                                           .group = "inline",
                                           .inline_ = true,
                                           .attrs = {attrs, IW_COUNT(attrs)},
                                           .atomic = true,
                                           .selectable = true,
                                           .to_text = page_link_text,
                                           .to_dom = page_link_dom,
                                           .parse_dom = {kPageLinkParse, IW_COUNT(kPageLinkParse)}}};
  model::PluginRef suggest = model::suggest_plugin(
      {.trigger = "[[", .name = "editor-app-page-suggest", .allow_spaces = true, .max_query = 80, .allow = page_link_can_start});
  model::PluginSpec spec{.name = "editor-app-page-link", .key = &kPageLinkKey, .plugins = {&suggest, 1}};
  spec.schema.nodes = {nodes, IW_COUNT(nodes)};
  spec.extensions = {kPageLinkExtensions, IW_COUNT(kPageLinkExtensions)};
  spec.data = (void*)suggest.get();
  return model::plugin_create(spec);
}

// The "/" suggestion (spec.data), at a textblock's start only: "/ta" in "a /ta" is text.
inline model::PluginRef slash_plugin() {
  model::PluginRef suggest =
      model::suggest_plugin({.trigger = "/", .name = "editor-app-slash-suggest", .allow_spaces = true, .start_of_line = true});
  model::PluginSpec spec{.name = "editor-app-slash", .key = &kSlashKey, .plugins = {&suggest, 1}, .edit_only = true};
  spec.data = (void*)suggest.get();
  return model::plugin_create(spec);
}

// The suggestion bundled in the plugin of key, or null when the state does not have it.
inline const model::Plugin* bundled_suggest(const model::EditorState& state, const model::PluginKey* key) {
  const model::Plugin* p = state.config->plugin_by_key(key);
  return p ? (const model::Plugin*)p->spec.data : nullptr;
}
inline const model::Plugin* page_link_suggest(const model::EditorState& state) { return bundled_suggest(state, &kPageLinkKey); }
inline const model::Plugin* slash_suggest(const model::EditorState& state) { return bundled_suggest(state, &kSlashKey); }

// Replaces [from, to) (the "[[" and its query) with a link to the page title, the caret after it.
inline bool insert_page_link(const model::EditorState& state, const model::DispatchFn* dispatch, Str title, i32 from, i32 to) {
  const model::NodeType* type = state.schema()->node_type("page_link");
  if (!type || !page_title_ok(title) || !page_link_can_start(state, from, to, nullptr)) return false;
  const model::AttrInit a[] = {{"title", model::Value::string(title)}};
  const char* err = nullptr;
  const model::AttrsRef attrs = type->compute_attrs({a, 1}, &err);
  if (err) return false;
  const model::MarkSetRef marks = model::resolve(state.doc.get(), from).marks();
  const model::NodeRef node = type->create(attrs.get(), nullptr, marks.get());
  return model::commit(state, dispatch, [&](model::Transaction& tr) {
    if (!tr.replace_with(from, to, node.get())) return false;
    tr.set_selection(model::text_selection(tr.doc.get(), from + node->node_size()));
    return true;
  });
}

}  // namespace editor_app

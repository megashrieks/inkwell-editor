#pragma once
// Standalone HTML5 document exporter for Inkwell Editor.
// Renders the model tree with format::render_html inside a clean semantic HTML5 page with embedded
// styles (light and dark color schemes, zero external dependencies).
#include "base/base.h"
#include "format/html.h"
#include "media.h"
#include "platform/fs.h"

namespace editor_app {

using namespace iw;

inline bool ends_with_ascii_ci(Str s, Str suffix) {
  if (s.len() < suffix.len()) return false;
  const usize off = s.len() - suffix.len();
  for (usize i = 0; i < suffix.len(); ++i) {
    char a = s[off + i];
    char b = suffix[i];
    if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
    if (a != b) return false;
  }
  return true;
}

// Whether path has a Markdown or plain text extension accepted by drag-and-drop open.
inline bool is_supported_drop_file(Str path) {
  const Str name = fs::path_name(path);
  if (!name.len()) return false;
  if (ends_with_ascii_ci(name, ".markdown")) return name.len() > 9;
  if (ends_with_ascii_ci(name, ".md")) return name.len() > 3;
  if (ends_with_ascii_ci(name, ".txt")) return name.len() > 4;
  return false;
}

// Document title derived from path: "/docs/notes.md" -> "notes", empty -> "Untitled".
inline void export_title_from_path(Str path, String& out) {
  out.clear();
  if (!path.len()) {
    out.append("Untitled");
    return;
  }
  Str name = fs::path_name(path);
  if (ends_with_ascii_ci(name, ".markdown") && name.len() > 9) name = sub(name, 0, name.len() - 9);
  else if (ends_with_ascii_ci(name, ".md") && name.len() > 3) name = sub(name, 0, name.len() - 3);
  else if (ends_with_ascii_ci(name, ".txt") && name.len() > 4) name = sub(name, 0, name.len() - 4);
  out.append(name.len() ? name : Str("Untitled"));
}

// Default file name offered in the Export HTML save dialog ("notes.html" or "Untitled.html").
inline void export_default_filename(Str path, String& out) {
  export_title_from_path(path, out);
  out.append(".html");
}

inline constexpr Str kExportHtmlStyle = R"CSS(:root {
  color-scheme: light dark;
  --bg: #ffffff;
  --fg: #18181b;
  --muted: #52525b;
  --subtle: #f4f4f5;
  --border: #e4e4e7;
  --accent: #2563eb;
  --mark-bg: #fef08a;
  --mark-fg: #18181b;
  --callout-bg: #f4f4f5;
  --callout-border: #71717a;
}
@media (prefers-color-scheme: dark) {
  :root {
    --bg: #0f1115;
    --fg: #f4f4f5;
    --muted: #a1a1aa;
    --subtle: #1c1f26;
    --border: #2c313c;
    --accent: #60a5fa;
    --mark-bg: #854d0e;
    --mark-fg: #fef9c3;
    --callout-bg: #181b22;
    --callout-border: #71717a;
  }
}
*, *::before, *::after { box-sizing: border-box; }
html { background: var(--bg); color: var(--fg); }
body {
  margin: 0;
  padding: 2.5rem 1.5rem 4rem;
  font-family: system-ui, sans-serif;
  font-size: 16px;
  line-height: 1.65;
}
main.ink-doc { max-width: 48rem; margin: 0 auto; }
main.ink-doc > :first-child { margin-top: 0; }
h1, h2, h3, h4, h5, h6 {
  margin: 1.6em 0 0.55em;
  font-weight: 650;
  line-height: 1.25;
  letter-spacing: -0.015em;
}
h1 { font-size: 2rem; }
h2 { font-size: 1.5rem; padding-bottom: 0.25rem; border-bottom: 1px solid var(--border); }
h3 { font-size: 1.25rem; }
h4 { font-size: 1.075rem; }
h5 { font-size: 0.975rem; }
h6 { font-size: 0.875rem; color: var(--muted); }
p { margin: 0.85em 0; }
a.ink-link { color: var(--accent); text-decoration: underline; text-underline-offset: 2px; }
code, pre { font-family: ui-monospace, monospace; }
code.ink-code, :not(pre) > code {
  padding: 0.14em 0.36em;
  border-radius: 4px;
  background: var(--subtle);
  border: 1px solid var(--border);
  font-size: 0.875em;
}
pre {
  margin: 1.1em 0;
  padding: 0.95rem 1.1rem;
  overflow-x: auto;
  border-radius: 6px;
  background: var(--subtle);
  border: 1px solid var(--border);
  font-size: 0.875rem;
  line-height: 1.55;
}
pre > code { padding: 0; border: 0; background: transparent; font-size: inherit; }
mark.ink-highlight {
  padding: 0.05em 0.2em;
  border-radius: 3px;
  background: var(--mark-bg);
  color: var(--mark-fg);
}
blockquote {
  margin: 1.1em 0;
  padding: 0.15rem 1rem;
  border-left: 3px solid var(--border);
  color: var(--muted);
}
blockquote > :first-child { margin-top: 0; }
blockquote > :last-child { margin-bottom: 0; }
hr { margin: 1.75rem 0; border: 0; border-top: 1px solid var(--border); }
ul, ol { margin: 0.85em 0; padding-left: 1.6rem; }
li { margin: 0.25em 0; }
li > p { margin: 0.25em 0; }
ul[data-type="taskList"] { list-style: none; padding-left: 0; }
ul[data-type="taskList"] ul[data-type="taskList"] { padding-left: 1.5rem; margin: 0.25em 0; }
li[data-type="taskItem"] { display: flex; align-items: baseline; gap: 0.5rem; }
li[data-type="taskItem"] > label.ink-lists-check { flex: none; display: inline-flex; align-items: center; }
li[data-type="taskItem"] input.ink-lists-checkbox { margin: 0; accent-color: var(--accent); pointer-events: none; }
li[data-type="taskItem"] > .ink-lists-task-content { flex: 1; min-width: 0; }
li[data-type="taskItem"] > .ink-lists-task-content > :first-child { margin-top: 0; }
li[data-type="taskItem"] > .ink-lists-task-content > :last-child { margin-bottom: 0; }
li[data-type="taskItem"][data-checked="true"] > .ink-lists-task-content { color: var(--muted); text-decoration: line-through; }
table.ink-tables-table {
  width: 100%;
  margin: 1.2em 0;
  border-collapse: collapse;
  font-size: 0.9375rem;
}
table.ink-tables-table th, table.ink-tables-table td {
  padding: 0.5rem 0.75rem;
  border: 1px solid var(--border);
  text-align: left;
  vertical-align: top;
}
table.ink-tables-table th { background: var(--subtle); font-weight: 600; }
table.ink-tables-table td > :first-child, table.ink-tables-table th > :first-child { margin-top: 0; }
table.ink-tables-table td > :last-child, table.ink-tables-table th > :last-child { margin-bottom: 0; }
aside.ink-callout {
  margin: 1.15em 0;
  padding: 0.8rem 1rem;
  border-radius: 6px;
  border: 1px solid var(--border);
  border-left: 4px solid var(--callout-border);
  background: var(--callout-bg);
}
aside.ink-callout > :first-child { margin-top: 0; }
aside.ink-callout > :last-child { margin-bottom: 0; }
aside.ink-callout[data-callout="info"], aside.ink-callout[data-callout="note"] { --callout-border: #2563eb; }
aside.ink-callout[data-callout="tip"] { --callout-border: #16a34a; }
aside.ink-callout[data-callout="warning"], aside.ink-callout[data-callout="caution"] { --callout-border: #d97706; }
aside.ink-callout[data-callout="danger"] { --callout-border: #dc2626; }
details.ink-toggle {
  margin: 1em 0;
  padding: 0.55rem 0.9rem;
  border-radius: 6px;
  border: 1px solid var(--border);
  background: var(--subtle);
}
details.ink-toggle > summary.ink-toggle-summary {
  cursor: pointer;
  font-weight: 600;
  list-style-position: outside;
}
details.ink-toggle[open] > summary.ink-toggle-summary { margin-bottom: 0.5rem; }
figure.ink-images-image { margin: 1.25em 0; }
figure.ink-images-image[data-align="center"] { text-align: center; }
figure.ink-images-image[data-align="right"] { text-align: right; }
img.ink-images-img { max-width: 100%; height: auto; border-radius: 6px; }
a[data-attachment] {
  display: inline-flex;
  align-items: center;
  gap: 0.5rem;
  margin: 0.75em 0;
  padding: 0.5rem 0.75rem;
  border: 1px solid var(--border);
  border-radius: 6px;
  background: var(--subtle);
  color: var(--fg);
  font-size: 0.92em;
  font-weight: 500;
  text-decoration: none;
}
a[data-attachment]:hover { text-decoration: underline; }
span.ink-mention, span.ink-page-link {
  display: inline-block;
  padding: 0.05em 0.42em;
  border-radius: 4px;
  background: var(--subtle);
  border: 1px solid var(--border);
  font-size: 0.92em;
}
span.ink-page-link { color: var(--accent); font-weight: 500; }
@media print {
  body { padding: 0; }
  main.ink-doc { max-width: none; }
}
)CSS";

// Copy-on-write sanitization of image[src] and attachment[href] before HTML rendering so unsafe
// URI schemes or network-share targets are omitted rather than written into standalone HTML.
inline model::NodeRef html_export_sanitize_node(const model::Node* node) {
  if (!node) return {};
  if (node->is_text()) return model::NodeRef(node);
  model::AttrsRef next_attrs;
  if (node->type->name == "image") {
    const model::Value& v = node->attr("src");
    if (v.is_string() && v.str().len() && !media_is_safe_export_url(v.str(), true))
      next_attrs = node->type->with_attr(node->attrs(), "src", model::Value::string(""));
  } else if (node->type->name == "attachment") {
    const model::Value& v = node->attr("href");
    if (v.is_string() && v.str().len() && !media_is_safe_export_url(v.str(), false))
      next_attrs = node->type->with_attr(node->attrs(), "href", model::Value::string(""));
  }
  bool child_changed = false;
  Array<model::NodeRef> owned;
  Array<const model::Node*> ptrs;
  const i32 n = node->child_count();
  if (n > 0) {
    owned.reserve((u32)n);
    ptrs.reserve((u32)n);
    for (i32 i = 0; i < n; ++i) {
      const model::Node* ch = node->child(i);
      model::NodeRef clean = html_export_sanitize_node(ch);
      if (clean && clean.get() != ch) {
        child_changed = true;
        ptrs.push(clean.get());
        owned.push(move(clean));
      } else {
        ptrs.push(ch);
      }
    }
  }
  if (!next_attrs && !child_changed) return model::NodeRef(node);
  const model::Attrs* a = next_attrs ? next_attrs.get() : node->attrs();
  if (child_changed) {
    const model::Fragment frag = model::Fragment::from_array(ptrs.slice());
    return node->type->create(a, &frag, node->marks);
  }
  return node->type->create(a, &node->content(), node->marks);
}

// Serializes doc to a standalone UTF-8 HTML5 document with embedded styles.
inline void export_document_html(const model::Node* doc, Str title, String& out, format::LossLog* losses = nullptr) {
  out.clear();
  out.append("<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n");
  out.append("<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n<title>");
  format::escape_html(out, title.len() ? title : Str("Untitled"));
  out.append("</title>\n<style>\n");
  out.append(kExportHtmlStyle);
  out.append("</style>\n</head>\n<body>\n<main class=\"ink-doc\">\n");
  if (doc) {
    const model::NodeRef clean = html_export_sanitize_node(doc);
    format::render_html(out, clean ? clean.get() : doc, losses);
    if (out.len() && out.str()[out.len() - 1] != '\n') out.append('\n');
  }
  out.append("</main>\n</body>\n</html>\n");
}

}  // namespace editor_app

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
  --code-bg: #f8f8fa;
  --card: #ffffff;
  --border: #e4e4e7;
  --accent: #2563eb;
  --mark-bg: #fef08a;
  --mark-fg: #18181b;
  --callout-border: #3b82f6;
  --callout-danger: #ef4444;
}
@media (prefers-color-scheme: dark) {
  :root {
    --bg: #0f1115;
    --fg: #f4f4f5;
    --muted: #a1a1aa;
    --subtle: #1c1f26;
    --code-bg: #14171d;
    --card: #161920;
    --border: #2c313c;
    --accent: #60a5fa;
    --mark-bg: rgba(250, 204, 21, 0.3);
    --mark-fg: #f4f4f5;
    --callout-border: #3b82f6;
    --callout-danger: #f87171;
  }
}
*, *::before, *::after { box-sizing: border-box; }
html { background: var(--bg); color: var(--fg); }
body {
  margin: 0;
  padding: 2.5rem 1.5rem 4rem;
  font-family: Inter, system-ui, sans-serif;
  font-size: 16px;
  line-height: 1.75;
}
main.ink-doc { max-width: 48rem; margin: 0 auto; }
main.ink-doc > :first-child { margin-top: 0; padding-top: 0; }
h1, h2, h3, h4, h5, h6 {
  letter-spacing: -0.025em;
}
h1 { margin: 0 0 0.75rem; font-size: 2.25rem; font-weight: 700; line-height: 1.2; }
h2 {
  margin: 1.25rem 0 0.5rem;
  padding-bottom: 0.5rem;
  border-bottom: 1px solid var(--border);
  font-size: 1.5rem;
  font-weight: 700;
  line-height: 1.3;
}
h3 { margin: 1rem 0 0.375rem; font-size: 1.25rem; font-weight: 600; line-height: 1.35; }
h4 { margin: 0.75rem 0 0.25rem; font-size: 1.125rem; font-weight: 600; line-height: 1.4; letter-spacing: 0; }
h5 { margin: 0.75rem 0 0.25rem; font-size: 1rem; font-weight: 600; line-height: 1.5; letter-spacing: 0; }
h6 { margin: 0.75rem 0 0.25rem; font-size: 0.875rem; font-weight: 600; line-height: 1.4; letter-spacing: 0; color: var(--muted); }
p { margin: 0 0 0.5rem; }
strong, b { font-weight: 600; }
h1 strong, h2 strong, h1 b, h2 b { font-weight: 700; }
s, del { color: var(--muted); }
a.ink-link {
  color: var(--accent);
  font-weight: 500;
  text-decoration: underline;
  text-underline-offset: 2px;
}
code, pre { font-family: "JetBrains Mono", ui-monospace, monospace; }
code.ink-code, :not(pre) > code {
  padding: 0.1em 0.35em;
  border-radius: 4px;
  background: var(--subtle);
  color: var(--accent);
  font-size: 0.875em;
  font-weight: 500;
}
h1 a.ink-link, h2 a.ink-link, h3 a.ink-link, h4 a.ink-link, h5 a.ink-link, h6 a.ink-link,
th a.ink-link, summary a.ink-link,
h1 code.ink-code, h2 code.ink-code, h3 code.ink-code, h4 code.ink-code, h5 code.ink-code, h6 code.ink-code,
th code.ink-code, summary code.ink-code {
  font-weight: inherit;
}
pre {
  margin: 0.375rem 0;
  padding: 0.75rem 1rem;
  overflow-x: auto;
  border-radius: 0;
  background: var(--code-bg);
  border: 1px solid var(--border);
  font-size: 0.8125rem;
  line-height: 1.54;
}
pre > code { padding: 0; border: 0; background: transparent; color: inherit; font-size: inherit; font-weight: 400; }
mark.ink-highlight {
  padding: 0.05em 0.25em;
  border-radius: 2px;
  background: var(--mark-bg);
  color: var(--mark-fg);
}
blockquote {
  margin: 0.5rem 0;
  padding: 0.5rem 1rem;
  border-left: 3px solid var(--accent);
  border-radius: 0 4px 4px 0;
  background: var(--subtle);
  color: var(--muted);
  font-style: normal;
}
blockquote > :first-child { margin-top: 0; }
blockquote > :last-child { margin-bottom: 0; }
hr { margin: 1rem 0; border: 0; border-top: 1px solid var(--border); }
ul, ol { margin: 0.375rem 0; padding-left: 1.5rem; }
ol { list-style-type: decimal; }
ol ol { list-style-type: lower-alpha; }
ol ol ol { list-style-type: lower-roman; }
li { margin: 0.15rem 0; }
li > p { margin: 0; }
li > p + p { margin-top: 0.375rem; }
ul[data-type="taskList"] { list-style: none; padding-left: 0; }
ul[data-type="taskList"] ul[data-type="taskList"] { padding-left: 1.5rem; margin: 0.15rem 0; }
li[data-type="taskItem"] { display: flex; align-items: baseline; gap: 0.5rem; }
li[data-type="taskItem"] > label.ink-lists-check { flex: none; display: inline-flex; align-items: center; }
li[data-type="taskItem"] input.ink-lists-checkbox {
  margin: 0;
  border-radius: 2px;
  accent-color: var(--accent);
  pointer-events: none;
}
li[data-type="taskItem"] > .ink-lists-task-content { flex: 1; min-width: 0; }
li[data-type="taskItem"] > .ink-lists-task-content > :first-child { margin-top: 0; }
li[data-type="taskItem"] > .ink-lists-task-content > :last-child { margin-bottom: 0; }
li[data-type="taskItem"][data-checked="true"] > .ink-lists-task-content { color: var(--muted); text-decoration: line-through; }
table.ink-tables-table {
  width: 100%;
  margin: 0.5rem 0;
  border-collapse: collapse;
  font-size: 0.875rem;
}
table.ink-tables-table th, table.ink-tables-table td {
  padding: 0.625rem 1rem;
  border: 0;
  text-align: left;
  vertical-align: top;
}
table.ink-tables-table th {
  border-bottom: 2px solid var(--border);
  font-weight: 600;
  color: var(--fg);
}
table.ink-tables-table td {
  border-bottom: 1px solid var(--border);
}
table.ink-tables-table td > :first-child, table.ink-tables-table th > :first-child { margin-top: 0; }
table.ink-tables-table td > :last-child, table.ink-tables-table th > :last-child { margin-bottom: 0; }
aside.ink-callout {
  margin: 0.375rem 0;
  padding: 1rem;
  border-radius: 0;
  border: 1px dashed var(--border);
  border-left: 2px dashed var(--callout-border);
  background: var(--card);
  color: var(--muted);
  font-size: 0.875rem;
  line-height: 1.5;
}
aside.ink-callout > :first-child { margin-top: 0; }
aside.ink-callout > :last-child { margin-bottom: 0; }
aside.ink-callout > p + p { margin-top: 0.375rem; }
aside.ink-callout[data-callout="info"], aside.ink-callout[data-callout="note"] { --callout-border: #3b82f6; }
aside.ink-callout[data-callout="tip"], aside.ink-callout[data-callout="success"] { --callout-border: #10b981; }
aside.ink-callout[data-callout="warning"] { --callout-border: #f59e0b; }
aside.ink-callout[data-callout="danger"], aside.ink-callout[data-callout="error"], aside.ink-callout[data-callout="caution"] { --callout-border: var(--callout-danger); }
details.ink-toggle {
  margin: 0.25rem 0;
  padding: 0;
  border-radius: 0;
  border: 1px solid var(--border);
  overflow: hidden;
  font-size: 0.875rem;
}
details.ink-toggle > summary.ink-toggle-summary {
  cursor: pointer;
  padding: 0.75rem 1rem;
  background: var(--subtle);
  font-weight: 600;
  list-style-position: inside;
}
details.ink-toggle[open] > :not(summary) {
  margin-left: 1rem;
  margin-right: 1rem;
}
details.ink-toggle[open] > summary + * { margin-top: 0.5rem; }
details.ink-toggle[open] > :last-child { margin-bottom: 1rem; }
figure.ink-images-image { margin: 0.5rem 0; }
figure.ink-images-image[data-align="center"] { text-align: center; }
figure.ink-images-image[data-align="right"] { text-align: right; }
img.ink-images-img { max-width: 100%; height: auto; border-radius: 2px; }
a[data-attachment] {
  display: inline-flex;
  align-items: center;
  gap: 0.5rem;
  margin: 0.375rem 0;
  padding: 0.5rem 0.75rem;
  border: 1px solid var(--border);
  border-radius: 0;
  background: var(--subtle);
  color: var(--fg);
  font-size: 0.875rem;
  font-weight: 500;
  text-decoration: none;
}
a[data-attachment]:hover { text-decoration: underline; }
span.ink-mention {
  display: inline-block;
  padding: 0.05em 0.45em;
  border-radius: 9999px;
  background: color-mix(in srgb, var(--accent) 15%, transparent);
  color: var(--accent);
  font-size: 0.92em;
  font-weight: 500;
}
span.ink-page-link {
  display: inline-block;
  padding: 0.05em 0.42em;
  border-radius: 4px;
  background: color-mix(in srgb, var(--accent) 10%, transparent);
  color: var(--accent);
  font-size: 0.92em;
  font-weight: 500;
}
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
